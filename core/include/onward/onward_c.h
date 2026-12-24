/* C API around the simulation core (docs/tech-stack-decision.html#docs-integration).
 *
 * This is the only boundary used by the docs widgets (WASM), and later by the Godot
 * GDExtension, the server and MCP tools. Only integers cross it: positions and
 * distances are in thousandths of a world unit ("milli"), so no floating point ever
 * enters the simulation from a caller.
 */
#ifndef ONWARD_C_H
#define ONWARD_C_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct OnwardWorld OnwardWorld;

/* Order kinds, matching onward::OrderKind. */
enum {
    ONWARD_ORDER_STOP = 0, /* Idle: hold position, auto-acquire. */
    ONWARD_ORDER_MOVE = 1,
    ONWARD_ORDER_ATTACK_MOVE = 2,
    ONWARD_ORDER_ATTACK = 3,
    ONWARD_ORDER_GATHER = 4 /* target = resource site id; loops site -> own hive. */
};

/* Gather phases, matching onward::GatherPhase. */
enum { ONWARD_GATHER_NONE = 0, ONWARD_GATHER_TO_SITE = 1, ONWARD_GATHER_PICKING = 2, ONWARD_GATHER_TO_HIVE = 3 };

/* Site states, matching onward::SiteState. */
enum { ONWARD_SITE_UNOCCUPIED = 0, ONWARD_SITE_PRODUCING = 1, ONWARD_SITE_SHARED = 2 /* More than one team holds it; still producing. */, ONWARD_SITE_FULL = 3 };

/* Layout of one unit row in onward_units_view(), in int32 fields. */
enum {
    ONWARD_UNIT_ID = 0,
    ONWARD_UNIT_TEAM,
    ONWARD_UNIT_X_MILLI,
    ONWARD_UNIT_Y_MILLI,
    ONWARD_UNIT_HP,
    ONWARD_UNIT_MAX_HP,
    ONWARD_UNIT_ORDER,
    ONWARD_UNIT_ENGAGED,
    ONWARD_UNIT_COOLDOWN_TICKS,
    ONWARD_UNIT_ATTACK_INTERVAL_TICKS,
    ONWARD_UNIT_RADIUS_MILLI,
    ONWARD_UNIT_FIRST_DAMAGED_TICK,
    ONWARD_UNIT_DEATH_TICK,
    ONWARD_UNIT_CARRIED,
    ONWARD_UNIT_CARRY_CAPACITY,
    ONWARD_UNIT_GATHER_PHASE,
    ONWARD_UNIT_WAYPOINT_X_MILLI, /* Where steering pointed this tick (debug view). */
    ONWARD_UNIT_WAYPOINT_Y_MILLI,
    ONWARD_UNIT_ARRIVED,
    ONWARD_UNIT_STRIDE
};

/* Layout of one hit row in onward_hits_view(), in int32 fields. */
enum { ONWARD_HIT_ATTACKER = 0, ONWARD_HIT_TARGET, ONWARD_HIT_DAMAGE, ONWARD_HIT_RANGED, ONWARD_HIT_STRIDE };

/* Layout of one projectile row in onward_projectiles_view(), in int32 fields. */
enum {
    ONWARD_PROJECTILE_ID = 0,
    ONWARD_PROJECTILE_TEAM,
    ONWARD_PROJECTILE_X_MILLI,
    ONWARD_PROJECTILE_Y_MILLI,
    ONWARD_PROJECTILE_TARGET,
    ONWARD_PROJECTILE_STRIDE
};

/* Layout of one resource site row in onward_sites_view(), in int32 fields. */
enum {
    ONWARD_SITE_ID = 0,
    ONWARD_SITE_X_MILLI,
    ONWARD_SITE_Y_MILLI,
    ONWARD_SITE_RADIUS_MILLI,
    ONWARD_SITE_STOCK,
    ONWARD_SITE_RESERVED,
    ONWARD_SITE_CAP,
    ONWARD_SITE_STATE,
    ONWARD_SITE_PULSE_PROGRESS,
    ONWARD_SITE_PULSE_INTERVAL,
    ONWARD_SITE_STRIDE
};

