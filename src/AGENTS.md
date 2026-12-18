# AGENTS.md: C++ conventions

Applies to `src/` and `include/`. Formatting is enforced by `.clang-format`
(2-space indent, 100 columns, `IncludeBlocks: Regroup`) and `.clang-tidy`; do
not hand-format against them.

## Files

- GPL license header with copyright line at the top of every file (copy from an
  existing file). Identify authors by ORCID, not email
  (`Copyright (C) 2025 Name Surname <https://orcid.org/...>`). Add the name of a
  new author who substantially changes an existing file
- One class per `include/RMG<Name>.hh` + `src/RMG<Name>.cc` pair. Add both to
  `src/CMakeLists.txt` (`PROJECT_PUBLIC_HEADERS`, `PROJECT_SOURCES`)
- Include guards: `_RMG_<NAME_IN_SNAKE_CASE>_HH_`
- Include order (clang-format regroups): standard library, Geant4/CLHEP, `RMG*`,
  others

## Naming

- Classes: `RMG` prefix; abstract base classes `RMGV` (e.g. `RMGVOutputScheme`,
  `RMGVVertexGenerator`)
- Data members `fName`, constants `kName`, methods `CamelCase`
- Plain C++ base types (`double`, `float`, `int`, `bool`), not the Geant4
  aliases (`G4double`, `G4float`, `G4int`, `G4bool`)
- Units: `namespace u = CLHEP;` then `10 * u::us`. Values are stored in Geant4
  internal units; output columns carry the unit in the name (`edep_in_keV`,
  `time_in_ns`), see `docs/manual/output.md`

## Documentation

- Doxygen comments in headers (`/** @brief ... */`, `@details`, `///<`). They
  build the C++ API docs; keep them current when changing a signature or
  behaviour

## Macro commands

- Each configurable class owns a
  `std::unique_ptr<G4GenericMessenger> fMessenger` filled in a private
  `DefineCommands()`, called from the constructor. Directory: `/RMG/<Area>/...`
- Every command gets `SetGuidance`, parameter name, candidates/range where
  applicable, and `SetStates` (usually `G4State_PreInit`, `G4State_Idle`)
- If a command directory exists only after another command (e.g. a generator
  selected with `/RMG/Generator/Select`), say so in the directory guidance:
  `"Available after /RMG/Generator/Select FromFile."`
- After any command change, regenerate `docs/rmg-commands.md`
  (`make -C build remage-doc-dump`) and commit it

## Logging and errors

- Use `RMGLog::Out(RMGLog::<level>, ...)` / `RMGLog::OutFormat` (fmt-style),
  never `G4cout`/`std::cout`. `OutDev`/`OutFormatDev` prefix the function name,
  for developer messages
- Levels: `debug_event` (inside the event loop only), `debug`, `detail`,
  `summary`, `warning`, `error`, `fatal`. `fatal` calls `std::abort()`: use it
  only for unrecoverable configuration errors

## Multithreading

- remage runs Geant4 in multithreaded/tasking mode: one master thread and worker
  threads, each with its own user actions, sensitive detectors, output schemes
  and generators. The Python wrapper can also run several processes (`--procs`)
- Guard master-only work with `G4Threading::IsMasterThread()`, use
  `G4ThreadLocal` for per-thread caches and `G4AutoLock` for shared mutable
  state
- Commands that worker-thread objects must receive: check the existing
  `SetToBeBroadcasted` uses. Test multithreaded paths (`ctest -L mt`)
