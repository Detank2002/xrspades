#pragma once
// The boss ball: an agglomerate of zombie parts, torn from every outfit the
// horde wears, rolled into one sphere that walks the way in on its own limbs.
// The brains only: the composition, the rolling walk and the ground it keeps
// to. Players, packets and commands stay in Server.cpp, which spawns one of
// these by /boss and ticks it beside the horde; the wire it speaks is the
// Smoke extension's own (subs 7 and 8), drawn by the client's BossEntity.
//
// The prototype's walk: the ball is a centre and a radius, and the ground is
// a surface the centre hangs above - the bottom of the ball rests on the top
// face of the column under it, exactly as a walker's feet do. On the way in
// it asks the horde's own field where to step, so it rolls the same road the
// pack walks, around walls and over stairs; a person within kChaseRange
// turns it loose - a straight bearing at them, walls notwithstanding until
// its own attacks are stood up. It climbs a step of kMaxClimb in one roll
// and refuses a taller face; it pours off any ledge under it, for the dead
// fear no landing.
#include <cstdint>
#include <deque>
#include <utility>
#include <vector>

#include "Protocol.h"
#include "Vec3.h"

class SolidMap;

namespace horde {
class Horde;
}

namespace boss {

// --- the prototype's numbers: tune them in play, then freeze the winners --
// The radius is shared with the client's BossEntity, which draws its pieces
// by it: the two must be told the same number or the ball the eye sees and
// the ground the server keeps are two different balls.
constexpr float kRadius = 2.8F;      // the ball's own radius, blocks
constexpr float kPathSpeed = 3.2F;   // blocks/s on the way in
constexpr float kChaseSpeed = 4.6F;  // blocks/s on the hunt (the band it holds)
constexpr float kMeleeSpeed = 9.36F; // blocks/s: nine tenths of the sprint
                                     // a person's own legs keep (their
                                     // physics ride the sprint's 1.3x of
                                     // 0.325 vel units, x32, less a tenth)
constexpr float kChaseRange = 80.0F; // blocks: nearer than this, it hunts
constexpr int kDefaultHp = 8000;     // the ball the prototype stands up with
constexpr float kGravity = 25.0F;   // blocks/s^2, z down as everywhere here
constexpr float kMaxClimb = 1.6F;   // blocks it rolls up onto in one go
constexpr double kPathAskEvery = 0.25; // s between asks of the way in

// --- the phases' own numbers: the war's whole choreography, tunable --
// The melee: a straight crush run that ends three ways - the reach, the
// hurt taken, the clock - and each of them hands the war to the ranged
// stand-off, which gives the melee back when its burst is spent.
constexpr float kMeleeGiveUp = 2500.0F;  // hurt one melee may take
constexpr double kMeleeTimeout = 15.0;   // s without a reach before it stands off
constexpr float kCrushRange = 4.0F;      // blocks centre-to-person of the crush
constexpr double kCrushEvery = 0.8;      // s between crushes while it stands on someone
constexpr float kRangedBand = 30.0F;      // blocks it holds the ranged war at
constexpr double kTellTime = 1.5;        // the green tell before the burst
constexpr int kRangedShots = 5;          // bolts in one burst
constexpr double kRangedGap = 0.2;       // between the burst's bolts (five a second)
// The fury's own doors: the war keeps its course until the hurt's word
// alone opens one - never the mend's. A burst of kFuryBurst hurt taken
// inside kFuryBurstWindow seconds opens it, and so does the damage that
// crosses any share of kFuryShares, each spent but once (the heal never
// re-arms a spent share). However it opened, the fury stands kFuryTime
// seconds and hands the war back to the crush run.
constexpr float kFuryBurst = 500.0F;      // hurt in the window that opens it
constexpr double kFuryBurstWindow = 3.0; // s the window's hurt counts in
constexpr float kFuryShares[] = {        // of hp_max: damage crossing one
    0.80F, 0.60F, 0.50F, 0.40F, 0.30F}; // spends it, each its own once
constexpr double kFuryTime = 15.0;       // s the fury stands, then the war
                                         // takes its own course again
constexpr double kFurySpitEvery = 1.0;   // a head a second in the fury
constexpr double kFurySmokeEvery = 0.5; // the red word's beat
constexpr double kFuryDigEvery = 0.6;    // the breaker stroke's pace in the fury
constexpr float kHealHpShare = 0.30F;    // of hp_max: from here the fury mends
constexpr float kFleeHpShare = 0.20F;    // of hp_max: at or under, the flee
constexpr double kHealSeconds = 30.0;    // the mend, whole from empty
constexpr double kHealSmokeEvery = 0.6;  // the blue bed's beat
constexpr double kFleeLeapEvery = 1.8;   // s between the flee's bounds
constexpr float kLeapSpeed = 9.0F;       // the bound's own pace, blocks/s
constexpr float kLeapUp = 12.0F;         // the bound's own climb, z up (negative
                                         // z): a near three-block apex, and
                                         // whatever stands taller the stroke
                                         // takes on the way (see the bound)
constexpr double kHeadArmTime = 1.0;     // the head's own wick after landing

// The host's own hands: the words the boss brain asks of Server.cpp, for
// the spitter's bolt, the crush of the melee, the breaker's stroke and
// the smoke of every tell are the host's to speak - the wire and the
// kitchen belong to it, and this file owns the brain alone.
class Host {
public:
    virtual ~Host() = default;
    // One acid bolt on the spitter's own arc, from the ball's middle at
    // the person named by `aim` (the person's eye place: the host walks
    // it down to the ground under the feet the way the spitter does).
    virtual void boss_spit(const Vec3& from, const Vec3& aim) = 0;
    // The fury's own throw: a boomer's head on the bolt's own arc, which
    // sits its own kHeadArmTime wick after the landing - pulsing, the
    // client's own show - and spends itself in a quarter of a grenade's
    // burst: the people alone pay it, and never a block of the world is
    // bitten.
    virtual void boss_head(const Vec3& from, const Vec3& aim) = 0;
    // The crush of the melee reach: every person within `radius` of `at`
    // pays the spade's own hurt, no one's hand on the ledger.
    virtual void boss_crush(const Vec3& at, float radius) = 0;
    // The breaker's stroke on one column, the band of voxels named, z
    // from the face's own top plane down to the last it must lose: the
    // host keeps the core, its zone and the bedrock its own way, and
    // never a stair is cut below the band.
    virtual void boss_dig(int x, int y, int z_from, int z_to) = 0;
    // A smoke word in any colour: the spitter's green tell, the boomer's
    // red fury and the healer's blue bed all speak it.
    virtual void boss_smoke(proto::SmokeStyle style, const Vec3& at,
                            std::uint8_t radius, std::uint8_t red,
                            std::uint8_t green, std::uint8_t blue,
                            std::uint8_t opacity, std::uint16_t stay,
                            std::uint8_t fade) = 0;
};

// One torn-off part hanging on the ball. The variant is the outfit it was
// torn from, in the wire's own fixed order: 0 ZombieGrunt1, 1 ZombieGrunt2,
// 2 ZombieGrunt3, 3 ZombieBoomer, 4 ZombieLeaper, 5 ZombiePurple,
// 6 ZombieSpitter, 7 ZombieTank, 8 ZombieYellow. The part is 0 Torso,
// 1 Head, 2 Arm, 3 ArmRight, 4 Leg, 5 LegRight - the client reads both the
// same order, so a piece is one draw. The place on the ball is two angles:
// theta round the vertical from +Y toward +X, phi the latitude, negative
// the south (z down, so phi > 0 hangs on the upper hemisphere). Orient is
// the piece's own tilt round its outward axis, so the parts lie on the
// ball at every angle: an agglomerate, not a shell.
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
    std::uint8_t id = 0;   // the wire's own name for it, 1..255
    Vec3 pos{};            // the centre; z down
    Vec3 vel{};            // blocks/s; z down, and only the fall uses it
    float yaw = 0.0F;      // the bearing it rolls on: atan2(dx, dy)
    float omega = 0.0F;    // the roll's angular speed, rad/s
    bool chase = false;    // true while a person holds its hunt
    int hp = 0, hp_max = 0;
    std::vector<Piece> pieces;

