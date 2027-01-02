// ELF64 relocatable-object writer — implementation (v0.4 native backend).
// Contract basis: INFINITY Design Document v0.5 §38.1–§38.6 (see the
// header's contract block for the full section list); docs/decisions.md
// "v0.4 milestone". Structural encodings follow the ELF64 generic ABI:
// 64-byte Elf64_Ehdr / Elf64_Shdr, 24-byte Elf64_Sym / Elf64_Rela, the
// r_info packing ELF64_R_SYM<<32 | ELF64_R_TYPE, the SysV st_info
// bind/type nibbles, and the x86-64 psABI relocation numbers
// (R_X86_64_64=1, R_X86_64_PC32=2, R_X86_64_PLT32=4, R_X86_64_GOTPCREL=9).
//
// Byte assembly is explicit little-endian emission through a byte vector
// (no reinterpret_cast punning; -Wconversion-clean by construction), the
// whole image is deterministic, and every expected failure is reported
// through the diagnostic engine rather than thrown (fail closed,
// IC23-PX §16.4).

#include "compiler/codegen/object_writer/elf64.hpp"

#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace infinity::codegen {
namespace {

// ---- ELF64 generic-ABI constants (gABI §File Header / §Section Header) --

constexpr std::uint8_t kElfClass64 = 2;   // e_ident[EI_CLASS]: ELFCLASS64
constexpr std::uint8_t kElfData2Lsb = 1;  // e_ident[EI_DATA]: ELFDATA2LSB
constexpr std::uint8_t kEvCurrent = 1;    // e_ident[EI_VERSION] / e_version
constexpr std::uint16_t kEtRel = 1;       // e_type: relocatable object
constexpr std::uint16_t kEmX86_64 = 62;   // e_machine (x86-64 psABI)
constexpr std::uint64_t kEhdrSize = 64;   // sizeof(Elf64_Ehdr)
constexpr std::uint64_t kShdrSize = 64;   // sizeof(Elf64_Shdr)

// Section header types (gABI §Section Header).
constexpr std::uint32_t kShtProgbits = 1;
constexpr std::uint32_t kShtSymtab = 2;
constexpr std::uint32_t kShtStrtab = 3;
constexpr std::uint32_t kShtRela = 4;
constexpr std::uint32_t kShtNobits = 8;

// Section flags (gABI §Section Flags / §Special Sections): SHF_WRITE=1,
// SHF_ALLOC=2, SHF_EXECINSTR=4, SHF_INFO_LINK=0x40.
constexpr std::uint64_t kShfWrite = 0x1;
constexpr std::uint64_t kShfAlloc = 0x2;
constexpr std::uint64_t kShfExecInstr = 0x4;
constexpr std::uint64_t kShfInfoLink = 0x40;

// Symbol binding/type nibbles and special indices (gABI §Symbol Table).
constexpr std::uint8_t kStbGlobal = 1;
constexpr std::uint8_t kSttNotype = 0;
constexpr std::uint8_t kSttObject = 1;
constexpr std::uint8_t kSttFunc = 2;
constexpr std::uint16_t kShnUndef = 0;

// x86-64 psABI relocation types (§38.4 kind mapping).
constexpr std::uint32_t kRX8664Abs64 = 1;    // R_X86_64_64
constexpr std::uint32_t kRX8664Pc32 = 2;     // R_X86_64_PC32
constexpr std::uint32_t kRX8664Plt32 = 4;     // R_X86_64_PLT32
constexpr std::uint32_t kRX8664Gotpcrel = 9;  // R_X86_64_GOTPCREL

constexpr std::uint64_t kSymEntSize = 24;    // sizeof(Elf64_Sym)
constexpr std::uint64_t kRelaEntSize = 24;   // sizeof(Elf64_Rela)
constexpr std::uint64_t kTextAlign = 16;     // code sections (§38.5)
constexpr std::uint64_t kDataAlign = 8;      // writable data sections
constexpr std::uint64_t kRecordAlign = 8;    // Elf64_Sym / Elf64_Rela records
constexpr std::uint64_t kTableAlign = 8;     // .shstrtab data / section-header table

// The .shnum field ceiling below which e_shnum stays a plain count
// (the gABI extended-number mechanism is out of v0.4 scope).
constexpr std::size_t kMaxSections = 0xFF00;

// ---- little-endian byte assembly (explicit, no punning) ------------------

void emitU8(std::vector<std::uint8_t>& out, std::uint8_t v) { out.push_back(v); }

void emitU16(std::vector<std::uint8_t>& out, std::uint16_t v) {
    for (std::size_t i = 0; i < 2; ++i) {
        emitU8(out, static_cast<std::uint8_t>((static_cast<unsigned>(v) >>
                                              (8u * static_cast<unsigned>(i))) & 0xFFu));
    }
}

void emitU32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    for (std::size_t i = 0; i < 4; ++i) {
        emitU8(out, static_cast<std::uint8_t>((static_cast<unsigned>(v) >>
                                              (8u * static_cast<unsigned>(i))) & 0xFFu));
    }
}