/* Layout of one patch row in onward_patches_view(), in int32 fields. Patches of every site,
 * in site order then patch order; PATCH_INDEX is the index within its site. */
enum {
    ONWARD_PATCH_SITE = 0,
    ONWARD_PATCH_INDEX,
    ONWARD_PATCH_X_MILLI,
    ONWARD_PATCH_Y_MILLI,
    ONWARD_PATCH_RADIUS_MILLI,
    ONWARD_PATCH_STOCK,
    ONWARD_PATCH_RESERVED,
    ONWARD_PATCH_CAP,
    ONWARD_PATCH_STRIDE
};

/* Layout of one arrival spot row in onward_slots_view(), in int32 fields: the spots of every
 * move group (docs/movement-sandbox.html#movement-interpretations, N4), in group order then rank
 * order. OWNER is the unit that claimed it, 0 when free. */
enum {
    ONWARD_SLOT_GROUP = 0,
    ONWARD_SLOT_X_MILLI,
    ONWARD_SLOT_Y_MILLI,
    ONWARD_SLOT_OWNER,
    ONWARD_SLOT_STRIDE
};

/* Layout of one hive row in onward_hives_view(), in int32 fields. */
enum {
    ONWARD_HIVE_ID = 0,
    ONWARD_HIVE_TEAM,
    ONWARD_HIVE_X_MILLI,
    ONWARD_HIVE_Y_MILLI,
    ONWARD_HIVE_RADIUS_MILLI,
    ONWARD_HIVE_DEPOSIT_RANGE_MILLI,
    ONWARD_HIVE_STRIDE
};

/* Layout of one deposit row in onward_deposits_view(), in int32 fields. */
enum { ONWARD_DEPOSIT_UNIT = 0, ONWARD_DEPOSIT_HIVE, ONWARD_DEPOSIT_AMOUNT, ONWARD_DEPOSIT_STRIDE };

/* "<semver>+<git commit>" of this core build. */
const char* onward_version(void);
int32_t onward_ticks_per_second(void);
int32_t onward_unit_stride(void);
int32_t onward_hit_stride(void);
int32_t onward_projectile_stride(void);
int32_t onward_site_stride(void);
int32_t onward_patch_stride(void);
int32_t onward_slot_stride(void);
int32_t onward_hive_stride(void);
int32_t onward_deposit_stride(void);

/* combat-spec#damage-model-and-formulas, exposed so widgets never re-implement it. */
int32_t onward_final_hit_damage(int32_t raw_hit_damage, int32_t flat_armor);

OnwardWorld* onward_world_create(uint32_t seed);
void onward_world_destroy(OnwardWorld* w);

/* Collision rule (fight-sandbox#collision-options); set before the first step. */
enum { ONWARD_COLLISION_SOFT = 0, ONWARD_COLLISION_ANCHORED = 1 };
void onward_set_collision_mode(OnwardWorld* w, int32_t mode);

/* Returns the new unit id (ids start at 1). Physical damage channel.
 * projectile_speed 0 = melee; above 0 = ranged with a projectile of that speed. */
uint32_t onward_add_unit(OnwardWorld* w, int32_t team, int32_t x_milli, int32_t y_milli,
                         int32_t max_hp, int32_t raw_damage, int32_t armor,
                         int32_t attack_interval_ticks, int32_t attack_range_milli,
                         int32_t acquire_range_milli, int32_t speed_milli_per_second,
                         int32_t radius_milli, int32_t projectile_speed_milli_per_second);

/* Setup: carry capacity per trip for one unit (default 5). */
void onward_set_carry_capacity(OnwardWorld* w, uint32_t unit_id, int32_t capacity);

/* Terrain: width x height cells of one world unit, row-major from the top-left; a non-zero
 * byte is impassable (water, rock). width or height 0 = open plane. May be called mid-match
 * (map editing); units inside new walls are pushed out. */
void onward_set_terrain(OnwardWorld* w, int32_t width, int32_t height, const uint8_t* cells);

/* Integration field toward a world point for debug views: width*height int32 path costs
 * (10 per straight step), -1 where unreachable. Returns 0 when there is no terrain. */
