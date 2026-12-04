#pragma once
// The boss: a sphere assembled from zombie body parts (one ball carries
// 54 pieces taken from the nine zombie outfits). This file holds the
// brain: spawn parameters, phase state, movement, and the packets the
// module owns. Players, packets and commands live in Server.cpp, which
// spawns a boss with /boss and ticks it alongside the horde; the client
// draws it with BossEntity.
//
// The module is self-contained: it only needs the two interfaces below
// from its host mode - Host (network output, damage and map edits) and
// Nav (pathfinding field). A mode that wants the boss implements both,
// ticks it, and ports the client side with it (see docs/boss-module.md).
//
// Movement model: the boss is a centre and a radius. Its bottom rests on
// the top face of the column under it, like a walker's feet. The hunt
// rides the target the aggro ledger names, whatever the distance: a
// straight bearing, no range limit. With no target standing it asks
// the host's Nav field for the next step, so it follows the same road
// the horde walks, around walls and over stairs.
// It climbs steps up to kMaxClimb in one roll and refuses taller faces;
// it falls off any ledge (bosses take no fall damage).
#include <cstdint>
#include <deque>
#include <map>
#include <utility>
#include <vector>

#include "Protocol.h"
#include "Vec3.h"

class SolidMap;

namespace boss {

// Wire protocol: Smoke extension subs 7, 8 and 9, owned by this module.
// write_full (7) sends the complete state of every boss, write_move (8)
// the light rolling state, write_damage (9) one boss's damage to the
// shooter. The Smoke extension enum does not know them: a mode without
// the boss never sends them, and a client that does not implement them
// drops them like any unknown sub.
constexpr std::uint8_t kSubFull = 7;
constexpr std::uint8_t kSubMove = 8;
constexpr std::uint8_t kSubDamage = 9;

// --- Tuning constants: tune in play, then freeze the winners ---
// The radius is shared with the client's BossEntity, which uses it to
// place its pieces: both sides must use the same number, or the drawn
// ball and the server-side ball will differ.
constexpr float kRadius = 2.8F;      // radius, in blocks
constexpr float kPathSpeed = 3.2F;   // blocks/s while walking in
constexpr float kChaseSpeed = 4.6F;  // blocks/s while hunting (the band it holds)
constexpr float kMeleeSpeed = 9.36F; // blocks/s: 0.9x a player's sprint
                                     // (sprint = 1.3 x 0.325 vel units x32,
                                     // minus a tenth)
constexpr int kDefaultHp = 8000;    // default HP for /boss and wave spawns
constexpr float kGravity = 25.0F;   // blocks/s^2, z down as everywhere here
constexpr float kMaxClimb = 1.6F;   // max step height climbed in one roll
constexpr double kPathAskEvery = 0.25; // s between pathfinding queries

// --- Aggro: the hunt's own ledger ---
// Damage fills a target's counter, rest drains it. The fullest counter
// holds the hunt, whatever the distance; when it drains, the next
// fullest takes over. No heat at all: the nearest player stands in.
// Tune in play, then freeze the winners.
constexpr float kAggroPerHp = 1.0F;  // heat a point of damage adds
constexpr float kAggroDecay = 15.0F; // heat drained per second of rest
// A turret on the ledger is named by this base plus its own wire id: the
// ball hunts it like a player, save the bite, which is the dig stroke
// that eats the column it stands on.
constexpr int kTurretTargetBase = 1000;
constexpr float kTurretDigReach = 5.5F; // blocks centre-to-column of the dig

// --- Phase constants ---
// Melee: a straight crush run. It ends three ways - the target enters
// crush reach, the phase takes too much damage (kMeleeGiveUp), or the
// clock runs out (kMeleeTimeout) - and each hands over to the ranged
// stand-off, which gives melee back when its burst is spent.
constexpr float kMeleeGiveUp = 2500.0F;  // damage one melee phase may take
constexpr double kMeleeTimeout = 15.0;   // s without a crush hit before it stands off
constexpr float kCrushRange = 4.0F;      // blocks centre-to-player of the crush
constexpr double kCrushEvery = 0.8;      // s between crushes while it stands on someone
constexpr float kCrushHurt = 4.0F;       // blocks centre-to-torso the crush
                                        // damages: a body beside the ball
                                        // is hit too, so the bite matches
                                        // what the eye sees
constexpr float kCrushCover = 2.0F;       // blocks centre-to-player the crush
                                        // run must close before the phase
                                        // stands off - the bite is served
                                        // from directly over the body
constexpr float kCrushKnock = 0.22F;      // blocks/1/32s of knockback the
                                        // crush applies to a hit player,
                                        // along the bearing away from the
                                        // ball, plus a jump lift (see the
                                        // CrushKick packet in Server.cpp)
constexpr float kRangedBand = 30.0F;      // blocks it holds the ranged phase at
constexpr double kTellTime = 1.5;        // green tell duration before the burst
constexpr int kRangedShots = 5;          // bolts in one burst
constexpr double kRangedGap = 0.2;       // between the burst's bolts (five a second)
// Fury triggers: damage alone opens the fury, never the heal. A burst of
// kFuryBurst damage inside kFuryBurstWindow seconds triggers it, and so
// does damage crossing any share in kFuryShares, each spent once (the
// heal never re-arms a spent share). However it triggered, the fury
// lasts kFuryTime seconds, then returns to melee.
constexpr float kFuryBurst = 500.0F;      // damage in the window that triggers fury
constexpr double kFuryBurstWindow = 3.0; // s the burst window counts
constexpr float kFuryShares[] = {        // of hp_max: damage crossing one
    0.80F, 0.60F, 0.50F, 0.40F, 0.30F}; // spends it, each only once
constexpr double kFuryTime = 15.0;       // s the fury lasts
constexpr double kFurySpitEvery = 1.0;   // s between head throws in the fury
constexpr double kFurySmokeEvery = 0.5; // s between red smoke tells in the fury
constexpr double kFuryDigEvery = 0.6;    // s between breaker strokes in the fury
constexpr double kStuckBreak = 2.0;     // s pressed against a blocking face
                                        // before the breaker stroke fires
constexpr int kStuckStrokes = 2;        // strokes the same blocking wall takes
                                        // before the boss gives up on it
constexpr double kAvoidTime = 4.0;      // s the boss then follows the wall's
                                        // flank instead
constexpr float kFuryKnockShare = 0.35F; // fraction of the knockback speed
                                          // the fury keeps
constexpr float kHealHpShare = 0.30F;    // of hp_max: the fury mends from here
constexpr float kFleeHpShare = 0.20F;    // of hp_max: at or under, the flee starts
constexpr int kHealPhasesMax = 2;       // flee-mend phases allowed per life:
                                        // after the last one, no more flee
constexpr double kHealSeconds = 30.0;    // s to heal from empty to full
constexpr double kHealSmokeEvery = 0.6;  // s between heal smoke puffs
constexpr double kFleeLeapEvery = 1.8;   // s between the flee's leaps
constexpr float kLeapSpeed = 9.0F;       // leap horizontal speed, blocks/s
constexpr float kLeapUp = 12.0F;         // leap vertical speed (negative z):
                                         // about a three-block apex; anything
                                         // taller is dug through instead
constexpr float kEdgeMargin = 10.0F;      // blocks the ball keeps from the map
                                         // edge, whatever drove it there
constexpr float kEdgeLook = 8.0F;        // blocks of look-ahead the flee
                                         // checks against the map border
constexpr double kHeadArmTime = 1.0;     // s before the thrown head explodes

// Knockback (recoil) tuning: one point of damage shoves the boss back a
// tenth of a block (per_hp), spent over a quarter second (spend), with a
// standing speed cap (cap). A wall too tall eats the shove, like any
// step. The values are console settings (cg_bossKnock*) defined in the
// client's half - the training server is a standalone brain and its
// tests must not link Core - so the client hands them here once a frame
// while a boss stands (set_shove_tunables below): tune in play, then
// freeze the winner in the defaults of Boss.cpp.

// Client-side settings handed to the brain once a frame while a boss
// stands: the knockback numbers and the chase-leap clock. The settings
// themselves are defined in the client's half (BossEntity.cpp), where the
// console lives; the brain keeps its own defaults (Boss.cpp) until the
// client first speaks.
void set_shove_tunables(float per_hp, float spend, float cap,
                        float leap_every, float leap_chance);

// Host interface: everything the boss brain asks of Server.cpp - acid
// bolts, the crush, breaker strokes and smoke tells. The wire and the
// game world belong to the host; this file owns the brain alone.
class Host {
public:
    virtual ~Host() = default;
    // One acid bolt on the spitter's arc, from the boss centre at the
    // player named by `aim` (the player's eye position: the host walks
    // it down to the ground under the feet, like the spitter does).
    virtual void boss_spit(const Vec3& from, const Vec3& aim) = 0;
    // One boomer head throw on the same arc. The head arms
    // kHeadArmTime after landing, then bursts with a quarter of a
    // grenade's damage: only players are hurt, never blocks.
    virtual void boss_head(const Vec3& from, const Vec3& aim) = 0;
    // The melee crush: every player within `radius` of `at` takes the
    // spade damage. Returns `true` when at least one player was hit,
    // so the fury knows its bite landed.
    virtual bool boss_crush(const Vec3& at, float radius) = 0;
    // Breaker stroke on one column, the voxel band from z_from down to
    // z_to. The host protects the core, its zone and the bedrock on its
    // own; it never cuts below the named band.
    virtual void boss_dig(int x, int y, int z_from, int z_to) = 0;
    // A smoke packet in any colour: the spitter's green tell, the fury's
    // red cloud and the heal's blue cloud all use it.
    virtual void boss_smoke(proto::SmokeStyle style, const Vec3& at,
                            std::uint8_t radius, std::uint8_t red,
                            std::uint8_t green, std::uint8_t blue,
                            std::uint8_t opacity, std::uint16_t stay,
                            std::uint8_t fade) = 0;
};

// Navigation interface: the one query the brain asks of the mode's
// pathfinding field while walking in - where a walker at the column
// (x, y, z) steps next. The tower-defense mode answers with the horde's
// field; any other field works, and the boss rolls the road that mode's
// walkers roll.
class Nav {
public:
    virtual ~Nav() = default;
    virtual bool next_step(int x, int y, int z, int& tx, int& ty, int& tz) = 0;
};

// One huntable body the host names each tick: a player slot
// (id 0..31) or a turret (kTurretTargetBase + the gun's wire id). The
// ball keeps its heat per id, so the same body keeps its ledger across
// ticks.
struct Target {
    int id = -1;
    Vec3 pos{};
};

// --- Wire structs packed by the write_* functions below --------------
// One piece hanging on the ball: the outfit it was taken from (variant),
// which of the six parts it is, whether it is still attached, and its
// place on the ball as three angles - theta_pack counts 256 steps around
// the vertical from +Y toward +X, phi_pack counts 255 steps from the
// south pole (-90) to the north pole (+90) (smaller z is higher, as
// everywhere here), and orient_pack counts 256 steps of the piece's own
// tilt around its outward axis, so the pieces lie on the ball at every
// angle: an agglomerate, not a shell. A client needs nothing else to
// draw the piece.
struct BossPieceState {
    std::uint8_t variant = 0;   // 0..8: Grunt1 Grunt2 Grunt3 Boomer Leaper
                                // Purple Spitter Tank Yellow
    std::uint8_t part = 0;      // 0..5: Torso Head Arm ArmRight Leg LegRight
    std::uint8_t alive = 1;
    std::uint8_t theta_pack = 0;
    std::uint8_t phi_pack = 0;
    std::uint8_t orient_pack = 0;
};
// One boss as the wire sends it: its id, the centre (x and y in eighths
// of a block, z in quarters), its heading quantized like the turret
// aim, the roll speed in 32ths of a radian per second, whether it
// hunts a player, and its health. The piece list rides the full
// packets only.
struct BossState {
    std::uint8_t id = 0;         // id on the wire, 1..255
    std::int16_t x = 0, y = 0;   // the centre, in eighths of a block
    std::uint8_t z = 0;          // the centre, in quarters of a block
    std::uint8_t yaw_pack = 0;   // the heading, 128 steps round from +Y
    std::uint8_t roll_pack = 0;  // roll speed, 32ths of a radian a second
    std::uint8_t chase = 0;      // bit 0: hunts a player; bit 1: in fury
    std::uint16_t hp = 0, hp_max = 0;
    std::vector<BossPieceState> pieces;  // sent in full packets only
};
// Full packet (kSubFull): every boss complete - the piece list replaces
// everything sent before, and a count of 0 means no boss stands. Sent
// at once when a boss spawns or falls, then whole again every five
// seconds, so a client that finishes loading mid-game is never left
// with a stale ball.
void write_full(proto::ByteWriter& bw, const std::vector<BossState>& bosses);
// Light packet (kSubMove): every boss's light state - position, heading,
// roll speed, health - sent at a tenth of a second while they roll.
void write_move(proto::ByteWriter& bw, const std::vector<BossState>& bosses);
// Damage packet (kSubDamage): one boss's damage, sent to the shooter
// alone - the number the server itself applied, at the place the shot
// met the boss (position encoded like write_move: x and y in eighths of
// a block, z in quarters), so the client does not have to predict
// against a hide only the server reads. The damage is a uint16 and
// never negative: healing is not a shooter's word. Only ever sent to a
// connection that claimed the extension.
void write_damage(proto::ByteWriter& bw, std::uint8_t id, int damage,
                  const Vec3& at);

// One piece hanging on the ball (server side). The variant is the outfit
// it was taken from, in the wire's fixed order: 0 ZombieGrunt1,
// 1 ZombieGrunt2, 2 ZombieGrunt3, 3 ZombieBoomer, 4 ZombieLeaper,
// 5 ZombiePurple, 6 ZombieSpitter, 7 ZombieTank, 8 ZombieYellow. The
// part is 0 Torso, 1 Head, 2 Arm, 3 ArmRight, 4 Leg, 5 LegRight - the
// client reads both in the same order. The place on the ball is two
// angles: theta around the vertical from +Y toward +X, phi the
// latitude, negative the south (z down, so phi > 0 hangs on the upper
// hemisphere). Orient is the piece's own tilt around its outward axis,
// so the pieces lie on the ball at every angle: an agglomerate, not a
// shell.
struct Piece {
    std::uint8_t variant = 0;
    std::uint8_t part = 0;
    bool alive = true;
    float theta = 0.0F;
    float phi = 0.0F;
    float orient = 0.0F;
};

struct Boss {
    bool alive = true;
    std::uint8_t id = 0;   // id on the wire, 1..255
    Vec3 pos{};            // the centre; z down
    Vec3 vel{};            // blocks/s; z down, and only the fall uses it
    Vec3 knock{};          // blocks/s; knockback velocity from damage -
                           // horizontal only, spent over its own while
    float yaw = 0.0F;      // heading: atan2(dx, dy)
    float omega = 0.0F;    // roll angular speed, rad/s
    bool chase = false;    // true while a player holds its hunt
    int hp = 0, hp_max = 0;
    std::vector<Piece> pieces;

