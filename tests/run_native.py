#!/usr/bin/env python3
"""Native end-to-end conformance suite for the INFINITY v0.4 compiler (infc).

For every golden case under tests/golden/ that records an executable
observation, this suite compiles the program through the NATIVE path
(`infc --build` -> x86_64-sysv-elf executable via the platform linker),
runs the built executable, and compares observable behavior — the program's
stdout and the process exit status — three ways (Design §44.6 AOT/JIT
equivalence-testing discipline, applied to interpreter-vs-native
equivalence for this milestone; §12 testing strategy):

  (a) native exit status == the recorded .expect exit;
  (b) native program stdout contains the recorded .expect stdout substring
      (the .expect stdout field is a substring contract exactly as in
      tests/run_tests.py, which this suite mirrors);
  (c) native stdout and exit == the interpreter's program stdout and exit
      (differential equivalence; the interpreter is the recorded
      conformance vehicle — docs/decisions.md v0.4 "Runtime boundary").

Exit-status normalization mirrors tests/run_tests.py: the OS-observed exit
status is compared directly; the mod-256 truncation of main's i32 return
value (Design §38.8 — the platform crt calls main and the i32 return value
becomes the process exit status; -1 -> 255, as recorded in
compiler/driver/driver.cpp) happens in the driver/crt layer on BOTH paths.
This suite masks both sides with & 0xFF before comparing (identical for
every status a normally exited process can report) and reports a
signal-terminated process separately as a failure.

A second smoke check runs `infc --compile` on one golden and verifies with
`readelf -h` that the object is an ELF64 relocatable (ET_REL) x86-64
(EM_X86_64) object — the docs/decisions.md v0.4 object-format contract.

INTEGRATION NOTE (wave 1): the native backend (--build/--compile) is
landing mid-wave from sibling agents. This suite is written against that
contract (docs/decisions.md v0.4: x86_64-sysv-elf target, ELF64 relocatable
objects with an integrated encoder, platform linker, runtime shim for the
language builtin interface and libc symbols, BSS-only globals) and is run
by the lead AFTER the backend lands. Pointing it at a pre-backend infc
reports every case as a `--build` failure (usage error); that is expected
mid-wave and is not evidence about this suite.

This file is TEST EVIDENCE for the native path, not formal certification
(IC23-PX Edition 5.2 Part 0 and Part XX measurement/testing discipline,
Part XII §12.3; testing-validation skill: a finite suite does not
establish universal correctness, semantic preservation, or release
readiness). It operationalizes Design §27.4 (complete pipeline down to
native objects), §38.8 (process entry and exit status), §44.6
(equivalence testing), and §12 (testing strategy).

Classification (recorded per case below; every row was verified by reading
the .inf source and its .expect): a case is RUNNABLE when its expect flags
are exactly ["--interpret"], its exit is an integer, and the program runs
to completion exercising the natively supported subset. Skip reasons:
  - dump-mode flags (IR text output is checked, not program execution);
  - front-end rejection (expect exit 1 with a stderr diagnostic — no
    program execution on either path; the shared front end is already
    covered by tests/run_tests.py);
  - interpreter runtime trap without a native oracle (expect exit 4,
    observably differs (e.g. division by zero becomes SIGFPE) — recorded
    deviation, docs/decisions.md v0.4 native path contract;
  - negative diagnostic test whose oracle is the interpreter's own
    unemulated-extern trap;
  - cases whose observable exit is not comparable between the vehicles
    (extern return values the C standard leaves unspecified; recorded
    global-initializer HIR contract gap).

Usage: python3 tests/run_native.py [./bin/infc] [--keep] [--self-test]
  --keep        keep per-case artifact directories
  --self-test   verify the recorded classification logic only (no builds) (built executables, the
           smoke object) and print their paths. Default: no kept
           artifacts — each case gets its own tempfile.mkdtemp directory,
           removed when the case finishes.

Exit status of this script: 0 when every case passes, 1 on any failure,
2 when the suite is skipped because the platform `cc` is unavailable
(the native link step needs it; a missing cc must not silently pass) or
on a usage error of this script itself (unknown option / extra
positional argument).
"""
from __future__ import annotations

import json
import os
import pathlib
import re
import shutil
import signal
import subprocess
import sys
import tempfile

REPO = pathlib.Path(__file__).resolve().parent.parent
GOLDEN = REPO / "tests" / "golden"

