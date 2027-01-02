#!/usr/bin/env python3
"""Stress-program generator for the IRC allocator benchmark (wave 4).

Generates a deterministic INFINITY program whose main function forces a
large interference graph: N locals live across a long statement stream,
with periodic copies (coalescing work) and a call (caller-clobber edges
for every live value). Syntax is the v0.1-v0.4 scalar subset pinned by
the golden suite (see tests/golden/020_locals_and_assign.inf).

Usage: gen_stress.py <locals> <ops> [out.inf]
"""
import sys


def gen(locals_n: int, ops: int) -> str:
    lines = []
    lines.append("u64 consume(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f) {")
    lines.append("    return a + b + c + d + e + f;")
    lines.append("}")
    lines.append("i32 main() {")
    # N locals initialized; all stay live across the whole body.
    for i in range(locals_n):
        lines.append(f"    u64 v{i} = {i + 1};")
    # Long op stream: rotate values through arithmetic so every local is
    # used and redefined; copies give the coalescer move work.
    for k in range(ops):
        i = k % locals_n
        j = (k + 1) % locals_n
        lines.append(f"    v{i} = v{i} + v{j};")
        if k % 16 == 15:
            lines.append(f"    u64 t{k} = v{i};")
            lines.append(f"    v{j} = t{k};")
        if k % 64 == 63:
            # A call with every 6th local live across it: live-through
            # values take caller-clobber interference edges.
            args = ", ".join(f"v{(k * 7 + s) % locals_n}" for s in range(6))
            lines.append(f"    v{i} = consume({args});")
    total = " + ".join(f"v{i}" for i in range(locals_n))
    lines.append(f"    u64 s = {total};")
    lines.append("    return s as i32;")
    lines.append("}")
    return "\n".join(lines) + "\n"


def main() -> int:
    if len(sys.argv) < 3:
        print(__doc__, file=sys.stderr)
        return 2
    try:
        locals_n = int(sys.argv[1])
        ops = int(sys.argv[2])
    except ValueError:
        print("gen_stress: <locals> and <ops> must be integers", file=sys.stderr)
        return 2
    if locals_n < 1:
        print("gen_stress: <locals> must be >= 1", file=sys.stderr)
        return 2
    if ops < 0:
        print("gen_stress: <ops> must be >= 0", file=sys.stderr)
        return 2
    out = sys.argv[3] if len(sys.argv) > 3 else "stress.inf"
    with open(out, "w", encoding="ascii") as f:
        f.write(gen(locals_n, ops))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
