#pragma once
// The boss ball as a feature of the training server: the agglomerate of
// zombie parts the tower defense rolls in on its tranches of ten (and
// /boss stands by hand). Boss.h holds the brain; this is its host - the
// hands the brain asks for (the acid bolt, the boomer head, the crush,
// the breaker's stroke, the tells' smoke), the guns' rays read against
// its hide, and the wire's own economy of it.
//
// The turrets, the waves and the grenades reach the ball through the
// World's pointer to this feature; a mode without it has no ball.
#include <string>
#include <vector>

#include "Boss.h"
#include "Feature.h"
#include "Grenade.h"
#include "ServerWorld.h"

namespace host {
namespace feature {

class Bosses : public Feature, public boss::Host, public boss::Nav {
public:
    explicit Bosses(World& w) : w(w) {}

    const char* name() const override { return "bosses"; }
    // A fresh world holds no ball.
    void on_start(feature::Host&) override;
    // /boss, /bossclear, /bossremove.
    bool on_chat(feature::Host&, int player, const std::string& text) override;
    // The ball's own beat, after the horde's and the guns': the way it
    // asks for is the way the wave just walked off.
    void on_tick(feature::Host&) override;

    // The whole of it said to one client that claimed the smoke, held
    // for it while it still loads.
    void send_full_to(Player& p);
    // The living balls as spheres, for a grenade's or rocket's flight.
    std::vector<nade::Ball> balls() const;
    // A grenade's or rocket's burst at pos: each ball pays its share,
    // and the thrower is told the number.
    void blast(const Vec3& pos, float scale, float reach_scale, Player* owner);
    // The fury's own head bursting at its landing.
    void head_burst(const Vec3& pos);
    // The balls of a tranche, stood at the fronts' doors.
    void spawn_tranche(int count);
    // From the twentieth wave, every tenth stands the balls alone: one
    // at 20, two at 30, one more a tranche.
    static int ball_wave_count(int wave) {
        if (wave < 20 || wave % 10 != 0) return 0;
        return wave / 10 - 1;
    }
    int standing() const { return static_cast<int>(world.bosses.size()); }
    // Every boss taken down at once (/clearwave), the empty list owed
    // to the wire.
    void clear_all() {
        world.clear();
        full_next = 0.0;
    }
    // The boss chews the sentry pillars within radius of at.
    void turret_bite(const Vec3& at, float radius);
    bool empty() const { return world.empty(); }

    boss::BossWorld world;

    // --- boss::Host / boss::Nav ---------------------------------------------
    bool next_step(int x, int y, int z, int& tx, int& ty, int& tz) override;
    void boss_spit(const Vec3& from, const Vec3& aim) override;
    void boss_head(const Vec3& from, const Vec3& aim) override;
    bool boss_crush(const Vec3& at, float radius) override;
    void boss_dig(int x, int y, int z_from, int z_to) override;
    void boss_smoke(proto::SmokeStyle style, const Vec3& at, std::uint8_t radius,
                    std::uint8_t red, std::uint8_t green, std::uint8_t blue,
                    std::uint8_t opacity, std::uint16_t stay, std::uint8_t fade) override;

private:
    // The ids no player slot holds, by which the client draws the ball's
    // own acid bolt and the fury's thrown head.
    static constexpr uint8_t kBoltThrower = 254;
    static constexpr uint8_t kHeadThrower = 255;

    void full_send();
    uint8_t dig_id() const;
    bool arc(Vec3& from, const Vec3& aim, Vec3& at_pos, Vec3& vel, float& rode);
    void shots();
    void send_smoke_claimers(const ByteWriter& bw);

    World& w;
    bool sent_any = false;
    double full_next = 0.0;
    double move_next = 0.0;
};

}  // namespace feature
}  // namespace host