void emitU64(std::vector<std::uint8_t>& out, std::uint64_t v) {
    for (std::size_t i = 0; i < 8; ++i) {
        // v is already uint64_t: shift and mask in full width (the
        // unsigned cast of the 16/32-bit helpers exists because their v
        // promotes to SIGNED int; casting here would truncate).
        emitU8(out, static_cast<std::uint8_t>(
                           (v >> (8u * static_cast<unsigned>(i))) & 0xFFu));
    }
}

// Rounds `value` up to a multiple of `align` (align >= 1; the input
// contract supplies power-of-two symbol alignments, but the modulo form
// is correct for any positive align and never overflows for table-scale
// values).
std::uint64_t alignUp(std::uint64_t value, std::uint64_t align) {
    if (align <= 1) {
        return value;
    }
    const std::uint64_t rem = value % align;
    return rem == 0 ? value : value + (align - rem);
}

// ---- deterministic string table (gABI §String Table) ----------------------
//
// The table starts with one NUL byte (offset 0 is the empty name of the
// null symbol / null section); names are NUL-terminated; equal names
// share one offset, and the first-encounter order fixes the pool layout
// (deterministic, no hash-ordered iteration anywhere in this writer).
class StringPool {
public:
    StringPool() {
        bytes_.push_back(0);
        // The leading NUL is itself the empty name at offset 0 (the null
        // symbol's and null section's name), so interning "" shares it.
        entries_.emplace_back(std::string{}, std::uint32_t{0});
    }

    std::uint32_t intern(const std::string& name) {
        for (const auto& [existing, offset] : entries_) {
            if (existing == name) {
                return offset;
            }
        }
        // st_name/sh_name offsets are Elf32 words: a pool beyond 4 GiB
        // would silently alias name offsets, so the overflow is recorded
        // here and fails the build closed below (unreachable at v0.4
        // scale, but the cast is no longer unchecked — wave 3).
        if (bytes_.size() > 0xFFFFFFFFull) {
            overflowed_ = true;
            return 0;
        }
        const auto offset = static_cast<std::uint32_t>(bytes_.size());
        for (const char c : name) {
            bytes_.push_back(static_cast<std::uint8_t>(c));
        }
        bytes_.push_back(0);
        entries_.emplace_back(name, offset);
        return offset;
    }

    [[nodiscard]] bool overflowed() const noexcept { return overflowed_; }

    [[nodiscard]] const std::vector<std::uint8_t>& bytes() const noexcept {
        return bytes_;
    }

private:
    std::vector<std::uint8_t> bytes_;
    std::vector<std::pair<std::string, std::uint32_t>> entries_;
    bool overflowed_{false};
};

// ---- planned section (the in-memory Elf64_Shdr plus its payload) ---------

