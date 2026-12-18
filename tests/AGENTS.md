# AGENTS.md: Testing

- All tests run through ctest from the build area, configured with
  `-DBUILD_TESTING=ON`. One sub-folder per category, each with its own
  `CMakeLists.txt`, added in `tests/CMakeLists.txt`
- Test names: `<category>/<test-name>` (e.g. `basics/macro-substitution`);
  multi-process/threaded variants often use `<category>-mt/...`
- Useful: `ctest -R <regex>`, `ctest -L <label>`, `ctest --print-labels`,
  `ctest -V`, `ctest --output-on-failure`
- CI runs `ctest --label-exclude 'mt|val-only' -j$(nproc)`, then
  `ctest --label-regex mt --label-exclude val-only -j1`. The `slim` container
  also excludes `extra|vis`
- The validation suite (`val` labels, `.github/workflows/validation.yml`) runs
  on a self-hosted runner: on releases, on pushes to `main` (skipped with
  `[skip val]` in the commit message) and on PRs only with the `run-validation`
  label. These runs are expensive: never add the label without asking, and only
  when the PR can change physics results. Self-hosted runners are allowed only
  in that workflow; do not rename it

## Test files are copied into the build area

- Each `CMakeLists.txt` globs its macros, GDML and scripts and copies them to
  `build/tests/<category>/` at configure time. Tests run there, not in the
  source tree
- After editing a test file, run `make -C build` (re-copies it). After adding
  one, re-run `cmake` (the glob is evaluated only at configure time)
- Outputs land in `build/tests/<category>/`

## Writing tests

- Run remage with `${REMAGE_PYEXE}` (Python wrapper) or the `remage-cli-cpp`
  target (bare C++ executable); run Python scripts with `${PYTHONPATH}` (the
  interpreter of `build/python_venv`, despite the name)
- Chain steps (e.g. generate GDML, simulate, check/plot) with ctest fixtures:
  `FIXTURES_SETUP` / `FIXTURES_REQUIRED`
- Expected failures: `WILL_FAIL TRUE` or `PASS_REGULAR_EXPRESSION`
- Labels (`set_tests_properties(... LABELS "a;b")`):
  - `extra`: needs an optional dependency (HDF5 in most cases)
  - `mt`: multithreaded, gets all CPUs
  - `val`: produces plots for the validation report, also useful as unit test
  - `val-only`: long validation run, not a unit test
  - `vis`: Geant4 visualization
  - `flaky`: excluded when tests must pass for a release
- Plots and text dumps for the validation report must be named `*.output.*`
  (e.g. `foo.output.png`). They are uploaded as CI artifacts. At build time,
  `make sphinx-validation` copies them into the `_img/` folder of the report
  build, keeping the layout below `build/tests/`. Reference them in
  `docs/validation/*.md` as `./_img/<test-dir>/<file>.output.png`, no
  registration needed. Write a PNG next to any PDF (the report cannot show PDFs)
- Scale statistics of validation tests with the `RMG_STATS_FACTOR` environment
  variable (number of cores / 8, at least 1; override with
  `-DRMG_VALIDATION_STATS_FACTOR=`). `MPLCONFIGDIR` points at
  `tests/matplotlibrc`

## Visualization tests

To inspect a `vis` test in an interactive viewer (e.g. in `tests/confinement`):
set an interactive driver in `macros/_vis.mac` (e.g. `/vis/open OI`), replace
`_init.mac` with `_vis.mac` at the top of the test macro, then run
`remage -i -g gdml/geometry.gdml -- macros/<macro>.mac` from the build-area test
folder. Do not commit these edits.

## Python tests (`tests/python/`)

- pytest suite of the wrapper, run by ctest as `python/pytest-wrapper` (labels
  `mt;extra`)
- Single test:
  `cd build/tests/python && ../../python_venv/bin/python -m pytest test_foo.py::test_bar`.
  Rebuild first if `python/` changed
- `filterwarnings = error` in `pyproject.toml`: any new warning fails the test
- Use the `tmptestdir` fixture (`conftest.py`) for temporary output
