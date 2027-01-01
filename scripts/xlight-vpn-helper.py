#!/usr/bin/python3
"""Privileged, narrowly-scoped standalone L2TP/IPsec controller for Xlight.

Credentials arrive as JSON on stdin (never argv/environment/logs). Runtime state
and configuration live under /run/xlight-vpn and are root-only.
"""
import fcntl
import json
import ipaddress
import os
import re
import signal
import socket
import subprocess
import sys
import tempfile
import time

RUNDIR = "/run/xlight-vpn"
LOCK = RUNDIR + "/lock"
UNIT_CANDIDATES = ("strongswan.service",)
MAX_SECRET = 1024


def run(args, timeout=15, check=True, input_text=None):
    p = subprocess.run(args, input=input_text, text=True, stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT, timeout=timeout, check=False,
                       env={"PATH": "/usr/sbin:/usr/bin:/sbin:/bin", "LANG": "C"})
    if check and p.returncode:
        raise RuntimeError("{} failed ({}): {}".format(os.path.basename(args[0]),
                                                       p.returncode, p.stdout[-1200:].strip()))
    return p


def quote(value):
    if not isinstance(value, str) or not value or len(value) > MAX_SECRET:
        raise ValueError("A required VPN field is empty or too long.")
    if any(ord(c) < 32 or ord(c) == 127 for c in value):
        raise ValueError("VPN fields must not contain control characters.")
    return '"' + value.replace("\\", "\\\\").replace('"', '\\"') + '"'


def validate(payload):
    if not isinstance(payload, dict) or payload.get("operation") not in ("start", "stop", "status"):
        raise ValueError("Unsupported VPN operation.")
    if payload["operation"] != "start":
        return payload
    gateway = payload.get("gateway", "").strip()
    if not gateway or len(gateway) > 253 or re.search(r"[\s,;/]", gateway):
        raise ValueError("Enter a valid VPN gateway hostname or IP address.")
    # Keep hostname/IP syntax narrow; DNS names, IPv4 and IPv6 literals are accepted.
    if not re.fullmatch(r"[A-Za-z0-9_.:-]+", gateway):
        raise ValueError("The VPN gateway contains unsupported characters.")
    for key in ("username", "password", "psk"):
        quote(payload.get(key, ""))
    return payload


def atomic_private(path, data):
    fd, tmp = tempfile.mkstemp(prefix=".xlight-", dir=RUNDIR)
    try:
        os.fchmod(fd, 0o600)
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            f.write(data)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, path)
        os.chmod(path, 0o600)
    except Exception:
        try:
            os.unlink(tmp)
        except OSError:
            pass
        raise


def ensure_runtime():
    os.makedirs(RUNDIR, mode=0o700, exist_ok=True)
    os.chmod(RUNDIR, 0o700)
    # xl2tpd-control uses /run/xl2tpd for its per-process result files.
    os.makedirs("/run/xl2tpd", mode=0o755, exist_ok=True)


def set_active_marker(active):
    marker = "/run/xlight-vpn-active"
    if active:
        fd = os.open(marker, os.O_WRONLY | os.O_CREAT | os.O_TRUNC | os.O_NOFOLLOW, 0o644)
        try:
            os.write(fd, b"active\n")
            os.fchmod(fd, 0o644)
            os.fsync(fd)
        finally:
            os.close(fd)
    else:
        try:
            os.unlink(marker)
        except FileNotFoundError:
            pass


def service_name():
    for legacy in ("strongswan-starter.service", "ipsec.service"):
        active = run(["/usr/bin/systemctl", "is-active", "--quiet", legacy], check=False)
        if active.returncode == 0:
            raise RuntimeError("A legacy strongSwan starter is active. Stop/migrate it before using the standalone backend.")
    if os.access("/usr/bin/pgrep", os.X_OK):
        for daemon in ("charon", "charon-nm"):
            active = run(["/usr/bin/pgrep", "-x", daemon], check=False)
            if active.returncode == 0:
                raise RuntimeError("Another strongSwan daemon is active (" + daemon + "). Disconnect it before using the standalone backend.")
        existing_xl2tpd = run(["/usr/bin/pgrep", "-x", "xl2tpd"], check=False)
        if existing_xl2tpd.returncode == 0:
            raise RuntimeError("An xl2tpd daemon is already running. Disconnect or stop it before using the standalone backend.")
    for unit in UNIT_CANDIDATES:
        p = run(["/usr/bin/systemctl", "cat", unit], check=False)
        if p.returncode == 0:
            details = run(["/usr/bin/systemctl", "show", "-p", "ExecStart", "--value", unit], check=False)
            if "charon-systemd" in details.stdout:
                return unit
            raise RuntimeError("strongswan.service is not using the charon-systemd backend.")
    raise RuntimeError("No supported strongSwan systemd service was found. Install charon-systemd.")


