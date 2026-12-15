from __future__ import annotations

import lh5
from remage.cli import remage_run_from_args
from remage.find_remage import find_remage_cpp


def test_example(tmptestdir):
    exe = find_remage_cpp().with_name("remage-example-cpp")
    out = tmptestdir / "example.lh5"

    ec, _ = remage_run_from_args(
        ["-o", str(out), "-w", "--rand-seed", "1"], remage_exe=exe
    )
    assert ec == 0

    tables = lh5.ls(out, "stp/")
    for det in ["det", "scint", "optdet", "calo"]:
        for i in (1, 2):
            assert f"stp/{det}{i}" in tables
            assert lh5.read_n_rows(f"stp/{det}{i}/evtid", out) > 0
    assert lh5.read_n_rows("vtx/evtid", out) == 1000
    assert lh5.read_n_rows("tracks/evtid", out) > 0

    ec, _ = remage_run_from_args(["--write-inputs", str(tmptestdir)], remage_exe=exe)
    assert ec == 0
    assert (tmptestdir / "example.gdml").exists()
    assert (tmptestdir / "example.mac").exists()
