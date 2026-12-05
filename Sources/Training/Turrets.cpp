#include "Turrets.h"

#include "Bosses.h"

#include <algorithm>

namespace host {
namespace feature {

bool Turrets::on_chat(Host&, int player, const std::string& text) {
    if (text.rfind("/turret", 0) != 0 && text.rfind("/sentry", 0) != 0) return false;
    turret_command(*w.players[static_cast<size_t>(player)], text);
    return true;
}

// Where a gun's works are: the centre of its top block, one block
// above the ground it stands on.
Vec3 Turrets::turret_muzzle(const Turret& t) const {
    return Vec3{static_cast<float>(t.x) + 0.5f, static_cast<float>(t.y) + 0.5f,
                static_cast<float>(t.z) - 1.0f};
}

// The block under the builder's eye, along the line they look down, out
// to the place's own reach: the gun goes ON that block, not in front of
// it - what the crosshair names is the ground the pillar stands on.
bool Turrets::turret_aim_hit(const Player& p, int& hx, int& hy, int& hz) const {
    const Vec3& o = p.body.pos;
    const Vec3& d = p.body.ori;
    for (float s = 0.5f; s <= turret_cfg.place_range; s += 0.1f) {
        const int ix = static_cast<int>(std::floor(o.x + d.x * s));
        const int iy = static_cast<int>(std::floor(o.y + d.y * s));
        const int iz = static_cast<int>(std::floor(o.z + d.z * s));
        if (!VoxelMap::valid(ix, iy, iz)) return false;
        if (w.map.solid(ix, iy, iz)) {
            hx = ix;
            hy = iy;
            hz = iz;
            return true;
        }
    }
    return false;
}

// The gun a pillar cell belongs to: both its blocks carry its name.
int Turrets::turret_at(int x, int y, int z) const {
    for (size_t i = 0; i < turrets.size(); ++i) {
        const Turret& t = turrets[i];
        if (t.x != x || t.y != y) continue;
        if (z == t.z || z == t.z - 1) return static_cast<int>(i);
    }
    return -1;
}

// Whether the gun's own flight is clear to a body: sampled a quarter
// block a step, the first block and a half stepped over for the pillar
// the works stand on.
bool Turrets::turret_sight(const Vec3& from, const Vec3& to) const {
    const float dx = to.x - from.x, dy = to.y - from.y, dz = to.z - from.z;
    const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (dist < 1.5f) return true;
    const int steps = std::max(2, static_cast<int>(dist / 0.25f));
    for (int k = 6; k < steps; ++k) {
        const float s = static_cast<float>(k) / static_cast<float>(steps);
        const int ix = static_cast<int>(std::floor(from.x + dx * s));
        const int iy = static_cast<int>(std::floor(from.y + dy * s));
        const int iz = static_cast<int>(std::floor(from.z + dz * s));
        if (w.map.solid(ix, iy, iz)) return false;
    }
    return true;
}

// The aim, quantized for the wire: the word the smoke buries in its
// third version, so the client that draws the works needs no other.
// The climb is read with smaller z the higher, the same as everywhere
// here: a target above reads a negative pitch.
uint8_t Turrets::turret_yaw_pack(float dx, float dy) {
    const double deg = std::atan2(static_cast<double>(dx), static_cast<double>(dy)) *
                       (180.0 / 3.14159265358979323846);
    const long q = std::lround((deg + 180.0) * 128.0 / 360.0);
    return static_cast<uint8_t>(static_cast<unsigned long>(q) & 127UL);
}
uint8_t Turrets::turret_pitch_pack(float dx, float dy, float dz) {
    const double ground = std::sqrt(static_cast<double>(dx) * dx +
                                    static_cast<double>(dy) * dy);
    const double deg = std::atan2(static_cast<double>(dz), ground) *
                       (180.0 / 3.14159265358979323846);
    long q = std::lround((deg + 80.0) * 127.0 / 160.0);
    if (q < 0) q = 0;
    if (q > 127) q = 127;
    return static_cast<uint8_t>(q);
}

// The whole set, as the wire says it.
std::vector<proto::TurretState> Turrets::turret_state_now() const {
    std::vector<proto::TurretState> list;
    for (const Turret& t : turrets) {
        proto::TurretState s;
        s.id = t.id;
        s.level = static_cast<uint8_t>(t.level);
        s.x = static_cast<int16_t>(t.x);
        s.y = static_cast<int16_t>(t.y);
        s.z = static_cast<uint8_t>(t.z);
        s.locked = t.locked ? 1 : 0;
        s.yaw_pack = t.yaw_pack;
        s.pitch_pack = t.pitch_pack;
        list.push_back(s);
    }
    return list;
}

// The whole set said again: at once when it changed, and whole every
// five seconds whatever happened, so a client that finished loading
// mid-game is never left staring at guns it cannot see. A set that
// is said and unchanged keeps its peace; an empty set that was never
// said owes nothing.
void Turrets::turret_state_send() {
    const std::vector<proto::TurretState> list = turret_state_now();
    if (list.empty() && !turrets_sent_any) return;
    const bool again = w.world_time >= turret_resend_next;
    if (again) turret_resend_next = w.world_time + kTrailResend;
    const bool same =
        (list.empty() && turrets_sent.empty()) ||
        (!list.empty() && turrets_sent_any && list.size() == turrets_sent.size() &&
         std::equal(list.begin(), list.end(), turrets_sent.begin(),
                    [](const proto::TurretState& a, const proto::TurretState& b) {
                        return a.id == b.id && a.level == b.level && a.x == b.x &&
                               a.y == b.y && a.z == b.z && a.locked == b.locked &&
                               a.yaw_pack == b.yaw_pack && a.pitch_pack == b.pitch_pack;
                    }));
    if (same && !again) return;
    turrets_sent = list;
    turrets_sent_any = !list.empty();
    ByteWriter bw;
    proto::write_turrets(bw, list);
    for (auto& o : w.players)
        if (o && o->peer && !o->loading && o->ext_turrets && o->playing()) w.send(*o, bw);
}

// A pillar taken down: whatever blocks of it still stand go with it,
// so no coloured stub of a dead gun is left floating, and the wire
// says the gun is gone by no longer saying it.
void Turrets::turret_erase(size_t i) {
    const Turret t = turrets[i];
    std::vector<Cell> removed;
    for (int j = 0; j < 2; ++j) {
        const int z = t.z - j;
        if (!w.map.solid(t.x, t.y, z)) continue;
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::BlockAction));
        bw.write_u8(kTurretBlockId);
        bw.write_u8(static_cast<uint8_t>(kDestroyBlock));
        bw.write_i32(t.x);
        bw.write_i32(t.y);
        bw.write_i32(z);
        w.broadcast(bw, true);
        w.map.destroy_point(t.x, t.y, z, &removed);
    }
    w.touched(removed, false);
    turrets.erase(turrets.begin() + static_cast<long>(i));
    turret_resend_next = 0.0;
}

