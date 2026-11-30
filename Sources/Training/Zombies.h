#pragma once
// The walkers of the horde: how a zombie is made and dressed, how it
// walks (the pack's single file, the dig, the vault, the hop, the
// teleport of the pinned), how it bites, and the manners of the six
// brutes - the spitter and its acid, the tank's hide, the healer's mend,
// the leaper's arcs, the boomer's wick and burst, the breaker's siege.
// /brute stands one by hand for a test.
//
// A walker is a Player with its zombie fields set (they stay on Player:
// the horde, the waves and the clients' words all read them). The
// server asks the feature at the places a body is stepped (steer,
// before and after the physics) and when a body is hurt or falls.
#include <string>
#include <vector>

#include "Feature.h"
#include "Tuning.h"
#include "ServerWorld.h"

namespace host {
namespace feature {

class Zombies : public Feature {
public:
    explicit Zombies(World& w) : w(w) {}

    const char* name() const override { return "zombies"; }
    // The [specials] section of towerdefense.toml: the brutes' table (the
    // World's), the walkers' own tunings and the boomer rounds, and the two
    // summary lines.
    void load_tuning(const Toml& toml);
    // /brute <kind>.
    bool on_chat(Host&, int player, const std::string& text) override;
    // A walker's input, set before the world steps it, and the walk and
    // the swing the horde tells the clients for it.
    void on_steer(Host&, Player& p) override;
    // A body's own hand before the physics: a person's place is
    // remembered (for the spitter's lag), a leaper in flight is steered.
    void on_before_step(Host&, Player& p) override;
    // Teeth, the spitter's breath and the boomer's wick, after the step.
    void on_after_step(Host&, Player& p) override;
    // The acid's melts and burn, and the healer's work, at the end of a
    // tick of the world.
    void on_settle(Host&) override;

    // A walker down: the ledger, the bounty, the pack closing its line.
    void fallen(Player& p, Player* by);
    // The tank's hide: the hurt a value would leave it, rounded down.
    int tank_hide(Player& p, int value);

