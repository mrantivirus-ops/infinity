// Typed identifier wrappers shared by every canonical IR stage.
// Contract basis: INFINITY Design Document v0.4 §28.1 (stable identities):
// IR objects are referred to by compact integer handles backed by arenas, an
// ID is valid only in its owning module/function, and cross-function values
// must be explicit parameters, constants, symbols, or metadata.
// IC23-PX §43.2 guidance: strongly typed ID wrappers rather than plain
// uint32_t aliases; no global mutable compiler singleton.
#pragma once

#include <cstdint>

namespace infinity::ir {

enum class ModuleId : std::uint32_t { Invalid = 0 };
enum class SymbolId : std::uint32_t { Invalid = 0 };
enum class TypeId : std::uint32_t { Invalid = 0 };
enum class FunctionId : std::uint32_t { Invalid = 0 };
enum class BlockId : std::uint32_t { Invalid = 0 };
enum class ValueId : std::uint32_t { Invalid = 0 };
enum class NodeId : std::uint32_t { Invalid = 0 };
enum class RegionId : std::uint32_t { Invalid = 0 };
enum class InstructionId : std::uint32_t { Invalid = 0 };
enum class VRegId : std::uint32_t { Invalid = 0 };
enum class FrameIndex : std::int32_t { Invalid = -1 };
enum class RegisterId : std::uint32_t { Invalid = 0 };  // physical register

[[nodiscard]] constexpr bool valid(ModuleId id) noexcept { return id != ModuleId::Invalid; }
[[nodiscard]] constexpr bool valid(SymbolId id) noexcept { return id != SymbolId::Invalid; }
[[nodiscard]] constexpr bool valid(TypeId id) noexcept { return id != TypeId::Invalid; }
[[nodiscard]] constexpr bool valid(FunctionId id) noexcept { return id != FunctionId::Invalid; }
[[nodiscard]] constexpr bool valid(BlockId id) noexcept { return id != BlockId::Invalid; }
[[nodiscard]] constexpr bool valid(ValueId id) noexcept { return id != ValueId::Invalid; }
[[nodiscard]] constexpr bool valid(NodeId id) noexcept { return id != NodeId::Invalid; }
[[nodiscard]] constexpr bool valid(RegionId id) noexcept { return id != RegionId::Invalid; }
[[nodiscard]] constexpr bool valid(InstructionId id) noexcept { return id != InstructionId::Invalid; }
[[nodiscard]] constexpr bool valid(VRegId id) noexcept { return id != VRegId::Invalid; }
[[nodiscard]] constexpr bool valid(FrameIndex id) noexcept { return id != FrameIndex::Invalid; }
[[nodiscard]] constexpr bool valid(RegisterId id) noexcept { return id != RegisterId::Invalid; }

}  // namespace infinity::ir
