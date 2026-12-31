#!/usr/bin/env python3
"""Lexer fuzz harness for the INFINITY v0.1 compiler (infc).

Design §12.1 (lexer tests including malformed and Unicode input) and the
lexer totality obligation (verification/obligations.json OB-FE-001):
tokenize() must terminate on every byte input, always append Eof, and report
malformed input as diagnostics rather than crashing, hanging, or producing
out-of-buffer spans.

This harness feeds random and adversarial byte strings to the compiler with
--dump-tokens and verifies:
  - the process exits within the timeout (termination, no hang),
  - the exit status is one of {0, 1} (0 clean input, 1 diagnostics) and
    never a signal death, crash dump, or ICE exit 3,
  - no sanitizer output on stderr when built SAN=1 (the string
    "AddressSanitizer"/"runtime error:" must never appear).

The fuzz seed is deterministic (seeded PRNG); failures print the exact
reproducible input as a hex string. Test evidence, not proof (IC23-PX Part
XX §20.1; testing-validation skill).
"""
from __future__ import annotations

import argparse
import pathlib
import random
import string
import subprocess
import sys
import tempfile

REPO = pathlib.Path(__file__).resolve().parent.parent

# Structurally interesting bytes: ASCII letters, digits, punctuation used
# by the lexer, whitespace, and high bytes (UTF-8 lead/continuation bytes,
# invalid sequences).
ALPHABET = [
    *(string.ascii_letters.encode()),
    *(b"0123456789"),
    *(b"+-*/%<>=!&|^~?:;,(){}[]."),
    *(b" \t\n\r"),
    *(b"_"),
    0x00, 0x7F,
    0x80, 0x8F,  # invalid UTF-8 continuation byte as lead
    0xC3, 0xA9,  # valid 2-byte sequence (é)
    0xE6, 0x97, 0xA5,  # valid 3-byte sequence (日)
    0xF0, 0x9F, 0x98, 0x80,  # valid 4-byte sequence (emoji)
    0xC0, 0x80,  # overlong encoding (invalid)
    0xFF,  # never valid UTF-8
]

BAN_PATTERNS = (b"AddressSanitizer", b"runtime error:", b"UndefinedBehaviorSanitizer",
                b"LeakSanitizer")


def run_one(compiler: pathlib.Path, data: bytes) -> str | None:
    """Runs the compiler over one input; returns a failure string or None."""
    with tempfile.TemporaryDirectory() as tmp:
        path = pathlib.Path(tmp) / "fuzz.inf"
        path.write_bytes(data)
        try:
            proc = subprocess.run(
                [str(compiler), "--dump-tokens", str(path)],
                capture_output=True,
                timeout=10,
            )
        except subprocess.TimeoutExpired:
            return "timeout: lexer did not terminate (OB-FE-001 totality breach)"
    if proc.returncode < 0:
        return f"killed by signal {-proc.returncode}"
    if proc.returncode not in (0, 1):
        return f"exit {proc.returncode} (expected 0 or 1, not ICE/usage)"
    for pattern in BAN_PATTERNS:
        if pattern in proc.stderr:
            return f"sanitizer report on stderr: {pattern!r}"
    return None


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler", nargs="?", default=str(REPO / "bin" / "infc"))
    parser.add_argument("--rounds", type=int, default=400)
    parser.add_argument("--seed", type=int, default=20261222)
    args = parser.parse_args()
    compiler = pathlib.Path(args.compiler)
    if not compiler.exists():
        print(f"fuzz: compiler binary not found: {compiler}")
        return 1

    rng = random.Random(args.seed)
    failures = 0
    for i in range(args.rounds):
        # Mix structured and unstructured inputs.
        mode = rng.randrange(4)
        if mode == 0:
            data = bytes(rng.choice(ALPHABET) for _ in range(rng.randrange(1, 64)))
        elif mode == 1:
            data = bytes(rng.getrandbits(8) for _ in range(rng.randrange(1, 64)))
        elif mode == 2:
            # Repeated fragments of token-shaped text. Includes the v0.3
            # keywords "type" and "distinct" so their lexer paths are fuzzed.
            parts = [b"i32", b"0x", b"1e+", b"/*", b"*/", b"\"", b"\\",
                      b"\xc3\xa9", b"while", b"123", b"..", b"@ ",
                      b"type", b"distinct"]
            data = b" ".join(rng.choice(parts) for _ in range(rng.randrange(1, 12)))
        else:
            # Long pathological single constructs (budget/bounds paths).
            data = bytes([ord("0"), ord("b")]) + b"1" * rng.choice([500, 5000]) \
                if rng.getrandbits(1) else b"/*" + b"x" * 3000
        reason = run_one(compiler, data)
        if reason is not None:
            failures += 1
            print(f"[FAIL] round {i}: {reason}")
            print(f"       input: {data.hex()}")
            if failures >= 10:
                print("fuzz: too many failures, stopping")
                break
    print(f"fuzz: {args.rounds} rounds, {failures} failures (seed {args.seed})")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
