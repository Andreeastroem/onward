// Gathering: regenerative sites, pickup lock, hive deposit (docs/gathering-sandbox.html).
#include <doctest/doctest.h>

#include "onward/scenarios.hpp"
#include "onward/world.hpp"

using namespace onward;

namespace {

Vec2 at(std::int32_t x_milli, std::int32_t y_milli) { return {Fixed::from_milli(x_milli), Fixed::from_milli(y_milli)}; }

UnitStats worker(std::int32_t capacity = 5) {
    UnitStats s = sandbox_worker_stats();
    s.acquire_range = Fixed::from_int(-100);
    s.carry_capacity = capacity;
    return s;
}

ResourceSite site_at(std::int32_t x_milli, std::int32_t y_milli, std::int32_t interval, std::int32_t amount, std::int32_t cap,
                     std::int32_t stock = 0) {
    ResourceSite s;
    s.pos = at(x_milli, y_milli);
    s.pulse_interval_ticks = interval;
    s.pulse_amount = amount;
    s.stock_cap = cap;
    s.stock = stock;
    return s;
}

}  // namespace

TEST_CASE("a site produces while held; a second team holding it shares it and it keeps producing") {
    World w;
    const SiteId sid = w.add_site(site_at(10000, 10000, 10, 4, 100));
    w.step_n(30);
    CHECK(w.sites()[0].stock == 0);
    CHECK(w.sites()[0].state == SiteState::Unoccupied);

    const UnitId a = w.add_unit(0, at(10000, 10000), worker());
    w.step_n(30);  // 3 pulses.
    CHECK(w.sites()[0].stock == 12);
    CHECK(w.sites()[0].state == SiteState::Producing);

    // G1: contest is a fight over the field, not a production lock.
    const UnitId b = w.add_unit(1, at(11000, 10000), worker());
    w.step_n(30);
    CHECK(w.sites()[0].stock == 24);
    CHECK(w.sites()[0].state == SiteState::Shared);
    (void)sid;
    (void)a;
    (void)b;
}

TEST_CASE("a full site stops producing") {
    World w;
    w.add_site(site_at(10000, 10000, 5, 10, 25));
    w.add_unit(0, at(10000, 10000), worker());
    w.step_n(40);
    CHECK(w.sites()[0].stock == 25);
    CHECK(w.sites()[0].state == SiteState::Full);
}

TEST_CASE("gather loop: pickup takes 7 ticks, biomass is credited only at the hive") {
    World w;
    w.add_hive(0, at(4000, 10000), Fixed::from_int(2));
    const SiteId sid = w.add_site(site_at(16000, 10000, 1000, 10, 50, 50));
    const UnitId id = w.add_unit(0, at(16000, 10000), worker(5));  // Already in the site.
    w.queue_command({OrderKind::Gather, {id}, {}, sid});
    w.step();
    CHECK(w.find(id)->gather_phase == GatherPhase::Picking);
    const std::int32_t lock_started = w.tick();
    while (w.find(id)->carried == 0) w.step();
    CHECK(w.tick() - lock_started == kPickupLockTicks);
    CHECK(w.find(id)->carried == 5);
    CHECK(w.sites()[0].stock == 45);
    CHECK(w.team_totals(0).credited == 0);
    CHECK(w.team_totals(0).in_transit == 5);

    for (int t = 0; t < 400 && w.team_totals(0).credited == 0; ++t) w.step();
    CHECK(w.team_totals(0).credited == 5);
    CHECK(w.team_totals(0).in_transit == 0);
    CHECK(w.find(id)->gather_phase == GatherPhase::ToSite);  // Heads back for more.
}

TEST_CASE("stock is reserved when a pickup starts: the closer unit wins, the other waits") {
    World w;
    w.add_hive(0, at(4000, 10000), Fixed::from_int(2));
    const SiteId sid = w.add_site(site_at(16000, 10000, 100000, 10, 5, 5));
    const UnitId far = w.add_unit(0, at(16000, 11200), worker(5));
    const UnitId near = w.add_unit(0, at(16000, 10100), worker(5));
    w.queue_command({OrderKind::Gather, {far, near}, {}, sid});
    w.step();
    CHECK(w.find(near)->gather_phase == GatherPhase::Picking);
    CHECK(w.find(far)->gather_phase == GatherPhase::ToSite);
    w.step_n(kPickupLockTicks);
    CHECK(w.find(near)->carried == 5);
    CHECK(w.find(far)->carried == 0);
}

