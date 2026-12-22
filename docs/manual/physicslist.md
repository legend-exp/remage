---
myst:
  html_meta:
    description: >-
      The remage physics list: electromagnetic, optical, hadronic and
      radioactive decay physics options, custom processes (inner bremsstrahlung,
      gamma angular correlations, neutron capture gamma cascades, wavelength
      shifting), production cuts and step limits.
---

# Physics list

_remage_ uses a custom modular physics list built on top of Geant4’s standard
physics constructors. It combines:

- Configurable **electromagnetic physics** (standard, low-energy, Livermore,
  Penelope, polarized)
- Optional **optical physics** (scintillation, Cherenkov, absorption, Rayleigh,
  WLS)
- Configurable **hadronic physics lists**, including the Geant4 high-precision
  neutron (NeutronHP) models
- **Radioactive decay** with extended control over decay time thresholds
- Multiple **custom processes**:
  - Inner bremsstrahlung for beta decay
  - Neutron capture with gamma cascades loaded from external files (MAURINA
    format)
  - Custom wavelength-shifting (WLS) optical process
- Production cuts are managed explicitly per-region, including a dedicated
  **SensitiveRegion**.

This physics list is designed and adjusted for:

- Low-energy nuclear and particle physics
- Underground or low-background experiments
- Precision gamma and beta spectroscopy
- Optical detector simulations
- Long-lived radioactive decay chains

## Electromagnetic physics

The electromagnetic physics is configurable via the
<project:../rmg-commands.md#rmgprocesseslowenergyemphysics> command.

Available options:

- `None` → `G4EmStandardPhysics`
- `Option{1,2,3,4}` → `G4EmStandardPhysics_option{1,2,3,4}`
- `Penelope` → `G4EmPenelopePhysics`
- `Livermore` → `G4EmLivermorePhysics` (**default**)
- `LivermorePolarized` → `G4EmLivermorePolarizedPhysics`

