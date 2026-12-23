// The frame's command format (DK2M*): what the game composes each frame and
// the host core draws - clear, camera, textures, meshes, interface - and the
// input state that goes back. It began as the wire format between the patched
// original executable and a Metal host; the file-header and scene-register
// parts are that history and are unused by the native game.
#ifndef DK2_METAL_BRIDGE_PROTOCOL_H
#define DK2_METAL_BRIDGE_PROTOCOL_H

#include <stdint.h>

#define DK2M_MAGIC 0x4D324B44u
// v18 (2026-07-24): DK2MSceneRegisterCommand grew the Part A position-arena
// reference (arena_slot / arena_byte_offset / arena_vertex_count). Purely
// additive at the END of the struct, but the host's SCENE_REGISTER reader uses
// an EXACT size check, so guest and host must ship in lockstep -- hence the
// version bump.
// v17 (2026-07-24): DK2MSceneRegisterCommand grew DK2MSceneDrawParams (the
// per-draw material/texture/light inputs the host needs to reconstruct a
// DRAW_MESH_DEFORMED-equivalent draw).
// v19 (2026-07-24): DK2MSceneRegisterCommand's spare `arena_reserved` dword
// becomes `object_kind` (DK2M_SCENE_OBJECT_*), so the host can tell an ANIMATED
// registration (CEngineAnimMesh, model-space arena positions + a real world
// transform) from a STATIC one (world-space positions, identity world). The
// struct SIZE is unchanged (208) -- this is a repurposed reserved field, not a
// wire growth -- but the version IS bumped on purpose: a new guest paired with
// an old host would otherwise have its animated objects silently swept into the
// static cutover's covered set, which is exactly the failure this field exists
// to prevent. The bump makes that pairing refuse to connect instead.
// v20 (2026-07-24): DK2MSceneRegisterCommand grew `instance_key` -- a guest-
// computed, cross-frame-STABLE per-instance identity for the object being
// registered (see the field's own comment for how it is derived and why the
// obvious candidates do not work). Additive at the end of the struct, so the
// size grows 208 -> 216 and the host's exact-size reader forces lockstep --
// hence the bump. instance_key == 0 means "the guest did not compute one"
// (flag off, or an emitter that has no stable identity yet); every consumer
// must treat 0 as "no identity", never as a key.
// v21 (2026-07-24): DK2MDrawMeshDeformedCommand grew {arena_slot,
// arena_byte_offset, arena_vertex_count}, and the trailing float3 position
// payload became OPTIONAL -- when arena_vertex_count == vertex_count and the
// command's `size` is exactly sizeof(DK2MDrawMeshDeformedCommand), the
// positions are NOT in the command; they live in the shared position arena at
// the named slot/offset (protocol v18's arena, unchanged). This removes the
// single largest redundancy in the stream: the guest was memcpy'ing the same
// float3 array into the bridge slot that it had just written into the arena,
// and the host was reading the arena copy anyway (static cutover) or reading a
// copy of a copy. Payload elision is NEVER unilateral -- the guest only elides
// after the HOST advertises DK2M_INPUT_ARENA_GEOMETRY, so an old/unwilling host
// always receives the full payload. The struct grows 156 -> 168 and the host's
// readers use `>=`, but the version IS bumped: an old host paired with a new
// guest would read `size` correctly yet mis-parse nothing and silently draw
// garbage world transforms if it ever indexed past the old struct end.
// Also v21: producer_timings[1]'s upper 16 bits (previously always zero) now
// carry the KiB of deformed position payload the guest ELIDED this frame, so
// the saving is readable directly off the host's PERF producer line instead of
// having to be inferred by diffing two runs. Deliberately bytes and not
// microseconds: timing this would need a QueryPerformanceCounter pair per draw,
// which costs ~1.3 us each through Wine-on-Rosetta -- more than the copy.
// v25 (2026-11-30): models lit per pixel with their own surface maps. DK2MClipRegisterCommand grew
// `tangent_count` (a skin's tangents after its indices), so its payload starts later - both sides
// must agree; and DK2M_COMMAND_TEXTURE_MAPS names a texture's normal and surface maps.
// v26 (2026-11-30): a skin's DK2MClipVertex.base_color is its occlusion (grey, white open), which a host
// lighting the model per pixel keeps and any other drops as a lit draw's colour; DK2MTextureMapsCommand's
// spare word became `flags` (two-sided).
// v27 (2026-12-02): walls' shadows without ray tracing - DK2M_COMMAND_WALL_MAP names a texture of the map's
// solid blocks, which a host that says DK2M_INPUT_WALL_SHADOWS walks per pixel towards each casting light.
#define DK2M_VERSION 27u
#define DK2M_TIMING_QUANTUM_US 8u
#define DK2M_SLOT_COUNT 3u
// A 1600x1200 High-Res frame can introduce 9-12 MiB of 128x128 surfaces while
// menus are warming up. Four MiB starves later textures forever when earlier
// surfaces are also animated, so leave room for a complete hydration frame.
#define DK2M_SLOT_CAPACITY (16u * 1024u * 1024u)
#define DK2M_NO_SLOT 0xFFFFFFFFu

// --- Native core Phase 1, Part A: redirect-allocation position arena ---
// A SECOND file-backed shared segment, mapped MAP_SHARED by the host and
// CreateFileMapping/MapViewOfFile'd by the guest DLL exactly like frame.bin.
// The guest births each frame's deformed float3 position arrays INSIDE it (the
// same single copy that already had to happen, just landing here instead of in
// a process-local scratch buffer), and each object's SCENE_REGISTER record
// carries {arena_slot, arena_byte_offset, arena_vertex_count} so the host can
// read that object's geometry WITHOUT parsing the DRAW_MESH_DEFORMED payload.
// This is the B1 blocker ("the registry carries no geometry") being removed.
//
// Why a SEPARATE file rather than growing DK2M_FILE_SIZE: both sides size
// frame.bin from the same constants, and the guest calls SetEndOfFile while the
// host calls ftruncate. A version-skewed pair would have the smaller side
// TRUNCATE the file under the larger side's live mapping -> SIGBUS on the tail.
// A separate file cannot do that: an old guest simply never creates it, and the
// host then logs the miss and disables arena verification. frame.bin's proven
// layout/size math is untouched.
//
// Synchronization is NOT new: arena slot index == command slot index, so the
// existing triple-slot + latest_slot publish / consumer_frame ack discipline
// covers it verbatim ("the slot is stable until the guest republishes it").
// slot_frame/slot_used are stamped inside finish(), before the same
// MemoryBarrier + InterlockedExchange(latest_slot) that publishes the commands.
#define DK2M_ARENA_MAGIC 0x414D324Bu  // 'K2MA'
#define DK2M_ARENA_FILE_SUFFIX ".arena"
// Budget: measured frames run ~35-70k mesh vertices; 70k * 12 B = 840 KiB.
// 4 MiB per slot is ~5x headroom for the worst frame observed, and the cap is
// ENFORCED (arenaReserve returns null past it, the object falls back to the
// process-local scratch buffer and its record carries arena_vertex_count = 0).
#define DK2M_ARENA_SLOT_CAPACITY (4u * 1024u * 1024u)
#define DK2M_FVF_VERTEX1C 0x144u
#define DK2M_FVF_VERTEX2C 0x344u
#define DK2M_OVERLAY_TEXTURE_ID 0xFFFFFFFEu
#define DK2M_CURSOR_TEXTURE_ID 0xFFFFFFFDu
#define DK2M_INPUT_EVENT_CAPACITY 64u
#define DK2M_MAX_LIGHTS_PER_DRAW 24u

