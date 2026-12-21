# Copyright (C) 2025 Manuel Huber <https://orcid.org/0009-0000-5212-2999>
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

import argparse
import contextlib
import logging
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time
from collections.abc import Mapping, Sequence
from pathlib import Path
from typing import TYPE_CHECKING

if TYPE_CHECKING:
    import pyg4ometry.geant4 as g4

from . import logging as rmg_logging
from . import post_proc as post_proc_module
from . import utils
from ._version import __version__
from .find_remage import find_remage_cpp
from .ipc import IpcResult, ipc_thread_fn
from .post_proc import post_proc


def _run_remage_cpp(
    args: Sequence[str] | None = None,
    is_cli: bool = False,
    num_procs: int | None = 0,
    remage_exe: Path | None = None,
    internal_args: Sequence[str] = (),
) -> tuple[list[int], list[signal.Signals | None], IpcResult]:
    """run the remage-cpp executable and return the exit code as seen in bash.

    ``internal_args`` are passed to remage-cpp in addition to ``args``, and may
    contain internal options that users are not allowed to pass.
    """
    logger = logging.getLogger("remage")

    remage_exe = remage_exe or find_remage_cpp()

    # open pipe for IPC C++ -> python.
    pipe_i_r, pipe_i_w = os.pipe()
    os.set_inheritable(pipe_i_r, False)
    os.set_inheritable(pipe_i_w, True)

    if args is None:
        argv = list(sys.argv)
        exe_name: str | None = Path(argv[0]).name
    else:
        argv = [str(remage_exe), *args]
        exe_name = Path(sys.argv[0]).name if is_cli else None

    if exe_name is not None and shutil.which(exe_name) == sys.argv[0]:
        # reuse our own argv[0] to have helpful help messages.
        # but is is expanded (by the kernel?), so find out if we are in $PATH.
        argv[0] = exe_name

    if any(
        av.startswith(
            ("--pipe-o-fd", "--pipe-i-fd", "--proc-num-offset", "--output-rewritten")
        )
        for av in argv[1:]
    ):
        msg = (
            "cannot pass internal arguments "
            "--pipe-o-fd/--pipe-i-fd/--proc-num-offset/--output-rewritten"
        )
        raise RuntimeError(msg)

    # add our own version so that remage-cpp can check for it.
    os.environ["RMG_WRAPPER_VERSION"] = __version__

    proc = []
    pipes_o = []
    num_procs = num_procs or 1
    for proc_num in range(num_procs):
        pipe_o_r, pipe_o_w = os.pipe()
        os.set_inheritable(pipe_o_r, True)
        os.set_inheritable(pipe_o_w, False)

        extra_args = [
            f"--pipe-o-fd={pipe_i_w}",
            f"--pipe-i-fd={pipe_o_r}",
            *internal_args,
        ]
        if num_procs > 1:
            extra_args.append(f"--proc-num-offset={proc_num}")
        full_args = [str(argv[0]), *extra_args, *argv[1:]]
        msg = "Running command: " + " ".join(full_args)
        logger.debug(msg)

        proc.append(
            subprocess.Popen(
                full_args,
                executable=remage_exe,
                pass_fds=(pipe_i_w, pipe_o_r),
            )
        )
        pipes_o.append(pipe_o_w)

        os.close(pipe_o_r)  # close _our_ reading end of this pipe

    # close _our_ writing end of the pipe.
    os.close(pipe_i_w)

    # propagate signals to the C++ executable.
    def new_signal_handler(sig: int, _):
        for p in proc:
            p.send_signal(sig)

    signals = [
        signal.SIGHUP,
        signal.SIGINT,
        signal.SIGQUIT,
        signal.SIGTERM,
        signal.SIGTSTP,  # SIGSTOP cannot be caught, and will do nothing...
        signal.SIGCONT,
        signal.SIGUSR1,
        signal.SIGUSR2,
        signal.SIGWINCH,
    ]

    # signal.signal() can only be called from the main thread
    install_signal_handlers = threading.current_thread() is threading.main_thread()
    if not install_signal_handlers:
        logger.warning(
            "not running on the main thread; OS signals will not be propagated to remage-cpp"
        )

    # setup a thread listening for IPC messages.
    # remage-cpp will only continue to do real work after we handled one sync message.
    unhandled_ipc_messages: list = []
    ipc_thread = threading.Thread(
        target=ipc_thread_fn, args=(pipe_i_r, pipes_o, proc, unhandled_ipc_messages)
    )

    enable_watchdog_thread = (
        len(proc) > 1 and os.getenv("RMG_IPC_DISABLE_WATCHDOG") != "1"
    )
    watchdog_thread = (
        threading.Thread(target=watchdog_thread_fn, args=(proc,))
        if enable_watchdog_thread
        else None
    )

    old_signal_handlers: list = []
    try:
        if install_signal_handlers:
            old_signal_handlers = [
                signal.signal(sig, new_signal_handler) for sig in signals
            ]

        ipc_thread.start()
        if watchdog_thread is not None:
            watchdog_thread.start()

        # wait for C++ executable to finish.
        for p in proc:
            p.wait()
    finally:
        # restore signal handlers again, before running more python code.
        for sig, handler in zip(signals, old_signal_handlers, strict=False):
            signal.signal(sig, handler)

    # close the IPC pipe and end IPC handling.
    ipc_thread.join()
    if watchdog_thread is not None:
        watchdog_thread.join()

    ec = [128 - p.returncode if p.returncode < 0 else p.returncode for p in proc]
    termsig = [
        signal.Signals(-p.returncode) if p.returncode < 0 else None for p in proc
    ]
    return ec, termsig, IpcResult(unhandled_ipc_messages)


