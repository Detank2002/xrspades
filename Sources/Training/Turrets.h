#pragma once
// --- the sentry guns ---------------------------------------------------
// A pillar of two real blocks, placed on a block a builder looks at
// and aimed by the server: the blocks are the game's own map, walked
// on, shot at, torn down like any wall, and what stands on them is the
// server's own play upon them. To a client that has not learned the
// word for it the gun is its blocks: a coloured pillar that hurts,
// and that is a playable game all by itself. To a client that claimed
// the smoke's third version the works are drawn over the blocks: the
// list of guns and the aim the server holds said to it at once (sub
// 3), and every shot the moment its damage lands (sub 4).
//
// The guns are bought with the Economy's purses, so the mode that adds
// Turrets adds an Economy too.
#include <string>
#include <vector>

#include "Feature.h"
#include "Tuning.h"
#include "ServerWorld.h"

namespace host {
namespace feature {

class Turrets : public Feature {
public:
    explicit Turrets(World& w) : w(w) {}

    const char* name() const override { return "turrets"; }
    // The [turrets] section of towerdefense.toml, and the summary line.
    void load_tuning(const Toml& toml);
    // /turret [1-3], /turretremove, and the same as /sentry.
    bool on_chat(Host&, int player, const std::string& text) override;
    // The guns' own beat: scan, fire, and say the set when it changed.
    void on_tick(Host&) override { turret_tick(); }

    // The sentry guns: the ones standing, the host's own tuning read for
    // them, the next of the wire's names, and the wire's memory of what it
    // last said - a set that changed is the only one worth saying, the
    // trail's own economy, and a client that finishes loading mid-game is
    // owed it by the same five-second refresh.
    std::vector<Turret> turrets;
    TurretTuning turret_cfg;
    uint8_t turret_next_id = 1;
    double turret_resend_next = 0.0;
    std::vector<proto::TurretState> turrets_sent;
    bool turrets_sent_any = false;

    Vec3 turret_muzzle(const Turret& t) const;
    bool turret_aim_hit(const Player& p, int& hx, int& hy, int& hz) const;
    int turret_at(int x, int y, int z) const;
    bool turret_sight(const Vec3& from, const Vec3& to) const;
    static uint8_t turret_yaw_pack(float dx, float dy);
    static uint8_t turret_pitch_pack(float dx, float dy, float dz);
    std::vector<proto::TurretState> turret_state_now() const;
    void turret_state_send();
    void turret_erase(size_t i);
    void turret_repaint(Turret& t);
    bool turret_targets(const Turret& t, int& out) const;
    // One shot's damage: the level's tuning scaled by the difficulty.
    int turret_shot_damage(const Turret& t) const;
    void turret_tick();
    int turret_price_for(const Player& p, int level, int standing) const;
    // True when a pillar was placed or raised (the reply says it either way).
    bool turret_place(Player& p, int level, std::string& reply);
    int turret_remove_owned(Player& p, int& back);
    void turret_command(Player& p, const std::string& text);

private:
    World& w;
};

}  // namespace feature
}  // namespace host