struct SectionPlan {
    std::string name;             // ".text" ...; "" for the null section
    std::uint32_t shName{0};      // sh_name offset into .shstrtab
    std::uint32_t type{0};        // sh_type
    std::uint64_t flags{0};       // sh_flags
    std::uint64_t size{0};        // sh_size
    std::uint32_t link{0};        // sh_link
    std::uint32_t info{0};        // sh_info
    std::uint64_t addralign{1};  // sh_addralign (0 only for the null section)
    std::uint64_t entsize{0};     // sh_entsize
    bool nobits{false};           // SHT_NOBITS: offset is the would-be position
    bool tableAlign8{false};      // .shstrtab: file offset 8-aligned (v0.4 layout)
    std::uint64_t offset{0};      // sh_offset (assigned during layout)
    std::vector<std::uint8_t> bytes;  // payload; empty for SHT_NOBITS
};

// STT_* nibble of st_info for an ObjSymbol (§38.3): defined functions are
// STT_FUNC, defined objects STT_OBJECT, externals STT_NOTYPE. Every real
// symbol binds STB_GLOBAL — the object model has no linkage field, so the
// documented v0.4 policy is "defined symbols bind global" (this is why
// .symtab's sh_info is 1: only the null entry is a local symbol).
std::uint8_t symbolTypeNibble(const ObjSymbol& sym) {
    if (!sym.defined) {
        return kSttNotype;
    }
    switch (sym.kind) {
    case ObjSymbol::Kind::Function:
        return kSttFunc;
    case ObjSymbol::Kind::Object:
        return kSttObject;
    case ObjSymbol::Kind::External:
        return kSttNotype;  // defined-but-untyped input: encode NOTYPE
    }
    return kSttNotype;
}

// x86-64 psABI relocation number for one ObjRelocKind (§38.4).
std::uint32_t relocType(ObjRelocKind kind) {
    switch (kind) {
    case ObjRelocKind::Abs64:
        return kRX8664Abs64;
    case ObjRelocKind::PCRel32:
        return kRX8664Pc32;
    case ObjRelocKind::GotPCRel32:
        return kRX8664Gotpcrel;
    case ObjRelocKind::PltRel32:
        return kRX8664Plt32;
    }
    return kRX8664Abs64;  // unreachable for a valid enumerator
}

// ---- header emission ------------------------------------------------------

// Elf64_Ehdr (gABI §File Header), little-endian: magic, ELFCLASS64,
// ELFDATA2LSB, EV_CURRENT, SysV OSABI, zero pad; ET_REL; EM_X86_64; no
// entry point and no program header table (a relocatable object has
// neither); the section header table follows the section contents.
void emitEhdr(std::vector<std::uint8_t>& out, std::uint64_t shoff,
              std::uint16_t shnum, std::uint16_t shstrndx) {
    out.push_back(0x7F);
    out.push_back(static_cast<std::uint8_t>('E'));
    out.push_back(static_cast<std::uint8_t>('L'));
    out.push_back(static_cast<std::uint8_t>('F'));
    out.push_back(kElfClass64);
    out.push_back(kElfData2Lsb);
    out.push_back(kEvCurrent);
    out.push_back(0);  // EI_OSABI: ELFOSABI_NONE (SysV)
    out.push_back(0);  // EI_ABIVERSION
    for (std::size_t i = 0; i < 7; ++i) {
        out.push_back(0);  // e_ident padding
    }
    emitU16(out, kEtRel);
    emitU16(out, kEmX86_64);
    emitU32(out, kEvCurrent);  // e_version
    emitU64(out, 0);           // e_entry: none in ET_REL
    emitU64(out, 0);           // e_phoff: no program header table
    emitU64(out, shoff);       // e_shoff
    emitU32(out, 0);           // e_flags
    emitU16(out, static_cast<std::uint16_t>(kEhdrSize));
    emitU16(out, 0);  // e_phentsize
    emitU16(out, 0);  // e_phnum
    emitU16(out, static_cast<std::uint16_t>(kShdrSize));
    emitU16(out, shnum);
    emitU16(out, shstrndx);
}

// Elf64_Shdr (gABI §Section Header), little-endian. ET_REL sections carry
// no address, so sh_addr is zero for every section.
void emitShdr(std::vector<std::uint8_t>& out, const SectionPlan& section) {
    emitU32(out, section.shName);    // sh_name
    emitU32(out, section.type);      // sh_type
    emitU64(out, section.flags);     // sh_flags
    emitU64(out, 0);                 // sh_addr
    emitU64(out, section.offset);    // sh_offset
    emitU64(out, section.size);     // sh_size
    emitU32(out, section.link);     // sh_link
    emitU32(out, section.info);     // sh_info
    emitU64(out, section.addralign);  // sh_addralign
    emitU64(out, section.entsize);  // sh_entsize
}

}  // namespace

