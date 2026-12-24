#include "onward/world.hpp"

#include <algorithm>
#include <utility>

namespace onward {

namespace {

constexpr std::uint64_t kFnvOffset = 1469598103934665603ull;
constexpr std::uint64_t kFnvPrime = 1099511628211ull;

// How far inside attack range an approaching unit aims (1/100 world unit).
constexpr Fixed kApproachSlack = Fixed::from_ratio(1, 100);
// A unit chasing a combat target aims this far inside its attack range (at most half the
// range), so a small push from a crowd cannot hold it just outside range forever.
constexpr Fixed kChaseInset = Fixed::from_ratio(1, 10);

// Steering (docs/movement-sandbox.html#movement-interpretations).
constexpr Fixed kDirectRange = Fixed::from_int(12);  // Longest straight-line check to the goal.
constexpr int kLookahead = 8;                        // Flow-field cells looked ahead.
constexpr Fixed kTouchSlack = Fixed::from_ratio(1, 10);  // "Touching" for group arrival.
// Arrival spots (N4).
constexpr std::int32_t kSlotSpacingNum = 6;   // Spot spacing: 6/5 x the largest diameter, so a
                                              // unit fits between two settled neighbours.
constexpr std::int32_t kSlotSpacingDen = 5;
constexpr std::int32_t kSlotWeight = 2;       // A spot is chosen by 2 x its rank + the walk to it.
constexpr Fixed kClaimMargin = Fixed::from_int(3);  // Claim within the nearest free spot + 3 units.
constexpr std::int32_t kStallTicks = 40;      // 2 s without progress while in contact.
constexpr std::int32_t kProgressStep = 5;     // Progress counts from 5/100 units closer.
constexpr std::int32_t kSwapStallTicks = 10;  // 0.5 s without progress before a swap.
constexpr Fixed kSwapGain = Fixed::from_ratio(1, 2);  // A swap must save half a unit of walking.
constexpr Fixed kOnSpot = Fixed::from_ratio(1, 5);    // "Standing on its spot": within 1/5 unit.
constexpr Fixed kGhostMargin = Fixed::from_int(2);    // Group-mates pass through each other within
                                                      // the outermost spot's rank + 2 units.

struct Hasher {
    std::uint64_t h = kFnvOffset;
    void bytes(const void* data, std::size_t n) {
        const auto* p = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < n; ++i) {
            h ^= p[i];
            h *= kFnvPrime;
        }
    }
    // Hash integers in a fixed little-endian byte order so the hash does not depend
    // on host endianness.
    void u64(std::uint64_t v) {
        unsigned char b[8];
        for (int i = 0; i < 8; ++i) b[i] = static_cast<unsigned char>(v >> (8 * i));
        bytes(b, 8);
    }
    void i64(std::int64_t v) { u64(static_cast<std::uint64_t>(v)); }
    void fx(Fixed f) { i64(f.raw); }
};

}  // namespace

World::World(std::uint32_t seed)
    : seed_(seed), damage_by_team_(256, 0), hits_by_team_(256, 0), credited_by_team_(256, 0),
      deposits_by_team_(256, 0), trip_ticks_by_team_(256, 0), trips_by_team_(256, 0) {}

UnitId World::add_unit(std::uint8_t team, Vec2 pos, const UnitStats& stats) {
    Unit u;
    u.id = next_id_++;
    u.team = team;
    u.stats = stats;
    if (u.stats.attack_interval_ticks < 1) u.stats.attack_interval_ticks = 1;
    if (u.stats.max_hp < 1) u.stats.max_hp = 1;
    u.pos = pos;
    u.hp = u.stats.max_hp;
    u.order_point = pos;
    units_.push_back(u);  // Ids are increasing, so units_ stays sorted by id.
    return u.id;
}

void World::queue_command(Command cmd) { pending_.push_back(std::move(cmd)); }

SiteId World::add_site(const ResourceSite& site) {
    ResourceSite s = site;
    s.id = static_cast<SiteId>(sites_.size() + 1);
    if (s.pulse_interval_ticks < 1) s.pulse_interval_ticks = 1;
    s.stock = std::clamp(s.stock, 0, std::max(0, s.stock_cap));
    s.reserved = 0;
    s.patches.assign(1, ResourcePatch{s.pos, s.radius, s.stock, 0, std::max(0, s.stock_cap)});
    s.implicit_patch = true;
    sites_.push_back(s);
    return s.id;
}

bool World::add_patch(SiteId id, Vec2 pos, Fixed radius) {
    ResourceSite* s = find_site(id);
    if (!s) return false;
    if (s->implicit_patch) s->patches.clear();
    s->implicit_patch = false;
    s->patches.push_back(ResourcePatch{pos, radius, 0, 0, 0});
    // Even split, remainders to the lowest indices.
    const std::int32_t n = static_cast<std::int32_t>(s->patches.size());
    const std::int32_t cap = std::max(0, s->stock_cap);
    for (std::int32_t i = 0; i < n; ++i) {
        ResourcePatch& p = s->patches[static_cast<std::size_t>(i)];
        p.cap = cap / n + (i < cap % n ? 1 : 0);
        p.stock = std::min(p.cap, s->stock / n + (i < s->stock % n ? 1 : 0));
        p.reserved = 0;
    }
    s->stock = 0;
    for (const ResourcePatch& p : s->patches) s->stock += p.stock;
    return true;
}

HiveId World::add_hive(std::uint8_t team, Vec2 pos, Fixed radius) {
    Hive h;
    h.id = static_cast<HiveId>(hives_.size() + 1);
    h.team = team;
    h.pos = pos;
    h.radius = radius;
    hives_.push_back(h);
    rebuild_nav();
    return h.id;
}

void World::set_terrain(NavGrid terrain) {
    terrain_ = std::move(terrain);
    rebuild_nav();
    resolve_terrain();
}

namespace {
// Cells a hive blocks: centres more than half a cell inside its circle, plus the centre cell,
// so units standing against the footprint are within deposit range of the circle's edge.
std::vector<std::int32_t> hive_cells(const NavGrid& g, const Hive& h) {
    std::vector<std::int32_t> cells;
    if (g.empty()) return cells;
    const Fixed inner = h.radius - Fixed::from_ratio(1, 2);
    const std::int32_t x0 = NavGrid::cell_coord(h.pos.x - h.radius), x1 = NavGrid::cell_coord(h.pos.x + h.radius);
    const std::int32_t y0 = NavGrid::cell_coord(h.pos.y - h.radius), y1 = NavGrid::cell_coord(h.pos.y + h.radius);
    const std::int32_t cx = NavGrid::cell_coord(h.pos.x), cy = NavGrid::cell_coord(h.pos.y);
    for (std::int32_t y = y0; y <= y1; ++y) {
        for (std::int32_t x = x0; x <= x1; ++x) {
            if (!g.in_bounds(x, y)) continue;
            const Vec2 c = g.cell_centre(g.index(x, y));
            if ((x == cx && y == cy) || (inner.raw > 0 && length(c - h.pos) <= inner)) cells.push_back(g.index(x, y));
        }
    }
    return cells;
}
}  // namespace

