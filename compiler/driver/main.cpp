// infc command-line entry point.
// Contract basis: compiler/driver/driver.hpp and compiler/driver/cli.hpp.
// Exit-code conventions are recorded in docs/decisions.md.
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

#include "compiler/driver/cli.hpp"
#include "compiler/driver/driver.hpp"

int main(int argc, char** argv) {
    const infinity::driver::cli::Invocation inv =
        infinity::driver::cli::parse(argc, argv);
    if (inv.help) {
        std::fputs(infinity::driver::cli::usageText(), stdout);
        return 0;
    }
    if (inv.version) {
        std::fputs(infinity::driver::cli::versionText(), stdout);
        return 0;
    }
    if (inv.usageError) {
        std::fprintf(stderr, "infc: %s\n", inv.errorMessage.c_str());
        std::fputs(infinity::driver::cli::usageText(), stderr);
        return 2;
    }

    std::ifstream input(inv.inputFile, std::ios::in | std::ios::binary);
    if (!input) {
        std::fprintf(stderr, "infc: cannot open '%s'\n", inv.inputFile.c_str());
        return 2;
    }
    const std::string contents{std::istreambuf_iterator<char>(input),
                                std::istreambuf_iterator<char>()};
    // A read failure (I/O error, not EOF) leaves the stream bad; report it
    // in the open-failure style and exit 2 rather than compiling truncated
    // input as if it were the whole file.
    if (input.bad()) {
        std::fprintf(stderr, "infc: cannot read '%s'\n", inv.inputFile.c_str());
        return 2;
    }

    infinity::source::SourceManager sources;
    infinity::ir::TypeTable types;
    infinity::diag::DiagnosticEngine diagnostics;
    const infinity::driver::PipelineResult result = infinity::driver::run(
        inv.inputFile, contents, inv.options, sources, types, diagnostics);

    if (inv.options.machineDiagnostics) {
        std::cout << diagnostics.formatMachine(sources);
    } else {
        const std::string human = diagnostics.formatHuman(sources);
        if (!human.empty()) {
            std::cerr << human;
        }
    }
    return result.exitCode;
}
