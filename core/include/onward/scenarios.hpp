// Canned scenarios shared by tests, the headless CLI and the WASM determinism check.
#pragma once

#include <cstdint>

#include "onward/world.hpp"

namespace onward {

// Placeholder melee stats for sandbox fights. Per-unit stat sheets are deferred
// (docs/combat-spec.html#deferred-to-next-pass); these exist only so scenarios have
// something to run and must not be read as balance values.
UnitStats sandbox_warrior_stats();

// Two equal lines 16 units apart, each A-moving through the other's start line.
// Queues the A-move commands, so the first step() starts the fight.
void load_mirror_scenario(World& world, std::int32_t per_side);

// Placeholder worker for gathering: melee stats of the warrior, carry capacity 5.
UnitStats sandbox_worker_stats();

// 48 x 32 map: a corridor 7 cells wide runs along the bottom, then turns 90 degrees up the
// right side. `count` units (at most 40) start at the left end and are ordered to move to the
// top of the vertical leg, so the whole group has to turn the corner.
NavGrid corner_map();
void load_corner_scenario(World& world, std::int32_t count);

// 48 x 32 map: a river (x 22 to 25) crossed at two fords. Team 0 hive at (6, 16), one site at
// (40, 16). `count` workers start beside the hive with a Gather order on the site.
NavGrid river_map();
void load_gather_scenario(World& world, std::int32_t count);

}  // namespace onward
