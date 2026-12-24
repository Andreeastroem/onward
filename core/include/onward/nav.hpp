// Ground navigation: the terrain grid, flow fields and terrain collision.
//
// Rules come from docs/level-design.html (water is impassable for ground units) and the
// flow-field choice in docs/tech-stack-decision.html. Choices the specs do not make are
// listed in docs/movement-sandbox.html#movement-interpretations.
#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

#include "onward/fixed.hpp"

namespace onward {

inline constexpr std::int32_t kUnreachable = INT32_MAX;

// Square cells of one world unit. Cell (x, y) covers [x, x+1) x [y, y+1). Cells outside the
// map count as blocked, so the map edge is a wall.
struct NavGrid {
    std::int32_t width = 0;
    std::int32_t height = 0;
    std::vector<std::uint8_t> blocked;  // 1 = impassable (water, rock, structure footprint).

    // '#' or '~' = blocked, anything else = open. Rows top to bottom; all rows equal length.
    static NavGrid from_ascii(std::string_view rows);

    bool empty() const { return width <= 0 || height <= 0; }
    bool in_bounds(std::int32_t x, std::int32_t y) const { return x >= 0 && y >= 0 && x < width && y < height; }
    std::int32_t index(std::int32_t x, std::int32_t y) const { return y * width + x; }
    bool is_blocked(std::int32_t x, std::int32_t y) const {
        return !in_bounds(x, y) || blocked[static_cast<std::size_t>(index(x, y))] != 0;
    }
    bool blocked_at(Vec2 p) const { return is_blocked(cell_coord(p.x), cell_coord(p.y)); }
    // Floor of a world coordinate (arithmetic shift: floors negatives too).
    static std::int32_t cell_coord(Fixed v) { return static_cast<std::int32_t>(v.raw >> Fixed::kFracBits); }
    std::int32_t cell_of(Vec2 p) const { return index(cell_coord(p.x), cell_coord(p.y)); }
    Vec2 cell_centre(std::int32_t idx) const {
        const Fixed half = Fixed::from_ratio(1, 2);
        return {Fixed::from_int(idx % width) + half, Fixed::from_int(idx / width) + half};
    }
    // Nearest open cell to `idx` by breadth-first search (lowest index on ties); -1 if none.
    std::int32_t nearest_open(std::int32_t idx) const;
};

// Integration field toward a set of source cells (Dijkstra), plus the next cell to step to.
struct FlowField {
    std::vector<std::int32_t> cost;  // kUnreachable where no path exists.
    std::vector<std::int32_t> next;  // -1 at sources and unreachable cells.
};

// Step costs: 10 straight, 14 diagonal, plus kWallPenalty for entering a cell next to a
// blocked one. Diagonal steps never cut a blocked corner. Sources may be blocked cells
// (a structure footprint); the field then grows out of them into open cells only.
inline constexpr std::int32_t kStraightCost = 10;
inline constexpr std::int32_t kDiagonalCost = 14;
inline constexpr std::int32_t kWallPenalty = 6;
FlowField build_flow_field(const NavGrid& grid, const std::vector<std::int32_t>& sources);

// General form: each seed starts at its own cost (a seed whose cost another seed beats is just
// a normal cell), and cells marked in `closed` cannot be entered. `next` is -1 at seeds.
struct FieldSeed {
    std::int32_t cell;
    std::int32_t cost;
};
FlowField build_flow_field(const NavGrid& grid, const std::vector<FieldSeed>& seeds,
                           const std::vector<std::uint8_t>* closed);

// True when a circle of `radius` can travel in a straight line from a to b without touching
// a blocked cell (sampled every 1/4 unit along the centre line and both flanks).
bool segment_clear(const NavGrid& grid, Vec2 a, Vec2 b, Fixed radius);

// Pushes a circle out of every blocked cell it overlaps, visiting cells in index order.
Vec2 resolve_circle(const NavGrid& grid, Vec2 pos, Fixed radius);

}  // namespace onward