// A pillar said at a new level: the same blocks, wearing the new
// tier's colour. A build aired over a standing block repaints it, so
// the blocks need no destroy to say a new colour.
void Turrets::turret_repaint(Turret& t) {
    const uint32_t rgb = kTurretColour[static_cast<size_t>(t.level) - 1];
    w.turret_colour_said(rgb);
    for (int j = 0; j < 2; ++j) {
        const int z = t.z - j;
        if (!w.map.solid(t.x, t.y, z)) continue;
        w.map.set(t.x, t.y, z, 0x7F000000u | rgb);
        w.turret_block_built(t.x, t.y, z);
    }
}

// The walker the gun should be on: the nearest one whose body the
// works can see, the eye first, the chest a half block lower second -
// a crowd in the lane does not hide the one at its front.
bool Turrets::turret_targets(const Turret& t, int& out) const {
    const Vec3 muzzle = turret_muzzle(t);
    const float r2 = turret_cfg.range * turret_cfg.range;
    struct Cand {
        float d2;
        int id;
    };
    std::vector<Cand> candidates;
    for (auto& q : w.players) {
        if (!q || !q->zombie || !q->alive || q->spectator()) continue;
        const float dx = q->body.pos.x - muzzle.x;
        const float dy = q->body.pos.y - muzzle.y;
        const float dz = q->body.pos.z - muzzle.z;
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 > r2) continue;
        candidates.push_back(Cand{d2, q->id});
    }
    std::sort(candidates.begin(), candidates.end(),
              [](const Cand& a, const Cand& b) { return a.d2 < b.d2; });
    for (const Cand& c : candidates) {
        const Player& q = *w.players[static_cast<size_t>(c.id)];
        if (turret_sight(muzzle, q.body.pos) ||
            turret_sight(muzzle, Vec3{q.body.pos.x, q.body.pos.y,
                                      q.body.pos.z + 0.6f})) {
            out = c.id;
            return true;
        }
    }
    return false;
}

// Every gun's own moment: the pillars that were dug out from under
// them go first, then the ones that stand look around on the scan's
// clock, fire on the interval's, and say themselves when they changed.
int Turrets::turret_shot_damage(const Turret& t) const {
    const float base = static_cast<float>(turret_cfg.damage[static_cast<size_t>(t.level) - 1]);
    return static_cast<int>(base * w.difficulty_turret_scale() + 0.5F);
}

