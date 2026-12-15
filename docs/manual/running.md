---
myst:
  html_meta:
    description: >-
      Running the remage executable: command line options (GDML files, macros,
      output file, overwrite, threads or processes, verbosity, macro
      substitutions), the built-in example simulation, parallel execution, batch
      versus interactive mode, and running from Python.
---

(manual-running)=

# Running simulations

The `remage` executable drives the simulation from the command line. A short
overview of all available options can be obtained with `remage --help`.

```console
$ remage [OPTIONS] [macros or command string...]
```

## Command line options

Typical invocations supply one or more GDML geometry files and a list of macros
to execute:

```console
$ remage -g setup.gdml -- run.mac
```

:::{note}

The `--` is required here to disambiguate since `-g` can be supplied with
multiple arguments.

:::

The most useful options include:

- `macros` – macro files or inline command strings. If the given argument is not
  an existing file it is interpreted as a newline-separated list of commands.
- `-g, --gdml-files` – include one or more GDML geometry files (see
  {ref}`manual-geometry`).
- `-o, --output-file` – detector hits output file (see {ref}`manual-output`).
- `-i, --interactive` – keep the application open after executing macros and
  present a Geant4 prompt.
- `-t, --threads` – number of worker threads to use (this cannot be combined
  with `-P/--procs`).
- `-P, --procs` – number of worker processes to use (this cannot be combined
  with `-t/--threads`).
- `--output-group` – store the whole output in the given group of the LH5 file,
  instead of its root (see {ref}`manual-output`).
- `-w, --overwrite` – overwrite an existing output file.
- `-a, --append` – add the output to an existing output file, keeping the
  objects that the run does not write (see {ref}`manual-output`).
- `-q, --quiet`/`-v, --verbose`/`-l, --log-level` – control the verbosity.
  Logging levels are `debug`, `detail`, `summary`, `warning`, `error`, `fatal`,
  and `nothing` (e.g. `-l debug`).
- `--version`/`--version-rich` – print version information and exit.
- `--list-commands` – print all remage macro commands of the installed version,
  with their parameters and the states in which they are allowed, and exit.
- `-m, --merge-output-files` – merge thread-specific output files at the end of
  execution (see {ref}`manual-output`).
- `--flat-output` – store each Geant4 step as its own row in the output (see
  {ref}`manual-output`).
- `--time-window-in-us` – time window used when reshaping hits (see
  {ref}`manual-output`).
- `-s, --macro-substitutions` – provide `key=value` pairs that will be expanded
  as Geant4 aliases in macros.

## Example simulation

`remage-example` runs a small simulation with a geometry built into remage. Use
it to check an installation, to look at the output format, or as a starting
point for your own simulation:

```console
$ remage-example -o output.lh5
```

The geometry has two identical halves. Each is a box of liquid argon (registered
as a scintillator detector) in a silicon shell (optical detector), with a
germanium box (germanium detector) and a thin lead plate (calorimeter) inside.
The built-in macro simulates 1000 decays of {sup}`42`K at rest in the liquid
argon, with optical physics on, the `Track` output scheme activated and optional
output stored (track ids, particle velocities, optical photon positions and
primary particles). The output tables are named after the detector volumes
(`stp/det1`, `stp/scint1`, `stp/optdet1`, `stp/calo1`, ...). The run takes a few
seconds.

`remage-example` accepts the same options as `remage`, except `-g`. Macros given
on the command line replace the built-in macro. To change the geometry, write it
and the macro to a directory and run them with `remage`:

```console
$ remage-example --write-inputs example/
$ remage -g example/example.gdml -o output.lh5 -- example/example.mac
```

(manual-parallel)=

## Parallel execution

_remage_ supports two ways of parallelising simulations, each with its own
advantages and limitations.

:::{admonition} In short

If memory is the limiting factor, prefer `--threads`; otherwise, try `--procs`
for better throughput. See below for important notes.

:::

The output from remage running with multiple processes or threads can be merged
as if they were written by a single remage process. This is described in
{ref}`manual-output` in more detail.

:::{warning}

Beware that the performance of the merging `--merge-output-files` together with
`--procs`/`--threads` can take a lot of time as these operations are run on a
single core at the moment.

