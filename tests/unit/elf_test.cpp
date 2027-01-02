// Wave 1 ELF64 object-writer unit tests (v0.4 native backend).
// Contract basis: INFINITY Design Document v0.5 §38 (object files,
// relocation, linking), §38.2 (object file contents), §38.3 (symbol
// model), §38.4 (relocations: R_X86_64_64 / R_X86_64_PLT32 forms),
// §38.5 (static non-PIE link model — absolute 64-bit symbol addressing,
// PLT-form external calls; docs/decisions.md "v0.4 milestone"), and the
// shared data contract compiler/codegen/object_model.hpp (ObjModule/
// ObjSymbol/ObjReloc). The expected ELF64 field values follow the ELF64
// specification: ELF header 64 bytes, section headers 64 bytes, ET_REL
// objects, EM_X86_64, Elf64_Sym/Elf64_Rela 24 bytes each, r_info
// packing (symidx << 32) | rtype with R_X86_64_64=1 and
// R_X86_64_PLT32=4, and SysV st_info binding/type nibbles.
//
// Section order pinned per the documented v0.4 writer contract for a
// module with no initialized .data: null, .text, .rodata, .bss,
// .rela.text, .symtab, .strtab, .shstrtab (empty sections omitted).
//
// Component header under construction by a parallel agent
// (compiler/codegen/object_writer/elf64.hpp); this file codes exactly the
// interface recorded in the v0.4 wave plan.
#include "compiler/diagnostics/diagnostics.hpp"

#include "compiler/ir/lir/lir.hpp"

// The shared contract header object_model.hpp references the ir::lir and
// ir::mir namespaces unqualified inside namespace infinity::codegen, so
// they must be visible at global scope when it parses (a standalone-include
// defect of the existing header — reported for wave 2; qualified references
// will compile identically under this order).
using namespace infinity::ir;

#include "compiler/codegen/object_model.hpp"
#include "compiler/codegen/object_writer/elf64.hpp"
#include "test_framework.hpp"

#include <cstdint>
#include <cstdlib>  // mkdtemp, remove, rmdir (POSIX; the file-artifact staging)
#include <cstdio>
#include <string>
#include <vector>

