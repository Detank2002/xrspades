// Boss module implementation: ball composition at spawn, phase logic in
// tick, damage handling, and the network packets. The spawn builds the
// ball once and the full packet carries it whole; the walk is a centre
// that keeps the ground surface under its bottom, asks the host's nav
// field for the way in, and takes a straight bearing while hunting.
// See Boss.h for the data structures and tuning constants.

#include "Boss.h"

#include <algorithm>
#include <cmath>

#include "SolidMap.h"

// Knockback tuning values and the chase leap cadence, set by the client.
// The training server is a standalone library linked by tests that do not
// link Core, so the console variables (a Core feature) live in the client
// half: the client reads them once a frame while a boss stands and hands
// the values here. Defaults: 0.1 block per damage point, spent over
// 0.25 s, capped at 24 blocks/s.
namespace {
float s_knock_per_hp = 0.1F;
float s_knock_spend = 0.25F;
float s_knock_max_speed = 24.0F;
float s_chase_leap_every = 3.0F;   // seconds between chase leap attempts
float s_chase_leap_chance = 0.5F;  // probability an attempt leaps
}  // namespace

namespace boss {

// Client entry point for the console settings, called once a frame
// while a boss stands (see BossEntity.cpp). Defined here, declared in
// Boss.h.
void set_shove_tunables(float per_hp, float spend, float cap,
                        float leap_every, float leap_chance) {
    s_knock_per_hp = per_hp;
    s_knock_spend = spend;
    s_knock_max_speed = cap;
    s_chase_leap_every = leap_every;
    s_chase_leap_chance = leap_chance;
}

namespace {

// Top surface z of the column under a bottom at world z. Z counts down:
// the sky is at low z, and a column's surface is its topmost solid voxel
// (smallest z of the run), the same value the walkers' field keeps. Two
// cases: if the bottom's own layer is solid - sunk into a step, or
// resting on its surface - return the run's top face, however deep the
// bottom sank into it (a one-block stair answers the stair's own face,
// never the voxel under it; returning the wrong one was the bug that
// kept the boss at one z while the stairs rose under it). Otherwise the
// layer is air - a ledge - and the answer is the first solid below.
// A run the bottom is inside is the ground even when another surface
// lies under it (a boss inside a tunnel keeps the tunnel's floor), and a
// run that opens above the bottom never counts (a boss on a tunnel's
// roof keeps the roof). The void answers 64, the bedrock plane.
int ground_z(const SolidMap& map, int x, int y, float bottom) {
    int z = static_cast<int>(std::floor(bottom));
    if (z < 0) z = 0;
    if (z < 64 && map.solid(x, y, z)) {
        // inside a run: return the run's own top face
        while (z > 0 && map.solid(x, y, z - 1))
            --z;
        return z;
    }
    for (; z < 64; ++z)
        if (map.solid(x, y, z)) return z;
    return 64;
}

constexpr double kTwoPi = 6.28318530717958647692;

} // namespace

void BossWorld::spawn(const SolidMap& map, const Vec3& at, int hp_max) {
    // wire id: first free slot, never 0 (which no entity uses)
    std::uint8_t id = 1;
    for (;;) {
        bool taken = false;
        for (const Boss& b : bosses)
            if (b.id == id) { taken = true; break; }
        if (!taken) break;
        if (id == 255) return;  // 255 bosses is the wire limit
        ++id;
    }

    Boss b;
    b.id = id;
    b.hp = b.hp_max = hp_max;
    b.pos = at;
    // ground the ball before it stands: the bottom rests on the column's
    // surface
    const int gz = ground_z(map, static_cast<int>(std::floor(at.x)),
                            static_cast<int>(std::floor(at.y)), at.z + kRadius);
    b.pos.z = static_cast<float>(gz) - kRadius;

    // Composition: one exemplar of each outfit's six pieces, 54 in all,
    // scattered over the sphere by area. A small LCG seeded by the boss id
    // picks each piece a place (asin over the whole latitude, theta over
    // the whole circle - no band, no spiral, limbs over the entire
    // sphere) and its own tilt around the outward axis, so the pieces
    // lie at every angle and the client sinks them to mixed depths:
    // an agglomerate, not a shell. The seed is deterministic: every
    // boss composes differently, and the same boss composes the same
    // way every time.
    std::uint32_t s = 0x5eed123u ^
                     (static_cast<std::uint32_t>(id) * 2654435761u);
    auto unit = [&s]() {
        s = s * 1664525u + 1013904223u;
        return static_cast<double>(s >> 8) * (1.0 / 16777216.0);
    };
    b.pieces.resize(54);
    for (int i = 0; i < 54; ++i) {
        Piece& p = b.pieces[static_cast<size_t>(i)];
        p.variant = static_cast<std::uint8_t>(i / 6);
        p.part = static_cast<std::uint8_t>(i % 6);
        p.alive = true;
        const double u = unit();
        const double v = unit();
        const double w = unit();
        p.phi = static_cast<float>(std::asin(2.0 * u - 1.0));
        p.theta = static_cast<float>(std::fmod(kTwoPi * v, kTwoPi));
        p.orient = static_cast<float>(kTwoPi * w);
    }
    bosses.push_back(b);
}

void BossWorld::tick(Nav& nav, const SolidMap& map,
                     const std::vector<Target>& people, Host& host,
                     double now, double dt) {
    // phase transitions, each resetting its own clocks
    auto enter_seek = [&](Boss& b) {
        b.phase = Boss::Phase::Seek;
        b.phase_at = now;
        b.leaping = false;
    };
    auto enter_melee = [&](Boss& b) {
        b.phase = Boss::Phase::Melee;
        b.phase_at = now;
        b.melee_taken = 0;
    };
    auto enter_ranged = [&](Boss& b) {
        b.phase = Boss::Phase::Ranged;
        b.phase_at = now;
        b.shots_left = kRangedShots;
        b.next_shot = now + kTellTime;
        // green tell: lit once, it covers the whole window the burst
        // waits out
        host.boss_smoke(proto::SmokeStyle::Spray,
                        Vec3{b.pos.x, b.pos.y, b.pos.z}, 2,
                        0x00, 0xFF, 0x00, 0xFF, 1, 1);
    };
    auto enter_fury = [&](Boss& b) {
        b.phase = Boss::Phase::Fury;
        b.phase_at = now;
        b.next_spit = now + 0.5;  // short delay before the first throw
        b.next_smoke = now;
        b.next_dig = now;
        b.next_heal_smoke = now;
        b.fury_due = false;  // request consumed
    };

    // The bite on a turret target: the dig stroke that eats the gun's
    // own column, both blocks of it. The host's own upkeep takes the
    // gun down the tick the column stops standing.
    auto dig_at_target = [&](const Target& at) {
        const int col = static_cast<int>(std::floor(at.pos.x));
        const int row = static_cast<int>(std::floor(at.pos.y));
        const int top = static_cast<int>(std::floor(at.pos.z));
        host.boss_dig(col, row, top, top - 1);
    };

    for (Boss& b : bosses) {
        if (!b.alive) continue;
        // --- target selection: the heat first, then the nearest ---
        // Rest drains the ledger; damage fills it. The hottest entry
        // holds the hunt, whatever the distance; a world with no heat
        // falls back to the nearest player. A turret never stands in
        // for one.
        for (auto it = b.aggro.begin(); it != b.aggro.end();) {
            it->second -= kAggroDecay * static_cast<float>(dt);
            if (it->second <= 0.0F)
                it = b.aggro.erase(it);
            else
                ++it;
        }
        const Target* at = nullptr;
        float heat = 0.0F;
        for (const Target& q : people) {
            const auto it = b.aggro.find(q.id);
            if (it == b.aggro.end()) continue;
            if (it->second > heat) { heat = it->second; at = &q; }
        }
        if (at == nullptr) {
            float bestd = -1.0F;
            for (const Target& q : people) {
                if (q.id >= kTurretTargetBase) continue;
                const float dx = q.pos.x - b.pos.x, dy = q.pos.y - b.pos.y;
                const float d2 = dx * dx + dy * dy;
                if (at == nullptr || d2 < bestd) { bestd = d2; at = &q; }
            }
        }
        const float hunt_d =
            at != nullptr
                ? std::sqrt((at->pos.x - b.pos.x) * (at->pos.x - b.pos.x) +
                            (at->pos.y - b.pos.y) * (at->pos.y - b.pos.y))
                : 0.0F;
        const bool in_reach =
            at != nullptr &&
            hunt_d > 0.001F;   // same spot: distance decides, not reach
        // a turret on the hunt: the bite is the dig, not the crush
        const bool turret_at = at != nullptr && at->id >= kTurretTargetBase;

        // --- phase thresholds: damage-driven ones first ---
        // The flee gets its full heal: no threshold interrupts it
        // halfway, and the fury never triggers during a flee.
        const float share = static_cast<float>(b.hp) /
                            static_cast<float>(b.hp_max > 0 ? b.hp_max : 1);
        if (b.phase != Boss::Phase::Flee && share > 0.0F &&
            share <= kFleeHpShare && b.heals_spent < kHealPhasesMax) {
            // a life allows only kHealPhasesMax flee phases: after the
            // last one, the threshold no longer triggers
            ++b.heals_spent;
            b.phase = Boss::Phase::Flee;
            b.phase_at = now;
            b.next_leap = now;
            b.next_smoke = now;
            b.leaping = false;
            b.heal_acc = 0.0;
            // the flee heals everything lost so far, once: damage taken
            // while it runs counts against hp, never against this
            // ledger
            b.heal_due = static_cast<double>(b.hp_max - b.hp);
            b.fury_due = false;
        } else if (b.fury_due && b.phase != Boss::Phase::Flee &&
                   b.phase != Boss::Phase::Fury) {
            // fury trigger: 500 damage within 3 seconds, or an hp share
            // crossed by damage alone - healing never triggers it
            enter_fury(b);
        }

        // --- desired movement ---
        float dirx = 0.0F, diry = 0.0F, speed = 0.0F;
        b.chase = false;
        if (b.phase == Boss::Phase::Seek) {
            if (in_reach) enter_melee(b);
        }
        if (b.phase == Boss::Phase::Melee) {
            if (!in_reach) {
                enter_seek(b);
            } else {
                b.chase = true;
                dirx = (at->pos.x - b.pos.x) / hunt_d;
                diry = (at->pos.y - b.pos.y) / hunt_d;
                speed = kMeleeSpeed;  // the crush run rides at a player's sprint
                // crush reach: the run closes to kCrushCover of the
                // target, bites from directly over it, then stands off.
                // At arm's length the bite read as an attack that never
                // connected. A turret takes the dig stroke instead:
                // its column gone, the server's own upkeep takes the
                // gun down, and the hunt never stands off it.
                const float dz = std::fabs(at->pos.z - b.pos.z);
                if (turret_at && hunt_d <= kTurretDigReach && dz <= 6.0F) {
                    if (now >= b.next_crush) {
                        b.next_crush = now + kCrushEvery;
                        dig_at_target(*at);
                    }
                } else if (!turret_at && hunt_d <= kCrushCover &&
                           dz <= 5.0F) {
                    if (now >= b.next_crush) {
                        b.next_crush = now + kCrushEvery;
                        host.boss_crush(b.pos, kCrushHurt);
                    }
                    enter_ranged(b);
                } else if (!turret_at &&
                           (now - b.phase_at >= kMeleeTimeout ||
                            static_cast<float>(b.melee_taken) >=
                                kMeleeGiveUp)) {
                    enter_ranged(b);
                }
            }
        }
        if (b.phase == Boss::Phase::Ranged) {
            if (!in_reach) {
                enter_seek(b);
            } else {
                b.chase = true;
                // hold the band: in to it, off it, standing in the middle
                if (hunt_d > kRangedBand + 3.0F) {
                    dirx = (at->pos.x - b.pos.x) / hunt_d;
                    diry = (at->pos.y - b.pos.y) / hunt_d;
                    speed = kChaseSpeed;
                } else if (hunt_d < kRangedBand - 3.0F) {
                    dirx = (b.pos.x - at->pos.x) / hunt_d;
                    diry = (b.pos.y - at->pos.y) / hunt_d;
                    speed = kChaseSpeed * 0.7F;
                }
                // burst bolts, fired after the tell window
                if (now >= b.next_shot) {
                    host.boss_spit(Vec3{b.pos.x, b.pos.y, b.pos.z},
                                   at->pos);
                    --b.shots_left;
                    b.next_shot = now + kRangedGap;
                    if (b.shots_left <= 0) enter_melee(b);
                }
                // a player under it still takes the crush
                const float dz = std::fabs(at->pos.z - b.pos.z);
                if (hunt_d <= kCrushRange && dz <= 5.0F &&
                    now >= b.next_crush) {
                    b.next_crush = now + kCrushEvery;
                    host.boss_crush(b.pos, kCrushHurt);
                }
            }
        }
        if (b.phase == Boss::Phase::Fury) {
            if (now - b.phase_at >= kFuryTime) {
                // fury duration spent: return to the crush run, which
                // hands itself back to seek when nobody shows
                enter_melee(b);
            } else {
                if (in_reach) {
                    b.chase = true;
                    dirx = (at->pos.x - b.pos.x) / hunt_d;
                    diry = (at->pos.y - b.pos.y) / hunt_d;
                    speed = kMeleeSpeed;  // the fury rides the crush run's speed
                    // one head throw per second beside the crush:
                    // the boomer's head in place of the acid bolt
                    if (now >= b.next_spit) {
                        b.next_spit = now + kFurySpitEvery;
                        host.boss_head(Vec3{b.pos.x, b.pos.y, b.pos.z},
                                       at->pos);
                    }
                    const float dz = std::fabs(at->pos.z - b.pos.z);
                    if (turret_at && hunt_d <= kTurretDigReach &&
                        dz <= 6.0F) {
                        // the fury's bite on the builder's works: the
                        // dig stroke eats the gun's column, at the
                        // crush's own beat, and the fury runs on
                        if (now >= b.next_crush) {
                            b.next_crush = now + kCrushEvery;
                            dig_at_target(*at);
                        }
                    } else if (hunt_d <= kCrushRange && dz <= 5.0F &&
                               now >= b.next_crush) {
                        b.next_crush = now + kCrushEvery;
                        // the crush connected: the fury ends and the
                        // crush run takes over
                        if (host.boss_crush(b.pos, kCrushHurt))
                            enter_melee(b);
                    }
                }
                // red smoke at its own cadence throughout
                if (now >= b.next_smoke) {
                    b.next_smoke = now + kFurySmokeEvery;
                    host.boss_smoke(proto::SmokeStyle::Cloud,
                                    Vec3{b.pos.x, b.pos.y,
                                         b.pos.z - kRadius},
                                    3, 0xFF, 0x20, 0x20, 0xE8, 1, 2);
                }
                // fury heal from kHealHpShare: hp regenerates while
                // the phase runs, blue smoke at its own cadence
                if (share <= kHealHpShare && b.hp < b.hp_max) {
                    b.heal_acc += static_cast<double>(b.hp_max) /
                                  kHealSeconds * dt;
                    const int whole = static_cast<int>(b.heal_acc);
                    if (whole > 0) {
                        b.heal_acc -= whole;
                        b.hp = b.hp < b.hp_max - whole ? b.hp + whole
                                                       : b.hp_max;
                    }
                    if (now >= b.next_heal_smoke) {
                        b.next_heal_smoke = now + kHealSmokeEvery;
                        // heal smoke, a hanging cloud at the boss centre
                        host.boss_smoke(proto::SmokeStyle::Cloud,
                                        Vec3{b.pos.x, b.pos.y, b.pos.z},
                                        4, 0xA8, 0xC8, 0xFF, 0xE8, 1, 2);
                    }
                }
            }
        }
        if (b.phase == Boss::Phase::Flee) {
            // full heal: hp regenerates until everything lost entering
            // the flee is given back - damage taken while it runs eats
            // hp directly, never the ledger
            if (b.hp < b.hp_max) {
                b.heal_acc += static_cast<double>(b.hp_max) /
                              kHealSeconds * dt;
                const int whole = static_cast<int>(b.heal_acc);
                if (whole > 0) {
                    b.heal_acc -= whole;
                    b.heal_due -= whole;
                    b.hp = b.hp < b.hp_max - whole ? b.hp + whole
                                                   : b.hp_max;
                }
            }
            if (now >= b.next_smoke) {
                b.next_smoke = now + kHealSmokeEvery;
                host.boss_smoke(proto::SmokeStyle::Cloud,
                                Vec3{b.pos.x, b.pos.y, b.pos.z},
                                4, 0xA8, 0xC8, 0xFF, 0xE8, 1, 2);
            }
            if (b.hp >= b.hp_max || b.heal_due <= 0.0) {
                // heal complete - or the ledger spent on damage that
                // kept coming: either way the fight resumes, with hp
                // counted as it stands
                enter_seek(b);
            } else if (at != nullptr && hunt_d > 0.001F && !b.leaping) {
                // away from the nearest player, on its own cadence
                dirx = (b.pos.x - at->pos.x) / hunt_d;
                diry = (b.pos.y - at->pos.y) / hunt_d;
                speed = kPathSpeed;
                // map walls block the flee: where the way out would
                // cross the kEdgeMargin band, the outward axis is
                // zeroed and the flee slides along the border line
                // instead
                const float edge_max_x =
                    static_cast<float>(SolidMap::SIZE_X) - kEdgeMargin;
                const float edge_max_y =
                    static_cast<float>(SolidMap::SIZE_Y) - kEdgeMargin;
                const float lookx = b.pos.x + dirx * kEdgeLook;
                const float looky = b.pos.y + diry * kEdgeLook;
                if (lookx < kEdgeMargin || lookx > edge_max_x ||
                    looky < kEdgeMargin || looky > edge_max_y) {
                    if (lookx < kEdgeMargin || lookx > edge_max_x)
                        dirx = 0.0F;
                    if (looky < kEdgeMargin || looky > edge_max_y)
                        diry = 0.0F;
                    const float l = std::sqrt(dirx * dirx + diry * diry);
                    if (l > 0.001F) {
                        dirx /= l;
                        diry /= l;
                    } else {
                        // facing the border head on: take the tangent,
                        // the side whose path stays inside the map
                        const float tx = (b.pos.x - at->pos.x) / hunt_d;
                        const float ty = (b.pos.y - at->pos.y) / hunt_d;
                        dirx = -ty;
                        diry = tx;
                        if (b.pos.x + dirx * kEdgeLook < kEdgeMargin ||
                            b.pos.x + dirx * kEdgeLook > edge_max_x ||
                            b.pos.y + diry * kEdgeLook < kEdgeMargin ||
                            b.pos.y + diry * kEdgeLook > edge_max_y) {
                            dirx = ty;
                            diry = -tx;
                        }
                    }
                }
                if (now >= b.next_leap && b.vel.z == 0.0F) {
                    b.next_leap = now + kFleeLeapEvery;
                    b.leaping = true;
                    b.vel.x = dirx * kLeapSpeed;
                    b.vel.y = diry * kLeapSpeed;
                    b.vel.z = -kLeapUp;  // z down: upward is negative
                }
            }
        }

        // --- wall avoidance after failed digging ---
        // After its breaker strokes went unanswered, the boss stops
        // pressing the wall and follows its flank instead: the tangent
        // of the held bearing, for the avoidance duration, so the way
        // around opens where the way through did not.
        if (now < b.avoid_until && speed > 0.0F && !b.leaping) {
            dirx = b.avoid_x;
            diry = b.avoid_y;
        }

        // --- chase leap ---
        // The hunt adds a leap of its own: rarer than the flee's
        // (a probability on a slower clock rather than a fixed
        // cadence), flown on the same arc toward the target - the
        // boss closes ground in one bound when the roll passes, and
        // walks between attempts.
        if (b.chase && !b.leaping && speed > 0.0F && b.vel.z == 0.0F &&
            now >= b.next_leap) {
            const double roll =
                std::fmod(std::fabs(std::sin(now * 12.9898 +
                                             b.id * 78.233)) *
                              43758.5453,
                          1.0);
            b.next_leap = now + (double)s_chase_leap_every;
            if (roll < (double)s_chase_leap_chance) {
                b.leaping = true;
                b.vel.x = dirx * kLeapSpeed;
                b.vel.y = diry * kLeapSpeed;
                b.vel.z = -kLeapUp;  // z down: upward is negative
            }
        }

        // --- path following, when no player holds the fight ---
        // Asked only where the phases stand down: the seek's own road,
        // and the fury's while nobody shows.
        if (speed == 0.0F && !b.leaping &&
            (b.phase == Boss::Phase::Seek || b.phase == Boss::Phase::Fury)) {
            // nav query on its own cadence: the same field the horde
            // walks, so the boss follows the road around whatever has
            // been built since
            if (now >= b.next_path_ask) {
                b.next_path_ask = now + kPathAskEvery;
                int tx = 0, ty = 0, tz = 0;
                const int cx = static_cast<int>(b.pos.x);
                const int cy = static_cast<int>(b.pos.y);
                const int foot = static_cast<int>(std::lround(b.pos.z + kRadius));
                if (nav.next_step(cx, cy, foot, tx, ty, tz)) {
                    b.step_tx = static_cast<float>(tx) + 0.5F;
                    b.step_ty = static_cast<float>(ty) + 0.5F;
                    b.step_valid = true;
                } else {
                    b.step_valid = false;  // at the core, or nowhere to go
                }
            }
            if (b.step_valid) {
                const float dx = b.step_tx - b.pos.x;
                const float dy = b.step_ty - b.pos.y;
                const float l = std::sqrt(dx * dx + dy * dy);
                if (l > 0.05F) {
                    dirx = dx / l;
                    diry = dy / l;
                    speed = kPathSpeed;
                }
            }
        }

        // --- the move itself, with the wall veto ---
        // A face taller than kMaxClimb at the destination cell refuses
        // the step - except in the fury, where the breaker stroke cuts
        // the band between its top and a climb under the feet (never
        // below), and the boss rolls through the breach on the next
        // beat.
        float moved = 0.0F;
        if (b.leaping) {
            // free arc: no fall damage, the ground decides the landing.
            // Whatever the arc would meet, the breaker stroke clears
            // it on its own cadence - a leap never passes through a
            // wall, it digs its way through band by band.
            const float nx = b.pos.x + b.vel.x * dt;
            const float ny = b.pos.y + b.vel.y * dt;
            if (now >= b.next_dig) {
                b.next_dig = now + kFuryDigEvery;
                const int z_top =
                    static_cast<int>(std::floor(b.pos.z - kRadius)) - 1;
                const int z_bot =
                    static_cast<int>(std::floor(b.pos.z + kRadius));
                for (int dx = -2; dx <= 2; ++dx)
                    for (int dy = -2; dy <= 2; ++dy)
                        host.boss_dig(
                            static_cast<int>(std::floor(nx)) + dx,
                            static_cast<int>(std::floor(ny)) + dy,
                            z_top, z_bot);
            }
            b.pos.x = nx;
            b.pos.y = ny;
            const float hop = std::sqrt(b.vel.x * b.vel.x +
                                        b.vel.y * b.vel.y) * dt;
            moved = hop;
            if (hop > 0.0F) b.yaw = std::atan2(b.vel.x, b.vel.y);
        } else if (speed > 0.0F) {
            const float nx = b.pos.x + dirx * speed * dt;
            const float ny = b.pos.y + diry * speed * dt;
            const float bottom = b.pos.z + kRadius;
            const int gz = ground_z(map, static_cast<int>(std::floor(nx)),
                                    static_cast<int>(std::floor(ny)), bottom);
            if (bottom - static_cast<float>(gz) <= kMaxClimb) {
                b.pos.x = nx;
                b.pos.y = ny;
                moved = speed * dt;
            } else if ((b.phase == Boss::Phase::Fury ||
                        b.phase == Boss::Phase::Flee) &&
                       now >= b.next_dig) {
                // breaker stroke over the boss's breadth - in the
                // fury on the hunt, and in the flee between leaps:
                // the way out owes the walls nothing
                b.next_dig = now + kFuryDigEvery;
                const int cx = static_cast<int>(std::floor(nx));
                const int cy = static_cast<int>(std::floor(ny));
                const int z_to =
                    static_cast<int>(std::floor(bottom - kMaxClimb));
                for (int dx = -1; dx <= 1; ++dx)
                    for (int dy = -1; dy <= 1; ++dy)
                        host.boss_dig(cx + dx, cy + dy, gz, z_to);
            }
        }

        // --- stuck handling against blocking walls ---
        // The fury and the flee answer a refusal with a breaker stroke
        // on their own cadence. The other phases press politely: after
        // two whole seconds against a face that refuses the step, the
        // fallback breaker stroke fires - the band of the way ahead
        // comes down, the same stroke the fury cuts, and the way opens
        // on the next beat.
        if (speed > 0.0F && !b.leaping) {
            const float intended = speed * dt;
            if (moved < intended * 0.25F) {
                b.stuck_for += dt;
                if (b.stuck_for >= kStuckBreak) {
                    b.stuck_for = 0.0;
                    const bool breaker_phase =
                        b.phase != Boss::Phase::Fury &&
                        b.phase != Boss::Phase::Flee;
                    if (breaker_phase &&
                        b.strokes_here < kStuckStrokes) {
                        ++b.strokes_here;
                        const int cx = static_cast<int>(
                            std::floor(b.pos.x + dirx));
                        const int cy = static_cast<int>(
                            std::floor(b.pos.y + diry));
                        const int gz = ground_z(
                            map, cx, cy, b.pos.z + kRadius);
                        const int z_to = static_cast<int>(
                            std::floor(b.pos.z + kRadius - kMaxClimb));
                        for (int dx = -1; dx <= 1; ++dx)
                            for (int dy = -1; dy <= 1; ++dy)
                                host.boss_dig(cx + dx, cy + dy, gz, z_to);
                    } else {
                        // the wall would not break: take a flank and
                        // follow it a while instead
                        const int side = b.avoid_side;
                        b.avoid_side = -side;
                        b.avoid_x = -diry * side;
                        b.avoid_y = dirx * side;
                        b.avoid_until = now + kAvoidTime;
                        b.strokes_here = 0;
                    }
                }
            } else {
                b.stuck_for = 0.0;
                b.strokes_here = 0;
            }
        } else {
            b.stuck_for = 0.0;
        }

        // --- knockback step ---
        // Damage shoves the boss back, spent over its own time constant:
        // the same wall veto stands in its way - a face too tall eats
        // the shove whole - and mid-leap the arc owns the boss, so the
        // shove spends itself against the air on its own clock. The
        // ground keeps the boss as it keeps any step.
        if (!b.leaping) {
            const float kl = std::sqrt(b.knock.x * b.knock.x +
                                      b.knock.y * b.knock.y);
            if (kl > 1e-3F) {
                const float nx = b.pos.x + b.knock.x * dt;
                const float ny = b.pos.y + b.knock.y * dt;
                const float kbottom = b.pos.z + kRadius;
                const int kgz = ground_z(
                    map, static_cast<int>(std::floor(nx)),
                    static_cast<int>(std::floor(ny)), kbottom);
                if (kbottom - static_cast<float>(kgz) <= kMaxClimb) {
                    b.pos.x = nx;
                    b.pos.y = ny;
                }
            }
        }
        const float damp = std::exp(
            static_cast<float>(-dt / (double)s_knock_spend));
        b.knock.x *= damp;
        b.knock.y *= damp;

        // --- map border clamp ---
        // Whatever moved the boss - walk, leap, knockback - the border
        // eats the far side of the step and the boss slides along the
        // line it keeps.
        {
            const float edge_max_x =
                static_cast<float>(SolidMap::SIZE_X) - kEdgeMargin;
            const float edge_max_y =
                static_cast<float>(SolidMap::SIZE_Y) - kEdgeMargin;
            if (b.pos.x < kEdgeMargin) b.pos.x = kEdgeMargin;
            if (b.pos.x > edge_max_x) b.pos.x = edge_max_x;
            if (b.pos.y < kEdgeMargin) b.pos.y = kEdgeMargin;
            if (b.pos.y > edge_max_y) b.pos.y = edge_max_y;
        }

        // --- ground keep ---
        const int gz = ground_z(map, static_cast<int>(std::floor(b.pos.x)),
                                static_cast<int>(std::floor(b.pos.y)),
                                b.pos.z + kRadius);
        const float surface = static_cast<float>(gz);
        const float bottom = b.pos.z + kRadius;
        if (b.leaping) {
            // leap arc: the vertical velocity spends itself against
            // gravity, and the ground says nothing until the arc
            // comes back down
            b.vel.z += kGravity * dt;
            b.pos.z += b.vel.z * dt;
            if (b.vel.z >= 0.0F && b.pos.z + kRadius >= surface) {
                // arc spent: the ground takes the boss back
                b.pos.z = surface - kRadius;
                b.vel.x = 0.0F;
                b.vel.y = 0.0F;
                b.vel.z = 0.0F;
                b.leaping = false;
            }
        } else if (surface < bottom) {
            // a step under it, or sunk into one: climb onto the surface
            b.pos.z = surface - kRadius;
            b.vel.z = 0.0F;
        } else if (surface > bottom + 1e-4F) {
            // a ledge under it: fall off, no fall damage
            b.vel.z += kGravity * dt;
            b.pos.z += b.vel.z * dt;
            if (b.pos.z + kRadius >= surface) {
                b.pos.z = surface - kRadius;
                b.vel.z = 0.0F;
            }
        } else {
            b.vel.z = 0.0F;
        }

        // --- roll ---
        // No slip: the distance rolled over the radius is the angle
        // turned, and the bearing is the direction of the move. The
        // client renders the same two numbers as the tumble.
        b.omega = moved > 0.0F ? moved / (kRadius * dt) : 0.0F;
        if (moved > 0.0F && !b.leaping) b.yaw = std::atan2(dirx, diry);
    }

    // remove the dead from the world (a boss taken whole by the void)
    bosses.erase(std::remove_if(bosses.begin(), bosses.end(),
                                [](const Boss& b) { return !b.alive; }),
                 bosses.end());
}

void BossWorld::hurt(int id, int amount, double now, const Vec3* from,
                    int attacker) {
    if (amount <= 0) return;
    for (Boss& b : bosses) {
        if (b.id != static_cast<std::uint8_t>(id) || !b.alive)
            continue;
        const int was = b.hp;
        b.hp -= amount;
        // the attacker's heat: damage fills the ledger the hunt reads
        if (attacker >= 0)
            b.aggro[attacker] += static_cast<float>(amount) * kAggroPerHp;
        // --- knockback: the more damage, the farther back ---
        // Speed that covers the knockback distance over the knockback
        // time, along the horizontal bearing from the impact point to
        // the boss centre. A burst piles its shots onto the shove,
        // capped at the standing knockback speed. A hit with no
        // position shoves nothing.
        if (from != nullptr) {
            const float sdx = b.pos.x - from->x;
            const float sdy = b.pos.y - from->y;
            const float sl = std::sqrt(sdx * sdx + sdy * sdy);
            if (sl > 0.01F) {
                const float cap = s_knock_max_speed;
                float v0 = std::min(
                    static_cast<float>(amount) * s_knock_per_hp /
                        s_knock_spend,
                    cap);
                // the fury resists: only kFuryKnockShare of the
                // knockback applies, so recoil does not toss the boss
                // off its target
                if (b.phase == Boss::Phase::Fury)
                    v0 *= kFuryKnockShare;
                b.knock.x += sdx / sl * v0;
                b.knock.y += sdy / sl * v0;
                const float kl = std::sqrt(b.knock.x * b.knock.x +
                                          b.knock.y * b.knock.y);
                if (kl > cap) {
                    b.knock.x *= cap / kl;
                    b.knock.y *= cap / kl;
                }
            }
        }
        if (b.phase == Boss::Phase::Melee)
            b.melee_taken += amount;
        if (b.hp <= 0) {
            b.hp = 0;
            b.alive = false;  // the wire owes the empty full packet next
            break;
        }
        // --- fury triggers: damage alone opens them ---
        // Burst window first: the damage of the last kFuryBurstWindow
        // seconds, and 500 inside 3 seconds triggers the fury.
        b.hurt_log.emplace_back(now, amount);
        while (!b.hurt_log.empty() &&
               now - b.hurt_log.front().first > kFuryBurstWindow)
            b.hurt_log.pop_front();
        int window = 0;
        for (const auto& h : b.hurt_log)
            window += h.second;
        // Shares: damage crossing one spends it, each only once -
        // healing never re-arms a spent share and never triggers the
        // fury. A share crossed while the fury already stands is spent
        // without effect.
        if (b.hp_max > 0) {
            const float was_share =
                static_cast<float>(was) / static_cast<float>(b.hp_max);
            const float now_share =
                static_cast<float>(b.hp) / static_cast<float>(b.hp_max);
            for (size_t i = 0; i < sizeof(kFuryShares) /
                                    sizeof(kFuryShares[0]); ++i) {
                const std::uint8_t bit =
                    static_cast<std::uint8_t>(1u << i);
                if (b.fury_said & bit) continue;
                if (now_share <= kFuryShares[i] &&
                    was_share > kFuryShares[i]) {
                    b.fury_said |= bit;
                    if (b.phase == Boss::Phase::Seek ||
                        b.phase == Boss::Phase::Melee ||
                        b.phase == Boss::Phase::Ranged)
                        b.fury_due = true;
                }
            }
        }
        if (b.phase == Boss::Phase::Seek ||
            b.phase == Boss::Phase::Melee ||
            b.phase == Boss::Phase::Ranged) {
            if (static_cast<float>(window) >= kFuryBurst)
                b.fury_due = true;
        }
        break;
    }
}

std::vector<BossState> BossWorld::wire_state() const {
    std::vector<BossState> list;
    for (const Boss& b : bosses) {
        BossState s;
        s.id = b.id;
        long qx = std::lround(static_cast<double>(b.pos.x) * 8.0);
        long qy = std::lround(static_cast<double>(b.pos.y) * 8.0);
        if (qx > 32767) qx = 32767;
        if (qx < -32768) qx = -32768;
        if (qy > 32767) qy = 32767;
        if (qy < -32768) qy = -32768;
        s.x = static_cast<int16_t>(qx);
        s.y = static_cast<int16_t>(qy);
        long qz = std::lround(static_cast<double>(b.pos.z) * 4.0);
        if (qz < 0) qz = 0;
        if (qz > 255) qz = 255;
        s.z = static_cast<uint8_t>(qz);
        // bearing, quantized like the turret aim: 128 steps round
        // from +Y, positive toward +X
        double deg = static_cast<double>(b.yaw) * (180.0 / 3.14159265358979323846);
        long yaw = std::lround((deg + 180.0) * 128.0 / 360.0);
        s.yaw_pack = static_cast<uint8_t>(yaw & 127);
        // roll angular speed in 32ths of a radian per second
        long roll = std::lround(std::fabs(static_cast<double>(b.omega)) * 32.0);
        if (roll < 0) roll = 0;
        if (roll > 255) roll = 255;
        s.roll_pack = static_cast<uint8_t>(roll);
        // chase byte as a flag word: bit 0 = hunting, bit 1 = fury.
        // An old client reads only &1 and never knows the difference.
        s.chase = static_cast<std::uint8_t>((b.chase ? 1 : 0) |
                                           (b.phase == Boss::Phase::Fury
                                                ? 2 : 0));
        s.hp = b.hp > 65535 ? 65535 : (b.hp < 0 ? 0 : static_cast<uint16_t>(b.hp));
        s.hp_max = b.hp_max > 65535 ? 65535
                                  : (b.hp_max < 0 ? 0
                                                  : static_cast<uint16_t>(b.hp_max));
        // pieces: angles packed as wire bytes, theta in 256ths of the
        // circle, phi in 255ths of the pole-to-pole span, the tilt in
        // 256ths of its own circle
        s.pieces.reserve(b.pieces.size());
        for (const Piece& p : b.pieces) {
            BossPieceState w;
            w.variant = p.variant;
            w.part = p.part;
            w.alive = p.alive ? 1 : 0;
            double th = std::fmod(static_cast<double>(p.theta),
                                 6.28318530717958647692);
            if (th < 0.0) th += 6.28318530717958647692;
            long qt = std::lround(th * 256.0 / 6.28318530717958647692);
            w.theta_pack = static_cast<uint8_t>(qt & 255);
            double pdeg = static_cast<double>(p.phi) *
                          (180.0 / 3.14159265358979323846);
            long qp = std::lround((pdeg + 90.0) * 255.0 / 180.0);
            if (qp < 0) qp = 0;
            if (qp > 255) qp = 255;
            w.phi_pack = static_cast<uint8_t>(qp);
            double ori = std::fmod(static_cast<double>(p.orient),
                                   6.28318530717958647692);
            if (ori < 0.0) ori += 6.28318530717958647692;
            long qo = std::lround(ori * 256.0 / 6.28318530717958647692);
            w.orient_pack = static_cast<uint8_t>(qo & 255);
            s.pieces.push_back(w);
        }
        list.push_back(s);
    }
    return list;
}

// --- module wire functions: on the Smoke extension channel; the packet
// id is the channel's, the subs are the module's ---

void write_full(proto::ByteWriter& bw, const std::vector<BossState>& bosses) {
    bw.write_u8(static_cast<uint8_t>(proto::PacketId::Smoke));
    bw.write_u8(kSubFull);
    // a count past the byte is sent as the byte's max: that many bosses
    // at once is a bigger problem first
    const uint8_t count = static_cast<uint8_t>(
        bosses.size() > 255 ? 255 : bosses.size());
    bw.write_u8(count);
    for (uint8_t k = 0; k < count; ++k) {
        const BossState& b = bosses[k];
        bw.write_u8(b.id);
        bw.write_u16(static_cast<uint16_t>(b.x));
        bw.write_u16(static_cast<uint16_t>(b.y));
        bw.write_u8(b.z);
        bw.write_u8(b.yaw_pack);
        bw.write_u8(b.roll_pack);
        bw.write_u8(b.chase);
        bw.write_u16(b.hp);
        bw.write_u16(b.hp_max);
        const uint8_t pieces = static_cast<uint8_t>(
            b.pieces.size() > 255 ? 255 : b.pieces.size());
        bw.write_u8(pieces);
        for (uint8_t j = 0; j < pieces; ++j) {
            const BossPieceState& p = b.pieces[j];
            bw.write_u8(static_cast<uint8_t>((p.variant << 4) |
                                             (p.part << 1) |
                                             (p.alive ? 1 : 0)));
            bw.write_u8(p.theta_pack);
            bw.write_u8(p.phi_pack);
            bw.write_u8(p.orient_pack);
        }
    }
}

void write_move(proto::ByteWriter& bw, const std::vector<BossState>& bosses) {
    bw.write_u8(static_cast<uint8_t>(proto::PacketId::Smoke));
    bw.write_u8(kSubMove);
    const uint8_t count = static_cast<uint8_t>(
        bosses.size() > 255 ? 255 : bosses.size());
    bw.write_u8(count);
    for (uint8_t k = 0; k < count; ++k) {
        const BossState& b = bosses[k];
        bw.write_u8(b.id);
        bw.write_u16(static_cast<uint16_t>(b.x));
        bw.write_u16(static_cast<uint16_t>(b.y));
        bw.write_u8(b.z);
        bw.write_u8(b.yaw_pack);
        bw.write_u8(b.roll_pack);
        bw.write_u8(b.chase);
        bw.write_u16(b.hp);
    }
}

void write_damage(proto::ByteWriter& bw, uint8_t id, int damage,
                  const Vec3& at) {
    bw.write_u8(static_cast<uint8_t>(proto::PacketId::Smoke));
    bw.write_u8(kSubDamage);
    bw.write_u8(id);
    bw.write_u16(static_cast<uint16_t>(
        damage < 0 ? 0 : (damage > 65535 ? 65535 : damage)));
    // impact position, encoded like write_move's positions
    const int px = static_cast<int>(at.x * 8.0f + (at.x >= 0.0f ? 0.5f : -0.5f));
    const int py = static_cast<int>(at.y * 8.0f + (at.y >= 0.0f ? 0.5f : -0.5f));
    const int pz = static_cast<int>(at.z * 4.0f + 0.5f);
    bw.write_u16(static_cast<uint16_t>(
        px < -32768 ? -32768 : (px > 32767 ? 32767 : px)));
    bw.write_u16(static_cast<uint16_t>(
        py < -32768 ? -32768 : (py > 32767 ? 32767 : py)));
    bw.write_u8(static_cast<uint8_t>(pz < 0 ? 0 : (pz > 255 ? 255 : pz)));
}

} // namespace boss
