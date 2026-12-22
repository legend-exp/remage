from __future__ import annotations

import awkward as ak
import lh5
import numpy as np
import pyg4ometry as pg
import pytest
from remage import remage_run

# Ar39 ground-state-to-ground-state beta- Q value (ENSDF).
Q_AR39 = 0.565  # MeV
# Mass of the K39 recoil nucleus, used to convert the residual momentum of the
# IB treatment into the energy that the nucleus implicitly absorbs.
M_K39 = 39 * 931.494  # MeV


def create_geometry():
    reg = pg.geant4.Registry()
    world_s = pg.geant4.solid.Box("world_s", 200, 200, 200, reg, lunit="cm")
    world_l = pg.geant4.LogicalVolume(world_s, "G4_Galactic", "world", reg)
    reg.setWorld(world_l)

    lar_s = pg.geant4.solid.Box("lar_s", 100, 100, 100, reg, lunit="cm")
    lar_l = pg.geant4.LogicalVolume(lar_s, "G4_lAr", "lar", reg)
    pg.geant4.PhysicalVolume([0, 0, 0], [0, 0, 0], lar_l, "lar", world_l, reg)

    return reg


def _get_macro(enable_ib, n_events=300, ion="18 39 0", bias=1e6, cut="0.1 mm") -> str:
    # The default biasing factor drives the IB probability above 1 for every
    # beta: *every* decay emits an IB photon
    ib = (
        f"""
/RMG/Processes/EnableInnerBremsstrahlung true
/RMG/Processes/DefaultProductionCut {cut}
/run/initialize
/RMG/Processes/InnerBremsstrahlung/BiasingFactor {bias}
"""
        if enable_ib
        else "/RMG/Processes/EnableInnerBremsstrahlung false\n/run/initialize"
    )

    return f"""
/RMG/Manager/Logging/LogLevel error
/RMG/Output/ActivateOutputScheme Track
{ib}
/RMG/Generator/Confine Volume
/RMG/Generator/Confinement/Physical/AddVolume lar
/RMG/Generator/Select GPS
/gps/particle ion
/gps/ion {ion}
/gps/energy 0 keV
/gps/ang/type iso
/run/beamOn {n_events}
"""


def _decay_products(tmp_path, enable_ib):
    """Run a short Ar39 simulation and sum the four-momenta of the decay products.

    Returns ``(e_tot, p_tot, n_gamma)``, each with one entry per event: the total
    kinetic energy of the direct daughters of the Ar39 nucleus (beta, neutrino,
    K39 recoil and any IB photon), their total momentum, and the number of
    photons emitted directly by the decay.
    """
    gdml = tmp_path / "geometry.gdml"
    writer = pg.gdml.Writer()
    writer.addDetector(create_geometry())
    writer.write(str(gdml))

    out = tmp_path / f"tracks_{enable_ib}.lh5"
    remage_run(
        macros=_get_macro(enable_ib),
        gdml_files=str(gdml),
        output=str(out),
        overwrite_output=True,
    )

    tracks = lh5.read_as("tracks", str(out), "ak")
    evtid, trackid, parent, pid, ekin, px, py, pz = (
        ak.to_numpy(tracks[c])
        for c in (
            "evtid",
            "trackid",
            "parent_trackid",
            "particle",
            "ekin",
            "px",
            "py",
            "pz",
        )
    )

    # The primary Ar39 nuclei, and the tracks they directly created. Restricting
    # to *direct* daughters excludes everything the beta does downstream
    # (ionisation, external bremsstrahlung), which is not part of the decay
    # energy balance.
    is_ar39 = pid == 1000180390
    assert is_ar39.sum() > 0
    ar39 = set(zip(evtid[is_ar39], trackid[is_ar39], strict=True))
    is_daughter = (
        np.fromiter(
            (p in ar39 for p in zip(evtid, parent, strict=True)), bool, len(evtid)
        )
        & ~is_ar39
    )

    n_evt = evtid.max() + 1

    def _sum(w):
        return np.bincount(evtid[is_daughter], weights=w[is_daughter], minlength=n_evt)

    e_tot = _sum(ekin)
    p_tot = np.stack([_sum(c) for c in (px, py, pz)], axis=-1)
    n_gamma = np.bincount(evtid[is_daughter & (pid == 22)], minlength=n_evt)

    return e_tot, p_tot, n_gamma


