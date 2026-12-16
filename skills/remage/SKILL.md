---
name: remage
description:
  Run Geant4 simulations with remage (a simulation tool for low-background
  physics experiments) and summarize the result. Covers finding remage or
  installing it in a throwaway environment (pixi, conda or a container, after
  asking), writing the macro for a GDML geometry (detector registration,
  radioactive decays or particles, vertex confinement, output options), a short
  pilot run, the full run, and a short summary of the output in chat. Use it
  whenever the user wants to simulate decays, particles or a source in a
  geometry, mentions remage, `remage-example`, a remage macro or a GDML geometry
  with Geant4, asks why a remage run fails, or wants to check that remage works,
  even if they do not say "remage".
---

# Running simulations with remage

This skill covers one task: a GDML geometry and a physics question go in, a
finished remage run and a short summary come out. The user supplies the
geometry. Do not create, edit or fix geometry files: if there is none, or it is
broken, say so and stop. Analysing the output in depth (spectra, cuts, event
building) is also out of scope: point the user to the remage docs for it.

Documentation for agents: `https://remage.readthedocs.io/en/latest/llms.txt`
(index, one Markdown page per manual section). Read the page you need instead of
guessing.

## 1. Find remage

Users often have remage already, but not active in the current shell. Check, in
this order, and stop at the first hit:

1. `command -v remage`
2. a project environment: `pixi.toml` or `pixi.lock` listing remage (run with
   `pixi run remage`), a conda `environment.yml`, or `conda env list` with a
   remage environment (run with `conda run -n NAME remage`)
3. a container image already pulled: `docker image ls legendexp/remage`, or a
   `remage*.sif` file

Then run `remage --version` and note the version and how remage is run: both go
in the summary. Use the same prefix (`pixi run`, `conda run -n NAME`, ...) for
every later command, including `remage-example`, `python` and `lh5ls`. With
containers, select the program explicitly (see the table in step 2).

This skill assumes remage 1.3 or newer (`remage-example`, `--list-commands`,
better error messages). Check for the features, not the version number
(development builds can report an older number): if `remage --list-commands`
fails, the install is older. Then recommend upgrading, with the command that
matches the install: `pixi upgrade remage` in a pixi project,
`pixi global update remage`, `conda update -c conda-forge remage`, or
`docker pull legendexp/remage:latest`. If the user prefers to keep the old
version, go on, and use the fallbacks noted below.

## 2. If remage is missing: offer a throwaway install

pip and uv cannot install remage: the PyPI package is only the Python wrapper,
without the Geant4 program. Look for these tools, in this order of preference,
and offer the first one available:

| Tool                       | Throwaway form                                                                                                                                                                                                 |
| -------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| pixi                       | `pixi exec -s "remage>=1.3" -- remage ...` (and `... -- remage-example ...`, `... -- python ...`)                                                                                                              |
| conda, mamba or micromamba | `REMAGE_ENV="${TMPDIR:-/tmp}/remage-env"`, `conda create -y -p "$REMAGE_ENV" -c conda-forge --override-channels "remage>=1.3"`, then `conda run -p "$REMAGE_ENV" remage ...`                                   |
| docker or podman           | `docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:$PWD" -w "$PWD" legendexp/remage:latest ...` runs `remage`; for other programs add `--entrypoint remage-example` (or `python`, `lh5ls`) before the image name |
| apptainer                  | `apptainer run docker://legendexp/remage:latest ...` runs `remage`; for other programs `apptainer exec docker://legendexp/remage:latest remage-example ...`                                                    |

The download is about 6 GB, mostly Geant4 data files. pixi and conda keep it in
their package cache (by default under `~/.cache` or `~/.conda`), which makes
later runs start in seconds. Check the free space there first (`df -h`): if it
is short (under about 15 GB, or a small home quota, common on clusters), ask the
user for a folder on a larger disk and set `PIXI_CACHE_DIR` or `CONDA_PKGS_DIRS`
to it.

