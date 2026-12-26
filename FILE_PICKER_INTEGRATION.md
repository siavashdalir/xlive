# Xlight file-picker integration

## Goal

Xlight provides one picker UI through the standard XDG Desktop Portal FileChooser interface, with GTK 3 compatibility for older applications that still construct an in-process `GtkFileChooserDialog` instead of using the portal-capable native chooser API.

This is a desktop-level integration. No Geany, Chrome, Firefox, or other application binary is patched.

## Request routes

```text
GTK 3 GtkFileChooserNative ---------------------+
GTK 4 portal-capable chooser -------------------+
Qt app with xdgdesktopportal platform theme ----+----> org.freedesktop.portal.FileChooser
Chromium / Electron / Firefox portal clients ---+                 |
                                                                    v
                                             xlight-portals.conf selects Xlight
                                                                    |
                                                                    v
                                      org.freedesktop.impl.portal.desktop.xlight
                                                                    |
                                                                    v
                                                xlight-files --portal
                                                                    |
                                                                    v
                                                    ExplorerWindow picker mode
```

Legacy GTK 3 dialogs use a compatibility bridge:

```text
GTK 3 GtkFileChooserDialog
           |
           v
GTK3_MODULES: libxlight-gtk-picker.so
           |
           | OpenFile / SaveFile through XDG portal
           v
XDG Desktop Portal -> Xlight backend -> shared ExplorerWindow picker mode
           |
           v
Original GTK dialog receives selected local path and GTK_RESPONSE_ACCEPT/CANCEL
```

## GTK behavior

### GTK 3 native chooser

The Xlight session exports `GTK_USE_PORTAL=1`. GTK 3 applications using `GtkFileChooserNative` can therefore request the standard XDG FileChooser portal. The portal router chooses Xlight for `org.freedesktop.impl.portal.FileChooser`.

### GTK 3 legacy chooser bridge

`xlight_gtk_picker.c` is a GTK 3 module loaded through `GTK3_MODULES`. It watches `GtkWidget::show` emissions and redirects `GtkFileChooserDialog` Open, Save, and Select Folder requests to the public portal API. It then applies returned local paths to the original chooser object and emits its normal GTK response signal. This preserves application callbacks without modifying the application executable.

The session intentionally uses `GTK3_MODULES`, not `GTK_MODULES`: GTK 2 applications also read `GTK_MODULES` and may try to load incompatible GTK 3 modules. The session exports the module path to both directly launched applications and D-Bus/systemd-activated applications. The module checks its process identity and skips XDG portal daemons (including the GTK portal backend), so the backend's own chooser is not recursively redirected.

The module has deliberate limitations:

- It does not intercept `GTK_FILE_CHOOSER_ACTION_CREATE_FOLDER`; that dialog remains the application's GTK dialog.
- GTK 3's public `GtkFileFilter` API does not expose a complete serializable list of patterns/MIME rules. The bridge currently does not transfer app filters to the portal.
- App-specific extra widgets and controls (for example encoding selectors, previews, or custom buttons) are not shown in the Xlight portal. The original application receives the selected filename and normal accept/cancel response, but those extra controls cannot be used in the redirected dialog.
- Only local `file://` results are returned by the portal. Remote virtual filesystem locations are not guaranteed.
- If the portal request fails, the module shows the application's original GTK chooser as a fallback.

The bridge is GTK 3-only. It does not affect GTK 2 or GTK 4 applications. Set `XLIGHT_GTK3_PICKER_REDIRECT=0` before starting Xlight to disable it for the session, or prefix an individual command with `XLIGHT_GTK3_PICKER_BYPASS=1` to bypass the bridge for that application. The same `GTK3_MODULES` environment is imported for D-Bus/systemd activation so applications launched through those mechanisms receive the compatibility layer too.

### GTK 4

GTK 4's portal-capable file chooser APIs use the portal according to the GTK version and the API selected by the application. The GTK 3 module does not load into GTK 4.

## Qt 5 / Qt 6

The installer makes the Debian/Ubuntu Qt portal platform-theme packages available when present:

- `qt5-xdgdesktopportal-platformtheme`
- `qt6-xdgdesktopportal-platformtheme`

The platform-theme plugin is not enabled by default because it can change more than file-dialog behavior and the repeat-open path has not yet been validated against the real Xlight backend. To test it for an Xlight session, set `XLIGHT_QT_PORTAL_THEME=1` before launching Xlight. The session exports `QT_QPA_PLATFORMTHEME=xdgdesktopportal` only when requested and the plugin is installed.

## Firefox portal default (native installations)

Firefox has its own file-picker portal preference; the desktop portal backend alone does not force Firefox to call it. For a native Debian Firefox/Firefox ESR installation, `make install` detects the executable and merges this preference into the system-wide Firefox policy file at `/etc/firefox/policies/policies.json`:

```json
{
  "policies": {
    "Preferences": {
      "widget.use-xdg-desktop-portal.file-picker": {
        "Value": 1,
        "Status": "default",
        "Type": "number"
      }
    }
  }
}
```

The value `1` means always use the XDG FileChooser portal. The `default` status does not lock the preference, so users can still override it. The installer preserves unrelated enterprise policies, creates a backup before changing an existing file, and leaves an already-explicit value for this preference untouched rather than silently overriding administrator policy. If the script reports a conflict, inspect the existing preference before changing it.

This host policy applies to native Firefox packages. Flatpak Firefox has its own sandbox and application configuration and is not covered by the host policy file. Restart Firefox after installation. Verify the setting in `about:config` (`widget.use-xdg-desktop-portal.file-picker` should be `1`) and observe the request with `dbus-monitor --session "interface='org.freedesktop.portal.FileChooser'"`.

## Portal installation

The installed integration consists of:

- `/usr/share/xdg-desktop-portal/portals/xlight.portal`
- `/usr/share/dbus-1/services/org.freedesktop.impl.portal.desktop.xlight.service`
- `/usr/share/xdg-desktop-portal/xlight-portals.conf`
- `/usr/local/bin/xlight-session`
- `/usr/local/lib/xlight/xlight-session-common.sh`
- `/usr/local/bin/xlight-files --portal`
- `/usr/local/lib/gtk-3.0/modules/libxlight-gtk-picker.so`

The portal configuration selects `xlight` for FileChooser and retains `gtk` as fallback. Other portal interfaces continue to use GTK. `org.freedesktop.FileManager1` and the `inode/directory` MIME association are separate APIs for opening folders; neither replaces Open/Save dialogs.

## xinit development workflow

For development, use the source-tree launcher in `.xinitrc`:

```sh
exec /lab/xlive/xlight-session-dev
```

After editing C/C++ sources, run `make` and use the Xlight reload/restart workflow. The development launcher prefers `/lab/xlive/xlight-gtk-picker.so` and `/lab/xlive/xlight`, so the installed `/usr/local` binaries do not need to be recopied for every code change.

Use `sudo make install` when portal metadata, the installed GTK module, the production launcher, or production binaries need updating. The production launcher is `/usr/local/bin/xlight-session`.

Both launchers write their output to `~/.local/state/xlight/session.log` and
print the launch command, display, and final exit status to the `xinit` console.
If Xlight fails, the launcher prints the last log output before returning to the
console. To inspect it after a failed start:

```sh
tail -n 120 ~/.local/state/xlight/session.log
```

When no shared user D-Bus socket exists, the launcher runs the Xlight process
under `dbus-run-session` directly; it does not recursively restart the shell
launcher. A successful Xlight exit (status 0) ends the X session normally.

## Runtime verification

Run these commands from a terminal inside the Xlight X session as the desktop user (not from a separate root TTY):

```sh
printf 'desktop=%s session=%s type=%s\n' \
  "$XDG_CURRENT_DESKTOP" "$XDG_SESSION_DESKTOP" "$XDG_SESSION_TYPE"
printf 'GTK_USE_PORTAL=%s\n' "${GTK_USE_PORTAL:-unset}"
printf 'GTK3_MODULES=%s\n' "${GTK3_MODULES:-unset}"
busctl --user status org.freedesktop.portal.Desktop
gdbus introspect --session \
  --dest org.freedesktop.impl.portal.desktop.xlight \
  --object-path /org/freedesktop/portal/desktop
```