def ensure_daemon():
    unit = service_name()
    active = run(["/usr/bin/systemctl", "is-active", "--quiet", unit], check=False)
    if active.returncode != 0:
        run(["/usr/bin/systemctl", "start", unit], timeout=30)
    # VICI must be ready before swanctl can load the per-session configuration.
    for _ in range(30):
        p = run(["/usr/sbin/swanctl", "--stats"], check=False)
        if p.returncode == 0:
            return
        time.sleep(0.25)
    raise RuntimeError("strongSwan started but its VICI control socket did not become ready.")


def route_snapshot(gateway):
    route = run(["/usr/sbin/ip", "-4", "route", "get", gateway], check=False)
    if route.returncode or not route.stdout.strip():
        raise RuntimeError("No IPv4 route to the VPN gateway is available.")
    line = route.stdout.splitlines()[0].split()
    if "dev" not in line:
        raise RuntimeError("Could not determine the existing route to the VPN gateway.")
    dev = line[line.index("dev") + 1]
    via = line[line.index("via") + 1] if "via" in line else ""
    src = line[line.index("src") + 1] if "src" in line else ""
    family = "-4"
    existing = run(["/usr/sbin/ip", family, "route", "show", "exact", gateway + "/32"], check=False)
    return {"family": family, "gateway": gateway, "dev": dev, "via": via,
            "src": src, "previous": existing.stdout.strip()}


def pin_gateway(route):
    args = ["/usr/sbin/ip", route["family"], "route", "replace",
            route["gateway"] + ("/128" if route["family"] == "-6" else "/32")]
    if route["via"]:
        args += ["via", route["via"]]
    args += ["dev", route["dev"]]
    if route["src"]:
        args += ["src", route["src"]]
    run(args)


def restore_gateway(route):
    target = route["gateway"] + "/32"
    if route.get("previous"):
        run(["/usr/sbin/ip", route["family"], "route", "replace"] +
            route["previous"].split(), check=False)
    else:
        run(["/usr/sbin/ip", route["family"], "route", "del", target], check=False)


def config_text(payload):
    gateway = quote(payload["gateway"].strip())
    psk = quote(payload["psk"])
    username = quote(payload["username"])
    password = quote(payload["password"])
    swan = """connections {
  xlight-l2tp {
    version = 1
    remote_addrs = %s
    proposals = aes256-sha1-modp1024,aes128-sha1-modp1024,aes256-sha256-modp2048,aes128-sha256-modp2048
    dpd_delay = 30s
    keyingtries = 1
    local { auth = psk }
    remote { auth = psk }
    children {
      l2tp {
        mode = transport
        local_ts = dynamic[udp/l2tp]
        remote_ts = dynamic[udp/l2tp]
        esp_proposals = aes256-sha1,aes128-sha1,aes256-sha256,aes128-sha256
        start_action = none
      }
    }
  }
}
secrets {
  ike-xlight {
    secret = %s
  }
}
""" % (gateway, psk)
    ppp = """noauth
noipdefault
ipcp-accept-local
ipcp-accept-remote
refuse-eap
refuse-pap
refuse-chap
require-mschap-v2
noccp
mtu 1400
mru 1400
usepeerdns
defaultroute
replacedefaultroute
user %s
password %s
""" % (username, password)
    gateway_name = payload.get("gateway_name", payload["gateway"]).strip()
    try:
        ipaddress.IPv4Address(gateway_name)
        gateway_is_ip = True
    except ValueError:
        gateway_is_ip = False
    if gateway_is_ip:
        remote_identity = gateway_name
        secret_sections = """  ike-xlight-ip {
    id = %s
    secret = %s
  }
""" % (remote_identity, psk)
    else:
        remote_identity = "@" + gateway_name.lower()
        secret_sections = """  ike-xlight-host {
    id = %s
    secret = %s
  }
""" % (remote_identity, psk)
        if gateway_name.lower() != payload["gateway"].lower():
            secret_sections += """  ike-xlight-ip {
    id = %s
    secret = %s
  }
""" % (payload["gateway"], psk)
    swan = swan[:swan.index("secrets {")] + """secrets {
""" + secret_sections + """}
"""
    xl2tp = """[global]
port = 1701
access control = no

[lac xlight]
lns = %s
pppoptfile = %s/ppp-options
length bit = yes
redial = no
""" % (payload["gateway"].strip(), RUNDIR)
    return swan, ppp, xl2tp


