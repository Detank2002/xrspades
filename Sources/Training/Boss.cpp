// The boss ball's own two halves: what it is made of, and how it rolls. The
// spawn composes the ball once and the wire carries the whole of it; the
// walk is a centre that keeps the ground's surface under its bottom, asks
// the horde's field for the way in and takes a straight bearing at the
// hunt. See Boss.h for the shape of it.

#include "Boss.h"

#include <algorithm>
#include <cmath>

#include "Horde.h"
#include "SolidMap.h"

namespace boss {

namespace {

// The stand plane of the column under a bottom at world z. Z counts down:
// the sky sits at the low z, a run's surface is its own top voxel (the
// smallest z of the run, the plane the dead stand on, the same value the
// horde's own field walks), so the ball's bottom resting is exactly that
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

void BossWorld::tick(horde::Horde& horde, const SolidMap& map,
                     const std::vector<Vec3>& people, double now, double dt) {
    for (Boss& b : bosses) {
        // --- the way it wants to roll ---
        float dirx = 0.0F, diry = 0.0F, speed = 0.0F;
        b.chase = false;
        if (!people.empty()) {
            const Vec3* at = nullptr;
            float best = 0.0F;
            for (const Vec3& q : people) {
                const float dx = q.x - b.pos.x, dy = q.y - b.pos.y;
                const float d2 = dx * dx + dy * dy;
                if (at == nullptr || d2 < best) { best = d2; at = &q; }
            }
            if (at != nullptr && best <= kChaseRange * kChaseRange) {
                const float l = std::sqrt(best);
                if (l > 0.001F) {
                    dirx = (at->x - b.pos.x) / l;
                    diry = (at->y - b.pos.y) / l;
                    speed = kChaseSpeed;
                    b.chase = true;
                }
            }
        }
        if (!b.chase) {
            // the way in's own advice, asked on its own cadence: the same
            // field the pack walks, so the ball rolls the same road around
            // whatever has been built since
            if (now >= b.next_path_ask) {
                b.next_path_ask = now + kPathAskEvery;
                int tx = 0, ty = 0, tz = 0;
                const int cx = static_cast<int>(b.pos.x);
                const int cy = static_cast<int>(b.pos.y);
                const int foot = static_cast<int>(std::lround(b.pos.z + kRadius));
                if (horde.next_step(cx, cy, foot, tx, ty, tz)) {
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
        // refused; the ball stands and tries again, for the walls are the
        // dig's own errand and the dig is not stood up yet.
        float moved = 0.0F;
        if (speed > 0.0F) {
            const float nx = b.pos.x + dirx * speed * dt;
            const float ny = b.pos.y + diry * speed * dt;
            const float bottom = b.pos.z + kRadius;
            const int gz = ground_z(map, static_cast<int>(std::floor(nx)),
                                    static_cast<int>(std::floor(ny)), bottom);
            if (bottom - static_cast<float>(gz) <= kMaxClimb) {
                b.pos.x = nx;
                b.pos.y = ny;
                moved = speed * dt;
            }
        }

        // --- the ground's own keep ---
        const int gz = ground_z(map, static_cast<int>(std::floor(b.pos.x)),
                                static_cast<int>(std::floor(b.pos.y)),
                                b.pos.z + kRadius);
        const float surface = static_cast<float>(gz);
        const float bottom = b.pos.z + kRadius;
        if (surface < bottom) {
            // a step under it, or sunk into one: roll up onto the surface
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
        if (moved > 0.0F) b.yaw = std::atan2(dirx, diry);
    }

    // sweep the fallen out of the world (a ball the void took whole)
    bosses.erase(std::remove_if(bosses.begin(), bosses.end(),
                                [](const Boss& b) { return !b.alive; }),
                 bosses.end());
}

std::vector<proto::BossState> BossWorld::wire_state() const {
    std::vector<proto::BossState> list;
    for (const Boss& b : bosses) {
        proto::BossState s;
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
        s.chase = b.chase ? 1 : 0;
        s.hp = b.hp > 65535 ? 65535 : (b.hp < 0 ? 0 : static_cast<uint16_t>(b.hp));
        s.hp_max = b.hp_max > 65535 ? 65535
                                  : (b.hp_max < 0 ? 0
                                                  : static_cast<uint16_t>(b.hp_max));
        // the pieces: the angles carried as the wire's own bytes, theta in
        // 256ths of the circle, phi in 255ths of the pole-to-pole span,
        // and the piece's own tilt in 256ths of its own circle
        s.pieces.reserve(b.pieces.size());
        for (const Piece& p : b.pieces) {
            proto::BossPieceState w;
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

} // namespace boss
