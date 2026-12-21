from __future__ import annotations

import awkward as ak
import boost_histogram as bh
import hist
import lh5
import matplotlib.pyplot as plt
import mplhep
import numpy as np
from pygama.math.rebin import hist_bblocks
from scipy.constants import fine_structure

M_E = 510.99895  # electron mass [keV]

plt.rcParams["lines.linewidth"] = 1
plt.rcParams["font.size"] = 12
plt.rcParams["figure.figsize"] = (10, 3)


def kub_spectrum(t_beta, e_gamma):
    """KUB IB spectrum (Hayen et al. 2018) per keV, for beta kinetic and photon energies in keV."""
    w0 = t_beta / M_E + 1
    w = np.maximum(w0 - e_gamma / M_E, 1)
    p = np.sqrt(np.clip(w**2 - 1, 1e-12, None))
    phi = (
        fine_structure
        * p
        / (np.pi * e_gamma * np.sqrt(w0**2 - 1))
        * ((w**2 + w0**2) / (w0 * p) * np.log(w + p) - 2)
    )
    return np.where(w > 1, np.clip(phi, 0, None), 0)


def plot_vertex_energy():
    tracks = lh5.read_as("tracks", "track.lh5", "ak")
    n_dec = lh5.read("number_of_simulated_events", "track.lh5").value
    ebrem = lh5.read("processes/eBrem", "track.lh5").value

    pid = ak.to_numpy(tracks.particle)
    ekin = ak.to_numpy(tracks.ekin) * 1000  # keV
    # (event id, track id) pairs, as single integers
    evtid = ak.to_numpy(tracks.evtid).astype(np.int64) << 32
    trk = evtid | ak.to_numpy(tracks.trackid)
    parent = evtid | ak.to_numpy(tracks.parent_trackid)

    from_ar39 = np.isin(parent, trk[pid == 1000180390])
    beta = (pid == 11) & from_ar39
    ib = (pid == 22) & from_ar39
    brem = (
        (pid == 22) & (ak.to_numpy(tracks.procid) == ebrem) & np.isin(parent, trk[beta])
    )

    fig, ax = plt.subplots(figsize=(10, 4))
    for mask, label in [(ib, "IB"), (brem, "beta bremsstrahlung")]:
        h = hist_bblocks(ekin[mask], prebin_width=0.1)
        mplhep.histplot(
            h.values() / h.axes[0].widths / n_dec,
            h.axes[0].edges,
            yerr=False,
            ax=ax,
            label=label,
        )

    # KUB spectrum averaged over the simulated beta energies (1 keV bins)
    n_beta, t_edges = np.histogram(ekin[beta], bins=np.arange(0, 600))
    e_gamma = np.arange(ekin[ib].min(), 565, 0.5)
    kub = n_beta @ kub_spectrum(t_edges[:-1, None] + 0.5, e_gamma) / n_dec
    ax.plot(e_gamma, kub, color="k", label="IB, KUB formula")

    ax.set_xscale("log")
    ax.set_xlim(1, 600)
    ax.set_ylim(bottom=1e-8)
    ax.set_yscale("log")
    ax.set_xlabel("photon energy [keV]")
    ax.set_ylabel("photons / (keV decay)")
    ax.legend()
    fig.savefig("innerbrem-gamma-vertex-energy.output.png")
    fig.savefig("innerbrem-gamma-vertex-energy.output.pdf")


def get_histogram(detid, filename):
    """Read data and return a filled histogram."""
    data = lh5.read_as(f"hit/{detid}", filename, "ak")

    h = hist.new.Reg(100, 0, 500, name="energy [keV]").Double()
    h.fill(data.active_energy[data.active_energy > 0])
    return h


def plot_energy_comparison():
    h_IB = get_histogram("det001", "output_IB.lh5")
    h_noIB = get_histogram("det001", "output_noIB.lh5")

    h_IB_rebinned = h_IB.copy()
    h_IB_rebinned = h_IB_rebinned[bh.rebin(2)]

    h_noIB_rebinned = h_noIB.copy()
    h_noIB_rebinned = h_noIB_rebinned[bh.rebin(2)]

    diff_rebinned = h_IB - h_noIB
    diff_rebinned = diff_rebinned[bh.rebin(2)]

    # Plot the rebinned histograms
    plt.subplots(figsize=(10, 3))
    h_IB_rebinned.plot(yerr=False, label="With IB")
    h_noIB_rebinned.plot(yerr=False, label="Without IB")

    plt.ylabel("counts / 10 keV")
    plt.legend()
    plt.savefig("innerbrem-signal.output.png")
    plt.savefig("innerbrem-signal.output.pdf")

    # Plot the rebinned difference
    plt.subplots(figsize=(10, 3))
    diff_rebinned.plot(yerr=False, label="difference")
    plt.axhline(0, color="k", linestyle="--", linewidth=1)
    plt.ylabel("counts difference / 10 keV")
    plt.legend()
    plt.savefig("innerbrem-difference.output.png")
    plt.savefig("innerbrem-difference.output.pdf")


plot_vertex_energy()
plot_energy_comparison()
