// Behaviour tests for docs/combat-spec.html rules and the open interpretations in
// docs/fight-sandbox.html#sandbox-interpretations.
#include <doctest/doctest.h>

#include "onward/world.hpp"

using namespace onward;

namespace {

UnitStats stats(std::int32_t hp, std::int32_t dmg, std::int32_t armor, std::int32_t interval) {
    UnitStats s;
    s.max_hp = hp;
    s.raw_damage = dmg;
    s.armor_physical = armor;
    s.attack_interval_ticks = interval;
    s.attack_range = Fixed::from_ratio(1, 2);
    s.acquire_range = Fixed::from_int(6);
    s.speed_per_second = Fixed::from_int(3);
    s.radius = Fixed::from_ratio(1, 2);
    return s;
}

// A target that never fights back: it acquires nothing.
UnitStats dummy(std::int32_t hp, std::int32_t armor) {
    UnitStats s = stats(hp, 1, armor, 20);
    s.acquire_range = Fixed::from_int(-100);
    return s;
}

Vec2 at(std::int32_t x_milli, std::int32_t y_milli) { return {Fixed::from_milli(x_milli), Fixed::from_milli(y_milli)}; }

// Runs until the unit dies; returns the death tick or -1.
std::int32_t run_until_dead(World& w, UnitId id, std::int32_t max_ticks = 2000) {
    for (std::int32_t i = 0; i < max_ticks; ++i) {
        w.step();
        if (!w.find(id)->alive()) return w.find(id)->death_tick;
    }
    return -1;
}

}  // namespace

TEST_CASE("focus fire: first volley on contact, then one per interval") {
    struct Case { std::int32_t hp, raw, armor, attackers, interval; };
    const Case cases[] = {
        {100, 12, 4, 1, 12},  // 8 per hit, 13 hits, 13 volleys
        {100, 12, 4, 2, 12},  // 7 volleys
        {100, 12, 4, 4, 12},  // 4 volleys
        {60, 3, 5, 4, 15},    // floor: 1 per hit, 60 hits, 15 volleys
        {60, 10, 2, 2, 15},   // sandbox warrior pair vs one warrior: 4 volleys = 2.25 s
    };
    // Attackers sit 1.2 units from the target centre (0.2 edge gap, inside 0.5 range).
    const Vec2 offsets[] = {at(-1200, 0), at(1200, 0), at(0, -1200), at(0, 1200)};
    for (const Case& c : cases) {
        CAPTURE(c.hp);
        CAPTURE(c.attackers);
        World w;
        const UnitId target = w.add_unit(1, at(10000, 10000), dummy(c.hp, c.armor));
        std::vector<UnitId> ids;
        for (std::int32_t i = 0; i < c.attackers; ++i) {
            ids.push_back(w.add_unit(0, at(10000, 10000) + offsets[i], stats(50, c.raw, 0, c.interval)));
        }
        w.queue_command({OrderKind::Attack, ids, {}, target});

        const std::int32_t dmg = final_hit_damage(c.raw, c.armor);
        const std::int32_t hits = (c.hp + dmg - 1) / dmg;
        const std::int32_t volleys = (hits + c.attackers - 1) / c.attackers;
        // Orders apply on tick 1, so the first volley lands on tick 1 and the k-th on
        // tick 1 + (k - 1) x interval.
        CHECK(run_until_dead(w, target) == 1 + (volleys - 1) * c.interval);
    }
}

TEST_CASE("friendly fire is disabled") {
    World w;
    const UnitId a = w.add_unit(0, at(0, 0), stats(50, 10, 0, 10));
    const UnitId b = w.add_unit(0, at(1200, 0), stats(50, 10, 0, 10));
    w.queue_command({OrderKind::Attack, {a}, {}, b});  // Ignored: same team.
    w.step_n(200);
    CHECK(w.find(a)->hp == 50);
    CHECK(w.find(b)->hp == 50);
    CHECK(w.team_totals(0).hits_landed == 0);
}