void World::rebuild_nav() {
    nav_ = terrain_;
    for (const Hive& h : hives_) {
        for (std::int32_t c : hive_cells(nav_, h)) nav_.blocked[static_cast<std::size_t>(c)] = 1;
    }
    fields_.clear();
}

std::int64_t World::cell_key(Vec2 p) const {
    const std::int32_t x = std::clamp(NavGrid::cell_coord(p.x), 0, nav_.width - 1);
    const std::int32_t y = std::clamp(NavGrid::cell_coord(p.y), 0, nav_.height - 1);
    return nav_.nearest_open(nav_.index(x, y));
}

const FlowField& World::field_for(std::int64_t key) {
    fields_used_[key] = true;
    auto it = fields_.find(key);
    if (it != fields_.end()) return it->second;
    std::vector<std::int32_t> sources;
    if ((key >> 40) == 1) {
        const HiveId id = static_cast<HiveId>(key & 0xffffffff);
        if (id >= 1 && id <= hives_.size()) sources = hive_cells(nav_, hives_[id - 1]);
    } else if (key >= 0) {
        sources.push_back(static_cast<std::int32_t>(key));
    }
    return fields_.emplace(key, build_flow_field(nav_, sources)).first->second;
}

const FlowField* World::field_toward(Vec2 point) {
    if (nav_.empty()) return nullptr;
    const std::int64_t key = cell_key(point);
    if (key < 0) return nullptr;
    return &field_for(key);
}

// INTERPRETATION (N3): head straight for the goal when the straight line is clear and short;
// otherwise follow the flow field, aiming at the farthest of the next few cells that can be
// reached in a straight line. When the next step enters the destination, aim at it directly.
bool World::steer(Unit& u, Vec2 goal, std::int64_t field_key, Fixed max_step, Vec2& out) {
    Vec2 wp = goal;
    if (!nav_.empty() && field_key >= 0) {
        const Fixed r = u.stats.radius;
        const bool direct = length(goal - u.pos) <= kDirectRange && segment_clear(nav_, u.pos, goal, r);
        if (!direct && !nav_.blocked_at(u.pos)) {
            const FlowField& f = field_for(field_key);
            std::int32_t cur = nav_.cell_of(u.pos);
            if (f.cost[static_cast<std::size_t>(cur)] == kUnreachable) {
                u.waypoint = u.pos;
                out = u.pos;
                return false;
            }
            for (int k = 0; k < kLookahead; ++k) {
                const std::int32_t nxt = f.next[static_cast<std::size_t>(cur)];
                if (nxt < 0) break;
                if (f.cost[static_cast<std::size_t>(nxt)] == 0) {
                    wp = goal;
                    break;
                }
                const Vec2 cand = nav_.cell_centre(nxt);
                if (k > 0 && !segment_clear(nav_, u.pos, cand, r)) break;
                wp = cand;
                cur = nxt;
            }
        }
    }
    u.waypoint = wp;
    out = step_toward(u.pos, wp, max_step);
    return true;
}

ResourceSite* World::find_site(SiteId id) {
    return (id >= 1 && id <= sites_.size()) ? &sites_[id - 1] : nullptr;
}

const Hive* World::home_hive(const Unit& u) const {
    const Hive* best = nullptr;
    Fixed best_d;
    for (const Hive& h : hives_) {  // Id order: strict < keeps the lowest id on ties.
        if (h.team != u.team) continue;
        const Fixed d = length(h.pos - u.pos);
        if (!best || d < best_d) {
            best = &h;
            best_d = d;
        }
    }
    return best;
}

void World::release_reservation(Unit& u) {
    if (u.reserved > 0) {
        if (ResourceSite* s = find_site(u.gather_site)) {
            s->reserved -= u.reserved;
            if (u.gather_patch >= 0 && static_cast<std::size_t>(u.gather_patch) < s->patches.size()) {
                s->patches[static_cast<std::size_t>(u.gather_patch)].reserved -= u.reserved;
            }
        }
    }
    u.reserved = 0;
    u.lock_ticks = 0;
}

const Unit* World::find(UnitId id) const {
    auto it = std::lower_bound(units_.begin(), units_.end(), id,
                               [](const Unit& u, UnitId v) { return u.id < v; });
    return (it != units_.end() && it->id == id) ? &*it : nullptr;
}

Unit* World::find_mut(UnitId id) { return const_cast<Unit*>(std::as_const(*this).find(id)); }

Fixed World::edge_distance(const Unit& a, const Unit& b) const {
    return length(b.pos - a.pos) - a.stats.radius - b.stats.radius;
}

bool World::in_attack_range(const Unit& a, const Unit& b) const {
    return edge_distance(a, b) <= a.stats.attack_range;
}

void World::step_n(std::int32_t ticks) {
    for (std::int32_t i = 0; i < ticks; ++i) step();
}

// One simulation tick. Phase order is fixed and every phase reads a consistent snapshot,
// so results never depend on the order units are visited in.
void World::step() {
    ++tick_;
    hits_.clear();
    deposits_.clear();
    fields_used_.clear();
    apply_commands();
    update_targets();
    move_units();
    separate_units();
    resolve_terrain();
    update_arrivals();
    resolve_attacks();
    update_economy();
    for (auto it = fields_.begin(); it != fields_.end();) {
        it = fields_used_.count(it->first) ? std::next(it) : fields_.erase(it);
    }
}

void World::apply_commands() {
    for (const Command& cmd : pending_) {
        const bool move = cmd.kind == OrderKind::Move || cmd.kind == OrderKind::AttackMove;
        std::vector<std::uint32_t> new_groups;  // This command's group per team.
        for (UnitId id : cmd.units) {
            Unit* u = find_mut(id);
            if (!u || !u->alive()) continue;
            if (cmd.kind == OrderKind::Attack) {
                const Unit* t = find(cmd.target);
                // Friendly fire is disabled in v1 (combat-spec#hit-resolution-and-friendly-fire),
                // so an attack order on a friendly or dead unit is ignored.
                if (!t || !t->alive() || t->team == u->team) continue;
                u->order_target = cmd.target;
            } else {
                u->order_target = kNoUnit;
            }
            if (cmd.kind == OrderKind::Gather && !find_site(cmd.target)) continue;
            release_reservation(*u);
            u->gather_patch = -1;
            if (cmd.kind == OrderKind::Gather) {
                u->gather_site = cmd.target;
                u->gather_phase = u->carried > 0 ? GatherPhase::ToHive : GatherPhase::ToSite;
            } else {
                u->gather_phase = GatherPhase::None;
            }
            u->order = cmd.kind;
            u->order_point = cmd.point;
            u->arrived = false;
            u->best_cost = -1;
            u->stall_ticks = 0;
            // INTERPRETATION (N5): a destination inside a wall moves to the nearest open cell.
            if ((cmd.kind == OrderKind::Move || cmd.kind == OrderKind::AttackMove) && !nav_.empty() &&
                nav_.blocked_at(cmd.point)) {
                const std::int64_t open = cell_key(cmd.point);
                if (open >= 0) u->order_point = nav_.cell_centre(static_cast<std::int32_t>(open));
            }
            // A new order drops the current engagement; targeting re-evaluates this tick.
            u->engaged = kNoUnit;
            // Any order gives up the unit's arrival spot; a move joins this command's group.
            if (MoveGroup* old = group(u->move_group); old && u->slot >= 0) {
                old->slots[static_cast<std::size_t>(u->slot)].owner = kNoUnit;
            }
            u->move_group = 0;
            u->slot = -1;
            if (move) {
                MoveGroup* g = nullptr;
                for (std::uint32_t gid : new_groups) {
                    if (group(gid)->team == u->team) g = group(gid);
                }
                if (!g) {
                    groups_.push_back({next_group_id_++, u->team, u->order_point, {}});
                    g = &groups_.back();
                    new_groups.push_back(g->id);
                }
                u->move_group = g->id;
            }
        }
        for (std::uint32_t gid : new_groups) {
            std::size_t count = 0;
            Fixed radius;
            for (const Unit& m : units_) {
                if (m.move_group != gid) continue;
                ++count;
                radius = std::max(radius, m.stats.radius);
            }
            plan_slots(*group(gid), count, radius);
            assign_slots(*group(gid));
        }
    }
    pending_.clear();
    // Groups no unit belongs to any more are dropped.
    groups_.erase(std::remove_if(groups_.begin(), groups_.end(), [&](const MoveGroup& g) {
        for (const Unit& u : units_) if (u.move_group == g.id) return false;
        return true;
    }), groups_.end());
}

