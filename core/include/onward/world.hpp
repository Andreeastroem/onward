// The deterministic combat world: units, orders, and the fixed 20 Hz tick.
//
// Rules implemented here come from docs/combat-spec.html. Where the spec is silent, the
// choice is recorded in docs/fight-sandbox.html#sandbox-interpretations and tagged
// "INTERPRETATION" in world.cpp so it is easy to find and change.
#pragma once

#include <cstdint>
#include <vector>

#include <map>

#include "onward/combat_rules.hpp"
#include "onward/fixed.hpp"
#include "onward/nav.hpp"

namespace onward {

// docs/technical-requirements.html#network-and-simulation-model: fixed tick at 20 Hz.
inline constexpr std::int32_t kTicksPerSecond = 20;

using UnitId = std::uint32_t;
inline constexpr UnitId kNoUnit = 0;  // Unit ids start at 1.

struct UnitStats {
    std::int32_t max_hp = 100;
    std::int32_t raw_damage = 10;
    DamageChannel damage_channel = DamageChannel::Physical;
    std::int32_t armor_physical = 0;
    std::int32_t armor_siege = 0;
    std::int32_t attack_interval_ticks = 20;  // Weapon cooldown between attacks.
    Fixed attack_range = Fixed::from_ratio(1, 2);   // Edge to edge, world units.
    Fixed acquire_range = Fixed::from_int(6);       // Edge to edge, world units.
    Fixed speed_per_second = Fixed::from_int(3);    // World units per second.
    Fixed radius = Fixed::from_ratio(1, 2);
    // 0 = melee: the hit lands on the attack tick. Above 0 = ranged: the attack fires a
    // visible projectile that always hits, and damage lands when it arrives.
    Fixed projectile_speed_per_second = Fixed{};
    // Biomass carried per trip (docs/economy-design.html#gatherer-roles: every unit can
    // gather; hauling strength differs by unit type). Placeholder default.
    std::int32_t carry_capacity = 5;
};

enum class OrderKind : std::uint8_t {
    Idle = 0,        // Holds position, auto-acquires enemies in acquire range.
    Move = 1,        // Goes to a point and ignores enemies.
    AttackMove = 2,  // Goes to a point, engaging enemies on the way.
    Attack = 3,      // Attacks one named enemy unit, overriding A-move heuristics.
    Gather = 4,      // Loops between a resource site and the nearest own hive; ignores enemies.
};

using SiteId = std::uint32_t;
using HiveId = std::uint32_t;

enum class GatherPhase : std::uint8_t { None = 0, ToSite = 1, Picking = 2, ToHive = 3 };

struct Unit {
    UnitId id = kNoUnit;
    std::uint8_t team = 0;
    UnitStats stats;
    Vec2 pos;
    std::int32_t hp = 0;

    OrderKind order = OrderKind::Idle;
    Vec2 order_point;              // Move / AttackMove destination.
    UnitId order_target = kNoUnit; // Attack order target.
    UnitId engaged = kNoUnit;      // Current combat target (from any order).
    UnitId last_attacker = kNoUnit;  // Enemy whose hit landed most recently (workers fight back).
    std::int32_t cooldown_ticks = 0;  // Ticks until the weapon is ready; 0 = ready.

    // Group arrival (N4): set when a Move / AttackMove ends. Arrived units are anchored against
    // moving friends with the same destination.
    bool arrived = false;
    // Arrival spot (N4): the move group of the unit's last Move / AttackMove order (0 = none)
    // and the index of the spot it claimed in that group (-1 = not claimed yet).
    std::uint32_t move_group = 0;
    std::int32_t slot = -1;
    // Stall rule: best distance to the current goal so far on this order (1/100 units), and
    // ticks since it last improved (-1 / 0 when not moving on a Move / AttackMove).
    std::int32_t best_cost = -1;
    std::int32_t stall_ticks = 0;
    // Where steering pointed this tick (debug view only; derived, not part of the state hash).
    Vec2 waypoint;
    // Distance to this tick's movement goal, or -1 when not moving on an order (recomputed
    // every tick before use; feeds right of way in separate_units).
    Fixed goal_dist = Fixed::from_int(-1);

    // Gathering (docs/economy-design.html#collection-and-logistics-rules).
    SiteId gather_site = 0;
    GatherPhase gather_phase = GatherPhase::None;
    std::int32_t gather_patch = -1;  // Patch index in the site being walked to or picked at.
    std::int32_t carried = 0;       // Biomass in transit, not credited until deposited.
    std::int32_t reserved = 0;      // Site stock reserved by the pickup in progress.
    std::int32_t lock_ticks = 0;    // Pickup lock remaining.
    std::int32_t last_deposit_tick = -1;

    // Telemetry: tick of the first damage taken; -1 until hit. Death tick; -1 while alive.
    std::int32_t first_damaged_tick = -1;
    std::int32_t death_tick = -1;

