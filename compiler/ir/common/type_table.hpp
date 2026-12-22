// Canonical semantic type table.
// Contract basis: INFINITY Design Document v0.4 §28.4: types are interned in
// a canonical semantic type table that distinguishes primitive scalar types,
// pointer types with pointee identity, and qualified types. Semantic type
// identity and target storage layout are separate: layout queries go through
// the target data layout service, never this table.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "compiler/ir/common/ids.hpp"

namespace infinity::ir {

// Primitive kinds of the implemented v0.1 subset. Fixed-width families and
// naming follow Design §4.2/§16.2; i128/u128/f16/f128 and composite types are
// outside the initial subset and recorded in docs/decisions.md.
enum class PrimKind : std::uint8_t {
    Void, Bool,
    I8, I16, I32, I64,
    U8, U16, U32, U64,
    F32, F64,
    Size, Uintptr,
};

enum class TypeKind : std::uint8_t { Prim, Pointer };

struct TypeRecord {
    TypeKind kind{TypeKind::Prim};
    PrimKind prim{PrimKind::Void};
    TypeId pointee{TypeId::Invalid};  // valid only for TypeKind::Pointer
    bool pointeeConst{false};         // `const T*` (Design §3.2/§16.4)

    bool operator==(const TypeRecord&) const noexcept = default;
};

// Interns and resolves TypeIds. Two identical type expressions always yield
// the same TypeId; equality is TypeId comparison. TypeId 1 is always `void`.
class TypeTable {
public:
    TypeTable();

    [[nodiscard]] TypeId prim(PrimKind) const noexcept;      // pre-interned
    [[nodiscard]] TypeId pointerTo(TypeId pointee, bool pointeeConst);  // interns
    [[nodiscard]] const TypeRecord& info(TypeId) const noexcept;

    // Deterministic rendering using locked postfix pointer notation:
    // "u8", "i32", "const u8*", "u8**" (Design §1.2/§4.4).
    [[nodiscard]] std::string toString(TypeId) const;

    // Classification helpers. Member functions: classification requires the
    // interned record (pointer vs primitive is not derivable from TypeId
    // alone once pointer interning allocates ids above the pre-interned
    // primitive range).
    [[nodiscard]] bool isVoid(TypeId) const;
    [[nodiscard]] bool isBool(TypeId) const;
    [[nodiscard]] bool isIntegral(TypeId) const;
    [[nodiscard]] bool isSigned(TypeId) const;
    [[nodiscard]] bool isFloat(TypeId) const;
    [[nodiscard]] bool isPointer(TypeId) const;
    [[nodiscard]] bool isPointerToVoid(TypeId) const;

    // Logical (target-independent) bit width of a scalar primitive; pointers
    // report the target-independent address-model width of 64 (actual layout
    // comes from the target data layout service).
    [[nodiscard]] std::uint32_t scalarBits(TypeId) const;

private:
    mutable std::vector<TypeRecord> records_;
    // Interning map for pointer types: key = (pointee, pointeeConst).
    struct PtrKey { std::uint64_t pointee; bool pointeeConst; };
};

}  // namespace infinity::ir