enum DK2MCommandType {
    DK2M_COMMAND_CLEAR = 1,
    DK2M_COMMAND_DRAW_INDEXED = 2,
    DK2M_COMMAND_TEXTURE_UPDATE = 3,
    DK2M_COMMAND_SET_TEXTURE = 4,
    DK2M_COMMAND_RENDER_STATE = 5,
    DK2M_COMMAND_TEXTURE_STAGE_STATE = 6,
    DK2M_COMMAND_TEXTURE_UPDATE_RECT = 7,
    // World-space mesh pipeline (introduced in v9): the game registers object-
    // space meshes once, then per frame sends camera + lights + per-instance
    // world transforms, and the Metal vertex shader does transform+lighting -
    // replacing the original engine's per-vertex CPU pipeline.
    DK2M_COMMAND_MESH_REGISTER = 8,
    DK2M_COMMAND_CAMERA_SET = 9,
    DK2M_COMMAND_LIGHTS_SET = 10,
    DK2M_COMMAND_DRAW_MESH = 11,
    // Compatibility variant for emitters whose whole geometry still changes:
    // world-space vertices travel every frame (no registry), while projection
    // and lighting remain on the GPU. World transform is implicitly identity.
    DK2M_COMMAND_DRAW_MESH_INLINE = 12,
    // Named-atlas map (HD resource pack): reports that the rect [x,y,w,h]
    // of bridge texture `textureId` was composited from the resource named
    // `name` (asciiz, WAD-style, mip suffix stripped). The host uses these
    // to assemble a scaled HD replacement page from loose PNGs in the
    // user's resource pack; rects for ids it has no HD art for fall back
    // to scaling the original pixels. Sent once per composited rect, may
    // repeat when a page is re-composited.
    DK2M_COMMAND_PAGE_ATLAS_MAP = 13,
    // Original DK2 shadow silhouette after its per-light projection. Payload
    // The game-side owner released this bridge texture id. The host drops
    // both the Metal texture and persistent named-atlas metadata for it.
    DK2M_COMMAND_TEXTURE_RELEASE = 15,
    // Atlas page repack: the engine detached this page's handles and will
    // recomposite it from scratch (SurfHashList2 repack). The host must
    // drop every PAGE_ATLAS_MAP rect it holds for `texture_id`; placements
    // that follow describe the new layout. Without this, historical rects
    // keep getting composed into reused pages (stale sprites glued into
    // unrelated textures).
    DK2M_COMMAND_PAGE_ATLAS_RESET = 16,
    // Retained animated topology with only the interpolated float3 positions
    // supplied per frame. Normals, UVs and indices come from MESH_REGISTER.
    DK2M_COMMAND_DRAW_MESH_DEFORMED = 17,
    // Native scene mirror (Phase 1, LOG-ONLY / observational): the guest
    // registers every static scene object so the host can build a mirror
    // registry for future native culling. signature/vertex_count are
    // PRE-COMPUTED on the guest (describe stays guest-side -- the host
    // cannot read x86 vertex/index buffers without shared-memory, which is
    // out of scope). Versioned by scene_epoch; SCENE_RESET bumps it on
    // level-load / save-load and the host drops its registry. Nothing is
    // consumed in Phase 1 -- the guest does not skip its draw-walk.
    DK2M_COMMAND_SCENE_REGISTER = 18,
    DK2M_COMMAND_SCENE_RESET = 19,
    // Native core Phase 1 (2026-07-24, arch round): extended, pointer-free
    // per-object emit record meant to eventually REPLACE the
    // appendToSceneObject2EList + emitSceneCellPrimitives draw-walk output
    // (DRAW_MESH / DRAW_MESH_DEFORMED), not SCENE_REGISTER's log-only mirror
    // record. Parallel to SCENE_REGISTER (v18), which stays byte-identical
    // and in active log-only use -- this is additive scaffolding only.
    // NOT YET EMITTED OR CONSUMED anywhere; see roadmap-native.md "Native
    // core Phase 1 -- guest emit protocol design" for the full derivation.
    DK2M_COMMAND_SCENE_EMIT_V2 = 20,
    // Native interface (src/shared/dk2_ui): one batch of screen-space
    // triangles drawn over the finished frame (after bloom), alpha-blended,
    // in command order. Payload: DK2MDrawUiCommand, vertex_count x
    // DK2MUiVertex, index_count x uint16 (padded to 4 bytes). Additive: hosts
    // that predate it skip it.
    DK2M_COMMAND_DRAW_UI = 21,
    // Native-only: the modern liquids' shore map for this frame
    // (DK2MLiquidShoreCommand): where water gets its foam and lava its
    // cooled crust. A frame without one has neither.
    DK2M_COMMAND_LIQUID_SHORE = 22,
    // Native-only: models posed by the GPU. A clip - an animation's points a frame, its vertices
    // (which point each is, its normal, UV and colour) and its triangles - is registered once
    // (DK2MClipRegisterCommand); a model on the screen is then one DK2MDrawClipCommand a surface:
    // which clip, which two frames and how far between them, where it stands. The host poses the
    // vertices itself, into the same world-space vertices an inline draw brings, so whatever it
    // does with those (lighting, shadows) it does with these. A host that predates them skips both.
    // A skinned model (DK2M_INPUT_POSES_SKINS) is a clip of one frame, its bind pose, with each
    // point's joints and weights (joint_count != 0); a draw of it brings the creature's bone
    // matrices behind the command (bone_count), and the host skins point and normal by them.
    DK2M_COMMAND_CLIP_REGISTER = 23,
    DK2M_COMMAND_DRAW_CLIP = 24,
    // Native-only: a shadow's mask drawn by the host (DK2MShadowMaskCommand), for a host that says
    // it draws them (DK2M_INPUT_DRAWS_SHADOW_MASKS).
    DK2M_COMMAND_SHADOW_MASK = 25,
    // Nothing: a command struck out where it lay (its bytes stay, to be passed over) - what the
    // upload filter leaves of a texture the host already has, without copying the stream round it.
    DK2M_COMMAND_NONE = 26,
    // Native-only: draws kept from frame to frame, so what does not change is sent once (the map's
    // baked pieces, the terrain under them) and a frame's stream carries only what moves.
    //   KEEP        DK2MKeptCommand, then `count` whole DRAW_MESH_INLINE commands end to end: they are
    //               kept under ids first_id .. first_id + count - 1 (an id kept before: replaced). Not drawn.
    //   DRAW_KEPT   DK2MKeptCommand: those ids are drawn now, in their order, as the inline draws they are.
    //   DROP_KEPT   DK2MKeptCommand: forgotten. count DK2M_KEPT_ALL: every kept draw (the layer's first word to a
    //               host: a level's ids mean nothing to the next, and what the last left would lie in the buffers).
    //   KEPT_LIGHTS DK2MKeptLightsCommand: a kept draw's lighting alone - its flags, ambient and list.
    // The app sends the first three; the render layer keeps the draws too, lights each when it is
    // first drawn and again when something in its reach changes, and sends the host KEEP (one draw,
    // lit) or KEPT_LIGHTS for it then - a host sees only lit draws.
    DK2M_COMMAND_KEEP = 27,
    DK2M_COMMAND_DRAW_KEPT = 28,
    DK2M_COMMAND_DROP_KEPT = 29,
    DK2M_COMMAND_KEPT_LIGHTS = 30,
    // Native-only (v25): a texture's surface maps (DK2MTextureMapsCommand) - a mod's model's normal
    // map and its occlusion, roughness and metallic - sent once, after the textures it names. A lit
    // draw with that texture is then lit per pixel by its own normal (HostShaders.metal modelFragment),
    // where the host does so (graphics.model_lighting); a host that predates it skips it.
    DK2M_COMMAND_TEXTURE_MAPS = 31,
    // Native-only (v27): the map's solid blocks as a texture (DK2MWallMapCommand), every frame a host says it
    // shadows walls by it (DK2M_INPUT_WALL_SHADOWS); the texture itself when it has changed. Others skip it.
    DK2M_COMMAND_WALL_MAP = 32,
};

struct DK2MPageAtlasMapCommand {
    uint32_t textureId;
    uint32_t generation;  // page generation these placements describe (v15)
    uint16_t x, y, w, h;
    char name[64];  // NUL-terminated, truncated if longer
};