// ---- buildElf64Object -----------------------------------------------------

std::vector<std::uint8_t> buildElf64Object(const ObjModule& module,
                                           diag::DiagnosticEngine& diags) {
    const auto fail = [&diags](const std::string& what) {
        diags.report(diag::Severity::Error, diag::DiagCode::IrLoweringError,
                     source::SourceSpan{}, "ELF64 object writer: " + what);
    };

    // ---- validation (fail closed before any byte is planned) ------------

    if (module.symbols.empty()) {
        fail("symbol table is empty — the module must define at least its entry symbol");
        return {};
    }

    bool entryDefined = false;
    for (const ObjSymbol& sym : module.symbols) {
        if (sym.defined && sym.name == module.entrySymbol) {
            entryDefined = true;
            break;
        }
    }
    if (!entryDefined) {
        fail("entry symbol '" + module.entrySymbol +
             "' is not defined in the symbol table");
        return {};
    }

    std::vector<std::string> definedNames;
    for (const ObjSymbol& sym : module.symbols) {
        if (!sym.defined) {
            continue;  // an undefined external with the same name is legal
        }
        bool duplicate = false;
        for (const std::string& existing : definedNames) {
            if (existing == sym.name) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) {
            fail("symbol '" + sym.name + "' is defined more than once (duplicate strong definition)");
            return {};
        }
        definedNames.push_back(sym.name);
    }

    for (const ObjReloc& reloc : module.relocs) {
        if (static_cast<std::size_t>(reloc.symbolIndex) >= module.symbols.size()) {
            fail("relocation symbol index " + std::to_string(reloc.symbolIndex) +
                 " is out of range (0.." +
                 std::to_string(module.symbols.size() - 1) + ")");
            return {};
        }
        // The v0.4 layout emits relocation sections for .text and .data
        // only (§38.4); anything else would silently drop a relocation.
        if (reloc.section == ObjSection::Rodata || reloc.section == ObjSection::Bss) {
            fail("relocation at offset " + std::to_string(reloc.offset) +
                 " targets a section with no relocation section in the v0.4 layout");
            return {};
        }
        if (reloc.section == ObjSection::Data && module.data.empty()) {
            fail("relocation at offset " + std::to_string(reloc.offset) +
                 " targets '.data', which is empty and therefore not emitted");
            return {};
        }
        // Extent invariant (wave 3): the place of the relocation must lie
        // within the target section (gABI r_offset is section-relative in
        // ET_REL) and the relocated field must fit entirely.
        const std::uint64_t width =
            reloc.kind == ObjRelocKind::Abs64 ? 8ull : 4ull;
        const std::uint64_t limit = reloc.section == ObjSection::Data
                                       ? module.data.size()
                                       : module.text.size();
        if (reloc.offset > limit || limit - reloc.offset < width) {
            fail("relocation offset " + std::to_string(reloc.offset) +
                 " lies outside its target section's extent");
            return {};
        }
    }

    // ---- section plan (documented v0.4 order) ----------------------------

    const bool hasRodata = !module.rodata.empty();
    const bool hasData = !module.data.empty();
    const bool hasBss = module.bssSize > 0;
    std::size_t textRelocs = 0;
    std::size_t dataRelocs = 0;
    for (const ObjReloc& reloc : module.relocs) {
        if (reloc.section == ObjSection::Text) {
            ++textRelocs;
        } else if (reloc.section == ObjSection::Data) {
            ++dataRelocs;
        }
    }

    // sh_addralign policy: the maximum alignment of the section's contents
    // (gABI: 1 — or 0 for the null section — means no alignment
    // constraint): 16-byte code, symbol alignments for the data sections,
    // 8-byte Elf64_Sym/Elf64_Rela records, byte-aligned string tables.
    const auto maxSymbolAlign = [&module](ObjSection which, std::uint64_t floor) {
        std::uint64_t best = floor;
        for (const ObjSymbol& sym : module.symbols) {
            if (sym.defined && sym.section == which) {
                std::uint64_t align = sym.alignment;
                if (align == 0) {
                    align = 1;  // the input contract's "no alignment" form
                }
                if (align > best) {
                    best = align;
                }
            }
        }
        return best;
    };

    std::vector<SectionPlan> sections;
    sections.reserve(10);

    // Index 0: the null section (gABI: first entry reserved, all zeroes).
    {
        SectionPlan nullSection;
        nullSection.addralign = 0;
        sections.push_back(std::move(nullSection));
    }
    const auto pushSection = [&sections](SectionPlan plan) {
        sections.push_back(std::move(plan));
        return static_cast<std::uint32_t>(sections.size() - 1);
    };

    // .text: always emitted, even when empty — the entry section of every
    // object (§38.2); ALLOC|EXECINSTR, 16-byte alignment.
    SectionPlan text;
    text.name = ".text";
    text.type = kShtProgbits;
    text.flags = kShfAlloc | kShfExecInstr;
    text.addralign = kTextAlign;
    text.size = module.text.size();
    text.bytes = module.text;
    const std::uint32_t textIndex = pushSection(std::move(text));

    std::uint32_t rodataIndex = 0;
    if (hasRodata) {
        SectionPlan rodata;
        rodata.name = ".rodata";
        rodata.type = kShtProgbits;
        rodata.flags = kShfAlloc;
        rodata.addralign = maxSymbolAlign(ObjSection::Rodata, 1);
        rodata.size = module.rodata.size();
        rodata.bytes = module.rodata;
        rodataIndex = pushSection(std::move(rodata));
    }

    std::uint32_t dataIndex = 0;
    if (hasData) {
        SectionPlan data;
        data.name = ".data";
        data.type = kShtProgbits;
        data.flags = kShfAlloc | kShfWrite;
        data.addralign = maxSymbolAlign(ObjSection::Data, kDataAlign);
        data.size = module.data.size();
        data.bytes = module.data;
        dataIndex = pushSection(std::move(data));
    }

    // .bss: SHT_NOBITS — no file bytes; sh_size is the module's bssSize
    // (§38.3 zero-initialized globals; the encoder's bssSize is defined as
    // the alignment-padded extent of exactly these symbols).
    std::uint32_t bssIndex = 0;
    if (hasBss) {
        SectionPlan bss;
        bss.name = ".bss";
        bss.type = kShtNobits;
        bss.flags = kShfAlloc | kShfWrite;
        bss.addralign = maxSymbolAlign(ObjSection::Bss, kDataAlign);
        bss.size = module.bssSize;
        bss.nobits = true;
        bssIndex = pushSection(std::move(bss));
    }

    // Relocation sections: SHF_INFO_LINK (sh_info is the target section
    // index); sh_link is .symtab (wired below, after its index exists).
    std::uint32_t relaTextIndex = 0;
    if (textRelocs > 0) {
        SectionPlan rela;
        rela.name = ".rela.text";
        rela.type = kShtRela;
        rela.flags = kShfInfoLink;
        rela.addralign = kRecordAlign;
        rela.entsize = kRelaEntSize;
        relaTextIndex = pushSection(std::move(rela));
    }

    std::uint32_t relaDataIndex = 0;
    if (dataRelocs > 0) {
        SectionPlan rela;
        rela.name = ".rela.data";
        rela.type = kShtRela;
        rela.flags = kShfInfoLink;
        rela.addralign = kRecordAlign;
        rela.entsize = kRelaEntSize;
        relaDataIndex = pushSection(std::move(rela));
    }

    SectionPlan symtab;
    symtab.name = ".symtab";
    symtab.type = kShtSymtab;
    symtab.addralign = kRecordAlign;
    symtab.entsize = kSymEntSize;
    const std::uint32_t symtabIndex = pushSection(std::move(symtab));

    SectionPlan strtab;
    strtab.name = ".strtab";
    strtab.type = kShtStrtab;
    strtab.addralign = 1;
    const std::uint32_t strtabIndex = pushSection(std::move(strtab));

    SectionPlan shstrtab;
    shstrtab.name = ".shstrtab";
    shstrtab.type = kShtStrtab;
    shstrtab.addralign = 1;
    shstrtab.tableAlign8 = true;  // v0.4 file layout: 8-aligned offset
    const std::uint32_t shstrtabIndex = pushSection(std::move(shstrtab));

    if (sections.size() > kMaxSections) {
        fail("too many sections for the plain e_shnum field (v0.4 emits at most " +
             std::to_string(kMaxSections) + ")");
        return {};
    }

    // ---- symbol wiring: section indices and .bss offsets -----------------

    // st_shndx per symbol: externals are SHN_UNDEF; defined symbols name
    // their section — a defined symbol in an omitted section is a module
    // inconsistency and fails closed.
    std::vector<std::uint32_t> shndx(module.symbols.size(), kShnUndef);

    // st_value per symbol: the offset within the section for defined
    // symbols. .bss offsets are assigned by this writer (SHT_NOBITS has no
    // file bytes to carry positions): a deterministic cumulative cursor
    // honoring each symbol's alignment, in symbol-table order.
    std::vector<std::uint64_t> stValue(module.symbols.size(), 0);
    std::uint64_t bssCursor = 0;
    for (std::size_t i = 0; i < module.symbols.size(); ++i) {
        const ObjSymbol& sym = module.symbols[i];
        if (!sym.defined) {
            continue;  // externals: SHN_UNDEF, value 0, size 0
        }
        switch (sym.section) {
        case ObjSection::Text:
            shndx[i] = textIndex;
            break;
        case ObjSection::Rodata:
            if (!hasRodata) {
                fail("symbol '" + sym.name +
                     "' is defined in '.rodata', which is empty and not emitted");
                return {};
            }
            shndx[i] = rodataIndex;
            break;
        case ObjSection::Data:
            if (!hasData) {
                fail("symbol '" + sym.name +
                     "' is defined in '.data', which is empty and not emitted");
                return {};
            }
            shndx[i] = dataIndex;
            break;
        case ObjSection::Bss:
            if (!hasBss) {
                fail("symbol '" + sym.name +
                     "' is defined in '.bss', which has size 0 and is not emitted");
                return {};
            }
            shndx[i] = bssIndex;
            break;
        }
        if (sym.section == ObjSection::Bss) {
            std::uint64_t align = sym.alignment;
            if (align == 0) {
                align = 1;
            }
            bssCursor = alignUp(bssCursor, align);
            stValue[i] = bssCursor;
            bssCursor += sym.size;
        } else {
            // Extent invariant (wave 3): a defined symbol reaching past
            // its section's bytes produces a mis-applied or rejected
            // relocation downstream — fail closed here.
            const std::uint64_t limit =
                sym.section == ObjSection::Text ? module.text.size()
                : sym.section == ObjSection::Rodata ? module.rodata.size()
                : module.data.size();
            if (sym.offset + sym.size > limit) {
                fail("symbol '" + sym.name + "' extends past its section's "
                     "extent");
                return {};
            }
            stValue[i] = sym.offset;
        }
    }
    // Cross-check (wave 3): this writer RECOMPUTES .bss offsets from the
    // symbol table while sh_size comes from the encoder's own globals
    // walk (ObjModule::bssSize); if the two walks ever diverge in set,
    // order, alignment or size, the emitted st_values disagree with
    // sh_size and a symbol extends into the next section's storage. The
    // integrated chain keeps them arithmetically identical; the guard
    // makes any divergence fail closed instead of silently mismatching.
    if (bssCursor != module.bssSize) {
        fail("recomputed .bss symbol extent (" + std::to_string(bssCursor) +
             ") disagrees with the module bssSize (" +
             std::to_string(module.bssSize) + ")");
        return {};
    }

    // ---- .strtab and .symtab (gABI §Symbol Table; §38.3) ------------------

    StringPool strtabPool;
    std::vector<std::uint8_t> symtabBytes;
    symtabBytes.reserve(kSymEntSize * (module.symbols.size() + 1));
    for (std::size_t i = 0; i < kSymEntSize; ++i) {
        symtabBytes.push_back(0);  // entry 0: the reserved null symbol
    }
    for (std::size_t i = 0; i < module.symbols.size(); ++i) {
        const ObjSymbol& sym = module.symbols[i];
        // st_name: offset of the NUL-terminated name in .strtab.
        emitU32(symtabBytes, strtabPool.intern(sym.name));
        // st_info = STB_GLOBAL << 4 | STT_* (SysV nibbles).
        emitU8(symtabBytes, static_cast<std::uint8_t>(
                                 (kStbGlobal << 4) | symbolTypeNibble(sym)));
        emitU8(symtabBytes, 0);       // st_other: no visibility qualifiers
        emitU16(symtabBytes, static_cast<std::uint16_t>(shndx[i]));  // st_shndx
        emitU64(symtabBytes, stValue[i]);  // st_value: offset in its section
        emitU64(symtabBytes, sym.defined ? sym.size : 0);  // st_size
    }

    // ---- relocation payloads (Elf64_Rela; §38.4) -------------------------

    std::vector<std::uint8_t> relaTextBytes;
    std::vector<std::uint8_t> relaDataBytes;
    for (const ObjReloc& reloc : module.relocs) {
        std::vector<std::uint8_t>& target =
            reloc.section == ObjSection::Data ? relaDataBytes : relaTextBytes;
        emitU64(target, reloc.offset);  // r_offset: within the target section
        // r_info = ELF64_R_SYM << 32 | ELF64_R_TYPE (gABI §Relocation).
        // The emitted symbol index is the input index + 1: entry 0 of
        // .symtab is the reserved null symbol, and ObjReloc::symbolIndex
        // is documented (object_model.hpp) as an index into the shared
        // 0-based symbol table, so the referenced symbol's entry is
        // symbolIndex + 1. tests/unit/elf_test.cpp pins these n+1 goldens
        // (its fixture comments document the same reserved-entry shift).
        const std::uint64_t symbolEntry =
            static_cast<std::uint64_t>(reloc.symbolIndex) + 1ULL;
        const std::uint64_t rInfo =
            (symbolEntry << 32) | static_cast<std::uint64_t>(relocType(reloc.kind));
        emitU64(target, rInfo);
        emitU64(target, static_cast<std::uint64_t>(reloc.addend));  // r_addend
    }

    // ---- payloads into the plan + sh_link/sh_info wiring -----------------

    sections[symtabIndex].bytes = std::move(symtabBytes);
    sections[symtabIndex].size = sections[symtabIndex].bytes.size();
    sections[symtabIndex].link = strtabIndex;  // associated string table
    // sh_info = one greater than the last local symbol index; only the
    // null entry is local (every real symbol binds STB_GLOBAL, above).
    sections[symtabIndex].info = 1;

    sections[strtabIndex].bytes = strtabPool.bytes();
    sections[strtabIndex].size = sections[strtabIndex].bytes.size();

    if (textRelocs > 0) {
        sections[relaTextIndex].bytes = std::move(relaTextBytes);
        sections[relaTextIndex].size = sections[relaTextIndex].bytes.size();
        sections[relaTextIndex].link = symtabIndex;
        sections[relaTextIndex].info = textIndex;  // SHF_INFO_LINK target
    }
    if (dataRelocs > 0) {
        sections[relaDataIndex].bytes = std::move(relaDataBytes);
        sections[relaDataIndex].size = sections[relaDataIndex].bytes.size();
        sections[relaDataIndex].link = symtabIndex;
        sections[relaDataIndex].info = dataIndex;
    }

    // .shstrtab: intern every planned section's name in section order;
    // the null section's empty name shares offset 0 (the leading NUL).
    StringPool shstrtabPool;
    for (SectionPlan& section : sections) {
        section.shName = shstrtabPool.intern(section.name);
    }
    // String-pool overflow guard (wave 3): st_name/sh_name offsets are
    // Elf32 words; a pool beyond 4 GiB would silently alias names.
    if (strtabPool.overflowed() || shstrtabPool.overflowed()) {
        fail("string table exceeds the 32-bit name-offset field");
        return {};
    }
    sections[shstrtabIndex].bytes = shstrtabPool.bytes();
    sections[shstrtabIndex].size = sections[shstrtabIndex].bytes.size();

    // ---- file layout (§38.2) ----------------------------------------------

    // Ehdr first, then section payloads in section order with alignment
    // padding to each section's sh_addralign; .shstrtab and the section
    // header table sit at 8-aligned offsets; a SHT_NOBITS section records
    // its would-be position and consumes no file bytes.
    std::uint64_t cursor = kEhdrSize;
    for (std::size_t i = 1; i < sections.size(); ++i) {
        SectionPlan& section = sections[i];
        std::uint64_t align = section.addralign == 0 ? 1 : section.addralign;
        if (section.tableAlign8) {
            align = std::max(align, kTableAlign);
        }
        section.offset = alignUp(cursor, align);
        if (!section.nobits) {
            cursor = section.offset + section.size;
        }
    }
    const std::uint64_t shoff = alignUp(cursor, kTableAlign);

    // ---- emit --------------------------------------------------------------

    const auto shnum = static_cast<std::uint16_t>(sections.size());
    const auto shstrndx = static_cast<std::uint16_t>(shstrtabIndex);

    std::vector<std::uint8_t> image;
    image.reserve(shoff + kShdrSize * static_cast<std::uint64_t>(sections.size()));
    emitEhdr(image, shoff, shnum, shstrndx);
    for (std::size_t i = 1; i < sections.size(); ++i) {
        const SectionPlan& section = sections[i];
        if (section.nobits) {
            continue;  // would-be offset recorded in the header only
        }
        while (image.size() < section.offset) {
            image.push_back(0);
        }
        image.insert(image.end(), section.bytes.begin(), section.bytes.end());
    }
    while (image.size() < shoff) {
        image.push_back(0);
    }
    for (const SectionPlan& section : sections) {
        emitShdr(image, section);
    }
    return image;
}

