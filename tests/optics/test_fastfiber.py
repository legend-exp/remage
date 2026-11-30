from __future__ import annotations

import time

import awkward as ak
import lh5
import matplotlib.pyplot as plt
import numpy as np
import pint
import pyg4ometry as pg4
import pygeomoptics
from _geometry import _add_dummy_sipm_surface
from pygeomtools.materials import LegendMaterialRegistry
from remage import remage_run
from scipy.optimize import curve_fit

u = pint.get_application_registry()

macro = """
/RMG/Processes/OpticalPhysics
/RMG/Processes/OpticalPhysicsFastFiber {fast}

/RMG/Geometry/RegisterDetector Optical sipm_top 1
/RMG/Geometry/RegisterDetector Optical sipm_bottom 2

/RMG/Output/ActivateOutputScheme Track

/run/initialize

/RMG/Output/Track/StoreOpticalPhotons

/RMG/Generator/Confine UnConfined

/RMG/Generator/Select GPS
/gps/position     0 0 {z0} mm
/gps/particle     opticalphoton
/gps/energy       3.1 eV
/gps/ang/type     iso

/run/beamOn {events}
"""

FIBER_LENGTH = 500  # mm
FIBER_WIDTH = 1  # mm
CLAD_WIDTH = 1.06  # mm
EVENTS = 20000
# photons with longer wavelength have been shifted in the fiber core.
SHIFTED_MIN_WL = 450  # nm


def geometry(attenuation: tuple[np.ndarray, np.ndarray] | None, velocity: float | None):
    reg = pg4.geant4.Registry()
    matreg = LegendMaterialRegistry(reg, enable_optical=False)

    lar = matreg.liquidargon
    pygeomoptics.lar.pyg4_lar_attach_rindex(lar, reg)
    world_s = pg4.geant4.solid.Box("world", 100, 100, 2000, registry=reg, lunit="mm")
    world_l = pg4.geant4.LogicalVolume(world_s, lar, "world", registry=reg)
    reg.setWorld(world_l)

    clad = matreg.pmma
    pygeomoptics.fibers.pyg4_fiber_cladding1_attach_rindex(clad, reg)
    clad_s = pg4.geant4.solid.Box(
        "cladding", CLAD_WIDTH, CLAD_WIDTH, FIBER_LENGTH, registry=reg, lunit="mm"
    )
    clad_l = pg4.geant4.LogicalVolume(clad_s, clad, "cladding", registry=reg)
    pg4.geant4.PhysicalVolume(
        [0, 0, 0], [0, 0, 0], clad_l, "cladding", world_l, registry=reg
    )

    core = matreg.ps_fibers
    pygeomoptics.fibers.pyg4_fiber_core_attach_rindex(core, reg)
    pygeomoptics.fibers.pyg4_fiber_core_attach_wls(core, reg)
    pygeomoptics.fibers.pyg4_fiber_core_attach_absorption(
        core, reg, use_geometrical_absorption=False
    )
    if attenuation is not None:
        # the "energy" axis holds the distance to the fiber end.
        core.addVecProperty("RMG_FASTFIB_ATTENUATION", *attenuation, eunit="mm")
    if velocity is not None:
        core.addConstProperty("RMG_FASTFIB_VELOCITY", f"{velocity}*mm/ns")

    core_s = pg4.geant4.solid.Box(
        "core", FIBER_WIDTH, FIBER_WIDTH, FIBER_LENGTH, registry=reg, lunit="mm"
    )
    core_l = pg4.geant4.LogicalVolume(core_s, core, "core", registry=reg)
    pg4.geant4.PhysicalVolume(
        [0, 0, 0], [0, 0, 0], core_l, "core", clad_l, registry=reg
    )

    # SiPMs directly coupled to both fiber ends.
    sipm_s = pg4.geant4.solid.Box(
        "sipm", CLAD_WIDTH, CLAD_WIDTH, 1, registry=reg, lunit="mm"
    )
    sipm_l = pg4.geant4.LogicalVolume(
        sipm_s, matreg.metal_silicon, "sipm", registry=reg
    )
    _add_dummy_sipm_surface(0, 1, reg, sipm_l)
    for name, sign in (("sipm_top", 1), ("sipm_bottom", -1)):
        pg4.geant4.PhysicalVolume(
            [0, 0, 0],
            [0, 0, sign * (FIBER_LENGTH / 2 + 0.5), "mm"],
            sipm_l,
            name,
            world_l,
            registry=reg,
        )

    return reg