void Turrets::turret_tick() {
    for (size_t i = 0; i < turrets.size();) {
        Turret& t = turrets[i];
        if (!w.map.solid(t.x, t.y, t.z) || !w.map.solid(t.x, t.y, t.z - 1)) {
            turret_erase(i);
            continue;
        }
        if (w.world_time >= t.next_scan) {
            t.next_scan = w.world_time + turret_cfg.scan;
            int target = -1;
            const bool found = turret_targets(t, target);
            // A walker takes the aim back from a boss; with none, a gun
            // aimed at a boss stays locked on it.
            if (found) {
                t.boss_aim = false;
                if (!t.locked) {
                    t.locked = true;
                    t.next_fire = w.world_time + 0.1;  // a blink to bring the works round
                }
            } else if (!t.boss_aim) {
                t.locked = false;
            }
            t.aim_id = found ? target : -1;
            if (found) {
                const Player& q = *w.players[static_cast<size_t>(target)];
                const Vec3 muzzle = turret_muzzle(t);
                const float dx = q.body.pos.x - muzzle.x;
                const float dy = q.body.pos.y - muzzle.y;
                const float dz = q.body.pos.z - muzzle.z;
                t.yaw_pack = turret_yaw_pack(dx, dy);
                t.pitch_pack = turret_pitch_pack(dx, dy, dz);
            }
        }
        if (t.aim_id >= 0) {
            Player* q =
                t.aim_id < kSlots ? w.players[static_cast<size_t>(t.aim_id)].get() : nullptr;
            if (q && q->zombie && q->alive && w.world_time >= t.next_fire) {
                t.next_fire =
                    w.world_time + turret_cfg.interval[static_cast<size_t>(t.level) - 1];
                // The kill is the builder's: the gun only spends it,
                // and a builder long gone leaves it to the walker's
                // own fall.
                Player* credit = nullptr;
                if (t.owner >= 0 && t.owner < kSlots) {
                    Player* op = w.players[static_cast<size_t>(t.owner)].get();
                    if (op && op->named && !op->zombie && op->playing()) credit = op;
                }
                const Vec3 muzzle = turret_muzzle(t);
                w.set_hp(*q, q->hp - turret_shot_damage(t), credit, kWeaponKill, &muzzle);
                ByteWriter bw;
                proto::write_turret_shot(bw, t.id);
                for (auto& o : w.players)
                    if (o && o->peer && !o->loading && o->ext_turrets && o->playing())
                        w.send(*o, bw);
            }
        } else if (t.boss_aim && (!w.bosses || w.bosses->empty())) {
            t.boss_aim = false;
            t.locked = false;
        } else if (w.bosses && !w.bosses->empty()) {
            // No walker in range: the ball is a target the works turn
            // to all the same. The scan's clock stands down (it owns the
            // walkers alone), the fire keeps its own cadence, and the
            // shot says itself the same word the walker's does.
            const Vec3 muzzle = turret_muzzle(t);
            bool boss_held = false;
            for (const boss::Boss& b : w.bosses->world.bosses) {
                if (!b.alive) continue;
                const float dx = b.pos.x - muzzle.x;
                const float dy = b.pos.y - muzzle.y;
                const float dz = b.pos.z - muzzle.z;
                const float d2 = dx * dx + dy * dy + dz * dz;
                if (d2 > turret_cfg.range * turret_cfg.range) continue;
                if (w.world_time < t.next_fire) {
                    boss_held = true;
                    break;
                }
                if (!turret_sight(muzzle, b.pos)) continue;
                t.yaw_pack = turret_yaw_pack(dx, dy);
                t.pitch_pack = turret_pitch_pack(dx, dy, dz);
                // Locked on the boss, so the client turns the works to it.
                t.locked = true;
                t.boss_aim = true;
                boss_held = true;
                t.next_fire =
                    w.world_time + turret_cfg.interval[static_cast<size_t>(t.level) - 1];
                // The boss's aggro ledger books the hit to this gun.
                w.bosses->world.hurt(b.id, turret_shot_damage(t), w.world_time, &muzzle,
                                     boss::kTurretTargetBase + static_cast<int>(t.id));
                ByteWriter bw;
                proto::write_turret_shot(bw, t.id);
                for (auto& o : w.players)
                    if (o && o->peer && !o->loading && o->ext_turrets && o->playing())
                        w.send(*o, bw);
                break;
            }
            if (!boss_held && t.boss_aim) {
                t.boss_aim = false;
                t.locked = false;
            }
        }
        ++i;
    }
    turret_state_send();
}