    // the way in's own last word, re-asked on its own cadence
    double next_path_ask = 0.0;
    bool step_valid = false;
    float step_tx = 0.0F, step_ty = 0.0F;  // the cell centre it rolls at

    // --- the war: which phase it stands in, and the phase's own clocks --
    enum class Phase : std::uint8_t {
        Seek,    // nobody near: the way in on the horde's own field
        Melee,   // the crush run at the person the war named
        Ranged,  // the stand-off: the green tell, then the burst of bolts
        Fury,    // the hurt's own word alone: a burst of hurt, or a
                 // share crossed by damage - the crush and a bolt a second,
                 // the breaker's stroke through what stands in the way,
                 // the red word said at its own beat
        Flee     // at or under kFleeHpShare: bounds away, the blue bed
                 // and the mend, whole over its own half a minute
    };
    Phase phase = Phase::Seek;
    double phase_at = 0.0;   // when this phase began
    int melee_taken = 0;    // the hurt this melee phase has taken
    int shots_left = 0;     // bolts the current burst still owes
    double next_shot = 0.0; // when the burst's next bolt may leave
    double next_spit = 0.0; // the fury's head cadence
    double next_smoke = 0.0F;// the fury's red word / the flee's blue bed beat
    double next_heal_smoke = 0.0; // the fury's own mend's blue beat
    double next_dig = 0.0;  // the breaker stroke's own pace in the fury
    double next_crush = 0.0;// the crush cadence while it stands on someone
    double next_leap = 0.0; // the flee's bounds, their own cadence
    bool leaping = false;   // mid-bound: the arc owns it, the ground lands it
    double heal_acc = 0.0;  // the mend's whole points, carried whole
    bool fury_due = false;  // the hurt's word: the fury is owed, and the
                            // next tick alone hears it
    std::uint8_t fury_said = 0;  // the shares damage has already spent, a
                                 // bit a share, never re-armed by the mend
    std::deque<std::pair<double, int>> hurt_log;  // the burst window's own
                                                  // ledger, its times kept
};

