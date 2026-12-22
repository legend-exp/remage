from __future__ import annotations

import awkward as ak
import hist
import lh5
import matplotlib.pyplot as plt
import mplhep
import numpy as np
from innerbrem_spectrum import ib_spectrum
from pygama.math.rebin import hist_bblocks

M_E = 510.99895  # electron mass [keV]

plt.rcParams["lines.linewidth"] = 1
plt.rcParams["font.size"] = 12
plt.rcParams["figure.figsize"] = (10, 3)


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
    for mask, label in [(brem, "beta bremsstrahlung"), (ib, "IB")]:
        h = hist_bblocks(ekin[mask], prebin_width=0.1)
        mplhep.histplot(
            h.values() / h.axes[0].widths / n_dec,
            h.axes[0].edges,
            yerr=False,
            ax=ax,
            label=label,
        )

    # IB spectrum averaged over the simulated beta energies (1 keV bins). Ar39 decays to K39.
    n_beta, t_edges = np.histogram(ekin[beta], bins=np.arange(0, 600))
    e_gamma = np.arange(ekin[ib].min(), 565, 0.5)
    w_prime = (t_edges[:-1, None] + 0.5) / M_E + 1
    spec = n_beta @ ib_spectrum(w_prime, e_gamma / M_E, 19) / M_E / n_dec
    ax.plot(e_gamma, spec, "k-", label="IB, model")

    ax.set_xscale("log")
    ax.set_xlim(1, 600)
    ax.set_ylim(1e-8, 1e-2)
    ax.set_yscale("log")
    ax.set_xlabel("photon energy [keV]")
    ax.set_ylabel("photons / (keV decay)")
    ax.legend()
    fig.savefig("innerbrem-gamma-vertex-energy.output.png")
    fig.savefig("innerbrem-gamma-vertex-energy.output.pdf")


def get_histogram(detid, filename):
    """Read data and return a filled histogram."""
    data = lh5.read_as(f"hit/{detid}", filename, "ak")

    h = hist.new.Reg(190, 0, 570, name="energy [keV]").Double()
    h.fill(data.active_energy[data.active_energy > 0])
    return h


def plot_energy_comparison():
    h_IB = get_histogram("det001", "output_IB.lh5")
    h_noIB = get_histogram("det001", "output_noIB.lh5")

    plt.subplots(figsize=(10, 3))
    h_IB.plot(yerr=False, label="With IB")
    h_noIB.plot(yerr=False, label="Without IB")
    plt.ylabel("counts / 3 keV")
    plt.legend()
    plt.savefig("innerbrem-signal.output.png")
    plt.savefig("innerbrem-signal.output.pdf")


plot_vertex_energy()
plot_energy_comparison()
