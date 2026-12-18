from __future__ import annotations

import awkward as ak
import lh5
import numpy as np
import pyg4ometry as pg
import pytest
from remage import remage_run


@pytest.fixture(scope="module")
def geometry(tmp_path_factory):
    reg = pg.geant4.Registry()
    world_s = pg.geant4.solid.Box("world_s", 1, 1, 1, reg, lunit="m")
    world_l = pg.geant4.LogicalVolume(world_s, "G4_lAr", "world", reg)
    reg.setWorld(world_l)

    gdml = tmp_path_factory.mktemp("geometry") / "geometry.gdml"
    writer = pg.gdml.Writer()
    writer.addDetector(reg)
    writer.write(str(gdml))
    return str(gdml)


def _run(geometry, tmp_path, enable_ib, commands=""):
    """Simulate 300 Ar39 decays, store all tracks and return the track and process tables."""
    out = tmp_path / f"tracks_{enable_ib}.lh5"
    bias = "/RMG/Processes/InnerBremsstrahlung/BiasingFactor 50" if enable_ib else ""
    remage_run(
        macros=f"""
/RMG/Processes/EnableInnerBremsstrahlung {str(enable_ib).lower()}
/RMG/Output/ActivateOutputScheme Track
/RMG/Output/ActivateOutputScheme ParticleFilter
/run/initialize
{bias}
{commands}
/RMG/Generator/Select GPS
/gps/particle ion
/gps/ion 18 39 0
/gps/energy 0 keV
/run/beamOn 300
""",
        gdml_files=geometry,
        output=str(out),
        overwrite_output=True,
        raise_on_warning=True,
    )
    tracks = lh5.read_as("tracks", str(out), "ak")
    processes = {k: int(v.value) for k, v in lh5.read("processes", str(out)).items()}
    return tracks, processes


@pytest.fixture(scope="module")
def decay_name(geometry, tmp_path_factory):
    """Name of the radioactive decay process without inner bremsstrahlung (depends on Geant4)."""
    _, processes = _run(geometry, tmp_path_factory.mktemp("noib"), False)
    (name,) = (k for k in processes if k.startswith("Radioactiv"))
    return name


def test_name_is_kept(geometry, tmp_path, decay_name):
    tracks, processes = _run(geometry, tmp_path, True)
    assert decay_name in processes
    # IB photons are created by the decay process
    is_ib = (ak.to_numpy(tracks.particle) == 22) & (
        ak.to_numpy(tracks.procid) == processes[decay_name]
    )
    assert is_ib.sum() > 20


def test_process_commands_by_name(geometry, tmp_path, decay_name):
    tracks, _ = _run(
        geometry,
        tmp_path,
        True,
        f"/process/list Decay\n/process/inactivate {decay_name}",
    )
    # only the primary nuclei are left
    assert np.all(ak.to_numpy(tracks.parent_trackid) == 0)


def test_particle_filter_by_name(geometry, tmp_path, decay_name):
    tracks, _ = _run(
        geometry,
        tmp_path,
        True,
        f"/RMG/Output/ParticleFilter/AddParticle -12\n/RMG/Output/ParticleFilter/AddKillProcess {decay_name}",
    )
    particles = ak.to_numpy(tracks.particle)
    assert -12 not in particles
    assert (particles == 11).sum() > 0
