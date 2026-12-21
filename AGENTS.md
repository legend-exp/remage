# AGENTS.md

## Project Overview

remage is a Geant4-based Monte Carlo simulation framework for low-background
physics experiments (LEGEND and others). It has two halves:

- `remage-cpp`: the C++ executable (`src/`, `include/`), linked to Geant4
- `remage`: the Python wrapper (`python/remage/`). It prepares the input, runs
  `remage-cpp` (in several processes with `--procs`) and post-processes the
  output (LH5 conversion, step reshaping, file merging)

The two halves talk over Unix pipes (`RMGIpc` in C++, `remage.ipc` in Python).
Versions of the two halves must match.

Learn about the project from the Markdown docs in `docs/` (Sphinx + MyST,
published at https://remage.readthedocs.io; agent-friendly index at
https://remage.readthedocs.io/en/latest/llms.txt):

- `developer.md`: developer guide (wrapper design, IPC, build, tests, test
  labels, docs build, validation report)
- `manual/`: user manual. Key pages: `running.md` (CLI, macros), `geometry.md`,
  `generators.md`, `confinement.md` (vertex sampling), `output.md` (output
  schemes, LH5 format, units), `physicslist.md`, `staging.md`, `extend.md`
  (using remage as a C++ library)
- `rmg-commands.md`: reference of all `/RMG/...` macro commands (generated)
- `validation/`: validation report pages, built from test outputs

## Dependencies & Tooling

- C++20, CMake >= 3.28, out-of-tree builds only
- Geant4 >= 11.2.2. Optional: HDF5 (through Geant4, needed for LH5 output and
  most tests), GDML, ROOT (`RMG_USE_ROOT`), BxDecay0 (`RMG_USE_BXDECAY0`)
- Optional features are compiled conditionally on the macros of the generated
  `RMGConfig.hh` (`RMG_HAS_HDF5`, `RMG_HAS_GDML`, `RMG_HAS_ROOT`,
  `RMG_HAS_BXDECAY0`): guard code that needs them with `#if`
- Python >= 3.11, dependencies in `pyproject.toml`. CMake creates a virtual
  environment in `build/python_venv` and installs the wrapper there with `uv`
  (needs network access to PyPI at first build). `make install` creates a second
  one in `<prefix>/share/remage_venv`
- conda environments (mostly macOS): pass
  `-DPython3_EXECUTABLE="$(command -v python)"` and add `$CONDA_PREFIX/lib` to
  `LD_LIBRARY_PATH` (Linux) or `DYLD_FALLBACK_LIBRARY_PATH` (macOS).
  `-DRMG_CONDA_BUILD=ON` (conda-forge packaging) installs the wrapper into the
  active environment instead of a virtual environment
- CI runs in the `legendexp/remage-base` containers (`latest`, `stable`, `slim`)
  and on macOS (`.github/workflows/main.yml`)

## Common Commands

- Configure: `cmake -S . -B build -DBUILD_TESTING=ON` (add `-DRMG_BUILD_DOCS=ON`
  for docs). List targets: `make -C build help`
- Build: `make -C build -j$(nproc)`. Also reinstalls the Python wrapper into
  `build/python_venv` (not an editable install: rebuild after every change in
  `python/`)
- Run from the build area: `build/python_venv/bin/remage`
- Tests: `cd build && ctest -j$(nproc) --output-on-failure`. See
  [`tests/AGENTS.md`](tests/AGENTS.md)
- Lint/format: `pre-commit run --all-files`. The clang-tidy hook runs only if
  `run-clang-tidy` is installed and `build/` exists (uses
  `build/compile_commands.json`). Its version is not pinned and its fixes depend
  on it: a local run can change files that other systems leave alone, and
  pre-commit.ci skips it (no `run-clang-tidy` there). Do not commit clang-tidy
  changes to files the change does not otherwise touch
- Docs: `make -C build sphinx`. See [`docs/AGENTS.md`](docs/AGENTS.md)
- Macro command reference: `make -C build remage-doc-dump`. See below

## Architecture

- `src/remage.cc` + `RMGDefaultCli.cc`: `remage-cpp` entry point. Other
  executables: `remage-doc-dump`, `remage-example-cpp`, `remage-from-lh5` (LH5
  to Geant4 ntuple converter)
- `RMGManager`: singleton, owns the Geant4 run manager, UI and global settings
- `RMGHardware`: geometry (GDML), sensitive-detector registration
- `RMGPhysics`: physics list
- `RMGMasterGenerator` + `RMGGenerator*` (primary generators) +
  `RMGVVertexGenerator` subclasses (`RMGVertexConfinement`, `RMGVertexFromFile`,
  `RMGVertexFromPoint`): primary particles and vertices
- `RMG*Detector`: Geant4 sensitive detectors (germanium, scintillator, optical,
  calorimeter)
- `RMGVOutputScheme` subclasses (`RMG*OutputScheme`): what is written per event,
  managed by `RMGOutputManager`. Staging/filter schemes (`RMGStagingScheme`,
  `RMG*FilterScheme`) can discard or delay events and tracks
- `RMGUserAction` and `RMG{Run,Event,Tracking,Stepping,Stacking}Action`: Geant4
  user actions; `RMGUserInit`: hooks for users that extend remage in C++
- `RMGLog`: logging; `RMGIpc`: C++ side of the IPC channel
- `python/remage/`: `cli.py` (CLI, runs `remage-cpp`), `ipc.py`, `post_proc.py`
  and `reshaping.py` (output post-processing), `geombench/` (`remage-geombench`,
  geometry navigation benchmark)
- `cmake/cpp_config.py.in`: C++ build information passed to the Python wrapper
- `skills/remage/`: agent skill for remage users (distributed as a Claude plugin
  via `.claude-plugin/marketplace.json`). Keep it in sync with user-facing CLI
  and macro changes

## Geant4

- Never assume how Geant4 behaves (units, ownership, thread model, state
  machine, process ordering, default values): check its source code. Clone the
  mirror at https://github.com/Geant4/geant4 outside this repo (e.g. in a
  temporary folder) and check out the tag of the Geant4 version in use
  (`geant4-config --version`). remage supports several Geant4 versions: check
  the oldest supported one too when the behaviour may have changed

