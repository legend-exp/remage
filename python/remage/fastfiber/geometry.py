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

import copy
import logging
from dataclasses import dataclass

import numpy as np
import pyg4ometry as pg4

log = logging.getLogger(__name__)

SIPM_THICKNESS = 1.0  # mm


@dataclass
class FiberInfo:
    """Information on the fiber extracted from the source geometry."""

    fiber_lv: str
    core_lv: str
    core_material: str
    medium_material: str
    length: float
    """length of the fiber core along the local z axis, in mm."""
    half_width: tuple[float, float]
    """transverse half-widths of the core, in mm."""
    core_pv: str = ""
    """name of the core physical volume in the extracted geometry."""


def _find_core(fiber_lv: pg4.geant4.LogicalVolume, core_lv_name: str | None):
    """Descend the chain of concentric single daughters to the fiber core."""
    lv = fiber_lv
    while True:
        if core_lv_name is not None and lv.name == core_lv_name:
            return lv
        if len(lv.daughterVolumes) != 1:
            break
        pv = lv.daughterVolumes[0]
        if not np.allclose(pv.position.eval(), 0) or not np.allclose(
            pv.rotation.eval(), 0
        ):
            msg = f"daughter {pv.name} of {lv.name} is not placed concentrically, unrotated"
            raise ValueError(msg)
        lv = pv.logicalVolume
    if core_lv_name is not None and lv.name != core_lv_name:
        msg = f"core volume {core_lv_name} not found in the volume chain below {fiber_lv.name}"
        raise ValueError(msg)
    return lv


def _make_names_unique(top_lv: pg4.geant4.LogicalVolume) -> None:
    """Rename solids and physical volumes in the tree that share a name with another object.

    ``Registry.addVolumeRecursive`` keeps track of transferred objects by name only, so a logical
    volume that shares its name with its solid (or a physical volume with its logical volume) is
    silently not transferred.
    """
    lvs, seen = [], set()

    def walk(lv):
        if id(lv) in seen:
            return
        seen.add(id(lv))
        lvs.append(lv)
        for pv in lv.daughterVolumes:
            walk(pv.logicalVolume)

    walk(top_lv)
    lv_names = {lv.name for lv in lvs}
    solids = {id(lv.solid): lv.solid for lv in lvs}.values()
    for solid in solids:
        if solid.name in lv_names:
            solid.name = f"{solid.name}_solid"
    solid_names = {solid.name for solid in solids}
    for lv in lvs:
        for pv in lv.daughterVolumes:
            if pv.name in lv_names or pv.name in solid_names:
                pv.name = f"{pv.name}_pv"