MoveGroup* World::group(std::uint32_t id) {
    for (MoveGroup& g : groups_) if (g.id == id) return &g;
    return nullptr;
}

const MoveSlot* World::slot_of(const Unit& u) const {
    if (u.slot < 0) return nullptr;
    for (const MoveGroup& g : groups_) {
        if (g.id == u.move_group) return &g.slots[static_cast<std::size_t>(u.slot)];
    }
    return nullptr;
}

void World::update_targets() {
    for (Unit& u : units_) {
        if (!u.alive()) continue;

        if (u.order == OrderKind::Attack) {
            // Direct attack commands override A-move heuristics
            // (combat-spec#targeting-and-command-responsiveness).
            const Unit* t = find(u.order_target);
            if (t && t->alive()) {
                u.engaged = u.order_target;
                continue;
            }
            // When the attack target dies the unit goes idle where it stands and auto-acquires
            // (combat-spec#targeting-and-command-responsiveness).
            u.order = OrderKind::Idle;
            u.order_target = kNoUnit;
            u.order_point = u.pos;
            u.engaged = kNoUnit;
        }

        if (u.order == OrderKind::Move) {
            u.engaged = kNoUnit;
            continue;
        }

        // INTERPRETATION (G7): gathering workers fight back. A worker on a Gather order keeps
        // its target while it lives and stays within acquire range. Otherwise it takes the
        // enemy that hit it last, if that one is within acquire range; otherwise, while walking
        // to or picking up at its field and standing in it (body overlapping it), the nearest enemy
        // standing in the same field within acquire range (lowest id on ties). With no target it carries on
        // with the loop, keeping any load.
        if (u.order == OrderKind::Gather) {
            const auto reachable = [&](const Unit* e) {
                return e && e->alive() && e->team != u.team && edge_distance(u, *e) <= u.stats.acquire_range;
            };
            if (u.engaged != kNoUnit && reachable(find(u.engaged))) continue;
            u.engaged = kNoUnit;
            if (reachable(find(u.last_attacker))) {
                u.engaged = u.last_attacker;
                continue;
            }
            const ResourceSite* s = find_site(u.gather_site);
            // "In the field" here means the body overlaps it, so workers at an edge patch count.
            const auto in_field = [&](const Unit& x) { return length(x.pos - s->pos) <= s->radius + x.stats.radius; };
            if (!s || u.gather_phase == GatherPhase::ToHive || !in_field(u)) continue;
            Fixed best_dist;
            for (const Unit& e : units_) {
                if (!reachable(&e) || !in_field(e)) continue;
                const Fixed d = edge_distance(u, e);
                if (u.engaged == kNoUnit || d < best_dist) {
                    u.engaged = e.id;
                    best_dist = d;
                }
            }
            continue;
        }

        // Idle and AttackMove auto-acquire (combat-spec#targeting-and-command-responsiveness):
        // keep the current target while it is in attack range; otherwise take the nearest
        // living enemy within acquire range, lowest id on ties. Idle units chase with no leash.
        // Ranges are measured edge to edge (combat-spec#attack-timing).
        if (u.engaged != kNoUnit) {
            const Unit* cur = find(u.engaged);
            if (cur && cur->alive() && in_attack_range(u, *cur)) continue;
        }
        UnitId best = kNoUnit;
        Fixed best_dist;
        for (const Unit& e : units_) {  // Id order: strict < keeps the lowest id on ties.
            if (!e.alive() || e.team == u.team) continue;
            Fixed d = edge_distance(u, e);
            if (d > u.stats.acquire_range) continue;
            if (best == kNoUnit || d < best_dist) {
                best = e.id;
                best_dist = d;
            }
        }
        u.engaged = best;
    }
}

void World::move_units() {
    claim_slots();
    // Every unit moves from the positions at the start of this phase.
    std::vector<Vec2> next(units_.size());
    for (std::size_t i = 0; i < units_.size(); ++i) {
        Unit& u = units_[i];
        next[i] = u.pos;
        u.waypoint = u.pos;
        u.goal_dist = Fixed::from_int(-1);
        if (!u.alive()) continue;
        const Fixed step = u.stats.speed_per_second / kTicksPerSecond;

        if (u.engaged != kNoUnit) {
            const Unit* t = find(u.engaged);
            if (!t) continue;
            const Fixed gap = edge_distance(u, *t) - u.stats.attack_range;
            if (gap > Fixed{}) {
                // Close only the distance needed to reach attack range, plus a small slack so
                // fixed-point truncation cannot leave the unit one raw step short forever.
                const Fixed inset = std::max(kApproachSlack, std::min(kChaseInset, u.stats.attack_range / 2));
                steer(u, t->pos, nav_.empty() ? -1 : cell_key(t->pos), std::min(step, gap + inset), next[i]);
            }
            continue;  // In range: hold position and attack.
        }

        if (u.order == OrderKind::Move || u.order == OrderKind::AttackMove) {
            // Head for the claimed arrival spot once there is one, otherwise the destination.
            // Steering uses the destination's flow field either way (one field per group); the
            // spot is near it, so the last stretch is a straight line.
            const std::int64_t key = nav_.empty() ? -1 : cell_key(u.order_point);
            const MoveSlot* sl = slot_of(u);
            const Vec2 goal = sl ? sl->pos : u.order_point;
            u.goal_dist = length(goal - u.pos);
            if (!steer(u, goal, key, step, next[i])) {
                u.order = OrderKind::Idle;  // INTERPRETATION (N5): no path, so the unit stops.
            } else if (next[i] == goal) {
                u.order = OrderKind::Idle;
                u.arrived = true;
            }
            continue;
        }

        if (u.order == OrderKind::Gather) {
            if (u.gather_phase == GatherPhase::ToHive) {
                const Hive* h = home_hive(u);
                if (!h) continue;
                const Fixed gap = length(h->pos - u.pos) - u.stats.radius - h->radius - h->deposit_range;
                if (gap > Fixed{}) {
                    u.goal_dist = gap;
                    steer(u, h->pos, hive_key(h->id), std::min(step, gap + kApproachSlack), next[i]);
                }
            } else if (u.gather_phase == GatherPhase::ToSite) {
                const ResourceSite* s = find_site(u.gather_site);
                if (!s) continue;
                // Walk to the targeted patch until touching it (target_patches picks one at the
                // end of each tick); before the first pick, walk into the field.
                Vec2 goal = s->pos;
                Fixed gap = length(s->pos - u.pos) - s->radius;
                if (u.gather_patch >= 0 && static_cast<std::size_t>(u.gather_patch) < s->patches.size()) {
                    const ResourcePatch& p = s->patches[static_cast<std::size_t>(u.gather_patch)];
                    goal = p.pos;
                    gap = length(p.pos - u.pos) - p.radius - u.stats.radius;
                }
                if (gap > Fixed{}) {
                    u.goal_dist = gap;
                    steer(u, goal, nav_.empty() ? -1 : cell_key(goal), std::min(step, gap + kApproachSlack), next[i]);
                }
            }
        }
    }
    slide_movers(next);
    for (std::size_t i = 0; i < units_.size(); ++i) units_[i].pos = next[i];
}

