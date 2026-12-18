# AGENTS.md: Documentation

Sphinx (MyST Markdown) + Doxygen (C++ API, via breathe/exhale). Configured with
CMake, not a standalone `conf.py`: edit `docs/conf.py.in`.

- Build: `cmake -S . -B build -DRMG_BUILD_DOCS=ON && make -C build sphinx`
  (needs Doxygen; Python deps from the `docs` extra). Output in
  `build/docs/_build`. Sphinx runs with `--fail-on-warning`; known harmless
  warnings are filtered by regex in `docs/known-warnings.txt`
- Sources are globbed and copied to `build/docs/` at configure time: after
  adding a page or image, re-run `cmake`
- Validation report (`docs/validation/`): `make -C build sphinx-validation`,
  after running the `val` tests with `ctest`. See `developer.md` and
  [`tests/AGENTS.md`](../tests/AGENTS.md). Published at
  https://legend-exp.github.io/remage/validation for each release and for the
  `stable` container image. Not published for PRs: the HTML is a GitHub Actions
  artifact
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

## Docstrings

- Python: NumPy style (`napoleon_numpy_docstring`). Do not repeat types already
  in the annotations. Length follows complexity: internal helpers get a summary
  line and a short `Parameters` section only. Never wrap the summary line
- C++: Doxygen in headers, see [`src/AGENTS.md`](../src/AGENTS.md)