enum DK2MDrawMeshFlags {
    DK2M_DRAW_MESH_LIT = 1u << 0,          // apply point-light accumulation
    DK2M_DRAW_MESH_ALPHA_BLEND = 1u << 1,  // SRCALPHA/INVSRCALPHA blend
    DK2M_DRAW_MESH_ADDITIVE = 1u << 2,     // ONE/ONE additive blend
    // Discard texels under half alpha. The original enables alpha test
    // nowhere (DirectDraw_prepareTexture 0x00589250 never sets
    // D3DRENDERSTATE_ALPHATESTENABLE): it blends cut-outs SRCALPHA/INVSRCALPHA
    // in depth order. NATIVE POLICY: native_game sets it with the blend and a
    // depth write on cut-out materials (KMF raw flag 1: bars, wings, the
    // bookcase frame) so their solid parts hide what is behind them.
    DK2M_DRAW_MESH_ALPHA_TEST = 1u << 3,
    DK2M_DRAW_MESH_MULTIPLY = 1u << 4,     // ZERO/INVSRCCOLOR blend
    DK2M_DRAW_MESH_Z_ENABLE = 1u << 5,
    DK2M_DRAW_MESH_Z_WRITE = 1u << 6,
    // v23: RETIRED (bit left unused). Was DK2M_DRAW_MESH_SHADOW_DECAL, the
    // tag for the Metal shadow-decal path removed in v23. Flag numbering stays
    // stable, so 1u << 7 is simply never set or read any more.
    // v23: draw-flag 0x4000 -- the engine's translucent-overlay selector. The
    // original device state for it (DirectDraw_prepareTexture @0x00589250) is
    // stage-0 ALPHAOP = SELECTARG1 with ALPHAARG1 = DIFFUSE, i.e. the fragment
    // alpha is the vertex diffuse alpha alone and the texture's alpha channel
    // is explicitly excluded. The legacy DRAW_INDEXED path already reproduces
    // this (it replays the real D3DTSS_ALPHA* stage state); the GPU mesh path
    // hardcodes MODULATE(TEXTURE, DIFFUSE) in DK2MeshShader.metal, so it needs
    // this bit to know when to select the diffuse alpha instead.
    // MEASURED DEAD -- see the long note at metalMeshFlags (Obj57AD20.cpp).
    // Its gate *(0x00764BB8) & 0x40 is only ever set on a device without
    // D3DPTBLENDCAPS_MODULATEALPHA, and FakeDevice3 reports 0xCF (bit 8 set),
    // so no draw in this port can carry 0x4000. Kept as faithful, inert.
    DK2M_DRAW_MESH_ALPHA_FROM_DIFFUSE = 1u << 8,
    // v24: draw-flag 0x400 -- D3DTADDRESS_MIRROR on both axes for every texture
    // stage (0x00589250 set-side; the clear side restores WRAP). The host
    // sampler is pinned to Repeat, so mirror-addressed materials tile wrongly,
    // and on an atlas page that means sampling a NEIGHBOURING material rather
    // than folding back. Folded in the shader instead of switching sampler
    // state, so it costs no extra sampler objects and no per-draw encoder work.
    DK2M_DRAW_MESH_MIRROR_UV = 1u << 9,
    // v24: draw-flag 0x200 -- the engine depth-sorts this object's triangles
    // (RenderData.cpp:557; original 0x0058B9D0 routes them through
    // MyEntryBuf_Triangle24_add keyed on average z instead of straight into the
    // index stream). MARKER ONLY today: the GPU mesh path uploads whole meshes
    // and cannot do a per-triangle sort. The faithful-enough host equivalent is
    // to encode flagged draws after unflagged ones, back-to-front by view
    // depth; this bit is what such a pass would key on.
    DK2M_DRAW_MESH_DEPTH_SORT = 1u << 10,
    // Native-only (never set for engine draws): a liquid surface the host
    // shades as modern water / lava (DK2LiquidShader.metal): world-space,
    // seamless, flowing samples of the draw's own texture. Producer: the
    // terrain backdrop (src/shared/dk2_render/TerrainBackdrop.cpp).
    DK2M_DRAW_MESH_LIQUID_WATER = 1u << 11,
    DK2M_DRAW_MESH_LIQUID_LAVA = 1u << 12,
    // Native-only: a modern effect sprite (native_game/Effects.cpp). The host
    // rounds its square off (a soft radial edge over its 0..1 UVs) and fades
    // it where it meets the floor (world z = -1), so sprites do not show
    // hard cuts; additive sprites fade their colour, blended ones their alpha.
    DK2M_DRAW_MESH_SOFT_PARTICLE = 1u << 13,
    // Native-only: a lit colour over 1 is scaled down whole, keeping its hue,
    // instead of clipped a channel at a time (which turns the orange of many
    // lava lights yellow, then white). Producer: the native lighting pass
    // (config [lighting] keep_hue).
    DK2M_DRAW_MESH_KEEP_HUE = 1u << 14,
    // Native-only: the vertex alpha is how much of its light a vertex keeps
    // (255 all), not opacity; the draw's opacity is its tint's alpha alone.
    // Producer: the game's models, whose vertices the original-style shadows
    // darken where another caster's shadow falls on them (native_game Shadows).
    DK2M_DRAW_MESH_VERTEX_SHADE = 1u << 15,
    // Native-only: a liquid of the terrain backdrop, which has a shore map (foam, crust). A model's
    // water (a pool in a mod's room) is drawn by the same liquid shader without it.
    DK2M_DRAW_MESH_LIQUID_SHORE = 1u << 16,
    // Native-only: a solid draw that takes shadows and casts none where the host traces them (the
    // ceiling of the first-person view, native_game MapRenderer: a light above it still lights
    // what is under it). A host that traces nothing has nothing to do for it.
    DK2M_DRAW_MESH_NO_CAST = 1u << 17,
};

enum DK2MInputFlags {
    DK2M_INPUT_ACTIVE = 1u << 0,
    DK2M_INPUT_CURSOR_VALID = 1u << 1,
    // v24: the host is rendering ray-traced shadows and they are EXCLUSIVE, so
    // the guest must switch the engine's own projected shadows off for as long
    // as this is set, and restore the player's setting when it clears.
    //
    // A bit rather than a level, because that is all the exclusivity needs and
    // it reuses the slot v23 retired (was DK2M_INPUT_METAL_SHADOWS) without
    // growing DK2MInputState. The guest owns the saved value: it latches the
    // engine's current shadow detail on the clear->set edge and puts it back on
    // set->clear, so the player's choice survives a toggle and the host never
    // has to know what it was.
    //
    // Why this can be a plain store, verified in Ghidra rather than assumed:
    // the persistent setting is DAT_00759acc, and
    // CPCEngineInterface::maybe_cameraFun (0x00598880) calls
    // setShadowLevel(DAT_00759acc) at the top of EVERY frame, where
    // setShadowLevel (0x005747d0) is `g_shadowLevel = arg; ret` and nothing
    // else -- no teardown, no dirty flag, no reallocation. Every one of
    // g_shadowLevel's 13 readers is a per-frame render/append path. So the
    // engine already performs exactly this transition once per frame by
    // design, and writing DAT_00759acc is sufficient and safe mid-frame.
    DK2M_INPUT_RT_SHADOWS = 1u << 2,
    // v21: the host has the position arena MAPPED and will source geometry from
    // it for any DRAW_MESH_DEFORMED that arrives without a trailing payload.
    // This is a CAPABILITY advertisement, not a per-object coverage grant: it
    // says nothing about which objects the host covers with its own draw list,
    // only that a header-only deformed command is renderable. The guest must
    // treat a clear bit as "always send the payload" and may only elide while it
    // is set.
    //
    // Why the direction matters: the host publishing the bit is a PROMISE it
    // keeps for the whole session (the arena stays mapped, the header-only code
    // path stays live), so a guest that is one or two frames late noticing the
    // bit was cleared cannot drop anything -- late elision is still honoured.
    // The reverse (guest eliding first, host deciding later) has no such
    // property, which is exactly why the advertisement is host->guest.
    DK2M_INPUT_ARENA_GEOMETRY = 1u << 3,
    // Native-only: the host poses models itself (DK2M_COMMAND_DRAW_CLIP); without it the game
    // poses every vertex and sends inline draws.
    DK2M_INPUT_POSES_CLIPS = 1u << 4,
    // Native-only: the host draws the game's shadow masks from the models it poses
    // (DK2M_COMMAND_SHADOW_MASK); without it the game draws each mask and uploads it as a texture.
    DK2M_INPUT_DRAWS_SHADOW_MASKS = 1u << 5,
    // Native-only: the host skins models by bone matrices (DK2MClipRegisterCommand.joint_count,
    // DK2MDrawClipCommand.bone_count); without it a skinned model is sent as clips of posed points.
    DK2M_INPUT_POSES_SKINS = 1u << 6,
    // Native-only (v27): the host shadows the walls itself, per pixel, from the map of solid blocks
    // (DK2M_COMMAND_WALL_MAP) - where it does not trace rays. The game then sends that map and no longer keeps a
    // light from a whole draw behind a wall (NativeSceneLighting wallBetween: a shadow a tile at a time). The
    // game's own creature shadows stay: this and DK2M_INPUT_RT_SHADOWS are not set together.
    DK2M_INPUT_WALL_SHADOWS = 1u << 7,
};

