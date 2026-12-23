#pragma once
#include "KmfStatic2048.h"
namespace dk2::native_mesh {
// Additive object-source projection; legacy API/layout and cap16 unchanged.
// <=2048B KMSHv17/static1; one surface,16LODs,CTRL0. Capacity256 for
// source geometry/extended records safely covers any such input span;
// source per-LOD count admitted <=255 (original surface count-byte profile).
// No actor/placement/LOD-choice/material-registry/render policy. Full validation
// before publication; returned value owns all words; unused/failure fields zero.
struct OwnedObjectKmf {
 std::uint32_t geometryCount=0, extendedVertexCount=0, surfaceCount=0, lodCount=0;
 std::uint32_t scaleWord=0;
 std::array<std::uint32_t,3> positionWords{};
 std::uint32_t materialOrdinal=0, surfaceFactorWord=0;
 std::array<std::array<std::uint32_t,3>,256> geometryWords{};
 std::array<std::array<std::uint32_t,5>,256> extendedVertexWords{};
 std::array<std::uint32_t,16> triangleCounts{};
 std::array<std::array<std::uint8_t,765>,16> triangleIndices{};
};
struct ObjectKmfResult {
 KmfStatus status=KmfStatus::NotImplemented;
 OwnedObjectKmf mesh{};
};
ObjectKmfResult decodeObjectKmf2048(const std::uint8_t*,std::size_t) noexcept;
}