TEST_CASE("only the team's own hive accepts a deposit") {
    World w;
    w.add_hive(1, at(4000, 10000), Fixed::from_int(2));  // Enemy hive, close.
    const SiteId sid = w.add_site(site_at(10000, 10000, 1000, 10, 50, 50));
    const UnitId id = w.add_unit(0, at(10000, 10000), worker(5));
    w.queue_command({OrderKind::Gather, {id}, {}, sid});
    w.step_n(200);
    CHECK(w.find(id)->carried == 5);
    CHECK(w.team_totals(0).credited == 0);
    CHECK(w.team_totals(1).credited == 0);
}

TEST_CASE("river route: workers cross a ford, keep the loop going and stay out of the water") {
    World w;
    load_gather_scenario(w, 8);
    const Fixed tol = Fixed::from_ratio(1, 50);
    bool clean = true;
    for (int t = 0; t < 120 * kTicksPerSecond; ++t) {
        w.step();
        for (const Unit& u : w.units()) {
            if (!(resolve_circle(w.nav(), u.pos, u.stats.radius - tol) == u.pos)) clean = false;
        }
    }
    CHECK(clean);
    const TeamTotals t = w.team_totals(0);
    CAPTURE(t.credited);
    CAPTURE(t.deposits);
    CHECK(t.deposits >= 8);
    CHECK(t.credited == t.deposits * 5);  // A pickup waits for a full load.
    CHECK(t.round_trips > 0);
}

TEST_CASE("worker assignment holds a site while the workers are away hauling") {
    World w;
    w.add_hive(0, at(4000, 10000), Fixed::from_int(2));
    const SiteId sid = w.add_site(site_at(30000, 10000, 10, 5, 1000));
    const UnitId id = w.add_unit(0, at(8000, 10000), worker());  // Far from the site.
    w.queue_command({OrderKind::Gather, {id}, {}, sid});
    w.step_n(50);
    CHECK(length(w.find(id)->pos - w.sites()[0].pos) > w.sites()[0].radius);  // Still walking.
    CHECK(w.sites()[0].state == SiteState::Producing);
    CHECK(w.sites()[0].stock == 25);
}

TEST_CASE("an enemy standing in a field shares it, and both sides draw from the same stock") {
    World w;
    w.add_hive(0, at(4000, 10000), Fixed::from_int(2));
    const SiteId sid = w.add_site(site_at(30000, 10000, 10, 5, 1000));
    UnitStats passive = worker();
    passive.speed_per_second = Fixed{};
    w.add_unit(1, at(30000, 10000), passive);  // Red stands in the site.
    w.step_n(20);
    CHECK(w.sites()[0].state == SiteState::Producing);  // Red alone holds it.
    const UnitId id = w.add_unit(0, at(8000, 10000), worker());
    w.queue_command({OrderKind::Gather, {id}, {}, sid});
    w.step_n(50);
    CHECK(w.sites()[0].state == SiteState::Shared);
    // Blue's worker takes from the stock Red's presence grew: shared pool, no ownership.
    w.step_n(400);
    CHECK(w.team_totals(0).credited > 0);
}

TEST_CASE("patches: cap and stock split evenly, and regrowth goes to the emptiest patch first") {
    World w;
    const SiteId sid = w.add_site(site_at(20000, 20000, 10, 3, 20, 7));
    CHECK(w.sites()[0].patches.size() == 1);  // Implicit whole-field patch.
    CHECK(w.sites()[0].patches[0].stock == 7);
    for (int i = 0; i < 3; ++i) w.add_patch(sid, at(18000 + 2000 * i, 20000), Fixed::from_ratio(3, 4));
    const auto& ps = w.sites()[0].patches;
    REQUIRE(ps.size() == 3);
    CHECK(ps[0].cap == 7);
    CHECK(ps[1].cap == 7);
    CHECK(ps[2].cap == 6);
    CHECK(ps[0].stock == 3);
    CHECK(ps[1].stock == 2);
    CHECK(ps[2].stock == 2);
    w.add_unit(0, at(20000, 20000), worker());
    w.step_n(10);  // One pulse of 3, one at a time to the emptiest: patch 1, patch 2, then patch 0.
    CHECK(w.sites()[0].stock == 10);
    CHECK(ps[0].stock == 4);
    CHECK(ps[1].stock == 3);
    CHECK(ps[2].stock == 3);
}