const int32_t* onward_flow_field_view(OnwardWorld* w, int32_t x_milli, int32_t y_milli);

/* Regenerative site and hive (economy-design#regenerative-economy-sites, #drop-off-structures).
 * Both return the new id (ids start at 1). A hive's footprint blocks ground movement. */
uint32_t onward_add_site(OnwardWorld* w, int32_t x_milli, int32_t y_milli, int32_t radius_milli,
                         int32_t pulse_interval_ticks, int32_t pulse_amount, int32_t stock_cap,
                         int32_t initial_stock);
/* Adds a patch to a site's field; the first call replaces the implicit whole-field patch, and
 * cap and stock are re-split evenly. Returns the patch count, or 0 for an unknown site. */
int32_t onward_add_patch(OnwardWorld* w, uint32_t site, int32_t x_milli, int32_t y_milli, int32_t radius_milli);
uint32_t onward_add_hive(OnwardWorld* w, int32_t team, int32_t x_milli, int32_t y_milli, int32_t radius_milli);

/* Queues an order for the given units, applied at the start of the next tick.
 * x/y are used by MOVE and ATTACK_MOVE; target by ATTACK. */
void onward_command(OnwardWorld* w, int32_t order, const uint32_t* unit_ids, int32_t count,
                    int32_t x_milli, int32_t y_milli, uint32_t target);

void onward_step(OnwardWorld* w, int32_t ticks);
int32_t onward_tick(const OnwardWorld* w);

/* Views are valid until the next call that changes the world. */
int32_t onward_site_count(const OnwardWorld* w);
const int32_t* onward_sites_view(OnwardWorld* w);
int32_t onward_patch_count(const OnwardWorld* w); /* Over all sites. */
const int32_t* onward_patches_view(OnwardWorld* w);
int32_t onward_slot_count(const OnwardWorld* w); /* Over all move groups. */
const int32_t* onward_slots_view(OnwardWorld* w);
int32_t onward_hive_count(const OnwardWorld* w);
const int32_t* onward_hives_view(OnwardWorld* w);
int32_t onward_deposit_count(const OnwardWorld* w); /* Deposits made during the last tick. */
const int32_t* onward_deposits_view(OnwardWorld* w);
int32_t onward_unit_count(const OnwardWorld* w); /* Includes dead units (hp 0). */
const int32_t* onward_units_view(OnwardWorld* w);
int32_t onward_hit_count(const OnwardWorld* w); /* Hits landed during the last tick. */
const int32_t* onward_hits_view(OnwardWorld* w);
int32_t onward_projectile_count(const OnwardWorld* w); /* Projectiles in flight. */
const int32_t* onward_projectiles_view(OnwardWorld* w);

int32_t onward_team_alive(const OnwardWorld* w, int32_t team);
int32_t onward_team_hp(const OnwardWorld* w, int32_t team);
int32_t onward_team_damage_dealt(const OnwardWorld* w, int32_t team);
int32_t onward_team_credited(const OnwardWorld* w, int32_t team);   /* Deposited at a hive. */
int32_t onward_team_in_transit(const OnwardWorld* w, int32_t team); /* Carried, not credited. */
int32_t onward_team_deposits(const OnwardWorld* w, int32_t team);
/* Sum of ticks between consecutive deposits by the same unit, and how many such trips. */
int32_t onward_team_round_trip_ticks(const OnwardWorld* w, int32_t team);
int32_t onward_team_round_trips(const OnwardWorld* w, int32_t team);

/* Loads the reference mirror fight (onward::load_mirror_scenario) into an empty world.
 * Used to check that native and WASM builds produce the same state hash. */
void onward_load_mirror_scenario(OnwardWorld* w, int32_t per_side);
/* onward::load_corner_scenario and onward::load_gather_scenario, for the same check. */
void onward_load_corner_scenario(OnwardWorld* w, int32_t count);
void onward_load_gather_scenario(OnwardWorld* w, int32_t count);

/* State hash as 16 lowercase hex digits (avoids 64-bit integers crossing into JS). */
const char* onward_state_hash_hex(OnwardWorld* w);

#ifdef __cplusplus
}
#endif

#endif /* ONWARD_C_H */
