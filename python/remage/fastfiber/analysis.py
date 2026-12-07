# Copyright (C) 2026 Manuel Huber <https://orcid.org/0009-0000-5212-2999>
#
# This program is free software: you can redistribute it and/or modify it under
# the terms of the GNU General Public License as published by the Free Software
# Foundation, either version 3 of the License, or (at your option) any later
# version.
#
# This program is distributed in the hope that it will be useful, but WITHOUT
# ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
# FOR A PARTICULAR PURPOSE.  See the GNU General Public License for more
# details.
#
# You should have received a copy of the GNU General Public License along with
# this program.  If not, see <https://www.gnu.org/licenses/>.


from __future__ import annotations

import json
import logging
from dataclasses import dataclass
from pathlib import Path

import numpy as np
from scipy.optimize import curve_fit

from .geometry import FiberInfo
from .simulation import PositionResult

log = logging.getLogger(__name__)


def double_exp(d, a, l_short, b, l_long):
    """Attenuation model with a short (cladding/surface modes) and a long (core modes) component."""
    return a * np.exp(-d / l_short) + b * np.exp(-d / l_long)


@dataclass
class AttenuationResult:
    dist: np.ndarray
    eff: np.ndarray
    eff_err: np.ndarray
    mean_time: np.ndarray
    mean_time_err: np.ndarray
    fit_min_distance: float
    fit_params: np.ndarray | None
    fit_chi2_ndf: float | None
    velocity: float | None
    """effective velocity along the fiber axis, in mm/ns."""

    def table(self, n_points: int, length: float) -> tuple[np.ndarray, np.ndarray]:
        """Attenuation table.

        Below the minimum fit distance (near-field of the end face, where also untrapped light
        directly reaches the end face), the measured points are used (averaged per distance);
        above, the double-exponential fit. Without a successful fit, only the measured points
        are used.
        """
        d_pts, inv = np.unique(np.round(self.dist, 6), return_inverse=True)
        w = 1 / self.eff_err**2
        e_pts = np.bincount(inv, w * self.eff) / np.bincount(inv, w)
        if self.fit_params is None:
            return d_pts, e_pts

        near = d_pts < self.fit_min_distance
        d_fit = np.linspace(self.fit_min_distance, length, n_points)
        d = np.concatenate([d_pts[near], d_fit])
        e = np.concatenate([e_pts[near], double_exp(d_fit, *self.fit_params)])
        return d, np.clip(e, 0, 1)


def efficiency_points(results: list[PositionResult]):
    """Transport efficiency per hemisphere for each source position and fiber end.

    This is the probability that a photon emitted into the hemisphere towards a fiber end
    reaches this end face, i.e. the definition of ``RMG_FASTFIB_ATTENUATION``.
    """
    rows = []
    for r in results:
        if r.n_emitted == 0:
            log.warning("no shifted photons at z=%.2f mm", r.z0)
            continue
        norm = r.n_emitted / 2
        for end in r.ends.values():
            t = end.times
            rows.append(
                (
                    end.dist,
                    end.n_hits / norm,
                    max(np.sqrt(end.n_hits), 1) / norm,
                    np.mean(t) if len(t) else np.nan,
                    np.std(t) / np.sqrt(len(t)) if len(t) > 1 else np.nan,
                )
            )
    rows = np.array(sorted(rows))
    return rows.T


def analyze(
    results: list[PositionResult], fit_min_distance: float = 0, fit: bool = True
) -> AttenuationResult:
    dist, eff, eff_err, t_mean, t_err = efficiency_points(results)

    fit_params, chi2_ndf = None, None
    sel = dist >= fit_min_distance
    if not fit:
        pass
    elif np.sum(sel) > 4:
        d_f, e_f, s_f = dist[sel], eff[sel], eff_err[sel]
        try:
            popt, _ = curve_fit(
                double_exp,
                d_f,
                e_f,
                sigma=s_f,
                absolute_sigma=True,
                p0=(max(e_f[0] - e_f[-1], 1e-3), 50, e_f[-1], 5 * max(d_f)),
                bounds=([0, 0.1, 0, 1], [1, 1e4, 1, 1e7]),
                maxfev=50000,
            )
            fit_params = popt
            chi2_ndf = float(
                np.sum(((double_exp(d_f, *popt) - e_f) / s_f) ** 2)
                / max(len(d_f) - 4, 1)
            )
        except (RuntimeError, ValueError) as e:
            log.warning("double-exponential fit failed: %s", e)
    else:
        log.warning("not enough points above %.2f mm for the fit", fit_min_distance)

    velocity = None
    ok = np.isfinite(t_mean) & np.isfinite(t_err) & (t_err > 0)
    if np.sum(ok) >= 3:
        slope, _ = np.polyfit(dist[ok], t_mean[ok], 1, w=1 / t_err[ok])
        if slope > 0:
            velocity = float(1 / slope)

    return AttenuationResult(
        dist,
        eff,
        eff_err,
        t_mean,
        t_err,
        fit_min_distance,
        fit_params,
        chi2_ndf,
        velocity,
    )


