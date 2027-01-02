// Phase-timing benchmark for the INFINITY compile pipeline (wave 4,
// Directive 001: measured optimization). Mirrors the driver's --compile
// stage sequence (driver.cpp) with a chrono timer around each stage and
// no per-stage verification (measures the transformations themselves;
// correctness evidence remains make test / make native). Every stage
// result is fail-closed like the driver's; the driver's per-function
// abi::classify loop is write-only and omitted. The object is written to
// argv[2] or /tmp/phase_bench_out.o (the default output path).
//
// Build (documented, not part of the make gates; bin/ must exist — run
// `make` once, or substitute another output directory):
//   mkdir -p bin && g++ -std=c++23 -O2 -Wall -Wextra -I. scripts/phase_bench.cpp \
//       $(find compiler -name '*.cpp' ! -name 'main.cpp') -o bin/phase_bench
// Run:   bin/phase_bench <file.inf> [object-out.o]
#include <chrono>
#include <cstdio>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "compiler/abi/abi.hpp"
#include "compiler/codegen/backend.hpp"
#include "compiler/codegen/encoding/x86_64_encoder.hpp"
#include "compiler/codegen/object_model.hpp"
#include "compiler/codegen/object_writer/elf64.hpp"
#include "compiler/diagnostics/diagnostics.hpp"
#include "compiler/frontend/ast.hpp"
#include "compiler/frontend/parser.hpp"
#include "compiler/frontend/token.hpp"
#include "compiler/ir/hir/hir.hpp"
#include "compiler/ir/logical/logical_ir.hpp"
#include "compiler/ir/lir/lir.hpp"
#include "compiler/ir/mir/mir.hpp"
#include "compiler/ir/son/son.hpp"
#include "compiler/passes/instruction_selection/isel.hpp"
#include "compiler/passes/machine_finalization/finalize.hpp"
#include "compiler/passes/register_allocation/irc.hpp"
#include "compiler/semantic/generics.hpp"
#include "compiler/semantic/semantic.hpp"
#include "compiler/source/source_manager.hpp"
#include "compiler/target/target_model.hpp"

using namespace infinity;