To observe the GTK bridge, start a GTK 3 application from the Xlight session and invoke its file chooser. If the bridge cannot reach the portal, the application's original dialog is shown instead.

## Support boundary

The portal is the standard system integration point, not a universal hook into every GUI library. Apps that use their own file dialogs, or toolkits without a portal adapter, cannot be transparently redirected by `portals.conf`. Xlight does not patch third-party application binaries. The GTK 3 compatibility module is explicitly a bridge for GTK 3's legacy chooser widget API, with the limitations listed above.


## Shared Explorer picker implementation

Portal OpenFile, SaveFile, SaveFiles, and SelectFolder requests, as well as
the Settings wallpaper chooser, are displayed by the same `ExplorerWindow`
implementation used by the standalone Files app.
The portal does not create a second chooser window or maintain a parallel
sidebar, toolbar, breadcrumb renderer, file list, or navigation model.

Only the action-specific footer and selection rules differ: Open requests show
Open/Upload-style acceptance, Save requests show the filename field and Save
action, and folder requests show Select. All shared Explorer changes to the
sidebar, pinned locations, toolbar, breadcrumb path bar, file model, sorting,
view modes, and theme therefore apply to the portal picker as well.

The picker is a normal, independently managed Explorer window. It has the
standard Xlight title bar and frame controls, can be moved and resized, and
does not inherit the requesting application's minimize state. Picker mode
hides the Explorer tab strip because a chooser represents one request, not a
multi-tab browsing session. It does not grab the global keyboard or pointer.
Switching to another application leaves the picker open in the background,
and desktop shortcuts such as Print Screen remain available.

## Input-grab and session diagnostics

Xlight dispatches an active popup before Explorer windows so an outside click
cannot be consumed by the underlying picker while a popup owns the pointer.
Popup and Alt+Tab grabs are checked on acquisition and explicitly released on
close. Closing an Explorer window cancels an in-progress XDND source drag.
The WM releases its remaining pointer, keyboard, and server grabs during
orderly shutdown.

The installed and source-tree session launchers append stdout/stderr and exit
status records to ~/.local/state/xlight/session.log. A nonzero WM exit is
restarted up to three times; a normal zero exit still ends the session. Set
XLIGHT_DEBUG=1 before launching xlight-session to include additional X11
diagnostics. This log is the first place to inspect if the session restarts.

## Regression checks

Run these checks in an Xlight session after rebuilding:

1. Open a portal picker from a browser or editor, then trigger the full-screen
   and area screenshot shortcuts. The screenshot tool should still receive input.
2. Open a context menu in the picker, then click elsewhere inside the picker.
   The menu must close cleanly, and subsequent typing and clicking must work.
   Repeat with a click in another application and on the desktop.
3. With the picker open, click Terminal and another application. Neither click
   should navigate the picker, and the picker should remain open in the
   background. Return to it through Alt+Tab or the taskbar.
4. Reopen the picker and verify that it has no tab strip, has a normal Xlight
   title bar, and can be moved, resized, minimized, and restored. Verify that
   pinned sidebar locations, back/forward/up, breadcrumb clicks, editable paths,
   search, hidden files, list/grid views, and sorting behave like the Files app.
5. With a portal picker open, minimize the requesting application. The picker
   must remain visible and usable; restore the application and complete the
   request. Then verify OpenFile, OpenMultiple, SelectFolder, SaveFile
   (including overwrite confirmation), SaveFiles, filter selection, Escape,
   window close, and portal Request.Close return the expected response exactly once.
6. Issue two portal requests while the first picker is open. The second must
   wait without closing or navigating the first; closing the first must open
   the second exactly once. Also cancel a queued request before it becomes active.
7. Open Settings > Appearance > Choose Wallpaper. Switch to Terminal and back;
   the picker must remain open. Cancel it and verify focus returns to Settings.
   Close Settings while the picker is open and verify the picker is cancelled.
