# Documentation

Navigation index for the Recoil Model Editor documentation. The detailed documents are currently
written primarily in Russian; this index is in English.

## Project overview

- [README.md](../README.md) — main project README (English); Russian translation:
  [README.ru.md](../README.ru.md).
- [docs/screenshots/README.md](screenshots/README.md) — screenshots of the GUI and what they show.

## Technical documentation

- [ARCHITECTURE.md](ARCHITECTURE.md) — layers, CMake targets, `rme_core` modules, data model and
  data flows (import, undo/redo, viewport, export, `.rmodel`).
- [CLI.md](CLI.md) — the `rmodel` command-line tool: commands, options, exit codes, examples.
- [COMPATIBILITY.md](COMPATIBILITY.md) — verified Recoil/S3O facts, Lua API contract and editor
  limitations.
- [PROJECT_FORMAT.md](PROJECT_FORMAT.md) — the `.rmodel` project container: ZIP layout, manifest,
  assets, limits, autosave and recovery.
- [S3O_AND_RECOIL.md](S3O_AND_RECOIL.md) — binary S3O format, pivots/baking, textures, collision
  volumes and animation export to unit scripts.
- [SCRIPTING.md](SCRIPTING.md) — the Scripts workspace: Lua generators, visual UnitDef editor,
  built-in code editor, protection of manual edits, validation and game-project export.
- [TESTING.md](TESTING.md) — test levels, build/run commands, test suite list, manual Recoil
  integration and GUI smoke procedures, CI overview.
- [VERIFICATION.md](VERIFICATION.md) — what is verified automatically, manual checks, known
  limitations.

## Related documents

- [packaging/README.md](../packaging/README.md) — Linux/Windows packaging notes.
- [CONTRIBUTING.md](../CONTRIBUTING.md) — contribution guidelines.
- [SECURITY.md](../SECURITY.md) — security policy and reporting.
- [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md) — third-party dependencies and licenses.
