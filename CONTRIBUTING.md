# Contributing to Xlight

## Before changing code

- Read `handout.md` and the relevant module documentation.
- Preserve the project's C++17 and single-threaded event-loop constraints unless a design change is explicitly approved.
- Keep major features in their existing module/header boundaries where practical.

## Validation

- Build the affected target(s) using the commands in `README.md`.
- Run relevant tests and include the exact commands and results in the pull request.
- Test desktop/session and portal changes in a disposable X11 session or VM where possible. Do not treat a successful compile as proof that desktop integration works.

## Documentation

Changes to architecture, public interfaces, widgets, configuration, or documented behavior must update `handout.md` and append a changelog entry. Update the focused integration documents when relevant.

## Pull requests

Include:
- What changed and why
- Affected components
- Build/test commands and results
- Runtime validation performed (or explicitly not performed)
- Known limitations and follow-up work

Keep pull requests focused. Do not commit generated binaries, local installation logs, personal configuration, credentials, or machine-specific state.