// Wave 4: RAII temporary directory for the file-artifact tests (mkdtemp
// under /tmp; removed recursively on scope exit) — the wave-3 form staged
// artifacts in the process CWD (docs/decisions.md "Wave 4" hygiene item).
struct TempDir {
    std::string path;
    explicit TempDir() {
        char pattern[] = "/tmp/infc-elf-test-XXXXXX";
        char* made = ::mkdtemp(pattern);
        path = made != nullptr ? made : "";
    }
    ~TempDir() {
        if (!path.empty()) {
            ::std::remove((path + "/missing_entry.tmp.o").c_str());
            ::std::remove((path + "/roundtrip.tmp.o").c_str());
            ::rmdir(path.c_str());
        }
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
};

using namespace infinity;
using codegen::ObjModule;
using codegen::ObjReloc;
using codegen::ObjRelocKind;
using codegen::ObjSection;
using codegen::ObjSymbol;

namespace {

// ---- little-endian readers over the emitted byte stream -------------------

std::uint16_t rd16(const std::vector<std::uint8_t>& b, std::uint64_t off) {
    return static_cast<std::uint16_t>(static_cast<std::uint16_t>(b[static_cast<std::size_t>(off)]) |
                                      static_cast<std::uint16_t>(
                                          static_cast<std::uint16_t>(b[static_cast<std::size_t>(off) + 1]) << 8));
}

std::uint32_t rd32(const std::vector<std::uint8_t>& b, std::uint64_t off) {
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        v |= static_cast<std::uint32_t>(b[static_cast<std::size_t>(off) + i])
             << (8 * i);
    }
    return v;
}

std::uint64_t rd64(const std::vector<std::uint8_t>& b, std::uint64_t off) {
    std::uint64_t v = 0;
    for (std::size_t i = 0; i < 8; ++i) {
        v |= std::uint64_t{b[static_cast<std::size_t>(off) + i]} << (8 * i);
    }
    return v;
}

// ---- Elf64 field offsets (ELF64 specification) ----------------------------

constexpr std::uint64_t kEhEident = 0;
constexpr std::uint64_t kEhType = 16;
constexpr std::uint64_t kEhMachine = 18;
constexpr std::uint64_t kEhVersion = 20;
constexpr std::uint64_t kEhShoff = 40;
constexpr std::uint64_t kEhEhsize = 52;
constexpr std::uint64_t kEhShentsize = 58;
constexpr std::uint64_t kEhShnum = 60;
constexpr std::uint64_t kEhShstrndx = 62;
constexpr std::uint64_t kShdrSize = 64;

// Section header field offsets.
constexpr std::uint64_t kShName = 0;
constexpr std::uint64_t kShType = 4;
constexpr std::uint64_t kShFlags = 8;
constexpr std::uint64_t kShOffset = 24;
constexpr std::uint64_t kShSize = 32;
constexpr std::uint64_t kShLink = 40;
constexpr std::uint64_t kShInfo = 44;
constexpr std::uint64_t kShAddralign = 48;
constexpr std::uint64_t kShEntsize = 56;

std::uint64_t shdrAt(const std::vector<std::uint8_t>& elf, std::uint64_t index) {
    return rd64(elf, kEhShoff) + kShdrSize * index;
}

std::uint64_t shField(const std::vector<std::uint8_t>& elf, std::uint64_t index,
                      std::uint64_t field) {
    return rd64(elf, shdrAt(elf, index) + field);
}

std::uint32_t shField32(const std::vector<std::uint8_t>& elf, std::uint64_t index,
                        std::uint64_t field) {
    return rd32(elf, shdrAt(elf, index) + field);
}

std::vector<std::uint8_t> sectionBytes(const std::vector<std::uint8_t>& elf,
                                       std::uint64_t index) {
    const std::uint64_t off = shField(elf, index, kShOffset);
    const std::uint64_t size = shField(elf, index, kShSize);
    std::vector<std::uint8_t> out;
    if (off == 0 || size > elf.size()) {
        return out;
    }
    out.insert(out.end(), elf.begin() + static_cast<std::ptrdiff_t>(off),
               elf.begin() + static_cast<std::ptrdiff_t>(off + size));
    return out;
}

// ---- the hand-built ObjModule (§38.3 symbol model) -------------------------
//
// main: movabs rax, &counter   48 B8 00 00 00 00 00 00 00 00   (10 bytes)
//       call  Malloc          E8 00 00 00 00                  (5 bytes)
//       ret                   C3                                (1 byte)
// The absolute-address materialization takes R_X86_64_64 (addend 0) at
// the imm64 field (offset 2); the external call takes R_X86_64_PLT32
// (addend -4) at the rel32 field (offset 11).

struct ObjFixture {
    ObjModule obj;

