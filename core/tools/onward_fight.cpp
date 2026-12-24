// Headless fight runner: plays the mirror scenario to the end and prints the outcome and
// final state hash. `onward_fight [per_side] [max_seconds]`
#include <cstdio>
#include <cstdlib>

#include "onward/scenarios.hpp"
#include "onward/version.hpp"
#include "onward/world.hpp"

int main(int argc, char** argv) {
    const int per_side = argc > 1 ? std::atoi(argv[1]) : 20;
    const int max_seconds = argc > 2 ? std::atoi(argv[2]) : 120;

    onward::World world(0);
    onward::load_mirror_scenario(world, per_side);
    const int max_ticks = max_seconds * onward::kTicksPerSecond;
    int first_hit_tick = -1;
    while (world.tick() < max_ticks) {
        world.step();
        if (first_hit_tick < 0 && !world.hits_this_tick().empty()) first_hit_tick = world.tick();
        if (world.team_totals(0).alive == 0 || world.team_totals(1).alive == 0) break;
    }

    const auto a = world.team_totals(0);
    const auto b = world.team_totals(1);
    std::printf("core        %s\n", onward::kVersionString);
    std::printf("scenario    mirror %d v %d\n", per_side, per_side);
    std::printf("ticks       %d (%.2f s)\n", world.tick(), world.tick() / double(onward::kTicksPerSecond));
    std::printf("first hit   tick %d\n", first_hit_tick);
    std::printf("team 0      alive %d  hp %d  damage dealt %lld\n", a.alive, a.hp, static_cast<long long>(a.damage_dealt));
    std::printf("team 1      alive %d  hp %d  damage dealt %lld\n", b.alive, b.hp, static_cast<long long>(b.damage_dealt));
    std::printf("state hash  %016llx\n", static_cast<unsigned long long>(world.state_hash()));
    return 0;
}
