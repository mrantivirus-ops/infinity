// Wave 3 CLI parse unit tests (v0.4).
// Contract basis: INFINITY Design Document v0.5 §10.3 (driver subsystem),
// §24.1 (stable machine-readable diagnostics), §27.3.2 (verification
// default), and docs/decisions.md "v0.4 milestone" (native options
// --compile/--build/-o/--runtime-obj, the output-path defaults input
// stem + ".o" / "a.out" / "bin/runtime.o") plus the wave-3 output-path
// collision guard. This layer exists exactly to be unit-testable without
// linking the pipeline (cli.hpp's stated reason) — wave 3 closes the
// coverage gap: every rejection class, the default table, and the
// collision guard now have machine-runnable checks.
#include "compiler/driver/cli.hpp"
#include "test_framework.hpp"

#include <string>
#include <vector>

using namespace infinity;
using driver::cli::parse;

namespace {

// argv builder: {"infc", args...}.
std::vector<char*> argvOf(const std::vector<std::string>& args,
                          std::vector<std::string>& storage) {
    storage = args;
    std::vector<char*> argv;
    argv.push_back(const_cast<char*>("infc"));
    for (std::string& arg : storage) {
        argv.push_back(arg.data());
    }
    argv.push_back(nullptr);
    return argv;
}

// A rejected parse must set usageError and a non-empty message.
bool rejected(const std::vector<std::string>& args) {
    std::vector<std::string> storage;
    std::vector<char*> argv = argvOf(args, storage);
    const driver::cli::Invocation inv =
        parse(static_cast<int>(argv.size() - 1), argv.data());
    return inv.usageError && !inv.errorMessage.empty();
}

driver::cli::Invocation parseOf(const std::vector<std::string>& args) {
    std::vector<std::string> storage;
    std::vector<char*> argv = argvOf(args, storage);
    return parse(static_cast<int>(argv.size() - 1), argv.data());
}

}  // namespace

// (w3-cli-1) Unknown options are usage errors.
INF_TEST(cli_rejects_unknown_option) {
    INF_CHECK(rejected({"--wat", "x.inf"}));
}

// (w3-cli-2) A missing option value is a usage error (both -o and
// --runtime-obj).
INF_TEST(cli_rejects_missing_option_values) {
    INF_CHECK(rejected({"-o"}));
    INF_CHECK(rejected({"--compile", "-o"}));
    INF_CHECK(rejected({"--build", "--runtime-obj"}));
}

// (w3-cli-3) The interpreter excludes the native modes; --build implies
// --compile (no redundant spelling).
INF_TEST(cli_rejects_mode_conflicts) {
    INF_CHECK(rejected({"--interpret", "--compile", "x.inf"}));
    INF_CHECK(rejected({"--interpret", "--build", "x.inf"}));
    INF_CHECK(rejected({"--compile", "--build", "x.inf"}));
}

// (w3-cli-4) Output-path options name their consuming mode.
INF_TEST(cli_rejects_misplaced_output_options) {
    INF_CHECK(rejected({"-o", "y.o", "x.inf"}));              // no native mode
    INF_CHECK(rejected({"--runtime-obj", "r.o", "x.inf"}));  // no --build
}

// (w3-cli-5) Repeated/empty/multiple-input argument classes.
INF_TEST(cli_rejects_repeated_and_malformed_arguments) {
    INF_CHECK(rejected({"--compile", "-o", "a.o", "-o", "b.o", "x.inf"}));
    INF_CHECK(rejected({"--build", "--runtime-obj", "a.o", "--runtime-obj",
                        "b.o", "x.inf"}));
    INF_CHECK(rejected({""}));
    INF_CHECK(rejected({"x.inf", "y.inf"}));
    INF_CHECK(rejected({"--dump-tokens", "--dump-ast", "x.inf"}));
}

// (w3-cli-6) No input file is a usage error.
INF_TEST(cli_rejects_missing_input) {
    INF_CHECK(rejected({"--compile"}));
}

// (w3-cli-7) The native output-path default table (recorded v0.4
// decision): --compile writes the stem object; --build keeps the stem
// object and links a.out with the default runtime shim.
INF_TEST(cli_native_output_path_defaults) {
    const auto compile = parseOf({"--compile", "dir/prog.inf"});
    INF_CHECK(!compile.usageError);
    INF_CHECK_EQ(compile.options.objectPath, std::string{"dir/prog.o"});
    INF_CHECK(compile.options.outputPath.empty());
    INF_CHECK(compile.options.nativeCompile);
    INF_CHECK(!compile.options.linkExecutable);

    const auto build = parseOf({"--build", "prog.inf"});
    INF_CHECK(!build.usageError);
    INF_CHECK_EQ(build.options.objectPath, std::string{"prog.o"});
    INF_CHECK_EQ(build.options.outputPath, std::string{"a.out"});
    INF_CHECK_EQ(build.options.runtimeObjectPath, std::string{"bin/runtime.o"});
    INF_CHECK(build.options.nativeCompile);
    INF_CHECK(build.options.linkExecutable);

    const auto overridden = parseOf({"--build", "prog.inf", "-o", "run",
                                     "--runtime-obj", "shim.o"});
    INF_CHECK(!overridden.usageError);
    INF_CHECK_EQ(overridden.options.objectPath, std::string{"prog.o"});
    INF_CHECK_EQ(overridden.options.outputPath, std::string{"run"});
    INF_CHECK_EQ(overridden.options.runtimeObjectPath, std::string{"shim.o"});
}

// (w3-cli-8) The wave-3 output-path collision guard: the object writer
// truncates its output, so output paths naming the input (or the runtime
// shim, or each other under --build) are usage errors.
INF_TEST(cli_rejects_output_path_collisions) {
    INF_CHECK(rejected({"--compile", "-o", "x.inf", "x.inf"}));
    INF_CHECK(rejected({"--build", "-o", "x.inf", "x.inf"}));
    INF_CHECK(rejected({"--build", "--runtime-obj", "prog.o", "prog.inf"}));
    INF_CHECK(rejected({"--build", "-o", "prog.o", "prog.inf"}));
    INF_CHECK(rejected({"--build", "--runtime-obj", "a.out", "prog.inf"}));
}

// (w3-cli-9) --interpret parses together with dump flags (the wave-3
// driver fix runs the full pipeline; the parse layer must accept the
// combination), and the verification default stays on.
INF_TEST(cli_accepts_interpret_with_dump_flags) {
    const auto inv = parseOf({"--interpret", "--dump-tokens", "x.inf"});
    INF_CHECK(!inv.usageError);
    INF_CHECK(inv.options.interpret);
    INF_CHECK(inv.options.dumpStage != driver::DumpStage::None);
    INF_CHECK(inv.options.verifyAllStages);
    INF_CHECK_EQ(inv.inputFile, std::string{"x.inf"});
}