    ObjFixture() {
        obj.entrySymbol = "main";
        obj.text = {0x48, 0xB8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                    0x00, 0xE8, 0x00, 0x00, 0x00, 0x00, 0xC3};
        obj.rodata = {'h', 'i', '\n', '\0'};
        obj.data.clear();  // no initialized data: the .data section is omitted
        obj.bssSize = 8;

        ObjSymbol mainSym;
        mainSym.name = "main";
        mainSym.kind = ObjSymbol::Kind::Function;
        mainSym.defined = true;
        mainSym.section = ObjSection::Text;
        mainSym.offset = 0;
        mainSym.size = 16;
        mainSym.alignment = 16;
        obj.symbols.push_back(mainSym);

        ObjSymbol mallocSym;
        mallocSym.name = "Malloc";
        mallocSym.kind = ObjSymbol::Kind::External;
        mallocSym.defined = false;
        mallocSym.alignment = 1;
        obj.symbols.push_back(mallocSym);

        ObjSymbol strSym;
        strSym.name = "hello_str";
        strSym.kind = ObjSymbol::Kind::Object;
        strSym.defined = true;
        strSym.section = ObjSection::Rodata;
        strSym.offset = 0;
        strSym.size = 4;
        strSym.alignment = 1;
        obj.symbols.push_back(strSym);

        ObjSymbol counterSym;
        counterSym.name = "counter";
        counterSym.kind = ObjSymbol::Kind::Object;
        counterSym.defined = true;
        counterSym.section = ObjSection::Bss;
        counterSym.offset = 0;
        counterSym.size = 8;
        counterSym.alignment = 8;
        obj.symbols.push_back(counterSym);

        ObjReloc abs;
        abs.section = ObjSection::Text;
        abs.offset = 2;   // imm64 field of the movabs at text offset 0
        abs.symbolIndex = 3;
        abs.kind = ObjRelocKind::Abs64;
        abs.addend = 0;
        obj.relocs.push_back(abs);

        ObjReloc plt;
        plt.section = ObjSection::Text;
        plt.offset = 11;  // rel32 field of the call at text offset 10
        plt.symbolIndex = 1;
        plt.kind = ObjRelocKind::PltRel32;
        plt.addend = -4;
        obj.relocs.push_back(plt);
    }
};

// Expected .strtab: leading NUL, then each symbol name in table order,
// NUL-terminated and deduplicated (all names are distinct here, so the
// pool is the exact sequence).
const std::vector<std::uint8_t> kStrtab = [] {
    std::vector<std::uint8_t> out;
    out.push_back(0);
    for (const char* name : {"main", "Malloc", "hello_str", "counter"}) {
        for (const char* p = name; *p != '\0'; ++p) {
            out.push_back(static_cast<std::uint8_t>(*p));
        }
        out.push_back(0);
    }
    return out;
}();

// Expected .shstrtab for the documented section order, with computed
// sh_name offsets: .text@1, .rodata@7, .bss@15, .rela.text@20, .symtab@31,
// .strtab@39, .shstrtab@47 (57 bytes total).
const std::vector<std::uint8_t> kShstrtab = [] {
    std::vector<std::uint8_t> out;
    out.push_back(0);
    for (const char* name : {".text", ".rodata", ".bss", ".rela.text",
                             ".symtab", ".strtab", ".shstrtab"}) {
        for (const char* p = name; *p != '\0'; ++p) {
            out.push_back(static_cast<std::uint8_t>(*p));
        }
        out.push_back(0);
    }
    return out;
}();

void expectBytes(const std::vector<std::uint8_t>& got,
                 const std::vector<std::uint8_t>& expected, const char* what) {
    ++inf_test::checks();
    if (got == expected) {
        return;
    }
    ++inf_test::failures();
    std::fprintf(stderr, "BYTE MISMATCH (%s):\n  expected %zu bytes, got %zu\n",
                 what, expected.size(), got.size());
}

}  // namespace

