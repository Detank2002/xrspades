#pragma once
// The objective of a mode: the core the waves walk to. It owns the core's
// column on the map, the zone around it held off the players' bricks and
// spades, where the clients are told it stands, and /core, which moves it.
// The core's health and its fall stay with the horde (Horde.h).
#include <string>

#include "Feature.h"
#include "ServerWorld.h"

namespace host {
namespace feature {

class ObjectiveZone : public Feature {
public:
    explicit ObjectiveZone(World& w) : w(w) {}

    const char* name() const override { return "core"; }
    // /core x y [z] moves the core.
    bool on_chat(Host&, int player, const std::string& text) override;
    // The core's periodic word to the clients.
    void on_tick(Host&) override { core_state_send(); }

    // The core's column, built at the start: the cells out of the ground it
    // stands on, and the ground cell it stands over, which all belong to it.
    int core_top_z = 0, core_ground_z = 0, core_height = 3;
    bool core_column_cell(int x, int y, int z) const;
    // The marker's own ground: a sphere of kCoreZoneRadius voxels
    // around the column, held off the players' bricks and spades
    // both - no tower walls the marker in, no trench buries the
    // stairs the waves walk to it, and no pit undermines the
    // floor it stands on. The horde keeps the older word: its
    // strokes and its acid hold off the column alone.
    static constexpr int kCoreZoneRadius = 5;
    bool core_zone_cell(int x, int y, int z) const;

    void build_core_column(int foot_z = -1);
    void erase_core_column();
    void air_core_column();

    // Where the client draws the core (StateData): the flag, the tent, and
    // the buried rest.
    Vec3 core_intel_pos() const;
    Vec3 core_base_pos() const;
    Vec3 under_core() const;

    void core_state_send();
    void core_command(Player& p, const std::string& text);

    double core_alarm_at = 0.0;   // "under attack": one line every few seconds
    // The core as the wire last said it, and when its word is owed whole
    // again: the flag the clients draw as the core moves with it (/core),
    // and the smoke's fifth word is the only packet that can say a move
    // without telling of a game of capture nobody played.
    int core_sent_x = -1, core_sent_y = -1, core_sent_z = -1;
    double core_resend_next = 0.0;

private:
    World& w;
};

}  // namespace feature
}  // namespace host
