# INFINITY Runtime Shim

Document ID: runtime shim reference for the v0.4 native path.

## Purpose

`runtime/infinity_runtime.c` is the external C-ABI boundary for AOT-compiled
INFINITY programs. It defines exactly the three LOCKED basic allocation
builtins of INFINITY Design Document v0.5 §6.2 so that the external symbol
references the compiler emits (`Malloc`, `Realloc`, `Free`) resolve at link
time (Design §21.1, §35.11; docs/decisions.md v0.4 "Runtime boundary" row).

The shim is deliberately minimal. It contains no language runtime of its own:
no allocation wrapper policy and no symbols beyond the three builtins.
Platform libc symbols that a program declares itself (for example `puts`)
resolve against the normal platform link, not against this shim.

Wave-4 amendment (docs/decisions.md "Wave 4"): the shim additionally
installs a SIGFPE reporter at process startup — one constructor performing
a single `sigaction(2)` call, no other startup work and no other global
state. A native divide fault (integer division by zero; the encoder's
divisor==-1 wrap guard removes the INT_MIN/-1 overflow case) is reported
as the E6001-class runtime trap diagnostic on stderr and the process
exits with status 4 — the same observable trap class as the interpreter's
conformance vehicle, which makes division-by-zero programs differentially
comparable instead of a recorded deviation. Generated code pays nothing:
the hardware raises the fault and the handler reports it (no per-division
zero-check is emitted). If the installation fails, the process keeps the
default SIGFPE disposition (the pre-wave-4 behavior). A program that
installs its own SIGFPE handler owns the signal from then on.

## Symbols and Signatures

| Symbol | Signature | Defined behavior |
|---|---|---|
| `Malloc` | `void* Malloc(unsigned long size)` | wraps `malloc`; null on allocation failure |
| `Realloc` | `void* Realloc(void* ptr, unsigned long size)` | wraps `realloc`; C-family resize contract |
| `Free` | `void Free(void* ptr)` | wraps `free`; null pointer is a no-op |

The `unsigned long` parameter mirrors the INFINITY `size` type under the
LP64 data model of the recorded `x86_64-sysv-elf` reference profile
(Design §35.14). The internal cast to `size_t` keeps the call correct under
any data model where the two types differ.

## ABI and Object Rules

The three functions use the platform C ABI of the reference profile
(System V AMD64, Design §35.11) and C symbol naming with no mangling. The
translation unit defines exactly these three global symbols and introduces
no others; it performs no static initialization, so the object file adds no
work to process startup (IC23-PX §1.4).

The file is C99. Its style stays freestanding-friendly; it is a hosted
translation unit only because `Malloc`/`Realloc`/`Free` call the platform
allocator from `<stdlib.h>`.

## Build Rule

The repository Makefile builds the shim into `bin/runtime.o`:

```
cc -std=c99 -Wall -Wextra -Werror -c runtime/infinity_runtime.c -o bin/runtime.o
```

The rule mirrors the strict warning policy of the C++ build for the C part
of the runtime boundary. The compiled object is linked into every
executable produced by the native path.

## Link Model

The recorded v0.4 link model (docs/decisions.md) is a static-style,
non-position-independent executable produced through the platform linker.
The linker driver (`compiler/codegen/linker_driver/linker_driver.hpp`,
Design §38.6 step 1) owns command construction and diagnostic translation
and records the exact command plus the resolved tool identity as a
development-build record (IC23-PX §9.9 manifest-lite, not a release
manifest).

The executed command has the shape:

```
<cc> <object> <bin/runtime.o> -o <output> -no-pie
```

`-no-pie` keeps the machine encoder's absolute 64-bit symbol addressing
valid (Design §38.5). The linked target is the recorded
`x86_64-sysv-elf` profile; the toolchain identity is recorded from the
tool itself, never assumed from the build host.

## Startup Story

Process entry follows the platform's normal executable startup contract
(Design §38.8). The platform C runtime owns process entry, environment
setup, and TLS setup, then calls the compiled `main()`, which is
C-ABI-compatible under System V AMD64. The `i32` return value of `main`
becomes the process exit status.

No global destruction is auto-registered at process exit (Design §38.8
manual-lifetime direction); any shutdown behavior must be explicit in the
program. v0.4 has no module initializers: globals are zero-initialized BSS
symbols, and dynamic global initialization remains the recorded v0.1 HIR
contract gap (docs/decisions.md). The shim's only startup contribution is
the wave-4 SIGFPE reporter constructor (one `sigaction` call; see the
Purpose amendment). Accepted-risk note: the reporter's one-line diagnostic
uses `fprintf(3)`/`fflush(3)`, which are not async-signal-safe in the
strict POSIX sense; a divide fault cannot occur inside libc stdio for
generated code (no call intervenes between the faulting instruction and
the handler), so the risk is theoretical and recorded here rather than
replaced with a raw `write(2)` build.

