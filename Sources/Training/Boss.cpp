// The boss ball's own two halves: what it is made of, and how it rolls. The
// spawn composes the ball once and the wire carries the whole of it; the
// walk is a centre that keeps the ground's surface under its bottom, asks
// its host's nav field for the way in and takes a straight bearing at the
// hunt. See Boss.h for the shape of it and the suitcase it travels in.

#include "Boss.h"

#include <algorithm>
#include <cmath>

#include "SolidMap.h"

// The shove's own numbers and the chase bound's own clock, kept
// for the client to set: the training server is a library of its
// own, linked by stand-alone tests that owe Core nothing, so the
// game's console (a Core word) lives in the client's half - the
// client reads its console once a frame while a ball stands and
// hands the numbers here. The defaults are the values played and
// kept: a tenth of a block a point of hurt, the dodge the eye
// loves, spent over its own quarter second at the standing
// shove's own cap.
namespace {
float s_knock_per_hp = 0.1F;
float s_knock_spend = 0.25F;
float s_knock_max_speed = 24.0F;
float s_chase_leap_every = 3.0F;   // the chase asks its bound this often
float s_chase_leap_chance = 0.5F;  // and takes it when the roll says so
}  // namespace

namespace boss {

// The client's own hand into the brain: the console's words,
// handed once a frame while a ball stands (see BossEntity.cpp).
// Defined in this file, declared in Boss.h.
void set_shove_tunables(float per_hp, float spend, float cap,
                        float leap_every, float leap_chance) {
    s_knock_per_hp = per_hp;
    s_knock_spend = spend;
    s_knock_max_speed = cap;
    s_chase_leap_every = leap_every;
    s_chase_leap_chance = leap_chance;
}

namespace {

// The stand plane of the column under a bottom at world z. Z counts down:
// the sky sits at the low z, a run's surface is its own top voxel (the
// smallest z of the run, the plane the dead stand on, the same value the
// walkers' own field keeps), so the ball's bottom resting is exactly that
// index. Two cases: the bottom's own layer is solid - sunk into a step, or
// resting on its plane - and the answer is the run's own top, however deep
// the bottom sank into it (a stair one block up answers the stair's face,
// never the voxel under it; that was the bug that kept the ball at one z
// while the stairs rose under it); or the layer is air - a ledge under it -
// and the answer is the first solid below, the plane it pours onto. A run
// the bottom is inside is the ball's ground even when another surface lies
// under it (a ball inside a tunnel keeps the tunnel's floor), and a run
// that opens above the bottom never counts (a ball on a tunnel's roof
// keeps the roof, never the floor under it). The void answers 64, the
// bedrock plane the sea rests on.
int ground_z(const SolidMap& map, int x, int y, float bottom) {
    int z = static_cast<int>(std::floor(bottom));
    if (z < 0) z = 0;
    if (z < 64 && map.solid(x, y, z)) {
        // inside a run: climb to the run's own top face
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
    // the wire's own name: the first free, never 0 (which no entity is)
    std::uint8_t id = 1;
    for (;;) {
        bool taken = false;
        for (const Boss& b : bosses)
            if (b.id == id) { taken = true; break; }
        if (!taken) break;
        if (id == 255) return;  // a world of 255 balls owes no more
        ++id;
    }

    Boss b;
    b.id = id;
    b.hp = b.hp_max = hp_max;
    b.pos = at;
    // ground it before it stands: the bottom finds the column's surface
    const int gz = ground_z(map, static_cast<int>(std::floor(at.x)),
                            static_cast<int>(std::floor(at.y)),
                            at.z + kRadius);
    b.pos.z = static_cast<float>(gz) - kRadius;

    // The composition: every outfit in one exemplar of its six pieces,
    // 54 in all, THROWN at the sphere rather than laid on it. A tiny LCG,
    // seeded by the ball's own id, picks each piece a place by area (asin
    // over the whole latitude, theta over the whole circle - no band, no
    // spiral, limbs over the entire sphere and not one ring of them) and
    // its own tilt round the outward axis, so the parts lie on the ball
    // at every angle and the client sinks them to mixed depths: pieces
    // that clip through their neighbours, packed into an agglomerate the
    // way a ball that rolled itself together would look. The seed is
    // deterministic: every ball composes differently, and the same ball
    // composes the same every time it is asked.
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
                     const std::vector<Vec3>& people, Host& host,
                     double now, double dt) {
    // the phases' own doors, each setting its own clocks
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
        // the green tell, the spitter's own word: lit once, it covers
        // the whole of the window the burst waits out
        host.boss_smoke(proto::SmokeStyle::Spray,
                        Vec3{b.pos.x, b.pos.y, b.pos.z}, 2,
                        0x00, 0xFF, 0x00, 0xFF, 1, 1);
    };
    auto enter_fury = [&](Boss& b) {
        b.phase = Boss::Phase::Fury;
        b.phase_at = now;
        b.next_spit = now + 0.5;  // a breath before the first throw
        b.next_smoke = now;
        b.next_dig = now;
        b.next_heal_smoke = now;
        b.fury_due = false;  // the word was heard: the fury stands
    };

    for (Boss& b : bosses) {
        if (!b.alive) continue;  // the fallen owe the world nothing more
        // --- the person the war names: nearest of the living ---
        const Vec3* at = nullptr;
        float bestd = -1.0F;
        for (const Vec3& q : people) {
            const float dx = q.x - b.pos.x, dy = q.y - b.pos.y;
            const float d2 = dx * dx + dy * dy;
            if (at == nullptr || d2 < bestd) { bestd = d2; at = &q; }
        }
        const float hunt_d = at != nullptr ? std::sqrt(bestd) : 0.0F;
        const bool in_reach =
            at != nullptr && hunt_d <= kChaseRange &&
            hunt_d > 0.001F;   // on the very spot: the reach says it

        // --- the phases pick: the hurt's own thresholds first ---
        // The flee is owed its whole mend: no threshold drags it out
        // halfway, and the fury never asks the flee's own door - a
        // word the flee owes is a word unsaid.
        const float share = static_cast<float>(b.hp) /
                            static_cast<float>(b.hp_max > 0 ? b.hp_max : 1);
        if (b.phase != Boss::Phase::Flee && share > 0.0F &&
            share <= kFleeHpShare && b.heals_spent < kHealPhasesMax) {
            // the door takes its toll: a life owes only its own
            // kHealPhasesMax of these - the last mend spent, the
            // next threshold says nothing, and the war runs on
            ++b.heals_spent;
            b.phase = Boss::Phase::Flee;
            b.phase_at = now;
            b.next_leap = now;
            b.next_smoke = now;
            b.leaping = false;
            b.heal_acc = 0.0;
            // the one whole mend the flee is owed: everything lost to
            // the door, given back once - hurt taken while it runs
            // counts against the ball's own hp, never the clock
            b.heal_due = static_cast<double>(b.hp_max - b.hp);
            b.fury_due = false;  // the mend's half minute owes no fury
        } else if (b.fury_due && b.phase != Boss::Phase::Flee &&
                   b.phase != Boss::Phase::Fury) {
            // the hurt's own word, and no other door: a burst of five
            // hundred inside three seconds, or a share of the hp
            // crossed by damage alone - the mend never says it
            enter_fury(b);
        }

        // --- the way it wants to roll ---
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
                dirx = (at->x - b.pos.x) / hunt_d;
                diry = (at->y - b.pos.y) / hunt_d;
                speed = kMeleeSpeed;  // the crush run rides at a person's sprint
                // the reach: the ball rolls to the cover - the body
                // under its own skin, kCrushCover of the way - serves
                // its bite from over it and stands off. At arm's length
                // the bite read as a war that never connected.
                const float dz = std::fabs(at->z - b.pos.z);
                if (hunt_d <= kCrushCover && dz <= 5.0F) {
                    if (now >= b.next_crush) {
                        b.next_crush = now + kCrushEvery;
                        host.boss_crush(b.pos, kCrushHurt);
                    }
                    enter_ranged(b);
                } else if (now - b.phase_at >= kMeleeTimeout ||
                           static_cast<float>(b.melee_taken) >=
                               kMeleeGiveUp) {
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
                    dirx = (at->x - b.pos.x) / hunt_d;
                    diry = (at->y - b.pos.y) / hunt_d;
                    speed = kChaseSpeed;
                } else if (hunt_d < kRangedBand - 3.0F) {
                    dirx = (b.pos.x - at->x) / hunt_d;
                    diry = (b.pos.y - at->y) / hunt_d;
                    speed = kChaseSpeed * 0.7F;
                }
                // the burst's own bolts, the tell's window spent
                if (now >= b.next_shot) {
                    host.boss_spit(Vec3{b.pos.x, b.pos.y, b.pos.z}, *at);
                    --b.shots_left;
                    b.next_shot = now + kRangedGap;
                    if (b.shots_left <= 0) enter_melee(b);
                }
                // someone under it still pays the crush
                const float dz = std::fabs(at->z - b.pos.z);
                if (hunt_d <= kCrushRange && dz <= 5.0F &&
                    now >= b.next_crush) {
                    b.next_crush = now + kCrushEvery;
                    host.boss_crush(b.pos, kCrushHurt);
                }
            }
        }
        if (b.phase == Boss::Phase::Fury) {
            if (now - b.phase_at >= kFuryTime) {
                // fifteen seconds said: the fury is spent, and the war
                // takes its own course again - the crush run first,
                // which hands itself to the way in when nobody shows
                enter_melee(b);
            } else {
                if (in_reach) {
                    b.chase = true;
                    dirx = (at->x - b.pos.x) / hunt_d;
                    diry = (at->y - b.pos.y) / hunt_d;
                    speed = kMeleeSpeed;  // the fury rides the crush run's own pace
                    // a head a second beside the crush: the fury's own throw,
                    // the boomer's head in place of the acid bolt
                    if (now >= b.next_spit) {
                        b.next_spit = now + kFurySpitEvery;
                        host.boss_head(Vec3{b.pos.x, b.pos.y, b.pos.z}, *at);
                    }
                    const float dz = std::fabs(at->z - b.pos.z);
                    if (hunt_d <= kCrushRange && dz <= 5.0F &&
                        now >= b.next_crush) {
                        b.next_crush = now + kCrushEvery;
                        // the bite landed: the fury has said its own
                        // word and spent itself, before the fury
                        // buries the ball - the crush run takes the
                        // war back
                        if (host.boss_crush(b.pos, kCrushHurt))
                            enter_melee(b);
                    }
                }
                // the red word, said at its own beat all the while
                if (now >= b.next_smoke) {
                    b.next_smoke = now + kFurySmokeEvery;
                    host.boss_smoke(proto::SmokeStyle::Cloud,
                                    Vec3{b.pos.x, b.pos.y,
                                         b.pos.z - kRadius},
                                    3, 0xFF, 0x20, 0x20, 0xE8, 1, 2);
                }
                // the mend begins at its own threshold: from three
                // tenths the healer's work runs while the war runs, the
                // blue bed saying it at its own beat beside the red word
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
                        // the healer's own word, told from the ball's own
                        // middle as a hanging cloud, wide enough to read
                        host.boss_smoke(proto::SmokeStyle::Cloud,
                                        Vec3{b.pos.x, b.pos.y, b.pos.z},
                                        4, 0xA8, 0xC8, 0xFF, 0xE8, 1, 2);
                    }
                }
            }
        }
        if (b.phase == Boss::Phase::Flee) {
            // the mend, one whole regeneration and no more: the
            // healer works at the ball's own middle until everything
            // lost to the door is given back - hurt taken while it
            // runs eats the hp it stands with, never the ledger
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
                // whole again - or the one whole mend spent on the
                // hurt that kept coming: either way the war takes its
                // own course again, the hurt taken while it ran
                // standing counted in the hp it walks back with
                enter_seek(b);
            } else if (at != nullptr && hunt_d > 0.001F && !b.leaping) {
                // away from the nearest person, on its own bounds
                dirx = (b.pos.x - at->x) / hunt_d;
                diry = (b.pos.y - at->y) / hunt_d;
                speed = kPathSpeed;
                // the map's own walls stand in the flee's way: where
                // the way out would cross the ten blocks the ball
                // owes the edge, the outward word is eaten and the
                // border's own line carries the flee - away along
                // it, the wall's tangent the ball walks instead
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
                        // the wall face on: the tangent it is, the
                        // side whose own way stays inside
                        const float tx = (b.pos.x - at->x) / hunt_d;
                        const float ty = (b.pos.y - at->y) / hunt_d;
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
                    b.vel.z = -kLeapUp;  // z down: the climb is negative
                }
            }
        }

        // --- the flank a refusing wall earns ---
        // When its strokes went unanswered the ball stops pressing
        // and rides the wall's flank instead: the tangent of the
        // bearing it held, kept its own while, so the way around
        // opens where the way through did not.
        if (now < b.avoid_until && speed > 0.0F && !b.leaping) {
            dirx = b.avoid_x;
            diry = b.avoid_y;
        }

        // --- the chase's own bound ---
        // The hunt owes a leap of its own: rarer than the flee's
        // (the flee bounds on every own beat, the chase rolls a
        // chance on a slower clock), flown the same arc toward the
        // person it hunts - the ball closes ground in one bound
        // when the roll says so, and walks its way between.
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
                b.vel.z = -kLeapUp;  // z down: the climb is negative
            }
        }

        // --- the way in, when no person holds the war ---
        // Asked only where the phases stand down: the seek's own road,
        // and the fury's while nobody shows.
        if (speed == 0.0F && !b.leaping &&
            (b.phase == Boss::Phase::Seek || b.phase == Boss::Phase::Fury)) {
            // the way in's own advice, asked on its own cadence: the same
            // field the pack walks, so the ball rolls the same road around
            // whatever has been built since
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

        // --- the step itself, the wall's own veto ---
        // A face taller than kMaxClimb at the cell it would roll onto is
        // refused - save in the fury, where the breaker's own stroke
        // takes the band of it between its top and a climb under the
        // feet, no stair ever cut below, and the ball rolls through the
        // breach on the next beat.
        float moved = 0.0F;
        if (b.leaping) {
            // the bound's free arc: the dead fear no landing, and the
            // ground itself says where it comes down. What the arc
            // will meet, the breaker's stroke takes on the dig's own
            // cadence - a bound never passes through a wall again,
            // it breaks its own way through, band by band.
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
                // the breaker's stroke, the ball's own breadth of it -
                // in the fury on the hunt, and in the flee between the
                // bounds, for the way away owes the walls no courtesy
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

        // --- the breaker's own patience ---
        // The fury and the flee owe the walls no courtesy - their own
        // stroke answers a refusal on its own cadence. The other phases
        // press politely instead: two whole seconds against a face that
        // will not let it roll, and the breaker's DNA the ball carries
        // answers - the band of the way ahead comes down, the same
        // stroke the fury cuts, and the way opens on the next beat.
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
                        // the wall would not break: the ball takes
                        // a flank and rides it a while instead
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

        // --- the shove's own step, the knock ---
        // The shove the hurt gave it walks the ball back a hundredth
        // of a block a point of hurt, spent over its own while: the
        // same wall's veto stands in its way - a face too tall eats
        // the shove whole - and mid-bound the arc owns the ball, the
        // shove spending itself against the air on its own clock.
        // The ground under it keeps the ball as it keeps any step.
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

        // --- the map's own walls, the ten blocks it owes the edge ---
        // Whatever drove the ball - the walk, the bound, the shove -
        // the border eats the far side of the step and the ball
        // slides along the line it keeps.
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

        // --- the ground's own keep ---
        const int gz = ground_z(map, static_cast<int>(std::floor(b.pos.x)),
                                static_cast<int>(std::floor(b.pos.y)),
                                b.pos.z + kRadius);
        const float surface = static_cast<float>(gz);
        const float bottom = b.pos.z + kRadius;
        if (b.leaping) {
            // the bound's own arc: the climb the leap armed spends
            // itself against the gravity, and the ground under it
            // says nothing until the arc comes back down - the ball
            // left the floor, and the floor waits for it
            b.vel.z += kGravity * dt;
            b.pos.z += b.vel.z * dt;
            if (b.vel.z >= 0.0F && b.pos.z + kRadius >= surface) {
                // the arc spent: the ground takes the ball back
                b.pos.z = surface - kRadius;
                b.vel.x = 0.0F;
                b.vel.y = 0.0F;
                b.vel.z = 0.0F;
                b.leaping = false;
            }
        } else if (surface < bottom) {
            // a step under it, or sunk into one: roll up onto
            // the surface
            b.pos.z = surface - kRadius;
            b.vel.z = 0.0F;
        } else if (surface > bottom + 1e-4F) {
            // a ledge under it: pour off, the dead fear no landing
            b.vel.z += kGravity * dt;
            b.pos.z += b.vel.z * dt;
            if (b.pos.z + kRadius >= surface) {
                b.pos.z = surface - kRadius;
                b.vel.z = 0.0F;
            }
        } else {
            b.vel.z = 0.0F;
        }

        // --- the roll itself ---
        // No slip: the distance rolled over the radius is the angle turned,
        // and the bearing is the direction it rolled in. The client turns
        // the same two numbers into the tumble its eye follows.
        b.omega = moved > 0.0F ? moved / (kRadius * dt) : 0.0F;
        if (moved > 0.0F && !b.leaping) b.yaw = std::atan2(dirx, diry);
    }

    // sweep the fallen out of the world (a ball the void took whole)
    bosses.erase(std::remove_if(bosses.begin(), bosses.end(),
                                [](const Boss& b) { return !b.alive; }),
                 bosses.end());
}