def extract_fiber(
    reg: pg4.geant4.Registry,
    fiber_lv_name: str,
    core_lv_name: str | None = None,
    medium_material: str | None = None,
) -> tuple[pg4.geant4.Registry, FiberInfo]:
    """Build a minimal geometry with a single fiber from a (large) geometry registry.

    The fiber is placed unrotated at the origin (with its axis along z) in a volume of the
    surrounding medium. Border surfaces between the fiber and its mother in the source geometry
    are re-created. At both fiber ends, ideal photon detectors (registered as ``sipm_top`` with
    uid 1 at +z and ``sipm_bottom`` with uid 2 at -z) are directly coupled to the end faces, i.e.
    every photon reaching the end face is detected.
    """
    if fiber_lv_name not in reg.logicalVolumeDict:
        msg = f"logical volume {fiber_lv_name} not found in the geometry"
        raise ValueError(msg)
    fiber_lv = reg.logicalVolumeDict[fiber_lv_name]
    core_lv = _find_core(fiber_lv, core_lv_name)

    # find one placement of the fiber in the source geometry, to get the surrounding medium and
    # the surfaces on the outside of the fiber.
    fiber_pv = next(
        (pv for pv in reg.physicalVolumeDict.values() if pv.logicalVolume is fiber_lv),
        None,
    )
    mother_pv = None
    if fiber_pv is not None:
        mother_lv = fiber_pv.motherVolume
        mother_pv = next(
            (
                pv
                for pv in reg.physicalVolumeDict.values()
                if pv.logicalVolume is mother_lv
            ),
            None,
        )
    if medium_material is not None:
        medium_mat = reg.materialDict[medium_material]
    elif fiber_pv is not None:
        medium_mat = fiber_pv.motherVolume.material
    else:
        msg = "fiber is not placed in the geometry, the medium material has to be specified"
        raise ValueError(msg)

    outer_surfaces = []
    if fiber_pv is not None and mother_pv is not None:
        for surf in reg.surfaceDict.values():
            if "border" not in surf.type:
                continue
            if surf.physref1 is fiber_pv and surf.physref2 is mother_pv:
                outer_surfaces.append(("out", surf))
            elif surf.physref1 is mother_pv and surf.physref2 is fiber_pv:
                outer_surfaces.append(("in", surf))
    log.info(
        "found %d border surfaces between fiber %s and mother %s",
        len(outer_surfaces),
        getattr(fiber_pv, "name", None),
        getattr(mother_pv, "name", None),
    )

    fiber_ext = np.array(fiber_lv.extent(True))
    core_ext = np.array(core_lv.extent(True))
    info = FiberInfo(
        fiber_lv=fiber_lv.name,
        core_lv=core_lv.name,
        core_material=core_lv.material.name,
        medium_material=medium_mat.name,
        length=float(core_ext[1][2] - core_ext[0][2]),
        half_width=(float(core_ext[1][0]), float(core_ext[1][1])),
    )
    fiber_len = float(fiber_ext[1][2] - fiber_ext[0][2])
    if not np.isclose(fiber_len, info.length):
        log.warning(
            "fiber (%.3f mm) and core (%.3f mm) length differ", fiber_len, info.length
        )

    # build the new geometry in the source registry, then transfer only the new world tree.
    sfx = "_fastfib"
    size_xy = float(np.max(np.abs(fiber_ext[:, :2]))) * 2
    world_s = pg4.geant4.solid.Box(
        "world" + sfx, 10 * size_xy + 20, 10 * size_xy + 20, fiber_len + 20, reg, "mm"
    )
    world_lv = pg4.geant4.LogicalVolume(world_s, medium_mat, "world" + sfx, reg)
    medium_s = pg4.geant4.solid.Box(
        "medium" + sfx, 5 * size_xy + 10, 5 * size_xy + 10, fiber_len + 10, reg, "mm"
    )
    medium_lv = pg4.geant4.LogicalVolume(medium_s, medium_mat, "medium" + sfx, reg)
    medium_pv = pg4.geant4.PhysicalVolume(
        [0, 0, 0], [0, 0, 0], medium_lv, "medium" + sfx, world_lv, reg
    )
    new_fiber_pv = pg4.geant4.PhysicalVolume(
        [0, 0, 0], [0, 0, 0], fiber_lv, "fiber" + sfx, medium_lv, reg
    )

    silicon = pg4.geant4.MaterialPredefined("G4_Si", reg)
    sipm_s = pg4.geant4.solid.Box(
        "sipm" + sfx,
        2 * float(np.max(np.abs(fiber_ext[:, 0]))),
        2 * float(np.max(np.abs(fiber_ext[:, 1]))),
        SIPM_THICKNESS,
        reg,
        "mm",
    )
    sipm_lv = pg4.geant4.LogicalVolume(sipm_s, silicon, "sipm" + sfx, reg)
    for name, sign in (("sipm_top", 1), ("sipm_bottom", -1)):
        pg4.geant4.PhysicalVolume(
            [0, 0, 0],
            [0, 0, sign * (fiber_len / 2 + SIPM_THICKNESS / 2), "mm"],
            sipm_lv,
            name,
            medium_lv,
            reg,
        )

    _make_names_unique(world_lv)
    new_reg = pg4.geant4.Registry()
    new_reg.addVolumeRecursive(world_lv)
    new_reg.setWorld(world_lv.name)

    if core_lv is fiber_lv:
        info.core_pv = new_fiber_pv.name
    else:
        info.core_pv = next(
            pv.name
            for pv in new_reg.physicalVolumeDict.values()
            if pv.logicalVolume is core_lv
        )

    # ideal detector surface.
    det_surf = pg4.geant4.solid.OpticalSurface(
        "det_surf" + sfx,
        finish="polished",
        model="glisur",
        surf_type="dielectric_metal",
        value=1.0,
        registry=new_reg,
    )
    energies = np.array([0.5, 20.0])  # eV
    det_surf.addVecProperty("EFFICIENCY", energies, np.ones(2))
    det_surf.addVecProperty("REFLECTIVITY", energies, np.zeros(2))
    pg4.geant4.SkinSurface("det_surf" + sfx, sipm_lv, det_surf, new_reg)

    # re-create the fiber outer border surfaces with the new placements.
    for direction, surf in outer_surfaces:
        prop = surf.surface_property
        if prop.name not in new_reg.solidDict:
            prop = copy.copy(prop)
            new_reg.transferSolid(prop)
            for p in getattr(prop, "properties", {}).values():
                if p.name not in new_reg.defineDict:
                    new_reg.transferDefine(p)
        else:
            prop = new_reg.solidDict[prop.name]
        pv1, pv2 = (
            (new_fiber_pv, medium_pv)
            if direction == "out"
            else (medium_pv, new_fiber_pv)
        )
        pg4.geant4.BorderSurface(f"{surf.name}{sfx}", pv1, pv2, prop, new_reg)

    return new_reg, info
