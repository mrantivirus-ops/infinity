// Target description and machine model.
// Contract basis: INFINITY Design Document v0.4 §34. The target description
// is declarative target data, never inferred from the build host (§27.3.3,
// §34.2: "The compiler must not use the compiler host's features as the
// compilation target unless host-target mode is explicitly selected").
// The v0.1 milestone declares one reference profile, x86_64-sysv-elf (§35.14),
// selected explicitly on the command line.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "compiler/ir/common/type_table.hpp"

namespace infinity::target {

// Logical register banks of the reference profile (§34.4 descriptive data).
struct PhysReg {
    std::string name;      // e.g. "rdi"
    std::uint32_t encoding{0};
    bool isReserved{false};
};

struct TargetMachine {
    std::string triple{"x86_64-sysv-elf"};      // §35.14 profile identity
    std::string abiProfile{"x86_64-sysv-elf"};
    std::uint32_t pointerSize{8};               // LP64 data model
    bool littleEndian{true};
    std::uint32_t stackAlignment{16};           // 16-byte call-boundary align
    // GP argument register sequence (SysV psABI, §35.14): rdi, rsi, rdx,
    // rcx, r8, r9; result in rax. FP argument/result bank: xmm0-xmm7.
    // Callee-saved: rbx, rbp, r12-r15.
    std::vector<std::string> gpArgRegs{"rdi", "rsi", "rdx", "rcx", "r8", "r9"};
    std::vector<std::string> fpArgRegs{"xmm0", "xmm1", "xmm2", "xmm3",
                                       "xmm4", "xmm5", "xmm6", "xmm7"};
    std::string intResultReg{"rax"};
    std::string fpResultReg{"xmm0"};
    std::vector<std::string> calleeSaved{"rbx", "rbp", "r12", "r13", "r14", "r15"};

    // Layout service (§34.3). Sizes/alignments of the v0.1 scalar subset
    // under the reference profile's LP64 data model.
    [[nodiscard]] std::uint32_t sizeOfScalar(ir::PrimKind) const;
    [[nodiscard]] std::uint32_t alignOfScalar(ir::PrimKind) const;
    [[nodiscard]] std::uint32_t pointerAlign() const { return pointerSize; }
};

[[nodiscard]] const TargetMachine& referenceTarget();

}  // namespace infinity::target
