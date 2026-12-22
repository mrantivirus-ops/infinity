#!/usr/bin/env python3
"""Golden/integration test harness for the INFINITY v0.1 compiler (infc).

Runs every case under tests/golden/ against the compiler binary and checks
the documented exit-code conventions (compiler/driver/cli.cpp):
  0  success (all reached stages verified; interpreted program returned 0)
  1  source program rejected (diagnostics reported)
  2  usage error
  3  internal compiler error (IR verification/lowering defect)
  4  interpreter runtime trap; with --interpret the exit status is
     otherwise the interpreted program's own return value

Each case is a directory (or pair of files) named <case>.inf plus an
expectation file <case>.expect (JSON): {"exit": <int>, "flags": [...],
"stdout": <optional substring>, "stderr": <optional substring>}.
Conformance cases run with --interpret and compare the interpreted exit
status; dump cases check the dump output contains the given lines.

Exit status of this script: 0 when every case passes, 1 otherwise.
Test evidence, not proof (IC23-PX Part XX §20.1; testing-validation skill).
"""
from __future__ import annotations

import json
import pathlib
import subprocess
import sys
import tempfile

REPO = pathlib.Path(__file__).resolve().parent.parent
GOLDEN = REPO / "tests" / "golden"


def run_case(compiler: pathlib.Path, case: pathlib.Path) -> list[str]:
    """Runs one golden case; returns a list of failure descriptions."""
    source = case.with_suffix(".inf")
    expect_path = case.with_suffix(".expect")
    if not source.exists():
        return [f"missing source {source.name}"]
    if not expect_path.exists():
        return [f"missing expectation {expect_path.name}"]
    try:
        expect = json.loads(expect_path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as exc:
        return [f"invalid expectation JSON: {exc}"]

    flags = expect.get("flags", ["--interpret"])
    with tempfile.TemporaryDirectory() as tmp:
        staged = pathlib.Path(tmp) / source.name
        staged.write_bytes(source.read_bytes())
        proc = subprocess.run(
            [str(compiler), *flags, str(staged)],
            capture_output=True,
            text=True,
            timeout=30,
        )
    failures = []
    want_exit = expect.get("exit")
    if want_exit is not None and proc.returncode != want_exit:
        failures.append(
            f"exit {proc.returncode} != expected {want_exit}"
        )
    want_out = expect.get("stdout")
    if want_out is not None and want_out not in proc.stdout:
        failures.append(f"stdout missing {want_out!r}")
    want_err = expect.get("stderr")
    if want_err is not None and want_err not in proc.stderr:
        failures.append(f"stderr missing {want_err!r}")
    # The compiler must never die from a signal on valid or invalid input.
    if proc.returncode < 0:
        failures.append(f"terminated by signal {-proc.returncode}")
    return failures


def main() -> int:
    compiler = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else REPO / "bin" / "infc"
    if not compiler.exists():
        print(f"golden: compiler binary not found: {compiler}")
        return 1
    if not GOLDEN.is_dir():
        print(f"golden: no golden directory at {GOLDEN}")
        return 1

    cases = sorted({p.with_suffix("") for p in GOLDEN.glob("*.inf")})
    passed = failed = 0
    for case in cases:
        failures = run_case(compiler, case)
        if failures:
            failed += 1
            print(f"[FAIL] {case.name}")
            for f in failures:
                print(f"       {f}")
        else:
            passed += 1
            print(f"[pass] {case.name}")
    print(f"golden: {passed} passed, {failed} failed, {passed + failed} total")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
