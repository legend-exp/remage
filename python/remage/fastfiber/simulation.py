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

import logging
import tempfile
from dataclasses import dataclass, field
from pathlib import Path

import lh5
import numpy as np
import pyg4ometry as pg4

from ..cli import remage_run
from .geometry import FiberInfo

log = logging.getLogger(__name__)

HC_EV_NM = 1239.84198


@dataclass
class Source:
    """Optical photon source in the fiber core.

    Either photons with the WLS emission spectrum of the core (``spectrum``, energies in eV and
    weights), i.e. photons as they are emitted after the last shift, or mono-energetic photons
    (``energy`` in eV) that are shifted in the core by the regular WLS process.
    """

    spectrum: tuple[np.ndarray, np.ndarray] | None = None
    energy: float | None = None

    def macro(self) -> list[str]:
        if self.spectrum is not None:
            e, w = self.spectrum
            lines = ["/gps/ene/type Arb", "/gps/hist/type arb"]
            lines += [
                f"/gps/hist/point {ei * 1e-6:.9g} {wi:.9g}"
                for ei, wi in zip(e, w, strict=True)
            ]
            lines += ["/gps/hist/inter Lin"]
            return lines
        return [f"/gps/energy {self.energy:.6f} eV"]


def wls_emission_spectrum(
    material: pg4.geant4.Material,
) -> tuple[np.ndarray, np.ndarray]:
    """WLS emission spectrum (energies in eV, weights) from the ``WLSCOMPONENT`` property."""
    props = getattr(material, "properties", {})
    if "WLSCOMPONENT" not in props:
        msg = f"core material {material.name} has no WLSCOMPONENT property"
        raise ValueError(msg)
    values = np.asarray(props["WLSCOMPONENT"].eval(), dtype=float).reshape(-1, 2)
    e, w = values[:, 0] * 1e6, values[:, 1]  # MeV -> eV
    order = np.argsort(e)
    e, w = e[order], w[order]
    # GPS needs strictly increasing energies; drop leading/trailing zero weights.
    nz = np.nonzero(w > 0)[0]
    lo, hi = max(nz[0] - 1, 0), min(nz[-1] + 1, len(w) - 1)
    return e[lo : hi + 1], w[lo : hi + 1]


@dataclass
class EndResult:
    dist: float
    """distance from the (mean) emission position to this fiber end, in mm."""
    n_hits: int
    times: np.ndarray = field(repr=False)


@dataclass
class PositionResult:
    z0: float
    n_emitted: int
    """number of photons emitted after the last wavelength shift."""
    ends: dict[str, EndResult]
    z_emit: float = np.nan
    """mean z position of the emission after the last shift."""


def write_gdml(reg: pg4.geant4.Registry, path: Path) -> None:
    writer = pg4.gdml.Writer()
    writer.addDetector(reg)
    writer.write(str(path))


def _macro(
    info: FiberInfo, z0: float, source: Source, fast: bool, events: int
) -> list[str]:
    track_output = source.spectrum is None
    lines = [
        "/RMG/Processes/OpticalPhysics",
        f"/RMG/Processes/OpticalPhysicsFastFiber {str(fast).lower()}",
        "/RMG/Geometry/RegisterDetector Optical sipm_top 1",
        "/RMG/Geometry/RegisterDetector Optical sipm_bottom 2",
    ]
    if track_output:
        lines += ["/RMG/Output/ActivateOutputScheme Track"]
    lines += ["/run/initialize"]
    if track_output:
        lines += ["/RMG/Output/Track/StoreOpticalPhotons"]
    lines += [
        "/RMG/Generator/Confine UnConfined",
        "/RMG/Generator/Select GPS",
        "/gps/particle opticalphoton",
        "/gps/ang/type iso",
        "/gps/pos/type Volume",
        "/gps/pos/shape Para",
        f"/gps/pos/centre 0 0 {z0:.6f} mm",
        f"/gps/pos/halfx {info.half_width[0]:.6f} mm",
        f"/gps/pos/halfy {info.half_width[1]:.6f} mm",
        "/gps/pos/halfz 0.0001 mm",
        f"/gps/pos/confine {info.core_pv}",
        *source.macro(),
        f"/run/beamOn {events}",
    ]
    return lines


def run_position(
    gdml: Path,
    info: FiberInfo,
    z0: float,
    *,
    source: Source,
    events: int,
    min_wavelength: float,
    fast: bool,
    threads: int,
    workdir: Path,
) -> PositionResult:
    """Run the full (or fast) optical simulation for photons emitted at `z0` in the core."""
    output = workdir / f"fastfiber-{'fast' if fast else 'full'}-{z0:.4f}.lh5"
    remage_run(
        _macro(info, z0, source, fast, events),
        gdml_files=str(gdml),
        output=str(output),
        overwrite_output=True,
        threads=threads,
        merge_output_files=threads > 1,
        log_level="warning",
    )

    n_emitted, z_emit = events, z0
    if source.spectrum is None:
        # count the photons shifted from the primary photons (first WLS generation).
        procs = lh5.read("processes", output)
        proc_wls = next(
            (procs[k].value for k in ("RMGOpWLS", "OpWLS") if k in procs), None
        )
        n_emitted, z_emit = 0, np.nan
        if proc_wls is not None and "tracks" in lh5.ls(output):
            tracks = lh5.read("tracks", output)
            sel = (tracks["procid"].nda == proc_wls) & (
                tracks["parent_trackid"].nda == 1
            )
            n_emitted = int(np.sum(sel))
            if n_emitted > 0:
                zloc = tracks["zloc"]
                z_mm = zloc.nda[sel] * (1000 if zloc.attrs.get("units") == "m" else 1)
                z_emit = float(np.mean(z_mm))

    ends = {}
    tables = lh5.ls(output, "stp/")
    for det, name, sign in (("det001", "top", 1), ("det002", "bottom", -1)):
        z_ref = z0 if np.isnan(z_emit) else z_emit
        dist = max(info.length / 2 - sign * z_ref, 0.0)
        if f"stp/{det}" not in tables:
            ends[name] = EndResult(dist, 0, np.array([]))
            continue
        stp = lh5.read(f"stp/{det}", output)
        wl = stp["wavelength"].flattened_data.nda
        t = stp["time"].flattened_data.nda
        mask = wl > min_wavelength
        ends[name] = EndResult(dist, int(np.sum(mask)), np.asarray(t[mask]))

    output.unlink(missing_ok=True)
    return PositionResult(z0, n_emitted, ends, z_emit)


def scan_positions(
    reg: pg4.geant4.Registry,
    info: FiberInfo,
    positions: np.ndarray,
    *,
    fast: bool = False,
    **kwargs,
) -> list[PositionResult]:
    with tempfile.TemporaryDirectory() as tmp_dir:
        tmp = Path(tmp_dir)
        gdml = tmp / "fiber.gdml"
        write_gdml(reg, gdml)
        results = []
        for i, z0 in enumerate(positions):
            log.info(
                "%s simulation at z=%.2f mm (%d/%d)",
                "fast" if fast else "full",
                z0,
                i + 1,
                len(positions),
            )
            results.append(
                run_position(gdml, info, z0, fast=fast, workdir=tmp, **kwargs)
            )
    return results