enum DK2MInputEventType {
    DK2M_INPUT_EVENT_BUTTON = 1,
    DK2M_INPUT_EVENT_KEY = 2,
    DK2M_INPUT_EVENT_CHAR = 3,
    // A wheel or a touchpad scrolled, for the interface's lists (the camera goes on reading wheel_y, a
    // notch 120). value is in 1/64; code says of what and which way:
    // DK2M_SCROLL_POINTS_Y / _X: a distance the system measured (a touchpad, a wheel that reports
    // one), in the view's points - what is under the pointer moves that far;
    // DK2M_SCROLL_NOTCHES_Y / _X: notches of a wheel - the interface decides how far one goes.
    // Positive goes down a list and to the right along a row (the system's "natural" setting is
    // already in it).
    DK2M_INPUT_EVENT_SCROLL = 4,
};
enum DK2MScrollCode { DK2M_SCROLL_POINTS_Y = 0, DK2M_SCROLL_POINTS_X = 1, DK2M_SCROLL_NOTCHES_Y = 2, DK2M_SCROLL_NOTCHES_X = 3 };

#pragma pack(push, 4)
typedef struct DK2MFrameSlot {
    volatile uint32_t sequence;
    uint32_t frame_number;
    uint32_t byte_count;
    uint32_t command_count;
    uint32_t width;
    uint32_t height;
    uint32_t game_timings[2];
    uint32_t producer_timings[2];
} DK2MFrameSlot;

typedef struct DK2MInputEvent {
    uint16_t type;
    uint16_t code;
    int32_t value;
} DK2MInputEvent;

typedef struct DK2MInputState {
    volatile uint32_t sequence;
    uint32_t flags;
    float cursor_x;
    float cursor_y;
    uint32_t relative_x;
    uint32_t relative_y;
    uint32_t wheel_x;
    uint32_t wheel_y;
    uint32_t buttons;
    uint32_t host_pid;
    uint32_t cursor_scale_bits;
    uint8_t keys[32];
    uint32_t event_write;
    DK2MInputEvent events[DK2M_INPUT_EVENT_CAPACITY];
    uint32_t heartbeat;
} DK2MInputState;

typedef struct DK2MFileHeader {
    uint32_t magic;
    uint32_t version;
    uint32_t header_size;
    uint32_t file_size;
    volatile uint32_t latest_slot;
    volatile uint32_t latest_frame;
    volatile uint32_t consumer_frame;
    volatile uint32_t input_ack_sequence;
    uint32_t width;
    uint32_t height;
    uint32_t producer_pid;
    volatile uint32_t consumer_session;
    DK2MFrameSlot slots[DK2M_SLOT_COUNT];
    DK2MInputState input;
} DK2MFileHeader;

// Header of the Part A position arena file (frame.bin.arena). Deliberately
// carries NO synchronization of its own: slot_frame/slot_used are advisory
// stamps written under the SAME publish barrier as the command slot, so the
// host can assert "the arena slot I am about to read belongs to the frame I am
// holding" and bucket anything else as stale instead of comparing garbage.
typedef struct DK2MArenaHeader {
    uint32_t magic;          // DK2M_ARENA_MAGIC
    uint32_t version;        // DK2M_VERSION (lockstep with frame.bin)
    uint32_t file_size;      // DK2M_ARENA_FILE_SIZE
    uint32_t slot_count;     // DK2M_SLOT_COUNT
    uint32_t slot_capacity;  // DK2M_ARENA_SLOT_CAPACITY
    volatile uint32_t slot_frame[DK2M_SLOT_COUNT];  // frame_number that filled the slot
    volatile uint32_t slot_used[DK2M_SLOT_COUNT];   // bytes reserved in that frame
    uint32_t reserved[21];
} DK2MArenaHeader;

typedef struct DK2MCommandHeader {
    uint16_t type;
    uint16_t reserved;
    uint32_t size;
} DK2MCommandHeader;

typedef struct DK2MClearCommand {
    DK2MCommandHeader header;
    float red;
    float green;
    float blue;
    float alpha;
} DK2MClearCommand;

typedef struct DK2MVertex1C {
    float x;
    float y;
    float z;
    float rhw;
    uint32_t diffuse;
    float u;
    float v;
} DK2MVertex1C;

typedef struct DK2MVertex2C {
    float x;
    float y;
    float z;
    float rhw;
    uint32_t diffuse;
    float tex_coord[3][2];
} DK2MVertex2C;

typedef struct DK2MDrawIndexedCommand {
    DK2MCommandHeader header;
    uint32_t fvf;
    uint32_t vertex_count;
    uint32_t index_count;
    uint32_t flags;
} DK2MDrawIndexedCommand;

typedef struct DK2MTextureUpdateCommand {
    DK2MCommandHeader header;
    uint32_t texture_id;
    uint32_t generation;  // page generation of these pixels (v15; 0 = non-repacking texture)
    uint32_t width;
    uint32_t height;
    uint32_t row_pitch;
    uint32_t data_size;
} DK2MTextureUpdateCommand;

typedef struct DK2MTextureUpdateRectCommand {
    DK2MCommandHeader header;
    uint32_t texture_id;
    uint32_t generation;  // page generation of these pixels (v15; 0 = non-repacking texture)
    uint32_t x;
    uint32_t y;
    uint32_t width;
    uint32_t height;
    uint32_t row_pitch;
    uint32_t data_size;
} DK2MTextureUpdateRectCommand;

typedef struct DK2MSetTextureCommand {
    DK2MCommandHeader header;
    uint32_t stage;
    uint32_t texture_id;
} DK2MSetTextureCommand;

typedef struct DK2MTextureReleaseCommand {
    DK2MCommandHeader header;
    uint32_t texture_id;
} DK2MTextureReleaseCommand;

typedef struct DK2MPageAtlasResetCommand {
    DK2MCommandHeader header;
    uint32_t texture_id;
    uint32_t generation;  // the NEW generation this reset opens (v15)
} DK2MPageAtlasResetCommand;

typedef struct DK2MRenderStateCommand {
    DK2MCommandHeader header;
    uint32_t state;
    uint32_t value;
} DK2MRenderStateCommand;

typedef struct DK2MTextureStageStateCommand {
    DK2MCommandHeader header;
    uint32_t stage;
    uint32_t state;
    uint32_t value;
} DK2MTextureStageStateCommand;

// Object-space mesh vertex. Matches the layout the DK2 mesh emitters consume
// (position, normal, UV, per-vertex base colour) so producers can copy
// straight out of engine data.
typedef struct DK2MMeshVertex {
    float px, py, pz;
    float nx, ny, nz;
    float u, v;
    uint32_t base_color;  // ARGB, pre-lighting per-vertex colour
} DK2MMeshVertex;

// One-time mesh upload; payload = vertex_count DK2MMeshVertex followed by
// index_count uint16 indices (padded to 4 bytes). The consumer caches the
// blob by mesh_id for the rest of its session.
typedef struct DK2MMeshRegisterCommand {
    DK2MCommandHeader header;
    uint32_t mesh_id;
    uint32_t vertex_count;
    uint32_t index_count;
    uint32_t flags;
} DK2MMeshRegisterCommand;

