#include "Bosses.h"

#include "Turrets.h"

#include <algorithm>
#include <cmath>

namespace host {
namespace feature {

void Bosses::on_start(feature::Host&) {
    world.clear();
    sent_any = false;
    full_next = 0.0;
    move_next = 0.0;
}

bool Bosses::on_chat(feature::Host&, int player, const std::string& text) {
    if (text.rfind("/boss", 0) != 0) return false;
    Player& p = *w.players[static_cast<size_t>(player)];
    // /bossclear (and /bossremove) takes every one down and owes the
    // wire the empty whole.
    if (text == "/bossclear" || text == "/bossremove") {
        world.clear();
        full_next = 0.0;
        w.system_chat("The boss falls apart.");
        return true;
    }
    if (!p.alive || p.zombie) {
        w.system_chat("The living call the boss.", p.id);
        return true;
    }
    // /boss: one stood fourteen blocks before the caller's eye, on the
    // ground the column under it keeps.
    const Vec3 at{p.body.pos.x + p.body.ori.x * 14.0f, p.body.pos.y + p.body.ori.y * 14.0f,
                  p.body.pos.z};
    world.spawn(w.phys_map, at, boss::kDefaultHp);
    full_next = 0.0;
    w.system_chat("The boss rolls in.");
    return true;
}

void Bosses::send_smoke_claimers(const ByteWriter& bw) {
    for (auto& o : w.players)
        if (o && o->peer && !o->loading && o->ext_smoke && o->playing()) w.send(*o, bw);
}

// Every ball and every piece, at once when one stands or falls and whole
// again every five seconds, so a client that finishes loading mid-game is
// never left staring at a ball it cannot see. An empty list is owed once
// too - the balls all came down.
void Bosses::full_send() {
    const std::vector<boss::BossState> list = world.wire_state();
    if (list.empty() && !sent_any) return;
    sent_any = !list.empty();
    ByteWriter bw;
    boss::write_full(bw, list);
    send_smoke_claimers(bw);
}

void Bosses::send_full_to(Player& p) {
    if (world.empty()) return;
    ByteWriter ball;
    boss::write_full(ball, world.wire_state());
    if (p.loading) p.saved.push_back(ball.data);
    else w.send(p, ball);
}

std::vector<nade::Ball> Bosses::balls() const {
    std::vector<nade::Ball> out;
    for (const boss::Boss& b : world.bosses)
        if (b.alive) out.push_back(nade::Ball{b.pos, boss::kRadius});
    return out;
}

// The ball pays its share of a burst like any walker: the same blast the
// bodies read, and the thrower alone told the number.
void Bosses::blast(const Vec3& pos, float scale, float reach_scale, Player* owner) {
    for (const boss::Boss& b : world.bosses) {
        if (!b.alive) continue;
        const float dmg = nade::blast_damage(&w.phys_map, pos, b.pos, scale, reach_scale);
        if (static_cast<int>(dmg) <= 0) continue;
        const int id = b.id;
        const Vec3 at = b.pos;
        world.hurt(id, static_cast<int>(dmg), w.world_time, &pos, owner ? owner->id : -1);
        if (owner && owner->peer && !owner->loading && owner->ext_smoke && owner->playing()) {
            ByteWriter bw;
            boss::write_damage(bw, id, static_cast<int>(dmg), at);
            w.send(*owner, bw);
        }
    }
}

// The fury's head spends itself at the landing: a quarter of the
// grenade's burst on the people, not a block of the world bitten, and no
// hand owns it.
void Bosses::head_burst(const Vec3& pos) {
    if (pos.x < 0 || pos.x > 512 || pos.y < 0 || pos.y > 512 || pos.z < 0 || pos.z > 63) return;
    for (auto& pp : w.players) {
        if (!pp || !pp->alive || pp->zombie || pp->spectator() || pp->team != kPeople) continue;
        const float dmg = nade::blast_damage(&w.phys_map, pos, pp->body.pos, 0.25F);
        if (static_cast<int>(dmg) <= 0) continue;
        w.set_hp(*pp, pp->hp - static_cast<int>(dmg), nullptr, kFallKill, &pos);
    }
    turret_bite(pos, 2.0F);
}

// The sentry pillars within radius of at come down, blocks and all, the
// way the breaker's stroke takes a column.
void Bosses::turret_bite(const Vec3& at, float radius) {
    if (!w.sentries) return;
    const float r2 = radius * radius;
    std::vector<std::pair<int, int>> cols;
    std::vector<int> zs;
    for (const Turret& t : w.sentries->turrets) {
        const float dx = static_cast<float>(t.x) + 0.5F - at.x;
        const float dy = static_cast<float>(t.y) + 0.5F - at.y;
        const float dz = static_cast<float>(t.z) + 0.5F - at.z;
        if (dx * dx + dy * dy + dz * dz > r2) continue;
        cols.emplace_back(t.x, t.y);
        zs.push_back(t.z);
    }
    // Dug after the walk: the turret tick erases a pillar whose blocks
    // are gone, which would move the list under the loop.
    for (size_t k = 0; k < cols.size(); ++k)
        boss_dig(cols[k].first, cols[k].second, zs[k], zs[k] - 1);
}

// A tranche's balls stand in the fronts' own doors, one a front; the
// scout holding no door there, the corner itself stands in. The spawn
// grounds each on its column's top.
void Bosses::spawn_tranche(int count) {
    const int pool = std::max(1, w.horde->spawn_pool());
    for (int k = 0; k < count; ++k) {
        int ax = -1, ay = -1;
        w.horde->front_anchor(k % pool, ax, ay);
        if (ax < 0 || ay < 0) {
            const int corner = w.horde->ranked_corner(k % pool);
            ax = w.horde->config().spawn_x[corner];
            ay = w.horde->config().spawn_y[corner];
        }
        const Vec3 at{static_cast<float>(ax) + 0.5F, static_cast<float>(ay) + 0.5F, 0.0F};
        world.spawn(w.phys_map, at, boss::kDefaultHp);
    }
    full_next = 0.0;
}

// The face the wire knows the ball's dig by: a walker's own id, for the
// client reads a block come off at a hand it can see. A world with no
// living walker stands on 0.
uint8_t Bosses::dig_id() const {
    for (auto& q : w.players)
        if (q && q->zombie && q->alive) return static_cast<uint8_t>(q->id);
    return 0;
}

// The bell both the ball's projectiles ride, solved the mortar's way onto
// the person's own place. A wall met on the way takes the landing; a ride
// that met nothing is served the top of the solid under it. False: the
// world holds no place to land, and nothing is thrown.
bool Bosses::arc(Vec3& from, const Vec3& aim, Vec3& at_pos, Vec3& vel, float& rode) {
    // The throw starts outside the boss's skin, toward the aim (straight
    // down for an aim inside the skin): from inside, the client's
    // grenade would bounce off the boss's own hide.
    {
        const float sx = aim.x - from.x, sy = aim.y - from.y, sz = aim.z - from.z;
        const float sd = std::sqrt(sx * sx + sy * sy + sz * sz);
        const float want = boss::kRadius + 0.75F;
        const float reach = sd > 1.0F ? sd - 1.0F : 0.0F;
        if (sd > 0.01F && reach >= want) {
            from.x += sx / sd * want;
            from.y += sy / sd * want;
            from.z += sz / sd * want;
        } else {
            from.z -= want;
        }
    }
    const Vec3 land = aim;
    const float dx = land.x - from.x, dy = land.y - from.y;
    const float d = std::sqrt(dx * dx + dy * dy);
    const float flight = std::min(kSpitMaxFlight, std::max(kSpitMinFlight, d / 10.0f));
    vel.x = (land.x - from.x) / (flight * nade::kBlocksPerUnit);
    vel.y = (land.y - from.y) / (flight * nade::kBlocksPerUnit);
    vel.z = (land.z - from.z) / (flight * nade::kBlocksPerUnit) - 0.5f * flight;
    at_pos = from;
    Vec3 at_vel = vel;
    rode = flight;
    bool touched = false;
    for (int tick = 1; tick <= 240; ++tick) {
        const float left = flight - static_cast<float>(tick - 1) * nade::kTickDt;
        if (left <= 0.0f) break;
        const Vec3 last = at_pos;
        at_vel.z += nade::kTickDt;
        at_pos.x += at_vel.x * nade::kTickDt * nade::kBlocksPerUnit;
        at_pos.y += at_vel.y * nade::kTickDt * nade::kBlocksPerUnit;
        at_pos.z += at_vel.z * nade::kTickDt * nade::kBlocksPerUnit;
        if (w.phys_map.solid(static_cast<int>(std::floor(at_pos.x)),
                             static_cast<int>(std::floor(at_pos.y)),
                             static_cast<int>(std::floor(at_pos.z)))) {
            at_pos = last;
            rode = static_cast<float>(tick) * nade::kTickDt;
            touched = true;
            break;
        }
    }
    if (!touched) {
        const int gx = static_cast<int>(std::floor(at_pos.x));
        const int gy = static_cast<int>(std::floor(at_pos.y));
        int gz = static_cast<int>(std::floor(at_pos.z)) + 1;
        while (gz < 64 && !w.phys_map.solid(gx, gy, gz)) ++gz;
        if (gz >= 64) return false;
        at_pos.z = static_cast<float>(gz);
    }
    return !(at_pos.x < 0 || at_pos.x > 512 || at_pos.y < 0 || at_pos.y > 512 ||
             at_pos.z < 0 || at_pos.z > 63);
}

// The way in reads the same living field the pack walks.
bool Bosses::next_step(int x, int y, int z, int& tx, int& ty, int& tz) {
    return w.horde && w.horde->next_step(x, y, z, tx, ty, tz);
}

// One acid bolt on the spitter's own arc: no hand owns it.
void Bosses::boss_spit(const Vec3& from, const Vec3& aim) {
    Vec3 start = from;
    Vec3 at_pos, vel;
    float rode;
    if (!arc(start, aim, at_pos, vel, rode)) return;
    Grenade g{-1, kTargets, at_pos, w.world_time + static_cast<double>(rode)};
    g.acid = true;
    g.boss = true;
    w.grenades.push_back(g);
    ByteWriter bw;
    bw.write_u8(static_cast<uint8_t>(PacketId::GrenadePacket));
    bw.write_u8(kBoltThrower);
    bw.write_f32(rode);
    bw.write_vec(start);
    bw.write_vec(vel);
    w.broadcast(bw, false);
}

// The fury's throw: a boomer's head on the same bell. The wire's fuse
// carries the ride and the head's wick both, so the client's grenade and
// the server burst as one.
void Bosses::boss_head(const Vec3& from, const Vec3& aim) {
    Vec3 start = from;
    Vec3 at_pos, vel;
    float rode;
    if (!arc(start, aim, at_pos, vel, rode)) return;
    Grenade g{-1, kTargets, at_pos,
              w.world_time + static_cast<double>(rode) + boss::kHeadArmTime};
    g.boss = true;
    g.head = true;
    w.grenades.push_back(g);
    ByteWriter bw;
    bw.write_u8(static_cast<uint8_t>(PacketId::GrenadePacket));
    bw.write_u8(kHeadThrower);
    bw.write_f32(rode + static_cast<float>(boss::kHeadArmTime));
    bw.write_vec(start);
    bw.write_vec(vel);
    w.broadcast(bw, false);
}

// The crush of the melee reach: every living person within the radius
// takes the bite and is knocked back and up (the client owns its own
// position, so the kick is sent as a velocity), and the sentries in the
// radius are bitten too. True when a person was hit.
bool Bosses::boss_crush(const Vec3& at, float radius) {
    const float r2 = radius * radius;
    bool took = false;
    for (auto& pp : w.players) {
        if (!pp || !pp->alive || pp->zombie || pp->spectator() || pp->team != kPeople) continue;
        const float dx = pp->body.pos.x - at.x;
        const float dy = pp->body.pos.y - at.y;
        const float dz = pp->body.pos.z + 2.25f - at.z;
        if (dx * dx + dy * dy + dz * dz > r2) continue;
        w.hit(*pp, 24, nullptr, kMeleeKill);
        const float kx = pp->body.pos.x - at.x;
        const float ky = pp->body.pos.y - at.y;
        const float kl = std::sqrt(kx * kx + ky * ky);
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::CrushKick));
        bw.write_f32(kl > 0.01F ? kx / kl * boss::kCrushKnock : 0.0F);
        bw.write_f32(kl > 0.01F ? ky / kl * boss::kCrushKnock : 0.0F);
        bw.write_f32(physics::kJumpVelocity);
        w.send(*pp, bw);
        took = true;
    }
    turret_bite(at, radius);
    return took;
}

