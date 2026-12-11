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


"""Command line interface to derive RMG_FASTFIB_ATTENUATION from a GDML geometry."""

from __future__ import annotations

import argparse
import logging
import sys
from pathlib import Path

import numpy as np
import pyg4ometry as pg4

from .. import logging as rmg_logging
from .analysis import analyze, plot, write_json
from .geometry import extract_fiber
from .simulation import HC_EV_NM, Source, scan_positions, wls_emission_spectrum

log = logging.getLogger(__name__)


def _source_positions(
    length: float, n_uniform: int, end_distances: list[float]
) -> np.ndarray:
    # keep some distance to the end faces with the uniform grid, the source has to be inside
    # the core.
    margin = min(1.0, length / 10)
    uniform = np.linspace(-length / 2 + margin, length / 2 - margin, n_uniform)
    # additional positions close to the +z end, to constrain the short attenuation component.
    near_end = [length / 2 - d for d in end_distances if 0 < d < length / 2]
    return np.unique(np.round(np.concatenate([uniform, near_end]), 6))


def _validate(args, fiber_reg, info, core_mat, res, table, positions, sim_args):
    """Compare full and fast simulation (both with the real WLS in the core)."""
    val_pos = _source_positions(info.length, args.validate, [1, 5])
    # shift the uniform validation positions between the derivation positions.
    shift = (positions[1] - positions[0]) / 2
    val_pos = np.where(val_pos < info.length / 2 - 10, val_pos + shift, val_pos)
    val_pos = np.unique(np.clip(val_pos, positions[0], positions[-1]))

    core_mat.addVecProperty("RMG_FASTFIB_ATTENUATION", *table, eunit="mm")
    if res.velocity is not None:
        core_mat.addConstProperty("RMG_FASTFIB_VELOCITY", f"{res.velocity}*mm/ns")

    kw = {
        "source": Source(energy=HC_EV_NM / args.wavelength),
        "min_wavelength": args.min_wavelength,
        **sim_args,
    }
    full = scan_positions(fiber_reg, info, val_pos, fast=False, **kw)
    fast = scan_positions(fiber_reg, info, val_pos, fast=True, **kw)
    # the number and position of the WLS interactions does not depend on the transport model,
    # but the discarded photons are not tracked with the fast model. Take them from the full
    # simulation at the same position.
    for f, s in zip(full, fast, strict=True):
        s.n_emitted = f.n_emitted
        for name, end in s.ends.items():
            end.dist = f.ends[name].dist
    return {
        "full": analyze(full, fit=False),
        "fast": analyze(fast, fit=False),
    }


