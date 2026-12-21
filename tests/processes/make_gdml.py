from __future__ import annotations

import pyg4ometry as pg4
from pygeomhpges.materials import make_enriched_germanium
from pygeomtools import RemageDetectorInfo, write_pygeom

reg = pg4.geant4.Registry()

# liquid argon sphere (Ar-39 source, radius 1 cm) inside a germanium sphere
# (radius 5 cm) that absorbs most photons escaping the argon
world_s = pg4.geant4.solid.Orb("World_s", 5.1, registry=reg, lunit="cm")
world_l = pg4.geant4.LogicalVolume(world_s, "G4_Galactic", "World_L", registry=reg)
reg.setWorld(world_l)

ge_s = pg4.geant4.solid.Orb("Ge_s", 5, registry=reg, lunit="cm")
ge_l = pg4.geant4.LogicalVolume(
    ge_s, make_enriched_germanium(0.874, reg), "Ge_L", registry=reg
)
ge_pv = pg4.geant4.PhysicalVolume([0, 0, 0], [0, 0, 0], ge_l, "Ge", world_l, reg)
ge_pv.pygeom_active_detector = RemageDetectorInfo("germanium", 1)

lar_s = pg4.geant4.solid.Orb("LAr_s", 1, registry=reg, lunit="cm")
lar_l = pg4.geant4.LogicalVolume(lar_s, "G4_lAr", "LAr_L", registry=reg)
pg4.geant4.PhysicalVolume([0, 0, 0], [0, 0, 0], lar_l, "LAr", ge_l, reg)

write_pygeom(reg, "gdml/geometry.gdml")