Never install without a yes. Ask once, naming the tool, the exact command, the
size and where the files go. Example: "remage is not installed. I can run it
through pixi without installing it permanently:
`pixi exec -s "remage>=1.3" -- remage ...`. This downloads about 6 GB into
`~/.cache/rattler` (delete later with `pixi clean cache`). OK?" If no tool is
available, give the install page
(`https://remage.readthedocs.io/en/stable/manual/install.html`) and stop.

After the run, recommend a permanent install in one line, matched to what the
user has: `pixi global install "remage>=1.3"`, `pixi add "remage>=1.3"` in their
project, a conda environment, or on a cluster an image file
(`apptainer build remage.sif docker://legendexp/remage:latest`).

## 3. Check the installation

Run `remage-example -o check.lh5` first (skip on versions before 1.3, which do
not have it). It takes a few seconds and shows that remage, Geant4 data and
output work, separately from the user's inputs. Its `--help` describes what it
simulates. Delete `check.lh5` afterwards.

## 4. Pin down the simulation

You need:

- the GDML geometry file;
- which physical volumes are detectors, and their type: `Germanium` (HPGe,
  per-step data), `Scintillator` (per-step data in a scintillating medium),
  `Calorimeter` (only total energy per event), `Optical` (detected optical
  photons; needs optical surfaces in the geometry and optical physics);
- the source: a particle and energy, or an isotope (`Z A`), and where the
  vertices are (which volumes);
- the number of events, the output file and the number of threads.

List the volume names instead of reading the GDML by eye (remage strips the GDML
name suffixes, so these are the names to use):

```console
$ remage -g geometry.gdml -- $'/run/initialize\n/RMG/Geometry/PrintListOfPhysicalVolumes\n/RMG/Geometry/PrintListOfLogicalVolumes'
```

The physical volume list gives each placed volume and its logical volume. The
logical volume list adds density, mass and volume, which helps to identify
materials (lead is 11.35 g/cm3, germanium 5.32 g/cm3). For the material names,
look up `materialref` inside the `<volume>` elements of the GDML file.

Ask the user only for what changes the physics (which volumes are detectors, the
source and where it is). Choose the rest yourself and list those choices in the
summary.

## 5. Write the macro

Every command and its parameters must exist in the installed version: look them
up, never guess.

- `remage --list-commands` prints all `/RMG/` commands with parameters and
  allowed states.
- Before 1.3, read the reference for the exact version instead:
  `https://remage.readthedocs.io/en/v<VERSION>/rmg-commands.html`.
- Geant4's own commands (`/gps/`, `/run/`, `/process/`, `/random/`, ...) also
  work in remage macros. Look them up in the installed version with Geant4's
  `/control/manual <folder>`, which prints guidance, parameters, allowed values
  and states:
  `remage -q -- $'/RMG/Generator/Select GPS\n/control/manual /gps/ang/'`. Some
  folders exist only after something else ran (`/gps/` after
  `/RMG/Generator/Select GPS`). Ignore the
  `Could not find G4Region 'SensitiveRegion'` warning in such listing runs: it
  only means no detector is registered. General reference:
  https://geant4-userdoc.web.cern.ch/UsersGuides/ForApplicationDeveloper/html/Control/commands.html

Order matters. Geant4 accepts each command only in certain states: `PreInit`
means before `/run/initialize`, `Idle` means after it. A macro has these parts,
in this order:

1. Before `/run/initialize`: detector registration, output settings (output
   schemes, table naming) and physics options. Most of these work only here.
2. `/run/initialize`.
3. After it: the vertex generator (where events start, usually confinement to
   volumes), the event generator (which particles, with which energy and
   direction), extra output columns, then `/run/beamOn {N_EVENTS}` last.

Read the manual page for each part you need, from the `llms.txt` index:
`geometry` (registration), `generators`, `confinement`, `physicslist` and
`output`. Add only what the task needs: the defaults are tuned for
low-background simulations.

Detector registration and output tables:

- Only registered physical volumes record anything. Syntax:
  `/RMG/Geometry/RegisterDetector TYPE NAME UID [COPY_NR] [ALLOW_UID_REUSE] [TABLE_NAME]`.
- `NAME` is a regular expression that must match the whole physical volume name:
  `det.*` matches `det1` and `det2`, `det` matches neither. Matches are
  registered in alphabetical order with UIDs counting up from `UID`, so UIDs
  must not overlap between commands. `COPY_NR` is also a regular expression and
  defaults to `0`, so only copy number 0 is registered. For a volume placed
  several times, pass `.*` to register all copies.
- The type sets what is stored: `Germanium` (energy, position, time and distance
  to the surface of each step), `Scintillator` (the same without the distance),
  `Calorimeter` (one row per event with the total energy), `Optical` (one entry
  per detected photon, with time and wavelength).
- Table names: `stp/det` plus the UID padded to 3 digits (UID 7 gives
  `stp/det007`, UID 1001 gives `stp/det1001`). With
  `/RMG/Output/NtupleUseVolumeName true` the table takes the physical volume
  name instead (`stp/det1`), and with a shared UID (`ALLOW_UID_REUSE true`) it
  takes `TABLE_NAME`. Links by UID are always in `stp/__by_uid__/`.
- Before running, write down the tables you expect (for example, `det1` as
  Germanium with UID 1 gives `stp/det001`), and compare with the output
  afterwards.
- A detector with no hits gets no table and no link in `stp/__by_uid__`, and
  remage does not warn. A name that matches no volume only gives a warning (exit
  code 2). So a missing table means no hits only if the log has no such warning
  for that name.

Other notes:

