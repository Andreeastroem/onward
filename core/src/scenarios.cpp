#include "onward/scenarios.hpp"

#include <algorithm>
#include <vector>

namespace onward {

UnitStats sandbox_warrior_stats() {
    UnitStats s;
    s.max_hp = 60;
    s.raw_damage = 10;
    s.armor_physical = 2;
    s.attack_interval_ticks = 15;  // 0.75 s
    s.attack_range = Fixed::from_ratio(3, 10);
    s.acquire_range = Fixed::from_int(6);
    s.speed_per_second = Fixed::from_int(6);  // 5.5 to 6.5 felt right in the sandboxes.
    s.radius = Fixed::from_ratio(1, 2);
    return s;
}

void load_mirror_scenario(World& world, std::int32_t per_side) {
    const UnitStats stats = sandbox_warrior_stats();
    const Fixed spacing = Fixed::from_ratio(6, 5);  // 1.2 units between centres.
    const Fixed left = Fixed::from_int(16);
    const Fixed right = Fixed::from_int(32);
    std::vector<UnitId> team0;
    std::vector<UnitId> team1;
    for (std::int32_t i = 0; i < per_side; ++i) {
        const Fixed y = Fixed::from_int(4) + spacing * i;
        team0.push_back(world.add_unit(0, {left, y}, stats));
        team1.push_back(world.add_unit(1, {right, y}, stats));
    }
    const Fixed mid_y = Fixed::from_int(4) + spacing * (per_side - 1) / 2;
    world.queue_command({OrderKind::AttackMove, team0, {right, mid_y}, kNoUnit});
    world.queue_command({OrderKind::AttackMove, team1, {left, mid_y}, kNoUnit});
}

UnitStats sandbox_worker_stats() {
    UnitStats s = sandbox_warrior_stats();
    s.carry_capacity = 5;
    return s;
}

namespace {
NavGrid filled_map(std::int32_t w, std::int32_t h, std::uint8_t value) {
    NavGrid g;
    g.width = w;
    g.height = h;
    g.blocked.assign(static_cast<std::size_t>(w * h), value);
    return g;
}
void set_rect(NavGrid& g, std::int32_t x0, std::int32_t y0, std::int32_t x1, std::int32_t y1, std::uint8_t v) {
    for (std::int32_t y = y0; y <= y1; ++y)
        for (std::int32_t x = x0; x <= x1; ++x)
            if (g.in_bounds(x, y)) g.blocked[static_cast<std::size_t>(g.index(x, y))] = v;
}
}  // namespace

NavGrid corner_map() {
    NavGrid g = filled_map(48, 32, 1);
    set_rect(g, 2, 22, 40, 28, 0);  // Bottom leg.
    set_rect(g, 34, 2, 40, 28, 0);  // Right leg.
    return g;
}

void load_corner_scenario(World& world, std::int32_t count) {
    world.set_terrain(corner_map());
    const UnitStats stats = sandbox_warrior_stats();
    const Fixed gap = Fixed::from_ratio(11, 10);
    std::vector<UnitId> ids;
    for (std::int32_t i = 0; i < std::min(count, 40); ++i) {
        ids.push_back(world.add_unit(0, {Fixed::from_ratio(7, 2) + gap * (i / 5), Fixed::from_ratio(47, 2) + gap * (i % 5)}, stats));
    }
    world.queue_command({OrderKind::Move, ids, {Fixed::from_int(37), Fixed::from_int(5)}, kNoUnit});
}

NavGrid river_map() {
    NavGrid g = filled_map(48, 32, 0);
    set_rect(g, 22, 0, 25, 31, 1);
    set_rect(g, 22, 5, 25, 8, 0);    // North ford.
    set_rect(g, 22, 23, 25, 26, 0);  // South ford.
    return g;
}

void load_gather_scenario(World& world, std::int32_t count) {
    world.set_terrain(river_map());
    world.add_hive(0, {Fixed::from_int(6), Fixed::from_int(16)}, Fixed::from_int(2));
    ResourceSite site;
    site.pos = {Fixed::from_int(40), Fixed::from_int(16)};
    site.radius = Fixed::from_int(3);
    const SiteId sid = world.add_site(site);
    // A field of four patches, 1.5 units off the centre diagonally, clockwise from top left
    // (the order the gathering sandbox page uses).
    const Fixed off = Fixed::from_ratio(3, 2);
    const Vec2 ring[4] = {{-off, -off}, {off, -off}, {off, off}, {-off, off}};
    for (const Vec2& d : ring) world.add_patch(sid, site.pos + d, Fixed::from_ratio(3, 4));
    const UnitStats stats = sandbox_worker_stats();
    const Fixed gap = Fixed::from_ratio(11, 10);
    std::vector<UnitId> ids;
    for (std::int32_t i = 0; i < count; ++i) {
        ids.push_back(world.add_unit(0, {Fixed::from_int(10) + gap * (i / 8), Fixed::from_int(12) + gap * (i % 8)}, stats));
    }
    world.queue_command({OrderKind::Gather, ids, {}, sid});
}

}  // namespace onward