TIMEOUT_SECONDS = 30  # mirrors tests/run_tests.py's per-invocation timeout

# interpreter.cpp callExtern: the emulated extern "C" surface. Natively these
# resolve to real libc symbols (fine); anything beyond this set has no
# interpreter oracle for the differential comparison.
EMULATED_EXTERNS = frozenset({"puts", "putchar", "strlen"})

# ---------------------------------------------------------------------------
# Recorded classification table (117 golden cases as of wave 4; drift
# milestone). Each entry was verified by reading the .inf source and its
# .expect; the drift checks in classify() fail loudly if the recorded verdict
# stops matching the actual .expect content, so the table cannot silently
# go stale.
# ---------------------------------------------------------------------------

REASON_DUMP = (
    "dump-mode flags: the case checks IR text output of a dump stage, not "
    "program execution"
)
REASON_FRONTEND = (
    "front-end rejection: expect exit 1 with a stderr diagnostic; no "
    "program execution on either path (shared front end, already covered "
    "by tests/run_tests.py)"
)
# Wave 4 (docs/decisions.md "Wave 4"): the runtime shim's SIGFPE reporter
# turns a native divide fault into the E6001-class diagnostic + exit 4, so
# the division-by-zero trap became DIFFERENTIALLY COMPARABLE instead of a
# recorded deviation: both vehicles must trap with the same exit (4) and the
# native stderr must carry the recorded E600-substring contract (exactly the
# .expect stderr field run_tests.py applies to the interpreter). The
# interpreter-trap failure branch below is suppressed for these cases — both
# vehicles trap BY DESIGN — and stdout equivalence still applies.
TRAP_EQUIV_CASES = frozenset({
    "110_div_by_zero_trap",
})
REASON_NEG_EXTERN = (
    "negative diagnostic test: the interpreter traps E6001 'unemulated "
    "extern' on getppid (expect exit 4); natively the extern resolves to "
    "real libc and the process exits with the real parent pid — "
    "observably different, no equivalence oracle"
)
REASON_GLOBAL_INIT = (
    "global initializer `g = &Add` depends on the recorded v0.1 HIR "
    "contract gap (docs/decisions.md v0.4 'Globals': BSS zero-init only); "
    "native would call a null function pointer — observably different"
)
REASON_PUTS_RETURN = (
    "exit status is the return value of libc puts, which the C standard "
    "leaves unspecified (nonnegative on success): the interpreter "
    "emulation returns 0 while glibc returns 13 on this platform — exit "
    "codes are not comparable (stdout equivalence is unaffected)"
)

# Cases whose expect flags are exactly ["--interpret"], exit is a program's
# own return value (source-verified, including the exit-4 trio
# 100_break_continue / 344_fnptr / 345_overload, whose `return 4` is
# computed by main — not an interpreter trap), and which exercise only the
# natively supported subset (scalars, control flow, casts, pointers,
# Malloc/Free, aggregates, arrays, enums, aliases, distincts, generics,
# overloads, function pointers, the emulated externs puts/putchar/strlen).
RUNNABLE = frozenset({
    "010_arith", "020_locals_and_assign", "030_if_else", "040_while_sum",
    "050_for_loop", "060_call_and_factorial", "070_casts",
    "080_pointers_and_malloc", "090_short_circuit", "100_break_continue",
    "150_early_return", "160_global_var", "240_struct_members",
    "245_struct_pointer", "250_union_storage", "255_enum_values",
    "260_array_local", "265_array_2d", "270_string_literal",
    "275_extern_puts", "280_char_literal", "285_array_member", "340_alias",
    "341_distinct", "342_generic_fn", "343_generic_struct", "344_fnptr",
    "345_overload", "368_pair_two_params", "369_generic_nested_call",
    "370_alias_generic_instance", "373_fnptr_auto", "374_fnptr_bare_name",
    "375_generic_unused", "390_shift_adapt", "398_for_continue_step",
    "399_signed_compare", "402_neg_main",
    # v0.4 wave 3 regression additions (docs/decisions.md wave records):
    # f64 native arithmetic + f64 call result; the f32 memory boundary;
    # the string/.fpconst rodata interplay with a BSS global; i32 shifts
    # at the semantic width; dynamic-count shifts (the rcx staging);
    # unsigned u32 -> f64; a 7-argument call; i32/u32 division.
    "410_f64_native", "411_f32_native", "412_str_fp_rodata",
    "413_i32_shift", "414_dyn_shift", "415_u32_to_f64",
    "416_call_args7", "417_i32_div",
    # v0.4 wave 4 additions (docs/decisions.md wave records): the
    # INT_MIN/-1 wrap at every width; the f64->i64 clamp; the exact
    # u64->f64 split; the 8/16-bit native boundary (mov imm, narrow
    # compares, byte/word division, narrow shifts, narrow IntToFp).
    "419_div_min_wrap", "420_fptoint_clamp", "421_u64_to_f64",
    "422_narrow_native", "423_bool_array",
})