// The breaker's stroke on one column, the core's column, its zone and the
// bedrock held. z counts down, and the span is taken in whichever order
// the brain named it.
void Bosses::boss_dig(int x, int y, int z_from, int z_to) {
    if (z_from > z_to) std::swap(z_from, z_to);
    if (z_to < 0) z_to = 0;
    std::vector<Cell> removed;
    for (int z = z_from; z <= z_to; ++z) {
        if (!w.map.solid(x, y, z)) continue;
        if (w.core_column_cell(x, y, z) || w.core_zone_cell(x, y, z)) continue;
        if (z >= 62) continue;
        if (w.map.destroy_point(x, y, z, &removed) <= 0) continue;
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::BlockAction));
        bw.write_u8(dig_id());
        bw.write_u8(static_cast<uint8_t>(kDestroyBlock));
        bw.write_i32(x);
        bw.write_i32(y);
        bw.write_i32(z);
        w.broadcast(bw, true);
    }
    if (!removed.empty()) w.touched(removed, false);
}

void Bosses::boss_smoke(proto::SmokeStyle style, const Vec3& at, std::uint8_t radius,
                        std::uint8_t red, std::uint8_t green, std::uint8_t blue,
                        std::uint8_t opacity, std::uint16_t stay, std::uint8_t fade) {
    w.vapour(0, style, at, radius, red, green, blue, opacity, stay, fade);
}