TEST_CASE("patches: workers spread over the patches that have stock instead of crowding one") {
    World w;
    w.add_hive(0, at(4000, 20000), Fixed::from_int(2));
    ResourceSite s = site_at(30000, 20000, 1000, 0, 40, 40);
    s.radius = Fixed::from_int(3);
    const SiteId sid = w.add_site(s);
    for (int i = 0; i < 4; ++i) w.add_patch(sid, at(28500 + 3000 * (i % 2), 18500 + 3000 * (i / 2)), Fixed::from_ratio(3, 4));
    std::vector<UnitId> ids;
    for (int i = 0; i < 8; ++i) ids.push_back(w.add_unit(0, at(10000, 17000 + 1000 * i), worker()));
    w.queue_command({OrderKind::Gather, ids, {}, sid});
    w.step_n(2);
    std::vector<int> per_patch(4, 0);
    for (const Unit& u : w.units()) {
        REQUIRE(u.gather_patch >= 0);
        ++per_patch[static_cast<std::size_t>(u.gather_patch)];
    }
    // 10 stock per patch = 2 loads of 5: two workers per patch.
    for (int n : per_patch) CHECK(n == 2);
}

TEST_CASE("G7: a gathering worker fights back against an enemy that hits it, then resumes") {
    World w;
    w.add_hive(0, at(4000, 10000), Fixed::from_int(2));
    const SiteId sid = w.add_site(site_at(30000, 10000, 10, 5, 100, 100));
    UnitStats fighter = worker();
    fighter.acquire_range = Fixed::from_int(6);
    const UnitId id = w.add_unit(0, at(16000, 10000), fighter);
    w.queue_command({OrderKind::Gather, {id}, {}, sid});
    w.step();
    UnitStats raider = sandbox_warrior_stats();
    raider.max_hp = 20;  // Dies to two worker hits.
    const UnitId r = w.add_unit(1, at(17500, 10000), raider);
    w.queue_command({OrderKind::Attack, {r}, {}, id});
    bool fought = false;
    for (int t = 0; t < 200 && w.find(r)->alive(); ++t) {
        w.step();
        fought = fought || w.find(id)->engaged == r;
    }
    CHECK(fought);
    CHECK_FALSE(w.find(r)->alive());
    REQUIRE(w.find(id)->alive());
    CHECK(w.find(id)->order == OrderKind::Gather);  // Still on the loop.
    for (int t = 0; t < 600 && w.team_totals(0).credited == 0; ++t) w.step();
    CHECK(w.team_totals(0).credited > 0);
}

TEST_CASE("G7: workers of two teams in the same field fight instead of harvesting side by side") {
    World w;
    w.add_hive(0, at(4000, 10000), Fixed::from_int(2));
    w.add_hive(1, at(56000, 10000), Fixed::from_int(2));
    const SiteId sid = w.add_site(site_at(30000, 10000, 10, 5, 100, 100));
    UnitStats fighter = worker();
    fighter.acquire_range = Fixed::from_int(6);
    const UnitId b = w.add_unit(0, at(26000, 10000), fighter);
    const UnitId r = w.add_unit(1, at(34000, 10000), fighter);
    w.queue_command({OrderKind::Gather, {b, r}, {}, sid});
    for (int t = 0; t < 400 && w.find(b)->alive() && w.find(r)->alive(); ++t) w.step();
    CHECK((!w.find(b)->alive() || !w.find(r)->alive()));
}

TEST_CASE("patches: nearby workers claim before far ones, and waiting workers spread over the field") {
    World w;
    load_gather_scenario(w, 8);  // Blue, across the river, with lower ids.
    w.add_hive(1, at(44000, 28000), Fixed::from_int(2));
    std::vector<UnitId> red;
    for (int j = 0; j < 8; ++j) red.push_back(w.add_unit(1, at(40000, 24150 + 1100 * j), worker()));
    w.queue_command({OrderKind::Gather, red, {}, 1});
    w.step_n(2);  // The field is empty: everyone waits.
    std::vector<int> per_patch(4, 0);
    for (UnitId id : red) {
        REQUIRE(w.find(id)->gather_patch >= 0);
        ++per_patch[static_cast<std::size_t>(w.find(id)->gather_patch)];
    }
    for (int n : per_patch) CHECK(n == 2);  // Not all at the nearest patch.

    // Once a patch has a full load, the Red worker beside it takes it, not a Blue one far away.
    for (int t = 0; t < 400 && w.team_totals(1).deposits == 0; ++t) w.step();
    CHECK(w.team_totals(1).deposits > 0);
    CHECK(w.team_totals(1).credited == w.team_totals(1).deposits * 5);  // Full loads only.
}