// Per-frame camera: world -> clip transform (column-major 4x4) plus the
// engine's piecewise depth mapping (near: z_mul2*z + z_add2; far:
// z_add3 - z_mul3_f/z; capped at depth_cap; switch at far_threshold).
typedef struct DK2MCameraSetCommand {
    DK2MCommandHeader header;
    float view_proj[16];
    float z_mul2, z_add2;
    float z_add3, z_mul3_f;
    float far_threshold, depth_cap;
    float pad0, pad1;
    // Native scene-mirror cull inputs (Phase 2, LOG-ONLY). The host reproduces
    // the guest's per-object frustum-sphere cull (Vec3f_static_sub_575D70)
    // bit-for-bit: for each mirrored object it forms rel = center - cull_cam_pos,
    // camPos = cull_cam_rot^T * rel (out_i = sum_c rot[c][i]*rel_c, matching
    // Mat3x3f::sub_594E10 / combineRows), then dots camPos against the four
    // camera-space frustum-side plane normals cull_plane[0..3]. These are the
    // guest globals g_camState.v3f (cam_pos), g_camState.m row-major 3x3
    // (cam_rot), and g_vec_760B70/_760B38/_760B18/_760B28 (planes A,B,C,D).
    // Appended at the end so the existing fixed 24-float view_proj+depth read is
    // unchanged; populated every mesh frame, consumed only by the log-only
    // mirror -- never affects rendering.
    float cull_plane[4][3];  // A=760B70, B=760B38, C=760B18, D=760B28
    float cull_cam_pos[3];   // g_camState.v3f (camera world position)
    float cull_cam_rot[9];   // g_camState.m.m[3][3], row-major
} DK2MCameraSetCommand;

// World-space point light, matching DK2's per-vertex accumulation model
// (see Obj57BCB0): contribution = (dist_sq_limit - d2) * falloff_lut[f(d2)]
// * atten_scale * max(dot(normal, to_light) * facing_scale, 0), clamped.
typedef struct DK2MLight {
    float px, py, pz;
    float r, g, b;
    float dist_sq_limit;
    float atten_scale;
    float facing_scale;
    // Nonzero: the host never traces shadow rays toward this light (fill
    // lights). Was padding; the guest writes 0, so its lights still cast.
    float no_shadow;
    // Nonzero: a terrain fill light (a lit floor cell's). Was padding (0): every light a point light.
    // A host lighting per pixel may keep these per vertex (HostShaders.metal relief).
    float fill;
    // Nonzero: a light a creature carries, shown as its body's own glow (native_game WorldStream carryLight, config
    // [glow]). Was padding (0: a light and no more). Two numbers in one float (DK2M_LIGHT_GLOW below): `reach`, tiles -
    // how far round the light its bearer's body glows by itself, and how far short of the light a shadow's ray or
    // a wall's shadow stops (the bearer's own body is not what shadows its light; without, 0.15: a torch's fixture) -
    // and `emissive`, how bright: a draw whose light list ends with this light as its own glow
    // (DK2M_LIGHT_COUNT_GLOW) adds the light's colour x emissive x (1 - distance / reach)^2 to what lights it.
    float glow;
} DK2MLight;
// DK2MLight.glow = reach (under 4) + 4 x (emissive in 64ths, a whole number); 0: none.
#define DK2M_LIGHT_GLOW(reach, emissive) ((reach) <= 0.0f ? 0.0f : ((reach) < 3.98f ? (reach) : 3.98f) + 4.0f * (float)(int)((emissive) * 64.0f + 0.5f))
#define DK2M_LIGHT_GLOW_REACH(glow) ((glow) - 4.0f * (float)(int)((glow) * 0.25f))
#define DK2M_LIGHT_GLOW_EMISSIVE(glow) ((float)(int)((glow) * 0.25f) / 64.0f)

// Per-frame light set; payload = 256 floats of the engine falloff LUT
// (captured from the game) followed by light_count DK2MLight.
typedef struct DK2MLightsSetCommand {
    DK2MCommandHeader header;
    uint32_t light_count;
    float ambient_r, ambient_g, ambient_b;
} DK2MLightsSetCommand;

// One mesh instance: row-major 3x4 world transform (rows of [3x3 rot*scale |
// translation]) plus material inputs. Depth/blend context comes from the
// surrounding RENDER_STATE stream like every other draw.
typedef struct DK2MDrawMeshCommand {
    DK2MCommandHeader header;
    uint32_t mesh_id;
    uint32_t texture_id;
    uint32_t flags;   // DK2MDrawMeshFlags
    uint32_t tint;    // ARGB modulated over the lit colour
    float ambient_r, ambient_g, ambient_b;  // additive per-draw ambient
    float world[12];
    float uv_scale_u, uv_scale_v, uv_offset_u, uv_offset_v;
    uint32_t light_count;
    uint16_t light_indices[DK2M_MAX_LIGHTS_PER_DRAW];
} DK2MDrawMeshCommand;

// The shore of the modern liquids (DK2M_DRAW_MESH_LIQUID_*), as a texture
// over the whole map: texel (i, j) is the world point (i, j) / cells. Red:
// how far the place is from where the liquid meets its bed or bank, in
// tiles (255 = one tile or more; 0 on the shore and off the liquid). Green:
// the greatest such distance near the place, the same way - how much room
// the liquid has there (a channel one tile wide has little). Producer:
// dk2_render/TerrainBackdrop buildLiquidShore.
typedef struct DK2MLiquidShoreCommand {
    DK2MCommandHeader header;
    uint32_t texture_id;
    float cells;        // texels per tile
    float water_foam;   // 0 (none) .. 1
    float lava_crust;   // 0 (none) .. 1
} DK2MLiquidShoreCommand;

// A clip's vertex: the point it stands on (an index into a frame's points), its normal in the
// model's space, its UV and its colour before lighting (DK2MMeshVertex.base_color).
typedef struct DK2MClipVertex {
    uint32_t point;
    float nx, ny, nz;
    float u, v;
    uint32_t base_color;
} DK2MClipVertex;

// A clip, once (a host keeps it by clip_id; the same id again replaces it). Payload:
// frame_count x point_count x 3 floats (a frame's points, model space), vertex_count x
// DK2MClipVertex, index_count x uint16 (padded to 4 bytes). A surface of the clip is a run of the
// vertices and a run of the indices, the indices counted from the run's first vertex.
// A skin (joint_count != 0): frame_count is 1, the bind pose, and after the points come
// point_count x 8 floats - a point's four joints (whole numbers below joint_count) and their four
// weights (sum 1). A vertex's normal is then the bind pose's, in the points' space.
// v25: tangent_count (0 or vertex_count): after the indices and their padding, that many x 4 floats -
// a vertex's tangent in the space of its normal (x, y, z: towards its texture's +u; 0: none, the host
// takes the triangle's own frame) and its bitangent's side (w, +1 or -1: bitangent = cross(normal,
// tangent) w, towards the picture's top, as glTF's and a normal map's green). The host turns them with
// the normal, for the surface maps (DK2M_COMMAND_TEXTURE_MAPS).
// v26: a skin's vertex's base_color (it is lit: no colour of its own) is its occlusion - grey, 0 closed, 255
// open (glTF _OCCLUSION) - for a host lighting it per pixel; any other host drops it, as for every lit draw.
typedef struct DK2MClipRegisterCommand {
    DK2MCommandHeader header;
    uint32_t clip_id;
    uint32_t point_count;
    uint32_t frame_count;
    uint32_t vertex_count;
    uint32_t index_count;
    uint32_t joint_count;  // 0: a clip of posed points
    uint32_t tangent_count;
    uint32_t pad0;
} DK2MClipRegisterCommand;