def watchdog_thread_fn(proc: list[subprocess.Popen]) -> None:
    """In multiprocess mode, ensures failure from one child process propagates
    to the others.

    .. important ::
        This function runs in a dedicated thread in
        :func:`remage.cli._run_remage_cpp` and should not be called directly by
        the user.

    Parameters
    ----------
    proc
        The subprocess(es) running ``remage-cpp``.
    """
    if len(proc) <= 1:
        return

    while True:
        alive = False
        failed = False
        # poll the tracked workers only, so unrelated children of the host
        # process cannot make us busy-spin or hang forever.
        for p in proc:
            rc = p.poll()
            if rc is None:
                alive = True
            elif rc < 0:  # fatal errors have SIGABRT.
                failed = True

        if failed:
            for p in proc:
                if p.poll() is None:
                    p.send_signal(signal.SIGTERM)
            return

        if not alive:
            # all workers have exited (all successfully / with warnings only).
            return

        time.sleep(0.05)


def _cleanup_tmp_files(
    ipc_info: IpcResult, extra_tmp_files: Sequence[str | Path]
) -> None:
    """Remove temporary files created by the C++ application, that might not have been cleaned up."""
    tmp_files = ipc_info.get("tmpfile")
    for tmp_file in [*tmp_files, *extra_tmp_files]:
        p = Path(tmp_file)
        with contextlib.suppress(Exception):
            p.unlink(missing_ok=True)


