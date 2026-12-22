#!/usr/bin/env python3
"""Z3 verification-condition harness for the INFINITY offline verification
workflow.

Contract basis: IC23-PX Edition 5.2, 20.3.3 (Z3 responsibilities), 34.5
(query records), 34.6 (result interpretation), and Part XXXIII 33.2 (this
harness is never invoked by the compiler or linker and is not part of any
build of the compiler itself).

Each VC file (verification/z3/vcs/*.smt2) starts with metadata comments:

    ; obligation: OB-TT-002
    ; description: ...
    ; source: <file the property is about>
    ; logic: QF_LIA
    ; expect: unsat
    ; assumptions: ...

The SMT-LIB body encodes the NEGATION of the obligation; `unsat` therefore
discharges it as candidate evidence only (IC23-PX 34.6). This harness NEVER
marks an obligation PROVED; PROVED requires kernel-checked Lean 4/HOL4
reconstruction or an independently checked proof certificate.

Outputs: verification/z3/results.json (machine-readable run record) and rows
appended to verification/ledger.md. Exit code 0 only if every VC returned its
expected result class.
"""

import datetime
import hashlib
import json
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
VC_DIR = os.path.join(HERE, "vcs")
RESULTS = os.path.join(HERE, "results.json")
LEDGER = os.path.join(os.path.dirname(HERE), "ledger.md")
TIMEOUT_SECONDS = 60
# Pinned options; recorded in every query record (IC23-PX 34.5).
OPTIONS = ["-smt2", "-T:60"]


def find_z3():
    for candidate in (shutil.which("z3"),
                      os.path.expanduser("~/.local/bin/z3"),
                      os.path.join(os.path.dirname(sys.executable), "z3")):
        if candidate and os.path.exists(candidate):
            return candidate
    return None


def sha256_file(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(65536), b""):
            digest.update(chunk)
    return digest.hexdigest()


def parse_metadata(path):
    keys = ("obligation", "description", "source", "logic", "expect", "assumptions")
    meta = {}
    with open(path, "r", encoding="utf-8") as handle:
        for line in handle:
            if not line.startswith(";"):
                break
            for key in keys:
                tag = "; " + key + ": "
                if line.startswith(tag):
                    meta[key] = line[len(tag):].strip()
    return meta


def main():
    z3 = find_z3()
    if z3 is None:
        print("FATAL: z3 binary not found (pip install z3-solver)", file=sys.stderr)
        return 2
    version = subprocess.run([z3, "--version"], capture_output=True, text=True,
                             check=True).stdout.strip()
    records = []
    failures = 0
    for name in sorted(os.listdir(VC_DIR)):
        if not name.endswith(".smt2"):
            continue
        path = os.path.join(VC_DIR, name)
        meta = parse_metadata(path)
        expect = meta.get("expect", "unsat")
        try:
            proc = subprocess.run([z3] + OPTIONS + [path], capture_output=True,
                                  text=True, timeout=TIMEOUT_SECONDS + 5)
            if "(error" in proc.stdout or "(error" in proc.stderr:
                # Malformed query: solver diagnostics present. IC23-PX 34.6:
                # a malformed query FAILS the obligation, never passes it.
                actual = "malformed-query"
            elif proc.stdout.strip():
                actual = proc.stdout.strip().splitlines()[-1].strip()
            else:
                actual = "no-output"
        except subprocess.TimeoutExpired:
            actual = "timeout"
        ok = (actual == expect)
        if not ok:
            failures += 1
        records.append({
            "obligation": meta.get("obligation", "?"),
            "file": os.path.relpath(path, ROOT),
            "query_sha256": sha256_file(path),
            "description": meta.get("description", ""),
            "source": meta.get("source", ""),
            "logic": meta.get("logic", "?"),
            "solver": {
                "path": z3,
                "version": version,
                "binary_sha256": sha256_file(z3),
            },
            "options": OPTIONS,
            "timeout_seconds": TIMEOUT_SECONDS,
            "assumptions": meta.get("assumptions", ""),
            "expected_result_class": expect,
            "actual_result": actual,
            "evidence_class": "candidate" if ok else "failure",
            "registry_status_after_run":
                "IN_PROGRESS (unsat candidate; awaiting Lean/HOL4 reconstruction)"
                if ok else "FAILED/INCONCLUSIVE (IC23-PX 34.6)",
        })
        print(("OK   " if ok else "FAIL ") + meta.get("obligation", "?") +
              " " + name + ": expected " + expect + ", got " + actual)
    payload = {
        "harness": "verification/z3/run_vcs.py",
        "run_date": datetime.date.today().isoformat(),
        "z3_version": version,
        "records": records,
    }
    with open(RESULTS, "w", encoding="utf-8") as handle:
        json.dump(payload, handle, indent=2)
        handle.write("\n")
    with open(LEDGER, "a", encoding="utf-8") as handle:
        for record in records:
            handle.write(
                "| " + record["obligation"] + " | z3 (" + version.split()[2] +
                ") | " + record["file"] + " | " + record["actual_result"] +
                " (expected " + record["expected_result_class"] + ") | " +
                record["evidence_class"] + " | " + payload["run_date"] + " |\n")
    return 0 if failures == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
