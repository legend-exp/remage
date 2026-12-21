# Internal Bremsstrahlung in Ar-39 decay

This section validates the simulation of Internal Bremsstrahlung (IB) radiation
in beta decay processes, specifically for Ar-39 which is a relevant background
source in liquid argon-based rare event searches.

## Validation test

We simulate Ar-39 decays in a liquid argon sphere (radius 1 cm) at the center of
a germanium sphere (radius 5 cm), and compare simulations with and without IB
enabled in Geant4. This allows us to quantify the impact of IB on detector
observables.

### IB gamma vertex energy spectrum

First, we extract the energy spectrum of photons emitted directly from Ar-39
decays (i.e., the IB photons themselves). This is done by selecting photons
whose parent track is an Ar-39 nucleus. For comparison, we also show the
bremsstrahlung photons emitted by the beta electrons, and the KUB prediction
(the IB spectrum implemented in remage, see the reference below) averaged over
the simulated beta energies. IB is not biased here. The spectra are normalized
per decay and keV, in Bayesian-blocks bins (variable widths that follow the
statistics of the data).

```{figure} ./_img/processes/innerbrem-gamma-vertex-energy.output.png
:width: 800px
*Energy spectrum of Internal Bremsstrahlung and beta bremsstrahlung photons
from Ar-39 decay, compared with the KUB prediction for IB.*
```

&nbsp; &nbsp;

The simulated IB spectrum follows the KUB prediction in shape and normalization.

### Detector signal comparison

Next, we compare the energy deposited in the HPGe detector for simulations with
and without IB enabled. This demonstrates the observable effect of IB on
detector response. Energy deposited within 1 mm of the germanium surfaces is
discarded (dead layer), which removes the beta electrons. Here the IB and
bremsstrahlung probabilities are multiplied by 30, to make their effect visible
with fewer simulated events.

```{figure} ./_img/processes/innerbrem-signal.output.png
:width: 800px
*Comparison of energy deposited in the HPGe detector for Ar-39 decays with and
without Internal Bremsstrahlung. The spectra are rebinned to 10 keV bins for
clarity.*
```

&nbsp; &nbsp;

```{figure} ./_img/processes/innerbrem-difference.output.png
:width: 800px
*Difference in detector energy spectra (With IB - Without IB). The positive
values at low energies indicate additional events from IB photon interactions in
the detector.*
```

&nbsp; &nbsp;

The difference plot shows that including IB increases the number of low-energy
events in the detector. This is expected as the soft IB photons deposit
additional energy when they interact with the detector material. Photons below
about 40 keV are absorbed in the argon and in the dead layer, so the effect is
most pronounced between 50 and 250 keV.

For precision background modeling in low-background experiments, it is important
to enable IB in the simulation to accurately predict the detector response near
the analysis threshold.

## Reference

The spectrum is calculated based on Hayen et al., Rev. Mod. Phys. 90, 015008
(2018). https://journals.aps.org/rmp/abstract/10.1103/RevModPhys.90.015008 The
calculation is described in detail in Section V Radiative Correction.