:::

Without `--merge-output-files`, post-processing of the output files (hit
reshaping and building the time-coincidence map) runs in parallel, capped to the
number of requested processes or threads.

### Geant4 multithreading

This mode is enabled by passing `--threads INTEGER` to the command line.
_remage_ does not implement its own multithreading but delegates it to Geant4: a
single process spawns several worker threads sharing the same memory space. This
approach is memory-efficient because shared objects (such as the geometry and
the physics tables) are instantiated only once.

:::{warning}

The performance in multithreaded mode does not scale linearly with the number of
threads (see [issue #287](https://github.com/legend-exp/remage/issues/287) for
details).

:::

### Multiple processes

This mode is enabled by passing `--procs INTEGER` to the command line. It is
implemented by _remage_ itself, independently of Geant4: the Python wrapper (see
the {ref}`dev-guide` for details) launches several independent _remage_
instances, each running a single process with its own private memory. This mode
is markedly more resource-hungry, because every process carries a full memory
footprint. In exchange, it usually provides near 1:1 performance scaling up to
the number of available physical CPU cores.

As a rule of thumb, the threading mode is the better choice when memory is the
limiting resource, while the multi-processing mode gives better overall
throughput otherwise.

:::{figure} ../_img/speedup_log.png

Speedup factor of the simulated event rate as a function of the number of
parallel threads or processes, for a germanium box in liquid argon with both
volumes registered as sensitive. Primaries were 1 MeV electrons (left) and
gammas (right), generated with the general particle source without confinement,
with the same number of primaries per worker. The benchmark ran on a node with
two AMD EPYC 7763 CPUs (128 physical cores) writing to flash storage. Both modes
scale linearly at first: multi-processing slows down around the number of
physical cores, when entering the hyper-threaded regime, while multithreading
saturates earlier, at a point that depends on the setup and the primary
particle.

:::

:::{warning}

In the current design, a macro executed with multiple processes will simulate
more events than a single/multi-threaded mode with the same macro. The total
event count is increased by a factor of the number of processes. Example: with 5
processes and `/run/beamOn 1000` in the macro, _remage_ will simulate 5000
events.

:::

## Batch versus interactive mode

By default `remage` runs all specified macro commands in batch mode and then
exits. When `-i` is given, or the
<project:../rmg-commands.md#rmgmanagerinteractive> command is used in a macro, a
command prompt is opened after macro execution:

```console
$ remage -i -g setup.gdml -- run.mac
remage>
```

:::{tip}

The type of Geant4 user interface is chosen automatically, and a graphical
session might be started if `DISPLAY` is set. To always get a plain terminal
prompt, set the `G4UI_USE_TCSH` environment variable:

```console
$ G4UI_USE_TCSH=1 remage -i -g setup.gdml -- run.mac
```

:::

## Executing commands in batch mode

Inline macro commands can also be executed directly from the command line,
useful feature when generating macros on the fly (in e.g. a Python script).
Multiple commands may be separated by a newline or passed in multiple arguments:

```console
$ remage -i -g setup.gdml -- "/run/initialize \n /run/beamOn 100"
$ remage -i -g setup.gdml -- "/run/initialize" "/run/beamOn 100"
```

Macro substitutions also work with inline commands. Values are expanded where
`{name}` placeholders appear in the command string:

```console
$ remage -s EVENTS=100 -- "/run/initialize \n /run/beamOn {EVENTS}"
```

## Running from Python

The {mod}`remage` Python package provides the {func}`remage.remage_run`
function, which accepts the same options as the command line interface. This
lets you drive the simulation directly from a Python script:

```python
from remage import remage_run

exit_code, info = remage_run(
    macros="run.mac",
    gdml_files="setup.gdml",
    output="hits.lh5",
    threads=2,
    merge_output_files=True,
)
```

The returned `info` object contains metadata from the C++ executable, including
logging output and locations of temporary files.

When called from Python, the output files of a multithreaded or multi-process
run are post-processed in parallel (see {ref}`manual-parallel`) when possible.
Otherwise, for example for any script on macOS, the files are post-processed one
after the other, which is slower.