DUMP_CASES = frozenset({
    "170_dump_tokens", "180_dump_ast", "190_dump_logical", "200_dump_hir",
    "210_dump_son", "220_dump_mir", "230_dump_lir", "330_dump_member",
    "350_dump_ast_alias", "351_dump_ast_distinct", "352_dump_logical_fnaddr",
    "353_dump_logical_distinct", "354_dump_logical_fnptr",
    "355_dump_hir_generic", "356_dump_son_fnaddr", "357_dump_mir_generic",
    "358_dump_lir_generic", "400_float_arith", "401_dump_lir_edge_mov",
})

FRONTEND_REJECTION_CASES = frozenset({
    "120_syntax_error", "130_type_error", "140_unknown_name",
    "300_unknown_member", "301_duplicate_member", "302_duplicate_type",
    "303_recursive_struct", "304_array_param", "305_struct_by_value",
    "306_struct_assign", "307_array_init", "308_const_field",
    "309_extern_no_conv", "310_unknown_nested_member", "311_empty_struct",
    "312_empty_struct_local", "360_unknown_named_type", "361_distinct_assign",
    "362_distinct_as_unrelated", "363_fnptr_argcount",
    "364_overload_ambiguous", "365_generic_no_typeargs", "366_const_fnptr",
    "367_bare_tag", "376_distinct_param", "377_distinct_return",
    "378_distinct_literal", "379_overload_duplicate", "380_overload_no_viable",
    "381_fnptr_ambiguous_value", "382_generic_argcount", "383_generic_unknown",
    "384_generic_in_body", "385_alias_cycle", "386_generic_struct_no_args",
    "387_overload_argcount", "391_float_compound_mismatch",
    "392_fnptr_relational", "393_auto_aggregate", "394_auto_array_dims",
    "395_distinct_recursive_member", "396_explicit_args_nongeneric",
    "397_auto_fnptr_ret",
})

TRAP_CASES = {
    "320_unemulated_extern": REASON_NEG_EXTERN,
}

SPECIAL_SKIPS = {
    "372_fnptr_global": REASON_GLOBAL_INIT,
    "371_fnptr_extern": REASON_PUTS_RETURN,
}


class TableDrift(Exception):
    """The recorded classification table no longer matches a .expect file."""


def load_expect(case: pathlib.Path) -> tuple[dict | None, str | None]:
    """Loads the .expect JSON for a case, mirroring run_tests.py."""
    expect_path = case.with_suffix(".expect")
    try:
        return json.loads(expect_path.read_text(encoding="utf-8")), None
    except FileNotFoundError:
        return None, f"missing expectation {expect_path.name}"
    except json.JSONDecodeError as exc:
        return None, f"invalid expectation JSON: {exc}"


def extern_names(source_text: str) -> set[str]:
    """Collects the function names of extern declarations in a .inf source."""
    names: set[str] = set()
    for line in source_text.splitlines():
        match = re.match(r'\s*extern\b.*?\b([A-Za-z_]\w*)\s*\(', line)
        if match:
            names.add(match.group(1))
    return names