void BossWorld::hurt(int id, int amount, double now, const Vec3* from) {
    if (amount <= 0) return;
    for (Boss& b : bosses) {
        if (b.id != static_cast<std::uint8_t>(id) || !b.alive)
            continue;
        const int was = b.hp;
        b.hp -= amount;
        // --- the shove: the more hurt, the farther back ---
        // A hundredth of a block a point of hurt, spent over the
        // shove's own while: the speed that covers that ground over
        // that time, thrown along the horizontal bearing from the
        // place the hurt landed to the ball's own centre - and the
        // burst piles its shots onto the shove, held at the speed
        // the standing shove may ever reach. A hurt with no word of
        // where it came from shoves nothing.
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
                // the fury digs in: two thirds of the shove's own
                // ground stays under the ball - the breaker charges, and
                // the shots' recoil must not toss it off its war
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
            b.alive = false;  // the wire owes the empty whole on its own
            break;
        }
        // --- the fury's own doors: the hurt's word alone opens them ---
        // The burst's ledger first: the hurt of the last window, kept
        // whole by its own times, and a burst of five hundred inside
        // three seconds says the fury.
        b.hurt_log.emplace_back(now, amount);
        while (!b.hurt_log.empty() &&
               now - b.hurt_log.front().first > kFuryBurstWindow)
            b.hurt_log.pop_front();
        int window = 0;
        for (const auto& h : b.hurt_log)
            window += h.second;
        // The shares: damage crossing one spends it, each but once -
        // the mend never re-arms a spent share, and never opens one
        // itself. A share crossed while the fury already stands is
        // spent in silence: the war owes it no second word.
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
        // the bearing, the turret's own quantization: 128 steps round
        // from +Y, positive toward +X
        double deg = static_cast<double>(b.yaw) * (180.0 / 3.14159265358979323846);
        long yaw = std::lround((deg + 180.0) * 128.0 / 360.0);
        s.yaw_pack = static_cast<uint8_t>(yaw & 127);
        // the roll's angular speed in 32ths of a radian a second
        long roll = std::lround(std::fabs(static_cast<double>(b.omega)) * 32.0);
        if (roll < 0) roll = 0;
        if (roll > 255) roll = 255;
        s.roll_pack = static_cast<uint8_t>(roll);
        // the chase byte is a small flag word now: bit 0 the hunt, bit 1
        // the fury - an old client reads only &1 and never knows the
        // difference, a new one knows which loop to hum
        s.chase = static_cast<std::uint8_t>((b.chase ? 1 : 0) |
                                           (b.phase == Boss::Phase::Fury
                                                ? 2 : 0));
        s.hp = b.hp > 65535 ? 65535 : (b.hp < 0 ? 0 : static_cast<uint16_t>(b.hp));
        s.hp_max = b.hp_max > 65535 ? 65535
                                  : (b.hp_max < 0 ? 0
                                                  : static_cast<uint16_t>(b.hp_max));
        // the pieces: the angles carried as the wire's own bytes, theta in
        // 256ths of the circle, phi in 255ths of the pole-to-pole span,
        // and the piece's own tilt in 256ths of its own circle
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

// --- the module's own wire: moved out of Protocol.cpp, subs and all -------
// The writes pack the structs above onto the Smoke extension's channel:
// the packet id is the channel's own, the subs are the module's.

void write_full(proto::ByteWriter& bw, const std::vector<BossState>& bosses) {
    bw.write_u8(static_cast<uint8_t>(proto::PacketId::Smoke));
    bw.write_u8(kSubFull);
    // A ball past the byte is the ball it is sent as: a world with that
    // many bosses rolling at once has other problems first.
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
    // the place the shot met the ball, said as the move says a place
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
