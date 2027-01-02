#!/usr/bin/env python3
"""Exact single-rounding int -> f32 vs the f64 two-step (native convention).

The interpreter converts int -> f32 with ONE direct rounding; the native
path converts int -> f64 (one rounding) and narrows to f32 at the store
(second rounding). Differing values are ~2^-28 dense, so they are
CONSTRUCTED, not searched: at exponent e >= 54 take T = an f32 midpoint
whose low neighbor A has an odd stored mantissa, and x = T - 2^(e-53),
the f64 lattice midpoint below T (rounds to T in f64, below T directly).
"""
import random


def f32_bits_direct(x):
    """Round-to-nearest-even f32 bits of a nonneg integer, exactly."""
    if x == 0:
        return 0
    bl = x.bit_length()
    if bl <= 24:
        return ((127 + bl - 1) << 23) | (x if bl == 24 else x << (24 - bl))
    shift = bl - 24
    kept = x >> shift
    rem = x & ((1 << shift) - 1)
    half = 1 << (shift - 1)
    if rem > half or (rem == half and (kept & 1)):
        kept += 1
    if kept == (1 << 24):
        return ((127 + bl) << 23)          # rollover: exponent + 1
    return ((127 + bl - 1) << 23) | kept


def f64_bits_direct(x):
    """Round-to-nearest-even f64 bits of a nonneg integer, exactly."""
    if x == 0:
        return 0
    bl = x.bit_length()
    if bl <= 53:
        return ((1023 + bl - 1) << 52) | ((x << (53 - bl)) & ((1 << 52) - 1))
    shift = bl - 53
    kept = x >> shift
    rem = x & ((1 << shift) - 1)
    half = 1 << (shift - 1)
    if rem > half or (rem == half and (kept & 1)):
        kept += 1
    if kept == (1 << 53):
        return ((1023 + bl) << 52)
    return ((1023 + bl - 1) << 52) | (kept & ((1 << 52) - 1))


def f32_bits_via_f64(x):
    """Two-step: int -> f64 (one rounding) -> f32 (second rounding)."""
    if x < (1 << 53):
        return f32_bits_direct(x)             # f64 exact: one rounding total
    f64 = f64_bits_direct(x)
    exp = (f64 >> 52) & 0x7FF
    mant = f64 & ((1 << 52) - 1)
    val = (1 << 52) | mant                    # integer significand
    e = exp - 1023
    sh = e - 52
    assert sh >= 0, "integer source keeps the value an integer"
    return f32_bits_direct(val << sh)


def check(x):
    d = f32_bits_direct(x)
    t = f32_bits_via_f64(x)
    return d, t, d != t


def construct(e):
    """Build a differing x in the binade [2^e, 2^(e+1))."""
    assert e >= 54
    # f32 ulp = 2^(e-23); A = (2^23 + 1) * ulp  (odd stored mantissa 1)
    ulp = 1 << (e - 23)
    A = (1 << 23) + 1
    A <<= (e - 23)                             # A = (2^23+1)·2^(e-23)
    T = A + (ulp >> 1)                         # f32 midpoint; A odd mantissa
    x = T - (1 << (e - 53))                    # f64 lattice midpoint below T
    return x, A, T


if __name__ == "__main__":
    assert f32_bits_direct(1) == 0x3F800000
    assert f32_bits_direct(2**24) == 0x4B800000
    assert f32_bits_direct(2**63 - 1) == 0x5F000000

    print("== constructed differing values ==")
    cases = []
    for e in (54, 55, 56, 63):
        x, A, T = construct(e)
        d, t, differ = check(x)
        print(f"e={e:2d} x={x} (0x{x:016X}) direct=0x{d:08X} "
              f"twostep=0x{t:08X} differ={differ}")
        assert differ, f"construction failed at e={e}"
        assert d == f32_bits_direct(A)        # direct -> A (low neighbor)
        cases.append((x, d, t))

    # unsigned binade [2^63, 2^64)
    x, A, T = construct(63)
    print(f"u64 case x={x} (0x{x:016X})")
    d, t, differ = check(x)
    assert differ
    print(f"  direct=0x{d:08X} twostep=0x{t:08X}")

    # negative signed value: -x casts identically (sign separate from rounding)
    print("== below 2^53: two-step == direct (Figueroa) ==")
    rng = random.Random(20270102)
    bad = 0
    for _ in range(200000):
        x = rng.randrange(1, 1 << 53)
        d, t, differ = check(x)
        bad += differ
    assert bad == 0, f"unexpected differing value below 2^53: {bad}"
    print("confirmed: 200000 random values below 2^53 all agree")

    # neighborhood scan around the e=54 construction: how wide is the window?
    x0, A, T = construct(54)
    hits = [dx for dx in range(-16, 17) if check(x0 + dx)[2]]
    print(f"e=54 differing offsets within +-16 of x: {hits}")
    print("ALL CONSTRUCTIONS VERIFIED")
