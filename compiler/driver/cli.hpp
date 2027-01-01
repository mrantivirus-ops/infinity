// Driver-internal command-line parsing. Not part of the tracked contract
// driver.hpp; it exists so the CLI surface is unit-testable without linking
// the whole pipeline (see docs/decisions.md).
// Contract basis: INFINITY Design Document v0.5 §10.3 (driver subsystem),
// §27.3.2 (verification default: every stage verified), §24.1 (stable
// machine-readable diagnostics), and — for the v0.4 native options
// --compile/--build/-o/--runtime-obj — §27.4/§45 Phase H and §38.6/§38.8
// (docs/decisions.md v0.4: object emission and platform linking). This layer
// also resolves the native output-path defaults (input stem + ".o", "a.out",
// "bin/runtime.o") recorded there. Exit-code conventions are defined by this
// driver and recorded in docs/decisions.md.
#pragma once

#include <string>
#include <vector>

#include "compiler/driver/driver.hpp"

namespace infinity::driver::cli {

struct Invocation {
    Options options;
    std::string inputFile;
    bool help{false};
    bool version{false};
    bool usageError{false};
    std::string errorMessage;
};

// Parses argv (argv[0] is the program name and is ignored). Deterministic:
// same argv always yields the same Invocation.
[[nodiscard]] Invocation parse(int argc, char** argv);

[[nodiscard]] const char* usageText();
[[nodiscard]] const char* versionText();

}  // namespace infinity::driver::cli