class BossWorld {
public:
    // One ball of parts: every zombie outfit in one exemplar of its six
    // pieces, 54 in all, thrown at the whole sphere by area - no band, no
    // spiral, no two sharing a bearing - and each given its own tilt, so
    // the parts pack together into an agglomerate rather than spread out
    // over a shell. The ball is grounded on the column under it before it
    // stands.
    void spawn(const SolidMap& map, const Vec3& at, int hp_max);

    // Every ball down at once; the wire is owed the empty whole by the host.
    void clear() { bosses.clear(); }
    bool empty() const { return bosses.empty(); }

    // One step of every ball: the phases' own choreography - the way in,
    // the crush run, the stand-off burst, the fury, the flee - then the
    // wall's own veto, the ground's own keep and the roll itself.
    // `people` are the positions of the living the host counts huntable;
    // the ball picks its own nearest. The horde is handed in mutably, for
    // its next_step reads (and so in this codebase is) a living field,
    // not a const one. The host speaks the wire: the bolts, the crush,
    // the strokes and the smoke of every tell are asked of it.
    void tick(horde::Horde& horde, const SolidMap& map,
              const std::vector<Vec3>& people, Host& host, double now,
              double dt);

    // The host's word of hurt: the hp down, the melee's own ledger up,
    // and a ball paid out entirely is no longer standing. The phases
    // read both on their own beats; `now` is the burst window's clock.
    void hurt(int id, int amount, double now);

    // The whole of it as the wire says it, balls and pieces and all.
    std::vector<proto::BossState> wire_state() const;

    std::vector<Boss> bosses;
};

} // namespace boss