def write_json(
    path: Path, info: FiberInfo, res: AttenuationResult, table, args: dict
) -> None:
    data = {
        "fiber": {
            "fiber_lv": info.fiber_lv,
            "core_lv": info.core_lv,
            "core_material": info.core_material,
            "medium_material": info.medium_material,
            "length_in_mm": info.length,
        },
        "settings": args,
        "points": {
            "distance_in_mm": res.dist.tolist(),
            "efficiency": res.eff.tolist(),
            "efficiency_err": res.eff_err.tolist(),
            "mean_time_in_ns": [
                None if np.isnan(x) else x for x in res.mean_time.tolist()
            ],
        },
        "fit": None
        if res.fit_params is None
        else {
            "model": "a*exp(-d/l_short) + b*exp(-d/l_long)",
            "min_distance_in_mm": res.fit_min_distance,
            "a": res.fit_params[0],
            "l_short_in_mm": res.fit_params[1],
            "b": res.fit_params[2],
            "l_long_in_mm": res.fit_params[3],
            "chi2_ndf": res.fit_chi2_ndf,
        },
        "velocity_in_mm_per_ns": res.velocity,
        "RMG_FASTFIB_ATTENUATION": {
            "distance_in_mm": table[0].tolist(),
            "efficiency": table[1].tolist(),
        },
    }
    path.write_text(json.dumps(data, indent=2))


def plot(
    path: Path,
    info: FiberInfo,
    res: AttenuationResult,
    table,
    validation: dict[str, AttenuationResult] | None = None,
) -> None:
    import matplotlib as mpl

    mpl.use("Agg")
    import matplotlib.pyplot as plt

    fig, (ax, ax_t) = plt.subplots(2, 1, figsize=(7, 9), layout="constrained")
    ax.errorbar(res.dist, res.eff, res.eff_err, fmt="o", ms=3, label="full simulation")
    ax.plot(*table, "-", label="RMG_FASTFIB_ATTENUATION")
    ax.axvline(res.fit_min_distance, ls=":", c="gray", label="fit range start")
    if res.fit_params is not None:
        a, ls, b, ll = res.fit_params
        ax.set_title(
            f"{info.fiber_lv}: {a:.3f}·exp(-d/{ls:.0f} mm) + {b:.3f}·exp(-d/{ll:.0f} mm), "
            f"χ²/ndf={res.fit_chi2_ndf:.2f}",
            fontsize="small",
        )
    ax_t.errorbar(
        res.dist,
        res.mean_time,
        res.mean_time_err,
        fmt="o",
        ms=3,
        label="full (no WLS delay)",
    )
    if res.velocity is not None:
        ok = np.isfinite(res.mean_time)
        offset = np.average(
            res.mean_time[ok] - res.dist[ok] / res.velocity,
        )
        ax_t.plot(
            table[0],
            offset + table[0] / res.velocity,
            "-",
            label=f"v = {res.velocity:.1f} mm/ns",
        )
    if validation is not None:
        for (label, val), fmt in zip(validation.items(), ("+", "x"), strict=False):
            ax.errorbar(
                val.dist,
                val.eff,
                val.eff_err,
                fmt=fmt,
                ms=6,
                label=f"validation: {label}",
            )
            ax_t.errorbar(
                val.dist, val.mean_time, val.mean_time_err, fmt=fmt, ms=6, label=label
            )
    ax.set_xscale("log")
    ax.set_xlabel("distance to fiber end [mm]")
    ax.set_ylabel("transport efficiency per hemisphere")
    ax.legend()
    ax_t.set_xlabel("distance to fiber end [mm]")
    ax_t.set_ylabel("mean arrival time [ns]")
    ax_t.legend()
    fig.savefig(path)
    plt.close(fig)