// The guns' word on the ball: the eye's ray pays the ball's hide at the
// gun's own cadence, the line walked by the solid map. The shooter alone
// is told the number.
void Bosses::shots() {
    for (auto& q : w.players) {
        if (!q || !q->alive || q->zombie || q->spectator() || q->team != kPeople) continue;
        if (q->tool != kToolWeapon || !q->gun.shoot || q->gun.is_empty(w.world_time)) continue;
        if (w.world_time < q->boss_hit_at + q->gun.spec().delay) continue;
        const Vec3 eye = q->body.pos;
        const Vec3 dir = q->body.ori;
        for (const boss::Boss& b : world.bosses) {
            if (!b.alive) continue;
            const float ox = b.pos.x - eye.x;
            const float oy = b.pos.y - eye.y;
            const float oz = b.pos.z - eye.z;
            const float proj = ox * dir.x + oy * dir.y + oz * dir.z;
            if (proj <= 0.0F) continue;
            const float miss2 = ox * ox + oy * oy + oz * oz - proj * proj;
            if (miss2 > boss::kRadius * boss::kRadius) continue;
            bool clear = true;
            const int steps = static_cast<int>(proj / 0.2f);
            for (int s = 1; s < steps; ++s) {
                const float t = static_cast<float>(s) * 0.2f;
                if (w.phys_map.solid(static_cast<int>(std::floor(eye.x + dir.x * t)),
                                     static_cast<int>(std::floor(eye.y + dir.y * t)),
                                     static_cast<int>(std::floor(eye.z + dir.z * t)))) {
                    clear = false;
                    break;
                }
            }
            if (!clear) continue;
            q->boss_hit_at = w.world_time;
            const int dmg = q->gun.spec().damage[0] + w.gun_damage_bonus(*q, q->gun.type);
            const Vec3 at{eye.x + dir.x * proj, eye.y + dir.y * proj, eye.z + dir.z * proj};
            const int id = b.id;
            world.hurt(id, dmg, w.world_time, &at, q->id);
            if (q->peer && !q->loading && q->ext_smoke && q->playing()) {
                ByteWriter bw;
                boss::write_damage(bw, id, dmg, at);
                w.send(*q, bw);
            }
            break;
        }
    }
}

