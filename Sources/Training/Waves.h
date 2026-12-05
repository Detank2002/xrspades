#pragma once
// The waves: the horde's host. Each tick it steps the horde, names the
// hunters' focus, tells the players of a phase change (the wave coming, the
// wave cleared and its bonus, victory, defeat), raises the walkers the horde
// says are due, gives back the dead ones' slots, and shows the ways in the
// walkers will take - the pings at the spawn sites and the trails, as
// vapour or as paths. /clearwave puts a standing wave down.
//
// The walkers themselves (their making, their walk, the specials' manners)
// stay with the server for now, reached through World.
#include <string>
#include <vector>

#include "Feature.h"
#include "ServerWorld.h"

namespace host {
namespace feature {

class Waves : public Feature {
public:
    explicit Waves(World& w) : w(w) {}

    const char* name() const override { return "waves"; }
    // /clearwave.
    bool on_chat(Host&, int player, const std::string& text) override;
    // The wave's announcements, its spawns, and its dead slots given back.
    void on_step(Host&) override { horde_tick(); }

    // The phase and the wave the players were last told of.
    horde::Phase horde_told = horde::Phase::Prep;
    // Whether a defender has stood in the field yet: the first wave's
    // countdown holds until one has.
    bool people_seen_ = false;
    int horde_wave_told = 0;
    // The packs: one per spawn point, a single path each - the last joined
    // zombie of a point is the one the next of its pack follows.
    int pack_tail[horde::Config::kSpawnSites] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
    // When each spawn point's ping next goes out, while that point still
    // streams its wave: one marker every few seconds survives a client's
    // map load, which a single early ping never did.
    double corner_ping_next[horde::Config::kSpawnSites] = {};
    // When the way in's vapour is next laid again: the trail is said in
    // beds of ground vapour, one a blink, and the world is built on
    // while the dead walk it - so the reading is traced over and over
    // and the vapour never says a way in the walk has stopped walking.
    double route_smoke_next = 0.0;
    // The ways in, said as paths: the turns each front's way was last
    // told as, so a reading that changed is the only one sent again -
    // the lines are cheap enough to repeat, but not worth saying a dozen
    // times a second. A front that walks out of the reading is the one
    // owed a clear. Nothing sent yet anywhere: nothing is owed at all.
    std::vector<proto::PathPoint> trail_sent[horde::Config::kSpawnSites];
    bool trail_sent_any[horde::Config::kSpawnSites] = {};
    // When every path is said again whole, whatever happened to them.
    double trail_resend_next = 0.0;
    // The specials the wave rides: one takes the tread of the grunt it
    // stands for, at the place the tread names, until the queue is
    // spent - the dead of a wave walk in single file, and the tread
    // holds a walker either way, whatever its skin.
    std::vector<int> special_due;

    struct FrontRead {
        int corner;                            // the site this way comes in from: its colour
        std::vector<horde::RouteCell> cells;    // the way itself, from the walking end to the doorstep
    };

    void ping_wave_spawn(const horde::SpawnAt& s);
    bool route_reading(std::vector<FrontRead>& fronts);
    void smoke_route(const std::vector<FrontRead>& fronts);
    void compress_waypoints(const std::vector<horde::RouteCell>& cells,
                            std::vector<proto::PathPoint>& out) const;
    void trail_route(const std::vector<FrontRead>& fronts);
    void clear_trails();
    void clear_wave();
    void difficulty_command(int player, const std::string& text);
    void plan_specials();
    bool boomer_wave(int wave) const;
    void horde_tick();

private:
    World& w;
};

}  // namespace feature
}  // namespace host