// INTERPRETATION (N4, N7): a unit moving to a destination slides along group-mates in front of
// it instead of stepping into them: friends that have already arrived there, and friends moving
// to the same destination that are closer to it (lower id on ties). Movers are handled front
// first, so each one slides against where the units ahead of it end up this tick and a follower
// keeps pace with its leader. The part of a step that would overlap such a friend beyond
// touching is removed (friends in id order). The order is strict and fixed by position, so the result
// does not depend on visit order and the front of a queue is never held up by the units behind
// it. Without this the units behind ram the ones in front every tick and collision pushes them
// back out by up to a whole unit, which reads as jitter and sudden jumps.
void World::slide_movers(std::vector<Vec2>& next) const {
    struct Mover {
        Fixed goal;
        UnitId id;
        std::size_t index;
    };
    std::vector<Mover> movers;
    for (std::size_t i = 0; i < units_.size(); ++i) {
        const Unit& u = units_[i];
        if (!u.alive() || (u.order != OrderKind::Move && u.order != OrderKind::AttackMove) || u.engaged != kNoUnit) continue;
        movers.push_back({length(u.order_point - u.pos), u.id, i});
    }
    if (movers.empty()) return;
    const std::vector<std::uint8_t> ghost = ghost_zone();
    std::sort(movers.begin(), movers.end(), [](const Mover& a, const Mover& b) {
        return a.goal < b.goal || (a.goal == b.goal && a.id < b.id);
    });
    std::vector<std::int32_t> rank(units_.size(), -1);
    for (std::size_t r = 0; r < movers.size(); ++r) rank[movers[r].index] = static_cast<std::int32_t>(r);
    for (std::size_t r = 0; r < movers.size(); ++r) {
        const std::size_t i = movers[r].index;
        const Unit& u = units_[i];
        Vec2 v = next[i] - u.pos;
        if (v.x.raw == 0 && v.y.raw == 0) continue;
        for (std::size_t j = 0; j < units_.size(); ++j) {
            const Unit& o = units_[j];
            if (j == i || !o.alive() || o.team != u.team || !(o.order_point == u.order_point)) continue;
            if (ghost[i] && ghost[j] && u.move_group == o.move_group) continue;
            const bool settled = o.arrived && o.order == OrderKind::Idle;
            const bool ahead = rank[j] >= 0 && static_cast<std::size_t>(rank[j]) < r;
            if (!settled && !ahead) continue;
            const Vec2 opos = ahead ? next[j] : o.pos;  // Where the friend ends up this tick.
            const Fixed min_dist = u.stats.radius + o.stats.radius;
            const Vec2 after = u.pos + v - opos;
            if (after.x >= min_dist || -after.x >= min_dist || after.y >= min_dist || -after.y >= min_dist) continue;
            if (length(after) >= min_dist) continue;
            const Vec2 d = u.pos - opos;
            const Fixed dist = length(d);
            if (dist.raw == 0) continue;
            const Vec2 n = {d.x / dist, d.y / dist};  // Away from the friend.
            const Fixed into = v.x * n.x + v.y * n.y;
            // Close the gap to touching, then keep only the sideways part.
            const Fixed gap = std::max(Fixed{}, dist - min_dist);
            if (into + gap < Fixed{}) v = v - n * (into + gap);
        }
        // Wedged between friends (sliding off one runs into another): stand still rather than
        // wobble from side to side.
        for (std::size_t j = 0; j < units_.size() && (v.x.raw != 0 || v.y.raw != 0); ++j) {
            const Unit& o = units_[j];
            if (j == i || !o.alive() || o.team != u.team || !(o.order_point == u.order_point)) continue;
            if (ghost[i] && ghost[j] && u.move_group == o.move_group) continue;
            const bool settled = o.arrived && o.order == OrderKind::Idle;
            const bool ahead = rank[j] >= 0 && static_cast<std::size_t>(rank[j]) < r;
            if (!settled && !ahead) continue;
            const Vec2 opos = ahead ? next[j] : o.pos;
            const Fixed min_dist = u.stats.radius + o.stats.radius;
            const Fixed before = length(u.pos - opos);
            const Fixed after = length(u.pos + v - opos);
            if (after + kApproachSlack < min_dist && after < before) v = Vec2{};
        }
        next[i] = u.pos + v;
    }
}

// INTERPRETATION (N6): units are pushed out of blocked cells after they push each other.
void World::resolve_terrain() {
    if (nav_.empty()) return;
    for (Unit& u : units_) {
        if (u.alive()) u.pos = resolve_circle(nav_, u.pos, u.stats.radius);
    }
}

