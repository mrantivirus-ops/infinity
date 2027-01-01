// ELF64 relocatable-object writer (v0.4 native backend).
// Contract basis: INFINITY Design Document v0.5 §38.1 (object files),
// §38.2 (object file contents), §38.3 (symbol model), §38.4 (relocations:
// R_X86_64_64 / R_X86_64_PC32 / R_X86_64_GOTPCREL / R_X86_64_PLT32),
// §38.5 (static non-PIE link model — absolute 64-bit symbol addressing,
// PLT-form external calls), §38.6 step 1 (standards-compliant objects the
// platform linker consumes); docs/decisions.md "v0.4 milestone"
// (ELF64 relocatable objects with an integrated writer, no external
// assembler). Field encodings follow the ELF64 generic ABI (gABI:
// Elf64_Ehdr, Elf64_Shdr, Elf64_Sym, Elf64_Rela, ET_REL, EM_X86_64) and
// the x86-64 psABI relocation numbers.
//
// Input contract: compiler/codegen/object_model.hpp (ObjModule). The
// emitted section order is the documented v0.4 layout: the null section,
// .text (always present, even when empty — the entry section of every
// object), .rodata/.data when nonempty, .bss when bssSize > 0,
// .rela.text/.rela.data when their target sections carry relocations,
// then .symtab, .strtab, .shstrtab.
//
// Fail-closed contract (IC23-PX §16.4): an empty symbol table, a missing
// entry symbol, duplicate strong defined names, an out-of-range relocation
// symbol index, or a relocation/symbol against an omitted section is
// reported through the diagnostic engine in the IR-lowering
// compiler-defect class and the build fails — an empty byte vector from
// buildElf64Object, false from writeElf64Object, and never a partial
// output file. The writer never throws for an expected failure and never
// emits a partial artifact (§38.6 step 1: the image is complete before the
// output file exists).
//
// Determinism (docs/decisions.md v0.4; IC23-PX §12.3): no build-id, no
// timestamps, no uninitialized bytes — byte-for-byte reproducible output.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "compiler/codegen/object_model.hpp"
#include "compiler/diagnostics/diagnostics.hpp"

namespace infinity::codegen {

// Builds the complete ELF64 relocatable-object image for `module`
// (§38.2, §38.6 step 1). Purely a function of the input: two identical
// ObjModules produce byte-identical images. On an input contract
// violation a diagnostic is reported and the empty byte vector is
// returned (fail closed — an empty result always accompanies an error).
[[nodiscard]] std::vector<std::uint8_t> buildElf64Object(
    const ObjModule& module, diag::DiagnosticEngine& diags);

// Writes the ELF64 relocatable object for `module` to `outputPath` for
// the platform linker (§38.6 step 1). The image is built completely in
// memory first: on failure the output file is never created, and a file
// that could not be written in full (for example, a full disk mid-write)
// is removed, so no partial artifact ever survives.
[[nodiscard]] bool writeElf64Object(const ObjModule& module,
                                    const std::string& outputPath,
                                    diag::DiagnosticEngine& diags);

}  // namespace infinity::codegen
