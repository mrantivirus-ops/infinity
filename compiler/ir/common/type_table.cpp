#include "compiler/ir/common/type_table.hpp"

namespace infinity::ir {

namespace {

// Positional aggregate initialization of TypeRecord would trigger
// -Werror=missing-field-initializers now that the record carries the v0.2
// composite fields; build records field by field instead.
TypeRecord primRecord(PrimKind kind) noexcept {
    TypeRecord record;
    record.kind = TypeKind::Prim;
    record.prim = kind;
    return record;
}

TypeRecord pointerRecord(TypeId pointee, bool pointeeConst) noexcept {
    TypeRecord record;
    record.kind = TypeKind::Pointer;
    record.prim = PrimKind::Void;
    record.pointee = pointee;
    record.pointeeConst = pointeeConst;
    return record;
}

std::string_view primName(PrimKind kind) noexcept {
    switch (kind) {
        case PrimKind::Void: return "void";
        case PrimKind::Bool: return "bool";
        case PrimKind::I8: return "i8";
        case PrimKind::I16: return "i16";
        case PrimKind::I32: return "i32";
        case PrimKind::I64: return "i64";
        case PrimKind::U8: return "u8";
        case PrimKind::U16: return "u16";
        case PrimKind::U32: return "u32";
        case PrimKind::U64: return "u64";
        case PrimKind::F32: return "f32";
        case PrimKind::F64: return "f64";
        case PrimKind::Size: return "size";
        case PrimKind::Uintptr: return "uintptr";
    }
    return "?";
}

}  // namespace

TypeTable::TypeTable() {
    // Pre-interned primitives: TypeId = PrimKind value + 1; TypeId 1 is void.
    records_.reserve(16);
    records_.push_back(primRecord(PrimKind::Void));
    records_.push_back(primRecord(PrimKind::Bool));
    records_.push_back(primRecord(PrimKind::I8));
    records_.push_back(primRecord(PrimKind::I16));
    records_.push_back(primRecord(PrimKind::I32));
    records_.push_back(primRecord(PrimKind::I64));
    records_.push_back(primRecord(PrimKind::U8));
    records_.push_back(primRecord(PrimKind::U16));
    records_.push_back(primRecord(PrimKind::U32));
    records_.push_back(primRecord(PrimKind::U64));
    records_.push_back(primRecord(PrimKind::F32));
    records_.push_back(primRecord(PrimKind::F64));
    records_.push_back(primRecord(PrimKind::Size));
    records_.push_back(primRecord(PrimKind::Uintptr));
}

TypeId TypeTable::prim(PrimKind kind) const noexcept {
    return TypeId(static_cast<std::uint32_t>(kind) + 1);
}

TypeId TypeTable::pointerTo(TypeId pointee, bool pointeeConst) {
    // Interning: identical (pointee, pointeeConst) must yield the same TypeId.
    for (std::size_t i = 0; i < records_.size(); ++i) {
        const TypeRecord& record = records_[i];
        if (record.kind == TypeKind::Pointer && record.pointee == pointee &&
            record.pointeeConst == pointeeConst) {
            return TypeId(static_cast<std::uint32_t>(i) + 1);
        }
    }
    records_.push_back(pointerRecord(pointee, pointeeConst));
    return TypeId(static_cast<std::uint32_t>(records_.size()));
}

TypeId TypeTable::declareComposite(TypeKind kind, const std::string& name) {
    // Nominal interning (§4.7): one record per declared name. Duplicate
    // names are rejected by semantic analysis before reaching this call.
    TypeRecord record;
    record.kind = kind;
    record.name = name;
    if (kind == TypeKind::Enum) {
        // Recorded v0.2 implementation decision: enum representation is i32.
        record.prim = PrimKind::I32;
    }
    records_.push_back(std::move(record));
    return TypeId(static_cast<std::uint32_t>(records_.size()));
}

void TypeTable::defineComposite(TypeId id, std::vector<TypeId> members,
                                 std::vector<std::string> memberNames) {
    const std::size_t index = static_cast<std::size_t>(id);
    if (index == 0 || index > records_.size()) {
        return;  // invalid id; verifiers reject such types upstream
    }
    TypeRecord& record = records_[index - 1];
    if (record.kind != TypeKind::Struct && record.kind != TypeKind::Union) {
        return;
    }
    // The two vectors are read in parallel by layout (members) and lookup
    // (memberNames), so storing a divergent pair would desynchronize lookup
    // from layout, and an empty definition would record a bodyless composite.
    // The table has no diagnostics channel (the semantic layer validates
    // field declarations before defining, so these calls are unreachable in
    // a sound pipeline); do not invent an error channel — reject the call by
    // not storing the broken record (debug-assert in spirit).
    if (members.size() != memberNames.size() || members.empty()) {
        return;
    }
    record.members = std::move(members);
    record.memberNames = std::move(memberNames);
}

TypeId TypeTable::array(TypeId elem, std::uint64_t count) {
    // Structural interning (§4.4): identical (elem, count) yields one id.
    for (std::size_t i = 0; i < records_.size(); ++i) {
        const TypeRecord& record = records_[i];
        if (record.kind == TypeKind::Array && record.elem == elem &&
            record.count == count) {
            return TypeId(static_cast<std::uint32_t>(i) + 1);
        }
    }
    TypeRecord record;
    record.kind = TypeKind::Array;
    record.elem = elem;
    record.count = count;
    records_.push_back(std::move(record));
    return TypeId(static_cast<std::uint32_t>(records_.size()));
}

TypeId TypeTable::declareDistinct(const std::string& name, TypeId repr) {
    // Nominal interning (Design §16.8): one new record per declared name.
    // Duplicate names are rejected by semantic analysis before this call.
    // Distinct-over-distinct is not constructed in v0.3: semantic analysis
    // unwraps the representation once before calling (recorded decision),
    // so `repr` is stored verbatim and `unwrapDistinct` stays defensive.
    TypeRecord record;
    record.kind = TypeKind::Distinct;
    record.prim = PrimKind::Void;
    record.name = name;
    record.repr = repr;
    records_.push_back(std::move(record));
    return TypeId(static_cast<std::uint32_t>(records_.size()));
}

TypeId TypeTable::functionType(TypeId fnReturn, const std::vector<TypeId>& params) {
    // Structural interning (Design §16.10): identical (return, params)
    // signatures intern to one id, mirroring the pointer interning scan
    // (a Function record is never nominal; it is the pointee of a fn-ptr).
    for (std::size_t i = 0; i < records_.size(); ++i) {
        const TypeRecord& record = records_[i];
        if (record.kind == TypeKind::Function && record.fnReturn == fnReturn &&
            record.fnParams == params) {
            return TypeId(static_cast<std::uint32_t>(i) + 1);
        }
    }
    TypeRecord record;
    record.kind = TypeKind::Function;
    record.prim = PrimKind::Void;
    record.fnReturn = fnReturn;
    record.fnParams = params;
    records_.push_back(std::move(record));
    return TypeId(static_cast<std::uint32_t>(records_.size()));
}

const TypeRecord& TypeTable::info(TypeId id) const noexcept {
    // ALIASING HAZARD (documented, deliberately kept): an invalid id (0 or
    // above the table) resolves to the void record, so isVoid(Invalid) is
    // true and every classifier matches void's shape. Pipeline callers
    // cannot all be proven to guard valid(id) first (several isVoid call
    // sites in semantic/lir/hir/mir take unguarded ids), so the void aliasing
    // stays as the total-query contract; toString renders invalid ids
    // distinctly below so the hazard is at least observable.
    const std::size_t index = static_cast<std::size_t>(id);
    if (index == 0 || index > records_.size()) {
        static const TypeRecord kVoid = primRecord(PrimKind::Void);
        return kVoid;
    }
    return records_[index - 1];
}

std::string TypeTable::toString(TypeId id) const {
    if (!valid(id)) {
        // Invalid ids resolve to the void record in info() (the documented
        // aliasing hazard above); rendering them as "void" would launder a
        // broken id through diagnostics and dumps, so they render
        // distinctly instead.
        return "<invalid>";
    }
    const TypeRecord& record = info(id);
    switch (record.kind) {
        case TypeKind::Prim: {
            return std::string(primName(record.prim));
        }
        case TypeKind::Pointer: {
            const TypeRecord& pointee = info(record.pointee);
            if (pointee.kind == TypeKind::Function) {
                // Recorded v0.3 source spelling (§16.10): "ret(*)(p1,p2)".
                // `const` on a function-pointer type is rejected by semantic
                // analysis, so this shape never carries pointeeConst.
                std::string out = toString(pointee.fnReturn) + "(*)(";
                for (std::size_t i = 0; i < pointee.fnParams.size(); ++i) {
                    if (i != 0) {
                        out += ",";
                    }
                    out += toString(pointee.fnParams[i]);
                }
                out += ")";
                return out;
            }
            // Locked postfix pointer notation (Design §1.2): "const u8*",
            // "u8**".
            if (record.pointeeConst) {
                return "const " + toString(record.pointee) + "*";
            }
            return toString(record.pointee) + "*";
        }
        case TypeKind::Struct:
            return "struct " + record.name;
        case TypeKind::Union:
            return "union " + record.name;
        case TypeKind::Enum:
            return "enum " + record.name;
        case TypeKind::Array:
            // Recorded v0.2 rendering decision: type-first "T[count]".
            return toString(record.elem) + "[" + std::to_string(record.count) +
                   "]";
        case TypeKind::Distinct:
            // Recorded v0.3 rendering decision (§16.8).
            return "distinct " + record.name;
        case TypeKind::Function: {
            // Recorded v0.3 rendering decision (§16.10): "fn ret(p1,p2)".
            std::string out = "fn " + toString(record.fnReturn) + "(";
            for (std::size_t i = 0; i < record.fnParams.size(); ++i) {
                if (i != 0) {
                    out += ",";
                }
                out += toString(record.fnParams[i]);
            }
            out += ")";
            return out;
        }
    }
    return "?";
}

bool TypeTable::isVoid(TypeId id) const {
    const TypeRecord& record = info(id);
    return record.kind == TypeKind::Prim && record.prim == PrimKind::Void;
}

bool TypeTable::isBool(TypeId id) const {
    const TypeRecord& record = info(id);
    return record.kind == TypeKind::Prim && record.prim == PrimKind::Bool;
}

bool TypeTable::isIntegral(TypeId id) const {
    const TypeRecord& record = info(id);
    if (record.kind != TypeKind::Prim) {
        return false;
    }
    switch (record.prim) {
        case PrimKind::I8: case PrimKind::I16: case PrimKind::I32: case PrimKind::I64:
        case PrimKind::U8: case PrimKind::U16: case PrimKind::U32: case PrimKind::U64:
        case PrimKind::Size: case PrimKind::Uintptr:
            return true;
        default:
            return false;
    }
}

bool TypeTable::isSigned(TypeId id) const {
    const TypeRecord& record = info(id);
    if (record.kind != TypeKind::Prim) {
        return false;
    }
    switch (record.prim) {
        case PrimKind::I8: case PrimKind::I16: case PrimKind::I32: case PrimKind::I64:
            return true;
        default:
            return false;
    }
}

bool TypeTable::isFloat(TypeId id) const {
    const TypeRecord& record = info(id);
    return record.kind == TypeKind::Prim &&
           (record.prim == PrimKind::F32 || record.prim == PrimKind::F64);
}

bool TypeTable::isPointer(TypeId id) const {
    return info(id).kind == TypeKind::Pointer;
}

bool TypeTable::isPointerToVoid(TypeId id) const {
    const TypeRecord& record = info(id);
    return record.kind == TypeKind::Pointer && isVoid(record.pointee);
}

bool TypeTable::isStruct(TypeId id) const {
    return info(id).kind == TypeKind::Struct;
}

bool TypeTable::isUnion(TypeId id) const {
    return info(id).kind == TypeKind::Union;
}

bool TypeTable::isEnum(TypeId id) const {
    return info(id).kind == TypeKind::Enum;
}

bool TypeTable::isArray(TypeId id) const {
    return info(id).kind == TypeKind::Array;
}

bool TypeTable::isComposite(TypeId id) const {
    switch (info(id).kind) {
        case TypeKind::Struct:
        case TypeKind::Union:
        case TypeKind::Enum:
        case TypeKind::Array:
            return true;
        case TypeKind::Prim:
        case TypeKind::Pointer:
        case TypeKind::Distinct:
        case TypeKind::Function:
            return false;
    }
    return false;
}

bool TypeTable::isDistinct(TypeId id) const {
    return info(id).kind == TypeKind::Distinct;
}

bool TypeTable::isFunctionType(TypeId id) const {
    return info(id).kind == TypeKind::Function;
}

bool TypeTable::isFnPtr(TypeId id) const {
    const TypeRecord& record = info(id);
    return record.kind == TypeKind::Pointer &&
           info(record.pointee).kind == TypeKind::Function;
}

TypeId TypeTable::unwrapDistinct(TypeId id) const {
    // Defensive walk (v0.3 never nests distinct records; an invalid/void
    // representation terminates the loop through the void record).
    TypeId t = id;
    while (info(t).kind == TypeKind::Distinct) {
        t = info(t).repr;
    }
    return t;
}

TypeId TypeTable::fnPtrReturn(TypeId id) const {
    if (!isFnPtr(id)) {
        return TypeId::Invalid;
    }
    return info(info(id).pointee).fnReturn;
}

std::vector<TypeId> TypeTable::fnPtrParams(TypeId id) const {
    if (!isFnPtr(id)) {
        return {};
    }
    return info(info(id).pointee).fnParams;
}

std::int64_t TypeTable::memberIndex(TypeId id, std::string_view name) const {
    const TypeRecord& record = info(id);
    if (record.kind != TypeKind::Struct && record.kind != TypeKind::Union) {
        return -1;
    }
    for (std::size_t i = 0; i < record.memberNames.size(); ++i) {
        if (record.memberNames[i] == name) {
            return static_cast<std::int64_t>(i);
        }
    }
    return -1;
}

std::uint32_t TypeTable::scalarBits(TypeId id) const {
    const TypeRecord& record = info(id);
    if (record.kind == TypeKind::Pointer) {
        return 64;  // target-independent address model; real layout via target
    }
    if (record.kind == TypeKind::Enum) {
        // Recorded v0.2 decision: enums are represented as i32 values.
        return 32;
    }
    if (record.kind == TypeKind::Distinct) {
        // Layout unwraps: a distinct value's storage is its representation's
        // (§16.8; IR/interpreter treat the distinct id as its repr for size).
        return scalarBits(record.repr);
    }
    if (record.kind == TypeKind::Function) {
        // A function type is never a scalar operand; 0 keeps the query total
        // (the value form is a Pointer to this record, not the record itself).
        return 0;
    }
    if (record.kind != TypeKind::Prim) {
        return 0;  // composites are not scalars; layout via target service
    }
    switch (record.prim) {
        case PrimKind::Void: return 0;
        case PrimKind::Bool: return 1;
        case PrimKind::I8: case PrimKind::U8: return 8;
        case PrimKind::I16: case PrimKind::U16: return 16;
        case PrimKind::I32: case PrimKind::U32: case PrimKind::F32: return 32;
        case PrimKind::I64: case PrimKind::U64: case PrimKind::F64:
        case PrimKind::Size: case PrimKind::Uintptr: return 64;
    }
    return 0;
}

}  // namespace infinity::ir
