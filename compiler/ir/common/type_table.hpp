// Canonical semantic type table.
// Contract basis: INFINITY Design Document v0.4 §28.4: types are interned in
// a canonical semantic type table that distinguishes primitive scalar types,
// pointer types with pointee identity, and qualified types. Semantic type
// identity and target storage layout are separate: layout queries go through
// the target data layout service, never this table.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "compiler/ir/common/ids.hpp"

namespace infinity::ir {

// Primitive kinds of the implemented v0.1 subset. Fixed-width families and
// naming follow Design §4.2/§16.2; i128/u128/f16/f128 are outside the
// subset and recorded in docs/decisions.md.
enum class PrimKind : std::uint8_t {
    Void, Bool,
    I8, I16, I32, I64,
    U8, U16, U32, U64,
    F32, F64,
    Size, Uintptr,
};

// v0.2 composite kinds (Design §4.3, systems-foundation milestone): nominal
// struct/union/enum plus structural arrays (§4.4). Semantics per §4.7:
// composites are nominal; arrays are structural.
// v0.3 additions (Design §16.8/§16.10, PROPOSED, recorded in
// docs/decisions.md): Distinct is a nominal identity over a representation
// type; Function is the structural function type (return + parameters). A
// function-pointer value type is a Pointer whose pointee is a Function
// record; the pointee cannot be dereferenced as an object.
enum class TypeKind : std::uint8_t {
    Prim, Pointer,
    Struct, Union, Enum, Array,
    Distinct, Function,
};

struct TypeRecord {
    TypeKind kind{TypeKind::Prim};
    PrimKind prim{PrimKind::Void};
    TypeId pointee{TypeId::Invalid};  // valid only for TypeKind::Pointer
    bool pointeeConst{false};         // `const T*` (Design §3.2/§16.4)

    // v0.2 composites (additive fields, docs/decisions.md v0.2 section).
    // `prim` doubles as the enum representation type (I32; recorded
    // implementation decision); struct/union/array leave it Void.
    std::string name;                      // nominal name (Struct/Union/Enum)
    std::vector<TypeId> members;            // field types, declaration order
    std::vector<std::string> memberNames;   // field names, parallel to members
    TypeId elem{TypeId::Invalid};           // Array element type
    std::uint64_t count{0};                 // Array element count

    // v0.3 (additive; docs/decisions.md). Distinct: `repr` is the underlying
    // representation type (layout = repr's layout; nominal identity).
    // Function: `fnReturn`/`fnParams` describe the function type; a pointer
    // to this record is the function-pointer value type.
    TypeId repr{TypeId::Invalid};            // Distinct representation
    TypeId fnReturn{TypeId::Invalid};         // Function return type
    std::vector<TypeId> fnParams;             // Function parameter types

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

    // v0.2 composites (additive; Design §4.3/§4.4, §4.7). Structs, unions,
    // and enums are NOMINAL: declareComposite creates one record per call
    // and duplicate names are rejected by semantic analysis before this
    // table is consulted. Arrays are STRUCTURAL: identical (elem, count)
    // pairs always intern to the same TypeId. Field definition (struct and
    // union) happens after declaration to allow member-recursive layout
    // queries through the target data-layout service.
    [[nodiscard]] TypeId declareComposite(TypeKind kind, const std::string& name);
    void defineComposite(TypeId id, std::vector<TypeId> members,
                         std::vector<std::string> memberNames);
    [[nodiscard]] TypeId array(TypeId elem, std::uint64_t count);

    // v0.3 (additive; Design §16.8/§16.10). Distinct types are NOMINAL:
    // declareDistinct creates one new record per declared name over the
    // representation type. Function types are STRUCTURAL: identical
    // (return, params) signatures intern to the same TypeId.
    [[nodiscard]] TypeId declareDistinct(const std::string& name, TypeId repr);
    [[nodiscard]] TypeId functionType(TypeId fnReturn, const std::vector<TypeId>& params);

    // Deterministic rendering using locked postfix pointer notation:
    // "u8", "i32", "const u8*", "u8**" (Design §1.2/§4.4). Composites render
    // as "struct N", "union N", "enum N", and "T[count]" (recorded v0.2
    // rendering decision). v0.3: distinct types render as "distinct N";
    // a function type renders "fn ret(params)"; a pointer to a function
    // type renders in the recorded v0.3 source spelling "ret(*)(p1,p2)".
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
    [[nodiscard]] bool isStruct(TypeId) const;
    [[nodiscard]] bool isUnion(TypeId) const;
    [[nodiscard]] bool isEnum(TypeId) const;
    [[nodiscard]] bool isArray(TypeId) const;
    [[nodiscard]] bool isComposite(TypeId) const;  // struct/union/enum/array
    // v0.3: distinct type (nominal wrapper), function type (the pointee of
    // a function pointer), and function-pointer value type (Pointer whose
    // pointee kind is Function).
    [[nodiscard]] bool isDistinct(TypeId) const;
    [[nodiscard]] bool isFunctionType(TypeId) const;
    [[nodiscard]] bool isFnPtr(TypeId) const;
    // Distinct over distinct is not constructed by v0.3 (the representation
    // is unwrapped once at declaration); this returns the underlying
    // (innermost) non-Distinct representation type id.
    [[nodiscard]] TypeId unwrapDistinct(TypeId) const;
    // Function-pointer signature access; both return Invalid/empty for a
    // non-function-pointer type.
    [[nodiscard]] TypeId fnPtrReturn(TypeId) const;
    [[nodiscard]] std::vector<TypeId> fnPtrParams(TypeId) const;

    // Index of a named field within a struct/union record, or -1 when the
    // record is not such a composite or has no field of that name.
    [[nodiscard]] std::int64_t memberIndex(TypeId, std::string_view) const;

    // Logical (target-independent) bit width of a scalar primitive; pointers
    // report the target-independent address-model width of 64 (actual layout
    // comes from the target data layout service).
    [[nodiscard]] std::uint32_t scalarBits(TypeId) const;

private:
    // Interned records in declaration order; type interning is a linear scan
    // over this vector (pointer/array/function types scan for a structural
    // match; nominal types append one record per declaration) — there is no
    // secondary interning map.
    std::vector<TypeRecord> records_;
};

}  // namespace infinity::ir