- Always give units (`1 MeV`, `5 cm`).
- Pick the generator that fits the physics (the `generators` page: GPS for
  particles and radioactive decays, BxDecay0 for double-beta decay, cosmic
  muons, ...). If none fits, produce the vertices or kinematics externally in
  the input format remage reads (the `input` page), for example with the
  [revertex](https://revertex.readthedocs.io) package, and read them in as that
  page describes.
- Optical physics is slow. Use conditional tracking (deferring optical photons
  until the event passes a condition), see the `staging` page.
- An ion decays through its whole chain down to a stable nucleus. To stop early,
  use `/process/had/rdm/nucleusLimits aMin aMax zMin zMax`.
- Commands under `/RMG/Output/<Type>/` (extra output columns) exist only after a
  detector of that type is registered, and most need `Idle`.
- `{N_EVENTS}` is filled with `-s N_EVENTS=...` on the command line, so the
  pilot and the full run use the same macro.

## 6. Run

Pilot first, single-threaded, about 1000 events (fewer if events are slow, such
as optical physics or high-energy muons). On Linux, `/usr/bin/time -v` also
reports the memory of one remage instance (`Maximum resident set size`):

```console
$ /usr/bin/time -v remage -t 1 -w --rand-seed 1 -s N_EVENTS=1000 -g geometry.gdml -o pilot.lh5 -- run.mac > pilot.log 2>&1; echo "exit code $?"
```

Redirect to the log file as shown, then read its end. Piping into `tee` hides
remage's exit code.

- The `--` ends the list of `-g` files; it is required.
- `-w` overwrites an existing output file.
- The log ends with `average event processing time was X seconds/event`.
  Estimate the full run as `X * events / workers`. This is optimistic for
  threads (see below). If it is over about 15 minutes, tell the user the
  estimate and ask before starting.

Then the full run, with the same command, the full `N_EVENTS`, the real output
name, parallel workers and a log file. Use a different seed for every
independent run.

Threads (`-t N`) or processes (`-P N`), never both:

- `-t N`: one remage process with N Geant4 worker threads. They share the
  geometry and physics tables, so each extra thread costs little memory. The
  speed-up is below linear and stops growing at some number of threads that
  depends on the setup. `/run/beamOn` is the total number of events.
- `-P N`: N independent remage processes. The speed-up is close to linear up to
  the number of physical cores, but each process needs the full memory of the
  pilot. Each process runs the whole macro, so the total is N times
  `/run/beamOn`: set `N_EVENTS` to the total divided by N. remage derives a
  different seed for each process from `--rand-seed`.
- Choose `-P` when the memory of one instance times N fits in the free memory
  (`free -g`) with a margin, `-t` otherwise. For runs of a few minutes the
  choice hardly matters; use `-t`.
- Use at most the number of physical cores (`lscpu`: cores per socket times
  sockets), not hyper-threads, and leave a core or two free on shared machines.
- `-m` merges the per-worker files (`_t0`, `_t1`, ... or `_p0`, `_p1`, ...) into
  one. Merging runs on one core and can take long for large outputs. Without
  `-m`, the post-processing runs in parallel and the summary reads all the
  files.
- With vertices or kinematics read from a file: `-t` consumes the rows in a
  random order, while `-P` gives each process its own block of rows, so the file
  must hold N times `N_EVENTS` rows.

Exit codes: 0 success, 2 success with warnings (the output is complete; read the
warnings, they can matter), any other value is an error. An error is never a
success, even when an output file exists.

Common failures:

| Message                                                    | Cause and fix                                                                                                                                                                            |
| ---------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `Illegal command: '...'`                                   | Wrong command name, or the command is on the wrong side of `/run/initialize`, or its folder does not exist yet. Check the command list and its allowed states.                           |
| `No physical volumes names found matching pattern '...'`   | The volume name differs from the geometry (list volumes as in step 4). For `RegisterDetector` this is only a warning (exit code 2) and the detector is silently missing from the output. |
| `ENSDFSTATE.dat is not found` or other missing Geant4 data | The environment is not activated. Run through `pixi run`, `conda run` or the container, not the bare binary. For a source build, `source <geant4-prefix>/bin/geant4.sh` first.           |
| `cannot cache function ... no locator available`           | Python package folder is read-only. Set `NUMBA_CACHE_DIR` to a writable folder.                                                                                                          |
| output file exists                                         | Add `-w`, or choose another name.                                                                                                                                                        |

## 7. Summarize in chat

Check which tables exist with `lh5ls -d2 output.lh5` (it comes with remage's
Python package) and compare them with the tables you expected. Then compute a
few simple numbers with the same environment's Python, adapting this to the run
and the question:

```python
import awkward as ak, lh5, numpy as np

files = ["output.lh5"]  # all files of the run if -m was not used
n = sum(lh5.read("number_of_simulated_events", f).value for f in files)
for det in ["det001", "det002"]:
    d = lh5.read_as(f"stp/{det}", files, "ak")
    evts = np.unique(ak.to_numpy(ak.ravel(d.evtid)))
    print(det, len(d), "hits", len(evts), "events with hits", len(evts) / n)
```

Each row of a detector table is a hit (the steps in one detector within a 10 µs
window), so the event count comes from the unique `evtid` values. Energies
(`edep`) are in keV, see the units attribute. Add `--output-group` names to the
table paths if that option was used.

Then give a short summary, no file. Answer the user's question first, then a few
lines and the table:

```
**Answer:** 5.5% of the decays deposit energy in at least one germanium detector
**Simulated:** 1e5 Th-228 decays (full chain) in `source`, geometry.gdml, seed 1
**Run:** remage 1.3.0 via pixi exec, 8 threads, 2 min (830 events/s), exit code 0, no warnings
**Output:** output.lh5 (210 MB)
<per-detector numbers, as a small table>
**Rerun:** `remage -t 8 -m --rand-seed 1 -s N_EVENTS=100000 -g geometry.gdml -o output.lh5 -- run.mac`
**Choices I made:** default physics list, isotropic emission, ...
```

Keep the analysis very simple: say in one line whether the numbers look
plausible (for example, a detector next to the source with no hits is
suspicious). Do not make plots or spectra unless the user asks. If remage was
run in a throwaway environment, end with the permanent-install recommendation
from step 2.