TEST_CASE("idle units auto-acquire and the nearest enemy is chosen, lowest id on ties") {
    World w;
    const UnitId me = w.add_unit(0, at(0, 0), stats(500, 10, 0, 10));
    const UnitId far = w.add_unit(1, at(4000, 0), dummy(100, 0));
    const UnitId tie_low = w.add_unit(1, at(0, 3000), dummy(100, 0));
    const UnitId tie_high = w.add_unit(1, at(0, -3000), dummy(100, 0));
    (void)far;
    (void)tie_high;
    w.step();
    CHECK(w.find(me)->engaged == tie_low);
}

TEST_CASE("direct attack command overrides A-move target priorities") {
    World w;
    const UnitId me = w.add_unit(0, at(0, 0), stats(500, 10, 0, 10));
    const UnitId near_enemy = w.add_unit(1, at(1200, 0), dummy(100, 0));
    const UnitId far_enemy = w.add_unit(1, at(0, 5000), dummy(100, 0));
    w.queue_command({OrderKind::Attack, {me}, {}, far_enemy});
    const std::int32_t death = run_until_dead(w, far_enemy);
    CHECK(death > 0);
    CHECK(w.find(near_enemy)->hp == 100);  // Never touched while the attack order ran.
}

TEST_CASE("move orders ignore enemies; attack-move engages on the way") {
    SUBCASE("move") {
        World w;
        const UnitId me = w.add_unit(0, at(0, 0), stats(500, 10, 0, 10));
        const UnitId enemy = w.add_unit(1, at(5000, 1100), dummy(100, 0));
        // Destination is beyond acquire range of the enemy, so the idle unit does not chase it
        // after arriving.
        w.queue_command({OrderKind::Move, {me}, at(20000, 0), kNoUnit});
        w.step_n(150);
        CHECK(w.find(enemy)->hp == 100);
        CHECK(w.find(me)->pos == at(20000, 0));
        CHECK(w.find(me)->order == OrderKind::Idle);  // Arrived.
    }
    SUBCASE("attack-move") {
        World w;
        const UnitId me = w.add_unit(0, at(0, 0), stats(500, 10, 0, 10));
        const UnitId enemy = w.add_unit(1, at(5000, 1100), dummy(100, 0));
        w.queue_command({OrderKind::AttackMove, {me}, at(10000, 0), kNoUnit});
        CHECK(run_until_dead(w, enemy) > 0);
    }
}

TEST_CASE("hits in the same tick land simultaneously: an identical 1v1 is a mutual kill") {
    World w;
    const UnitId a = w.add_unit(0, at(0, 0), stats(40, 10, 0, 10));
    const UnitId b = w.add_unit(1, at(1200, 0), stats(40, 10, 0, 10));
    w.step_n(100);
    REQUIRE_FALSE(w.find(a)->alive());
    REQUIRE_FALSE(w.find(b)->alive());
    CHECK(w.find(a)->death_tick == 31);  // Hits on ticks 1, 11, 21, 31.
    CHECK(w.find(b)->death_tick == 31);
}

TEST_CASE("the weapon cooldown keeps running out of range (stutter-step)") {
    World w;
    const UnitId a = w.add_unit(0, at(0, 0), stats(500, 10, 0, 10));
    const UnitId target = w.add_unit(1, at(1200, 0), dummy(100, 0));
    w.queue_command({OrderKind::Attack, {a}, {}, target});
    w.step();  // Instant hit on contact.
    CHECK(w.find(target)->hp == 90);
    CHECK(w.find(a)->cooldown_ticks == 10);
    w.queue_command({OrderKind::Move, {a}, at(-5000, 0), kNoUnit});
    w.step_n(4);
    CHECK(w.find(a)->cooldown_ticks == 6);
    w.queue_command({OrderKind::Attack, {a}, {}, target});
    const std::int32_t walked_away_at = w.tick();
    while (w.find(target)->hp == 90) w.step();
    // Walking back takes as long as walking away (4 ticks), and the weapon was ready by
    // then, so the second hit lands on the first tick back in range or when the cooldown ends.
    CHECK(w.tick() - walked_away_at <= 6);
}