def remage_run(
    macros: Sequence[str] | str = (),
    *,
    gdml_files: Sequence[str | Path | g4.Registry] | str | Path | g4.Registry = (),
    output: str | Path | None = None,
    threads: int = 1,
    procs: int = 1,
    overwrite_output: bool = False,
    append_output: bool = False,
    output_group: str | None = None,
    merge_output_files: bool = False,
    flat_output: bool = False,
    time_window: float | None = None,
    macro_substitutions: Mapping[str, str] | None = None,
    log_level: str | None = None,
    raise_on_error: bool = True,
    raise_on_warning: bool = False,
) -> tuple[int, IpcResult]:
    """Run the remage simulation utility with the provided args.

    This is the main entry point for users wanting to run remage from Python
    code.

    Parameters
    ----------
    macros
        one or more remage/Geant4 macro command listings to execute.
    gdml_files
        supply one or more GDML files describing the experimental geometry.
    output
        output file for detector hits.
    threads
        set the number of threads used by remage. This cannot be combined with `procs`.
    procs
        set the number of processes used by remage. This cannot be combined with
        `threads`.
    overwrite_output
        overwrite existing output files.
    append_output
        Add the output to existing output files, keeping the objects this run does not
        write.
    output_group
        Store the whole output in the /NAME group of the LH5 file, instead of its root.
    merge_output_files
        merge output files created by individual remage threads.
    flat_output
        if ``False``, perform a reshaping of the output files so that each row
        in the output table contains data about all steps in a physical
        interaction in a detector, based on the time-window. This results in
        each column being a :class:`~lgdo.types.vectorofvectors.VectorOfVectors`.
        If ``True``, the output table will be flat with each row holding
        information about a single Geant4 step.
    time_window
        time window to group together steps into hits, in microseconds.
    macro_substitutions
        key-value-pairs that will be substituted in macros as Geant4 aliases.
    log_level
        logging level. One of `debug_event`, `debug`, `detail`, `summary`, `warning`,
        `error`, `fatal`, `nothing`.
    raise_on_error
        raise a :class:`RuntimeError` when an error in the C++ application occurs. This
        applies to non-fatal errors being logged as well as fatal errors. If false, the
        function only returns the error code, the Python-based post-processing will be
        skipped in any case.
    raise_on_warning
        raise a :class:`RuntimeError` when a warning (or error) is logged in the C++
        application. If false, warnings are only logged and the python-based
        post-processing will be run normally.
    """
    args = []
    extra_tmp_files = []

    def _is_pyg4_registry(obj: object) -> bool:
        # A Registry can only exist if the caller already imported pyg4ometry
        g4 = sys.modules.get("pyg4ometry.geant4")
        return g4 is not None and isinstance(obj, g4.Registry)

    def _geom_to_file(geom_or_file: str | Path | g4.Registry) -> str:
        if _is_pyg4_registry(geom_or_file):
            from pygeomtools import write_pygeom

            fd, tmp_file = tempfile.mkstemp(suffix=".geom.gdml", dir=".")
            os.close(fd)
            write_pygeom(geom_or_file, tmp_file)
            extra_tmp_files.append(tmp_file)
            return tmp_file
        return str(geom_or_file)

    # hint: a string is also a sequence, so we need to exclude it here.
    if isinstance(gdml_files, Sequence) and not isinstance(gdml_files, str):
        for gdml in gdml_files:
            args.append(f"--gdml-files={_geom_to_file(gdml)}")
    else:
        args.append(f"--gdml-files={_geom_to_file(gdml_files)}")

    if output is not None:
        args.append(f"--output-file={output!s}")

    if threads > 1 and procs > 1:
        msg = "Only one of threads or procs can be larger than one."
        raise ValueError(msg)
    args.append(f"--threads={threads}")
    args.append(f"--procs={procs}")

    if merge_output_files:
        args.append("--merge-output-files")

    if flat_output:
        args.append("--flat-output")

    if time_window is not None:
        args.append(f"--time-window-in-us={time_window}")

    if overwrite_output:
        args.append("--overwrite")
    if append_output:
        args.append("--append")

    if output_group is not None:
        args.append(f"--output-group={output_group}")

    if macro_substitutions is not None:
        for subst_k, subst_v in macro_substitutions.items():
            args.append(f"--macro-substitutions={subst_k}={subst_v}")

    if log_level is not None:
        args.append(f"--log-level={log_level}")

    args.extend(["--", *utils.sanitize_macro_cmds(macros)])

    return remage_run_from_args(
        args,
        raise_on_error=raise_on_error,
        raise_on_warning=raise_on_warning,
        extra_tmp_files=extra_tmp_files,
    )