    bool alive() const { return hp > 0; }
    std::int32_t armor_vs(DamageChannel c) const {
        return c == DamageChannel::Siege ? stats.armor_siege : stats.armor_physical;
    }
};

struct Command {
    OrderKind kind = OrderKind::Idle;  // Idle acts as Stop.
    std::vector<UnitId> units;
    Vec2 point;
    UnitId target = kNoUnit;
};

// One arrival spot of a move group (N4): a point near the destination that one unit claims.
struct MoveSlot {
    Vec2 pos;
    Fixed key;               // Walking distance from the destination (rank: lower fills first).
    UnitId owner = kNoUnit;  // The unit that claimed it.
};

// The units given one Move / AttackMove command (per team) share a destination and a set of
// arrival spots, planned once when the command is applied.
struct MoveGroup {
    std::uint32_t id = 0;
    std::uint8_t team = 0;
    Vec2 point;
    std::vector<MoveSlot> slots;  // Ordered by key.
};

// One guaranteed hit landed this tick. Kept for viewers (contact feedback) and telemetry.
struct HitEvent {
    UnitId attacker = kNoUnit;
    UnitId target = kNoUnit;
    std::int32_t damage = 0;
    bool ranged = false;  // Landed by a projectile arriving, not by melee contact.
};

// A ranged attack in flight. It homes on its target and always hits unless the target
// dies first (docs/combat-spec.html#hit-resolution-and-friendly-fire).
struct Projectile {
    std::uint32_t id = 0;
    UnitId attacker = kNoUnit;
    std::uint8_t team = 0;
    UnitId target = kNoUnit;
    Vec2 pos;
    Fixed speed_per_tick;
    std::int32_t raw_damage = 0;
    DamageChannel channel = DamageChannel::Physical;
};

// How overlapping unit bodies are pushed apart (docs/fight-sandbox.html#collision-options).
enum class CollisionMode : std::uint8_t {
    Soft = 0,      // A: every overlapping pair is pushed apart by half the overlap each.
    Anchored = 1,  // B: a unit attacking a target in range is not pushed by units that are
                   // not; those take the whole overlap and slide around it.
};

// A regenerative economy site (docs/economy-design.html#regenerative-economy-sites): a field of
// patches (aphid colonies, feeding patches) that regrow biomass in pulses while some team holds
// the field. Biomass is picked up at a patch and must be carried home.
// INTERPRETATION (G1): Shared = more than one team holds the field; it keeps producing and the
// teams compete for the same stock (contest is a fight, not a production lock).
enum class SiteState : std::uint8_t { Unoccupied = 0, Producing = 1, Shared = 2, Full = 3 };

struct ResourcePatch {
    Vec2 pos;
    Fixed radius = Fixed::from_ratio(3, 4);
    std::int32_t stock = 0;
    std::int32_t reserved = 0;  // Stock promised to pickups in progress at this patch.
    std::int32_t cap = 0;
};

struct ResourceSite {
    SiteId id = 0;
    Vec2 pos;
    Fixed radius = Fixed::from_int(2);  // The field: standing inside it holds the site.
    std::int32_t pulse_interval_ticks = 40;
    std::int32_t pulse_amount = 10;     // Per pulse for the whole field, given to the emptiest patches.
    std::int32_t stock_cap = 60;        // Whole field, split evenly over the patches.
    std::int32_t stock = 0;             // Sum over the patches.
    std::int32_t reserved = 0;          // Sum over the patches.
    std::int32_t pulse_progress = 0;    // Producing ticks since the last pulse.
    SiteState state = SiteState::Unoccupied;
    // A new site has one patch covering the whole field; add_patch replaces it.
    std::vector<ResourcePatch> patches;
    bool implicit_patch = true;
};

// The colony core hive: the only final deposit point (docs/economy-design.html#drop-off-structures).
// Its footprint blocks ground movement.
struct Hive {
    HiveId id = 0;
    std::uint8_t team = 0;
    Vec2 pos;
    Fixed radius = Fixed::from_int(2);
    Fixed deposit_range = Fixed::from_ratio(1, 2);  // Edge to edge.
};

struct DepositEvent {
    UnitId unit = kNoUnit;
    HiveId hive = 0;
    std::int32_t amount = 0;
};

// Pickup lock from docs/economy-design.html#suggested-baseline-formulas: 0.35 s = 7 ticks.
inline constexpr std::int32_t kPickupLockTicks = 7;

struct TeamTotals {
    std::int32_t alive = 0;
    std::int32_t hp = 0;
    std::int64_t damage_dealt = 0;
    std::int32_t hits_landed = 0;
    std::int64_t credited = 0;       // Biomass deposited at a hive: the only spendable biomass.
    std::int32_t in_transit = 0;     // Carried by living units.
    std::int32_t deposits = 0;
    std::int64_t round_trip_ticks = 0;  // Sum over deposits after a unit's first one.
    std::int32_t round_trips = 0;
};

class World {
public:
    explicit World(std::uint32_t seed = 0);