void Bosses::on_tick(feature::Host&) {
    if (!w.horde || world.empty()) {
        // The last ball down is still owed its empty whole.
        if (sent_any && w.world_time >= full_next) {
            full_next = w.world_time + kTrailResend;
            full_send();
        }
        return;
    }
    // The hunt's targets: every living defender by id, and each sentry
    // the boss holds heat on (shot at it), by kTurretTargetBase + its id.
    std::vector<boss::Target> people;
    for (auto& q : w.players)
        if (q && q->alive && !q->zombie && q->playing() && q->team == kPeople) {
            boss::Target t;
            t.id = q->id;
            t.pos = q->body.pos;
            people.push_back(t);
        }
    if (w.sentries)
        for (const Turret& tr : w.sentries->turrets) {
            const int tid = boss::kTurretTargetBase + static_cast<int>(tr.id);
            if (!world.aggro_on(tid)) continue;
            boss::Target t;
            t.id = tid;
            t.pos = Vec3{static_cast<float>(tr.x) + 0.5F, static_cast<float>(tr.y) + 0.5F,
                         static_cast<float>(tr.z) + 0.5F};
            people.push_back(t);
        }
    world.tick(*this, w.phys_map, people, *this, w.world_time, kTick);
    shots();
    if (w.world_time >= full_next) {
        full_next = w.world_time + kTrailResend;
        full_send();
    }
    if (w.world_time >= move_next) {
        move_next = w.world_time + 0.1;
        const std::vector<boss::BossState> list = world.wire_state();
        if (!list.empty()) {
            ByteWriter bw;
            boss::write_move(bw, list);
            send_smoke_claimers(bw);
        }
    }
}

}  // namespace feature
}  // namespace host
