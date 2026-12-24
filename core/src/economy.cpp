// Regenerative sites, pickup and hive deposit: the last phase of a tick.
//
// Rules come from docs/economy-design.html (regenerative economy sites, delivery rules,
// drop-off structures, pickup lock) and docs/resource-ownership-spec.html (core-credit
// authority, deposit at resolution tick). Choices the specs do not make are listed in
// docs/gathering-sandbox.html#gathering-interpretations and tagged INTERPRETATION here.
#include <algorithm>

#include "onward/world.hpp"

namespace onward {

namespace {

bool touching(const Unit& u, const ResourcePatch& p) { return length(p.pos - u.pos) <= p.radius + u.stats.radius; }

// A full load: the worker's capacity, or the whole patch if the patch is smaller than that.
std::int32_t full_load(const Unit& u, const ResourcePatch& p) { return std::min(u.stats.carry_capacity, p.cap); }

ResourcePatch* patch_of(ResourceSite* s, std::int32_t index) {
    if (!s || index < 0 || static_cast<std::size_t>(index) >= s->patches.size()) return nullptr;
    return &s->patches[static_cast<std::size_t>(index)];
}

// One pulse: biomass goes one unit at a time to the patch with the least stock that is not
// full (lowest index on ties), so depleted patches regrow first.
void regrow(ResourceSite& s) {
    for (std::int32_t k = 0; k < s.pulse_amount; ++k) {
        ResourcePatch* best = nullptr;
        for (ResourcePatch& p : s.patches) {
            if (p.stock < p.cap && (!best || p.stock < best->stock)) best = &p;
        }
        if (!best) return;
        ++best->stock;
        ++s.stock;
    }
}

}  // namespace

void World::update_economy() {
    // Units that died this tick give back their patch reservation.
    // INTERPRETATION (G6): biomass they carried is lost in the sandbox; the spec drops it at the
    // death position for either side to reclaim, which needs dropped-biomass objects (later).
    for (Unit& u : units_) {
        if (u.alive() || (u.gather_phase == GatherPhase::None && u.carried == 0)) continue;
        release_reservation(u);
        u.carried = 0;
        u.gather_phase = GatherPhase::None;
        u.gather_patch = -1;
    }

    // INTERPRETATION (G1): "require occupancy or worker assignment". A team holds a site when it
    // has a living unit standing in the field (centre within the radius) or a living unit with a
    // Gather order on it, even while that unit is away hauling. The site produces while at least
    // one team holds it and it is not full. Several teams holding it share the same stock and
    // compete for it; contest is settled by fighting over the field, not by pausing production.
    for (ResourceSite& s : sites_) {
        std::uint64_t teams = 0;  // Bit per team.
        for (const Unit& u : units_) {
            if (!u.alive()) continue;
            const bool present = length(u.pos - s.pos) <= s.radius;
            const bool assigned = u.order == OrderKind::Gather && u.gather_site == s.id;
            if (present || assigned) teams |= std::uint64_t{1} << (u.team & 63);
        }
        if (teams == 0) {
            s.state = SiteState::Unoccupied;
        } else if (s.stock >= s.stock_cap) {
            s.state = SiteState::Full;
        } else {
            s.state = (teams & (teams - 1)) ? SiteState::Shared : SiteState::Producing;
            if (++s.pulse_progress >= s.pulse_interval_ticks) {
                regrow(s);
                s.pulse_progress = 0;
            }
        }
    }

    // Pickups in progress: the unit must keep touching its patch for the whole lock.
    for (Unit& u : units_) {
        if (!u.alive() || u.gather_phase != GatherPhase::Picking) continue;
        ResourceSite* s = find_site(u.gather_site);
        ResourcePatch* p = patch_of(s, u.gather_patch);
        if (!p || !touching(u, *p) || u.engaged != kNoUnit) {  // G7: fighting cancels the lock.
            release_reservation(u);
            u.gather_phase = GatherPhase::ToSite;
            continue;
        }
        if (--u.lock_ticks > 0) continue;
        p->stock -= u.reserved;
        p->reserved -= u.reserved;
        s->stock -= u.reserved;
        s->reserved -= u.reserved;
        u.carried = u.reserved;
        u.reserved = 0;
        u.gather_patch = -1;
        u.gather_phase = GatherPhase::ToHive;
    }

    target_patches();  // Workers that just arrived pick a patch before pickups start.

    // INTERPRETATION (G2): a pickup reserves patch stock when the lock starts and only starts
    // when the patch has a full load free, so workers never haul partial loads. Units touching
    // their patch start in order of distance to the patch centre, then lower id (the
    // resource-ownership tie-break without the path-distance step, since all already touch it).
    struct Candidate {
        SiteId site;
        std::int32_t patch;
        Fixed dist;
        UnitId id;
        std::size_t index;
    };
    std::vector<Candidate> candidates;
    for (std::size_t i = 0; i < units_.size(); ++i) {
        const Unit& u = units_[i];
        if (!u.alive() || u.order != OrderKind::Gather || u.gather_phase != GatherPhase::ToSite) continue;
        if (u.carried > 0 || u.stats.carry_capacity <= 0 || u.engaged != kNoUnit) continue;
        ResourcePatch* p = patch_of(find_site(u.gather_site), u.gather_patch);
        if (p && touching(u, *p)) candidates.push_back({u.gather_site, u.gather_patch, length(p->pos - u.pos), u.id, i});
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        if (a.site != b.site) return a.site < b.site;
        if (a.patch != b.patch) return a.patch < b.patch;
        if (a.dist != b.dist) return a.dist < b.dist;
        return a.id < b.id;
    });
    for (const Candidate& c : candidates) {
        ResourceSite* s = find_site(c.site);
        ResourcePatch* p = patch_of(s, c.patch);
        Unit& u = units_[c.index];
        const std::int32_t load = full_load(u, *p);
        if (load <= 0 || p->stock - p->reserved < load) continue;
        u.reserved = load;
        p->reserved += u.reserved;
        s->reserved += u.reserved;
        u.lock_ticks = kPickupLockTicks;
        u.gather_phase = GatherPhase::Picking;
    }

