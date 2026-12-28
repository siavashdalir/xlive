# Xlight UI languages

The framework exposes `fw::translate(text)` for direct lookups. Its `fw::Cairo::show_text`, `fw::Cairo::text`, `fw::Cairo::text_centered`, and `fw::Cairo::text_ellipsized` helpers translate ordinary UI labels automatically. The corresponding `_raw` methods render external content such as window titles, application names, filenames, and tooltips without translating it. Xlight reads its UI labels from SQLite before it creates the desktop UI. The language service loads the selected language's complete text map into memory at startup; drawing code then resolves labels from that cache. It does not issue a SQLite query for every frame or every label.

## Unicode shaping and font fallback

All shared visible text is rendered through PangoCairo using `fw::Cairo`. This provides UTF-8 decoding, complex-script shaping (including Persian/Arabic joining), bidirectional layout, glyph-aware width/ellipsis calculation, and Pango/Fontconfig font fallback. The same renderer is used by taskbar application labels, tooltips, window-title labels, and task-group/context popups. Xlight reads `_NET_WM_NAME` as UTF-8 and converts legacy ICCCM `WM_NAME` properties through Xlib's UTF-8 text-property conversion API.

Dynamic application/window titles, filenames, and tooltip content are shaped as supplied and are not looked up in the UI translation dictionary. Normal Xlight interface phrases remain localized through SQLite. Actual glyph coverage depends on fonts installed on the host; install suitable Noto or other script fonts when the host has no glyph for a requested script.

PangoCairo is a required build dependency (`pkg-config pangocairo`). The Makefile installs its development package for every supported package manager.

## Database location

The shipped database is `languages.sqlite3`, built from `language_seed.sql`. On first launch, Xlight copies it to the current user's configuration directory:

```text
~/.config/xlight/languages.sqlite3
```

When `XDG_CONFIG_HOME` is set, that directory is used instead of `~/.config`. The installed seed database is at `/usr/local/share/xlight/languages.sqlite3`. `XLIGHT_LANGUAGE_DB` can point to an alternate seed database.

The user copy is intentional: language additions and the selected language persist without changing the system-wide installation.

## Schema

- `languages`: available locale records (`code`, display `name`, `native_name`, `rtl`, `enabled`, and `sort_order`).
- `language_data`: translated UI strings, keyed by `(language_code, text_key)`.
- `app_settings`: persisted app preferences, including `active_language`.

`language_data` is one normalized table for all locales. Its `language_code` column selects the language dataset. This avoids creating or altering a SQL table every time a locale is added.

`text_key` is the exact source-language UI phrase, including punctuation and spaces. `text_value` is the localized value. For example:

```sql
INSERT INTO languages(code, name, native_name, rtl, enabled, sort_order)
VALUES ('pt_BR', 'Portuguese (Brazil)', 'Português (Brasil)', 0, 1, 10);

INSERT INTO language_data(language_code, text_key, text_value)
VALUES
  ('pt_BR', 'Settings', 'Configurações'),
  ('pt_BR', 'Open', 'Abrir'),
  ('pt_BR', 'Time, Region & Language', 'Hora, Região e Idioma');
```

Add the remaining source phrases for that locale in `language_data`. Missing entries fall back to `en_US`, so partial locale datasets remain usable while they are being completed.

## Switching languages

Open Start Menu → Settings → **Time, Region & Language** → **Language**, then select a locale. Xlight saves the locale in `app_settings` and reloads the window manager. On the next initial load, all canvases and UI labels are recreated from the selected locale's SQLite rows.

The initial seed currently contains `en_US`. Other locales can be added to the per-user database or to the system seed database. Existing user databases are merged with newly shipped seed entries on startup without overwriting existing user translations.

## Build dependency

`make` checks for SQLite and installs `sqlite3` plus `libsqlite3-dev` through `apt` on Debian/Ubuntu (or the matching packages on supported package managers). The applications link against `libsqlite3`. The shared text renderer also links against PangoCairo (`pangocairo`) for Unicode shaping and system font fallback.