    // last pathfinding answer, re-asked on its own cadence
    double next_path_ask = 0.0;
    bool step_valid = false;
    float step_tx = 0.0F, step_ty = 0.0F;  // cell centre it rolls at

    // --- phase state ---
    enum class Phase : std::uint8_t {
        Seek,    // nobody near: walking in on the nav field
        Melee,   // the crush run at the nearest player
        Ranged,  // the stand-off: the green tell, then the bolt burst
        Fury,    // triggered by a damage burst or an HP share crossed:
                 // crush plus one bolt a second, breaker strokes through
                 // walls, red smoke at its own beat
        Flee     // at or under kFleeHpShare: leaps away and mends,
                 // fully, over kHealSeconds
    };
    Phase phase = Phase::Seek;
    double phase_at = 0.0;   // when this phase began
    int melee_taken = 0;    // damage this melee phase has taken
    int shots_left = 0;     // bolts the current burst still has
    double next_shot = 0.0; // when the burst's next bolt may leave
    double next_spit = 0.0; // fury head throw cadence
    double next_smoke = 0.0F;// fury red / flee blue smoke beat
    double next_heal_smoke = 0.0; // fury heal smoke beat
    double next_dig = 0.0;  // breaker stroke cadence in the fury
    double stuck_for = 0.0; // time pressed against a face that blocks
                            // movement, reset by any step achieved
    int strokes_here = 0;    // strokes the same blocking wall has taken
    double avoid_until = 0.0; // until when a wall's flank is the bearing
    float avoid_x = 0.0F;    // the flank bearing, x part
    float avoid_y = 0.0F;    // the flank bearing, y part
    int avoid_side = 1;      // the flank taken, flipped each refusal
    double next_crush = 0.0;// crush cadence while it stands on someone
    double next_leap = 0.0; // flee leap cadence
    bool leaping = false;   // mid-leap: the arc owns it, the ground lands it
    double heal_acc = 0.0;  // heal points accumulated as whole points
    double heal_due = 0.0;  // points the flee still owes: all the HP lost
                            // entering the flee - damage taken while it
                            // runs reduces hp directly, never this ledger
    int heals_spent = 0;   // flee phases this life has already used,
                            // against kHealPhasesMax
    bool fury_due = false;  // fury is owed: the next tick alone reads it
    std::uint8_t fury_said = 0;  // HP shares damage has already spent, a
                                 // bit a share, never re-armed by the heal
    std::deque<std::pair<double, int>> hurt_log;  // damage entries in the
                                                  // burst window, with times
    std::map<int, float> aggro;  // the hunt's ledger: heat per target id,
                                 // filled by damage, drained by rest
};

class BossWorld {
public:
    // Spawn one ball of parts: one exemplar of each of the nine outfits'
    // six pieces, 54 in all, distributed over the whole sphere by area -
    // no band, no spiral, no two sharing a bearing - each with its own
    // tilt, so the pieces pack into an agglomerate rather than spread
    // over a shell. The ball is grounded on the column under it before
    // it stands.
    void spawn(const SolidMap& map, const Vec3& at, int hp_max);