TEST_CASE("ranged attacks fire at once and land when the projectile arrives") {
    World w;
    UnitStats archer = stats(500, 10, 0, 40);
    archer.attack_range = Fixed::from_int(5);
    archer.projectile_speed_per_second = Fixed::from_int(10);  // 0.5 units per tick.
    const UnitId a = w.add_unit(0, at(0, 0), archer);
    const UnitId target = w.add_unit(1, at(5000, 0), dummy(100, 0));
    w.queue_command({OrderKind::Attack, {a}, {}, target});
    w.step();
    CHECK(w.projectiles().size() == 1);
    CHECK(w.find(target)->hp == 100);
    // Fired on tick 1 from 5 units away; moves 0.5 per tick from tick 2 and arrives once
    // 0.5 or less remains: ticks 2..10 cover 4.5 units, so the hit lands on tick 11.
    while (w.find(target)->first_damaged_tick < 0) w.step();
    CHECK(w.find(target)->first_damaged_tick == 11);
    REQUIRE(w.hits_this_tick().size() == 1);
    CHECK(w.hits_this_tick()[0].ranged);
    CHECK(w.projectiles().empty());
}

TEST_CASE("a projectile is lost if its target dies before it arrives") {
    World w;
    UnitStats archer = stats(500, 10, 0, 100);
    archer.attack_range = Fixed::from_int(8);
    archer.projectile_speed_per_second = Fixed::from_int(2);  // Slow: 0.1 units per tick.
    const UnitId a = w.add_unit(0, at(0, 0), archer);
    const UnitId target = w.add_unit(1, at(6000, 0), dummy(10, 0));
    const UnitId melee = w.add_unit(0, at(7200, 0), stats(500, 10, 0, 100));
    w.queue_command({OrderKind::Attack, {a}, {}, target});
    w.queue_command({OrderKind::Attack, {melee}, {}, target});
    w.step();  // Melee kills the 10 HP target on contact; the arrow is still in flight.
    CHECK_FALSE(w.find(target)->alive());
    w.step();
    CHECK(w.projectiles().empty());
    CHECK(w.team_totals(0).hits_landed == 1);
    (void)a;
}

TEST_CASE("stacked units are pushed apart") {
    World w;
    const UnitId a = w.add_unit(0, at(0, 0), stats(50, 10, 0, 10));
    const UnitId b = w.add_unit(0, at(0, 0), stats(50, 10, 0, 10));
    w.step_n(20);
    CHECK(length(w.find(b)->pos - w.find(a)->pos) >= Fixed::from_ratio(99, 100));
}

// Option B (fight-sandbox#collision-options): a friend walking through an attacking unit
// slides around it instead of shoving it off its target.
TEST_CASE("anchored collision: an attacking unit is not pushed by a passing friend") {
    for (CollisionMode mode : {CollisionMode::Soft, CollisionMode::Anchored}) {
        World w;
        w.set_collision_mode(mode);
        const UnitId front = w.add_unit(0, at(0, 0), stats(50, 1, 0, 10));
        w.add_unit(1, at(1200, 0), dummy(100000, 0));
        const UnitId walker = w.add_unit(0, at(-3000, 100), stats(50, 1, 0, 10));
        w.queue_command({OrderKind::Move, {walker}, at(-200, 100), kNoUnit});
        w.step_n(2);  // Front unit is attacking its in-range target.
        const Vec2 start = w.find(front)->pos;
        w.step_n(40);
        const Fixed moved = length(w.find(front)->pos - start);
        if (mode == CollisionMode::Soft) {
            CHECK(moved > Fixed::from_ratio(1, 10));
        } else {
            CHECK(moved.raw == 0);
            // The walker was pushed out of the front unit's body.
            CHECK(length(w.find(walker)->pos - w.find(front)->pos) >= Fixed::from_ratio(99, 100));
        }
    }
}
