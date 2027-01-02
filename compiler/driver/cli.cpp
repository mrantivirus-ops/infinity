// Driver-internal command-line parsing implementation.
#include "compiler/driver/cli.hpp"

namespace infinity::driver::cli {

namespace {

struct DumpFlag {
    const char* flag;
    DumpStage stage;
};

constexpr DumpFlag kDumpFlags[] = {
    {"--dump-tokens", DumpStage::Tokens},   {"--dump-ast", DumpStage::Ast},
    {"--dump-logical", DumpStage::LogicalIR}, {"--dump-hir", DumpStage::HIR},
    {"--dump-son", DumpStage::SoN},         {"--dump-mir", DumpStage::MIR},
    {"--dump-lir", DumpStage::LIR},
};

// Default ELF64 object path for --compile/--build: the input stem (file
// name minus its last extension, directory part kept) plus ".o" —
// "src/main.inf" -> "src/main.o"; a name without an extension gains only
// the suffix; a leading-dot name keeps its dot (".hidden" ->
// ".hidden.o"). Deterministic: the same input always yields the same path.
[[nodiscard]] std::string inputStemObject(const std::string& file) {
    const std::size_t slash = file.find_last_of('/');
    const std::size_t dot = file.find_last_of('.');
    const bool hasStemDot = dot != std::string::npos &&
                            (slash == std::string::npos ? dot > 0
                                                        : dot > slash + 1);
    return (hasStemDot ? file.substr(0, dot) : file) + ".o";
}

}  // namespace

Invocation parse(int argc, char** argv) {
    Invocation inv;
    const char* firstDump = nullptr;
    // Native-mode parse state: the -o value is kept aside until the whole
    // argv is known because its meaning depends on the mode (-o names the
    // object under --compile and the executable under --build).
    bool sawCompileFlag = false;
    bool runtimeObjGiven = false;
    std::string outputArg;
    const auto fail = [&inv](std::string message) {
        inv.usageError = true;
        inv.errorMessage = std::move(message);
        return inv;
    };
    for (int i = 1; i < argc; ++i) {
        const std::string arg = (argv[i] != nullptr) ? argv[i] : "";
        if (arg.empty()) {
            return fail("empty argument");
        }
        bool matchedDump = false;
        for (const DumpFlag& f : kDumpFlags) {
            if (arg == f.flag) {
                if (inv.options.dumpStage != DumpStage::None) {
                    return fail("only one dump stage may be selected ('" +
                                std::string(firstDump) + "' and '" + arg + "')");
                }
                inv.options.dumpStage = f.stage;
                firstDump = f.flag;
                matchedDump = true;
                break;
            }
        }
        if (matchedDump) {
            continue;
        }
        if (arg == "--no-verify") {
            inv.options.verifyAllStages = false;
        } else if (arg == "--interpret") {
            inv.options.interpret = true;
        } else if (arg == "--machine-diagnostics") {
            inv.options.machineDiagnostics = true;
        } else if (arg == "--compile") {
            inv.options.nativeCompile = true;
            sawCompileFlag = true;
        } else if (arg == "--build") {
            inv.options.nativeCompile = true;
            inv.options.linkExecutable = true;
        } else if (arg == "-o") {
            if (i + 1 >= argc) {
                return fail("option '-o' requires an output path argument");
            }
            const std::string value =
                (argv[i + 1] != nullptr) ? argv[i + 1] : "";
            ++i;  // consume the -o value
            if (value.empty()) {
                return fail("option '-o' requires a non-empty output path");
            }
            if (!outputArg.empty()) {
                return fail("multiple output paths given ('" + outputArg +
                            "' and '" + value + "')");
            }
            outputArg = value;
        } else if (arg == "--runtime-obj") {
            if (i + 1 >= argc) {
                return fail("option '--runtime-obj' requires a path argument");
            }
            const std::string value =
                (argv[i + 1] != nullptr) ? argv[i + 1] : "";
            ++i;  // consume the --runtime-obj value
            if (value.empty()) {
                return fail("option '--runtime-obj' requires a non-empty path");
            }
            if (runtimeObjGiven) {
                return fail("multiple runtime object paths given ('" +
                            inv.options.runtimeObjectPath + "' and '" +
                            value + "')");
            }
            inv.options.runtimeObjectPath = value;
            runtimeObjGiven = true;
        } else if (arg == "--help") {
            inv.help = true;
        } else if (arg == "--version") {
            inv.version = true;
        } else if (arg[0] == '-') {
            return fail("unknown option '" + arg + "'");
        } else {
            if (!inv.inputFile.empty()) {
                return fail("multiple input files given ('" + inv.inputFile +
                            "' and '" + arg + "')");
            }
            inv.inputFile = arg;
        }
    }
    if (!inv.usageError && !inv.help && !inv.version) {
        // Native-mode validation: the modes are mutually exclusive with the
        // interpreter and with each other's redundant spellings, and the
        // output-path options must name their consuming mode.
        if (inv.options.interpret && inv.options.nativeCompile) {
            return fail("'--interpret' cannot be combined with '--compile' or "
                        "'--build'");
        }
        if (sawCompileFlag && inv.options.linkExecutable) {
            return fail("'--build' implies '--compile'; pass only one");
        }
        if (!outputArg.empty() && !inv.options.nativeCompile) {
            return fail("'-o' requires '--compile' or '--build'");
        }
        if (runtimeObjGiven && !inv.options.linkExecutable) {
            return fail("'--runtime-obj' requires '--build'");
        }
        if (inv.inputFile.empty()) {
            return fail("no input file");
        }
        // Native output-path defaults (v0.4, docs/decisions.md):
        // --compile writes the input stem + ".o" (-o overrides); --build
        // links "a.out" (-o overrides the executable; the object stays at
        // the stem default).
        if (inv.options.linkExecutable) {
            inv.options.objectPath = inputStemObject(inv.inputFile);
            inv.options.outputPath =
                outputArg.empty() ? "a.out" : outputArg;
        } else if (inv.options.nativeCompile) {
            inv.options.objectPath =
                outputArg.empty() ? inputStemObject(inv.inputFile) : outputArg;
        }
        // Output-path collision guard (wave 3), AFTER the defaults are
        // resolved: the object writer truncates its output and the linker
        // writes over its own inputs, so a path naming an input file would
        // silently destroy the source (or the runtime shim) while the
        // compilation reports success; --build's object==output self-
        // collision makes the linker write over its own input.
        if (inv.options.nativeCompile) {
            const bool links = inv.options.linkExecutable;
            if (inv.options.objectPath == inv.inputFile ||
                (links && inv.options.outputPath == inv.inputFile)) {
                return fail("output path '" + inv.options.objectPath +
                            "' collides with the input file '" + inv.inputFile +
                            "' (the writer truncates its output)");
            }
            if (inv.options.runtimeObjectPath == inv.inputFile) {
                return fail("--runtime-obj path collides with the input file '" +
                            inv.inputFile + "'");
            }
            if (links && inv.options.objectPath == inv.options.outputPath) {
                return fail("object path and output path are both '" +
                            inv.options.outputPath +
                            "' — the linker would write over its own input");
            }
            if (links && inv.options.runtimeObjectPath == inv.options.outputPath) {
                return fail("--runtime-obj path collides with the output path '" +
                            inv.options.outputPath + "'");
            }
            if (links && inv.options.runtimeObjectPath == inv.options.objectPath) {
                return fail("--runtime-obj path collides with the object path '" +
                            inv.options.objectPath + "'");
            }
        }
    }
    return inv;
}

const char* usageText() {
    return "usage: infc [options] <file.inf>\n"
           "\n"
           "Options:\n"
           "  --dump-tokens          Dump the token stream after lexing, then stop.\n"
           "  --dump-ast             Dump the parsed AST after parsing, then stop.\n"
           "  --dump-logical         Dump LogicalIR after semantic analysis.\n"
           "  --dump-hir              Dump HIR.\n"
           "  --dump-son              Dump the effect-typed Sea of Nodes.\n"
           "  --dump-mir             Dump SSA CFG MIR.\n"
           "  --dump-lir             Dump pre-RA LIR.\n"
           "  --compile              Run the native backend chain (owner-selected\n"
           "                         instruction selection and register\n"
           "                         allocation, machine finalization, x86_64\n"
           "                         encoding) and write an ELF64 object file\n"
           "                         (default: the input stem + \".o\"; -o\n"
           "                         overrides). Dump flags print their\n"
           "                         artifact first and the chain still runs.\n"
           "  --build                --compile plus linking of an executable\n"
           "                         through the documented linker driver with\n"
           "                         the runtime shim object (default: a.out).\n"
           "  -o <path>              Output path: the object file with --compile,\n"
           "                         the executable with --build.\n"
           "  --runtime-obj <path>   Runtime shim object linked by --build\n"
           "                         (default: bin/runtime.o).\n"
           "  --no-verify            Skip per-stage IR verification (default: on,\n"
           "                         Design §27.3.2).\n"
           "  --interpret            Execute on the AST-level interpreter (conformance\n"
           "                         test vehicle; not a production execution path).\n"
           "  --machine-diagnostics  Emit machine-readable JSON diagnostics on stdout.\n"
           "  --help                 Show this help and exit.\n"
           "  --version              Show version information and exit.\n"
           "\n"
           "Exit codes:\n"
           "  0  success (all reached stages verified; interpreted program returned 0)\n"
           "  1  source program rejected (diagnostics reported); a linker failure\n"
           "     under --build is reported as a diagnostic\n"
           "  2  usage error\n"
           "  3  internal compiler error (IR verification/lowering defect)\n"
           "  4  interpreter runtime trap (E6001/E6002); with --interpret the exit\n"
           "     status is otherwise the interpreted program's own return value\n";
}

const char* versionText() {
    return "infc 0.4 (reference target profile x86_64-sysv-elf)\n";
}

}  // namespace infinity::driver::cli
