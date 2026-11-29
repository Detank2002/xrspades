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
constexpr float kRadius = 3.75F;     // the ball's own radius, blocks
constexpr float kPathSpeed = 3.2F;   // blocks/s on the way in
constexpr float kChaseSpeed = 4.6F;  // blocks/s on the hunt
constexpr float kChaseRange = 80.0F; // blocks: nearer than this, it hunts
constexpr int kDefaultHp = 2000;     // the ball the prototype stands up with
constexpr float kGravity = 25.0F;   // blocks/s^2, z down as everywhere here
constexpr float kMaxClimb = 1.6F;   // blocks it rolls up onto in one go
constexpr double kPathAskEvery = 0.25; // s between asks of the way in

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

    // One step of every ball: the way in or the hunt, the wall's own veto,
    // the ground's own keep and the roll itself. `people` are the positions
    // of the living the host counts huntable; the ball picks its own nearest.
    // The horde is handed in mutably, for its next_step reads (and so in
    // this codebase is) a living field, not a const one.
    void tick(horde::Horde& horde, const SolidMap& map,
              const std::vector<Vec3>& people, double now, double dt);

    // The whole of it as the wire says it, balls and pieces and all.
    std::vector<proto::BossState> wire_state() const;

    std::vector<Boss> bosses;
};

} // namespace boss
