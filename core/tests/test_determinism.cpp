#include <doctest/doctest.h>

#include "onward/scenarios.hpp"
#include "onward/world.hpp"

using namespace onward;

namespace {

std::uint64_t run_corner(std::int32_t count, std::int32_t ticks) {
    World w(0);
    w.set_collision_mode(CollisionMode::Anchored);
    load_corner_scenario(w, count);
    w.step_n(ticks);
    return w.state_hash();
}

std::uint64_t run_gather(std::int32_t count, std::int32_t ticks) {
    World w(0);
    w.set_collision_mode(CollisionMode::Anchored);
    load_gather_scenario(w, count);
    w.step_n(ticks);
    return w.state_hash();
}

std::uint64_t run_mirror(std::int32_t per_side, std::int32_t ticks,
                         CollisionMode mode = CollisionMode::Soft) {
    World w(0);
    w.set_collision_mode(mode);
    load_mirror_scenario(w, per_side);
    w.step_n(ticks);
    return w.state_hash();
}

}  // namespace

TEST_CASE("same setup and commands give the same state hash") {
    CHECK(run_mirror(20, 400) == run_mirror(20, 400));
    CHECK(run_mirror(20, 400) != run_mirror(20, 401));
    CHECK(run_mirror(20, 400) != run_mirror(21, 400));
}

TEST_CASE("golden hash: mirror 20v20 after 600 ticks") {
    // Pinned so every platform (macOS, Linux, Windows, WASM) must reproduce it exactly.
    // If a rule change is intended, update this value and docs/fight-sandbox.html together.
    // The WASM check (core/scripts/check-wasm-determinism.mjs) reads both lines below.
    CHECK(run_mirror(20, 600, CollisionMode::Soft) == 0x3964b096851acaf8ull);
    CHECK(run_mirror(20, 600, CollisionMode::Anchored) == 0xf2a8ea14012c3244ull);
}

TEST_CASE("golden hash: corner swarm and river gathering (collision B)") {
    // Terrain, flow fields, arrival and the economy phase, checked in WASM by the same script.
    CHECK(run_corner(30, 600) == 0xc473de1a13fa6e06ull);
    CHECK(run_gather(8, 1200) == 0x4c5102e78de89d33ull);
}