    // Deposit (resource-ownership-spec#near-simultaneous-death-and-deposit): runs after deaths,
    // so only a carrier alive and within deposit range of its own hive at this tick is credited.
    for (Unit& u : units_) {
        if (!u.alive() || u.gather_phase != GatherPhase::ToHive || u.carried <= 0) continue;
        const Hive* h = home_hive(u);
        if (!h) continue;
        const Fixed gap = length(h->pos - u.pos) - u.stats.radius - h->radius;
        if (gap > h->deposit_range) continue;
        credited_by_team_[u.team] += u.carried;
        deposits_by_team_[u.team] += 1;
        if (u.last_deposit_tick >= 0) {
            trip_ticks_by_team_[u.team] += tick_ - u.last_deposit_tick;
            trips_by_team_[u.team] += 1;
        }
        u.last_deposit_tick = tick_;
        deposits_.push_back({u.id, h->id, u.carried});
        u.carried = 0;
        u.gather_phase = u.order == OrderKind::Gather ? GatherPhase::ToSite : GatherPhase::None;
    }

    target_patches();  // Workers that just deposited head for a patch next tick.
}

// INTERPRETATION (G2): workers heading to a site spread over its patches. Workers closer to the
// field claim first (then lower id), so a far-away worker cannot reserve stock ahead of one
// standing next to it. Each keeps its patch while that patch holds a full load nobody has
// claimed, otherwise takes the nearest patch that does. When no patch has a full load free,
// the worker waits at the patch that will have one soonest (least shortfall after the claims
// already made, keeping its current patch on ties, then nearest), so waiting workers spread
// over the field instead of crowding one patch. A claim is one full load.
void World::target_patches() {
    std::vector<std::vector<std::int32_t>> claimed(sites_.size());
    for (std::size_t si = 0; si < sites_.size(); ++si) {
        for (const ResourcePatch& p : sites_[si].patches) claimed[si].push_back(p.reserved);
    }
    struct Seeker {
        SiteId site;
        Fixed dist;
        UnitId id;
        std::size_t index;
    };
    std::vector<Seeker> seekers;
    for (std::size_t i = 0; i < units_.size(); ++i) {
        const Unit& u = units_[i];
        if (!u.alive() || u.order != OrderKind::Gather || u.gather_phase != GatherPhase::ToSite) continue;
        if (u.carried > 0 || u.stats.carry_capacity <= 0) continue;
        const ResourceSite* s = find_site(u.gather_site);
        if (!s || s->patches.empty()) continue;
        seekers.push_back({s->id, length(s->pos - u.pos), u.id, i});
    }
    std::sort(seekers.begin(), seekers.end(), [](const Seeker& a, const Seeker& b) {
        if (a.site != b.site) return a.site < b.site;
        if (a.dist != b.dist) return a.dist < b.dist;
        return a.id < b.id;
    });
    for (const Seeker& sk : seekers) {
        Unit& u = units_[sk.index];
        ResourceSite* s = find_site(sk.site);
        std::vector<std::int32_t>& c = claimed[static_cast<std::size_t>(s->id - 1)];
        const auto shortfall = [&](std::size_t i) {
            return c[i] + full_load(u, s->patches[i]) - s->patches[i].stock;
        };
        std::int32_t pick = -1;
        if (patch_of(s, u.gather_patch) && shortfall(static_cast<std::size_t>(u.gather_patch)) <= 0) {
            pick = u.gather_patch;
        } else {
            Fixed best_open;
            for (std::size_t i = 0; i < s->patches.size(); ++i) {
                const Fixed d = length(s->patches[i].pos - u.pos);
                if (shortfall(i) <= 0 && (pick < 0 || d < best_open)) {
                    pick = static_cast<std::int32_t>(i);
                    best_open = d;
                }
            }
        }
        if (pick < 0) {  // Nothing free: wait where a full load comes soonest.
            std::int32_t best_short = 0;
            Fixed best_d;
            if (patch_of(s, u.gather_patch)) {
                pick = u.gather_patch;
                best_short = shortfall(static_cast<std::size_t>(pick));
                best_d = Fixed{};  // The current patch wins ties.
            }
            for (std::size_t i = 0; i < s->patches.size(); ++i) {
                const std::int32_t sf = shortfall(i);
                const Fixed d = length(s->patches[i].pos - u.pos);
                if (pick < 0 || sf < best_short || (sf == best_short && d < best_d)) {
                    pick = static_cast<std::int32_t>(i);
                    best_short = sf;
                    best_d = d;
                }
            }
        }
        u.gather_patch = pick;
        c[static_cast<std::size_t>(pick)] += full_load(u, s->patches[static_cast<std::size_t>(pick)]);
    }
}

}  // namespace onward
