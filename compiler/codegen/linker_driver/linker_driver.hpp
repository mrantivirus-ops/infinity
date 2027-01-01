// INFINITY linker driver: the documented driver interface between the v0.4
// object pipeline and the platform linker.
// Contract basis: INFINITY Design Document v0.5 §38.6 step 1 (emit
// standards-compliant objects and invoke the platform linker through a
// documented driver interface; the driver owns command construction,
// response files, and diagnostic translation, and must not silently link
// host libraries into a cross-target build), §38.5 (explicit relocation and
// code models; the recorded v0.4 link model is a static-style non-PIE
// executable), §38.8 (process entry uses the platform's normal executable
// startup; the compiled main() is C-ABI-compatible and its return value
// becomes the process exit status), §27.3.3 (no implicit target
// assumptions: the linked target is the recorded x86_64-sysv-elf reference
// profile of docs/decisions.md v0.4 — never a fact inferred from the build
// host; the toolchain identity is RECORDED, not assumed), §21.1/§35.11 (C
// ABI boundary: the runtime shim resolves the §6.2 builtin symbols);
// IC23-PX §9.9 (reproducible build record: commandOut carries the exact
// link command plus the resolved tool identity as a development-build
// manifest-lite record, NOT a release manifest), §12.2 (explicit error
// contract), §12.5 (bounded capture), §15.3 (self-contained header).
//
// Recorded link model (docs/decisions.md v0.4): the executed command is
//   <tool> '<objectPath>' '<runtimeObjectPath>' -o '<outputPath>' -no-pie
// where <tool> is resolved as the value of the INFINITY_CC environment
// variable when set, otherwise "cc". -no-pie keeps the machine encoder's
// absolute 64-bit symbol addressing valid (§38.5; §46 v0.4 branch of
// decisions.md). Paths are single-quoted because popen(3) executes the
// command through /bin/sh; a path containing a byte that cannot be
// represented inside a single-quoted shell argument (a single quote or any
// control character) is rejected with a diagnostic instead of being
// silently re-interpreted by the shell. The tool string is configuration,
// not untrusted input: it is passed through verbatim (it may name a tool
// with arguments, for example a compile cache wrapper) and is never quoted.
//
// Observable contract of linkExecutable:
//   - Deterministic: identical inputs in an identical environment produce
//     an identical command, record, and outcome. No environment mutation
//     occurs (the only environment access is the getenv read of
//     INFINITY_CC).
//   - Both input objects (objectPath, runtimeObjectPath) are existence
//     probed (open for binary read) before invocation; a missing or
//     unreadable input fails with a diagnostic and a false return.
//   - The linker runs with stdout and stderr captured through one pipe
//     (appended "2>&1"); its POSIX wait status is decoded from pclose(3):
//     WIFEXITED/WEXITSTATUS yields the exit code, WIFSIGNALED/WTERMSIG
//     yields the terminating signal, and -1 is a pclose failure. Any
//     outcome other than a zero exit code is a failure reported through
//     the diagnostic engine with the captured linker output attached as a
//     note, truncated to a documented bound (4000 characters); capture
//     itself is capped at 64 KiB in memory while the pipe is still drained
//     to EOF so the child cannot block on a full pipe.
//   - On success, and only on success, *commandOut (when commandOut is
//     non-null) receives the exact link command (without the "2>&1"
//     capture redirection appended for execution) followed by '\n' and the
//     resolved tool identity line: the first line of "<tool> --version"
//     output (also run once through popen with combined capture). If the
//     identity cannot be resolved, the placeholder
//     "<tool identity unavailable>" is recorded and the link still
//     succeeds. commandOut is not written on failure.
//   - All failures are reported through diag::DiagnosticEngine and return
//     false; there are no printf-style error paths. No source position
//     exists for a toolchain failure, so the reported span is the invalid
//     span and renders as "<unknown>". diagnostics.hpp v0.4 defines no
//     linker-driver code, so E4002 (IrLoweringError, the backend-chain
//     error class) is borrowed following the recorded E3013 borrow
//     precedent (docs/decisions.md v0.3 ledger); a dedicated diagnostic
//     code remains an OPEN owner decision.
//   - No deliberate throw paths: every C library call is exception-free
//     and every failure is a diagnostic plus a false return. The popen
//     FILE* is guarded by an RAII wrapper whose destructor calls pclose,
//     so a child process is never leaked past function exit.
#pragma once

#include <string>

#include "compiler/diagnostics/diagnostics.hpp"

namespace infinity::codegen {

// One link request: the ELF64 relocatable object emitted by the INFINITY
// object writer, the pre-built runtime shim object (runtime/
// infinity_runtime.c compiled into bin/runtime.o per runtime/README.md),
// and the executable to produce. Paths are used as given (no
// canonicalization); both input objects are probed for readability before
// the platform linker is invoked.
struct LinkRequest {
    std::string objectPath;         // ELF object emitted by the compiler
    std::string outputPath;         // executable to produce
    std::string runtimeObjectPath;  // pre-built runtime shim object
};

// Links one executable through the platform linker. Returns true only when
// the linker exited with status zero; every failure path reports one
// diagnostic through `diags` and returns false. See the file comment above
// for the complete recorded contract.
[[nodiscard]] bool linkExecutable(const LinkRequest& request,
                                   diag::DiagnosticEngine& diags,
                                   std::string* commandOut);

}  // namespace infinity::codegen
