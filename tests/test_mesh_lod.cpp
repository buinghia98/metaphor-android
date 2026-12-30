// The simplifier and the level choice of BB_MESH_LOD, on the host:
//   c++ -std=c++20 -O2 -Igpu/shadps4 tests/test_mesh_lod.cpp gpu/shadps4/video_core/renderer_vulkan/vk_mesh_simplify.cpp -o out/test_mesh_lod && out/test_mesh_lod
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>
#include <vector>

#include "video_core/renderer_vulkan/vk_mesh_lod_math.h"
#include "video_core/renderer_vulkan/vk_mesh_simplify.h"

using namespace BbMeshLod;

static int failed = 0;
#define CHECK(x) ((x) ? 0 : (++failed, std::printf("line %d: %s\n", __LINE__, #x)))

struct Model {
    std::vector<Position> points;
    std::vector<uint16_t> indices;
};

/// n x n cells, each with its own four points (welded by place in the simplifier).
static Model Sheet(int n) {
    Model m;
    for (int y = 0; y < n; ++y) {
        for (int x = 0; x < n; ++x) {
            const uint16_t first = uint16_t(m.points.size());
            for (const auto [dx, dy] : {std::pair{0, 0}, {1, 0}, {1, 1}, {0, 1}}) {
                m.points.push_back({float(x + dx), float(y + dy), 0.0f});
            }
            for (const int k : {0, 1, 2, 0, 2, 3}) m.indices.push_back(uint16_t(first + k));
        }
    }
    return m;
}

/// The signed area in the xy plane: the outline and the winding.
static float Area(const Model& m, const Level& level) {
    float area = 0;
    for (size_t t = 0; t < level.indices.size(); t += 3) {
        const auto &a = m.points[level.indices[t]], &b = m.points[level.indices[t + 1]],
                   &c = m.points[level.indices[t + 2]];
        const float signed_area = ((b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])) / 2;
        CHECK(signed_area > 0);
        area += signed_area;
    }
    return area;
}