// ELF header fields and section table order/identity.
INF_TEST(elf_header_and_section_layout) {
    ObjFixture fx;
    diag::DiagnosticEngine engine;
    const std::vector<std::uint8_t> elf = codegen::buildElf64Object(fx.obj, engine);
    INF_CHECK(!elf.empty());
    INF_CHECK(!engine.hasErrors());
    INF_CHECK(elf.size() > kEhShoff + kShdrSize);
    if (elf.size() <= kEhShoff + kShdrSize) {
        return;
    }

    // e_ident: magic 7F 'E' 'L' 'F', ELFCLASS64=2, ELFDATA2LSB=1,
    // EV_CURRENT=1, EI_OSABI=0 (SysV), zero ABI version and padding.
    const std::uint8_t ident[16] = {0x7F, 'E', 'L', 'F', 0x02, 0x01, 0x01, 0x00,
                                    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    bool identOk = true;
    for (std::size_t i = 0; i < 16; ++i) {
        if (elf[kEhEident + i] != ident[i]) {
            identOk = false;
        }
    }
    INF_CHECK(identOk);
    INF_CHECK_EQ(rd16(elf, kEhType), std::uint16_t{1});        // ET_REL
    INF_CHECK_EQ(rd16(elf, kEhMachine), std::uint16_t{62});   // EM_X86_64
    INF_CHECK_EQ(rd32(elf, kEhVersion), std::uint32_t{1});    // EV_CURRENT
    INF_CHECK(rd64(elf, kEhShoff) >= std::uint64_t{64});
    INF_CHECK_EQ(rd16(elf, kEhEhsize), std::uint16_t{64});
    INF_CHECK_EQ(rd16(elf, kEhShentsize), std::uint16_t{64});
    INF_CHECK_EQ(rd16(elf, kEhShnum), std::uint16_t{8});      // 7 + null section
    INF_CHECK_EQ(rd16(elf, kEhShstrndx), std::uint16_t{7});   // .shstrtab last

    // Section identity in the documented order.
    const char* names[8] = {"",        ".text",    ".rodata", ".bss",
                            ".rela.text", ".symtab", ".strtab", ".shstrtab"};
    const std::vector<std::uint8_t> shstr = sectionBytes(elf, 7);
    expectBytes(shstr, kShstrtab, ".shstrtab contents");
    for (std::uint64_t i = 0; i < 8; ++i) {
        const std::uint32_t nameOff = shField32(elf, i, kShName);
        // Resolve the name out of .shstrtab.
        std::string got;
        if (nameOff < shstr.size()) {
            for (std::size_t p = nameOff; p < shstr.size() && shstr[p] != 0; ++p) {
                got.push_back(static_cast<char>(shstr[p]));
            }
        }
        INF_CHECK(got == names[i]);
    }

    // The null section is 64 zero bytes.
    const std::uint64_t nullBase = shdrAt(elf, 0);
    bool nullZero = true;
    for (std::size_t i = 0; i < 64; ++i) {
        if (elf[static_cast<std::size_t>(nullBase) + i] != 0) {
            nullZero = false;
        }
    }
    INF_CHECK(nullZero);

    // Section payloads and types.
    // .text: PROGBITS, A|X, holds the emitted machine code.
    INF_CHECK_EQ(shField32(elf, 1, kShType), std::uint32_t{1});
    INF_CHECK_EQ(shField(elf, 1, kShFlags), std::uint64_t{6});
    expectBytes(sectionBytes(elf, 1), fx.obj.text, ".text contents");
    // .rodata: PROGBITS, A, holds the string constant.
    INF_CHECK_EQ(shField32(elf, 2, kShType), std::uint32_t{1});
    INF_CHECK_EQ(shField(elf, 2, kShFlags), std::uint64_t{2});
    expectBytes(sectionBytes(elf, 2), fx.obj.rodata, ".rodata contents");
    // .bss: NOBITS, A|W, size 8 (the zero-initialized counter).
    INF_CHECK_EQ(shField32(elf, 3, kShType), std::uint32_t{8});
    INF_CHECK_EQ(shField(elf, 3, kShFlags), std::uint64_t{3});
    INF_CHECK_EQ(shField(elf, 3, kShSize), std::uint64_t{8});
    // .rela.text: RELA, 24-byte entries, two of them.
    INF_CHECK_EQ(shField32(elf, 4, kShType), std::uint32_t{4});
    INF_CHECK_EQ(shField(elf, 4, kShEntsize), std::uint64_t{24});
    INF_CHECK_EQ(shField(elf, 4, kShSize), std::uint64_t{48});
    // .symtab: SYMTAB, 24-byte entries, five symbols (null + four).
    INF_CHECK_EQ(shField32(elf, 5, kShType), std::uint32_t{2});
    INF_CHECK_EQ(shField(elf, 5, kShEntsize), std::uint64_t{24});
    INF_CHECK_EQ(shField(elf, 5, kShSize), std::uint64_t{120});
    // .strtab / .shstrtab: STRTAB.
    INF_CHECK_EQ(shField32(elf, 6, kShType), std::uint32_t{3});
    expectBytes(sectionBytes(elf, 6), kStrtab, ".strtab contents");
    INF_CHECK_EQ(shField32(elf, 7, kShType), std::uint32_t{3});
}

// Symbol table wiring: st_info bindings/types, st_shndx, st_value/st_size,
// sh_link/sh_info of .symtab and .rela.text, and the r_info packing.
INF_TEST(elf_symbols_and_relocations) {
    ObjFixture fx;
    diag::DiagnosticEngine engine;
    const std::vector<std::uint8_t> elf = codegen::buildElf64Object(fx.obj, engine);
    INF_CHECK(!elf.empty());
    INF_CHECK(!engine.hasErrors());
    if (elf.empty()) {
        return;
    }

    // .symtab wiring: sh_link -> .strtab (index 6); sh_info = one greater
    // than the last local symbol — the null symbol at index 0 is the only
    // local, every real symbol is STB_GLOBAL (the object model has no
    // linkage field, so defined symbols bind global).
    INF_CHECK_EQ(shField32(elf, 5, kShLink), std::uint32_t{6});
    INF_CHECK_EQ(shField32(elf, 5, kShInfo), std::uint32_t{1});
    // .rela.text wiring: sh_link -> .symtab (index 5), sh_info -> .text
    // (index 1).
    INF_CHECK_EQ(shField32(elf, 4, kShLink), std::uint32_t{5});
    INF_CHECK_EQ(shField32(elf, 4, kShInfo), std::uint32_t{1});

    const std::uint64_t symtabOff = shField(elf, 5, kShOffset);
    const std::vector<std::uint8_t> strtab = sectionBytes(elf, 6);
    expectBytes(strtab, kStrtab, ".strtab contents (names NUL-terminated)");

    // Symbol entry 0 is all zero.
    bool nullZero = true;
    for (std::size_t i = 0; i < 24; ++i) {
        if (elf[static_cast<std::size_t>(symtabOff) + i] != 0) {
            nullZero = false;
        }
    }
    INF_CHECK(nullZero);

    // st_name, st_info (bind << 4 | type), st_shndx, st_value, st_size for
    // each real symbol. Defined entries: STB_GLOBAL(1); types STT_FUNC(2)
    // for functions, STT_OBJECT(1) for data; externals: STT_NOTYPE(0)
    // with SHN_UNDEF(0). st_value is the section offset of the symbol.
    struct Expect {
        std::uint32_t name;
        std::uint8_t info;
        std::uint16_t shndx;
        std::uint64_t value;
        std::uint64_t size;
    };
    const Expect table[4] = {
        {1, 0x12, 1, 0, 16},    // main:    GLOBAL|FUNC, .text, size 16
        {6, 0x10, 0, 0, 0},     // Malloc:  GLOBAL|NOTYPE, UND
        {13, 0x11, 2, 0, 4},     // hello_str: GLOBAL|OBJECT, .rodata, size 4
        {23, 0x11, 3, 0, 8},     // counter: GLOBAL|OBJECT, .bss, size 8
    };
    for (std::uint64_t s = 0; s < 4; ++s) {
        const std::uint64_t base = symtabOff + 24 * (s + 1);
        const std::uint32_t stName = rd32(elf, base);
        const std::uint8_t stInfo = elf[static_cast<std::size_t>(base) + 4];
        const std::uint16_t stShndx = rd16(elf, base + 6);
        const std::uint64_t stValue = rd64(elf, base + 8);
        const std::uint64_t stSize = rd64(elf, base + 16);
        INF_CHECK_EQ(stName, table[s].name);
        INF_CHECK_EQ(static_cast<std::uint32_t>(stInfo),
                     static_cast<std::uint32_t>(table[s].info));
        INF_CHECK_EQ(stShndx, table[s].shndx);
        INF_CHECK_EQ(stValue, table[s].value);
        INF_CHECK_EQ(stSize, table[s].size);
    }

    // Elf64_Rela entries: r_info = (symbol index << 32) | relocation type
    // with R_X86_64_64 = 1 and R_X86_64_PLT32 = 4; addends 0 and -4.
    const std::uint64_t relaOff = shField(elf, 4, kShOffset);
    const std::uint64_t r0Offset = rd64(elf, relaOff);
    const std::uint64_t r0Info = rd64(elf, relaOff + 8);
    const std::int64_t r0Addend = static_cast<std::int64_t>(rd64(elf, relaOff + 16));
    INF_CHECK_EQ(r0Offset, std::uint64_t{2});
    // The writer emits the ELF symbol table with the reserved null entry 0
    // first, so an ObjModule symbolIndex n appears as ELF symbol index n+1
    // (object_model.hpp 0-based input; Elf64_Sym entry 0 reserved).
    INF_CHECK_EQ(r0Info, (std::uint64_t{4} << 32) | std::uint64_t{1});
    INF_CHECK_EQ(r0Addend, std::int64_t{0});
    const std::uint64_t r1Offset = rd64(elf, relaOff + 24);
    const std::uint64_t r1Info = rd64(elf, relaOff + 32);
    const std::int64_t r1Addend = static_cast<std::int64_t>(rd64(elf, relaOff + 40));
    INF_CHECK_EQ(r1Offset, std::uint64_t{11});
    INF_CHECK_EQ(r1Info, (std::uint64_t{2} << 32) | std::uint64_t{4});
    INF_CHECK_EQ(r1Addend, std::int64_t{-4});

    // Section alignment policy: sh_addralign is the maximum alignment of
    // the section's contents (16-byte code, byte-aligned strings, 8-byte
    // BSS object; Elf64_Rela/Elf64_Sym structures are 8-aligned; plain
    // string tables are byte-aligned).
    INF_CHECK_EQ(shField(elf, 1, kShAddralign), std::uint64_t{16});
    INF_CHECK_EQ(shField(elf, 2, kShAddralign), std::uint64_t{1});
    INF_CHECK_EQ(shField(elf, 3, kShAddralign), std::uint64_t{8});
    INF_CHECK_EQ(shField(elf, 4, kShAddralign), std::uint64_t{8});
    INF_CHECK_EQ(shField(elf, 5, kShAddralign), std::uint64_t{8});
    INF_CHECK_EQ(shField(elf, 6, kShAddralign), std::uint64_t{1});
    INF_CHECK_EQ(shField(elf, 7, kShAddralign), std::uint64_t{1});
}

// Determinism: two builds of the same ObjModule are byte-identical.
INF_TEST(elf_deterministic_output) {
    ObjFixture fx1;
    ObjFixture fx2;
    diag::DiagnosticEngine engine1;
    diag::DiagnosticEngine engine2;
    const std::vector<std::uint8_t> elf1 = codegen::buildElf64Object(fx1.obj, engine1);
    const std::vector<std::uint8_t> elf2 = codegen::buildElf64Object(fx2.obj, engine2);
    INF_CHECK(!elf1.empty());
    INF_CHECK(!engine1.hasErrors());
    INF_CHECK(!engine2.hasErrors());
    expectBytes(elf2, elf1, "determinism: second build");
    INF_CHECK(!elf1.empty());  // non-vacuous witness
}

// Failure mode: two strong (defined) symbols with the same name are
// rejected — empty byte result plus a captured diagnostic.
INF_TEST(elf_duplicate_defined_symbol_fails) {
    ObjFixture fx;
    ObjSymbol dup;
    dup.name = "main";  // collides with the defined entry symbol
    dup.kind = ObjSymbol::Kind::Function;
    dup.defined = true;
    dup.section = ObjSection::Text;
    dup.alignment = 16;
    fx.obj.symbols.push_back(dup);
    diag::DiagnosticEngine engine;
    const std::vector<std::uint8_t> elf = codegen::buildElf64Object(fx.obj, engine);
    INF_CHECK(elf.empty());
    INF_CHECK(engine.hasErrors());
    INF_CHECK(engine.errorCount() >= std::size_t{1});
}

// Failure mode: the entry symbol does not resolve — writeElf64Object
// returns false and records a diagnostic. Wave 4: the artifact is staged
// in a private temporary directory (mkdtemp), never the process CWD
// (docs/decisions.md "Wave 4" — the recorded wave-3 hygiene gap).
INF_TEST(elf_missing_entry_symbol_fails) {
    ObjFixture fx;
    fx.obj.entrySymbol = "start";  // no such symbol
    diag::DiagnosticEngine engine;
    const TempDir dir;
    const std::string path = dir.path + "/missing_entry.tmp.o";
    const bool ok = codegen::writeElf64Object(fx.obj, path, engine);
    INF_CHECK(!ok);
    INF_CHECK(engine.hasErrors());
    // The directory cleanup removes any partial artifact the writer left.
}

// writeElf64Object success path: the file it writes is byte-identical to
// buildElf64Object's in-memory result (§38.6 step 1: standards-compliant
// objects the platform linker consumes). Wave 4: staged in a private
// temporary directory (see TempDir above).
INF_TEST(elf_write_roundtrip_matches_build) {
    ObjFixture fx;
    diag::DiagnosticEngine buildEngine;
    const std::vector<std::uint8_t> elf = codegen::buildElf64Object(fx.obj, buildEngine);
    INF_CHECK(!elf.empty());
    INF_CHECK(!buildEngine.hasErrors());
    diag::DiagnosticEngine writeEngine;
    const TempDir dir;
    const std::string path = dir.path + "/roundtrip.tmp.o";
    const bool ok = codegen::writeElf64Object(fx.obj, path, writeEngine);
    INF_CHECK(ok);
    INF_CHECK(!writeEngine.hasErrors());
    if (!ok) {
        return;
    }
    std::vector<std::uint8_t> fromDisk;
    std::FILE* fp = std::fopen(path.c_str(), "rb");
    INF_CHECK(fp != nullptr);
    if (fp != nullptr) {
        std::uint8_t buffer[4096];
        std::size_t got = 0;
        while ((got = std::fread(buffer, 1, sizeof(buffer), fp)) > 0) {
            fromDisk.insert(fromDisk.end(), buffer, buffer + got);
        }
        std::fclose(fp);
    }
    expectBytes(fromDisk, elf, "written file vs built bytes");
    INF_CHECK(!elf.empty());  // non-vacuous witness
}
