#!/usr/bin/env python3
"""Merge Xlight's default XDG FileChooser preference into native Firefox policy.

The policy is deliberately a default, not a lock: users can override it in
Firefox. Existing unrelated enterprise policies are preserved. An existing
explicit setting for this preference is also preserved rather than silently
replaced.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import stat
import sys
import tempfile
from pathlib import Path
from typing import Any

POLICY_FILE = Path("/etc/firefox/policies/policies.json")
PREFERENCE = "widget.use-xdg-desktop-portal.file-picker"
DESIRED = {"Value": 1, "Status": "default", "Type": "number"}


class PolicyError(Exception):
    """The existing Firefox policy cannot safely be modified."""


def _read_policy(path: Path) -> dict[str, Any]:
    if not path.exists():
        return {"policies": {"Preferences": {}}}
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError) as exc:
        raise PolicyError(f"cannot read valid JSON from {path}: {exc}") from exc
    if not isinstance(data, dict):
        raise PolicyError(f"{path} must contain a JSON object")
    policies = data.setdefault("policies", {})
    if not isinstance(policies, dict):
        raise PolicyError(f"{path}: 'policies' must be a JSON object")
    prefs = policies.setdefault("Preferences", {})
    if not isinstance(prefs, dict):
        raise PolicyError(f"{path}: 'policies.Preferences' must be a JSON object")
    return data


def is_configured(path: Path = POLICY_FILE) -> bool:
    if not path.exists():
        return False
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
        setting = data.get("policies", {}).get("Preferences", {}).get(PREFERENCE)
        return isinstance(setting, dict) and setting.get("Value") == 1
    except (OSError, UnicodeError, json.JSONDecodeError, AttributeError):
        return False


def _backup_path(path: Path) -> Path:
    candidate = path.with_name(path.name + ".before-xlight")
    index = 1
    while candidate.exists():
        candidate = path.with_name(path.name + f".before-xlight.{index}")
        index += 1
    return candidate


def _atomic_write(path: Path, payload: str, mode: int) -> None:
    fd, temporary = tempfile.mkstemp(prefix=f".{path.name}.", dir=str(path.parent))
    try:
        with os.fdopen(fd, "w", encoding="utf-8", newline="\\n") as stream:
            stream.write(payload)
            stream.flush()
            os.fsync(stream.fileno())
        os.chmod(temporary, mode)
        os.replace(temporary, path)
    except Exception:
        try:
            os.unlink(temporary)
        except OSError:
            pass
        raise


def configure(path: Path = POLICY_FILE) -> int:
    try:
        data = _read_policy(path)
        prefs = data["policies"]["Preferences"]
        existing = prefs.get(PREFERENCE)
        if existing is not None:
            if isinstance(existing, dict) and existing.get("Value") == 1:
                print(f"Firefox portal file-picker preference already enabled in {path}")
                return 0
            print(
                f"WARNING: preserving existing explicit policy for {PREFERENCE} in {path}: {existing}",
                file=sys.stderr,
            )
            return 2

        prefs[PREFERENCE] = dict(DESIRED)
        path.parent.mkdir(parents=True, exist_ok=True)
        mode = stat.S_IMODE(path.stat().st_mode) if path.exists() else 0o644
        if path.exists():
            backup = _backup_path(path)
            shutil.copy2(path, backup)
            print(f"Backed up existing Firefox policy to {backup}")
        payload = json.dumps(data, ensure_ascii=False, indent=2) + "\\n"
        _atomic_write(path, payload, mode)
        print(f"Enabled Firefox XDG FileChooser by default in {path}")
        return 0
    except (OSError, PolicyError, TypeError, ValueError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--policy-file",
        type=Path,
        default=POLICY_FILE,
        help=f"policy file to update (default: {POLICY_FILE})",
    )
    parser.add_argument("--check", action="store_true", help="check without modifying files")
    args = parser.parse_args(argv)

    if args.check:
        if is_configured(args.policy_file):
            print(f"Firefox XDG FileChooser preference is enabled in {args.policy_file}")
            return 0
        print(f"Firefox XDG FileChooser preference is not enabled in {args.policy_file}")
        return 1
    return configure(args.policy_file)


if __name__ == "__main__":
    raise SystemExit(main())
