#include "onward/nav.hpp"

#include <algorithm>
#include <functional>
#include <queue>
#include <utility>

namespace onward {

namespace {

// Neighbour order is part of the deterministic tie-break: N, E, S, W, then diagonals.
constexpr std::int32_t kDx[8] = {0, 1, 0, -1, 1, 1, -1, -1};
constexpr std::int32_t kDy[8] = {-1, 0, 1, 0, -1, 1, 1, -1};

bool near_wall(const NavGrid& g, std::int32_t x, std::int32_t y) {
    for (int k = 0; k < 8; ++k) {
        if (g.is_blocked(x + kDx[k], y + kDy[k])) return true;
    }
    return false;
}

// A diagonal step is legal only when both orthogonal cells it squeezes past are open.
bool step_legal(const NavGrid& g, std::int32_t x, std::int32_t y, int k) {
    if (k < 4) return true;
    return !g.is_blocked(x + kDx[k], y) && !g.is_blocked(x, y + kDy[k]);
}

}  // namespace

NavGrid NavGrid::from_ascii(std::string_view rows) {
    NavGrid g;
    std::vector<std::string_view> lines;
    std::size_t start = 0;
    while (start <= rows.size()) {
        std::size_t end = rows.find('\n', start);
        if (end == std::string_view::npos) end = rows.size();
        std::string_view line = rows.substr(start, end - start);
        if (!line.empty()) lines.push_back(line);
        start = end + 1;
    }
    if (lines.empty()) return g;
    g.width = static_cast<std::int32_t>(lines[0].size());
    g.height = static_cast<std::int32_t>(lines.size());
    g.blocked.assign(static_cast<std::size_t>(g.width * g.height), 0);
    for (std::int32_t y = 0; y < g.height; ++y) {
        for (std::int32_t x = 0; x < g.width && x < static_cast<std::int32_t>(lines[static_cast<std::size_t>(y)].size()); ++x) {
            const char c = lines[static_cast<std::size_t>(y)][static_cast<std::size_t>(x)];
            g.blocked[static_cast<std::size_t>(g.index(x, y))] = (c == '#' || c == '~') ? 1 : 0;
        }
    }
    return g;
}

std::int32_t NavGrid::nearest_open(std::int32_t idx) const {
    if (empty() || idx < 0 || idx >= width * height) return -1;
    if (!blocked[static_cast<std::size_t>(idx)]) return idx;
    std::vector<std::uint8_t> seen(blocked.size(), 0);
    std::vector<std::int32_t> frontier{idx};
    seen[static_cast<std::size_t>(idx)] = 1;
    while (!frontier.empty()) {
        std::vector<std::int32_t> next;
        std::int32_t best = -1;
        for (std::int32_t c : frontier) {
            const std::int32_t x = c % width, y = c / width;
            for (int k = 0; k < 4; ++k) {
                const std::int32_t nx = x + kDx[k], ny = y + kDy[k];
                if (!in_bounds(nx, ny)) continue;
                const std::int32_t n = index(nx, ny);
                if (seen[static_cast<std::size_t>(n)]) continue;
                seen[static_cast<std::size_t>(n)] = 1;
                if (!blocked[static_cast<std::size_t>(n)] && (best < 0 || n < best)) best = n;
                next.push_back(n);
            }
        }
        if (best >= 0) return best;
        frontier.swap(next);
    }
    return -1;
}

FlowField build_flow_field(const NavGrid& g, const std::vector<std::int32_t>& sources) {
    std::vector<FieldSeed> seeds;
    seeds.reserve(sources.size());
    for (std::int32_t s : sources) seeds.push_back({s, 0});
    return build_flow_field(g, seeds, nullptr);
}

FlowField build_flow_field(const NavGrid& g, const std::vector<FieldSeed>& seeds,
                           const std::vector<std::uint8_t>* closed) {
    const std::size_t n = static_cast<std::size_t>(g.width * g.height);
    FlowField f;
    f.cost.assign(n, kUnreachable);
    f.next.assign(n, -1);
    std::vector<std::int32_t> seed_cost(n, kUnreachable);
    using Item = std::pair<std::int32_t, std::int32_t>;  // (cost, cell): total order, deterministic.
    std::priority_queue<Item, std::vector<Item>, std::greater<Item>> open;
    for (const FieldSeed& s : seeds) {
        if (s.cell < 0 || s.cell >= static_cast<std::int32_t>(n)) continue;
        const std::size_t i = static_cast<std::size_t>(s.cell);
        if (s.cost >= f.cost[i]) continue;
        f.cost[i] = s.cost;
        seed_cost[i] = s.cost;
        open.push({s.cost, s.cell});
    }
    while (!open.empty()) {
        const auto [c, cell] = open.top();
        open.pop();
        if (c != f.cost[static_cast<std::size_t>(cell)]) continue;
        const std::int32_t x = cell % g.width, y = cell / g.width;
        for (int k = 0; k < 8; ++k) {
            const std::int32_t nx = x + kDx[k], ny = y + kDy[k];
            if (g.is_blocked(nx, ny) || !step_legal(g, x, y, k)) continue;
            if (closed && (*closed)[static_cast<std::size_t>(g.index(nx, ny))]) continue;
            const std::int32_t step = (k < 4 ? kStraightCost : kDiagonalCost) + (near_wall(g, nx, ny) ? kWallPenalty : 0);
            const std::int32_t nc = c + step;
            const std::size_t ni = static_cast<std::size_t>(g.index(nx, ny));
            if (nc < f.cost[ni]) {
                f.cost[ni] = nc;
                open.push({nc, static_cast<std::int32_t>(ni)});
            }
        }
    }
    // Next cell: the neighbour that lies on a cheapest path (lowest cost + step, first in
    // neighbour order on ties). The step is legal in reverse because legality is symmetric.
    for (std::int32_t cell = 0; cell < static_cast<std::int32_t>(n); ++cell) {
        const std::int32_t c = f.cost[static_cast<std::size_t>(cell)];
        if (c == kUnreachable || c == seed_cost[static_cast<std::size_t>(cell)]) continue;  // Seeds stop.
        const std::int32_t x = cell % g.width, y = cell / g.width;
        std::int32_t best = -1;
        std::int64_t best_total = 0;
        for (int k = 0; k < 8; ++k) {
            const std::int32_t nx = x + kDx[k], ny = y + kDy[k];
            if (!g.in_bounds(nx, ny) || !step_legal(g, x, y, k)) continue;
            const std::int32_t nc = f.cost[static_cast<std::size_t>(g.index(nx, ny))];
            if (nc == kUnreachable) continue;
            const std::int64_t total = static_cast<std::int64_t>(nc) + (k < 4 ? kStraightCost : kDiagonalCost);
            if (best < 0 || total < best_total) {
                best = g.index(nx, ny);
                best_total = total;
            }
        }
        f.next[static_cast<std::size_t>(cell)] = best;
    }
    return f;
}

bool segment_clear(const NavGrid& g, Vec2 a, Vec2 b, Fixed radius) {
    if (g.empty()) return true;
    const Vec2 d = b - a;
    const Fixed len = length(d);
    if (len.raw == 0) return !g.blocked_at(a);
    // Flank offset slightly inside the radius so a unit can pass a gap exactly its width.
    const Fixed flank = radius * 9 / 10;
    const Vec2 perp = {(-d.y) * flank / len, d.x * flank / len};
    const std::int64_t samples = (len * 4).raw / Fixed::kOne + 1;
    for (std::int64_t k = 0; k <= samples; ++k) {
        const Vec2 p = {a.x + d.x * k / samples, a.y + d.y * k / samples};
        if (g.blocked_at(p) || g.blocked_at(p + perp) || g.blocked_at(p - perp)) return false;
    }
    return true;
}

Vec2 resolve_circle(const NavGrid& g, Vec2 pos, Fixed radius) {
    if (g.empty()) return pos;
    const Fixed one = Fixed::from_int(1);
    const Fixed r_sq = radius * radius;
    for (int pass = 0; pass < 2; ++pass) {
        const std::int32_t x0 = NavGrid::cell_coord(pos.x - radius), x1 = NavGrid::cell_coord(pos.x + radius);
        const std::int32_t y0 = NavGrid::cell_coord(pos.y - radius), y1 = NavGrid::cell_coord(pos.y + radius);
        for (std::int32_t cy = y0; cy <= y1; ++cy) {
            for (std::int32_t cx = x0; cx <= x1; ++cx) {
                if (!g.is_blocked(cx, cy)) continue;
                const Fixed left = Fixed::from_int(cx), top = Fixed::from_int(cy);
                const Vec2 closest = {std::clamp(pos.x, left, left + one), std::clamp(pos.y, top, top + one)};
                const Vec2 d = pos - closest;
                const Fixed dsq = length_sq(d);
                if (dsq >= r_sq) continue;
                const Fixed dist = fsqrt(dsq);
                if (dist.raw == 0) {
                    // Centre inside the cell: leave by the nearest side (left, right, top, bottom on ties).
                    const Fixed to_l = pos.x - left, to_r = left + one - pos.x;
                    const Fixed to_t = pos.y - top, to_b = top + one - pos.y;
                    const Fixed m = std::min({to_l, to_r, to_t, to_b});
                    if (m == to_l) pos.x = left - radius;
                    else if (m == to_r) pos.x = left + one + radius;
                    else if (m == to_t) pos.y = top - radius;
                    else pos.y = top + one + radius;
                    continue;
                }
                const Fixed push = radius - dist;
                pos += Vec2{d.x * push / dist, d.y * push / dist};
            }
        }
    }
    return pos;
}

}  // namespace onward