// INTERPRETATION (N4): arrival spots. When a group is ordered to move, the core lays out one
// spot per unit around the destination on a hexagonal grid spaced 21/20 x the largest unit
// diameter, keeps the spots a unit fits in that can be reached, and ranks them by walking
// distance from the destination (the larger of the straight distance and the flow-field path
// cost), so spots wrap around an obstacle instead of sitting behind it. This is done once per
// command: O(spots) plus a sort.
void World::plan_slots(MoveGroup& g, std::size_t count, Fixed radius) {
    g.slots.clear();
    if (count == 0) return;
    const Fixed s = radius * 2 * kSlotSpacingNum / kSlotSpacingDen;
    const Fixed row = s * 866 / 1000;  // sqrt(3) / 2.
    const FlowField* f = nullptr;
    if (!nav_.empty()) {
        const std::int64_t key = cell_key(g.point);
        if (key >= 0) f = &field_for(key);
    }
    std::vector<MoveSlot> cand;
    std::int32_t reach = 2;
    while (static_cast<std::size_t>(reach * reach) < count) ++reach;
    for (;; reach *= 2) {
        cand.clear();
        const Fixed limit = s * (reach + 1);
        for (std::int32_t j = -reach * 2; j <= reach * 2; ++j) {
            for (std::int32_t i = -reach - 1; i <= reach + 1; ++i) {
                const Vec2 off = {s * i + ((j & 1) ? s / 2 : Fixed{}), row * j};
                const Fixed straight = length(off);
                if (straight > limit) continue;
                const Vec2 p = g.point + off;
                Fixed key = straight;
                if (f) {
                    if (nav_.blocked_at(p) || !(resolve_circle(nav_, p, radius) == p)) continue;
                    const std::int32_t c = f->cost[static_cast<std::size_t>(nav_.cell_of(p))];
                    if (c == kUnreachable) continue;
                    key = std::max(key, Fixed::from_int(c) / kStraightCost);
                }
                cand.push_back({p, key, kNoUnit});
            }
        }
        if (cand.size() >= count || reach >= 64) break;
    }
    std::sort(cand.begin(), cand.end(), [](const MoveSlot& a, const MoveSlot& b) {
        if (a.key != b.key) return a.key < b.key;
        if (a.pos.y != b.pos.y) return a.pos.y < b.pos.y;
        return a.pos.x < b.pos.x;
    });
    if (cand.size() > count) cand.resize(count);
    g.slots = std::move(cand);
}

// INTERPRETATION (N4): spots are handed out when the order is given, so nobody has to cross the
// clump later. The group's approach direction runs from where its units enter the spot area
// (following the flow field from each unit to within the outermost spot's rank + 1 of the
// destination; straight in without terrain) to the destination. The units nearest the
// destination by path cost get the deepest spots (furthest along the approach direction), the
// last units the nearest ones: the front of the group walks into empty space and each row stops
// behind the one ahead. Spots and units are paired in rows of ceil(sqrt(n)), left to right
// across the approach direction, so paths do not cross. One pass per order: O(n x path length)
// to find the entry points, then two sorts.
void World::assign_slots(MoveGroup& g) {
    struct Member {
        std::int32_t cost;
        Fixed lateral;
        UnitId id;
        std::size_t index;
        Vec2 entry;
    };
    std::vector<Member> members;
    const FlowField* f = nullptr;
    if (!nav_.empty()) {
        const std::int64_t key = cell_key(g.point);
        if (key >= 0) f = &field_for(key);
    }
    if (g.slots.empty()) return;
    const Fixed area = g.slots.back().key + Fixed::from_int(1);
    const std::int32_t area_cost = static_cast<std::int32_t>((area.raw * kStraightCost) >> Fixed::kFracBits);
    Vec2 sum;
    for (std::size_t i = 0; i < units_.size(); ++i) {
        const Unit& u = units_[i];
        if (!u.alive() || u.move_group != g.id) continue;
        Member m{0, Fixed{}, u.id, i, u.pos};
        if (f && !nav_.blocked_at(u.pos) && f->cost[static_cast<std::size_t>(nav_.cell_of(u.pos))] != kUnreachable) {
            std::int32_t c = nav_.cell_of(u.pos);
            m.cost = f->cost[static_cast<std::size_t>(c)];
            for (int k = 0; k < 4096 && f->cost[static_cast<std::size_t>(c)] > area_cost; ++k) {
                const std::int32_t nxt = f->next[static_cast<std::size_t>(c)];
                if (nxt < 0) break;
                c = nxt;
                m.entry = nav_.cell_centre(c);
            }
        } else {
            const Vec2 d = u.pos - g.point;
            const Fixed len = length(d);
            m.cost = static_cast<std::int32_t>((len.raw * kStraightCost) >> Fixed::kFracBits);
            if (len > area) m.entry = g.point + d * (area / len);
        }
        sum = sum + (m.entry - g.point);
        members.push_back(m);
    }
    if (members.empty()) return;
    Vec2 dir = {-sum.x, -sum.y};  // From the entry side toward the destination.
    const Fixed dlen = length(dir);
    dir = dlen.raw > Fixed::kOne / 100 ? Vec2{dir.x / dlen, dir.y / dlen} : Vec2{Fixed{}, Fixed::from_int(-1)};
    const Vec2 perp = {-dir.y, dir.x};
    for (Member& m : members) {
        const Vec2 e = m.entry - g.point;
        m.lateral = e.x * perp.x + e.y * perp.y;
    }
    struct Spot {
        Fixed depth;
        Fixed lateral;
        std::size_t index;
    };
    std::vector<Spot> spots;
    for (std::size_t k = 0; k < g.slots.size(); ++k) {
        const Vec2 o = g.slots[k].pos - g.point;
        spots.push_back({o.x * dir.x + o.y * dir.y, o.x * perp.x + o.y * perp.y, k});
    }
    std::sort(spots.begin(), spots.end(), [](const Spot& a, const Spot& b) {
        if (a.depth != b.depth) return a.depth > b.depth;
        if (a.lateral != b.lateral) return a.lateral < b.lateral;
        return a.index < b.index;
    });
    std::sort(members.begin(), members.end(), [](const Member& a, const Member& b) {
        return a.cost < b.cost || (a.cost == b.cost && a.id < b.id);
    });
    std::size_t row = 1;
    while (row * row < members.size()) ++row;
    const std::size_t n = std::min(members.size(), spots.size());
    for (std::size_t start = 0; start < n; start += row) {
        const std::size_t end = std::min(n, start + row);
        std::sort(spots.begin() + static_cast<std::ptrdiff_t>(start), spots.begin() + static_cast<std::ptrdiff_t>(end),
                  [](const Spot& a, const Spot& b) { return a.lateral < b.lateral || (a.lateral == b.lateral && a.index < b.index); });
        std::sort(members.begin() + static_cast<std::ptrdiff_t>(start), members.begin() + static_cast<std::ptrdiff_t>(end),
                  [](const Member& a, const Member& b) { return a.lateral < b.lateral || (a.lateral == b.lateral && a.id < b.id); });
        for (std::size_t k = start; k < end; ++k) {
            Unit& u = units_[members[k].index];
            u.slot = static_cast<std::int32_t>(spots[k].index);
            g.slots[spots[k].index].owner = u.id;
        }
    }
}

