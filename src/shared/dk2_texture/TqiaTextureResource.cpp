#include "dk2_texture/TqiaTextureResource.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <utility>
#include <vector>
#include "TqiaAcCoefficients.h"
#include "TqiaColorOpaque.h"
#include "TqiaDcPredictor.h"
#include "TqiaIdct8.h"
namespace dk2::native_texture {
namespace {
constexpr std::size_t kTile = 8u;
constexpr std::array<std::uint32_t,64> kAcQuant = {{
  65536,47248,50160,55736,65536,83408,121096,237536,
  47248,34064,36160,40184,47248,60136,87304,171256,
  50160,36160,38392,42656,50160,63840,92680,181800,
  55736,40184,42656,47400,55736,70936,102984,202008,
  65536,47248,50160,55736,65536,83408,121096,237536,
  83408,60136,63840,70936,83408,106160,154128,302328,
  121096,87304,92680,102984,121096,154128,223752,438912,
  237536,171256,181800,202008,237536,302328,438912,860952}};
constexpr auto buildAlphaLut() noexcept {
  std::array<std::uint32_t,1024> t{};
  for(std::size_t i=0;i<1024;++i)
    t[i]=static_cast<std::uint32_t>(i<384?0u:i<640u?(i-384u):255u);
  return t;
}
constexpr std::array<std::uint32_t,1024> kAlphaLut = buildAlphaLut();
constexpr std::size_t bitByte(std::uint32_t b) noexcept {
  return static_cast<std::size_t>(b/32u)*4u+(3u-(b%32u)/8u);
}
bool peekBit(const std::uint8_t* s,std::size_t n,std::uint32_t b,
             std::uint32_t* v) noexcept {
  const std::size_t y=bitByte(b);
  if(y>=n) return false;
  *v=(static_cast<std::uint32_t>(s[y])>>(7u-(b%8u)))&1u;
  return true;
}
std::int64_t sar16(std::uint32_t w) noexcept {
  std::int32_t s; std::memcpy(&s,&w,4);
  return s>=0? s/65536 : ((std::int64_t)s-65535)/65536;
}
} // namespace
TqiaResourceResult decodeTqiaArgb32(
    const std::uint8_t* p,std::size_t n,std::size_t budget) noexcept {
  TqiaResourceResult r{};
  if(!p||n<8u) return {TqiaResourceStatus::InvalidSpan,{}};
  const auto base=reinterpret_cast<std::uintptr_t>(p);
  if(n>std::numeric_limits<std::uintptr_t>::max()-base)
    return {TqiaResourceStatus::InvalidSpan,{}};
  std::uint32_t w=0,h=0;
  w = (std::uint32_t)p[0] | ((std::uint32_t)p[1] << 8); h = (std::uint32_t)p[2] | ((std::uint32_t)p[3] << 8);
  if(!w||!h||(w&7u)||(h&7u))
    return {TqiaResourceStatus::UnsupportedProfile,{}};
  if((p[4]&0x11u)!=0x11u)
    return {TqiaResourceStatus::UnsupportedProfile,{}};
  const bool alpha=(p[4]&0x80u)!=0u;
  const std::uint32_t planeCount=alpha?4u:3u;
  if(w>std::numeric_limits<std::uint32_t>::max()/4u)
    return {TqiaResourceStatus::BudgetExceeded,{}};
  const std::size_t stride=static_cast<std::size_t>(w)*4u;
  if(h>std::numeric_limits<std::size_t>::max()/stride)
    return {TqiaResourceStatus::BudgetExceeded,{}};
  const std::size_t pixelBytes=h*stride;
  if(pixelBytes>budget) return {TqiaResourceStatus::BudgetExceeded,{}};
  const std::size_t streamBytes=n-8u;
  if(streamBytes>std::numeric_limits<std::uint32_t>::max()/8u)
    return {TqiaResourceStatus::UnsupportedProfile,{}};
  try {
    std::vector<std::uint8_t> staging(pixelBytes);
    std::array<std::uint32_t,4> pred{{0u,0u,0u,0u}};
    std::uint32_t cursor=0u;
    const std::uint8_t* stream=p+8u;
    const std::uint32_t tilesX=w/kTile,tilesY=h/kTile;
    for(std::uint32_t ty=0;ty<tilesY;++ty)
      for(std::uint32_t tx=0;tx<tilesX;++tx) {
        std::array<std::array<std::uint32_t,64>,4> planesArr{};
        for(std::uint32_t pl=0;pl<planeCount;++pl){
          auto dc=detail::decodeDcPredictor(
              stream,streamBytes,cursor,pred[pl]);
          if(dc.status!=detail::DcDecodeStatus::Decoded)
            return {TqiaResourceStatus::InvalidSpan,{}};
          cursor=dc.next_bit; pred[pl]=dc.dc_word;
          std::uint32_t hi=0,lo=0;
          if(!peekBit(stream,streamBytes,cursor,&hi)||
             !peekBit(stream,streamBytes,cursor+1u,&lo))
            return {TqiaResourceStatus::InvalidSpan,{}};
          if(hi*2u+lo==2u){
            cursor+=2u;
            planesArr[pl].fill(static_cast<std::uint32_t>(dc.dc_word<<16));
          } else {
            auto ac=detail::decodeAcCoefficients(
                stream,streamBytes,cursor,dc.dc_word,kAcQuant,planesArr[pl]);
            if(ac.status==detail::AcDecodeStatus::InvalidInput)
              return {TqiaResourceStatus::InvalidSpan,{}};
            if(ac.status!=detail::AcDecodeStatus::Decoded)
              return {TqiaResourceStatus::UnsupportedProfile,{}};
            cursor=ac.next_bit;
            if(!detail::inverseDctBlock8x8(planesArr[pl],planesArr[pl]))
              return {TqiaResourceStatus::UnsupportedProfile,{}};
          }
        }
        detail::ColorPlanes8x8 op;
        for(int i=0;i<3;++i) op[i]=planesArr[i];
        std::array<std::uint32_t,64> colors{};
        if(detail::convertOpaqueBgra8x8(op,colors)!=
           detail::OpaqueColorStatus::Converted)
          return {TqiaResourceStatus::UnsupportedProfile,{}};
        for(std::uint32_t py=0;py<kTile;++py){
          const std::size_t row=static_cast<std::size_t>(ty)*kTile+py;
          const std::size_t rb=row*stride+static_cast<std::size_t>(tx)*32u;
          for(std::uint32_t px=0;px<kTile;++px){
            const std::uint32_t c=colors[py*kTile+px];
            std::uint32_t a=255u;
            if(alpha){
              const std::int64_t ai=sar16(planesArr[3][py*kTile+px]);
              if(ai<-384||ai>639)
                return {TqiaResourceStatus::UnsupportedProfile,{}};
              a=kAlphaLut[static_cast<std::size_t>(ai+384)]&0xFFu;
            }
            const std::size_t off=rb+px*4u;
            staging[off]=static_cast<std::uint8_t>(c);
            staging[off+1]=static_cast<std::uint8_t>(c>>8);
            staging[off+2]=static_cast<std::uint8_t>(c>>16);
            staging[off+3]=static_cast<std::uint8_t>(a);
          }
        }
      }
    r.status=TqiaResourceStatus::Decoded;
    r.resource.width=w; r.resource.height=h;
    r.resource.rowStrideBytes=stride;
    r.resource.pixels=std::move(staging);
    return r;
  } catch(const std::bad_alloc&) {
    return {TqiaResourceStatus::AllocationFailure,{}};
  } catch(...) {
    return {TqiaResourceStatus::AllocationFailure,{}};
  }
}
} // namespace dk2::native_texture
// END ENTRY
