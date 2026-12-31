#!/usr/bin/env python3
"""Standalone-header compile check for the INFINITY compiler (v0.3).

Purpose: IC23-PX §15.3 requires headers to minimize unnecessary
dependencies, which in practice means every header is self-contained — it
compiles on its own with nothing but the repository include path, so a
consumer never needs to include prerequisite headers by hand. This script
enforces that property mechanically for every header under compiler/.

Wave verification requirement (v0.3 wave 1): the frozen contract headers of
the milestone (token.hpp, ast.hpp, type_table.hpp, semantic.hpp,
generics.hpp, the five IR headers, ...) must each stay includable in
isolation; a header that only compiles when some .cpp happened to include
its dependencies first is a latent build defect, not a pass.

Method: enumerate every compiler/**/*.hpp (recursive, sorted for
deterministic order); for each header H write a temp wrapper file that
contains exactly `#include "H"` (repository-relative path) into a temp
directory, then run

  g++ -std=c++23 -fsyntax-only -I<repo-root> -Wall -Wextra -Wpedantic
      -Wshadow -Wconversion -Wsign-conversion -Werror <wrapper>

PASS requires zero diagnostics (any warning is an error under -Werror, per
IC23-PX §9.8/§28.11 warnings resolved, never suppressed). -fsyntax-only
produces no binary output, so the check never dirties the tree. Each
failure is reported with the header name and the compiler output; exit
status is nonzero when any header fails.

Test evidence, not proof (IC23-PX Part XX §20.1; testing-validation skill).
"""
from __future__ import annotations

import pathlib
import subprocess
import sys
import tempfile

REPO = pathlib.Path(__file__).resolve().parent.parent
COMPILER_ROOT = REPO / "compiler"

# Mirrors the Makefile's strict diagnostic set exactly (IC23-PX §0.3: the
# rule set is compiler-specific and maintained, never copied blindly).
WARNING_FLAGS = ["-Wall", "-Wextra", "-Wpedantic", "-Wshadow",
                 "-Wconversion", "-Wsign-conversion", "-Werror"]
COMPILE_FLAGS = ["-std=c++23", "-fsyntax-only", f"-I{REPO}", *WARNING_FLAGS]
COMPILER = "g++"
# Generous per-header budget: a syntax-only check of one header must never
# approach this; a timeout is reported as a failure, not a hang.
TIMEOUT_SECONDS = 120


def enumerate_headers() -> list[pathlib.Path]:
    """Every header under compiler/, repository-relative, sorted."""
    return sorted((p.relative_to(REPO) for p in COMPILER_ROOT.rglob("*.hpp")),
                  key=lambda p: p.as_posix())


def check_header(wrapper_dir: pathlib.Path, index: int,
                 header: pathlib.Path) -> str | None:
    """Compiles one header standalone; returns a failure string or None."""
    wrapper = wrapper_dir / f"standalone_{index:03d}.cpp"
    wrapper.write_text(f'#include "{header.as_posix()}"\n', encoding="utf-8")
    try:
        proc = subprocess.run(
            [COMPILER, *COMPILE_FLAGS, str(wrapper)],
            capture_output=True,
            text=True,
            timeout=TIMEOUT_SECONDS,
        )
    except subprocess.TimeoutExpired:
        return (f"compile did not finish within {TIMEOUT_SECONDS}s "
                f"(wrapper {wrapper.name})")
    if proc.returncode != 0:
        output = (proc.stderr or proc.stdout or "").strip()
        if not output:
            output = f"exit {proc.returncode} with no diagnostics printed"
        return output
    # Zero diagnostics required: -Werror turns every warning into an error,
    # so a zero-exit means no warning fired either; a still-nonempty output
    # (notes without error status) is reported rather than ignored.
    leftover = (proc.stderr or "").strip()
    if leftover:
        return leftover
    return None


def main() -> int:
    if not COMPILER_ROOT.is_dir():
        print(f"check_headers: no compiler directory at {COMPILER_ROOT}")
        return 1
    headers = enumerate_headers()
    if not headers:
        print("check_headers: no headers found under compiler/")
        return 1
    failures = 0
    with tempfile.TemporaryDirectory(prefix="infc-headers-") as tmp:
        wrapper_dir = pathlib.Path(tmp)
        for index, header in enumerate(headers):
            reason = check_header(wrapper_dir, index, header)
            if reason is None:
                print(f"[pass] {header.as_posix()}")
                continue
            failures += 1
            print(f"[FAIL] {header.as_posix()}")
            for line in reason.splitlines():
                print(f"       {line}")
    print(f"check_headers: {len(headers) - failures} passed, "
          f"{failures} failed, {len(headers)} total")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
