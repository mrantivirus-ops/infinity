// Milestone-0 core tests: source manager, diagnostics engine, type table.
// Contract basis: testing-validation skill (tests are evidence about tested
// cases, not proof) and Design §28.4 (type interning), §10.3 (source
// manager), §11 (diagnostics stability). Uses the tracked unit-test
// harness (tests/unit/test_framework.hpp); linked with test_main.cpp.
#include "test_framework.hpp"

#include "compiler/diagnostics/diagnostics.hpp"
#include "compiler/ir/common/type_table.hpp"
#include "compiler/source/source_manager.hpp"

using namespace infinity;

INF_TEST(source_manager_locate_and_lines) {
    source::SourceManager manager;
    const source::FileId file = manager.addFile("demo.inf", "i32 x = 0;\ni32 y = x;\n");
    INF_CHECK(file != source::FileId::Invalid);
    INF_CHECK_EQ(manager.fileCount(), 1u);
    INF_CHECK(manager.fileName(file) == "demo.inf");
    INF_CHECK(manager.fileContents(file) == "i32 x = 0;\ni32 y = x;\n");

    const source::SourceLocation first = manager.locate(file, 0);
    INF_CHECK_EQ(first.line, 1u);
    INF_CHECK_EQ(first.column, 1u);

    // "i32 x = 0;\n" is 11 bytes, so offset 11 is line 2 column 1.
    const source::SourceLocation second = manager.locate(file, 11);
    INF_CHECK_EQ(second.line, 2u);
    INF_CHECK_EQ(second.column, 1u);

    // Offset 4 is 'x' in line 1 (column 5).
    const source::SourceLocation mid = manager.locate(file, 4);
    INF_CHECK_EQ(mid.line, 1u);
    INF_CHECK_EQ(mid.column, 5u);

    INF_CHECK(manager.lineText(file, 0) == "i32 x = 0;");
    INF_CHECK(manager.lineText(file, 11) == "i32 y = x;");
    INF_CHECK(source::formatSpan(manager, source::SourceSpan{file, 4, 1}) == "demo.inf:1:5");
}

INF_TEST(diagnostics_dedup_and_formats) {
    source::SourceManager manager;
    const source::FileId file = manager.addFile("x.inf", "aa\nbb\n");
    diag::DiagnosticEngine engine;
    const source::SourceSpan span{file, 0, 2};

    engine.report(diag::Severity::Error, diag::DiagCode::SemanticUnknownName, span,
                  "unknown name 'q'");
    engine.report(diag::Severity::Error, diag::DiagCode::SemanticUnknownName, span,
                  "unknown name 'q'");  // consecutive duplicate: suppressed
    INF_CHECK_EQ(engine.errorCount(), std::size_t{1});
    INF_CHECK(engine.hasErrors());
    INF_CHECK(!engine.budgetExhausted());

    engine.report(diag::Severity::Note, diag::DiagCode::SemanticUnknownName, span,
                  "first use", std::vector<diag::DiagnosticNote>{{span, "declared here"}});

    const std::string human = engine.formatHuman(manager);
    INF_CHECK(human.find("x.inf:1:1: error[E3001]: unknown name 'q'") != std::string::npos);
    INF_CHECK(human.find("note: x.inf:1:1: declared here") != std::string::npos);
    INF_CHECK(human.find("duplicate diagnostics suppressed") != std::string::npos);

    const std::string machine = engine.formatMachine(manager);
    INF_CHECK(machine.find("\"severity\":\"error\"") != std::string::npos);
    INF_CHECK(machine.find("\"code\":\"E3001\"") != std::string::npos);
    INF_CHECK(machine.find("\"line\":1") != std::string::npos);
    INF_CHECK(machine.find("\"column\":1") != std::string::npos);
    INF_CHECK(machine.find("declared here") != std::string::npos);
}

INF_TEST(diagnostics_error_budget) {
    source::SourceManager manager;
    const source::FileId file = manager.addFile("budget.inf", "x\n");
    diag::DiagnosticEngine engine;
    const source::SourceSpan span{file, 0, 1};
    for (int i = 0; i < 60; ++i) {
        engine.report(diag::Severity::Error, diag::DiagCode::SemanticUnknownName, span,
                      "error number " + std::to_string(i));
    }
    INF_CHECK_EQ(engine.errorCount(), std::size_t{50});
    INF_CHECK(engine.budgetExhausted());
    INF_CHECK_EQ(engine.all().size(), std::size_t{50});
}