using clock_ = std::chrono::steady_clock;

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: phase_bench <file.inf> [out.o]\n");
        return 2;
    }
    std::ifstream in(argv[1]);
    std::stringstream buf;
    buf << in.rdbuf();
    const std::string contents = buf.str();

    const std::string outPath =
        argc > 2 ? std::string(argv[2]) : "/tmp/phase_bench_out.o";

    source::SourceManager sources;
    ir::TypeTable types;
    diag::DiagnosticEngine diags;
    const source::FileId file = sources.addFile(argv[1], contents);

    std::vector<std::pair<const char*, double>> t;
    auto tick = [&t](const char* name, clock_::time_point start) {
        t.emplace_back(name,
                       std::chrono::duration<double>(clock_::now() - start)
                           .count());
    };
    auto stage = [&](const char* name, auto&& body) {
        const auto start = clock_::now();
        body();
        tick(name, start);
    };

    frontend::LexerOutput lexed;
    frontend::ParseResult parsed;
    std::unique_ptr<semantic::AnalysisResult> analysis;
    std::unique_ptr<ir::logical::LogicalModule> logical;
    std::unique_ptr<ir::hir::HModule> hir;
    std::unique_ptr<ir::son::SoNModule> son;
    std::unique_ptr<ir::mir::MModule> mir;
    std::unique_ptr<ir::lir::LModule> lir;
    std::unique_ptr<ir::lir::LModule> selected;
    std::unique_ptr<ir::lir::LModule> allocated;
    std::unique_ptr<codegen::FinalModule> finalized;
    std::unique_ptr<codegen::ObjModule> object;

    // Review-wave fix: fail closed on every stage like driver.cpp — the
    // checks sit OUTSIDE the timed regions, so timings stay comparable,
    // and a failed stage now reports and exits 1 instead of null-derefs
    // or a bogus success table.
    stage("lex", [&] { lexed = frontend::tokenize(sources, file, diags); });
    if (lexed.hasErrors || diags.hasErrors()) {
        std::fprintf(stderr, "lex errors\n");
        return 1;
    }
    stage("parse", [&] { parsed = frontend::parse(lexed.tokens, diags); });
    if (parsed.hasErrors || diags.hasErrors()) {
        std::fprintf(stderr, "parse errors\n");
        return 1;
    }
    bool genericsOk = false;
    stage("generics",
          [&] { genericsOk = semantic::expandGenerics(*parsed.unit, diags); });
    if (!genericsOk || diags.hasErrors()) {
        std::fprintf(stderr, "generic expansion failed\n");
        return 1;
    }
    stage("semantic",
          [&] { analysis = semantic::analyze(*parsed.unit, types, sources, diags); });
    if (!analysis || diags.hasErrors()) {
        std::fprintf(stderr, "semantic errors\n");
        return 1;
    }
    stage("logical", [&] {
        logical = ir::logical::buildLogicalIR(*parsed.unit, *analysis, types,
                                              sources, diags);
    });
    if (!logical || diags.hasErrors()) {
        std::fprintf(stderr, "logical failed\n");
        return 1;
    }
    stage("hir", [&] {
        hir = ir::hir::lowerToHIR(*logical, *analysis, types, diags);
    });
    if (!hir || diags.hasErrors()) {
        std::fprintf(stderr, "hir failed\n");
        return 1;
    }
    stage("son", [&] {
        son = ir::son::lowerToSoN(*hir, *analysis, types, diags);
    });
    if (!son || diags.hasErrors()) {
        std::fprintf(stderr, "son failed\n");
        return 1;
    }
    stage("mir", [&] {
        mir = ir::mir::lowerToMIR(*son, *analysis, types, diags);
    });
    if (!mir || diags.hasErrors()) {
        std::fprintf(stderr, "mir failed\n");
        return 1;
    }
    const target::TargetMachine& machine = target::referenceTarget();
    stage("lir", [&] {
        lir = ir::lir::lowerToLIR(*mir, *analysis, types, machine, diags);
    });
    if (!lir || diags.hasErrors()) {
        std::fprintf(stderr, "lir failed\n");
        return 1;
    }
    stage("isel", [&] {
        auto selector = codegen::makeBidirectionalSelector();
        selected = selector->select(*mir, *analysis, types, machine, diags);
    });
    if (!selected || diags.hasErrors()) {
        std::fprintf(stderr, "instruction selection failed\n");
        return 1;
    }
    stage("irc", [&] {
        auto allocator = codegen::makeIrcAllocator();
        allocated = allocator->allocate(*selected, machine, diags);
    });
    if (!allocated || diags.hasErrors()) {
        std::fprintf(stderr, "register allocation failed\n");
        return 1;
    }
    stage("finalize", [&] {
        finalized =
            codegen::finalizeModule(*allocated, *analysis, types, machine, diags);
    });
    if (!finalized || diags.hasErrors()) {
        std::fprintf(stderr, "machine finalization failed\n");
        return 1;
    }
    stage("encode", [&] {
        object = codegen::encodeX86_64(*finalized, machine, diags);
    });
    if (!object || diags.hasErrors()) {
        std::fprintf(stderr, "x86_64 encoding failed\n");
        return 1;
    }
    bool elfOk = false;
    stage("elf", [&] {
        elfOk = codegen::writeElf64Object(*object, outPath, diags);
    });
    if (!elfOk || diags.hasErrors()) {
        std::fprintf(stderr, "ELF64 object writing failed\n");
        return 1;
    }

    double total = 0.0;
    for (const auto& [name, sec] : t) {
        std::printf("%-10s %9.3f s\n", name, sec);
        total += sec;
    }
    std::printf("%-10s %9.3f s\n", "total", total);
    return 0;
}