// One surface of a posed model. A vertex's place: its point in frame_a and in frame_b, `blend` of
// the way from the first to the second, through `world` (row-major 3x4, as DK2MDrawMeshCommand);
// its normal through world's rotation. lo/hi: the box the posed surface lies in, world space - what
// the lighting chooses its lights by, and what a host sorts and culls by without the vertices.
// Between two moves: from_clip_id (0: none) is the clip the model was in, from_frame its frame when
// it changed, from_weight (1 down to 0) how much of that pose is left - the place above, then that
// much of the way to the old clip's point of the same number (the two clips must have as many).
// A skin's surface (bone_count != 0, at least the skin's joint_count): behind the command come
// bone_count x 12 floats, a row-major 3x4 a joint, taking a bind-pose point to the model's space;
// a vertex's place is its point through its joints' matrices by their weights, then `world`, its
// normal likewise (kept at length 1). The frames and from_* are not used: moves are blended in
// the matrices. A creature's matrices come once, with its first surface: a skin's draw with
// nothing behind the command (header.size is the command's) takes those of the last draw before
// it in the stream that brought some.
// The tail from ambient_r on is DK2MDrawMeshInlineCommand's.
// DK2MDrawClipCommand.light_count's top bit (v25): the light after the counted ones (light_indices[count])
// is the model's own glow - a light inside its box, which is not given to it as a light (NativeLighting
// relightClip): a host lighting the model per pixel may tint its rim with it; any other leaves it.
// With DK2MLight.glow set (config [glow]), on any posed model's draw - a game's clip too: its body glows near it.
#define DK2M_LIGHT_COUNT_GLOW 0x80000000u
typedef struct DK2MDrawClipCommand {
    DK2MCommandHeader header;
    uint32_t clip_id;
    uint32_t first_vertex, vertex_count;
    uint32_t first_index, index_count;
    uint32_t texture_id;
    uint32_t flags;   // DK2MDrawMeshFlags
    uint32_t tint;
    float world[12];
    uint32_t frame_a, frame_b;
    float blend;
    uint32_t from_clip_id, from_frame;
    float from_weight;
    uint32_t caster;  // 0: none; else the number DK2MShadowMaskCommand names it by
    uint32_t bone_count;  // 0: a clip's frames; else the matrices that follow
    float lo[3], hi[3];
    float ambient_r, ambient_g, ambient_b;
    uint32_t light_count;
    uint16_t light_indices[DK2M_MAX_LIGHTS_PER_DRAW];
} DK2MDrawClipCommand;

// A texture's surface maps (v25): a model drawn with `texture_id` is lit per pixel. normal_texture_id:
// a tangent-space normal map (glTF's: red towards +u, green towards the picture's top, blue out of
// the surface; 0: the surface's own normal). surface_texture_id: red its occlusion (1 open), green its
// roughness, blue its metal (glTF's metallicRoughness with its occlusion in red; 0: none - the factors
// alone, no occlusion). The factors multiply the map's, as glTF's do; normal_scale the normal's x, y.
typedef struct DK2MTextureMapsCommand {
    DK2MCommandHeader header;
    uint32_t texture_id;
    uint32_t normal_texture_id;
    uint32_t surface_texture_id;
    float normal_scale;
    float occlusion;  // how much of the occlusion is taken (glTF's strength), 0..1
    float roughness;  // 0..1
    float metallic;   // 0..1
    uint32_t flags;   // v26: DK2M_TEXTURE_MAPS_TWO_SIDED - a sheet seen from either side (glTF's doubleSided): lit on
                      // the side the eye is on, its normal turned to it (a dragon's wing, a cape)
} DK2MTextureMapsCommand;
#define DK2M_TEXTURE_MAPS_TWO_SIDED 1u

// The map's solid blocks (v27), for walls' shadows without ray tracing: texture `texture_id` (a TEXTURE_UPDATE's,
// BGRA) has a texel a tile, texel (x, y) the tile whose corner is the world point (x, y); red 255 where the tile
// is a solid block - rock, gold, a wall: Terrain.kwd's solid flag - standing from the floor up to `cap_z` (up is
// -z), 0 where it is open. A light that casts (DK2MLight.no_shadow 0) does not reach a point through a block.
typedef struct DK2MWallMapCommand {
    DK2MCommandHeader header;
    uint32_t texture_id;
    uint32_t width, height;  // the map's, in tiles
    float cap_z;             // the blocks' tops
} DK2MWallMapCommand;
#define DK2M_WALL_MAP_TEXTURE 96000u

#define DK2M_KEPT_ALL 0xFFFFFFFFu
typedef struct DK2MKeptCommand {
    DK2MCommandHeader header;
    uint32_t first_id;
    uint32_t count;
} DK2MKeptCommand;

typedef struct DK2MKeptLightsCommand {
    DK2MCommandHeader header;
    uint32_t id;
    uint32_t flags;  // DK2MDrawMeshFlags, whole
    float ambient_r, ambient_g, ambient_b;
    uint32_t light_count;
    uint16_t light_indices[DK2M_MAX_LIGHTS_PER_DRAW];
} DK2MKeptLightsCommand;

// The game's own shadow of one model from one light, its mask drawn by the host: the silhouette of
// the frame's posed draws whose `caster` this names, seen from the light's side, into cell `mask`
// (row-major) of a DK2M_SHADOW_MASK_CELLS x DK2M_SHADOW_MASK_CELLS atlas the decals then sample as
// texture DK2M_SHADOW_MASK_TEXTURE: black, its alpha the coverage. A vertex at p lands in the cell at
//   u = 0.5 + dot(p.xy - centre.xy, across) k,  v = 0.5 + (dot(p.xy - centre.xy, along) ca + (centre.z - p.z) sa) k,
//   k = 125 / (256 radius)  (the original's 256 subpixels, the model's radius at 125: shadows_process_58E080).
// Glows are not tagged; a material with cut-outs (DK2M_DRAW_MESH_ALPHA_TEST) casts where its texture's alpha >= 0.5.
#define DK2M_SHADOW_MASK_TEXTURE 97000u
#define DK2M_SHADOW_MASK_CELLS 16u
typedef struct DK2MShadowMaskCommand {
    DK2MCommandHeader header;
    uint32_t mask;
    uint32_t caster;
    float centre[3];
    float radius;
    float across[2], along[2];
    float sa, ca;
} DK2MShadowMaskCommand;

// Inline world-space draw; payload = vertex_count DK2MMeshVertex followed by
// index_count uint16 indices (padded to 4 bytes). Used for deformed geometry
// whose world-space positions change every frame.
typedef struct DK2MDrawMeshInlineCommand {
    DK2MCommandHeader header;
    uint32_t texture_id;
    uint32_t flags;   // DK2MDrawMeshFlags
    uint32_t tint;
    uint32_t vertex_count;
    uint32_t index_count;
    float ambient_r, ambient_g, ambient_b;
    uint32_t light_count;
    uint16_t light_indices[DK2M_MAX_LIGHTS_PER_DRAW];
} DK2MDrawMeshInlineCommand;

// Per-frame deformation of a retained mesh.
//
// Geometry source (v21). Exactly one of two, decided by `size`:
//   size >  sizeof(DK2MDrawMeshDeformedCommand)
//       -- the classic form: vertex_count packed float3 positions follow the
//          struct, in the same dense vertex order as MESH_REGISTER.
//   size == sizeof(DK2MDrawMeshDeformedCommand) AND
//   arena_vertex_count == vertex_count
//       -- ELIDED form: there is no trailing payload. The positions are the
//          arena_vertex_count * 3 floats at DK2M_ARENA_SLOT_OFFSET(arena_slot)
//          + arena_byte_offset in frame.bin.arena, i.e. the very bytes the guest
//          already wrote there this frame (protocol v18). The guest only ever
//          emits this form while the host advertises DK2M_INPUT_ARENA_GEOMETRY.
//
// A host that sees neither form (no payload AND no usable arena reference) must
// treat it as a hard error, not as an empty draw: it means an object the guest
// stopped describing was not picked up, and that is geometry silently
// vanishing. See DK2Metal.mm's elision invariant / auto-disable.
typedef struct DK2MDrawMeshDeformedCommand {
    DK2MCommandHeader header;
    uint32_t mesh_id;
    uint32_t texture_id;
    uint32_t flags;
    uint32_t tint;
    uint32_t vertex_count;
    float ambient_r, ambient_g, ambient_b;
    float world[12];
    float uv_scale_u, uv_scale_v, uv_offset_u, uv_offset_v;
    uint32_t light_count;
    uint16_t light_indices[DK2M_MAX_LIGHTS_PER_DRAW];
    // v21 additive tail: where this draw's float3 positions live in the shared
    // arena. Stamped whenever the emitter had an arena reservation for this
    // object, INDEPENDENTLY of whether the payload was actually elided -- so a
    // host can cross-check the arena bytes against a still-present payload
    // (that is exactly what DK2_ARENA_VERIFY does) before anyone relies on the
    // elided form. All-zero means "no arena reference", which forces the
    // classic payload form.
    uint32_t arena_slot;
    uint32_t arena_byte_offset;
    uint32_t arena_vertex_count;
} DK2MDrawMeshDeformedCommand;