def classify(name: str, expect: dict, source_text: str) -> tuple[str, str]:
    """Returns ("run", "") or ("skip", reason) for one golden case.

    Recorded entries are verified against the actual .expect (drift fails
    the run). New goldens absent from the table fall through a generic
    gate implementing the same recorded rules.
    """
    flags = expect.get("flags", ["--interpret"])
    exit_ = expect.get("exit")
    if name in RUNNABLE:
        if flags != ["--interpret"]:
            raise TableDrift(
                f"{name}: recorded RUNNABLE but flags are {flags}")
        if not isinstance(exit_, int) or isinstance(exit_, bool):
            raise TableDrift(
                f"{name}: recorded RUNNABLE but exit is {exit_!r}")
        return "run", ""
    if name in DUMP_CASES:
        if flags == ["--interpret"]:
            raise TableDrift(
                f"{name}: recorded dump-mode but flags are {flags}")
        return "skip", REASON_DUMP
    if name in FRONTEND_REJECTION_CASES:
        if exit_ != 1 or "stderr" not in expect:
            raise TableDrift(
                f"{name}: recorded front-end rejection but expect is "
                f"exit {exit_!r} with stderr {expect.get('stderr')!r}")
        return "skip", REASON_FRONTEND
    if name in TRAP_EQUIV_CASES:
        if flags != ["--interpret"]:
            raise TableDrift(
                f"{name}: recorded trap-equivalence case but flags are "
                f"{flags}")
        if exit_ != 4 or "stderr" not in expect:
            raise TableDrift(
                f"{name}: recorded trap-equivalence case but expect is "
                f"exit {exit_!r} with stderr {expect.get('stderr')!r}")
        return "traprun", ""
    if name in TRAP_CASES:
        if exit_ != 4:
            raise TableDrift(
                f"{name}: recorded runtime trap but expect exit is {exit_!r}")
        return "skip", TRAP_CASES[name]
    if name in SPECIAL_SKIPS:
        if flags != ["--interpret"]:
            raise TableDrift(
                f"{name}: recorded special skip but flags are {flags}")
        return "skip", SPECIAL_SKIPS[name]
    # Generic gate for goldens added after this table was recorded.
    if flags != ["--interpret"]:
        return "skip", REASON_DUMP
    if not isinstance(exit_, int) or isinstance(exit_, bool):
        return "skip", "expect exit is not an integer — no executable observation"
    beyond = extern_names(source_text) - EMULATED_EXTERNS
    if beyond:
        return "skip", (
            "extern beyond the interpreter-emulated set "
            f"({', '.join(sorted(beyond))}): the interpreter traps E6001 so "
            "the differential oracle is unavailable (natively the symbol "
            "resolves to real libc)")
    if exit_ == 4:
        if "stderr" in expect:
            return "skip", (
                "interpreter runtime trap (expect exit 4): native behavior "
                "observably differs — recorded deviation")
        return "skip", (
            "expect exit 4 without a stderr expectation: programmatic return "
            "vs trap needs source-verified classification — add the case "
            "to the recorded table")
    if exit_ == 1 and "stderr" in expect:
        return "skip", REASON_FRONTEND
    return "run", ""


def run_command(cmd: list[str]) -> tuple[subprocess.CompletedProcess | None,
                                          str | None]:
    """Runs one command with the run_tests.py timeout, UTF-8 decoding."""
    try:
        proc = subprocess.run(
            cmd,
            capture_output=True,
            encoding="utf-8",
            errors="replace",
            timeout=TIMEOUT_SECONDS,
        )
    except subprocess.TimeoutExpired:
        return None, f"timed out after {TIMEOUT_SECONDS}s: {' '.join(cmd)}"
    except OSError as exc:
        return None, f"failed to execute {' '.join(cmd)}: {exc}"
    return proc, None


def describe_exit(returncode: int) -> str:
    """Renders an observed exit status (signal deaths named)."""
    if returncode < 0:
        try:
            name = signal.Signals(-returncode).name
        except (ValueError, KeyError):
            name = "unknown signal"
        return f"killed by signal {-returncode} ({name})"
    return str(returncode & 0xFF)


def excerpt(text: str, limit: int = 600) -> str:
    """Truncates a captured stream for a failure message."""
    text = text or ""
    if len(text) > limit:
        return text[:limit] + f"... [{len(text) - limit} more chars]"
    return text


