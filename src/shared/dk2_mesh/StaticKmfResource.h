#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>
namespace dk2::native_mesh {
enum class StaticKmfResourceStatus : std::uint32_t {
 Decoded=0, InvalidSpan=1, InvalidFormat=2, Unsupported=3,
 NotImplemented=6, BudgetExceeded=7, AllocationFailed=8
};
struct StaticKmfSurface {
 std::uint32_t materialOrdinal=0, surfaceFactorWord=0;
 std::vector<std::array<std::uint32_t,5>> extendedVertexWords{};
 std::array<std::uint32_t,16> triangleCounts{};
 std::array<std::vector<std::uint8_t>,16> triangleIndices{};
};
struct OwnedStaticKmfResource {
 std::uint32_t lodCount=0, scaleWord=0;
 std::array<std::uint32_t,3> positionWords{};
 std::vector<std::array<std::uint32_t,3>> geometryWords{};
 std::vector<StaticKmfSurface> surfaces{};
 // Opaque serialized CTRL DWORD pairs; not animation/bone/runtime policy.
 std::vector<std::array<std::uint32_t,2>> controlWordPairs{};
};
struct StaticKmfResourceResult {
 StaticKmfResourceStatus status=StaticKmfResourceStatus::NotImplemented;
 OwnedStaticKmfResource mesh{};
};
// KMSH17/static1/16LOD source projection, counted surfaces/shared geometry.
// MATL/MAT2 framing and ordinals only, not material names/registry/texture binding.
// CTRL opaque DWORD pairs preserved, not applied as runtime control behavior.
// Budget is logical projected payload bytes, NOT allocator/GPU/cache residency:
// 32 root bytes +12*geometry +8*controls +sum(76 +20*extended +all index bytes).
// Validate framing/count arithmetic/budget before allocation; allocation failure
// is reported within noexcept. All failures return fresh zero/empty mesh.
// Success owns all words/bytes, no source pointers. No pilot source-byte cap.
StaticKmfResourceResult decodeStaticKmfResource(const std::uint8_t*,std::size_t,
 std::size_t max_projected_bytes, bool allowUnlitNormals = false) noexcept;
}
