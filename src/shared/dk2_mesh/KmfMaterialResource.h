#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
namespace dk2::native_mesh {
enum class KmfMaterialResourceStatus : std::uint32_t {
 Decoded=0, InvalidSpan=1, InvalidFormat=2, Unsupported=3,
 InvalidMaterial=4, NotImplemented=6, BudgetExceeded=7, AllocationFailed=8
};
struct OwnedKmfMaterialRecord {
 std::uint32_t materialOrdinal{}, opaqueCallerWord{}, rawFlags{}, descriptorFlags{};
 std::array<std::uint32_t,2> floatWords{};
 std::string name, environmentName;
 std::vector<std::string> textureNames;
};
struct OwnedKmfMaterialResource {
 std::vector<OwnedKmfMaterialRecord> materials;
 std::size_t projectedBytes{};
};
struct KmfMaterialResourceResult {
 KmfMaterialResourceStatus status=KmfMaterialResourceStatus::NotImplemented;
 OwnedKmfMaterialResource resource{};
};
// General KMSH17 static or structurally validated ANIM-source domain.
// Full source framing/indices precede MATL publication; ANIM material admission
// does not evaluate every animation frame or select runtime actor state/time.
// Bank order is exact MATL ordinal. No retained source pointers/geometry copy.
// Material profile: NUL-terminated name/env may be empty; >=1 nonempty texture
// name, finite two float words, exact MAT2 tail. Counts/strings have no pilot cap.
// Caller word is copied opaque; descriptorFlags retain the legacy flag mapping.
// Logical budget:4+sum(36+nameBytes+environmentBytes+sum(4+textureNameBytes)).
// Lengths exclude NUL. NOT an aggregate allocator/capacity/CPU/GPU/RAM bound.
// All failures expose an empty bank with projectedBytes=0. May allocate only
// inside the guarded implementation; caller bytes must remain immutable in call.
KmfMaterialResourceResult decodeKmfMaterialResource(
 const std::uint8_t*,std::size_t,std::uint32_t,std::size_t,bool allowUnlitNormals = false) noexcept;
} // namespace dk2::native_mesh