def simulate(z0: float, fast: bool, attenuation=None, velocity=None):
    output = f"output-fastfiber-{'fast' if fast else 'full'}-{z0:.0f}.lh5"
    start = time.perf_counter()
    remage_run(
        macro.split("\n"),
        macro_substitutions={
            "events": EVENTS,
            "z0": z0,
            "fast": str(fast).lower(),
        },
        gdml_files=geometry(attenuation, velocity),
        output=output,
        overwrite_output=True,
        log_level="summary",
    )
    elapsed = time.perf_counter() - start

    # number of tracked photons shifted in the fiber core. With the fast transport, photons lost in
    # the fiber are discarded before they are stacked, so only the surviving ones are counted.
    tracks = lh5.read_as("tracks", output, library="ak")
    proc_wls = lh5.read("processes", output)["RMGOpWLS"].value
    n_wls = int(ak.sum(tracks.procid == proc_wls))

    res = {"runtime": elapsed, "n_wls": n_wls}
    tables = lh5.ls(output, "stp/")
    for det, d in (
        ("det001", FIBER_LENGTH / 2 - z0),
        ("det002", FIBER_LENGTH / 2 + z0),
    ):
        if f"stp/{det}" not in tables:
            res[det] = {"dist": d, "n": 0, "time": np.array([])}
            continue
        stp = lh5.read_as(f"stp/{det}", output, library="ak")
        # hits are grouped per event.
        wl = ak.flatten(stp.wavelength)
        mask = wl > SHIFTED_MIN_WL
        res[det] = {
            "dist": d,
            "n": int(ak.sum(mask)),
            "time": ak.to_numpy(ak.flatten(stp.time)[mask]),
        }
    return res


