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

}  // namespace

Invocation parse(int argc, char** argv) {
    Invocation inv;
    const char* firstDump = nullptr;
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
    if (!inv.usageError && !inv.help && !inv.version && inv.inputFile.empty()) {
        return fail("no input file");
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
           "  --dump-hir             Dump HIR.\n"
           "  --dump-son             Dump the effect-typed Sea of Nodes.\n"
           "  --dump-mir             Dump SSA CFG MIR.\n"
           "  --dump-lir             Dump pre-RA LIR (owner-reserved backend not run).\n"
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
           "  1  source program rejected (diagnostics reported)\n"
           "  2  usage error\n"
           "  3  internal compiler error (IR verification/lowering defect)\n"
           "  4  interpreter runtime trap (E6001/E6002); with --interpret the exit\n"
           "     status is otherwise the interpreted program's own return value\n";
}

const char* versionText() {
    return "infc 0.3 (reference target profile x86_64-sysv-elf)\n";
}

}  // namespace infinity::driver::cli