@pytest.fixture(scope="module")
def with_ib(tmp_path_factory):
    return _decay_products(tmp_path_factory.mktemp("ib"), True)


@pytest.fixture(scope="module")
def without_ib(tmp_path_factory):
    return _decay_products(tmp_path_factory.mktemp("noib"), False)


def test_ib_is_actually_exercised(with_ib, without_ib):
    """The energy tests below are only meaningful if IB photons were emitted."""
    assert (with_ib[2] > 0).mean() > 0.9
    assert (without_ib[2] > 0).sum() == 0


def test_energy_is_conserved(with_ib):
    """The IB photon must be paid for by the beta, not created out of nothing.

    The kinetic energy shared among the decay products is fixed by the Q value,
    event by event, so this is an exact per-event identity.
    """
    e_tot = with_ib[0]

    assert np.ptp(e_tot) < 1e-6  # MeV
    assert e_tot.mean() == pytest.approx(Q_AR39, abs=3e-3)


def test_energy_balance_unaffected_by_ib(with_ib, without_ib):
    """IB redistributes the decay energy without changing the total."""
    assert with_ib[0].mean() == pytest.approx(without_ib[0].mean(), abs=1e-6)


def test_momentum_imbalance_is_negligible(with_ib, without_ib):
    """Without IB the decay closes in momentum exactly.

    With IB it cannot: the beta is put back on shell at the reduced kinetic
    energy, so only its direction is free and the residual momentum is left to
    the recoiling nucleus. Assert that this is a good approximation, i.e. that
    the energy the nucleus would take up is negligible against the Q value.
    """
    # the residual scale here is set by the single-precision momentum storage
    assert np.linalg.norm(without_ib[1], axis=-1).max() < 1e-5  # MeV/c

    residual = np.linalg.norm(with_ib[1], axis=-1)
    recoil = residual**2 / (2 * M_K39)
    assert recoil.max() < 1e-4  # MeV, i.e. below 100 eV and six orders under Q