// The builder's word to the server made good: a pillar on the block
// the eye names, two cells of free air above it, the map's own rules
// obeyed, the core's column and the last way in alike. An aim that
// finds a pillar standing raises it instead, when the word named a
// higher level; a lower word does not undo a pillar: the way back is
// the spade, as with any build.
// What a pillar at `level` asks of this builder: the base and the step by
// each gun they already stand for a fresh one, or the fixed raisings
// for one already standing. The store and /turret both ask here, so a
// gun is one price however the word for it arrives. `standing` is the
// index of a pillar already on the aimed cell, or -1 for none.
int Turrets::turret_price_for(const Player& p, int level, int standing) const {
    level = level < 1 ? 1 : (level > kTurretLevels ? kTurretLevels : level);
    int price = 0;
    if (standing >= 0) {
        const Turret& t = turrets[static_cast<size_t>(standing)];
        for (int l = t.level; l < level; ++l)
            price += w.econ->tuning.upgrade[static_cast<size_t>(l - 1)];
        return price;
    }
    int owned = 0;
    for (const Turret& t : turrets)
        if (t.owner == p.id) ++owned;
    price = w.econ->tuning.price_base + w.econ->tuning.price_step * owned;
    for (int l = 1; l < level; ++l)
        price += w.econ->tuning.upgrade[static_cast<size_t>(l - 1)];
    return price;
}

bool Turrets::turret_place(Player& p, int level, std::string& reply) {
    if (!p.alive || !p.playing()) {
        reply = "Spawn in before placing sentries.";
        return false;
    }
    int hx = 0, hy = 0, hz = 0;
    if (!turret_aim_hit(p, hx, hy, hz)) {
        reply = "Aim at a block to place the sentry on it.";
        return false;
    }
    const int standing = turret_at(hx, hy, hz);
    if (standing >= 0) {
        Turret& t = turrets[static_cast<size_t>(standing)];
        if (t.level == level) {
            reply = "That pillar already stands at level " + std::to_string(level) + ".";
            return false;
        }
        if (level < t.level) {
            reply = "A pillar is not undone: dig the blocks out instead.";
            return false;
        }
        // A raising is a fixed price each level passed, whatever the
        // park around it - the word that takes it down refunds part.
        const int price = turret_price_for(p, level, standing);
        if (w.purse(p) < price) {
            reply = "Not enough Zedcreds: " + std::to_string(price) +
                    " asked, " + std::to_string(w.purse(p)) + " in hand.";
            return false;
        }
        w.econ->spend(p.id, price);
        t.spent += price;
        t.level = level;
        turret_repaint(t);
        turret_resend_next = 0.0;
        std::string raised = t.owner == p.id
                                 ? "The pillar is raised to level "
                                 : "Not yours, but raised all the same: ";
        reply = raised + std::to_string(level) + " for " +
                std::to_string(price) + " Zedcreds; " +
                std::to_string(w.purse(p)) + " in hand.";
        return true;
    }
    if (hz < 2 || hz > 62 || w.map.solid(hx, hy, hz - 1) || w.map.solid(hx, hy, hz - 2)) {
        reply = "Not enough room above that block.";
        return false;
    }
    if (w.core_column_cell(hx, hy, hz - 1) || w.core_column_cell(hx, hy, hz - 2)) {
        reply = "The core's column is not for sentries.";
        return false;
    }
    if (w.horde && (!w.horde->can_build(hx, hy, hz - 1) || !w.horde->can_build(hx, hy, hz - 2))) {
        reply = "That place would seal the last way in.";
        return false;
    }
    // A new gun is the base price plus the step by each pillar the
    // builder already stands - a park means the next gun costs -
    // and a level above the base adds its raisings on top. The toll
    // is asked before the blocks stand: a purse too thin leaves the
    // ground as it was, and no half bought pillar stays behind.
    const int price = turret_price_for(p, level, -1);
    if (w.purse(p) < price) {
        reply = "Not enough Zedcreds: " + std::to_string(price) +
                " asked, " + std::to_string(w.purse(p)) + " in hand.";
        return false;
    }
    const uint32_t rgb = kTurretColour[static_cast<size_t>(level) - 1];
    w.turret_colour_said(rgb);
    std::vector<Cell> built;
    if (w.map.build_point(hx, hy, hz - 1, 0x7F000000u | rgb)) {
        built.push_back(Cell{hx, hy, hz - 1});
        w.turret_block_built(hx, hy, hz - 1);
    }
    if (w.map.build_point(hx, hy, hz - 2, 0x7F000000u | rgb)) {
        built.push_back(Cell{hx, hy, hz - 2});
        w.turret_block_built(hx, hy, hz - 2);
    }
    w.touched(built, true);
    if (built.empty()) {
        reply = "Not enough room above that block.";
        return false;
    }
    // Its name: the next of the wire's own, never one in flight.
    uint8_t id = turret_next_id;
    for (;;) {
        bool used = false;
        for (const Turret& t : turrets)
            if (t.id == id) {
                used = true;
                break;
            }
        if (!used) break;
        if (++id == 0) id = 1;
    }
    turret_next_id = id == 255 ? 1 : static_cast<uint8_t>(id + 1);
    Turret t;
    t.id = id;
    t.level = level;
    t.x = hx;
    t.y = hy;
    t.z = hz - 1;
    t.owner = p.id;
    t.spent = price;
    t.next_scan = w.world_time + 0.1;  // a fresh gun looks around at once
    turrets.push_back(t);
    turret_resend_next = 0.0;
    w.econ->spend(p.id, price);
    reply = "Sentry level " + std::to_string(level) + " placed for " +
            std::to_string(price) + " Zedcreds; " +
            std::to_string(w.purse(p)) + " in hand.";
    return true;
}

