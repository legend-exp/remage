# AGENTS.md: Documentation

Sphinx (MyST Markdown) + Doxygen (C++ API, via breathe/exhale). Configured with
CMake, not a standalone `conf.py`: edit `docs/conf.py.in`.

- Build: `cmake -S . -B build -DRMG_BUILD_DOCS=ON && make -C build sphinx`
  (needs Doxygen; Python deps from the `docs` extra). Output in
  `build/docs/_build`. Sphinx runs with `--fail-on-warning`; known harmless
  warnings are filtered by regex in `docs/known-warnings.txt`
- Sources are globbed and copied to `build/docs/` at configure time: after
  adding a page or image, re-run `cmake`
- Validation report: see below
- `rmg-commands.md` is generated (`make -C build remage-doc-dump`), never edit
  it
- Read the Docs also publishes `llms.txt` and a Markdown copy of each page for
  agents (`sphinx-llm`, set in `conf.py.in`)

## Structure

- `index.md`: landing page and top-level toctrees
- `tutorial.md`: first simulation, step by step
- `manual/`: user manual, toctree in `manual/index.md`
- `developer.md`: developer guide
- `validation/`: validation report, separate Sphinx project
- `_extensions/`: custom lexers (`remage`, `geant4`) and the warnings filter
- API reference (`api/`) is generated from docstrings and Doxygen comments; do
  not write it by hand

## Conventions

- All docs live on Read the Docs: no new READMEs or wiki pages
- Start each page (except `validation/`) with the MyST front matter
  `myst: html_meta: description:` (one or two sentences, used by search engines
  and `llms.txt`). Copy it from an existing page
- Every new page goes in a toctree, else the build fails on the warning
- Colon fences (`:::`) for directives such as admonitions. Put an empty line
  after the opening and before the closing `:::`, else `prettier` (which wraps
  prose at 80 columns) re-wraps and breaks the rendering. A pre-commit hook
  rejects `:::` not on its own line
- Directive options (e.g. `:class:` of a custom-title `{admonition}`): put
  `<!-- prettier-ignore -->` on the line before the `:::` opening, else
  `prettier` joins them to the title line
- Definition lists: blank line between term and `: definition`, else `prettier`
  joins them
- Always set the language of code blocks: `console` for shell commands (prompt
  `$`), `geant4` for macro files, `remage` for the interactive remage prompt
- Math: MyST `dollarmath` is on (`$...$`, `$$...$$`)
- Headings up to level 3 get implicit anchors (`myst_heading_anchors = 3`), but
  prefer explicit cross-reference targets (`(label)=`). Macro commands:
  `<project:../rmg-commands.md#rmgoutputactivateoutputscheme>`. C++ API:
  `{cpp:class}`RMGHardware``, `{cpp:func}`RMGHardware::RegisterDetector``.
  Python and other packages: Sphinx roles and Intersphinx (mappings in
  `conf.py.in`)
- Admonitions for important messages to users
- Keep details in docstrings/Doxygen comments and link them from the manual,
  instead of repeating them
- When behaviour changes, document the new behaviour only; do not mention the
  old one
- When a feature in remage was prompted by a specific downstream user (e.g. a
  LEGEND workflow), do not mention that user

## Validation report (`docs/validation/`)

- Purpose: check the physics results of remage against a reference, with plots
  that a person inspects. Unit tests check that the code works; validation tests
  check that the physics is right. References in use:
  - measured data (`gespectrum`: HADES Th-228 spectrum)
  - reference tables (`nist`: NIST ESTAR stopping powers and ranges)
  - theory or analytic expectations (`gammacorr`, `processes-ib`)
  - other codes and literature (`muon_physics`: FLUKA)
  - Geant4 default vs remage implementation (`neutrons`: `nCapture` vs
    `RMGnCapture`)
  - effect of remage options on observables (`observables-ge`, `performance`)
- Add or extend a validation test when a change can alter physics results: a
  physics process or physics-list option, a generator, vertex sampling, output
  post-processing that changes observables. Extend an existing page when the
  topic fits
- Test side: ctest tests labelled `val` (`val-only` if too long for the unit
  test run) write `*.output.png` plots, see
  [`tests/AGENTS.md`](../tests/AGENTS.md). Scale statistics with
  `RMG_STATS_FACTOR`
- Page side: one Markdown page per topic, listed in the toctree of
  `docs/validation/index.md`. State what is tested and why, the setup (geometry,
  source, physics options, statistics), the reference with citations (footnotes
  `[^key]`), the figures, the expected agreement and the known limitations (in
  an admonition). No front matter on these pages
- Build locally: run the `val` tests with `ctest -L val`, then
  `make -C build sphinx-validation` (output in `build/docs/validation/_build`).
  `versioninfo.md` records the software versions
- CI (`validation.yml`, see [`tests/AGENTS.md`](../tests/AGENTS.md)) builds it
  in the `remage-base:stable` container. Published at
  https://legend-exp.github.io/remage/validation: `latest` for pushes to `main`,
  `<tag>` for releases. For PRs, the HTML is a GitHub Actions artifact

## Docstrings

- Python: NumPy style (`napoleon_numpy_docstring`). Do not repeat types already
  in the annotations. Length follows complexity: internal helpers get a summary
  line and a short `Parameters` section only. Never wrap the summary line
- C++: Doxygen in headers, see [`src/AGENTS.md`](../src/AGENTS.md)
