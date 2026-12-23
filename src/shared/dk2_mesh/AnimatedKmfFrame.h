#pragma once
#include "dk2_mesh/StaticKmfResource.h"
namespace dk2::native_mesh {
enum class AnimatedKmfFrameStatus:std::uint32_t {Decoded=0,InvalidSpan=1,InvalidFormat=2,Unsupported=3,NotImplemented=6,BudgetExceeded=7,AllocationFailed=8};
struct AnimatedKmfFrameResult {
 AnimatedKmfFrameStatus status=AnimatedKmfFrameStatus::NotImplemented;
 std::uint32_t sourceFrameCount=0,selectedFrameIndex=0,frameWord=0;
 OwnedStaticKmfResource mesh{};
};
// Synchronous immutable borrowed source, explicit binary32 model frame time;
// owned evaluated model-space geometry uses the existing static-resource DTO.
// This is NOT runtime creature resource selection, game time, original physical
// x87 all-domain equivalence, scene adoption, a second cache or a renderer.
extern "C" void dk2NativeDecodeAnimatedKmfFrame(const std::uint8_t*,std::size_t,
 std::uint32_t frameWord,std::size_t maxProjectedBytes,AnimatedKmfFrameResult&) noexcept;
}