// INTERPRETATION (N4): a unit without a spot (its spot was freed, or the group is larger than
// the open spots) claims a free one when it comes within 3 units of the ring of the best-ranked
// free spot (straight distance to the destination): the one that best trades rank against the
// walk to it (2 x rank + distance). Units closer to the destination claim first (then lower id).
// Spots of units that died or left the group are freed.
void World::claim_slots() {
    for (MoveGroup& g : groups_) {
        for (std::size_t k = 0; k < g.slots.size(); ++k) {
            const Unit* o = find(g.slots[k].owner);
            if (!o || !o->alive() || o->move_group != g.id || o->slot != static_cast<std::int32_t>(k)) {
                g.slots[k].owner = kNoUnit;
            }
        }
    }
    struct Claimer {
        Fixed dist;
        UnitId id;
        std::size_t index;
    };
    std::vector<Claimer> claimers;
    for (std::size_t i = 0; i < units_.size(); ++i) {
        const Unit& u = units_[i];
        if (!u.alive() || u.slot >= 0 || u.move_group == 0 || u.engaged != kNoUnit) continue;
        if (u.order != OrderKind::Move && u.order != OrderKind::AttackMove) continue;
        const MoveGroup* g = group(u.move_group);
        if (!g) continue;
        const MoveSlot* first_free = nullptr;  // Slots are ordered by rank.
        for (const MoveSlot& sl : g->slots) {
            if (sl.owner == kNoUnit) {
                first_free = &sl;
                break;
            }
        }
        if (!first_free) continue;
        const Fixed dist = length(g->point - u.pos);
        if (dist > first_free->key + kClaimMargin) continue;
        claimers.push_back({dist, u.id, i});
    }
    std::sort(claimers.begin(), claimers.end(), [](const Claimer& a, const Claimer& b) {
        return a.dist < b.dist || (a.dist == b.dist && a.id < b.id);
    });
    for (const Claimer& c : claimers) {
        Unit& u = units_[c.index];
        MoveGroup* g = group(u.move_group);
        std::int32_t best = -1;
        Fixed best_score;
        for (std::size_t k = 0; k < g->slots.size(); ++k) {
            const MoveSlot& sl = g->slots[k];
            if (sl.owner != kNoUnit) continue;
            const Fixed score = sl.key * kSlotWeight + length(sl.pos - u.pos);
            if (best < 0 || score < best_score) {
                best = static_cast<std::int32_t>(k);
                best_score = score;
            }
        }
        if (best < 0) continue;
        g->slots[static_cast<std::size_t>(best)].owner = u.id;
        u.slot = best;
        u.best_cost = -1;
        u.stall_ticks = 0;
    }

    // INTERPRETATION (N4): swaps. A unit can be walled off from its spot by group-mates that
    // reached their spots first, or blocked in a gap by one standing at its exit. When a moving
    // unit has made no progress for 0.5 s, or a unit stopped more than half a unit from its spot,
    // touches an arrived group-mate, and trading spots would shorten the pair's total walk to
    // their spots by at least half a unit, they trade:
    // both walk to their new spots. Every swap of stopped units cuts the group's total walk by
    // half a unit, so swapping ends.
    // In id order, each unit swaps at most once per tick, the group-mate nearest the mover's
    // spot first (lower id on ties).
    std::vector<std::uint8_t> swapped(units_.size(), 0);
    for (std::size_t i = 0; i < units_.size(); ++i) {
        Unit& a = units_[i];
        if (swapped[i] || !a.alive() || a.slot < 0 || a.engaged != kNoUnit) continue;
        MoveGroup* g = group(a.move_group);
        if (!g) continue;
        const MoveSlot& mine = g->slots[static_cast<std::size_t>(a.slot)];
        const Fixed my_dist = length(mine.pos - a.pos);
        const bool moving = a.order == OrderKind::Move || a.order == OrderKind::AttackMove;
        const bool stopped_short = a.arrived && a.order == OrderKind::Idle && my_dist > kSwapGain;
        if (!(moving && a.stall_ticks >= kSwapStallTicks) && !stopped_short) continue;
        std::size_t pick = units_.size();
        Fixed pick_dist;
        for (std::size_t j = 0; j < units_.size(); ++j) {
            const Unit& b = units_[j];
            if (j == i || swapped[j] || !b.alive() || b.move_group != g->id || b.slot < 0) continue;
            if (!b.arrived || b.order != OrderKind::Idle || b.engaged != kNoUnit) continue;
            if (length(b.pos - a.pos) > a.stats.radius + b.stats.radius + kTouchSlack) continue;
            const MoveSlot& theirs = g->slots[static_cast<std::size_t>(b.slot)];
            const Fixed d = length(mine.pos - b.pos);
            // Swap only when it shortens the pair's total walk to their spots by half a unit.
            if (!(d + length(theirs.pos - a.pos) + kSwapGain < my_dist + length(theirs.pos - b.pos))) continue;
            if (pick == units_.size() || d < pick_dist) {
                pick = j;
                pick_dist = d;
            }
        }
        // INTERPRETATION (N4): holes move out to their owner. If no touching swap helps, a
        // settled group-mate standing on its own spot next to the stuck unit's spot steps into
        // it, and the stuck unit takes the spot it leaves, when that spot is at least half a unit
        // nearer the stuck unit. Repeated, the empty spot works its way out of the clump to its
        // owner; each step shortens the owner's walk, so it ends.
        if (pick == units_.size()) {
            for (std::size_t j = 0; j < units_.size(); ++j) {
                const Unit& c = units_[j];
                if (j == i || swapped[j] || !c.alive() || c.move_group != g->id || c.slot < 0) continue;
                if (!c.arrived || c.order != OrderKind::Idle || c.engaged != kNoUnit) continue;
                const MoveSlot& theirs = g->slots[static_cast<std::size_t>(c.slot)];
                if (length(theirs.pos - c.pos) > kOnSpot) continue;
                if (length(mine.pos - c.pos) > (a.stats.radius + c.stats.radius) * 13 / 10) continue;
                const Fixed d = length(theirs.pos - a.pos);
                if (!(d + kSwapGain < my_dist)) continue;
                if (pick == units_.size() || d < pick_dist) {
                    pick = j;
                    pick_dist = d;
                }
            }
        }
        if (pick == units_.size()) continue;
        Unit& b = units_[pick];
        const OrderKind walk = moving ? a.order : OrderKind::Move;
        std::swap(a.slot, b.slot);
        g->slots[static_cast<std::size_t>(a.slot)].owner = a.id;
        g->slots[static_cast<std::size_t>(b.slot)].owner = b.id;
        for (Unit* x : {&a, &b}) {  // Both walk to their new spots.
            x->order = walk;
            x->arrived = false;
            x->best_cost = -1;
            x->stall_ticks = 0;
        }
        swapped[i] = swapped[pick] = 1;
    }
}

// INTERPRETATION (N4): a unit stops when it reaches its spot (see move_units). It also stops
// when it touches an arrived group-mate and either has made no progress toward its goal for
// 2 s (so a group never pushes forever) or has no spot and no spot is free (more units than
// open spots).
// Only units that had arrived before this phase count, so visit order cannot matter.
void World::update_arrivals() {
    std::vector<std::uint8_t> before(units_.size(), 0);
    for (std::size_t i = 0; i < units_.size(); ++i) before[i] = units_[i].alive() && units_[i].arrived;
    for (std::size_t i = 0; i < units_.size(); ++i) {
        Unit& u = units_[i];
        if (!u.alive() || u.engaged != kNoUnit) continue;
        if (u.order != OrderKind::Move && u.order != OrderKind::AttackMove) continue;
        const MoveSlot* sl = slot_of(u);
        const Vec2 goal = sl ? sl->pos : u.order_point;
        const std::int32_t progress = static_cast<std::int32_t>(length(goal - u.pos).raw / (Fixed::kOne / 100));
        if (u.best_cost < 0 || progress < u.best_cost - kProgressStep) {  // Real progress only.
            u.best_cost = progress;
            u.stall_ticks = 0;
        } else {
            ++u.stall_ticks;
        }
        bool may_stop = u.stall_ticks >= kStallTicks;
        if (!may_stop && !sl) {
            // No spot and none free (more units than open spots): stop on contact.
            const MoveGroup* g = group(u.move_group);
            may_stop = true;
            if (g) for (const MoveSlot& s : g->slots) if (s.owner == kNoUnit) may_stop = false;
        }
        if (!may_stop) continue;
        for (std::size_t j = 0; j < units_.size(); ++j) {
            if (!before[j] || j == i) continue;
            const Unit& o = units_[j];
            if (o.team != u.team || o.order != OrderKind::Idle || !(o.order_point == u.order_point)) continue;
            if (length(o.pos - u.pos) <= u.stats.radius + o.stats.radius + kTouchSlack) {
                u.order = OrderKind::Idle;
                u.arrived = true;
                break;
            }
        }
    }
}

