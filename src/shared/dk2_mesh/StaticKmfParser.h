#pragma once
#include "KmfStatic2048.h"
#include <array>
#include <cstdint>
#include <cstddef>
#include <limits>
namespace dk2::native_mesh::detail {
constexpr std::uint32_t tag(const char* s) noexcept {
    return std::uint32_t(static_cast<unsigned char>(s[0])) |
        (std::uint32_t(static_cast<unsigned char>(s[1])) << 8) |
        (std::uint32_t(static_cast<unsigned char>(s[2])) << 16) |
        (std::uint32_t(static_cast<unsigned char>(s[3])) << 24);
}
struct Reader {
    const std::uint8_t* data;
    std::size_t at, end;
    bool good = true;
    std::size_t remaining() const noexcept { return good && at <= end ? end - at : 0; }
    bool done() const noexcept { return good && at == end; }
    std::uint8_t byte() noexcept {
        if (!remaining()) { good = false; return 0; }
        return data[at++];
    }
    std::uint32_t word() noexcept {
        if (remaining() < 4) { good = false; return 0; }
        std::uint32_t v = 0;
        for (unsigned i = 0; i < 4; ++i) v |= std::uint32_t(byte()) << (8 * i);
        return v;
    }
    std::uint32_t shortWord() noexcept {
        const auto lo = byte(); const auto hi = byte();
        return std::uint32_t(lo) | (std::uint32_t(hi) << 8);
    }
    Reader chunk(const char* name) noexcept {
        const auto begin = at;
        const auto kind = word(); const auto size = word();
        if (!good || kind != tag(name) || size < 8 || size > end - begin) {
            good = false; return {data, end, end, false};
        }
        at = begin + size;
        return {data, begin + 8, at, true};
    }
    bool string() noexcept {
        while (remaining()) if (byte() == 0) return true;
        good = false; return false;
    }
};
inline bool finite(std::uint32_t bits) noexcept { return (bits & 0x7f800000u) != 0x7f800000u; }


struct MeshHead {
 std::uint32_t surfaceCount{},geometryCount{},lodCount{},scaleWord{};
 std::array<std::uint32_t,3> positionWords{};
};
struct SurfaceHead {
 std::array<std::uint32_t,16> triangleCounts{};
 std::uint32_t extendedVertexCount{},surfaceFactorWord{};
};
inline SurfaceHead readSurfaceHead(Reader& r) {
 SurfaceHead h{};
 for(auto& count:h.triangleCounts) count=r.word();
 h.extendedVertexCount=r.word();h.surfaceFactorWord=r.word();return h;
}
// Optional material-record observation; legacy sinks keep their opaque domain.
template<class Sink>
auto observeMaterialRecord(Sink& sink,std::uint32_t i,const Reader& record,int)
 -> decltype(sink.materialRecord(i,record)) { return sink.materialRecord(i,record); }
template<class Sink>
KmfStatus observeMaterialRecord(Sink&,std::uint32_t,const Reader&,long) {
 return KmfStatus::Decoded;
}
template<class Sink>
KmfStatus parseStaticKmf(const std::uint8_t* data,std::size_t size,
                       std::size_t sourceLimit,Sink& sink,bool allowUnlitNormals = false) {
 const auto address=reinterpret_cast<std::uintptr_t>(data);
 if(!data || !size || size>sourceLimit ||
    size>std::numeric_limits<std::uintptr_t>::max()-address)
  return KmfStatus::InvalidSpan;
 Reader root{data,0,size};
 const auto magic=root.word(),extent=root.word(),version=root.word();
 if(!root.good || magic!=tag("KMSH") || extent!=size) return KmfStatus::InvalidFormat;
 if(version!=17) return KmfStatus::Unsupported;
 auto header=root.chunk("HEAD");const auto kind=header.word();(void)header.word();
 if(!header.done()) return KmfStatus::InvalidFormat;
 if(kind!=1) return KmfStatus::Unsupported;
 auto materials=root.chunk("MATL");const auto materialCount=materials.word();
 if(!materials.good || !materialCount || materialCount>materials.remaining()/8)
  return KmfStatus::InvalidFormat;
 for(std::uint32_t i=0;i<materialCount;++i) {
  const auto record=materials.chunk("MAT2");
  if(!record.good) return KmfStatus::InvalidFormat;
  const auto materialStatus=observeMaterialRecord(sink,i,record,0);
  if(materialStatus!=KmfStatus::Decoded) return materialStatus;
 }
 if(!materials.done()) return KmfStatus::InvalidFormat;
 auto mesh=root.chunk("MESH");auto mh=mesh.chunk("HEAD");
 if(!mh.string()) return KmfStatus::InvalidFormat;
 MeshHead h{};h.surfaceCount=mh.word();h.geometryCount=mh.word();
 for(auto& v:h.positionWords) v=mh.word();
 h.scaleWord=mh.word();h.lodCount=mh.word();
 if(!mh.done()) return KmfStatus::InvalidFormat;
 const auto rootStatus=sink.root(h);
 if(rootStatus!=KmfStatus::Decoded) return rootStatus;
 if(!h.surfaceCount || !h.geometryCount || h.lodCount!=16) return KmfStatus::Unsupported;
 if(!finite(h.scaleWord)) return KmfStatus::InvalidFormat;
 for(auto v:h.positionWords) if(!finite(v)) return KmfStatus::InvalidFormat;
 auto controls=mesh.chunk("CTRL");const auto controlCount=controls.word();
 if(!controls.good) return KmfStatus::InvalidFormat;
 const auto controlStatus=sink.controls(controlCount);
 if(controlStatus!=KmfStatus::Decoded) return controlStatus;
 if(controlCount>controls.remaining()/8) return KmfStatus::InvalidFormat;
 for(std::uint32_t i=0;i<controlCount;++i) {
  const std::array<std::uint32_t,2> pair{controls.word(),controls.word()};
  if(!controls.good) return KmfStatus::InvalidFormat;
  sink.control(i,pair);
 }
 if(!controls.done()) return KmfStatus::InvalidFormat;
 auto surfaces=mesh.chunk("SPRS");Reader headers=surfaces;
 if(h.surfaceCount>surfaces.remaining()/80) return KmfStatus::InvalidFormat;
 for(std::uint32_t i=0;i<h.surfaceCount;++i) {
  auto sh=surfaces.chunk("SPHD");const auto s=readSurfaceHead(sh);
  if(!sh.done()) return KmfStatus::InvalidFormat;
  const auto surfaceStatus=sink.surface(i,s);
  if(surfaceStatus!=KmfStatus::Decoded) return surfaceStatus;
 }
 for(std::uint32_t i=0;i<h.surfaceCount;++i) {
  auto sh=headers.chunk("SPHD");const auto s=readSurfaceHead(sh);
  if(!sh.done()) return KmfStatus::InvalidFormat;
  auto payload=surfaces.chunk("SPRS");const auto ordinal=payload.word();
  if(!payload.good || ordinal>=materialCount) return KmfStatus::InvalidFormat;
  sink.material(i,ordinal);
  for(std::size_t lod=0;lod<16;++lod) {
   const auto count=s.triangleCounts[lod];
   if(count>payload.remaining()/3) return KmfStatus::InvalidFormat;
   const std::size_t n=static_cast<std::size_t>(count)*3;
   for(std::size_t j=0;j<n;++j) {
    const auto index=payload.byte();
    if(!payload.good || index>=s.extendedVertexCount) return KmfStatus::InvalidFormat;
    sink.index(i,lod,j,index);
   }
  }
  if(s.extendedVertexCount>payload.remaining()/18) return KmfStatus::InvalidFormat;
  for(std::uint32_t j=0;j<s.extendedVertexCount;++j) {
   std::array<std::uint32_t,5> row{};
   row[0]=payload.shortWord();row[4]=payload.word();
   for(std::size_t k=1;k<4;++k) row[k]=payload.word();
   if(!payload.good || row[0]>=h.geometryCount) return KmfStatus::InvalidFormat;
   // Tablet.kmf marks unused unlit normals with a canonical NaN triplet.
   if(allowUnlitNormals && row[1]==0x7fc00000u && row[2]==row[1] && row[3]==row[1])
    row[1]=row[2]=row[3]=0;
   for(std::size_t k=1;k<4;++k) if(!finite(row[k])) return KmfStatus::InvalidFormat;
   sink.vertex(i,j,row);
  }
  if(!payload.done()) return KmfStatus::InvalidFormat;
 }
 if(!surfaces.done()) return KmfStatus::InvalidFormat;
 auto geometry=mesh.chunk("GEOM");
 if(h.geometryCount>geometry.remaining()/12) return KmfStatus::InvalidFormat;
 for(std::uint32_t i=0;i<h.geometryCount;++i) {
  std::array<std::uint32_t,3> row{};
  for(auto& v:row) {
   v=geometry.word();if(!geometry.good || !finite(v)) return KmfStatus::InvalidFormat;
  }
  sink.geometry(i,row);
 }
 if(!geometry.done() || !mesh.done() || !root.done()) return KmfStatus::InvalidFormat;
 return KmfStatus::Decoded;
}
} // namespace dk2::native_mesh::detail
