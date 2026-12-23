#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
namespace dk2::native_texture {
enum class TqiaResourceStatus : std::uint32_t { Decoded=0, InvalidSpan=1, UnsupportedProfile=2, BudgetExceeded=3, AllocationFailure=4, NotImplemented=5 };
struct OwnedTqiaTexture { std::uint32_t width=0,height=0; std::size_t rowStrideBytes=0; std::vector<std::uint8_t> pixels{}; };
struct TqiaResourceResult { TqiaResourceStatus status=TqiaResourceStatus::NotImplemented; OwnedTqiaTexture resource{}; };
// Owned tightly packed LE BGRA32, positive LE16 dimensions divisible by8.
// Source profile bits0/4 set; bit7 enables straight alpha, not premultiplied RGB.
// Alpha SAR16 indices outside the source palette domain[-384,639] refuse.
// maxPixelBytes bounds width*height*4 only, not total RAM/CPU/allocator capacity.
// Invalid span/profile/bitstream/budget/allocation returns zero metadata/empty pixels.
// Immutable readable caller span consumed synchronously; numeric range is not OS readability.
// No retained input, file IO, world/registry or renderer. Legacy fixed16 API unchanged.
TqiaResourceResult decodeTqiaArgb32(const std::uint8_t*,std::size_t,std::size_t) noexcept;
}