// INTERPRETATION (N4): near the destination, group-mates do not collide. A unit that has its own
// spot and is not fighting is in its group's spot area when it is within the outermost spot's
// rank + 2 units of the destination. Two units of the same group that are both in the area pass
// through each other, so each walks straight onto its spot; spots never overlap, so the group
// still ends up apart. Units of other groups, enemies, terrain and units still on the way in
// collide as usual. O(units + groups).
std::vector<std::uint8_t> World::ghost_zone() const {
    std::vector<std::uint8_t> in(units_.size(), 0);
    for (std::size_t i = 0; i < units_.size(); ++i) {
        const Unit& u = units_[i];
        if (!u.alive() || u.slot < 0 || u.engaged != kNoUnit) continue;
        const MoveGroup* g = nullptr;
        for (const MoveGroup& m : groups_) if (m.id == u.move_group) g = &m;
        if (!g || g->slots.empty()) continue;
        const Fixed reach = g->slots.back().key + kGhostMargin;
        const Vec2 d = u.pos - g->point;
        if (d.x > reach || -d.x > reach || d.y > reach || -d.y > reach) continue;
        in[i] = length(d) <= reach;
    }
    return in;
}

// INTERPRETATION (I7, testing option B): units are soft circles pushed apart from one
// snapshot, so the result does not depend on visit order. In Soft mode each overlapping
// pair splits the overlap. In Anchored mode a unit attacking a target in range is not
// pushed by a unit that is not (friend or enemy): the other unit takes the whole overlap,
// so a holding line cannot be shoved and arrivals slide around it.
// O(n^2) for now; a spatial grid replaces this once the stress scenario needs it.
void World::separate_units() {
    std::vector<bool> anchored(units_.size(), false);
    if (collision_ == CollisionMode::Anchored) {
        for (std::size_t i = 0; i < units_.size(); ++i) {
            const Unit& u = units_[i];
            if (!u.alive() || u.engaged == kNoUnit) continue;
            const Unit* t = find(u.engaged);
            anchored[i] = t && t->alive() && in_attack_range(u, *t);
        }
        // INTERPRETATION (G5): a unit taking biomass from a site is anchored too.
        for (std::size_t i = 0; i < units_.size(); ++i) {
            if (units_[i].alive() && units_[i].gather_phase == GatherPhase::Picking) anchored[i] = true;
        }
    }
    const std::vector<std::uint8_t> ghost = ghost_zone();
    std::vector<Vec2> push(units_.size());
    for (std::size_t i = 0; i < units_.size(); ++i) {
        const Unit& a = units_[i];
        if (!a.alive()) continue;
        for (std::size_t j = i + 1; j < units_.size(); ++j) {
            const Unit& b = units_[j];
            if (!b.alive()) continue;
            if (ghost[i] && ghost[j] && a.move_group == b.move_group) continue;
            const Fixed min_dist = a.stats.radius + b.stats.radius;
            const Vec2 d = b.pos - a.pos;
            // Cheap reject before the square root.
            if (d.x >= min_dist || -d.x >= min_dist || d.y >= min_dist || -d.y >= min_dist) continue;
            const Fixed dist = length(d);
            if (dist >= min_dist) continue;
            const Fixed overlap = min_dist - dist;
            Vec2 n;
            if (dist.raw == 0) {
                n = {Fixed::from_int(1), Fixed{}};  // Exactly stacked: split along x, lower id left.
            } else {
                n = {d.x / dist, d.y / dist};
            }
            // INTERPRETATION (N8): every push is turned slightly (1/8 of the normal, always the
            // same way round), so units meeting exactly head-on slide past each other instead of
            // locking into a single-file line.
            n = {n.x - n.y / 8, n.y + n.x / 8};
            Fixed push_a = overlap / 2;
            Fixed push_b = overlap / 2;
            // INTERPRETATION (N4): an arrived unit is not pushed by a friend still moving to the
            // same destination; the mover takes the whole overlap and slides around it.
            const auto settled_for = [](const Unit& still, const Unit& mover) {
                return still.arrived && still.order == OrderKind::Idle && still.team == mover.team &&
                       (mover.order == OrderKind::Move || mover.order == OrderKind::AttackMove) &&
                       still.order_point == mover.order_point;
            };
            const bool a_holds = settled_for(a, b) && !anchored[j];
            const bool b_holds = settled_for(b, a) && !anchored[i];
            // INTERPRETATION (N7): right of way. When two units both moving on an order collide,
            // the one closer to its goal takes a quarter of the overlap and the other three
            // quarters (lower id on ties), so a jam drains front first instead of locking up.
            const bool both_moving = a.goal_dist.raw >= 0 && b.goal_dist.raw >= 0 && !anchored[i] && !anchored[j];
            if (a_holds || b_holds) {
                push_a = a_holds ? Fixed{} : overlap;
                push_b = a_holds ? overlap : Fixed{};
            } else if (both_moving) {
                const bool a_first = a.goal_dist < b.goal_dist || (a.goal_dist == b.goal_dist && a.id < b.id);
                push_a = a_first ? overlap / 4 : overlap - overlap / 4;
                push_b = overlap - push_a;
            } else if (anchored[i] && !anchored[j]) {
                push_a = Fixed{};
                push_b = overlap;
            } else if (anchored[j] && !anchored[i]) {
                push_a = overlap;
                push_b = Fixed{};
            }
            push[i] = push[i] - n * push_a;
            push[j] = push[j] + n * push_b;
        }
    }
    for (std::size_t i = 0; i < units_.size(); ++i) units_[i].pos += push[i];
}

// Projectiles fired on earlier ticks move first; arrivals join this tick's hits.
void World::fly_projectiles() {
    std::vector<Projectile> in_flight;
    in_flight.reserve(projectiles_.size());
    for (Projectile& p : projectiles_) {
        const Unit* t = find(p.target);
        // A projectile whose target is already dead is lost (combat-spec#attack-timing).
        if (!t || !t->alive()) continue;
        if (length(t->pos - p.pos) <= p.speed_per_tick) {
            // Armor is read on arrival, so effects applied during flight count.
            hits_.push_back({p.attacker, p.target, final_hit_damage(p.raw_damage, t->armor_vs(p.channel)), true});
            continue;
        }
        p.pos = step_toward(p.pos, t->pos, p.speed_per_tick);
        in_flight.push_back(p);
    }
    projectiles_.swap(in_flight);
}

