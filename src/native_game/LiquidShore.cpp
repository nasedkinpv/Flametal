#include "LiquidShore.h"

#include "dk2_render/FrameProtocol.h"
#include "dk2_render/TerrainBackdrop.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace native_game {

// The top (least z: up is -z) of one tile's bed pieces at the tile's own
// lattice points, from the triangles the pieces are drawn with.
void LiquidShore::sample(const std::vector<MeshPiece>& pieces, int tileX, int tileY, std::vector<float>& top) {
    const int n = cells_ + 1;
    top.assign(std::size_t(n) * n, dk2::render::kNoBed);
    scratch_.clear();
    std::uint32_t commands = 0;
    for (const MeshPiece& p : pieces) models_.emitMesh(p.mesh, p.x, p.y, p.z, p.yaw, scratch_, commands);
    std::size_t off = 0;
    for (std::uint32_t c = 0; c < commands && scratch_.size() - off >= sizeof(DK2MCommandHeader); ++c) {
        DK2MCommandHeader header;
        std::memcpy(&header, scratch_.data() + off, sizeof header);
        if (header.size < sizeof header || header.size > scratch_.size() - off) break;
        if (header.type == DK2M_COMMAND_DRAW_MESH_INLINE && header.size >= sizeof(DK2MDrawMeshInlineCommand)) {
            DK2MDrawMeshInlineCommand draw;
            std::memcpy(&draw, scratch_.data() + off, sizeof draw);
            const std::uint8_t* vertices = scratch_.data() + off + sizeof draw;
            const std::uint8_t* indices = vertices + std::size_t(draw.vertex_count) * sizeof(DK2MMeshVertex);
            if (sizeof draw + std::size_t(draw.vertex_count) * sizeof(DK2MMeshVertex) + std::size_t(draw.index_count) * 2 > header.size) break;
            for (std::uint32_t i = 0; i + 2 < draw.index_count; i += 3) {
                float p[3][3];  // in lattice steps from the tile's corner; z as it is
                for (int k = 0; k < 3; ++k) {
                    std::uint16_t index;
                    std::memcpy(&index, indices + std::size_t(i + k) * 2, 2);
                    if (index >= draw.vertex_count) { p[k][0] = p[k][1] = p[k][2] = 0; continue; }
                    std::memcpy(p[k], vertices + std::size_t(index) * sizeof(DK2MMeshVertex), sizeof p[k]);
                    p[k][0] = (p[k][0] - float(tileX)) * float(cells_);
                    p[k][1] = (p[k][1] - float(tileY)) * float(cells_);
                }
                const float area = (p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) - (p[2][0] - p[0][0]) * (p[1][1] - p[0][1]);
                if (std::abs(area) < 1e-6f) continue;  // edge-on from above: no top of its own
                const int x0 = std::max(int(std::ceil(std::min({p[0][0], p[1][0], p[2][0]}) - 0.02f)), 0);
                const int x1 = std::min(int(std::floor(std::max({p[0][0], p[1][0], p[2][0]}) + 0.02f)), cells_);
                const int y0 = std::max(int(std::ceil(std::min({p[0][1], p[1][1], p[2][1]}) - 0.02f)), 0);
                const int y1 = std::min(int(std::floor(std::max({p[0][1], p[1][1], p[2][1]}) + 0.02f)), cells_);
                for (int y = y0; y <= y1; ++y)
                    for (int x = x0; x <= x1; ++x) {
                        // The point's weights in the triangle; a little outside still counts (points on a shared edge).
                        const float a = ((p[1][0] - float(x)) * (p[2][1] - float(y)) - (p[2][0] - float(x)) * (p[1][1] - float(y))) / area;
                        const float b = ((p[2][0] - float(x)) * (p[0][1] - float(y)) - (p[0][0] - float(x)) * (p[2][1] - float(y))) / area;
                        const float g = 1.0f - a - b;
                        if (a < -0.02f || b < -0.02f || g < -0.02f) continue;
                        float& z = top[std::size_t(y) * n + x];
                        z = std::min(z, a * p[0][2] + b * p[1][2] + g * p[2][2]);
                    }
            }
        }
        off += header.size;
    }
}

void LiquidShore::update(const dk2::game::World& world) {
    const int cells = layer_.liquidBedCells();
    bool fresh = world.width != width_ || world.height != height_ || cells != cells_ || terrain_.size() != world.tiles.size();
    if (!fresh) {
        bool changed = false;
        for (std::size_t i = 0; i < world.tiles.size() && !changed; ++i) changed = terrain_[i] != world.tiles[i].terrain;
        if (!changed) return;
    }
    width_ = world.width;
    height_ = world.height;
    cells_ = cells;
    terrain_.resize(world.tiles.size());
    for (std::size_t i = 0; i < world.tiles.size(); ++i) terrain_[i] = world.tiles[i].terrain;
    if (fresh) {
        pieces_.assign(world.tiles.size(), {});
        top_.assign(world.tiles.size(), {});
    }
    std::vector<MeshPiece> beds;
    buildLiquidBeds(world, defs_, rules_, balance_, beds);
    std::vector<std::vector<MeshPiece>> byTile(world.tiles.size());
    for (MeshPiece& p : beds)
        if (world.inside(int(p.x), int(p.y))) byTile[std::size_t(int(p.y)) * world.width + int(p.x)].push_back(std::move(p));
    int x0 = world.width, y0 = world.height, x1 = -1, y1 = -1;
    for (std::size_t t = 0; t < byTile.size(); ++t) {
        if (!fresh && byTile[t] == pieces_[t]) continue;
        const int x = int(t % world.width), y = int(t / world.width);
        pieces_[t] = std::move(byTile[t]);
        if (pieces_[t].empty()) top_[t].clear();
        else sample(pieces_[t], x, y, top_[t]);
        x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y);
    }
    if (x1 < x0) return;
    // The map's lattice: a point on a tile's border takes the higher of the tiles' own.
    const int n = cells_ + 1, latticeW = width_ * cells_ + 1, latticeH = height_ * cells_ + 1;
    std::vector<float> lattice(std::size_t(latticeW) * latticeH, dk2::render::kNoBed);
    for (std::size_t t = 0; t < top_.size(); ++t) {
        if (top_[t].empty()) continue;
        const int tx = int(t % world.width) * cells_, ty = int(t / world.width) * cells_;
        for (int j = 0; j < n; ++j)
            for (int i = 0; i < n; ++i) {
                float& z = lattice[std::size_t(ty + j) * latticeW + tx + i];
                z = std::min(z, top_[t][std::size_t(j) * n + i]);
            }
    }
    layer_.setLiquidBeds(std::move(lattice), x0, y0, x1, y1);
}

}  // namespace native_game
