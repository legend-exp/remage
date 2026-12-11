from __future__ import annotations

import itertools
import json
from pathlib import Path

import numpy as np
import pint
import pyg4ometry as pg4
import pygeomoptics
from pygeomtools.materials import LegendMaterialRegistry
from remage.fastfiber.cli import remage_fastfiber_cli

u = pint.get_application_registry()

FIBER_LENGTH = 500  # mm


def build_fiber_geometry(path: str) -> None:
    """Geometry similar to the LEGEND fiber modules.

    Fibers with a TPB coating, two claddings and a WLS core, placed rotated in a LAr volume, with
    border surfaces between the coating and the LAr.
    """
    reg = pg4.geant4.Registry()
    matreg = LegendMaterialRegistry(reg, enable_optical=False)

    lar = matreg.liquidargon
    pygeomoptics.lar.pyg4_lar_attach_rindex(lar, reg)
    world_s = pg4.geant4.solid.Box("world", 3000, 3000, 3000, reg, "mm")
    world_l = pg4.geant4.LogicalVolume(world_s, lar, "world", reg)
    reg.setWorld(world_l)
    cav_s = pg4.geant4.solid.Box("cavity", 2000, 2000, 2000, reg, "mm")
    cav_l = pg4.geant4.LogicalVolume(cav_s, lar, "cavity", reg)
    cav_pv = pg4.geant4.PhysicalVolume(
        [0, 0, 0], [0, 0, 0], cav_l, "cavity", world_l, reg
    )

    core, cl1, cl2, tpb = (
        matreg.ps_fibers,
        matreg.pmma,
        matreg.pmma_out,
        matreg.tpb_on_fibers,
    )
    pygeomoptics.fibers.pyg4_fiber_core_attach_rindex(core, reg)
    pygeomoptics.fibers.pyg4_fiber_core_attach_wls(core, reg)
    pygeomoptics.fibers.pyg4_fiber_core_attach_absorption(
        core, reg, use_geometrical_absorption=False
    )
    pygeomoptics.fibers.pyg4_fiber_cladding1_attach_rindex(cl1, reg)
    pygeomoptics.fibers.pyg4_fiber_cladding2_attach_rindex(cl2, reg)
    pygeomoptics.tpb.pyg4_tpb_attach_rindex(tpb, reg)

    # note: solids, logical and physical volumes share their names, as in legend-pygeom-l1000.
    dims = [
        ("fiber_coating", tpb, 1.002),
        ("fiber_cl2", cl2, 1.0),
        ("fiber_cl1", cl1, 0.92),
        ("fiber_core", core, 0.88),
    ]
    lvs = [
        pg4.geant4.LogicalVolume(
            pg4.geant4.solid.Box(name, d, d, FIBER_LENGTH, reg, "mm"), mat, name, reg
        )
        for name, mat, d in dims
    ]
    for mother, daughter in itertools.pairwise(lvs):
        pg4.geant4.PhysicalVolume(
            [0, 0, 0], [0, 0, 0], daughter, daughter.name, mother, reg
        )

    surf = pg4.geant4.solid.OpticalSurface(
        "surface_lar_to_tpb",
        finish="ground",
        model="unified",
        surf_type="dielectric_dielectric",
        value=0.3,
        registry=reg,
    )
    for i, (x, rot) in enumerate([(100, [0.3, 0, 1.0]), (200, [0, 0, 0])]):
        pv = pg4.geant4.PhysicalVolume(
            rot, [x, 0, 50, "mm"], lvs[0], f"fiber_{i}", cav_l, reg
        )
        pg4.geant4.BorderSurface(f"bsurface_lar_tpb_fiber_{i}", cav_pv, pv, surf, reg)
        pg4.geant4.BorderSurface(f"bsurface_tpb_lar_fiber_{i}", pv, cav_pv, surf, reg)

    writer = pg4.gdml.Writer()
    writer.addDetector(reg)
    writer.write(path)


def test_fastfiber_cli():
    build_fiber_geometry("fastfiber-cli-input.gdml")

    ret = remage_fastfiber_cli(
        [
            "fastfiber-cli-input.gdml",
            "--fiber-lv",
            "fiber_coating",
            "--events",
            "10000",
            "--positions",
            "8",
            "--validate",
            "4",
            "--output",
            "fastfiber-cli.output",
            "--write-gdml",
            "fastfiber-cli-extracted.gdml",
        ]
    )
    assert ret == 0

    res = json.loads(Path("fastfiber-cli.output.json").read_text())

    assert res["fiber"]["core_lv"] == "fiber_core"
    assert res["fiber"]["core_material"] == "ps_fibers"
    assert np.isclose(res["fiber"]["length_in_mm"], FIBER_LENGTH)
    assert res["fit"] is not None
    assert res["velocity_in_mm_per_ns"] > 0

    table = res["RMG_FASTFIB_ATTENUATION"]
    eff = np.array(table["efficiency"])
    assert np.all((eff >= 0) & (eff <= 1))

    # the outer border surfaces must be carried over to the extracted geometry.
    gdml = Path("fastfiber-cli-extracted.gdml").read_text()
    assert gdml.count("<bordersurface") == 2
    assert 'surfaceproperty="surface_lar_to_tpb"' in gdml