// One static scene object in the native mirror. object_id is the guest-side
// scene pointer (stable within a session for static objects; reused only
// across epoch bumps). mesh_id matches MESH_REGISTER. world is row-major 3x4.
// center/radius is the object's bounding sphere (vec / f20 from the guest).
// Per-draw parameters the host needs to reconstruct a DRAW_MESH_DEFORMED-
// equivalent draw from the mirror registry alone (v17, 2026-07-24).
//
// Derivation (NOT guessed): DK2Metal.mm's DRAW_MESH_DEFORMED encode branch
// populates exactly one MeshDrawUniform per draw from the wire command --
// world0/1/2 (<- world), uvTransform (<- uv_scale_*/uv_offset_*), ambient
// (<- ambient_*), textureIndex (<- resolveTextureBinding(texture_id)), tint
// (<- tint), flags (<- flags), lightCount/lightIndices (<- light_count/
// light_indices) -- plus mesh_id/vertex_count for geometry lookup. Of those,
// DK2MSceneRegisterCommand already carried mesh_id, vertex_count, world and
// material_flags; this struct is precisely the REMAINDER. Filling it lets the
// host-side draw-list builder produce a full per-draw parameter tuple instead
// of a mesh-id-set-only signal (see roadmap-native.md, "РЕЗУЛЬТАТЫ шагов 1-3",
// Шаг 2's caveat).
//
// Cheap on the guest: every field is already a live local at the emit site in
// Obj57AD20.cpp (InlineTarget target / LightSelection lights / Vec3f ambient),
// immediately reused by the dk2::meshgpu::emitDeformed call on the next line --
// this is a widened memcpy of values in scope, not new per-object computation.
//
// LOG-ONLY / diagnostic: nothing on the host renders from these; the
// authoritative draw still comes from the guest's own DRAW_MESH_DEFORMED.
typedef struct DK2MSceneDrawParams {
    uint32_t texture_id;
    uint32_t tint;    // ARGB modulated over the lit colour
    float ambient_r, ambient_g, ambient_b;  // already normalised (guest /255)
    float uv_scale_u, uv_scale_v, uv_offset_u, uv_offset_v;
    uint32_t light_count;
    uint16_t light_indices[DK2M_MAX_LIGHTS_PER_DRAW];
} DK2MSceneDrawParams;

typedef struct DK2MSceneRegisterCommand {
    DK2MCommandHeader header;
    uint32_t scene_epoch;
    uint32_t object_id;
    uint32_t mesh_id;
    uint64_t signature;       // describe content hash (full 64-bit; mirrors use it for invalidation)
    uint32_t vertex_count;
    uint32_t material_flags;  // DK2MDrawMeshFlags-equivalent
    float world[12];
    float center[3];
    float radius;
    // Guest's own frustum-sphere cull verdict for this object (Phase 2), stamped
    // by recomputing Vec3f_static_sub_575D70 at register time from the SAME world
    // bounds + live camera the host receives. bit0 = visible, bit1 = fullyInside.
    // The host diffs its independent recompute against this to prove the ported
    // math + camera-state reconstruction agree bit-for-bit. LOG-ONLY.
    uint32_t guest_cull;
    // v17 additive tail: the per-draw parameters above. All-zero on reject-side
    // registrations (mesh_id == 0), which describe a guest-CULLED object that
    // never reached the draw path and therefore has no draw parameters at all.
    DK2MSceneDrawParams draw;
    // v18 additive tail (Native core Phase 1, Part A): where this object's
    // per-frame deformed float3 position array lives in the shared position
    // arena. arena_vertex_count == 0 means "no arena reference in this record"
    // -- the guest either had the arena disabled (flametal:
    // native_position_arena, default OFF), hit the per-slot cap, or this is a
    // reject-side registration with no geometry at all. When non-zero, the
    // array is arena_vertex_count * 3 floats at DK2M_ARENA_SLOT_OFFSET(
    // arena_slot) + arena_byte_offset in frame.bin.arena, valid for exactly as
    // long as the command slot of the same index is (i.e. until the guest
    // republishes that slot).
    //
    // NOT rendered from in this pass: the authoritative geometry is still the
    // DRAW_MESH_DEFORMED trailing payload. The host compares the two byte-for-
    // byte under DK2_ARENA_VERIFY; that comparison is what proves the host can
    // source per-object placement independently of the command stream.
    uint32_t arena_slot;
    uint32_t arena_byte_offset;
    uint32_t arena_vertex_count;
    // v19: DK2M_SCENE_OBJECT_* -- which EMITTER produced this registration.
    // Formerly `arena_reserved`; 0 still means STATIC, so the meaning of every
    // pre-v19 record is preserved exactly. This is NOT cosmetic bookkeeping:
    // the two kinds have different geometry contracts, and a consumer that
    // treats them alike is wrong.
    //
    //   STATIC   (Obj57AD20 drawEntryOnGpu): `world` is the IDENTITY matrix and
    //            the arena holds absolute WORLD-space positions.
    //   ANIMATED (CEngineAnimMesh drawAnimOnGpu): `world` is a REAL row-major
    //            3x4 instance transform (f10_matrix * scale, translation
    //            field_4) and the arena holds MODEL-space positions produced by
    //            this frame's animation interpolation. Reusing them without the
    //            transform places the object at the world origin.
    uint32_t object_kind;
    // v20 additive tail: cross-frame STABLE per-instance identity.
    //
    // `object_id` is NOT one: it is the address of a SceneObject2E, a slot in a
    // per-frame append-only array (SceneObject2EList_instance.arr), so the same
    // value describes a different object next frame. `mesh_id` is many-to-one
    // by construction. Both are fine for the per-frame consumers that exist
    // today (adjacency pairing, cull diff, arena reference) and useless for a
    // RETAINED registry, which is the whole point of this field.
    //
    // What the guest actually hashes (see MeshGpuEmit.h sceneInstanceKey):
    //   STATIC   FNV-1a over (SceneObject2E::mesh, f2C_, zeroOrM1, propsCount,
    //            surfhCount). `mesh` (+0x24) is the owning CEnginePrimitiveBase
    //            -- a heap object created via CPCEngineInterface::createStaticMesh
    //            at object-creation time and destroyed with the object, NOT
    //            per frame. `f2C_` (+0x2C) is the value the draw walk feeds to
    //            v___addRenderObj as its `mode`, which CEngineStaticMesh::
    //            fun_586150 (0x00586150) passes straight through to
    //            Obj57AD20::sub_57A9A0 as the sub-part entryIndex. `zeroOrM1`
    //            separates the two entries branch A of
    //            appendToSceneObject2EList emits for one sub-part.
    //            Deliberately EXCLUDED: surfh_x4 (changes with LOD) and
    //            drawFlags_x2 (branch B never writes slot 0, so it can hold a
    //            stale value from whichever object last used that array slot).
    //   ANIMATED the same, plus the sub-part's index-array pointer (stable,
    //            it points into the CAnimMeshResource, not into frame data).
    //            The animation/frame number is deliberately NOT hashed: that
    //            is exactly the per-frame STATE a retained registry wants to
    //            see change, not identity.
    //
    // Pointer-derived, so it is vulnerable to ABA (object freed, a new one
    // allocated at the same address). That is measured, not assumed: the host
    // counts "same key, different mesh_id/vertex_count/object_kind" as an
    // identity break, and within-frame duplicates as collisions. A retained
    // registry may only be built if both stay at zero.
    uint64_t instance_key;
} DK2MSceneRegisterCommand;

// DK2MSceneRegisterCommand::object_kind values (v19).
#define DK2M_SCENE_OBJECT_STATIC   0u
#define DK2M_SCENE_OBJECT_ANIMATED 1u

// guest_cull bit meanings. bit0/bit1 are the Phase 2 log-only cull verdict.
// bit2 is the Phase 3 signal that the guest was launched with
// flametal:native_scene_mirror_consume=true (only ever set when
// native_scene_mirror is ALSO on): it tells the host it MAY skip a draw whose
// OWN independently-recomputed cull verdict says "culled". Reusing a spare bit
// keeps the struct size (104) unchanged, so no host/guest re-verify is needed.
#define DK2M_GUEST_CULL_VISIBLE      0x1u  // bit0: guest frustum-sphere test passed
#define DK2M_GUEST_CULL_FULLY_INSIDE 0x2u  // bit1: sphere fully inside the frustum
#define DK2M_GUEST_CULL_CONSUME      0x4u  // bit2: Phase 3 host consumption requested