// ---- writeElf64Object -----------------------------------------------------

bool writeElf64Object(const ObjModule& module, const std::string& outputPath,
                      diag::DiagnosticEngine& diags) {
    // Build the complete image first (§38.6 step 1: no partial artifacts —
    // the output file is not even created unless the object is complete).
    const std::vector<std::uint8_t> image = buildElf64Object(module, diags);
    if (image.empty()) {
        return false;  // fail closed; the diagnostic is already reported
    }

    // RAII stdio handle: the FILE* is closed exactly once on every path.
    struct ScopedFile {
        std::FILE* fp{nullptr};

        explicit ScopedFile(std::FILE* f) : fp(f) {}
        ~ScopedFile() {
            if (fp != nullptr) {
                std::fclose(fp);
            }
        }
        ScopedFile(const ScopedFile&) = delete;
        ScopedFile& operator=(const ScopedFile&) = delete;
    };

    ScopedFile file(std::fopen(outputPath.c_str(), "wb"));
    if (file.fp == nullptr) {
        // Wave 4: an unwritable output path is an ENVIRONMENT failure
        // (E4004, exit class 1), not an internal compiler defect — matching
        // the linker driver's class for its own input/output failures
        // (docs/decisions.md "Wave 4").
        diags.report(diag::Severity::Error,
                     diag::DiagCode::ToolchainEnvironmentFailure,
                     source::SourceSpan{},
                     "ELF64 object writer: cannot open output file '" +
                         outputPath + "'");
        return false;
    }

    bool ok = std::fwrite(image.data(), 1, image.size(), file.fp) == image.size();
    if (ok) {
        ok = std::fflush(file.fp) == 0;
    }
    if (std::fclose(file.fp) != 0) {
        ok = false;
    }
    file.fp = nullptr;
    if (!ok) {
        std::remove(outputPath.c_str());  // never leave a partial artifact
        diags.report(diag::Severity::Error,
                     diag::DiagCode::ToolchainEnvironmentFailure,
                     source::SourceSpan{},
                     "ELF64 object writer: cannot write output file '" +
                         outputPath + "' in full");
        return false;
    }
    return true;
}

}  // namespace infinity::codegen