def run_native_case(compiler: pathlib.Path, case: pathlib.Path,
                    expect: dict, source: pathlib.Path,
                    keep: bool, trap_equiv: bool = False) -> list[str]:
    """Builds, executes, and compares one RUNNABLE case; returns failures.

    trap_equiv marks the wave-4 trap-equivalence cases (see
    TRAP_EQUIV_CASES): both vehicles trap by design, so the interpreter-trap
    failure branch is suppressed and the native side must additionally carry
    the recorded E600-substring diagnostic on stderr."""
    failures: list[str] = []
    tmp = tempfile.mkdtemp(prefix=f"infc-native-{case.name}-")
    try:
        # Stage the source into the per-case directory (mirrors run_tests.py:
        # nothing is ever written next to tests/golden).
        staged = pathlib.Path(tmp) / source.name
        staged.write_bytes(source.read_bytes())
        prog = pathlib.Path(tmp) / "prog"

        # (1) native build: compile + link through the platform linker.
        build, err = run_command(
            [str(compiler), "--build", "-o", str(prog), str(staged)])
        if err is not None:
            failures.append(err)
            return failures
        if build.returncode < 0:
            failures.append(
                "compiler --build " + describe_exit(build.returncode))
            return failures
        if build.returncode != 0:
            failures.append(
                f"--build failed with exit {build.returncode} "
                "(compiler/linker output follows; a link failure includes "
                "the recorded linker command and its output)")
            failures.append(f"       --- infc --build stdout ---\n"
                            f"       {excerpt(build.stdout)}")
            failures.append(f"       --- infc --build stderr ---\n"
                            f"       {excerpt(build.stderr)}")
            return failures
        if not prog.exists():
            failures.append(
                f"--build reported success but produced no executable at "
                f"{prog}")
            return failures
        # Wave 4 hygiene gate (docs/decisions.md "Wave 4"): the recorded
        # command report (IC23-PX §9.9 manifest-lite) must carry BOTH the
        # linker command and the resolved tool identity line — previously
        # no gate asserted either (the recorded wave-3 hygiene gap).
        build_report = (build.stdout or "") + (build.stderr or "")
        if "linker command:" not in build_report:
            failures.append(
                "the --build output does not record the linker command "
                "note (IC23-PX §9.9 manifest-lite for development builds)")
        else:
            report_lines = [line for line in build_report.splitlines()
                            if "linker command:" in line]
            if report_lines and report_lines[-1].strip().endswith("-no-pie"):
                # The command is the note's first line; the identity must be
                # the report's next line (a nonempty, non-note line).
                idx = build_report.find(report_lines[-1])
                after = build_report[idx + len(report_lines[-1]):].lstrip("\n")
                identity = after.splitlines()[0].strip() if after else ""
                if not identity or "note[" in identity:
                    failures.append(
                        "the --build output records no linker identity line "
                        "after the command note")

        # (2) execute the built program.
        native, err = run_command([str(prog)])
        if err is not None:
            failures.append(err)
            return failures

        # (3) interpreter run (the differential oracle).
        interp, err = run_command(
            [str(compiler), "--interpret", str(staged)])
        if err is not None:
            failures.append(err)
            return failures

        expect_path = case.with_suffix(".expect").name
        if native.returncode < 0:
            failures.append(
                f"native program {describe_exit(native.returncode)} "
                f"(expect file {expect_path}; interpreter exit "
                f"{describe_exit(interp.returncode)})")
        if interp.returncode < 0:
            failures.append(
                f"interpreter {describe_exit(interp.returncode)} "
                f"(expect file {expect_path}; native exit "
                f"{describe_exit(native.returncode)})")

        native_exit = native.returncode & 0xFF if native.returncode >= 0 else None
        interp_exit = interp.returncode & 0xFF if interp.returncode >= 0 else None

        # The interpreter must complete the program for the differential to
        # be meaningful; a usage error / internal error / runtime trap on the
        # interpreter side is reported explicitly in addition to the numeric
        # comparisons below (an interpreter rejection of a program the
        # native path executed is caught by (a) and (c) instead).
        # Exit codes 2/3 double as legitimate program return values (the
        # driver maps Completed runs to the program's own status), so the
        # usage/ICE classification additionally requires an actual error
        # diagnostic on stderr; warnings/notes alone mean the program ran.
        interp_err = "error[" in (interp.stderr or "")
        if (not trap_equiv and interp.returncode in (2, 3) and interp_err):
            failures.append(
                f"interpreter did not execute the program (exit "
                f"{interp.returncode}; expect file {expect_path})\n"
                f"       --- infc --interpret stderr ---\n"
                f"       {excerpt(interp.stderr)}")
        elif (not trap_equiv and interp.returncode == 4 and (
                "E6001" in (interp.stderr or "")
                or "E6002" in (interp.stderr or ""))):
            # A real interpreter trap carries the E6001/E6002 diagnostic on
            # stderr; a programmatic `return 4` also exits 4 with no trap
            # diagnostic (driver.cpp maps Completed -> the program's own
            # status), so only the diagnostic distinguishes them.
            failures.append(
                f"interpreter trapped (exit 4) while the native program "
                f"completed — observable divergence (expect file "
                f"{expect_path}; native exit "
                f"{native_exit if native_exit is not None else 'signal'})\n"
                f"       --- infc --interpret stderr ---\n"
                f"       {excerpt(interp.stderr)}")

        # (a) native exit == expect exit (mod-256 truncation is applied by
        # the driver/crt layer on both paths; masked here defensively).
        want_exit = expect.get("exit")
        if want_exit is not None and native_exit is not None \
                and native_exit != want_exit:
            failures.append(
                f"native exit {native_exit} != expected {want_exit} "
                f"(expect file {expect_path}; interpreter exit {interp_exit})")

        # (b) native stdout against the recorded substring contract.
        want_out = expect.get("stdout")
        if want_out is not None and want_out not in (native.stdout or ""):
            failures.append(
                f"native stdout {native.stdout!r} does not contain expect "
                f"stdout {want_out!r} (expect file {expect_path}; "
                f"interpreter stdout {interp.stdout!r})")
        if want_out is None and (native.stdout or "") != "":
            failures.append(
                f"native stdout {native.stdout!r} is non-empty but the "
                f"expect file records no program stdout (expect file "
                f"{expect_path}; interpreter stdout {interp.stdout!r})")

        # (c) differential: native == interpreter (Design §44.6 discipline).
        if (native.stdout or "") != (interp.stdout or ""):
            failures.append(
                f"native stdout {native.stdout!r} != interpreter stdout "
                f"{interp.stdout!r} (differential equivalence, Design §44.6)")
        if native_exit is not None and interp_exit is not None \
                and native_exit != interp_exit:
            failures.append(
                f"native exit {native_exit} != interpreter exit "
                f"{interp_exit} (differential equivalence, Design §44.6)")
        # (d) wave-4 trap equivalence: the native divide fault must surface as
        # the E600-class diagnostic on stderr with a NORMAL exit-4 status
        # (the shim's SIGFPE reporter), matching the interpreter's trap class.
        if trap_equiv:
            # The native divide fault must surface as the E600-class
            # diagnostic on stderr (a normal exit-4 status is asserted by
            # (a) and the differential; the universal no-signal check above
            # already fails any signal death).
            want_stderr = expect.get("stderr")
            native_stderr = native.stderr or ""
            if want_stderr is not None and want_stderr not in native_stderr:
                failures.append(
                    f"native trap stderr {native_stderr!r} does not contain "
                    f"the recorded diagnostic substring {want_stderr!r} "
                    f"(expect file {expect_path}; interpreter trapped with "
                    f"exit {interp_exit})")
        return failures
    finally:
        if keep:
            print(f"       artifacts kept: {tmp}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)


def object_smoke(compiler: pathlib.Path, keep: bool) -> tuple[list[str],
                                                              str | None]:
    """--compile (object-only) smoke: an ELF64 ET_REL/EM_X86_64 object."""
    source = GOLDEN / "010_arith.inf"
    if shutil.which("readelf") is None:
        return [], ("readelf unavailable — cannot verify the object "
                    "header (ET_REL/EM_X86_64)")
    tmp = tempfile.mkdtemp(prefix="infc-native-object-smoke-")
    try:
        staged = pathlib.Path(tmp) / source.name
        staged.write_bytes(source.read_bytes())
        obj = pathlib.Path(tmp) / "a.o"
        build, err = run_command(
            [str(compiler), "--compile", "-o", str(obj), str(staged)])
        if err is not None:
            return [err], None
        if build.returncode != 0:
            return [
                f"--compile failed with exit {build.returncode} "
                f"(compiler diagnostics follow)",
                f"       --- infc --compile stdout ---\n"
                f"       {excerpt(build.stdout)}",
                f"       --- infc --compile stderr ---\n"
                f"       {excerpt(build.stderr)}",
            ], None
        if not obj.exists():
            return [f"--compile reported success but produced no object "
                    f"at {obj}"], None
        header, err = run_command(["readelf", "-h", str(obj)])
        if err is not None:
            return [err], None
        text = (header.stdout or "") + (header.stderr or "")
        failures = []
        if "ET_REL" not in text and not re.search(r"Type:\s*REL\b", text):
            failures.append(
                "readelf -h does not report a relocatable object "
                "(ET_REL) for the --compile output")
        if "EM_X86_64" not in text and "X86-64" not in text:
            failures.append(
                "readelf -h does not report the x86-64 machine "
                "(EM_X86_64) for the --compile output")
        return failures, None
    finally:
        if keep:
            print(f"       artifacts kept: {tmp}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)


def self_test() -> int:
    """Wave 4 hygiene gate (docs/decisions.md "Wave 4"): the recorded
    classification logic has no self-test (the wave-3 hygiene gap). This
    mode exercises classify() against synthetic expectations WITHOUT
    building anything: table rows, the generic gate, and every drift guard.
    """
    failures: list[str] = []

    def check(name: str, call, want: tuple[str, str]) -> None:
        try:
            got = call()
        except TableDrift as exc:
            failures.append(f"{name}: unexpected TableDrift: {exc}")
            return
        if got != want:
            failures.append(
                f"{name}: classify returned {got!r}, expected {want!r}")
    checks = 0

    runnable = {"flags": ["--interpret"], "exit": 0, "stdout": ""}
    check("runnable row", lambda: classify("010_arith", runnable,
                                           "i32 main() { return 0; }"),
          ("run", ""))
    dump = {"flags": ["--dump-mir"], "exit": 0}
    check("dump row", lambda: classify("170_dump_tokens", dump, ""),
          ("skip", REASON_DUMP))
    reject = {"flags": ["--interpret"], "exit": 1, "stderr": "E300"}
    check("front-end rejection", lambda: classify("120_syntax_error", reject,
                                                 ""),
          ("skip", REASON_FRONTEND))
    trap = {"flags": ["--interpret"], "exit": 4, "stderr": "E600"}
    check("trap equivalence row", lambda: classify("110_div_by_zero_trap",
                                                   trap, ""),
          ("traprun", ""))
    generic_trap = {"flags": ["--interpret"], "exit": 4, "stderr": "E600"}
    check("generic trap gate", lambda: classify("999_new_trap_case",
                                                generic_trap, ""),
          ("skip", "interpreter runtime trap (expect exit 4): native "
           "behavior observably differs — recorded deviation"))
    no_oracle = {"flags": ["--interpret"], "exit": 4}
    check("exit-4 without stderr", lambda: classify("999_plain", no_oracle,
                                                    ""),
          ("skip", "expect exit 4 without a stderr expectation: "
           "programmatic return vs trap needs source-verified "
           "classification — add the case to the recorded table"))
    extern = {"flags": ["--interpret"], "exit": 4, "stderr": "E600"}
    check("extern trap row", lambda: classify("320_unemulated_extern", extern,
                                              ""),
          ("skip", REASON_NEG_EXTERN))
    special = {"flags": ["--interpret"], "exit": 0}
    check("special skip row", lambda: classify("371_fnptr_extern", special,
                                               ""),
          ("skip", REASON_PUTS_RETURN))
    dump_flags = {"flags": ["--dump-ast"], "exit": 0}
    check("generic non-interpret flags",
          lambda: classify("999_dumpish", dump_flags, ""),
          ("skip", REASON_DUMP))
    bad_exit = {"flags": ["--interpret"], "exit": "done"}
    check("generic non-int exit",
          lambda: classify("999_weird", bad_exit, ""),
          ("skip", "expect exit is not an integer — no executable observation"))
    extern_src = "extern i32 getppid();\ni32 main() { return 0; }"
    check("generic extern-beyond gate",
          lambda: classify("999_externish",
                           {"flags": ["--interpret"], "exit": 0}, extern_src),
          ("skip", "extern beyond the interpreter-emulated set (getppid): "
           "the interpreter traps E6001 so the differential oracle is "
           "unavailable (natively the symbol resolves to real libc)"))
    int_reject = {"flags": ["--interpret"], "exit": 1, "stderr": "E300"}
    check("generic exit-1 stderr gate",
          lambda: classify("999_rejectish", int_reject, ""),
          ("skip", REASON_FRONTEND))
    check("generic runnable fall-through",
          lambda: classify("999_plain_runnable",
                           {"flags": ["--interpret"], "exit": 7}, ""),
          ("run", ""))

    def drift(name: str, call) -> None:
        try:
            call()
            failures.append(f"{name}: expected TableDrift, got a verdict")
        except TableDrift:
            pass

    drift("runnable needs interpret flags",
          lambda: classify("010_arith", {"flags": ["--dump-ast"], "exit": 0},
                           ""))
    drift("runnable needs int exit",
          lambda: classify("010_arith", {"flags": ["--interpret"], "exit": True},
                           ""))
    drift("trap equiv needs exit 4",
          lambda: classify("110_div_by_zero_trap",
                           {"flags": ["--interpret"], "exit": 3, "stderr": "E600"},
                           ""))
    drift("trap row needs exit 4",
          lambda: classify("320_unemulated_extern",
                           {"flags": ["--interpret"], "exit": 5}, ""))
    drift("dump row needs non-interpret flags",
          lambda: classify("170_dump_tokens", {"flags": ["--interpret"],
                                                "exit": 0}, ""))
    drift("front-end rejection needs exit 1 + stderr",
          lambda: classify("120_syntax_error",
                           {"flags": ["--interpret"], "exit": 4}, ""))
    drift("special skip needs interpret flags",
          lambda: classify("371_fnptr_extern", {"flags": ["--dump-ast"],
                                                "exit": 0}, ""))

    if failures:
        for failure in failures:
            print(f"[FAIL] self-test: {failure}")
        print(f"self-test: {len(failures)} failures")
        return 1
    print("self-test: classification table, generic gate, and drift "
          "guards verified (20 checks)")
    return 0


def main() -> int:
    keep = False
    compiler_arg: str | None = None
    self_test_mode = False
    for arg in sys.argv[1:]:
        if arg == "--keep":
            keep = True
        elif arg == "--self-test":
            self_test_mode = True
        elif arg.startswith("-"):
            print(f"native: unknown option {arg}")
            print("usage: python3 tests/run_native.py [./bin/infc] "
                  "[--keep] [--self-test]")
            return 2
        elif compiler_arg is None:
            compiler_arg = arg
        else:
            print("usage: python3 tests/run_native.py [./bin/infc] "
                  "[--keep] [--self-test]")
            return 2
    if self_test_mode:
        return self_test()
    compiler = pathlib.Path(compiler_arg) if compiler_arg else REPO / "bin" / "infc"

    if not compiler.exists() or not os.access(compiler, os.X_OK):
        print(f"native: compiler binary not found or not executable: {compiler}")
        return 1
    if not GOLDEN.is_dir():
        print(f"native: no golden directory at {GOLDEN}")
        return 1
    if shutil.which("cc") is None:
        print("native: platform cc not found (shutil.which('cc')) — the "
              "--build link step needs the platform linker driver")
        print("native: suite skipped, exit 2 (distinct from pass/fail); "
              "see the module docstring")
        return 2

    cases = sorted({p.with_suffix("") for p in GOLDEN.glob("*.inf")})
    passed = failed = skipped = 0
    skip_reasons: dict[str, list[str]] = {}
    for case in cases:
        source = case.with_suffix(".inf")
        if not source.exists():
            failed += 1
            print(f"[FAIL] {case.name}")
            print(f"       missing source {source.name}")
            continue
        expect, err = load_expect(case)
        if err is not None:
            failed += 1
            print(f"[FAIL] {case.name}")
            print(f"       {err}")
            continue
        source_text = source.read_text(encoding="utf-8")
        try:
            status, reason = classify(case.name, expect, source_text)
        except TableDrift as exc:
            failed += 1
            print(f"[FAIL] {case.name}")
            print(f"       classification table drift: {exc}")
            continue
        if status == "skip":
            skipped += 1
            skip_reasons.setdefault(reason, []).append(case.name)
            print(f"[skip] {case.name} — {reason}")
            continue
        failures = run_native_case(compiler, case, expect, source, keep,
                                    trap_equiv=(status == "traprun"))
        if failures:
            failed += 1
            print(f"[FAIL] {case.name}")
            for failure in failures:
                print(f"       {failure}")
        else:
            passed += 1
            print(f"[pass] {case.name}")

    failures, skip_reason = object_smoke(compiler, keep)
    if skip_reason is not None:
        skipped += 1
        skip_reasons.setdefault(skip_reason, []).append("object-smoke/010_arith")
        print(f"[skip] object-smoke/010_arith — {skip_reason}")
    elif failures:
        failed += 1
        print("[FAIL] object-smoke/010_arith")
        for failure in failures:
            print(f"       {failure}")
    else:
        passed += 1
        print("[pass] object-smoke/010_arith — ET_REL/EM_X86_64 verified "
              "by readelf -h")

    print(f"native: {passed} passed, {failed} failed, {skipped} skipped "
          f"(reasons counted)")
    for reason in sorted(skip_reasons, key=lambda r: -len(skip_reasons[r])):
        names = sorted(skip_reasons[reason])
        print(f"  {len(names)} skipped: {reason}")
        print(f"    {', '.join(names)}")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
