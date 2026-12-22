# Inner bremsstrahlung in Ar-39 decay

This section validates the simulation of inner bremsstrahlung (IB), the photon
emission that accompanies beta decay, for Ar-39. Ar-39 is a relevant background
source in rare-event searches based on liquid argon.

## Validation test

We simulate Ar-39 decays in a liquid argon sphere (radius 1 cm) at the center of
a germanium sphere (radius 5 cm), with and without the remage IB process
([`/RMG/Processes/EnableInnerBremsstrahlung`](https://remage.readthedocs.io/en/latest/rmg-commands.html#rmg-processes-enableinnerbremsstrahlung)).

### IB photon energy spectrum

We select the IB photons as the photons whose parent track is the Ar-39 nucleus.
For comparison, we also show the bremsstrahlung photons emitted by the beta
electrons, and the KUB (Knipp-Uhlenbeck-Bloch) spectrum[^hayen] averaged over
the simulated beta energies. IB is not biased here. The spectra are normalized
per decay and keV, in Bayesian-blocks bins (variable widths that follow the
statistics of the data).

```{figure} ./_img/processes/innerbrem-gamma-vertex-energy.output.png
:width: 800px
*Energy spectrum of the IB photons and of the bremsstrahlung photons of the beta
electrons from Ar-39 decays, compared with the KUB prediction for IB.*
```

The simulated IB spectrum follows the KUB prediction in shape and normalization.
remage samples the same formula, so this checks the sampling of the photon
energy and of the emission probability, not the formula itself. Both photon
spectra start at the gamma production threshold in liquid argon, 2.0 keV for the
default production cut of 0.1 mm: no photon is created below it.

### Detector signal comparison

Next, we compare the energy deposited in the germanium for simulations with and
without IB. Energy deposited within 1 mm of the germanium surfaces is discarded
(dead layer), which removes the beta electrons. To make the effect visible with
fewer simulated events, the IB probability is multiplied by 30, and so is the
bremsstrahlung probability in both simulations. The spectra are therefore not
physical rates.

```{figure} ./_img/processes/innerbrem-signal.output.png
:width: 800px
*Energy deposited in the germanium by Ar-39 decays, with and without IB, in 3
keV bins.*
```

With IB, part of the beta energy, which would otherwise be deposited in the
argon, is carried by a photon that can reach the germanium. This adds events in
the germanium. The dead layer absorbs most photons below about 60 keV, so the
excess is largest between 50 and 250 keV.

[^hayen]:
    L. Hayen et al., Rev. Mod. Phys. 90, 015008 (2018), Sec. V.
    https://doi.org/10.1103/RevModPhys.90.015008