## Code Conventions

- C++: see [`src/AGENTS.md`](src/AGENTS.md) (also applies to `include/`)
- Python: see [`python/AGENTS.md`](python/AGENTS.md)
- Do not add structure the change does not need:
  - No constant for a value used once or twice; use a literal or an argument
    default, meaning in the docstring. Exception: user-facing knobs and
    parameters that must stay in sync across callers
  - No helper function for a few lines used once; inline them
  - Prefer editing an existing function over adding one
  - Docstring length follows complexity: one line or none for tiny functions.
    Rationale goes in the commit/PR, not in docstrings or comments
  - Code comments are one or two lines, if needed. They state only facts about
    why this implementation was chosen that cannot be deduced from the code

## Language

Applies to code, documentation, docstrings, code comments, commit messages, PR
descriptions and issue comments. The audience is physicists, not software
engineers. Clarity first, brevity second: when they conflict, choose clarity.

- Plain language. Prefer the physics term to the CS term: "energy deposition",
  not "payload"; "detector table", not "data structure"
- Avoid CS jargon that has an everyday equivalent: leverage, instantiate,
  orchestrate, performant, seamless, robust, utilize, boilerplate. Say what
  happens to the data instead
- Plain words over inflated ones: "before", not "prior to"; "about", not "with
  regard to". Normal formal register is fine, the target is inflation
- An unavoidable technical term is introduced once, with a short definition in
  parentheses
- Short, direct sentences, active voice, present tense. Split sentences above
  ~30 words
- No filler: "it is worth noting", "in order to", chains of "additionally",
  "furthermore", "moreover". Do not close every section with a summary sentence
- Spell out units, coordinate conventions and physical assumptions. This is what
  a reader needs and the code cannot state it

## Generated and synced files

- `docs/rmg-commands.md`: generated from the `G4GenericMessenger` definitions in
  `src/*.cc`. After adding, removing or changing any `/RMG/...` command
  (guidance, parameter name, range, candidates, states), run
  `make -C build remage-doc-dump` (or
  `cmake --build build --target remage-doc-dump`) and commit the result. CI
  (`main.yml`, step "Compare checked-in doc dump with current result")
  regenerates it and fails if it differs from the committed file. Never edit it
  by hand
- `CHANGELOG.md`: copied from the GitHub release notes by CI. Never edit it
- `RMGConfig.hh`, `RMGVersion.hh`, `python/remage/cpp_config.py`,
  `docs/conf.py`, `docs/Doxyfile`: generated by CMake from `cmake/*.in` and
  `docs/*.in`. Edit the `.in` template
- Source files are listed by hand (no `GLOB`): a new `.cc`/`.hh` goes in
  `src/CMakeLists.txt`, a new Python module in `PYTHON_SOURCES` of
  `python/CMakeLists.txt`

## Git Workflow

- Commit style: Conventional Commits (https://www.conventionalcommits.org).
  Scopes in use: `python`, `cli`, `confinement`, `bxdecay0`, ... Types `tests`,
  `docs`, `ci`, `perf`, `build`, `chore` are common
- AI assistance: follow [`AI_POLICY.md`](AI_POLICY.md). No AI co-authors; add
  the `Assisted-by: Generative AI` trailer; a PR opened by an agent starts with
  the review checkbox given there
- PRs need passing CI. Include a concise description of the changes and link
  related PRs or issues. Checklist in `.github/CONTRIBUTING.md`
- pre-commit.ci also runs on PRs and pushes `style: pre-commit fixes` commits to
  the PR branch: pull them before pushing again
- After CI: check the Read the Docs preview build linked in the PR checks, and
  the test outputs (`*.output.*`) in the GitHub Actions artifacts
- Validation suite on a PR: add the `run-validation` label (expensive, ask
  first). See [`tests/AGENTS.md`](tests/AGENTS.md)
- Every change comes with documentation and tests

## Boundaries

- **NEVER commit before `pre-commit run --all-files`, the relevant tests and the
  docs build pass.** Read the output and confirm success first. Skip a step only
  when the change cannot affect it (e.g. a pure comment change)