def test_no_ib_from_conversion_electrons(tmp_path):
    """Cs137 beta decays mostly to Ba137m. Ba137m emits either the 661.7 keV gamma or
    a conversion electron, followed by X-rays and Auger electrons. Only the beta
    electron may radiate.
    """
    gdml = tmp_path / "geometry.gdml"
    writer = pg.gdml.Writer()
    writer.addDetector(create_geometry())
    writer.write(str(gdml))

    out = tmp_path / "tracks.lh5"
    remage_run(
        macros=_get_macro(True, n_events=2000, ion="55 137 0"),
        gdml_files=str(gdml),
        output=str(out),
        overwrite_output=True,
    )

    tracks = lh5.read_as("tracks", str(out), "ak")
    evtid, trackid, parent, pid, ekin = (
        ak.to_numpy(tracks[c])
        for c in ("evtid", "trackid", "parent_trackid", "particle", "ekin")
    )

    def _daughters(is_mother):
        mothers = set(zip(evtid[is_mother], trackid[is_mother], strict=True))
        keys = list(zip(evtid, parent, strict=True))
        return np.fromiter((k in mothers for k in keys), bool, len(keys)), keys

    # the Cs137 beta electrons still emit IB photons
    is_cs137 = pid == 1000551370
    from_cs137, _ = _daughters(is_cs137)
    assert len(set(evtid[from_cs137 & (pid == 22)])) > 0.9 * is_cs137.sum()

    # Ba137 in an excited state (last PDG digit is the isomer level)
    is_ba137m = (pid // 10 == 100056137) & (pid % 10 != 0)
    from_ba137m, keys = _daughters(is_ba137m)

    # decays with a conversion electron emit photons only from atomic relaxation,
    # whose total energy is at most the Ba K-shell binding energy
    ic_decays = {
        k for k, m, p in zip(keys, from_ba137m, pid, strict=True) if m and p == 11
    }
    assert len(ic_decays) > 50

    e_gamma = {}
    for k, m, p, e in zip(keys, from_ba137m, pid, ekin, strict=True):
        if m and p == 22 and k in ic_decays:
            e_gamma[k] = e_gamma.get(k, 0) + e
    assert max(e_gamma.values(), default=0) < 0.0375  # MeV


def _phi(w_prime, omega):
    """IB emission probability per unit photon energy, in electron masses (Hayen et al., RMP 90, 015008)."""
    w = np.maximum(w_prime - omega, 1 + 1e-12)
    p = np.sqrt(w**2 - 1)
    p_prime = np.sqrt(w_prime**2 - 1)
    phi = (
        p
        / (137.035999 * np.pi * omega * p_prime)
        * ((w**2 + w_prime**2) / (w_prime * p) * np.log(w + p) - 2)
    )
    return np.where(w_prime - omega > 1, np.clip(phi, 0, None), 0)


def test_photon_spectrum(tmp_path):
    gdml = tmp_path / "geometry.gdml"
    writer = pg.gdml.Writer()
    writer.addDetector(create_geometry())
    writer.write(str(gdml))

    bias = 10
    out = tmp_path / "tracks.lh5"
    remage_run(
        # the gamma production cut of 1 nm sets the lowest photon energy to the lower
        # edge of the production cut energy range in remage, 250 eV
        macros=_get_macro(True, n_events=10000, ion="19 42 0", bias=bias, cut="1 nm"),
        gdml_files=str(gdml),
        output=str(out),
        overwrite_output=True,
    )

    tracks = lh5.read_as("tracks", str(out), "ak")
    evtid, trackid, parent, pid, ekin = (
        ak.to_numpy(tracks[c])
        for c in ("evtid", "trackid", "parent_trackid", "particle", "ekin")
    )

    is_k42 = pid == 1000190420
    k42 = set(zip(evtid[is_k42], trackid[is_k42], strict=True))
    from_k42 = np.fromiter(
        (k in k42 for k in zip(evtid, parent, strict=True)), bool, len(evtid)
    )

    # photon energies, and initial beta energies (the IB photon takes its energy
    # from the beta), in units of the electron mass
    m_e = 0.51099895  # MeV
    n_evt = evtid.max() + 1
    is_gamma = from_k42 & (pid == 22)
    omega = ekin[is_gamma] / m_e
    t_beta = (
        np.bincount(evtid[from_k42 & (pid == 11)], ekin[from_k42 & (pid == 11)], n_evt)
        + np.bincount(evtid[is_gamma], ekin[is_gamma], n_evt)
    ) / m_e
    t_beta = t_beta[t_beta > 0]

    # expected cumulative number of photons on a fine grid in ln(omega), from the
    # gamma production cut
    log_omega = np.linspace(np.log(250e-6 / m_e), np.log(t_beta.max()), 4001)
    expected = np.zeros_like(log_omega)
    for chunk in np.array_split(t_beta, len(t_beta) // 500 + 1):
        f = np.exp(log_omega) * _phi(chunk[:, None] + 1, np.exp(log_omega))
        f = f.sum(axis=0) * bias
        expected[1:] += np.cumsum(0.5 * (f[1:] + f[:-1]) * np.diff(log_omega))

    n_exp = expected[-1]
    assert len(omega) == pytest.approx(n_exp, abs=4 * np.sqrt(n_exp))

    # spectrum shape: chi-square over bins equally spaced in ln(omega)
    edges = log_omega[::250]
    n_obs = np.histogram(np.log(omega), bins=edges)[0]
    n_bin = np.diff(expected[::250])
    ok = n_bin > 10
    chi2 = np.sum((n_obs[ok] - n_bin[ok]) ** 2 / n_bin[ok])
    ndf = ok.sum()
    assert chi2 < ndf + 5 * np.sqrt(2 * ndf)