def write_config(payload):
    swan, ppp, xl2tp = config_text(payload)
    atomic_private(RUNDIR + "/swanctl.conf", swan)
    atomic_private(RUNDIR + "/ppp-options", ppp)
    atomic_private(RUNDIR + "/xl2tpd.conf", xl2tp)


def process_is_xl2tpd(pid):
    try:
        with open("/proc/{}/cmdline".format(pid), "rb") as f:
            return b"/usr/sbin/xl2tpd" in f.read(4096)
    except OSError:
        return False


def stop_locked():
    state_path = RUNDIR + "/state.json"
    try:
        with open(state_path, encoding="utf-8") as f:
            state = json.load(f)
    except FileNotFoundError:
        set_active_marker(False)
        return "No standalone Xlight VPN session is active."
    control = state.get("control", RUNDIR + "/l2tp-control")
    if os.path.exists(control) and os.access("/usr/sbin/xl2tpd-control", os.X_OK):
        try:
            run(["/usr/sbin/xl2tpd-control", "-c", control, "disconnect-lac", "xlight"], check=False, timeout=5)
        except Exception:
            pass
    pid = int(state.get("xl2tpd_pid", 0))
    if pid > 1 and process_is_xl2tpd(pid):
        try:
            os.kill(pid, signal.SIGTERM)
        except ProcessLookupError:
            pass
        for _ in range(30):
            if not process_is_xl2tpd(pid):
                break
            time.sleep(0.1)
        else:
            if process_is_xl2tpd(pid):
                try:
                    os.kill(pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
    if os.access("/usr/sbin/swanctl", os.X_OK):
        try:
            run(["/usr/sbin/swanctl", "--terminate", "--ike", "xlight-l2tp"], check=False, timeout=5)
        except Exception:
            pass
    if state.get("route"):
        restore_gateway(state["route"])
    for name in ("state.json", "swanctl.conf", "ppp-options", "xl2tpd.conf", "xl2tpd.pid", "l2tp-control"):
        try:
            os.unlink(RUNDIR + "/" + name)
        except FileNotFoundError:
            pass
    set_active_marker(False)
    return "Standalone L2TP/IPsec disconnected."


def start_locked(payload):
    if os.path.exists(RUNDIR + "/state.json"):
        raise RuntimeError("An Xlight standalone VPN session already exists. Disconnect it first.")
    for tool in ("/usr/sbin/ip", "/usr/sbin/swanctl", "/usr/sbin/xl2tpd",
                 "/usr/sbin/xl2tpd-control"):
        if not os.access(tool, os.X_OK):
            raise RuntimeError("Required VPN component is missing: " + os.path.basename(tool))
    ensure_daemon()
    try:
        addresses = socket.getaddrinfo(payload["gateway"], None, socket.AF_INET, socket.SOCK_DGRAM)
    except socket.gaierror as exc:
        raise RuntimeError("Could not resolve an IPv4 address for the VPN gateway: " + str(exc))
    if not addresses:
        raise RuntimeError("The VPN gateway has no usable IPv4 address; xl2tpd requires IPv4.")
    payload["gateway_name"] = payload["gateway"].strip()
    payload["gateway"] = addresses[0][4][0]
    route = route_snapshot(payload["gateway"])
    atomic_private(RUNDIR + "/state.json",
                   json.dumps({"xl2tpd_pid": 0, "control": RUNDIR + "/l2tp-control", "route": route}))
    proc = None
    try:
        set_active_marker(True)
        pin_gateway(route)
        write_config(payload)
        run(["/usr/sbin/swanctl", "--load-conns", "--file", RUNDIR + "/swanctl.conf"], timeout=20)
        run(["/usr/sbin/swanctl", "--load-creds", "--file", RUNDIR + "/swanctl.conf"], timeout=20)
        # The PSK is now held by charon; remove its on-disk copy immediately.
        os.unlink(RUNDIR + "/swanctl.conf")
        run(["/usr/sbin/swanctl", "--initiate", "--ike", "xlight-l2tp", "--child", "l2tp"], timeout=45)
        control = RUNDIR + "/l2tp-control"
        try:
            os.unlink(control)
        except FileNotFoundError:
            pass
        baseline_links = run(["/usr/sbin/ip", "-o", "link", "show"], check=False).stdout
        baseline_ppp = set(re.findall(r"^[0-9]+: (ppp[0-9]+):", baseline_links, re.MULTILINE))
        proc = subprocess.Popen(["/usr/sbin/xl2tpd", "-D", "-c", RUNDIR + "/xl2tpd.conf",
                                 "-s", "/dev/null", "-p", RUNDIR + "/xl2tpd.pid", "-C", control],
                                stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                                stderr=subprocess.DEVNULL, close_fds=True, start_new_session=True)
        state = {"xl2tpd_pid": proc.pid, "control": control, "route": route}
        atomic_private(RUNDIR + "/state.json", json.dumps(state))
        # xl2tpd creates its own control FIFO when -C is supplied.
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline and not os.path.exists(control):
            if proc.poll() is not None:
                raise RuntimeError("xl2tpd exited before creating its control channel.")
            time.sleep(0.1)
        if not os.path.exists(control):
            raise RuntimeError("xl2tpd did not create its control channel.")
        run(["/usr/sbin/xl2tpd-control", "-c", control, "connect-lac", "xlight"], timeout=10)
        # Do not report success until PPP has negotiated an interface.
        deadline = time.monotonic() + 35
        while time.monotonic() < deadline:
            links = run(["/usr/sbin/ip", "-o", "link", "show"], check=False).stdout
            current_ppp = set(re.findall(r"^[0-9]+: (ppp[0-9]+):", links, re.MULTILINE))
            new_ppp = current_ppp - baseline_ppp
            if new_ppp:
                defaults = run(["/usr/sbin/ip", "-4", "route", "show", "default"], check=False).stdout
                if any(re.search(r"\bdev\s+" + re.escape(name) + r"\b", defaults) for name in new_ppp):
                    return "Standalone L2TP/IPsec connected."
            if proc.poll() is not None:
                raise RuntimeError("xl2tpd exited during PPP negotiation.")
            time.sleep(0.5)
        raise RuntimeError("PPP negotiation did not complete. Check the gateway, username, password and server authentication settings.")
    except Exception:
        if os.path.exists(RUNDIR + "/l2tp-control"):
            try:
                run(["/usr/sbin/xl2tpd-control", "-c", RUNDIR + "/l2tp-control",
                     "disconnect-lac", "xlight"], check=False, timeout=5)
            except Exception:
                pass
        if proc and proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                proc.kill()
        try:
            run(["/usr/sbin/swanctl", "--terminate", "--ike", "xlight-l2tp"], check=False, timeout=5)
        except Exception:
            pass
        restore_gateway(route)
        for name in ("swanctl.conf", "ppp-options", "xl2tpd.conf", "xl2tpd.pid", "l2tp-control", "state.json"):
            try:
                os.unlink(RUNDIR + "/" + name)
            except FileNotFoundError:
                pass
        set_active_marker(False)
        raise


def main():
    if os.geteuid() != 0:
        raise RuntimeError("This helper must be started through PolicyKit.")
    ensure_runtime()
    with open(LOCK, "a", encoding="ascii") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        raw = sys.stdin.read(16384)
        payload = validate(json.loads(raw))
        op = payload["operation"]
        if op == "start":
            result = start_locked(payload)
        elif op == "stop":
            result = stop_locked()
        else:
            result = "active" if os.path.exists(RUNDIR + "/state.json") else "inactive"
        print(result)


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        # Do not echo input or generated config; subprocess diagnostics are bounded.
        print("Xlight VPN: " + str(exc), file=sys.stderr)
        sys.exit(1)