    // The melts owed: every cell an acid pool holds, booked to come down
    // when its clock runs out. A fresh world tears the whole host down,
    // so the queue never outlives the map it was booked against.
    struct AcidMelt {
        int x, y, z;
        double at;
    };
    std::vector<AcidMelt> melts;
    // The paint the floor of the world wears, booked to come off: a
    // bedrock cell is painted like any other, but it is never taken,
    // for the floor is not rebuilt - the paint is owed its own colour
    // back when the clock runs out. A fresh world tears the whole host
    // down with the melts, so neither queue outlives its map.
    struct AcidRestore {
        int x, y, z;
        double at;
        uint32_t colour;
    };
    std::vector<AcidRestore> restores;
    // The clock of the pool's burn: the beat the acid next works on
    // whoever stands their ground inside the paint.
    double acid_beat_at = 0.0;
    // The pair of vapour beds the next landing wears, walked round the
    // band each time a spit breaks open.
    uint8_t acid_smoke_next = 0;
    // The healer's own clocks and words: the beat its mend and its beds
    // ride, the beds walked a body a beat, the reach it reads the hurt
    // in; and the breaker's own pace of stroke, apart from the grunt
    // spade its errands ride; and the band around the core, in blocks,
    // the breaker sieges in - its line begins only inside it.
    double heal_beat_at = 0.0;
    uint8_t heal_bed_next = 0;
    float healer_reach = 20.0f;
    double breaker_stroke = 1.5;
    double breaker_dig_range = 50.0;
    // Every leaper is born a hunter of the living; the share in a
    // hundred may soften it back for a gentler chase.
    int leaper_hunt_chance = 100;
    // The hunter's own arc: how long between leaps, how long the
    // coil holds its pounce - the ceiling of a wait held inside a
    // second, that the person earns their beat to read the squat
    // - how distant a perch it aims from the person when the
    // chase reads the ring around them, and how distant the person
    // stands before the two flights begin at all: the chase walks
    // the map until then. The lift is the rise a flight owes the
    // sky, and the rise a perch must stand above the person's own
    // ground.
    double leap_every = 8.0;
    double leap_hold = 1.0;
    int leap_perch = 30;
    int leap_country = 50;
    static constexpr float kLeapLift = 0.25f;
    static constexpr int kPerchRise = 4;
    // The boomer's rounds: the first wave of them, how often they come,
    // and the share of the ramp's dead one stands; then the wick and
    // its reach of the trigger, the last stretch of the wick that
    // blinks plain red, and what the burst takes from the core when
    // it reaches it. The burst itself is the grenade's own, drawn
    // whole from nade::blast_damage: the same box of reach, the same
    // fall with distance, the same wall between the blast and the
    // body.
    double boomer_fuse = 8.0;
    double boomer_arm = 10.0;
    double boomer_red_lead = 5.0;
    int boomer_core_hurt = 30;
    // The colours of its flare: the dark orange it walks under, and
    // the plain red its final stretch blinks.
    static constexpr uint32_t kBoomOrange = 0xE06000;
    static constexpr uint32_t kBoomRed = 0xFF2020;
    // The dim mate of each: the blink flips a shade and its mate,
    // orange on orange while the wick runs and red on red once its
    // last stretch begins, that the colour says the phase and the
    // blink says the beat.
    static constexpr uint32_t kBoomOrangeDim = 0x7A3000;
    static constexpr uint32_t kBoomRedDim = 0x8F1010;
    // The ESP Mark flag that says the head itself: MarkFlagPulseHead
    // on a client that knows it, the 1 << 2 bit of the mark word, the
    // marked head growing and returning at the beat the mark keeps.
    // The wire word this rides answers the client enum, not its own
    // count: a 2 here lit the name, the head never heard it.
    static constexpr uint8_t kMarkHeadPulse = 4;
    // A wick pressed against a wall lights after this long a stand.
    static constexpr double kBoomStuck = 1.0;
    // Where the people were, a ring per slot: a sample every kPastBeat,
    // held kPastKeep seconds. The lag of a spit reads a place a body
    // stood this long back, and only the still are caught where they
    // stood.
    static constexpr double kPastBeat = 0.1;
    static constexpr double kPastKeep = 2.0;
    static constexpr int kPastN = 20;
    struct PastPlace {
        double t[kPastN] = {};
        float x[kPastN] = {}, y[kPastN] = {}, z[kPastN] = {};
        int head = 0, n = 0;
    };
    PastPlace past[kSlots];
    // The spit's tuning.
    SpitterTuning spitter;

    void add_zombie(const horde::SpawnAt& at, int special = -1, bool off_ledger = false);
    void dress_zombie(Player& z);
    void free_dead_zombies();
    void acid_colour_said();
    void acid_block_painted(int x, int y, int z);
    void acid_block_repainted(int x, int y, int z, uint32_t colour);
    void brute_command(Player& p, const std::string& text);
    void show_swing(Player& p, double span);
    static bool trodden_beside(const Player& a, int slot, float x, float y);
    static int ahead_print(const Player& a, float x, float y);
    bool dig_lead(Player& p, bool leg_led);
    void teleport_pinned(Player& p);
    void vault_crossing(Player& p, int fz, int tz, float gap);
    void hand_pack_over(Player& p);
    void face_ahead(Player& p, int cx, int cy, int fz, int& fx, int& fy, bool& foot, bool& head, bool& sky);
    void hop_step(Player& p, int cx, int cy, int fz);
    void hunt_tick(Player& p, int cx, int cy, int fz);
    double coil_hold();
    void leap_start(Player& p, const Vec3& to, const double due, const int stage);
    void leap_fly(Player& p);
    void leap_tick(Player& p, int cx, int cy, int fz);
    void boomer_tick(Player& p);
    void boom_blast(Player& p);
    void breaker_tick(Player& p, int cx, int cy, int fz);
    bool follow_the_near(Player& p);
    void steer_zombie(Player& p);
    bool zombie_at_core(int cx, int cy, int fz) const;
    void zombie_bite(Player& p);
    void remember_place(Player& p);
    Vec3 was_at(int id, double ago) const;
    void spitter_tick(Player& p);
    static uint32_t brute_flare(int brute);
    void acid_explode(const Grenade& g);
    void acid_melt_tick();
    void acid_pool_tick();
    void healer_tick();

private:
    World& w;
};

}  // namespace feature
}  // namespace host