def remage_run_from_args(
    args: list[str] | None = None,
    *,
    raise_on_error: bool = True,
    raise_on_warning: bool = False,
    extra_tmp_files: Sequence[str | Path] = (),
    remage_exe: Path | None = None,
) -> tuple[int, IpcResult]:
    """
    Run the remage simulation utility with the provided args.

    Parameters
    ----------
    args
        argument list, as passed to the remage CLI utility.
    raise_on_error
        see :meth:`remage_run`
    raise_on_warning
        see :meth:`remage_run`
    remage_exe
        C++ executable to run, instead of ``remage-cpp``.
    """
    logger = rmg_logging.setup_log()

    parser = argparse.ArgumentParser(
        allow_abbrev=False,
        add_help=False,
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="""EXAMPLES:
  remage -g geometry.gdml -o output.lh5 -- run.mac
  remage -t 8 -m -g geometry.gdml -o output.lh5 -- run.mac
  remage --list-commands
  remage-example -o output.lh5

Exit code 0 means success, 2 means success with warnings, any other value an error.
Documentation: https://remage.readthedocs.io""",
    )
    parser._optionals.title = "MORE OPTIONS"

    # python only arguments
    parser.add_argument(
        "-m",
        "--merge-output-files",
        action="store_true",
        help="Merge output files from each remage thread into a single output file",
    )
    parser.add_argument(
        "--flat-output",
        action="store_true",
        help=(
            "Disable reshaping of the output table, such that each "
            "row refers to a single Geant4 step."
        ),
    )
    parser.add_argument(
        "--time-window-in-us",
        required=False,
        type=float,
        metavar="",
        default=10,
        help=(
            "Time window (in microseconds) used to reshape the output table "
            "(see remage docs). Default is 10 microseconds."
        ),
    )
    parser.add_argument(
        "--procs",
        "-P",
        type=int,
        help=(
            "Set the number of worker processes used by remage. Cannot be combined "
            "with --threads/-t."
        ),
    )
    parser.add_argument(
        "--ignore-warnings",
        action="store_true",
        help="Do not exit with exit code 2 when warnings occurred.",
    )
    parser.add_argument(
        "--list-commands",
        action="store_true",
        help="Print all remage macro commands with their parameters and exit.",
    )
    py_args, cpp_args = parser.parse_known_args(args)

    if py_args.list_commands:
        doc_dump = find_remage_cpp().with_name("remage-doc-dump")
        proc = subprocess.run(
            [doc_dump, "--manual", "-"],
            capture_output=True,
            text=True,
            check=False,
        )
        if proc.returncode != 0:
            sys.stderr.write(proc.stdout + proc.stderr)
            return proc.returncode, IpcResult([])
        print(proc.stdout, end="")  # noqa: T201
        return 0, IpcResult([])

    # tell remage-cpp whether its output files are only intermediate files that are
    # rewritten in post-processing (reshaping or merging). in threaded mode it then
    # skips compressing LH5 output, unless a compression level is set explicitly.
    internal_args = []
    if not py_args.flat_output or py_args.merge_output_files:
        internal_args.append("--output-rewritten")

    ec_list, termsig, ipc_info = _run_remage_cpp(
        cpp_args,
        is_cli=args is None,
        num_procs=py_args.procs,
        remage_exe=remage_exe,
        internal_args=internal_args,
    )
    # aggregate worker exit codes by severity: any real failure (a code other
    # than 0 "success" or 2 "warnings only") dominates, and among those we keep
    # the largest (e.g. 134/SIGABRT over 1). Otherwise fall back to the largest
    # of the benign codes (2 "warnings" over 0 "success").
    severe = [e for e in ec_list if e not in (0, 2)]
    ec: int = max(severe) if severe else max(ec_list)

    # print an error message for the termination signal, similar to what bash does.
    for proc_num, t in enumerate(termsig):
        if t is not None and t not in (signal.SIGINT, signal.SIGPIPE):
            logger.error(
                "remage-cpp%s exited with signal %s (%s)",
                f"[{proc_num}]" if len(termsig) > 1 else "",
                t.name,
                signal.strsignal(t),
            )

    # clean-up should run always, irrespective of exit code.
    _cleanup_tmp_files(ipc_info, extra_tmp_files)

    if "-h" in cpp_args or "--help" in cpp_args:
        # append the python-wrapper-only options to remage-cpp's own --help
        # output. Drop argparse's leading "usage:" block (everything up to the
        # first blank line)
        help_text = parser.format_help()
        _, sep, options_text = help_text.partition("\n\n")
        print("\n" + (options_text if sep else help_text), end="")  # noqa: T201

    if ec not in [0, 2]:
        # remage had an error (::fatal -> ec==134 (SIGABRT); ::error -> ec==1)
        # ec==2 is just a warning, continue in the execution flow.
        if raise_on_error or raise_on_warning:
            msg = "error while running remage-cpp"
            raise RuntimeError(msg)
        return ec, ipc_info

    if ec == 2 and raise_on_warning:
        msg = "warning while running remage-cpp"
        raise RuntimeError(msg)

    if ec == 2 and py_args.ignore_warnings:
        ec = 0

    assert all(
        t is None for t in termsig
    )  # now we should only have had a graceful exit.

    # setup logging based on log level from C++.
    log_level = ["summary", *ipc_info.get("loglevel")]
    rmg_logging.set_logging_level(logger, log_level[-1])

    # apply python-based post-processing.
    post_proc(
        ipc_info,
        py_args.flat_output,
        py_args.merge_output_files,
        py_args.time_window_in_us,
    )

    return ec, ipc_info


def remage_cli() -> int:
    post_proc_module._main_is_remage_cli = True
    return remage_run_from_args(raise_on_error=False)[0]


def remage_example_cli() -> int:
    post_proc_module._main_is_remage_cli = True
    return remage_run_from_args(
        raise_on_error=False,
        remage_exe=find_remage_cpp().with_name("remage-example-cpp"),
    )[0]