INF_TEST(type_table_interning_and_names) {
    ir::TypeTable types;
    const ir::TypeId i32A = types.prim(ir::PrimKind::I32);
    const ir::TypeId i32B = types.prim(ir::PrimKind::I32);
    INF_CHECK(i32A == i32B);
    INF_CHECK(ir::valid(i32A));
    INF_CHECK(types.isVoid(types.prim(ir::PrimKind::Void)));

    const ir::TypeId ptrA = types.pointerTo(i32A, false);
    const ir::TypeId ptrB = types.pointerTo(i32A, false);
    INF_CHECK(ptrA == ptrB);  // interning: same inputs -> same TypeId
    const ir::TypeId ptrConst = types.pointerTo(i32A, true);
    INF_CHECK(ptrConst != ptrA);
    const ir::TypeId ptrPtr = types.pointerTo(ptrA, false);
    INF_CHECK(types.toString(i32A) == "i32");
    INF_CHECK(types.toString(ptrConst) == "const i32*");
    INF_CHECK(types.toString(ptrPtr) == "i32**");

    INF_CHECK(types.isPointer(ptrA));
    INF_CHECK(!types.isPointer(i32A));
    INF_CHECK(types.isPointerToVoid(types.pointerTo(types.prim(ir::PrimKind::Void), false)));
    INF_CHECK(types.isIntegral(types.prim(ir::PrimKind::U64)));
    INF_CHECK(!types.isIntegral(types.prim(ir::PrimKind::Bool)));
    INF_CHECK(types.isSigned(types.prim(ir::PrimKind::I64)));
    INF_CHECK(!types.isSigned(types.prim(ir::PrimKind::U64)));
    INF_CHECK(types.isFloat(types.prim(ir::PrimKind::F32)));
    INF_CHECK_EQ(types.scalarBits(i32A), 32u);
    INF_CHECK_EQ(types.scalarBits(types.prim(ir::PrimKind::F64)), 64u);
    INF_CHECK_EQ(types.scalarBits(ptrA), 64u);
    INF_CHECK_EQ(types.scalarBits(types.prim(ir::PrimKind::Bool)), 1u);
}

// v0.2 composites: nominal struct/union/enum records, structural arrays,
// classification, rendering, and member lookup (Design §4.3/§4.7).
INF_TEST(type_table_composites) {
    ir::TypeTable types;
    const ir::TypeId i32 = types.prim(ir::PrimKind::I32);
    const ir::TypeId f64 = types.prim(ir::PrimKind::F64);

    const ir::TypeId s = types.declareComposite(ir::TypeKind::Struct, "Point");
    types.defineComposite(s, {i32, f64}, {"x", "y"});
    const ir::TypeId u = types.declareComposite(ir::TypeKind::Union, "Raw");
    types.defineComposite(u, {i32, f64}, {"a", "b"});
    const ir::TypeId e = types.declareComposite(ir::TypeKind::Enum, "Status");

    INF_CHECK(types.isStruct(s));
    INF_CHECK(types.isUnion(u));
    INF_CHECK(types.isEnum(e));
    INF_CHECK(types.isComposite(s));
    INF_CHECK(types.isComposite(e));
    INF_CHECK(!types.isComposite(i32));
    INF_CHECK(!types.isIntegral(e));   // nominal: not an integer type
    INF_CHECK_EQ(types.scalarBits(e), 32u);  // recorded i32 representation

    // Arrays intern structurally; composites are nominal per declaration.
    const ir::TypeId a1 = types.array(i32, 4);
    const ir::TypeId a2 = types.array(i32, 4);
    const ir::TypeId a3 = types.array(i32, 5);
    INF_CHECK(a1 == a2);
    INF_CHECK(a1 != a3);
    INF_CHECK(types.isArray(a1));
    const ir::TypeId s2 = types.declareComposite(ir::TypeKind::Struct, "Other");
    types.defineComposite(s2, {i32, f64}, {"x", "y"});
    INF_CHECK(s != s2);  // nominal identity despite identical members

    INF_CHECK(types.toString(s) == "struct Point");
    INF_CHECK(types.toString(u) == "union Raw");
    INF_CHECK(types.toString(e) == "enum Status");
    INF_CHECK(types.toString(a1) == "i32[4]");

    INF_CHECK_EQ(types.memberIndex(s, "x"), 0);
    INF_CHECK_EQ(types.memberIndex(s, "y"), 1);
    INF_CHECK_EQ(types.memberIndex(s, "z"), -1);
    INF_CHECK_EQ(types.memberIndex(i32, "x"), -1);  // not a composite
}