def test_fastfiber():
    # derive the table from the full simulation on one grid...
    # (with additional points close to one end, to constrain the short attenuation component;
    # each position yields a short and a long distance to the two ends).
    z_derive = np.concatenate([np.linspace(-240, 240, 9), [245, 235, 225, 215, 200]])
    # ... and validate on a shifted grid.
    z_valid = np.linspace(-210, 210, 4)

    full = {z: simulate(z, fast=False) for z in np.concatenate([z_derive, z_valid])}

    # efficiency per hemisphere: P(arrive at end | WLS photon emitted towards that end).
    # half of the shifted photons are emitted towards each end. In the full simulation, all
    # shifted photons are tracked.
    dist, eff, eff_err, t_dist, t_mean = [], [], [], [], []
    for z in z_derive:
        for det in ("det001", "det002"):
            r = full[z][det]
            dist.append(r["dist"])
            eff.append(r["n"] / (full[z]["n_wls"] / 2))
            eff_err.append(max(np.sqrt(r["n"]), 1) / (full[z]["n_wls"] / 2))
            t_dist.append(r["dist"])
            t_mean.append(np.mean(r["time"]))
    order = np.argsort(dist)
    dist_pts = np.array(dist)[order]
    eff_pts = np.array(eff)[order]
    eff_err_pts = np.array(eff_err)[order]

    # smooth the statistical noise of the derived points with a fit, to not compare the fast model
    # against the fluctuations of its own input table. For a fiber with cladding(s), the
    # attenuation curve is expected to be the sum of a short (cladding/surface modes) and a long
    # (core modes) exponential component.
    def double_exp(d, a, l_short, b, l_long):
        return a * np.exp(-d / l_short) + b * np.exp(-d / l_long)

    popt, _ = curve_fit(
        double_exp,
        dist_pts,
        eff_pts,
        sigma=eff_err_pts,
        absolute_sigma=True,
        p0=(0.05, 100, eff_pts[-1], 5000),
        bounds=([0, 1, 0, 1], [1, 1e4, 1, 1e6]),
        maxfev=20000,
    )
    dist = np.linspace(0, FIBER_LENGTH, 51)
    eff = np.clip(double_exp(dist, *popt), 0, 1)
    chi2_ndf = np.sum(((double_exp(dist_pts, *popt) - eff_pts) / eff_err_pts) ** 2) / (
        len(dist_pts) - len(popt)
    )
    print(
        f"fit: a={popt[0]:.4f} λ_short={popt[1]:.0f} mm b={popt[2]:.4f} λ_long={popt[3]:.0f} mm "
        f"χ²/ndf={chi2_ndf:.2f}"
    )

    # effective velocity along the fiber axis from the mean arrival time vs distance.
    slope, _ = np.polyfit(t_dist, t_mean, 1)
    velocity = 1 / slope  # mm/ns

    fast = {
        z: simulate(z, fast=True, attenuation=(dist, eff), velocity=velocity)
        for z in z_valid
    }

    fig, (ax, ax_t) = plt.subplots(2, 1, figsize=(6, 8))
    ax.plot(dist_pts, eff_pts, "o", c="C0", label="derived (full sim.)")
    ax.errorbar(dist_pts, eff_pts, eff_err_pts, fmt="none", c="C0")
    ax.plot(dist, eff, "-", c="C0", label="table (double-exp. fit)")

    for z in z_valid:
        for det in ("det001", "det002"):
            nf, ns = full[z][det]["n"], fast[z][det]["n"]
            # the number of WLS interactions is independent of the transport model, but only
            # available from the full simulation.
            norm_f = norm_s = full[z]["n_wls"] / 2
            d = full[z][det]["dist"]
            ef, es = nf / norm_f, ns / norm_s
            ef_err, es_err = np.sqrt(nf) / norm_f, np.sqrt(ns) / norm_s
            ax.errorbar(d, ef, ef_err, fmt="x", c="C1")
            ax.errorbar(d, es, es_err, fmt="+", c="C2")

            # efficiencies must agree within 4 sigma (combined poisson uncertainty).

            # mean arrival time agrees within 4 sigma. The spread is dominated by the exponential
            # WLS emission time profile.
            t_f, t_s = full[z][det]["time"], fast[z][det]["time"]
            tf, ts = np.mean(t_f), np.mean(t_s)
            t_sigma = np.hypot(
                np.std(t_f) / np.sqrt(len(t_f)), np.std(t_s) / np.sqrt(len(t_s))
            )
            ax_t.errorbar(d, tf, np.std(t_f) / np.sqrt(len(t_f)), fmt="x", c="C1")
            ax_t.errorbar(d, ts, np.std(t_s) / np.sqrt(len(t_s)), fmt="+", c="C2")
            print(
                f"z={z:.0f} {det} d={d:.0f} eff full={ef:.4f}±{ef_err:.4f} "
                f"fast={es:.4f}±{es_err:.4f} t full={tf:.2f} fast={ts:.2f} ±{t_sigma:.2f} ns"
            )
            assert abs(ef - es) < 4 * np.hypot(ef_err, es_err), (z, det, nf, ns)
            assert abs(tf - ts) < 4 * t_sigma, (z, det, tf, ts, t_sigma)

        # all photons surviving the fast transport are placed at the coupled SiPM and detected
        # (up to the few shifted photons below the wavelength cut).
        n_det = fast[z]["det001"]["n"] + fast[z]["det002"]["n"]
        assert 0.99 * fast[z]["n_wls"] <= n_det <= fast[z]["n_wls"], (
            z,
            fast[z]["n_wls"],
            n_det,
        )

    ax.errorbar([], [], fmt="x", c="C1", label="validation, full")
    ax.errorbar([], [], fmt="+", c="C2", label="validation, fast")
    ax.set_xlabel("distance to fiber end [mm]")
    ax.set_ylabel("transport efficiency per hemisphere")
    ax.legend()
    ax_t.set_xlabel("distance to fiber end [mm]")
    ax_t.set_ylabel("mean arrival time [ns]")
    t_full = sum(full[z]["runtime"] for z in z_valid)
    t_fast = sum(fast[z]["runtime"] for z in z_valid)
    ax_t.set_title(
        f"runtime full: {t_full:.0f} s, fast: {t_fast:.0f} s, v={velocity:.1f} mm/ns"
    )
    print(f"runtime full: {t_full:.1f} s, fast: {t_fast:.1f} s")
    fig.tight_layout()
    fig.savefig("fastfiber.output.pdf")