// A builder's own pillars taken back down: only their own, the rest
// of the team's works are not theirs to unsettle.
// Each one returns a part of what was sunk into it, base and
// raisings alike.
int Turrets::turret_remove_owned(Player& p, int& back) {
    int down = 0;
    back = 0;
    for (size_t i = 0; i < turrets.size();) {
        if (turrets[i].owner != p.id) {
            ++i;
            continue;
        }
        back += turrets[i].spent * w.econ->tuning.refund / 100;
        turret_erase(i);
        ++down;
    }
    if (down > 0)
        w.earn_zc(p, back);
    return down;
}

// The builder's own word for a gun: /turret places one of the level
// the word names, bare /turret the first, and a word that finds a
// pillar standing raises it instead; /turretremove takes the
// builder's own pillars down. /sentry says the same as /turret.
void Turrets::turret_command(Player& p, const std::string& text) {
    const std::string word = lowered(text);
    if (word == "/turretremove" || word == "/sentryremove") {
        int back = 0;
        const int down = turret_remove_owned(p, back);
        w.system_chat(down > 0
                          ? std::to_string(down) + " sentries taken down; " +
                                std::to_string(back) + " Zedcreds back, " +
                                std::to_string(w.purse(p)) + " in hand."
                          : "You have no sentries.", p.id);
        return;
    }
    const std::string rest =
        trimmed(word.size() < 7 ? word : word.substr(7));
    int level = 1;
    if (!rest.empty()) {
        if (rest[0] >= '1' && rest[0] <= '3') {
            level = rest[0] - '0';
        } else {
            w.system_chat("usage: /turret [1-3]", p.id);
            return;
        }
    }
    std::string reply;
    turret_place(p, level, reply);
    w.system_chat(reply, p.id);
}

void Turrets::load_tuning(const Toml& toml) {
    for (const auto& e : toml.section("turrets")) {
        const std::string& key = e.first;
        const double value = e.second.number;
        if (key == "range") {
            turret_cfg.range = std::max(1.0f, static_cast<float>(value));
        } else if (key == "scan_interval") {
            turret_cfg.scan = std::max(0.05, value);
        } else if (key == "place_range") {
            turret_cfg.place_range = std::min(16.0f, std::max(1.0f, static_cast<float>(value)));
        } else if (key == "damage" || key == "interval") {
            const std::vector<double>& ns = e.second.numbers;
            for (size_t i = 0; i < ns.size() && i < kTurretLevels; ++i) {
                if (key == "damage") {
                    if (ns[i] >= 0) turret_cfg.damage[i] = static_cast<int>(ns[i]);
                } else {
                    turret_cfg.interval[i] = std::max(0.05, ns[i]);
                }
            }
        }
    }
    w.log("towerdefense.toml: turrets range %.0f, scan %.2f, place %.0f, "
          "damage %d/%d/%d, interval %.2f/%.2f/%.2f",
          static_cast<double>(turret_cfg.range), turret_cfg.scan,
          static_cast<double>(turret_cfg.place_range),
          turret_cfg.damage[0], turret_cfg.damage[1], turret_cfg.damage[2],
          turret_cfg.interval[0], turret_cfg.interval[1], turret_cfg.interval[2]);
}

}  // namespace feature
}  // namespace host