int main() {
    Model sheet = Sheet(8);
    const Level flat = Simplify(sheet.points, sheet.indices, 0.1f);
    CHECK(flat.indices.size() <= 3 * 8);
    CHECK(std::fabs(Area(sheet, flat) - 64) < 1e-3f);
    CHECK(flat.error < 1e-3f);

    Model ridge = Sheet(4);
    for (auto& p : ridge.points) {
        if (p[0] == 2) p[2] = 3;
    }
    const Level kept = Simplify(ridge.points, ridge.indices, 0.2f);
    bool high = false;
    for (const auto i : kept.indices) high |= ridge.points[i][2] == 3;
    CHECK(high);

    // A heavy mesh as the game has them: dense terrain with split vertices along every cell
    // edge, 1 m cells, centimetre units, its vertices scattered in a large shared pool. At the
    // half texel of a shadow map (a few centimetres) it must lose most of its triangles, within
    // the error. (Levels made for a share of the mesh's radius began at 17 cm here: none fit.)
    Model terrain;
    for (int y = 0; y < 60; ++y) {
        for (int x = 0; x < 60; ++x) {
            const uint16_t first = uint16_t(terrain.points.size());
            for (const auto [dx, dy] : {std::pair{0, 0}, {1, 0}, {1, 1}, {0, 1}}) {
                const float px = 100.0f * (x + dx), py = 100.0f * (y + dy);
                terrain.points.push_back(
                    {px, py, 30 * std::sin(px / 900) * std::cos(py / 700)});
            }
            for (const int k : {0, 1, 2, 0, 2, 3}) terrain.indices.push_back(uint16_t(first + k));
        }
    }
    std::vector<Position> pool(65536, Position{1e6f, 1e6f, 1e6f}); // others' vertices, far away
    std::vector<uint16_t> in_pool;
    for (const uint16_t i : terrain.indices) in_pool.push_back(uint16_t(65535 - 4 * i));
    for (size_t i = 0; i < terrain.points.size(); ++i) pool[65535 - 4 * i] = terrain.points[i];
    const Compact compact = CompactIndices(in_pool);
    CHECK(compact.original.size() == terrain.points.size());
    std::vector<Position> mine;
    for (const uint16_t i : compact.original) mine.push_back(pool[i]);
    for (size_t i = 0; i < in_pool.size(); ++i) {
        CHECK(compact.original[compact.indices[i]] == in_pool[i]);
    }
    CHECK(Degenerate(mine, compact.indices) == 0);
    const auto levels = Levels(mine, compact.indices, 4.0f);
    CHECK(!levels.empty());
    size_t before = compact.indices.size(), best = before;
    for (const Level& level : levels) {
        CHECK(level.indices.size() * 20 <= before * 17 && level.indices.size() % 3 == 0);
        before = level.indices.size();
        if (level.error <= 4.0f) best = std::min(best, level.indices.size());
    }
    CHECK(best * 4 <= compact.indices.size()); // a quarter or less, at 4 cm
    const float error = 4;
    Model dome;
    dome.indices = terrain.indices;
    before = best;

    // Seams: a sheet whose right half has another texture position. No triangle may take a
    // point across the seam, and both halves still lose triangles.
    Model seamed = Sheet(8);
    std::vector<uint64_t> look(seamed.points.size());
    for (size_t i = 0; i < seamed.points.size(); ++i) look[i] = (i / 4) % 8 >= 3; // by cell
    const Level kept_seam = Simplify(seamed.points, seamed.indices, 0.1f, look);
    CHECK(kept_seam.indices.size() < seamed.indices.size() / 2);
    for (size_t t = 0; t < kept_seam.indices.size(); t += 3) {
        CHECK(look[kept_seam.indices[t]] == look[kept_seam.indices[t + 1]] &&
              look[kept_seam.indices[t]] == look[kept_seam.indices[t + 2]]);
    }
    const std::array<float, 2> limits{0.1f, 1.0f};
    CHECK(!Levels(seamed.points, seamed.indices, limits, look).empty());

    // Choice: a plain projection, 1024 texels per clip unit: a unit of the mesh is 1024 texels.
    BbGeom::Matrix m{};
    m[0][0] = 1; m[1][1] = 1; m[2][2] = 1; m[3][3] = 1;
    const BbGeom::Box box{{-0.5f, -0.5f, 0.2f}, {0.5f, 0.5f, 0.8f}};
    const float texels = TexelsPerUnit(m, box, 1024, 1024);
    CHECK(texels >= 1024 && texels <= 1024 * 1.5f);
    const std::vector<Level> three{{0.0001f}, {0.0003f}, {0.001f}};
    CHECK(Choose(three, texels, 0.5f) == 1);
    CHECK(Choose(three, texels, 0.05f) == -1);
    CHECK(Choose(three, texels / 1000, 0.5f) == 2);
    CHECK(Choose(three, INFINITY, 0.5f) == -1);

    // The near plane: a box that reaches it, or w <= 0, allows nothing.
    CHECK(Allowed(m, box, 960, 540, false, 0.5f) > 0);
    CHECK(Allowed(m, {{-0.5f, -0.5f, -0.1f}, {0.5f, 0.5f, 0.8f}}, 960, 540, false, 0.5f) == 0);
    BbGeom::Matrix behind = m;
    behind[3] = {0, 0, 1, -0.5f}; // w = z - 0.5: zero inside the box
    CHECK(Allowed(behind, box, 960, 540, false, 0.5f) == 0);
    CHECK(std::isinf(TexelsPerUnit(behind, box, 960, 540)));

    // A finer level at once, a coarser one only with a quarter to spare.
    CHECK(ChooseFrom(three, 0.0011f, 1) == 1);
    CHECK(ChooseFrom(three, 0.0013f, 1) == 2);
    CHECK(ChooseFrom(three, 0.0011f, 2) == 2);
    CHECK(ChooseFrom(three, 0.0002f, 2) == 0);

    // Judged by the measured error, or by the nominal limit with the guard: a level pulled with
    // 5 whose worst point is 15 off counts as 5 (1 pixel allowed, 4 guarded), one that is 40 off
    // as 10: not used where less than 10 is allowed.
    CHECK(Judged(15, 5, false, 0.25f) == 15);
    CHECK(Judged(15, 5, true, 0.25f) == 5);
    CHECK(Judged(40, 5, true, 0.25f) == 10);

    // Passes of one frame: the first draw decides for all from the frame before.
    MeshFrame mesh;
    CHECK(mesh.At(10, three) == -1); // never seen
    mesh.Need(0.01f);
    CHECK(mesh.At(10, three) == -1); // the frame's later passes: the same, whatever they need
    mesh.Need(0.002f);
    CHECK(mesh.At(11, three) == 2);
    mesh.Need(0);                    // a pass that keeps it whole, later in the frame
    CHECK(mesh.At(11, three) == 2);  // still the frame's one list
    CHECK(mesh.At(12, three) == -1); // whole the frame after
    CHECK(mesh.At(13, three) == 2);  // nothing of it could be seen: the coarsest
    CHECK(mesh.At(20, three) == -1); // frames between: whole

    std::printf("mesh lod: %s (terrain %zu -> %zu indices within %.0f cm)\n",
                failed ? "FAILED" : "ok", dome.indices.size(), before, double(error));
    return failed != 0;
}