A description of the different modes can be found in the
[upstream documentation](https://geant4.web.cern.ch/documentation/dev/plg_html/PhysicsListGuide/electromagnetic/emphyslist.html).

Some additional EM features from `G4EmExtraPhysics` are always enabled:

- Synchrotron radiation
- Gamma-nuclear interactions
- Muon-nuclear interactions
- e± nuclear interactions

## Optical physics

Optical physics is optional and can be enabled by
<project:../rmg-commands.md#rmgprocessesopticalphysics>.

This option enables the following physics processes: Refraction, reflection,
scintillation, Cherenkov radiation, optical bulk absorption, Rayleigh scattering
and wavelength shifting. The wavelength shifting (WLS) is either the default
implementation or a custom WLS process.

:::{important}

Unlike any other area of physics in Geant4, enabling optical physics is not
sufficient on its own: the optical properties of the materials and surfaces
involved must also be supplied by the user as part of the geometry (see
{ref}`manual-geometry`). The
[legend-pygeom-optics](https://legend-pygeom-optics.readthedocs.io) package
provides such properties for materials used in the LEGEND experiment.

:::

Global optical settings:

- Track scintillation secondaries first
- Enable scintillation by particle type (i.e. distinguishing the emission
  spectrum and yield of different particle types)
- Boundary process invokes sensitive detectors
- The WLS emission time is sampled from an exponential profile, rather than from
  Geant4's default delta function

### Custom optical wave length shifting (WLS) process

An optional custom wavelength-shifting process {cpp:class}`RMGOpWLSProcess` is
available and enabled by default. It can be disabled with
<project:../rmg-commands.md#rmgprocessesopticalphysicsmaxonewlsphoton>, if
necessary.

It wraps the standard `G4OpWLS` process, but ensures at most one secondary
photon is produced per WLS interaction. Most materials do not emit photons with
an efficiency of 100%, but a lower WLSE. In the default optical physics of
Geant4, setting such an efficiency enables the sampling of the number of emitted
photons from a distribution Poisson(WLSE). This will lead to the emission of
multiple photons in some cases.

We perceive this to be not the case in reality, but that the number of emitted
photons should rather be distributed along Bernoulli(WLSE). The custom WLS
process ensures this assumption holds true.

### Fast transport in wavelength-shifting fibers

Tracking the photons shifted in the core of a WLS fiber to the fiber ends is
expensive: trapped photons undergo many reflections along the fiber. As the
emission after the (last) wavelength shift in the fiber core is isotropic, the
transport along the fiber can be replaced by a single transport efficiency that
depends on the distance to the fiber end.

This fast transport is enabled for all materials that have the vector material
property `RMG_FASTFIB_ATTENUATION`. It can be disabled globally with
<project:../rmg-commands.md#rmgprocessesopticalphysicsfastfiber>, e.g. to
compare with the full simulation using the same geometry.

For each photon emitted by a WLS interaction in such a material:

1. The fiber end the photon travels towards is selected from the sign of the
   local z component of its (isotropic) emission direction. The fiber axis is
   the local z axis of the volume's solid, which has to be a `G4Box` or a
   `G4Tubs`. Both end faces at $z = \pm h_z$ are possible exits.
2. With the probability $\varepsilon(d)$, linearly interpolated from
   `RMG_FASTFIB_ATTENUATION` at the distance $d$ along the axis to that end
   face, the photon is kept. Otherwise it is discarded.
3. A kept photon is moved to just inside the end face, keeping its transverse
   position. It is directed along the fiber axis, and its time is delayed by $d
   / v$. Then it is tracked normally, e.g. into the coupled SiPM.

Material properties of the fiber core material:

- `RMG_FASTFIB_ATTENUATION` (vector): The "energy" axis holds the distance $d$
  to the fiber end, the value is the probability that a photon emitted into the
  hemisphere towards this end reaches the end face. This includes both the
  trapping fraction and the attenuation along the fiber. The values are clamped
  outside of the given distance range. With pyg4ometry, the property can be set
  with `mat.addVecProperty("RMG_FASTFIB_ATTENUATION", d, eff, eunit="mm")`.
- `RMG_FASTFIB_VELOCITY` (constant, optional): The effective propagation
  velocity along the fiber axis. Defaults to $c / n(E)$ of the core material
  (`RINDEX`), i.e. the velocity of a photon travelling exactly along the axis.
  Trapped photons take longer paths, so a smaller effective velocity is usually
  more appropriate.
- `RMG_FASTFIB_CONEANGLE` (constant, optional): If set, the direction of the
  photons placed at the end face is sampled uniformly in solid angle within a
  cone of this half-angle around the fiber axis, instead of exactly along the
  axis.

The efficiency table can be derived from measurements or from a full simulation
of a single fiber with the `remage-fastfiber` tool (see
{ref}`manual-fastfiber`).

:::{warning}

This is a simplified model, which has the following limitations:

- Only straight fibers are supported. The fiber length is given by the solid of
  the volume in which the wavelength shift happens.
- Photons that are not trapped in the fiber are discarded. Light escaping the
  fiber, which could be detected elsewhere (e.g. in neighboring fibers), is not
  simulated.
- The dependence on the emission position in the fiber cross-section and on the
  wavelength of the shifted photon is neglected. The spread of the arrival time
  from different paths along the fiber is not simulated.
- Both fiber ends are treated the same way; a mirrored end can only be
  approximated by including the reflected light in the efficiency of the other
  end.

:::

## Hadronic physics

Hadronic physics can be completely disabled or configured via predefined physics
lists.

If enabled, the following processes are included:

- Hadronic elastic scattering (`G4HadronElasticPhysicsHP`)
- Optional thermal neutron scattering (`G4ThermalNeutrons`)
- Hadronic inelastic physics (selectable)
- Stopping physics (`G4StoppingPhysics`)
- Ion physics (`G4IonPhysics`)

### Hadronic Physics Options

A hadronic physics option can be selected with
<project:../rmg-commands.md#rmgprocesseshadronicphysics>. Available options are

| Option         | Description                                                   |
| -------------- | ------------------------------------------------------------- |
| `None`         | No hadronic physics (**default**)                             |
| `QGSP_BIC_HP`  | Quark-Gluon String + Binary Cascade + HP neutrons [^QGSP_BIC] |
| `QGSP_BERT_HP` | QGSP with Bertini cascade + HP neutrons [^QGSP_BERT]          |
| `FTFP_BERT_HP` | Fritiof string model + Bertini + HP neutrons [^FTFP_BERT]     |
| `Shielding`    | Optimized shielding list with HP neutrons [^Shielding]        |

The Geant4 physics reference contains descriptions of the
[Fritiof](https://geant4-userdoc.web.cern.ch/UsersGuides/PhysicsReferenceManual/html/hadronic/FTFmodel/FTFmodel.html)
and
[Bertini cascade](https://geant4-userdoc.web.cern.ch/UsersGuides/PhysicsReferenceManual/html/hadronic/BertiniCascade/index.html)
models.

High-precision neutron cross sections (NeutronHP [^NeutronHP]) is enabled when
it is included in the individual options.

:::{tip}

For cosmogenic simulations, we recommend the `Shielding` hadronic option.

:::

An addition option,
<project:../rmg-commands.md#rmgprocessesenableneutronthermalscattering>, enables
thermal scattering for low-energy neutrons.

### Gamma cascades from external files (MAURINA format)

When enabled with
<project:../rmg-commands.md#rmgprocessesusegrabmayrsgammacascades>, _remage_
replaces the standard neutron capture process (`nCapture`) with a custom one
that will generate gamma cascades for specific isotopes from external files. The
file format is based on the output of the MAURINA Hauser-Feshbach generator, as
provided by P. Grabmayr _et al._ [^Grabmayr]. For all other isotopes without a
registered override file, this process exactly behaves the same as the builtin
process.

This option is primarily intended for simulation scenarios that require
precision gamma spectroscopy following neutron capture.

:::{admonition} Physical background

The `G4NeutronHP` and the `G4PhotoEvaporation` models are not good at
reproducing experimental data [^NeutronHP], since they either didn't consider
energy conservation or do not consider the state density, producing unexpected
gammas. The MAURINA models for Ge76 and Gd are fine-tuned for these isotopes.

The MAURINA simulations (here as an example: 76Ge(n,g)) are based on estimates
of photon strength functions tuned to data from 76Ge and level densities tuned
to the range in which the complete level set is known. The gamma cascade was
sampled starting from the sampled spin state of the compound nucleus, which is
iteratively decayed according to the calculated transition probabilities until
either the metastable or the ground state is reached. For excitation levels
below the continuum edge at energy 1.56 MeV in 77Ge (critical energy), the known
discrete levels, including their spin, are used. Above this energy, the level
densities and spin distributions are used.

:::

:::{important}

The gamma cascade files are not shipped with _remage_ by default, but have to be
provided and registered by the user, per isotope. Two commands are available for
this:

- <project:../rmg-commands.md#rmggrabmayrgammacascadessetgammacascadefile>
  registers a single cascade file for an isotope, which is then used
  independently of the kinetic energy of the captured neutron.
- <project:../rmg-commands.md#rmggrabmayrgammacascadessetgammacascadefilelist>
  registers a text file listing several cascade files, each valid for a range of
  incoming neutron kinetic energies. _remage_ selects the file matching the
  neutron energy at runtime.

See [^Grabmayr] for files to use for this.

:::

## Radioactive decays

Geant4 changed the default time threshold for radioactive decays in the 11.2
minor update to 1 year. _remage_ automatically reverts this change and sets the
threshold to the old default of Geant4 before 11.2, being `1.0e+27 ns`. This
threshold can be adjusted using the built-in command
`/process/had/rdm/thresholdForVeryLongDecayTime` after `/run/initialize`.

:::{seealso}

The primary particle generation for decay chains is handled by
{ref}`generators <manual-generators-decays>`.

:::

### Gamma angular correlations

When using Geant4 11.3 or higher, the simulation of angular correlations between
gammas emitted coincident with a radioative decay are enabled. This can be
controlled by
<project:../rmg-commands.md#rmgprocessesenablegammaangularcorrelation>.

### Inner bremsstrahlung

Inner bremsstrahlung (also called internal bremsstrahlung) is a radiative
correction to beta decay where a photon is emitted along with the beta particle
and neutrino. Unlike external bremsstrahlung (which occurs when the beta
particle interacts with matter after emission), inner bremsstrahlung is emitted
directly from the nucleus during the decay process itself.

The IB photon energy spectrum is continuous, extending from zero up to the
Q-value of the decay. For Ar-39 (Q = 565 keV), the IB photons are typically soft
(low energy), with most photons below 0.5 MeV. The spectrum is calculated based
on [^innerbremsstrahlung]. The gamma production cuts are respected (see
{ref}`manual-physicslist-cuts`).

The inner bremsstrahlung process is disabled by default in _remage_. To activate
it, please use the command
<project:../rmg-commands.md#rmgprocessesenableinnerbremsstrahlung> before
`/run/initialize`.

:::{warning}

Inner bremsstrahlung is not supported in the biased radioactive decay mode
(`/process/had/rdm/analogueMC false`).

:::

## Production cuts and step limits

(manual-physicslist-cuts)=

### Production cuts

Production cuts are specified in **length units** (as usual in Geant4), and
applied per particle type (gamma, electron, positron, proton).

Two regions are supported with separate production cuts, a default region (world
volume) and a sensitive region.

```geant4
/RMG/Processes/DefaultProductionCut {LENGTH} [mm]
/RMG/Processes/SensitiveProductionCut {LENGTH} [mm]
```

:::{note}

- By default, _remage_ uses a production cut of 0.1 mm for all particle types in
  both regions. This is lower than the cuts in all upstream Geant4 physics lists
  and corresponds to a production threshold of about 175 keV for electrons and 6
  keV for gammas in germanium, as required for high-precision modeling of HPGe
  detectors, which are sensitive to the position of ionizing interactions on
  this scale.
- The energy range for production cuts is explicitly set for low energy physics
  (250 eV to 100 GeV).
- All registered detectors will be automatically added to the sensitive region.

:::

:::{note}

The default value was chosen based on a dedicated study in the
[HPGe observables section](https://legend-exp.github.io/remage/validation/{REMAGE_VERSION}/observables-ge.html)
of the validation report, which also provides guidance for choosing customized
production cuts.

:::

(manual-physicslist-steplimits)=

### Step limits

No step limit is set by default. In this case Geant4 derives the step length
from the distance to the next volume boundary, the mean free path to the next
interaction and the multiple-scattering algorithm. A maximum step length for
charged particles can be imposed separately for each volume with the
<project:../rmg-commands.md#rmggeometrysetmaxstepsize> macro command, which
accepts a regular expression to match several physical volumes at once:

```geant4
/RMG/Geometry/SetMaxStepSize 10 um germanium_.*
```

Forcing shorter steps samples the energy deposition along a track more finely,
at a cost in computing time and output volume that grows steeply with decreasing
step length.

:::{note}

Because Geant4 ends every step at a geometrical boundary, the energy attributed
to each volume is approximately correct whatever the step length. Step limits
matter where the spatial distribution of the energy deposits _within_ a volume
is important, for example where a boundary that is not a Geant4 volume boundary
is applied in post-processing, such as the transition layer at the surface of an
HPGe detector. The impact of the step limit on observables and computing cost is
quantified in the
[HPGe observables section](https://legend-exp.github.io/remage/validation/{REMAGE_VERSION}/observables-ge.html)
of the validation report.

:::

Step limits can also be attached to Geant4 regions defined in a GDML file, see
below.

### Setting production cuts and step limits via GDML

If the default setup of production cuts in _remage_ is not enough, regions with
attached productioon cuts (and optional step limits) can be defined in a GDML
file. The information is stored in a specific format in an auxiliary structure.

These region definitions can be created easily with our python tooling. For
this, refer to the documentation of this feature in the _legend-pygeom-tools_
package, see {doc}`pygeomtools:region`.

[^innerbremsstrahlung]:
    Hayen et al., in Rev. Mod. Phys. 90, 015008 (2018). doi:
    [10.1103/RevModPhys.90.015008](https://doi.org/10.1103/RevModPhys.90.015008).
    The calculation is described in detail in Section V (Radiative Correction).

[^QGSP_BIC]:
    see the "Hadronic Component" and "Related Physics Lists" sections in the
    [QGSP_BIC](https://geant4-userdoc.web.cern.ch/UsersGuides/PhysicsListGuide/html/reference_PL/QGSP_BIC.html)
    physics list docs.

[^QGSP_BERT]:
    see the "Hadronic Component" and "Related Physics Lists" sections in the
    [QGSP_BERT](https://geant4-userdoc.web.cern.ch/UsersGuides/PhysicsListGuide/html/reference_PL/QGSP_BERT.html)
    physics list docs.

[^FTFP_BERT]:
    see the "Hadronic Component" and "Related Physics Lists" sections in the
    [FTFP_BERT](https://geant4-userdoc.web.cern.ch/UsersGuides/PhysicsListGuide/html/reference_PL/FTFP_BERT.html)
    physics list docs.

[^Shielding]:
    see the "Hadronic Component" and "Related Physics Lists" sections in the
    [Shielding](https://geant4-userdoc.web.cern.ch/UsersGuides/PhysicsListGuide/html/reference_PL/Shielding.html)
    physics list docs.

[^NeutronHP]:
    https://geant4-userdoc.web.cern.ch/UsersGuides/ForApplicationDeveloper/html/TrackingAndPhysics/physicsProcess.html#high-precision-neutron-interactions-neutronhp

[^Grabmayr]:
    See calculations of P. Grabmayr with MAURINA. The data files are available
    for inclusion with the simulation:

    - Cross sections and gamma cascades in 77Ge. publication:
      [10.1140/epja/s10050-024-01336-0](https://doi.org/10.1140/epja/s10050-024-01336-0)
      and [**data file**](https://zenodo.org/records/10222545).
    - Gamma cascades in gadolinium isotopes. publication:
      [10.1140/epjc/s10052-023-11602-y](https://doi.org/10.1140/epjc/s10052-023-11602-y)
      and [**data file**](https://zenodo.org/records/7458654).
    - Other such files exist in the wild, but not in a central place.