void World::resolve_attacks() {
    fly_projectiles();

    // Attack timing (combat-spec#hit-resolution-and-friendly-fire): a unit attacks at once
    // when its target is in range and its weapon is ready, then waits attack_interval_ticks.
    // The cooldown runs every tick, in range or not, so stepping out and back in between
    // attacks loses nothing.
    for (Unit& u : units_) {
        if (!u.alive()) continue;
        if (u.cooldown_ticks > 0) --u.cooldown_ticks;
        const Unit* t = u.engaged != kNoUnit ? find(u.engaged) : nullptr;
        if (!t || !t->alive() || u.cooldown_ticks > 0 || !in_attack_range(u, *t)) continue;
        u.cooldown_ticks = u.stats.attack_interval_ticks;
        if (u.stats.projectile_speed_per_second.raw <= 0) {
            hits_.push_back({u.id, t->id, final_hit_damage(u.stats.raw_damage, t->armor_vs(u.stats.damage_channel)), false});
        } else {
            projectiles_.push_back({next_projectile_id_++, u.id, u.team, t->id, u.pos,
                                    u.stats.projectile_speed_per_second / kTicksPerSecond,
                                    u.stats.raw_damage, u.stats.damage_channel});
        }
    }

    // All hits of a tick land together, then deaths are checked
    // (combat-spec#hit-resolution-and-friendly-fire): an identical 1v1 is a mutual kill.
    for (const HitEvent& h : hits_) {
        Unit* t = find_mut(h.target);
        const Unit* a = find(h.attacker);
        t->hp -= h.damage;
        t->last_attacker = h.attacker;
        if (t->first_damaged_tick < 0) t->first_damaged_tick = tick_;
        damage_by_team_[a->team] += h.damage;
        hits_by_team_[a->team] += 1;
    }
    for (Unit& u : units_) {
        if (u.hp <= 0 && u.death_tick < 0) {
            u.hp = 0;
            u.death_tick = tick_;
            u.engaged = kNoUnit;
        }
    }
}

TeamTotals World::team_totals(std::uint8_t team) const {
    TeamTotals t;
    for (const Unit& u : units_) {
        if (u.team != team || !u.alive()) continue;
        ++t.alive;
        t.hp += u.hp;
    }
    t.damage_dealt = damage_by_team_[team];
    t.hits_landed = hits_by_team_[team];
    for (const Unit& u : units_) {
        if (u.team == team && u.alive()) t.in_transit += u.carried;
    }
    t.credited = credited_by_team_[team];
    t.deposits = deposits_by_team_[team];
    t.round_trip_ticks = trip_ticks_by_team_[team];
    t.round_trips = trips_by_team_[team];
    return t;
}

std::uint64_t World::state_hash() const {
    Hasher h;
    h.u64(seed_);
    h.u64(static_cast<std::uint64_t>(collision_));
    h.i64(tick_);
    h.u64(next_id_);
    for (const Unit& u : units_) {
        h.u64(u.id);
        h.u64(u.team);
        h.fx(u.pos.x);
        h.fx(u.pos.y);
        h.i64(u.hp);
        h.u64(static_cast<std::uint64_t>(u.order));
        h.fx(u.order_point.x);
        h.fx(u.order_point.y);
        h.u64(u.order_target);
        h.u64(u.engaged);
        h.u64(u.last_attacker);
        h.i64(u.cooldown_ticks);
        h.i64(u.first_damaged_tick);
        h.i64(u.death_tick);
        const UnitStats& s = u.stats;
        h.i64(s.max_hp);
        h.i64(s.raw_damage);
        h.u64(static_cast<std::uint64_t>(s.damage_channel));
        h.i64(s.armor_physical);
        h.i64(s.armor_siege);
        h.i64(s.attack_interval_ticks);
        h.fx(s.attack_range);
        h.fx(s.acquire_range);
        h.fx(s.speed_per_second);
        h.fx(s.radius);
        h.fx(s.projectile_speed_per_second);
        h.i64(s.carry_capacity);
        h.u64(u.arrived ? 1 : 0);
        h.u64(u.move_group);
        h.i64(u.slot);
        h.i64(u.best_cost);
        h.i64(u.stall_ticks);
        h.u64(u.gather_site);
        h.i64(u.gather_patch);
        h.u64(static_cast<std::uint64_t>(u.gather_phase));
        h.i64(u.carried);
        h.i64(u.reserved);
        h.i64(u.lock_ticks);
        h.i64(u.last_deposit_tick);
    }
    h.u64(next_group_id_);
    for (const MoveGroup& g : groups_) {
        h.u64(g.id);
        h.u64(g.team);
        h.fx(g.point.x);
        h.fx(g.point.y);
        for (const MoveSlot& sl : g.slots) {
            h.fx(sl.pos.x);
            h.fx(sl.pos.y);
            h.fx(sl.key);
            h.u64(sl.owner);
        }
    }
    h.i64(terrain_.width);
    h.i64(terrain_.height);
    if (!terrain_.blocked.empty()) h.bytes(terrain_.blocked.data(), terrain_.blocked.size());
    for (const ResourceSite& s : sites_) {
        h.u64(s.id);
        h.fx(s.pos.x);
        h.fx(s.pos.y);
        h.fx(s.radius);
        h.i64(s.pulse_interval_ticks);
        h.i64(s.pulse_amount);
        h.i64(s.stock_cap);
        h.i64(s.stock);
        h.i64(s.reserved);
        h.i64(s.pulse_progress);
        h.u64(static_cast<std::uint64_t>(s.state));
        h.u64(s.implicit_patch ? 1 : 0);
        for (const ResourcePatch& p : s.patches) {
            h.fx(p.pos.x);
            h.fx(p.pos.y);
            h.fx(p.radius);
            h.i64(p.stock);
            h.i64(p.reserved);
            h.i64(p.cap);
        }
    }
    for (const Hive& hv : hives_) {
        h.u64(hv.id);
        h.u64(hv.team);
        h.fx(hv.pos.x);
        h.fx(hv.pos.y);
        h.fx(hv.radius);
        h.fx(hv.deposit_range);
    }
    for (std::size_t t = 0; t < credited_by_team_.size(); ++t) {
        if (credited_by_team_[t] != 0) {
            h.u64(t);
            h.i64(credited_by_team_[t]);
        }
    }
    h.u64(next_projectile_id_);
    for (const Projectile& p : projectiles_) {
        h.u64(p.id);
        h.u64(p.attacker);
        h.u64(p.team);
        h.u64(p.target);
        h.fx(p.pos.x);
        h.fx(p.pos.y);
        h.fx(p.speed_per_tick);
        h.i64(p.raw_damage);
        h.u64(static_cast<std::uint64_t>(p.channel));
    }
    return h.h;
}

}  // namespace onward
