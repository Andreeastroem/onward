#include "onward/onward_c.h"

#include <cstdio>
#include <utility>
#include <vector>

#include "onward/scenarios.hpp"
#include "onward/version.hpp"
#include "onward/world.hpp"

struct OnwardWorld {
    explicit OnwardWorld(std::uint32_t seed) : world(seed) {}
    onward::World world;
    std::vector<std::int32_t> unit_rows;
    std::vector<std::int32_t> hit_rows;
    std::vector<std::int32_t> projectile_rows;
    std::vector<std::int32_t> site_rows;
    std::vector<std::int32_t> patch_rows;
    std::vector<std::int32_t> slot_rows;
    std::vector<std::int32_t> hive_rows;
    std::vector<std::int32_t> deposit_rows;
    std::vector<std::int32_t> field_rows;
    char hash_hex[17] = {};
};

namespace {
std::int32_t clamp_team(std::int32_t team) { return team < 0 ? 0 : (team > 255 ? 255 : team); }
}  // namespace

extern "C" {

const char* onward_version(void) { return onward::kVersionString; }
int32_t onward_ticks_per_second(void) { return onward::kTicksPerSecond; }
int32_t onward_unit_stride(void) { return ONWARD_UNIT_STRIDE; }
int32_t onward_hit_stride(void) { return ONWARD_HIT_STRIDE; }
int32_t onward_projectile_stride(void) { return ONWARD_PROJECTILE_STRIDE; }
int32_t onward_site_stride(void) { return ONWARD_SITE_STRIDE; }
int32_t onward_patch_stride(void) { return ONWARD_PATCH_STRIDE; }
int32_t onward_slot_stride(void) { return ONWARD_SLOT_STRIDE; }
int32_t onward_hive_stride(void) { return ONWARD_HIVE_STRIDE; }
int32_t onward_deposit_stride(void) { return ONWARD_DEPOSIT_STRIDE; }

int32_t onward_final_hit_damage(int32_t raw_hit_damage, int32_t flat_armor) {
    return onward::final_hit_damage(raw_hit_damage, flat_armor);
}

OnwardWorld* onward_world_create(uint32_t seed) { return new OnwardWorld(seed); }
void onward_world_destroy(OnwardWorld* w) { delete w; }

void onward_set_collision_mode(OnwardWorld* w, int32_t mode) {
    w->world.set_collision_mode(mode == ONWARD_COLLISION_ANCHORED ? onward::CollisionMode::Anchored
                                                                  : onward::CollisionMode::Soft);
}

uint32_t onward_add_unit(OnwardWorld* w, int32_t team, int32_t x_milli, int32_t y_milli,
                         int32_t max_hp, int32_t raw_damage, int32_t armor,
                         int32_t attack_interval_ticks, int32_t attack_range_milli,
                         int32_t acquire_range_milli, int32_t speed_milli_per_second,
                         int32_t radius_milli, int32_t projectile_speed_milli_per_second) {
    using onward::Fixed;
    onward::UnitStats s;
    s.max_hp = max_hp;
    s.raw_damage = raw_damage;
    s.armor_physical = armor;
    s.attack_interval_ticks = attack_interval_ticks;
    s.attack_range = Fixed::from_milli(attack_range_milli);
    s.acquire_range = Fixed::from_milli(acquire_range_milli);
    s.speed_per_second = Fixed::from_milli(speed_milli_per_second);
    s.radius = Fixed::from_milli(radius_milli);
    s.projectile_speed_per_second = Fixed::from_milli(projectile_speed_milli_per_second);
    return w->world.add_unit(static_cast<std::uint8_t>(clamp_team(team)),
                             {Fixed::from_milli(x_milli), Fixed::from_milli(y_milli)}, s);
}

void onward_set_carry_capacity(OnwardWorld* w, uint32_t unit_id, int32_t capacity) {
    w->world.set_carry_capacity(unit_id, capacity);
}

void onward_set_terrain(OnwardWorld* w, int32_t width, int32_t height, const uint8_t* cells) {
    onward::NavGrid g;
    if (width > 0 && height > 0 && cells) {
        g.width = width;
        g.height = height;
        g.blocked.assign(cells, cells + static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
        for (auto& b : g.blocked) b = b ? 1 : 0;
    }
    w->world.set_terrain(std::move(g));
}

const int32_t* onward_flow_field_view(OnwardWorld* w, int32_t x_milli, int32_t y_milli) {
    const onward::FlowField* f =
        w->world.field_toward({onward::Fixed::from_milli(x_milli), onward::Fixed::from_milli(y_milli)});
    if (!f) return nullptr;
    w->field_rows.resize(f->cost.size());
    for (std::size_t i = 0; i < f->cost.size(); ++i) {
        w->field_rows[i] = f->cost[i] == onward::kUnreachable ? -1 : f->cost[i];
    }
    return w->field_rows.data();
}

uint32_t onward_add_site(OnwardWorld* w, int32_t x_milli, int32_t y_milli, int32_t radius_milli,
                         int32_t pulse_interval_ticks, int32_t pulse_amount, int32_t stock_cap,
                         int32_t initial_stock) {
    onward::ResourceSite s;
    s.pos = {onward::Fixed::from_milli(x_milli), onward::Fixed::from_milli(y_milli)};
    s.radius = onward::Fixed::from_milli(radius_milli);
    s.pulse_interval_ticks = pulse_interval_ticks;
    s.pulse_amount = pulse_amount;
    s.stock_cap = stock_cap;
    s.stock = initial_stock;
    return w->world.add_site(s);
}

int32_t onward_add_patch(OnwardWorld* w, uint32_t site, int32_t x_milli, int32_t y_milli, int32_t radius_milli) {
    if (!w->world.add_patch(site, {onward::Fixed::from_milli(x_milli), onward::Fixed::from_milli(y_milli)},
                            onward::Fixed::from_milli(radius_milli))) {
        return 0;
    }
    return static_cast<int32_t>(w->world.sites()[site - 1].patches.size());
}

uint32_t onward_add_hive(OnwardWorld* w, int32_t team, int32_t x_milli, int32_t y_milli, int32_t radius_milli) {
    return w->world.add_hive(static_cast<std::uint8_t>(clamp_team(team)),
                             {onward::Fixed::from_milli(x_milli), onward::Fixed::from_milli(y_milli)},
                             onward::Fixed::from_milli(radius_milli));
}

void onward_command(OnwardWorld* w, int32_t order, const uint32_t* unit_ids, int32_t count,
                    int32_t x_milli, int32_t y_milli, uint32_t target) {
    if (order < ONWARD_ORDER_STOP || order > ONWARD_ORDER_GATHER || count <= 0) return;
    onward::Command cmd;
    cmd.kind = static_cast<onward::OrderKind>(order);
    cmd.units.assign(unit_ids, unit_ids + count);
    cmd.point = {onward::Fixed::from_milli(x_milli), onward::Fixed::from_milli(y_milli)};
    cmd.target = target;
    w->world.queue_command(std::move(cmd));
}

void onward_step(OnwardWorld* w, int32_t ticks) { w->world.step_n(ticks); }
int32_t onward_tick(const OnwardWorld* w) { return w->world.tick(); }

int32_t onward_unit_count(const OnwardWorld* w) { return static_cast<int32_t>(w->world.units().size()); }

const int32_t* onward_units_view(OnwardWorld* w) {
    const auto& units = w->world.units();
    w->unit_rows.assign(units.size() * ONWARD_UNIT_STRIDE, 0);
    std::int32_t* row = w->unit_rows.data();
    for (const onward::Unit& u : units) {
        row[ONWARD_UNIT_ID] = static_cast<std::int32_t>(u.id);
        row[ONWARD_UNIT_TEAM] = u.team;
        row[ONWARD_UNIT_X_MILLI] = static_cast<std::int32_t>(u.pos.x.to_milli());
        row[ONWARD_UNIT_Y_MILLI] = static_cast<std::int32_t>(u.pos.y.to_milli());
        row[ONWARD_UNIT_HP] = u.hp;
        row[ONWARD_UNIT_MAX_HP] = u.stats.max_hp;
        row[ONWARD_UNIT_ORDER] = static_cast<std::int32_t>(u.order);
        row[ONWARD_UNIT_ENGAGED] = static_cast<std::int32_t>(u.engaged);
        row[ONWARD_UNIT_COOLDOWN_TICKS] = u.cooldown_ticks;
        row[ONWARD_UNIT_ATTACK_INTERVAL_TICKS] = u.stats.attack_interval_ticks;
        row[ONWARD_UNIT_RADIUS_MILLI] = static_cast<std::int32_t>(u.stats.radius.to_milli());
        row[ONWARD_UNIT_FIRST_DAMAGED_TICK] = u.first_damaged_tick;
        row[ONWARD_UNIT_DEATH_TICK] = u.death_tick;
        row[ONWARD_UNIT_CARRIED] = u.carried;
        row[ONWARD_UNIT_CARRY_CAPACITY] = u.stats.carry_capacity;
        row[ONWARD_UNIT_GATHER_PHASE] = static_cast<std::int32_t>(u.gather_phase);
        row[ONWARD_UNIT_WAYPOINT_X_MILLI] = static_cast<std::int32_t>(u.waypoint.x.to_milli());
        row[ONWARD_UNIT_WAYPOINT_Y_MILLI] = static_cast<std::int32_t>(u.waypoint.y.to_milli());
        row[ONWARD_UNIT_ARRIVED] = u.arrived ? 1 : 0;
        row += ONWARD_UNIT_STRIDE;
    }
    return w->unit_rows.data();
}

int32_t onward_hit_count(const OnwardWorld* w) { return static_cast<int32_t>(w->world.hits_this_tick().size()); }

const int32_t* onward_hits_view(OnwardWorld* w) {
    const auto& hits = w->world.hits_this_tick();
    w->hit_rows.assign(hits.size() * ONWARD_HIT_STRIDE + 1, 0);  // +1: never hand out a null view.
    std::int32_t* row = w->hit_rows.data();
    for (const onward::HitEvent& h : hits) {
        row[ONWARD_HIT_ATTACKER] = static_cast<std::int32_t>(h.attacker);
        row[ONWARD_HIT_TARGET] = static_cast<std::int32_t>(h.target);
        row[ONWARD_HIT_DAMAGE] = h.damage;
        row[ONWARD_HIT_RANGED] = h.ranged ? 1 : 0;
        row += ONWARD_HIT_STRIDE;
    }
    return w->hit_rows.data();
}

int32_t onward_projectile_count(const OnwardWorld* w) {
    return static_cast<int32_t>(w->world.projectiles().size());
}

const int32_t* onward_projectiles_view(OnwardWorld* w) {
    const auto& ps = w->world.projectiles();
    w->projectile_rows.assign(ps.size() * ONWARD_PROJECTILE_STRIDE + 1, 0);
    std::int32_t* row = w->projectile_rows.data();
    for (const onward::Projectile& p : ps) {
        row[ONWARD_PROJECTILE_ID] = static_cast<std::int32_t>(p.id);
        row[ONWARD_PROJECTILE_TEAM] = p.team;
        row[ONWARD_PROJECTILE_X_MILLI] = static_cast<std::int32_t>(p.pos.x.to_milli());
        row[ONWARD_PROJECTILE_Y_MILLI] = static_cast<std::int32_t>(p.pos.y.to_milli());
        row[ONWARD_PROJECTILE_TARGET] = static_cast<std::int32_t>(p.target);
        row += ONWARD_PROJECTILE_STRIDE;
    }
    return w->projectile_rows.data();
}

int32_t onward_site_count(const OnwardWorld* w) { return static_cast<int32_t>(w->world.sites().size()); }

const int32_t* onward_sites_view(OnwardWorld* w) {
    const auto& sites = w->world.sites();
    w->site_rows.assign(sites.size() * ONWARD_SITE_STRIDE + 1, 0);
    std::int32_t* row = w->site_rows.data();
    for (const onward::ResourceSite& s : sites) {
        row[ONWARD_SITE_ID] = static_cast<std::int32_t>(s.id);
        row[ONWARD_SITE_X_MILLI] = static_cast<std::int32_t>(s.pos.x.to_milli());
        row[ONWARD_SITE_Y_MILLI] = static_cast<std::int32_t>(s.pos.y.to_milli());
        row[ONWARD_SITE_RADIUS_MILLI] = static_cast<std::int32_t>(s.radius.to_milli());
        row[ONWARD_SITE_STOCK] = s.stock;
        row[ONWARD_SITE_RESERVED] = s.reserved;
        row[ONWARD_SITE_CAP] = s.stock_cap;
        row[ONWARD_SITE_STATE] = static_cast<std::int32_t>(s.state);
        row[ONWARD_SITE_PULSE_PROGRESS] = s.pulse_progress;
        row[ONWARD_SITE_PULSE_INTERVAL] = s.pulse_interval_ticks;
        row += ONWARD_SITE_STRIDE;
    }
    return w->site_rows.data();
}

int32_t onward_patch_count(const OnwardWorld* w) {
    std::size_t n = 0;
    for (const onward::ResourceSite& s : w->world.sites()) n += s.patches.size();
    return static_cast<int32_t>(n);
}

const int32_t* onward_patches_view(OnwardWorld* w) {
    w->patch_rows.assign(static_cast<std::size_t>(onward_patch_count(w)) * ONWARD_PATCH_STRIDE + 1, 0);
    std::int32_t* row = w->patch_rows.data();
    for (const onward::ResourceSite& s : w->world.sites()) {
        std::int32_t i = 0;
        for (const onward::ResourcePatch& p : s.patches) {
            row[ONWARD_PATCH_SITE] = static_cast<std::int32_t>(s.id);
            row[ONWARD_PATCH_INDEX] = i++;
            row[ONWARD_PATCH_X_MILLI] = static_cast<std::int32_t>(p.pos.x.to_milli());
            row[ONWARD_PATCH_Y_MILLI] = static_cast<std::int32_t>(p.pos.y.to_milli());
            row[ONWARD_PATCH_RADIUS_MILLI] = static_cast<std::int32_t>(p.radius.to_milli());
            row[ONWARD_PATCH_STOCK] = p.stock;
            row[ONWARD_PATCH_RESERVED] = p.reserved;
            row[ONWARD_PATCH_CAP] = p.cap;
            row += ONWARD_PATCH_STRIDE;
        }
    }
    return w->patch_rows.data();
}

int32_t onward_slot_count(const OnwardWorld* w) {
    std::size_t n = 0;
    for (const onward::MoveGroup& g : w->world.move_groups()) n += g.slots.size();
    return static_cast<int32_t>(n);
}

const int32_t* onward_slots_view(OnwardWorld* w) {
    w->slot_rows.assign(static_cast<std::size_t>(onward_slot_count(w)) * ONWARD_SLOT_STRIDE + 1, 0);
    std::int32_t* row = w->slot_rows.data();
    for (const onward::MoveGroup& g : w->world.move_groups()) {
        for (const onward::MoveSlot& sl : g.slots) {
            row[ONWARD_SLOT_GROUP] = static_cast<std::int32_t>(g.id);
            row[ONWARD_SLOT_X_MILLI] = static_cast<std::int32_t>(sl.pos.x.to_milli());
            row[ONWARD_SLOT_Y_MILLI] = static_cast<std::int32_t>(sl.pos.y.to_milli());
            row[ONWARD_SLOT_OWNER] = static_cast<std::int32_t>(sl.owner);
            row += ONWARD_SLOT_STRIDE;
        }
    }
    return w->slot_rows.data();
}

int32_t onward_hive_count(const OnwardWorld* w) { return static_cast<int32_t>(w->world.hives().size()); }

const int32_t* onward_hives_view(OnwardWorld* w) {
    const auto& hives = w->world.hives();
    w->hive_rows.assign(hives.size() * ONWARD_HIVE_STRIDE + 1, 0);
    std::int32_t* row = w->hive_rows.data();
    for (const onward::Hive& h : hives) {
        row[ONWARD_HIVE_ID] = static_cast<std::int32_t>(h.id);
        row[ONWARD_HIVE_TEAM] = h.team;
        row[ONWARD_HIVE_X_MILLI] = static_cast<std::int32_t>(h.pos.x.to_milli());
        row[ONWARD_HIVE_Y_MILLI] = static_cast<std::int32_t>(h.pos.y.to_milli());
        row[ONWARD_HIVE_RADIUS_MILLI] = static_cast<std::int32_t>(h.radius.to_milli());
        row[ONWARD_HIVE_DEPOSIT_RANGE_MILLI] = static_cast<std::int32_t>(h.deposit_range.to_milli());
        row += ONWARD_HIVE_STRIDE;
    }
    return w->hive_rows.data();
}

int32_t onward_deposit_count(const OnwardWorld* w) {
    return static_cast<int32_t>(w->world.deposits_this_tick().size());
}

const int32_t* onward_deposits_view(OnwardWorld* w) {
    const auto& ds = w->world.deposits_this_tick();
    w->deposit_rows.assign(ds.size() * ONWARD_DEPOSIT_STRIDE + 1, 0);
    std::int32_t* row = w->deposit_rows.data();
    for (const onward::DepositEvent& d : ds) {
        row[ONWARD_DEPOSIT_UNIT] = static_cast<std::int32_t>(d.unit);
        row[ONWARD_DEPOSIT_HIVE] = static_cast<std::int32_t>(d.hive);
        row[ONWARD_DEPOSIT_AMOUNT] = d.amount;
        row += ONWARD_DEPOSIT_STRIDE;
    }
    return w->deposit_rows.data();
}

int32_t onward_team_credited(const OnwardWorld* w, int32_t team) {
    return static_cast<int32_t>(w->world.team_totals(static_cast<std::uint8_t>(clamp_team(team))).credited);
}
int32_t onward_team_in_transit(const OnwardWorld* w, int32_t team) {
    return w->world.team_totals(static_cast<std::uint8_t>(clamp_team(team))).in_transit;
}
int32_t onward_team_deposits(const OnwardWorld* w, int32_t team) {
    return w->world.team_totals(static_cast<std::uint8_t>(clamp_team(team))).deposits;
}
int32_t onward_team_round_trip_ticks(const OnwardWorld* w, int32_t team) {
    return static_cast<int32_t>(w->world.team_totals(static_cast<std::uint8_t>(clamp_team(team))).round_trip_ticks);
}
int32_t onward_team_round_trips(const OnwardWorld* w, int32_t team) {
    return w->world.team_totals(static_cast<std::uint8_t>(clamp_team(team))).round_trips;
}

int32_t onward_team_alive(const OnwardWorld* w, int32_t team) {
    return w->world.team_totals(static_cast<std::uint8_t>(clamp_team(team))).alive;
}
int32_t onward_team_hp(const OnwardWorld* w, int32_t team) {
    return w->world.team_totals(static_cast<std::uint8_t>(clamp_team(team))).hp;
}
int32_t onward_team_damage_dealt(const OnwardWorld* w, int32_t team) {
    return static_cast<int32_t>(w->world.team_totals(static_cast<std::uint8_t>(clamp_team(team))).damage_dealt);
}

void onward_load_mirror_scenario(OnwardWorld* w, int32_t per_side) {
    onward::load_mirror_scenario(w->world, per_side);
}
void onward_load_corner_scenario(OnwardWorld* w, int32_t count) { onward::load_corner_scenario(w->world, count); }
void onward_load_gather_scenario(OnwardWorld* w, int32_t count) { onward::load_gather_scenario(w->world, count); }

const char* onward_state_hash_hex(OnwardWorld* w) {
    std::snprintf(w->hash_hex, sizeof w->hash_hex, "%016llx",
                  static_cast<unsigned long long>(w->world.state_hash()));
    return w->hash_hex;
}

}  // extern "C"