    // Every ball down at once; the host still owes the wire the empty
    // full packet.
    void clear() { bosses.clear(); }
    bool empty() const { return bosses.empty(); }

    // One step of every ball: the phase logic - walking in, the crush
    // run, the ranged stand-off, the fury, the flee - then the wall
    // blocking, the ground keeping and the roll itself.
    // `people` are the living bodies the host counts huntable, named by
    // id: the players, and the turrets the ball has heat on. The hunt
    // rides the hottest ledger entry, whatever the distance; no heat,
    // and the nearest player holds it. The nav is handed in
    // mutably: its next_step reads (and so in this codebase is) a living
    // field, not a const one. The host speaks the wire: bolts, crushes,
    // strokes and smoke tells are asked of it.
    void tick(Nav& nav, const SolidMap& map,
              const std::vector<Target>& people, Host& host, double now,
              double dt);

    // Apply damage: hp down, the melee ledger up, and a boss paid out
    // entirely is no longer standing. The phases read both on their own
    // beats; `now` is the burst window's clock. `from`, when the host
    // names it, is where the damage landed - the direction the shot
    // came from - and the boss is thrown back along it, by the knockback
    // numbers (kKnock*): the more damage, the farther back. `attacker`,
    // when the host names one, is the heat's owner: the damage fills
    // its ledger entry, and the hunt reads it.
    void hurt(int id, int amount, double now, const Vec3* from = nullptr,
              int attacker = -1);

    // The complete wire state, balls and pieces and all.
    std::vector<BossState> wire_state() const;

    // Whether any standing ball holds heat on the named target. The
    // host asks it for the turret list: only a turret the ball has
    // heat on hunts like a player.
    bool aggro_on(int target_id) const {
        for (const Boss& b : bosses)
            if (b.alive) {
                const auto it = b.aggro.find(target_id);
                if (it != b.aggro.end() && it->second > 0.0F)
                    return true;
            }
        return false;
    }

    std::vector<Boss> bosses;
};

} // namespace boss
