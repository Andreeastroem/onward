// Navigation: terrain grid, flow fields, steering around walls, swarms at corners and
// chokepoints, group arrival (docs/movement-sandbox.html).
#include <doctest/doctest.h>

#include "onward/nav.hpp"
#include "onward/scenarios.hpp"
#include "onward/world.hpp"

using namespace onward;

namespace {

Vec2 at(std::int32_t x_milli, std::int32_t y_milli) { return {Fixed::from_milli(x_milli), Fixed::from_milli(y_milli)}; }

UnitStats walker() {
    UnitStats s = sandbox_warrior_stats();
    s.acquire_range = Fixed::from_int(-100);  // Never fights.
    return s;
}

// True if any part of a living unit's body overlaps a blocked cell (small tolerance for
// fixed-point rounding).
bool any_in_wall(const World& w) {
    const Fixed tol = Fixed::from_ratio(1, 50);
    for (const Unit& u : w.units()) {
        if (!u.alive()) continue;
        if (!(resolve_circle(w.nav(), u.pos, u.stats.radius - tol) == u.pos)) return true;
    }
    return false;
}

bool all_idle(const World& w) {
    for (const Unit& u : w.units()) {
        if (u.alive() && u.order != OrderKind::Idle) return false;
    }
    return true;
}

}  // namespace

TEST_CASE("flow field: straight and diagonal costs, walls are walked around, corners are not cut") {
    const NavGrid g = NavGrid::from_ascii(
        "......\n"
        "......\n"
        "..#...\n"
        "......\n");
    const FlowField f = build_flow_field(g, {g.index(0, 0)});
    CHECK(f.cost[static_cast<std::size_t>(g.index(0, 0))] == 0);
    CHECK(f.next[static_cast<std::size_t>(g.index(0, 0))] == -1);
    CHECK(f.cost[static_cast<std::size_t>(g.index(2, 2))] == kUnreachable);
    // (3, 3) is diagonal to the wall at (2, 2); its cheapest step must not squeeze past it.
    const std::int32_t from = g.index(3, 3);
    const std::int32_t nxt = f.next[static_cast<std::size_t>(from)];
    CHECK(nxt != g.index(2, 2));
    CHECK(nxt >= 0);
    // A cell with no wall nearby: (5, 0) is 5 straight steps, some near the wall's ring.
    CHECK(f.cost[static_cast<std::size_t>(g.index(5, 0))] >= 5 * kStraightCost);
}

TEST_CASE("segment_clear and resolve_circle respect walls, and a 1-cell gap fits a 1-wide unit") {
    const NavGrid g = NavGrid::from_ascii(
        "#####\n"
        "#...#\n"
        "##.##\n"
        "#...#\n"
        "#####\n");
    const Fixed r = Fixed::from_ratio(1, 2);
    CHECK(segment_clear(g, at(2500, 1500), at(2500, 3500), r));    // Straight through the gap.
    CHECK_FALSE(segment_clear(g, at(1500, 1500), at(1500, 3500), r));  // Through the wall.
    const Vec2 out = resolve_circle(g, at(1300, 1500), r);  // Overlaps the left wall.
    CHECK(out.x >= Fixed::from_ratio(3, 2) - Fixed::from_ratio(1, 100));
}

TEST_CASE("a unit walks around a U-shaped wall to a goal behind it and never enters a wall") {
    World w;
    w.set_terrain(NavGrid::from_ascii(
        "....................\n"
        "....................\n"
        "......########......\n"
        ".............#......\n"
        ".............#......\n"
        ".............#......\n"
        "......########......\n"
        "....................\n"
        "....................\n"));
    const UnitId id = w.add_unit(0, at(9500, 4500), walker());  // Inside the U's mouth.
    w.queue_command({OrderKind::Move, {id}, at(17500, 4500), kNoUnit});
    w.step();  // Orders apply at the start of the next tick.
    bool clean = true;
    for (int t = 0; t < 400 && w.find(id)->order != OrderKind::Idle; ++t) {
        w.step();
        clean = clean && !any_in_wall(w);
    }
    CHECK(clean);
    CHECK(w.find(id)->order == OrderKind::Idle);
    CHECK(length(w.find(id)->pos - at(17500, 4500)) < Fixed::from_ratio(1, 10));
}

TEST_CASE("swarm turns a corner: 30 units take the corridor bend and all settle at the goal") {
    World w;
    load_corner_scenario(w, 30);
    w.step();
    bool clean = true;
    int t = 1;
    for (; t < 1200 && !all_idle(w); ++t) {
        w.step();
        clean = clean && !any_in_wall(w);
    }
    CAPTURE(t);
    CHECK(clean);
    CHECK(all_idle(w));
    // Path length is about 34 + 22 = 56 units at 6 units/s = 9.3 s; allow crowding.
    CHECK(t < 15 * kTicksPerSecond);
    for (const Unit& u : w.units()) {
        CHECK(u.pos.y < Fixed::from_int(16));  // Everyone made it up the vertical leg.
    }
}

