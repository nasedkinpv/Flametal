#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace dk2::native_mesh {
enum class KmfStatus : std::uint32_t {
    Decoded = 0, InvalidSpan = 1, InvalidFormat = 2,
    Unsupported = 3, NotImplemented = 6
};
// Bounded logical geometry projection; observed original corpus is the oracle.
// Supported profile: <=2048 bytes, KMSH v17/static type1, CTRL=0,
// one surface, 16 LODs, 1..32 geometry/extended vertices, <=16 triangles/LOD.
// Logical source geometry only: not full CPolyMeshResource initialization,
// texture binding, sampler factors, LOD selection, transforms, or terrain routing.
// Material ordinal is not an original registry index or bridge texture ID.
// Caller provides a genuine readable span for the duration of this call only.
// Success owns every published word; unused capacity and all failed values are zero.
struct OwnedStaticKmf {
    std::uint32_t geometryCount = 0;
    std::uint32_t extendedVertexCount = 0;
    std::uint32_t surfaceCount = 0;
    std::uint32_t lodCount = 0;
    std::uint32_t scaleWord = 0;
    std::array<std::uint32_t, 3> positionWords{};
    std::uint32_t materialOrdinal = 0;
    // Additional raw SPHD metadata word copied into static entry word0.
    // Not an interpreted sampler table, registry identity or LOD policy.
    std::uint32_t surfaceFactorWord = 0;
    std::array<std::array<std::uint32_t, 3>, 32> geometryWords{};
    // Geometry index, three normal bitwords, packed UV word: no FP reinterpretation.
    std::array<std::array<std::uint32_t, 5>, 32> extendedVertexWords{};
    std::array<std::uint32_t, 16> triangleCounts{};
    std::array<std::array<std::uint8_t, 48>, 16> triangleIndices{};
};
struct KmfResult {
    KmfStatus status = KmfStatus::NotImplemented;
    OwnedStaticKmf mesh{};
};
KmfResult decodeStaticKmf2048(const std::uint8_t*, std::size_t) noexcept;
} // namespace dk2::native_mesh