    // Adding units is a setup step (map or scenario load), not a player command.
    UnitId add_unit(std::uint8_t team, Vec2 pos, const UnitStats& stats);
    void set_carry_capacity(UnitId id, std::int32_t capacity) {
        if (Unit* u = find_mut(id)) u->stats.carry_capacity = capacity < 0 ? 0 : capacity;
    }
    SiteId add_site(const ResourceSite& site);
    // Adds a patch to a site's field (the first call replaces the implicit whole-field patch).
    // Cap and stock are re-split evenly over the patches. Returns false for an unknown site.
    bool add_patch(SiteId site, Vec2 pos, Fixed radius);
    HiveId add_hive(std::uint8_t team, Vec2 pos, Fixed radius);

    // Replaces the terrain. An empty grid means an open, unbounded plane (straight-line
    // movement). Hive footprints are added on top. Units inside new walls are pushed out.
    void set_terrain(NavGrid terrain);
    const NavGrid& nav() const { return nav_; }
    // Integration field toward a world point (for debug views); builds it if needed.
    const FlowField* field_toward(Vec2 point);

    // Queued and applied at the start of the next tick, in submission order. This is the
    // input log that replays and the server re-simulate from.
    void queue_command(Command cmd);

    // A match rule, set before the first tick. Default Soft until I7 is decided.
    void set_collision_mode(CollisionMode m) { collision_ = m; }
    CollisionMode collision_mode() const { return collision_; }

    void step();
    void step_n(std::int32_t ticks);

    std::int32_t tick() const { return tick_; }
    std::uint32_t seed() const { return seed_; }
    const std::vector<Unit>& units() const { return units_; }
    const std::vector<MoveGroup>& move_groups() const { return groups_; }
    const Unit* find(UnitId id) const;
    const std::vector<HitEvent>& hits_this_tick() const { return hits_; }
    const std::vector<Projectile>& projectiles() const { return projectiles_; }
    const std::vector<ResourceSite>& sites() const { return sites_; }
    const std::vector<Hive>& hives() const { return hives_; }
    const std::vector<DepositEvent>& deposits_this_tick() const { return deposits_; }
    TeamTotals team_totals(std::uint8_t team) const;

    // FNV-1a 64 over the full simulation state in unit-id order. Two runs with the same
    // seed, setup and commands must produce the same hash on every platform.
    std::uint64_t state_hash() const;

private:
    Unit* find_mut(UnitId id);
    void apply_commands();
    void update_targets();
    void move_units();
    void separate_units();
    void fly_projectiles();
    void resolve_attacks();
    void resolve_terrain();
    void update_arrivals();
    void claim_slots();
    void plan_slots(MoveGroup& g, std::size_t count, Fixed radius);
    void assign_slots(MoveGroup& g);
    const MoveSlot* slot_of(const Unit& u) const;
    MoveGroup* group(std::uint32_t id);
    void update_economy();
    void rebuild_nav();
    void release_reservation(Unit& u);
    void target_patches();
    const Hive* home_hive(const Unit& u) const;
    ResourceSite* find_site(SiteId id);
    // Moves at most `max_step` toward `goal`, steering around terrain with a flow field.
    // `field_key` names the field (see field_for). Returns false when no path exists.
    bool steer(Unit& u, Vec2 goal, std::int64_t field_key, Fixed max_step, Vec2& out);
    const FlowField& field_for(std::int64_t key);
    std::int64_t cell_key(Vec2 p) const;
    void slide_movers(std::vector<Vec2>& next) const;
    std::vector<std::uint8_t> ghost_zone() const;
    static std::int64_t hive_key(HiveId id) { return (std::int64_t{1} << 40) | id; }
    bool in_attack_range(const Unit& a, const Unit& b) const;
    Fixed edge_distance(const Unit& a, const Unit& b) const;

    std::uint32_t seed_;
    CollisionMode collision_ = CollisionMode::Anchored;
    std::int32_t tick_ = 0;
    UnitId next_id_ = 1;
    std::vector<Unit> units_;  // Always sorted by id; dead units stay for telemetry.
    std::vector<Command> pending_;
    std::vector<HitEvent> hits_;
    std::vector<Projectile> projectiles_;  // In firing order.
    std::uint32_t next_projectile_id_ = 1;
    std::vector<std::int64_t> damage_by_team_;
    std::vector<std::int32_t> hits_by_team_;

    NavGrid terrain_;  // As set by the map.
    NavGrid nav_;      // Terrain plus structure footprints; what movement uses.
    // Flow fields are derived from nav_ and the key alone, so caching them cannot change
    // results. Fields unused for a tick are dropped.
    std::map<std::int64_t, FlowField> fields_;
    std::map<std::int64_t, bool> fields_used_;

    // Move groups with their arrival spots (N4); part of the state.
    std::vector<MoveGroup> groups_;  // Ordered by id.
    std::uint32_t next_group_id_ = 1;

    std::vector<ResourceSite> sites_;
    std::vector<Hive> hives_;
    std::vector<DepositEvent> deposits_;
    std::vector<std::int64_t> credited_by_team_;
    std::vector<std::int32_t> deposits_by_team_;
    std::vector<std::int64_t> trip_ticks_by_team_;
    std::vector<std::int32_t> trips_by_team_;
};

}  // namespace onward