## Semantics Against the Interpreter Vehicle

The AST-level interpreter (`compiler/driver/interpreter.cpp`) is the
conformance vehicle; the native path is the AOT build. The table records
every observable difference between the two for the §6.2 interface. The
native column is the reference platform (`x86_64-sysv-elf`, glibc) as
observed on this build environment; the C standard permits other platforms
to differ where noted.

| Situation | Interpreter vehicle | Native shim (this runtime) |
|---|---|---|
| `Malloc` allocation failure | returns null | returns null (platform contract); no divergence |
| `Malloc(0)` | distinct non-null pointer (one byte of slop) | glibc returns a distinct non-null pointer; the C standard permits null, so a different platform may diverge |
| Alignment of a `Malloc` result | 16 bytes | platform `malloc` alignment; 16 bytes on the reference platform, no divergence there |
| Contents of a fresh block | reads as zero (bump-arena vehicle artifact) | uninitialized, per the §6.2 language contract ("not automatically initialized"); the interpreter's zero fill is a vehicle artifact, not a language promise |
| `Realloc(null, n)` | behaves as `Malloc(n)` | `realloc(NULL, n)` behaves as `malloc(n)`; no divergence |
| `Realloc` failure | returns null; original allocation stays valid | same C standard contract; no divergence |
| Content preservation on grow or shrink | bytes up to the smaller size preserved | same `realloc` contract; no divergence |
| `Realloc(ptr, 0)` | fresh distinct non-null block; old block released | glibc returns null and releases the old block; the C standard leaves zero-size `realloc` to the platform contract (§6.2 wording), so this is a documented divergence |
| `Free(null)` | no-op | no-op (`free(NULL)`); no divergence |
| `Free` of a pointer not from `Malloc` | accepted as a no-op (bump arena never reuses addresses) | undefined behavior per the C standard; glibc detects most heap corruption and aborts; divergence |
| Double free | runtime trap, diagnostic E6001 | undefined behavior; glibc usually detects it and aborts the process (SIGABRT) instead of reporting a diagnostic; divergence |
| `Realloc` of a freed or never-allocated pointer | runtime trap, diagnostic E6001 | undefined behavior; divergence |
| Integer division by zero | runtime trap, diagnostic E6001, exit 4 | wave-4: the SIGFPE reporter emits the E6001-class diagnostic and exits 4 — the same trap class; comparable (no divergence of class) |

The interpreter's tolerance of foreign frees exists only because its bump
arena never reuses addresses. The native runtime deliberately does not
replicate that tolerance: a validity-tracking allocator would add hidden
runtime machinery that §6.2 and §6.4 do not require, and the native
contract above documents exactly what the program may rely on.

## Verification Performed

The following checks were run for this file set and pass:

- `cc -std=c99 -Wall -Wextra -Werror -c runtime/infinity_runtime.c` compiles
  with zero diagnostics; `nm` on the object shows the three defined global
  symbols (`Malloc`, `Realloc`, `Free`) plus the wave-4 local SIGFPE-reporter
  constructor in `.init_array`, with `malloc`, `realloc`, `free`,
  `sigaction`, and stdio/`_exit` references undefined.
- A C harness under `/tmp` declaring the three symbols was compiled,
  linked with this object through `cc ... -no-pie`, and executed: the
  symbols resolved, `Malloc(0)` returned distinct non-null pointers,
  grow and shrink preserved bytes, alignment was 16 bytes,
  `Realloc(ptr, 0)` returned null on this platform, `Free(null)` was a
  no-op, and the program exited with status 0.
- `g++ -std=c++23 -fsyntax-only` with the repository's strict warning set
  passes for `compiler/codegen/linker_driver/linker_driver.cpp` and for
  the header compiled standalone.
- A harness under `/tmp` exercised the linker driver: success path
  (record contains the exact command and tool identity), missing input
  (fail-closed diagnostic), non-object input (linker output captured
  through the diagnostic), unsafe path rejection, and the `INFINITY_CC`
  override; the produced executable is an ELF `EXEC` (non-PIE) type.

No claim beyond these checks is made; this runtime is not release
certified.

## References

- INFINITY Design Document v0.5: §6.2 (LOCKED basic allocation interface),
  §21.1 and §35.11 (C ABI), §35.14 (x86_64-sysv-elf profile), §38.5 and
  §38.6 (link models and linker strategy), §38.8 (process entry).
- docs/decisions.md: v0.4 milestone (link model and runtime boundary rows)
  and the v0.1 "Memory in interpreter" row.
- compiler/driver/interpreter.cpp: the conformance-vehicle semantics
  mirrored above.
- compiler/codegen/linker_driver/linker_driver.hpp: the documented driver
  interface that consumes `bin/runtime.o`.
- IC23-PX 5.2: §0.3 rule classifications, §1.4 startup, §9.9 build
  record, §12.5 bounded behavior.
