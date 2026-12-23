#include "dk2_mesh/AnimatedKmfFrame.h"
#include "dk2_mesh/StaticKmfParser.h"
#include <array>
#include <cstdint>
#include <cstddef>
#include <limits>
#include <cstring>
#include <cmath>
#include <cfenv>
#include <cerrno>
#include <new>
#include <stdexcept>
#include <utility>
namespace dk2::native_mesh { namespace {
using Reader=detail::Reader;using Status=AnimatedKmfFrameStatus;
struct AnimView {
 Reader heads{nullptr,0,0},payloads{nullptr,0,0},controls{nullptr,0,0},itab{nullptr,0,0},geom{nullptr,0,0},vgeo{nullptr,0,0};
 std::uint32_t surfaces=0,frames=0,globalVertices=0,keyCount=0,selector=0,lods=0,scaleWord=0,quantWord=0,controlCount=0,materialCount=0;
 std::array<std::uint32_t,3> position{};std::size_t cost=32;bool costOverflow=false;
};
struct AnimSurface {detail::SurfaceHead header{};std::uint32_t material=0;Reader poly{nullptr,0,0},verts{nullptr,0,0};};
// Parser component MUST supply these exact nonallocating functions.
Status parseAnim(const std::uint8_t*,std::size_t,AnimView&) noexcept;
bool surfaceAt(const AnimView&,std::uint32_t,AnimSurface&) noexcept;
static void addM(std::size_t&c,std::size_t m,std::size_t n,bool&o){
 if(m&&n>(std::numeric_limits<std::size_t>::max()-c)/m){o=true;return;}c+=m*n;
}
static bool headN(const Reader&b,std::uint32_t n,detail::SurfaceHead&h)noexcept{
 Reader r=b;for(std::uint32_t i=0;i<=n;++i){auto s=r.chunk("SPHD");h=detail::readSurfaceHead(s);if(!s.done())return false;}return true;
}
static Status chkVP(Reader&p,const detail::SurfaceHead&h,std::uint32_t mc,std::uint32_t gv,std::uint32_t&mat)noexcept{
 mat=p.word();if(!p.good||mat>=mc)return Status::InvalidFormat;
 std::size_t t=0;for(std::size_t l=0;l<16;++l)t+=h.triangleCounts[l];
 auto po=p.chunk("POLY");if(!po.good||po.remaining()!=t*3)return Status::InvalidFormat;
 for(std::size_t j=0;j<t*3;++j)if(po.byte()>=h.extendedVertexCount)return Status::InvalidFormat;
 if(!po.done())return Status::InvalidFormat;
 auto ve=p.chunk("VERT");
 if(!ve.good||ve.remaining()!=static_cast<std::size_t>(h.extendedVertexCount)*18)return Status::InvalidFormat;
 for(std::uint32_t i=0;i<h.extendedVertexCount;++i){
  ve.word();auto nx=ve.word(),ny=ve.word(),nz=ve.word(),g=ve.shortWord();
  if(!ve.good)return Status::InvalidFormat;
  (void)nx;(void)ny;(void)nz;  // a non-finite normal is drawn with a stand-in (frame decode below); Spin.kmf, the
                              // Work Bench's, has some and the original draws it
  if(g>=gv)return Status::InvalidFormat;
 }
 return ve.done()?Status::Decoded:Status::InvalidFormat;
}
Status parseAnim(const std::uint8_t*d,std::size_t sz,AnimView&v)noexcept{
 auto a=reinterpret_cast<std::uintptr_t>(d);
 if(!d||!sz||sz>std::numeric_limits<std::uintptr_t>::max()-a)return Status::InvalidSpan;
 Reader r{d,0,sz};
 if(sz<12)return Status::InvalidFormat;
 const auto magic=r.word(),extent=r.word(),version=r.word();
 if(!r.good||magic!=detail::tag("KMSH")||extent!=sz)return Status::InvalidFormat;
 if(version!=17)return Status::Unsupported;
 auto hd=r.chunk("HEAD");const auto kind=hd.word(),one=hd.word();if(!hd.done())return Status::InvalidFormat;if(kind!=2||one!=1)return Status::Unsupported;
 auto mt=r.chunk("MATL");v.materialCount=mt.word();
 if(!mt.good||!v.materialCount||v.materialCount>mt.remaining()/8)return Status::InvalidFormat;
 for(std::uint32_t i=0;i<v.materialCount;++i)if(!mt.chunk("MAT2").good)return Status::InvalidFormat;
 if(!mt.done())return Status::InvalidFormat;
 auto an=r.chunk("ANIM");if(!an.good)return Status::InvalidFormat;
 auto ih=an.chunk("HEAD");if(!ih.string())return Status::InvalidFormat;
 v.surfaces=ih.word();v.frames=ih.word();v.globalVertices=ih.word();
 v.keyCount=ih.word();v.selector=ih.word();for(auto&w:v.position)w=ih.word();
 v.scaleWord=ih.word();v.quantWord=ih.word();v.lods=ih.word();
 if(!ih.done())return Status::InvalidFormat;
 if(!v.surfaces||v.frames<2||!v.globalVertices||!v.keyCount)return Status::InvalidFormat;
 if(v.lods!=16)return Status::Unsupported;
 for(auto w:v.position)if(!detail::finite(w))return Status::InvalidFormat;
 if(!detail::finite(v.scaleWord)||!detail::finite(v.quantWord))return Status::InvalidFormat;
 if(an.remaining()>=8){Reader pk=an;
  if(pk.word()==detail::tag("CTRL")){auto ct=an.chunk("CTRL");v.controlCount=ct.word();
   if(!ct.good)return Status::InvalidFormat;
   std::size_t cl=static_cast<std::size_t>(v.controlCount)*8;
   if(v.controlCount>ct.remaining()/8 || ct.remaining()!=cl)return Status::InvalidFormat;
   v.controls=ct;v.controls.end=ct.at+cl;
   for(std::size_t i=0;i<cl;++i)ct.byte();
   if(!ct.done())return Status::InvalidFormat;
  }}
 auto sp=an.chunk("SPRS");if(!sp.good)return Status::InvalidFormat;
 if(v.surfaces>sp.remaining()/80)return Status::InvalidFormat;
 v.heads=sp;
 for(std::uint32_t i=0;i<v.surfaces;++i){
  auto sh=sp.chunk("SPHD");auto h=detail::readSurfaceHead(sh);
  if(!sh.done()||!h.extendedVertexCount)return Status::InvalidFormat;
  std::size_t t=0;for(std::size_t l=0;l<16;++l)t+=h.triangleCounts[l];
  addM(v.cost,20,h.extendedVertexCount,v.costOverflow);addM(v.cost,3,t,v.costOverflow);
 }
 v.heads.end=sp.at;v.payloads=sp;
 for(std::uint32_t i=0;i<v.surfaces;++i){
  detail::SurfaceHead h{};if(!headN(v.heads,i,h))return Status::InvalidFormat;
  auto pl=sp.chunk("SPRS");if(!pl.good)return Status::InvalidFormat;
  std::uint32_t mat=0;auto st=chkVP(pl,h,v.materialCount,v.globalVertices,mat);
  if(st!=Status::Decoded)return st;
  if(!pl.done())return Status::InvalidFormat;
 }
 v.payloads.end=sp.at;
 auto it=sp.chunk("ITAB");if(!it.good)return Status::InvalidFormat;
 // A table per 128-frame block that holds a frame: (frames-1)/128+1 (tro-Entrance's 128 frames have
 // one; frames/128+1 refused it). OpenKeeper reads the same count.
 std::size_t nG=(static_cast<std::size_t>(v.frames)-1)/128+1;
 std::size_t itN=nG*static_cast<std::size_t>(v.globalVertices);
 if(itN>std::numeric_limits<std::size_t>::max()/4)return Status::InvalidFormat;
 if(it.remaining()!=itN*4)return Status::InvalidFormat;
 v.itab=it;v.itab.end=it.at+itN*4;
 for(std::size_t j=0;j<itN;++j){auto k=it.word();
  if(!it.good||k>=v.keyCount)return Status::InvalidFormat;}
 if(!it.done())return Status::InvalidFormat;
 auto gm=sp.chunk("GEOM");if(!gm.good)return Status::InvalidFormat;
 std::size_t gN=static_cast<std::size_t>(v.keyCount)*5;
 if(gm.remaining()!=gN)return Status::InvalidFormat;
 v.geom=gm;v.geom.end=gm.at+gN;for(std::size_t j=0;j<gN;++j)gm.byte();if(!gm.good)return Status::InvalidFormat;
 auto vg=sp.chunk("VGEO");if(!vg.good)return Status::InvalidFormat;
 std::size_t vN=static_cast<std::size_t>(v.frames)*static_cast<std::size_t>(v.globalVertices);
 if(vg.remaining()!=vN)return Status::InvalidFormat;
 v.vgeo=vg;v.vgeo.end=vg.at+vN;for(std::size_t j=0;j<vN;++j)vg.byte();if(!vg.good)return Status::InvalidFormat;
 if(!sp.done()||!an.done()||!r.done())return Status::InvalidFormat;
 addM(v.cost,12,v.globalVertices,v.costOverflow);addM(v.cost,8,v.controlCount,v.costOverflow);
 addM(v.cost,76,v.surfaces,v.costOverflow);
 return Status::Decoded;
}
bool surfaceAt(const AnimView&v,std::uint32_t ord,AnimSurface&out)noexcept{
 if(ord>=v.surfaces)return false;
 Reader hr=v.heads;
 for(std::uint32_t i=0;i<=ord;++i){auto s=hr.chunk("SPHD");out.header=detail::readSurfaceHead(s);if(!s.done())return false;}
 Reader pr=v.payloads;
 for(std::uint32_t i=0;i<=ord;++i){
  auto pl=pr.chunk("SPRS");if(!pl.good)return false;
  out.material=pl.word();if(!pl.good)return false;
  out.poly=pl.chunk("POLY");if(!out.poly.good)return false;
  out.verts=pl.chunk("VERT");if(!out.verts.good)return false;
  if(!pl.done())return false;
  if(i==ord)return true;
 }
 return false;
}
// END PARSER
struct FenvGuard {int savedErrno;std::fenv_t saved{};bool captured=false,ok=false;
 FenvGuard() noexcept:savedErrno(errno){captured=std::fegetenv(&saved)==0;if(captured){std::fenv_t temporary{};ok=std::feholdexcept(&temporary)==0&&std::fesetround(FE_TONEAREST)==0;}}
 ~FenvGuard() noexcept{if(captured)std::fesetenv(&saved);errno=savedErrno;}
};
static float bF(std::uint32_t b)noexcept{float f;std::memcpy(&f,&b,4);return f;}
static std::uint32_t fB(float f)noexcept{std::uint32_t b;std::memcpy(&b,&f,4);return b;}
static float F32(double d)noexcept{return static_cast<float>(d);}
static Status evalVtx(const AnimView&v,std::uint32_t fi,float frame,std::uint32_t g,std::array<std::uint32_t,3>&out)noexcept{
 const std::size_t block=static_cast<std::size_t>(fi>>7),gv=v.globalVertices;
 if(block>std::numeric_limits<std::size_t>::max()/gv)return Status::InvalidFormat;
 const std::size_t idx=block*gv+g;
 Reader ir=v.itab;if(idx>=ir.remaining()/4)return Status::InvalidFormat;ir.at+=idx*4;const auto base=ir.word();
 if(static_cast<std::size_t>(g)>std::numeric_limits<std::size_t>::max()/v.frames)return Status::InvalidFormat;
 const std::size_t lookup=static_cast<std::size_t>(g)*v.frames+fi;Reader vg=v.vgeo;if(lookup>=vg.remaining())return Status::InvalidFormat;vg.at+=lookup;const auto offset=vg.byte();
 if(static_cast<std::size_t>(base)>std::numeric_limits<std::size_t>::max()-offset)return Status::InvalidFormat;
 const std::size_t k=static_cast<std::size_t>(base)+offset;if(k>=v.keyCount||v.keyCount-k<2)return Status::InvalidFormat;
 Reader gr=v.geom;if(k>=gr.remaining()/5 || gr.remaining()/5-k<2)return Status::InvalidFormat;gr.at+=k*5;
 const auto pk0=gr.word();const auto t0=gr.byte();const auto pk1=gr.word();const auto t1=gr.byte();if(!ir.good||!vg.good||!gr.good||t1<=t0)return Status::InvalidFormat;
 float q=bF(v.quantWord);
 float sx=F32((double)q*(double)bF(0x31004020u));
 float sy=F32((double)q*(double)bF(0x36004020u));
 float sz=F32((double)q*(double)bF(0x3b004020u));
 float p0x=F32((double)((std::int32_t)(pk0&0x3ff00000u)-0x20000000)*(double)sx);
 float p0y=F32((double)((std::int32_t)(pk0&0xffc00u)-0x80000)*(double)sy);
 float p0z=F32((double)((std::int32_t)(pk0&0x3ffu)-512)*(double)sz);
 float p1x=F32((double)((std::int32_t)(pk1&0x3ff00000u)-0x20000000)*(double)sx);
 float p1y=F32((double)((std::int32_t)(pk1&0xffc00u)-0x80000)*(double)sy);
 float p1z=F32((double)((std::int32_t)(pk1&0x3ffu)-512)*(double)sz);
 std::uint32_t bt=(fi>>7)*128+t0;
 float recip=F32(1.0/(double)(t1-t0));
 const double alpha=double(recip)*(double(frame)-double(bt));
 float rx=F32(((double)p1x-(double)p0x)*(double)alpha+(double)p0x);
 float ry=F32(((double)p1y-(double)p0y)*(double)alpha+(double)p0y);
 float rz=F32(((double)p1z-(double)p0z)*(double)alpha+(double)p0z);
 if(!std::isfinite(sx)||!std::isfinite(sy)||!std::isfinite(sz)||!std::isfinite(p0x)||!std::isfinite(p0y)||!std::isfinite(p0z)||!std::isfinite(p1x)||!std::isfinite(p1y)||!std::isfinite(p1z)||!std::isfinite(alpha)||!std::isfinite(rx)||!std::isfinite(ry)||!std::isfinite(rz))return Status::Unsupported;
 out={fB(rx),fB(ry),fB(rz)};return Status::Decoded;
}
} // anonymous namespace
extern "C" void dk2NativeDecodeAnimatedKmfFrame(const std::uint8_t*data,std::size_t sz,
 std::uint32_t frameWord,std::size_t maxProj,AnimatedKmfFrameResult&out)noexcept{
 FenvGuard g;
 auto fail=[&](Status st)noexcept{out=AnimatedKmfFrameResult{};out.status=st;};
 if(!g.ok){fail(Status::Unsupported);return;}
 AnimView v{};auto st=parseAnim(data,sz,v);
 if(st!=Status::Decoded){fail(st);return;}
 float fr=bF(frameWord);
 if(!std::isfinite(fr)||static_cast<double>(fr)<0.0||
  static_cast<double>(fr)>=static_cast<double>(v.frames)-1.0){
  fail(Status::Unsupported);return;}
 std::uint32_t fi=static_cast<std::uint32_t>(fr);
 for(std::uint32_t gi=0;gi<v.globalVertices;++gi){
  std::array<std::uint32_t,3> tmp{};auto ps=evalVtx(v,fi,fr,gi,tmp);
  if(ps!=Status::Decoded){fail(ps);return;}}
 if(v.costOverflow||v.cost>maxProj){fail(Status::BudgetExceeded);return;}
 try{
  AnimatedKmfFrameResult c{};
  c.sourceFrameCount=v.frames;c.selectedFrameIndex=fi;c.frameWord=frameWord;
  auto&m=c.mesh;m.lodCount=v.lods;m.scaleWord=v.scaleWord;m.positionWords=v.position;
  m.geometryWords.resize(v.globalVertices);
  m.controlWordPairs.resize(v.controlCount);
  for(std::uint32_t ci=0;ci<v.controlCount;++ci){
   Reader cr=v.controls;cr.at+=std::size_t(ci)*8;
   m.controlWordPairs[ci]={cr.word(),cr.word()};
   if(!cr.good){fail(Status::InvalidFormat);return;}}
  m.surfaces.resize(v.surfaces);
  for(std::uint32_t si=0;si<v.surfaces;++si){
   AnimSurface as{};if(!surfaceAt(v,si,as)){fail(Status::InvalidFormat);return;}
   auto&sv=m.surfaces[si];sv.materialOrdinal=as.material;sv.surfaceFactorWord=as.header.surfaceFactorWord;
   for(std::uint32_t l=0;l<16;++l){
    sv.triangleCounts[l]=as.header.triangleCounts[l];
    std::size_t n=std::size_t(as.header.triangleCounts[l])*3;
    sv.triangleIndices[l].resize(n);
    for(std::size_t j=0;j<n;++j){
     sv.triangleIndices[l][j]=as.poly.byte();
     if(!as.poly.good){fail(Status::InvalidFormat);return;}}}
   if(!as.poly.done()){fail(Status::InvalidFormat);return;}
   Reader vr=as.verts;
   sv.extendedVertexWords.resize(as.header.extendedVertexCount);
   for(std::uint32_t ei=0;ei<as.header.extendedVertexCount;++ei){
    auto uv=vr.word(),nx=vr.word(),ny=vr.word(),nz=vr.word(),gid=vr.shortWord();
    if(!vr.good){fail(Status::InvalidFormat);return;}
    if(!detail::finite(nx)||!detail::finite(ny)||!detail::finite(nz)){nx=0;ny=0;nz=0x3F800000u;}  // up, (0, 0, 1)
    sv.extendedVertexWords[ei]={gid,nx,ny,nz,uv};}
   if(!vr.done()){fail(Status::InvalidFormat);return;}}
  for(std::uint32_t gi=0;gi<v.globalVertices;++gi){
   std::array<std::uint32_t,3> gw{};auto ss=evalVtx(v,fi,fr,gi,gw);
   if(ss!=Status::Decoded){fail(ss);return;}
   m.geometryWords[gi]=gw;}
  c.status=Status::Decoded;out=std::move(c);
 }catch(const std::bad_alloc&){fail(Status::AllocationFailed);}
  catch(const std::length_error&){fail(Status::AllocationFailed);}
}
// END ENTRY

namespace detail {
AnimatedKmfFrameStatus validateAnimatedKmfSourceStructure(const std::uint8_t* data, std::size_t size) noexcept {
    AnimView view{};
    return parseAnim(data, size, view);
}
} // namespace detail

} // dk2::native_mesh