def remage_fastfiber_cli(external_args: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="remage-fastfiber",
        description=(
            "Derive the RMG_FASTFIB_ATTENUATION table (and the effective velocity) for the fast "
            "WLS fiber transport from a full optical simulation of a single fiber extracted "
            "from a GDML geometry. The fiber has to be straight along its local z axis; ideal "
            "photon detectors are directly coupled to both end faces."
        ),
        allow_abbrev=False,
    )
    parser.add_argument("geometry", help="GDML file containing the fiber.")
    parser.add_argument(
        "--fiber-lv",
        required=True,
        help="name of the outermost logical volume of a single fiber (e.g. the WLS coating).",
    )
    parser.add_argument(
        "--core-lv",
        default=None,
        help="name of the fiber core logical volume. Default: the innermost volume of the "
        "chain of single concentric daughters of the fiber volume.",
    )
    parser.add_argument(
        "--medium-material",
        default=None,
        help="material surrounding the fiber. Default: material of the fiber's mother volume.",
    )
    parser.add_argument(
        "--events",
        type=int,
        default=20000,
        help="number of photons per source position.",
    )
    parser.add_argument(
        "--positions",
        type=int,
        default=15,
        help="number of uniformly spaced source positions along the fiber.",
    )
    parser.add_argument(
        "--end-distances",
        type=float,
        nargs="*",
        default=[0.2, 0.5, 2, 5, 10, 20, 40],
        help="additional source distances (mm) from one end face, to resolve the short "
        "attenuation component.",
    )
    parser.add_argument(
        "--wavelength",
        type=float,
        default=420,
        help="wavelength (nm) of the photons emitted in the core for --validate, that are "
        "shifted by the core.",
    )
    parser.add_argument(
        "--min-wavelength",
        type=float,
        default=None,
        help="for --validate, only count detected photons above this wavelength (nm) as "
        "shifted photons. Default: --wavelength + 20 nm.",
    )
    parser.add_argument(
        "--fit-min-distance",
        type=float,
        default=None,
        help="only fit points at least this distance (mm) from the end face; closer to the end "
        "face, the measured points are used in the table. Default: 5x the core width.",
    )
    parser.add_argument(
        "--table-points",
        type=int,
        default=101,
        help="number of points in the generated attenuation table.",
    )
    parser.add_argument(
        "--validate",
        type=int,
        default=0,
        metavar="N",
        help="validate the derived table: simulate photons shifted in the core (see "
        "--wavelength) at N (+2 close to the end) positions with the full and with the fast "
        "model, and add them to the plot.",
    )
    parser.add_argument(
        "--threads", type=int, default=1, help="threads per remage run."
    )
    parser.add_argument(
        "--output",
        default=None,
        help="output file stem for the json results and pdf plot. Default: fastfiber-<fiber-lv>.",
    )
    parser.add_argument(
        "--write-gdml",
        default=None,
        help="also write the extracted single-fiber geometry to this GDML file.",
    )

    args = parser.parse_args(args=external_args)
    rmg_logging.setup_log()
    logging.getLogger("pyg4ometry").setLevel(logging.WARNING)

    if args.min_wavelength is None:
        args.min_wavelength = args.wavelength + 20
    stem = args.output or f"fastfiber-{args.fiber_lv}"

    log.info("reading geometry %s", args.geometry)
    reg = pg4.gdml.Reader(args.geometry).getRegistry()
    fiber_reg, info = extract_fiber(
        reg, args.fiber_lv, args.core_lv, args.medium_material
    )
    log.info(
        "fiber %s: core %s (material %s, length %.2f mm), medium %s",
        info.fiber_lv,
        info.core_lv,
        info.core_material,
        info.length,
        info.medium_material,
    )
    core_mat = next(
        lv.material
        for lv in fiber_reg.logicalVolumeDict.values()
        if lv.name == info.core_lv
    )
    if any(k.startswith("RMG_FASTFIB") for k in getattr(core_mat, "properties", {})):
        log.warning(
            "core material already has RMG_FASTFIB_* properties, they are disabled"
        )

    if args.write_gdml:
        w = pg4.gdml.Writer()
        w.addDetector(fiber_reg)
        w.write(args.write_gdml)

    sim_args = {"events": args.events, "threads": args.threads}
    positions = _source_positions(info.length, args.positions, args.end_distances)
    # emit photons with the WLS emission spectrum of the core, i.e. as after the last shift.
    spectrum = Source(spectrum=wls_emission_spectrum(core_mat))
    results = scan_positions(
        fiber_reg, info, positions, source=spectrum, min_wavelength=0, **sim_args
    )
    if args.fit_min_distance is None:
        args.fit_min_distance = 10 * max(info.half_width)
    res = analyze(results, args.fit_min_distance)
    table = res.table(args.table_points, info.length)

    validation = None
    if args.validate > 0:
        validation = _validate(
            args, fiber_reg, info, core_mat, res, table, positions, sim_args
        )

    json_path = Path(f"{stem}.json")
    write_json(
        json_path,
        info,
        res,
        table,
        {
            **sim_args,
            "positions": positions.tolist(),
            "fit_min_distance": args.fit_min_distance,
        },
    )
    plot(Path(f"{stem}.pdf"), info, res, table, validation)

    log.info("wrote %s and %s.pdf", json_path, stem)
    if res.fit_params is not None:
        a, ls, b, ll = res.fit_params
        log.info(
            "fit: %.4f*exp(-d/%.1f mm) + %.4f*exp(-d/%.1f mm), chi2/ndf=%.2f",
            a,
            ls,
            b,
            ll,
            res.fit_chi2_ndf,
        )
    if res.velocity is not None:
        log.info("effective velocity: %.2f mm/ns", res.velocity)

    vel = (
        ""
        if res.velocity is None
        else (
            f'\nmat.addConstProperty("RMG_FASTFIB_VELOCITY", "{res.velocity:.4g}*mm/ns")'
        )
    )
    fmt = {"threshold": sys.maxsize, "separator": ", ", "max_line_width": sys.maxsize}
    print(  # noqa: T201
        "\n# attach to the fiber core material with pyg4ometry:\n"
        f"d = {np.array2string(table[0], precision=3, **fmt)}\n"
        f"eff = {np.array2string(table[1], precision=5, **fmt)}\n"
        f'mat.addVecProperty("RMG_FASTFIB_ATTENUATION", d, eff, eunit="mm"){vel}'
    )

    return 0