TEST_CASE("chokepoint: 20 units file through a 1-cell gap") {
    World w;
    NavGrid g = NavGrid::from_ascii(
        "............#............\n"
        "............#............\n"
        "............#............\n"
        "............#............\n"
        "............#............\n"
        "............#............\n"
        ".........................\n"
        "............#............\n"
        "............#............\n"
        "............#............\n"
        "............#............\n"
        "............#............\n"
        "............#............\n");
    w.set_terrain(g);
    std::vector<UnitId> ids;
    for (int i = 0; i < 20; ++i) ids.push_back(w.add_unit(0, at(2500 + 1100 * (i / 5), 4500 + 1100 * (i % 5)), walker()));
    w.queue_command({OrderKind::Move, ids, at(20500, 6500), kNoUnit});
    w.step();
    bool clean = true;
    int t = 1;
    for (; t < 2000 && !all_idle(w); ++t) {
        w.step();
        clean = clean && !any_in_wall(w);
    }
    CAPTURE(t);
    CHECK(clean);
    CHECK(all_idle(w));
    for (const Unit& u : w.units()) CHECK(u.pos.x > Fixed::from_int(13));
}

TEST_CASE("orders into water go to the nearest open cell; an unreachable goal stops the unit") {
    World w;
    w.set_terrain(NavGrid::from_ascii(
        "..........\n"
        "..........\n"
        "....~~~~~~\n"
        "....~...~~\n"
        "....~~~~~~\n"));
    const UnitId a = w.add_unit(0, at(1500, 500), walker());
    w.queue_command({OrderKind::Move, {a}, at(5500, 2500), kNoUnit});  // In the water.
    w.step();
    const Vec2 dest = w.find(a)->order_point;
    CHECK_FALSE(w.nav().blocked_at(dest));
    w.step_n(200);
    CHECK(w.find(a)->order == OrderKind::Idle);
    CHECK(length(w.find(a)->pos - dest) < Fixed::from_ratio(1, 10));

    const UnitId b = w.add_unit(0, at(1500, 1500), walker());
    w.queue_command({OrderKind::Move, {b}, at(6500, 3500), kNoUnit});  // The enclosed pool.
    w.step_n(5);
    CHECK(w.find(b)->order == OrderKind::Idle);
}

TEST_CASE("group arrival: units sent to one point stop when they touch an arrived friend") {
    World w;  // Open plane, no terrain.
    std::vector<UnitId> ids;
    for (int i = 0; i < 12; ++i) ids.push_back(w.add_unit(0, at(2000 + 1200 * (i % 4), 2000 + 1200 * (i / 4)), walker()));
    w.queue_command({OrderKind::Move, ids, at(20000, 4000), kNoUnit});
    w.step();
    int t = 1;
    for (; t < 400 && !all_idle(w); ++t) w.step();
    CAPTURE(t);
    CHECK(all_idle(w));
    CHECK(t < 10 * kTicksPerSecond);
}

TEST_CASE("fill-in (N4): a group walks around an island below the goal instead of queueing behind it") {
    // The case from the N4 review: an island just below the corner scenario's goal at (37, 5).
    World w;
    load_corner_scenario(w, 30);
    NavGrid g = corner_map();
    for (std::int32_t y = 7; y <= 8; ++y) {
        for (std::int32_t x = 35; x <= 38; ++x) g.blocked[static_cast<std::size_t>(g.index(x, y))] = 1;
    }
    w.set_terrain(g);
    w.step();
    int t = 1;
    for (; t < 1600 && !all_idle(w); ++t) w.step();
    CAPTURE(t);
    REQUIRE(all_idle(w));

    const FlowField* f = w.field_toward(at(37000, 5000));
    REQUIRE(f);
    std::int32_t farthest = 0;
    int above = 0;
    for (const Unit& u : w.units()) {
        CHECK(u.arrived);
        farthest = std::max(farthest, f->cost[static_cast<std::size_t>(w.nav().cell_of(u.pos))]);
        if (u.pos.y < Fixed::from_int(7)) ++above;
    }
    CAPTURE(farthest);
    CAPTURE(above);
    // The old contact rule left a queue 19 cells of walking back; arrival spots keep it near 11.
    CHECK(farthest <= 120);
    // Most of the group reaches the open space at the goal's side of the island.
    CHECK(above >= 15);
}

TEST_CASE("fill-in (N4): a moving friend cannot push an arrived unit off its spot") {
    World w;  // Open plane, no terrain.
    const UnitId a = w.add_unit(0, at(10000, 10000), walker());
    w.queue_command({OrderKind::Move, {a}, at(10000, 10000), kNoUnit});
    w.step();
    REQUIRE(w.find(a)->arrived);
    // A friend sent to the same point walks straight into it.
    const UnitId b = w.add_unit(0, at(6000, 10000), walker());
    w.queue_command({OrderKind::Move, {b}, at(10000, 10000), kNoUnit});
    for (int t = 0; t < 100; ++t) w.step();
    CHECK(w.find(a)->pos == at(10000, 10000));
    CHECK(w.find(b)->arrived);
}

