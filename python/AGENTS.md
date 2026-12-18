# AGENTS.md: Python wrapper conventions

Package in `python/remage/`, configured in the root `pyproject.toml`. Linted by
`ruff` (rules in `pyproject.toml`) and `mypy` through pre-commit.

## Build integration

- The wrapper is installed (not editable) into `build/python_venv` by
  `make -C build`. Rebuild after every change, or tests run the old code
- A new module must be added to `PYTHON_SOURCES` in `python/CMakeLists.txt`,
  else changes to it do not trigger a reinstall
- `remage/cpp_config.py` is generated from `cmake/cpp_config.py.in` (path of
  `remage-cpp`, C++ feature flags). Never commit it
- Messages from `remage-cpp` arrive through `ipc.py`; the message format is
  documented there. A change to the protocol needs both `src/RMGIpc.cc` and
  `ipc.py`
- Most messages are informational (e.g. paths of temporary output files for
  post-processing). Blocking messages make `remage-cpp` wait until Python has
  handled them (e.g. version check of the two halves, GDML validation as XML):
  handle new ones in `handle_ipc_message`. With `--procs`, every process has its
  own channel

## Code

- GPL license header at the top of every file, authors identified by ORCID. Same
  rules as in [`src/AGENTS.md`](../src/AGENTS.md)
- `from __future__ import annotations` in every module (enforced by ruff)
- Follow
  [scientific Python conventions](https://learn.scientific-python.org/development)
- Type annotations on all arguments and return values. Use generic argument
  types (`Sequence`, `Mapping`, `Iterable` from `collections.abc`) and specific
  return types
- Use `pathlib`, not `os.path`
- Log with `logging.getLogger("remage")` (see `logging.py`), not `print()`.
  `print()` only for CLI output that must go to stdout, with `# noqa: T201`
- Private functions (name starting with underscore) need only a one-line
  docstring
- Output tables follow the LH5 format (`lgdo`/`lh5` packages); column names
  carry their unit (`_in_<unit>`) or an `units` attribute, see
  `docs/manual/output.md`