// Bumps the scene epoch (level-load / save-load / new game). The host drops
// its entire mirror registry on receipt.
typedef struct DK2MSceneResetCommand {
    DK2MCommandHeader header;
    uint32_t scene_epoch;
} DK2MSceneResetCommand;

// --- Native core Phase 1 (2026-07-24, arch round): scaffolding only ---
// Scene-emit-v2 pass kind, matching the guest's own subObjectIndex+1000/+2000
// convention in appendToSceneObject2EList (secondary/alt-blend pass and
// shadow-decal pass are separate SceneObject2EToDraw entries with their own
// surf-handle resolve today).
enum DK2MSceneEmitPassKind {
    DK2M_SCENE_EMIT_PASS_NORMAL = 0,
    DK2M_SCENE_EMIT_PASS_SECONDARY = 1,
    // NOT a leftover of the Metal shadow-decal path removed in v23: this names
    // the ENGINE's own shadow pass (a separate SceneObject2EToDraw entry with
    // f2C_ >= 0x7D0), which the legacy CPU shadows still go through.
    DK2M_SCENE_EMIT_PASS_SHADOW_DECAL = 2,
};

// One per-part material/texture descriptor. A DK2 mesh resource has 1..N
// MyScaledSurface parts, each independently textured/blended; folding these
// to one object-level material_flags (as DK2MSceneRegisterCommand does)
// loses information whenever propsCount > 1. texture_id is still resolved
// GUEST-SIDE (MyCESurfHandle/hash-list residency stays guest-owned in
// Phase 1); lod_distance/lod_texel_size are the RAW inputs to the guest's
// existing 1.0/0.5/0.25 mip-alternate thresholds, sent instead of a
// pre-resolved index so the host can eventually own the LOD decision.
typedef struct DK2MSceneEmitPartV2 {
    uint32_t texture_id;
    uint32_t material_flags;  // DK2MDrawMeshFlags-equivalent, PER PART
    uint16_t pass_kind;        // DK2MSceneEmitPassKind
    uint16_t sub_object_index; // guest subObjectIndex, for diff/debug only
    float uv_scale_u, uv_scale_v, uv_offset_u, uv_offset_v;
    uint32_t tint;  // ARGB
    float lod_distance;
    float lod_texel_size;
} DK2MSceneEmitPartV2;

// Fixed header of the extended per-object emit record; payload = this header
// followed by part_count x DK2MSceneEmitPartV2. anim_mode/arena_* describe
// the Part A redirect-allocation arena reference for deformed (animated)
// meshes -- 0/unused for static objects, whose geometry comes entirely from
// MESH_REGISTER. Scaffolding only: not yet emitted or consumed.
typedef struct DK2MSceneEmitV2Header {
    DK2MCommandHeader header;
    uint32_t scene_epoch;
    uint32_t object_id;
    uint32_t mesh_id;  // MESH_REGISTER key; 0 if geometry is inline (unused so far)
    float world[12];
    float center[3];
    float radius;
    uint32_t part_count;
    uint32_t anim_mode;          // 0 = static, 1 = deformed-in-arena
    uint32_t arena_slot;         // Part A redirect-allocation arena slot id
    uint32_t arena_byte_offset;  // offset of float3 position array in that slot
    uint32_t deformed_vertex_count;
    uint32_t light_count;
    uint16_t light_indices[DK2M_MAX_LIGHTS_PER_DRAW];
    float ambient_r, ambient_g, ambient_b;
} DK2MSceneEmitV2Header;
// Positions in frame pixels (the slot's width/height), top-left origin;
// color is straight (not premultiplied) RGBA, r in the low byte.
typedef struct DK2MUiVertex {
    float x, y;
    float u, v;
    uint32_t color;
} DK2MUiVertex;

typedef struct DK2MDrawUiCommand {
    DK2MCommandHeader header;
    uint32_t texture_id;     // TEXTURE_UPDATE id; 0 = plain white
    uint32_t vertex_count;
    uint32_t index_count;
    uint16_t clip_x, clip_y, clip_w, clip_h;  // frame pixels; clip_w == 0: no clip
} DK2MDrawUiCommand;
#pragma pack(pop)

#define DK2M_FILE_SIZE ((uint32_t)(sizeof(DK2MFileHeader) + DK2M_SLOT_COUNT * DK2M_SLOT_CAPACITY))
#define DK2M_SLOT_OFFSET(slot) ((uint32_t)(sizeof(DK2MFileHeader) + (slot) * DK2M_SLOT_CAPACITY))
#define DK2M_ARENA_FILE_SIZE \
    ((uint32_t)(sizeof(DK2MArenaHeader) + DK2M_SLOT_COUNT * DK2M_ARENA_SLOT_CAPACITY))
#define DK2M_ARENA_SLOT_OFFSET(slot) \
    ((uint32_t)(sizeof(DK2MArenaHeader) + (slot) * DK2M_ARENA_SLOT_CAPACITY))

#if defined(__cplusplus)
static_assert(sizeof(DK2MFrameSlot) == 40, "bridge slot layout changed");
static_assert(sizeof(DK2MInputEvent) == 8, "bridge input event layout changed");
static_assert(sizeof(DK2MInputState) == 596, "bridge input state layout changed");
static_assert(sizeof(DK2MFileHeader) == 764, "bridge header layout changed");
static_assert(sizeof(DK2MCommandHeader) == 8, "bridge command layout changed");
static_assert(sizeof(DK2MClearCommand) == 24, "bridge clear layout changed");
static_assert(sizeof(DK2MVertex1C) == 28, "DK2 Vertex1C layout changed");
static_assert(sizeof(DK2MVertex2C) == 44, "DK2 Vertex2C layout changed");
static_assert(sizeof(DK2MDrawIndexedCommand) == 24, "bridge draw layout changed");
static_assert(sizeof(DK2MTextureUpdateCommand) == 32, "bridge texture update layout changed");
static_assert(sizeof(DK2MClipRegisterCommand) == 40 && sizeof(DK2MTextureMapsCommand) == 40, "clip and surface map layouts changed (v25)");
static_assert(sizeof(DK2MTextureUpdateRectCommand) == 40,
              "bridge texture rect update layout changed");
static_assert(sizeof(DK2MSetTextureCommand) == 16, "bridge texture binding layout changed");
static_assert(sizeof(DK2MRenderStateCommand) == 16, "bridge render state layout changed");
static_assert(sizeof(DK2MTextureStageStateCommand) == 20,
              "bridge texture stage state layout changed");
static_assert(sizeof(DK2MCameraSetCommand) == 200, "bridge camera set layout changed");
static_assert(sizeof(DK2MSceneDrawParams) == 88, "bridge scene draw params layout changed");
// v21: 156 (the pre-v21 body) + 12 (the arena reference tail). This struct had
// no size assert before, which is precisely why its payload contract could be
// changed without a wire-visible tripwire -- it has one now. Note the host reads
// it with `>=`, so the assert plus DK2M_VERSION are the ONLY things standing
// between a size drift and a silently mis-sourced draw.
static_assert(sizeof(DK2MDrawMeshDeformedCommand) == 168,
              "bridge deformed draw layout changed");
// v18: 192 (v17 body) + 16 (Part A arena reference tail). A guest/host size
// drift is a COMPILE error here, never a silent wire corruption -- the host's
// SCENE_REGISTER readers compare view.size == sizeof(DK2MSceneRegisterCommand).
static_assert(sizeof(DK2MSceneRegisterCommand) == 216, "bridge scene register layout changed");
static_assert(sizeof(DK2MArenaHeader) == 128, "bridge position arena header layout changed");
static_assert(sizeof(DK2MSceneResetCommand) == 12, "bridge scene reset layout changed");
static_assert(sizeof(DK2MSceneEmitPartV2) == 40, "bridge scene emit v2 part layout changed");
static_assert(sizeof(DK2MSceneEmitV2Header) == 168,
              "bridge scene emit v2 header layout changed");
static_assert(sizeof(DK2MUiVertex) == 20, "bridge ui vertex layout changed");
static_assert(sizeof(DK2MDrawUiCommand) == 28, "bridge ui draw layout changed");
#endif

#endif