TEST_CASE("smooth arrival: units settling at a goal never jump and rarely flip direction") {
    // The 2026-12-19 jitter report: pushes between group-mates jumped units up to 0.7 units in
    // one tick (more than twice a step) and flipped them back and forth while the clump formed.
    // Arrival spots (N4) and the slide (N7) fixed it.
    for (int sc = 0; sc < 2; ++sc) {
        World w;
        if (sc == 0) {
            load_corner_scenario(w, 30);
        } else {
            NavGrid g;
            g.width = 48;
            g.height = 32;
            g.blocked.assign(48 * 32, 0);
            w.set_terrain(g);
            std::vector<UnitId> ids;
            for (int i = 0; i < 30; ++i) ids.push_back(w.add_unit(0, at(5000 + 1100 * (i / 6), 13000 + 1100 * (i % 6)), walker()));
            w.queue_command({OrderKind::Move, ids, at(36000, 16000), kNoUnit});
        }
        std::vector<Vec2> prev, last(w.units().size());
        for (const Unit& u : w.units()) prev.push_back(u.pos);
        Fixed worst;
        int flips = 0;
        for (int t = 0; t < 600; ++t) {
            w.step();
            for (std::size_t i = 0; i < w.units().size(); ++i) {
                const Vec2 d = w.units()[i].pos - prev[i];
                const Fixed len = length(d);
                worst = std::max(worst, len);
                if (len > Fixed::from_ratio(1, 20) && d.x * last[i].x + d.y * last[i].y < Fixed::from_ratio(-1, 10000)) ++flips;
                last[i] = d;
                prev[i] = w.units()[i].pos;
            }
        }
        const Fixed step = w.units()[0].stats.speed_per_second / kTicksPerSecond;
        CAPTURE(sc);
        CAPTURE(worst.raw);
        CAPTURE(flips);
        CHECK(worst < step * 13 / 10);  // Was 0.70 with a 0.30 step.
        CHECK(flips < 60);              // Was 443 (corner) and 610 (open); spots: 21 and 0.
    }
}

TEST_CASE("arrival spots: every unit ends on its own spot, whatever shape the group arrives in") {
    // The 2026-12-19 report: late units were walled out of spots inside the clump (spots were
    // packed too tight to slip between two settled neighbours) and stopped one spot short.
    for (int sc = 0; sc < 4; ++sc) {
        World w;
        NavGrid g;
        g.width = 48;
        g.height = 32;
        g.blocked.assign(48 * 32, 0);
        w.set_terrain(g);
        std::vector<UnitId> ids;
        if (sc == 3) {  // Up the corridor, then back down it.
            load_corner_scenario(w, 30);
            for (const Unit& u : w.units()) ids.push_back(u.id);
            w.step_n(400);
            w.queue_command({OrderKind::Move, ids, at(37000, 20000), kNoUnit});
        } else if (sc == 2) {  // Two blobs from opposite sides, one order.
            for (int i = 0; i < 15; ++i) ids.push_back(w.add_unit(0, at(5000 + 1100 * (i / 5), 13000 + 1100 * (i % 5)), walker()));
            for (int i = 0; i < 15; ++i) ids.push_back(w.add_unit(0, at(40000 + 1100 * (i / 5), 13000 + 1100 * (i % 5)), walker()));
            w.queue_command({OrderKind::Move, ids, at(24000, 16000), kNoUnit});
        } else {
            for (int i = 0; i < 30; ++i) ids.push_back(w.add_unit(0, at(5000 + 1100 * (i / 6), 13000 + 1100 * (i % 6)), walker()));
            w.queue_command({OrderKind::Move, ids, at(30000, 16000), kNoUnit});
            if (sc == 1) {  // Re-order the settled clump sideways.
                w.step_n(400);
                w.queue_command({OrderKind::Move, ids, at(30000, 6000), kNoUnit});
            }
        }
        w.step();
        int t = 1;
        for (; t < 1200 && !all_idle(w); ++t) w.step();
        int off = 0;
        for (const Unit& u : w.units()) {
            const MoveGroup* gr = nullptr;
            for (const MoveGroup& m : w.move_groups()) if (m.id == u.move_group) gr = &m;
            if (!gr || u.slot < 0 || length(gr->slots[static_cast<std::size_t>(u.slot)].pos - u.pos) > Fixed::from_ratio(3, 10)) ++off;
        }
        CAPTURE(sc);
        CAPTURE(t);
        CHECK(all_idle(w));
        CHECK(off == 0);
        CHECK(t < 10 * kTicksPerSecond);
    }
}
