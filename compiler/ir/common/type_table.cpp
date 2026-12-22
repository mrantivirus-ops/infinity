#include "compiler/ir/common/type_table.hpp"

namespace infinity::ir {

namespace {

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
    records_.push_back({TypeKind::Prim, PrimKind::Void, TypeId::Invalid, false});
    records_.push_back({TypeKind::Prim, PrimKind::Bool, TypeId::Invalid, false});
    records_.push_back({TypeKind::Prim, PrimKind::I8, TypeId::Invalid, false});
    records_.push_back({TypeKind::Prim, PrimKind::I16, TypeId::Invalid, false});
    records_.push_back({TypeKind::Prim, PrimKind::I32, TypeId::Invalid, false});
    records_.push_back({TypeKind::Prim, PrimKind::I64, TypeId::Invalid, false});
    records_.push_back({TypeKind::Prim, PrimKind::U8, TypeId::Invalid, false});
    records_.push_back({TypeKind::Prim, PrimKind::U16, TypeId::Invalid, false});
    records_.push_back({TypeKind::Prim, PrimKind::U32, TypeId::Invalid, false});
    records_.push_back({TypeKind::Prim, PrimKind::U64, TypeId::Invalid, false});
    records_.push_back({TypeKind::Prim, PrimKind::F32, TypeId::Invalid, false});
    records_.push_back({TypeKind::Prim, PrimKind::F64, TypeId::Invalid, false});
    records_.push_back({TypeKind::Prim, PrimKind::Size, TypeId::Invalid, false});
    records_.push_back({TypeKind::Prim, PrimKind::Uintptr, TypeId::Invalid, false});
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
    records_.push_back({TypeKind::Pointer, PrimKind::Void, pointee, pointeeConst});
    return TypeId(static_cast<std::uint32_t>(records_.size()));
}

const TypeRecord& TypeTable::info(TypeId id) const noexcept {
    const std::size_t index = static_cast<std::size_t>(id);
    if (index == 0 || index > records_.size()) {
        static const TypeRecord kVoid{TypeKind::Prim, PrimKind::Void, TypeId::Invalid, false};
        return kVoid;
    }
    return records_[index - 1];
}

std::string TypeTable::toString(TypeId id) const {
    const TypeRecord& record = info(id);
    if (record.kind == TypeKind::Prim) {
        return std::string(primName(record.prim));
    }
    // Locked postfix pointer notation (Design §1.2): "const u8*", "u8**".
    if (record.pointeeConst) {
        return "const " + toString(record.pointee) + "*";
    }
    return toString(record.pointee) + "*";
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

std::uint32_t TypeTable::scalarBits(TypeId id) const {
    const TypeRecord& record = info(id);
    if (record.kind == TypeKind::Pointer) {
        return 64;  // target-independent address model; real layout via target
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
