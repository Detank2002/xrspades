#include "ObjectiveZone.h"

namespace host {

bool World::core_column_cell(int x, int y, int z) const {
    return zone && zone->core_column_cell(x, y, z);
}
bool World::core_zone_cell(int x, int y, int z) const {
    return zone && zone->core_zone_cell(x, y, z);
}

namespace feature {

bool ObjectiveZone::on_chat(Host&, int player, const std::string& text) {
    if (text.rfind("/core", 0) != 0) return false;
    core_command(*w.players[static_cast<size_t>(player)], text);
    return true;
}

bool ObjectiveZone::core_column_cell(int x, int y, int z) const {
    if (x != w.horde_cfg.core_x || y != w.horde_cfg.core_y) return false;
    return z >= core_top_z && z <= core_ground_z - 1;
}

bool ObjectiveZone::core_zone_cell(int x, int y, int z) const {
    const int dx = x - w.horde_cfg.core_x;
    const int dy = y - w.horde_cfg.core_y;
    int dz = 0;
    if (z < core_top_z) dz = core_top_z - z;
    if (z > core_ground_z - 1) dz = z - (core_ground_z - 1);
    return dx * dx + dy * dy + dz * dz <=
           kCoreZoneRadius * kCoreZoneRadius;
}

// The core stands out of the ground in the colour of its team, a
// column three blocks tall read off the real ground at its cell:
// everything a client needs to see where to defend. The intel drawn
// on top of it, and the blue tent the client draws for the base at
// the core's own cell, both come from StateData, and the dig and
// blast vetoes keep the column standing.
//
// Where the foot is named, the column stands on the layer beneath it
// instead and two blocks tall: the map's own z at the map's own cell
// (a room inside the hill, whose floor no get_z can read - it names
// the first solid from above, the hill itself), or the third number
// of a /core word. The layer the word names is the core's own foot
// block, the bottom of its column; the rock below is its ground.
void ObjectiveZone::build_core_column(int foot_z) {
    const int x = w.horde_cfg.core_x, y = w.horde_cfg.core_y;
    int ground = 0;
    if (foot_z >= 1 && foot_z <= 62) {
        ground = foot_z + 1;
    } else if (x == w.map_core_x && y == w.map_core_y && w.map_core_z >= 1 && w.map_core_z <= 62) {
        ground = w.map_core_z + 1;
    }
    core_height = ground ? 2 : 3;
    core_ground_z = ground ? ground : w.map.get_z(x, y);
    for (int k = 1; k <= core_height; ++k)
        w.map.set(x, y, core_ground_z - k, 0x7F3080FFu);
    core_top_z = core_ground_z - core_height;
    w.horde_cfg.core_top_z = core_top_z;
}

// The column of the old column: whatever of it stands is taken down and
// the wire told, so a core that moved mid game leaves no stub behind.
// The where of a fresh one is named by the caller; this only erases.
void ObjectiveZone::erase_core_column() {
    const int x = w.horde_cfg.core_x, y = w.horde_cfg.core_y;
    std::vector<Cell> removed;
    auto unstand = [&](int bx, int by, int bz) {
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::BlockAction));
        bw.write_u8(kTurretBlockId);
        bw.write_u8(static_cast<uint8_t>(kDestroyBlock));
        bw.write_i32(bx);
        bw.write_i32(by);
        bw.write_i32(bz);
        w.broadcast(bw, true);
        w.map.clear(bx, by, bz);
        removed.push_back(Cell{bx, by, bz});
    };
    for (int k = 1; k <= core_height; ++k) {
        const int z = core_ground_z - k;
        if (w.map.solid(x, y, z)) unstand(x, y, z);
    }
    w.touched(removed, false);
}

// The same, said on the wire: the blocks the column is, worn in the
// core's colour, the works placed as the guns are placed - in front of
// the eyes a SetColor, so the colour is said before the blocks that
// wear it, and a client still loading keeps both.
void ObjectiveZone::air_core_column() {
    w.turret_colour_said(0x3080FFu);
    std::vector<Cell> built;
    const int x = w.horde_cfg.core_x, y = w.horde_cfg.core_y;
    for (int k = 1; k <= core_height; ++k) {
        const int z = core_ground_z - k;
        if (!w.map.solid(x, y, z)) continue;
        w.turret_block_built(x, y, z);
        built.push_back(Cell{x, y, z});
    }
    w.touched(built, true);
}

// The intel the client draws for team 0's flag, which is the core.
Vec3 ObjectiveZone::core_intel_pos() const {
    // The plane the column was built to the top of, read off the
    // built thing and not off the ground: get_z would survey the
    // hill above the room a core stands in and plant the flag on the
    // roof.
    return Vec3{static_cast<float>(w.horde_cfg.core_x) + 0.5f,
                static_cast<float>(w.horde_cfg.core_y) + 0.5f,
                static_cast<float>(core_top_z)};
}
// The blue tent the client draws for team 0's base: the checkpoint
// model its own scene stands at the base's cell, one plane beneath
// the column's top - the bottom block of the core, whose feet share
// the ground it stands on. The zombies' side keeps its buried
// nothing: only the dress of the defence is drawn.
Vec3 ObjectiveZone::core_base_pos() const {
    return Vec3{static_cast<float>(w.horde_cfg.core_x) + 0.5f,
                static_cast<float>(w.horde_cfg.core_y) + 0.5f,
                static_cast<float>(core_top_z + 1)};
}
Vec3 ObjectiveZone::under_core() const {
    // Inside the bedrock the core stands on, where nothing sees it: the
    // rest of the mode's list, which a client would draw at its zero.
    return Vec3{static_cast<float>(w.horde_cfg.core_x) + 0.5f,
                static_cast<float>(w.horde_cfg.core_y) + 0.5f, 62.9f};
}

// The core's own word, the smoke's fifth: the cell the core's column
// stands on and the plane of its top, so the flag a client draws from
// its StateData and the flag a client hears about mid game are the
// same flag. Said at once when the core moved and whole again every
// five seconds, the guns' own economy - a client that finishes
// loading mid game is owed it too.
void ObjectiveZone::core_state_send() {
    if (!w.horde) return;
    const int x = w.horde_cfg.core_x, y = w.horde_cfg.core_y;
    const int z = core_top_z;
    const bool again = w.world_time >= core_resend_next;
    if (again) core_resend_next = w.world_time + kTrailResend;
    if (!again && x == core_sent_x && y == core_sent_y && z == core_sent_z) return;
    core_sent_x = x;
    core_sent_y = y;
    core_sent_z = z;
    ByteWriter bw;
    proto::write_core(bw, static_cast<uint16_t>(x), static_cast<uint16_t>(y),
                      static_cast<uint8_t>(z));
    for (auto& o : w.players)
        if (o && o->peer && !o->loading && o->ext_turrets && o->playing()) w.send(*o, bw);
}

// The core's own word: /core x y stands it at a new cell, however the
// game runs - the old column goes, the fresh one is read off the ground
// there the same way the first was, and everything that follows the
// core follows at once: the zombies' field walks to it at its own next
// reading (the same debounce an edit of the map has), the flag the
// clients draw moves on the wire's fifth word, and the dig and blast
// vetoes keep whatever the column is now. A third number names the
// layer the core's foot block stands in - 61, say, on the bedrock of
// a cave - and with it the column stands two blocks tall, the same
// reading the map's own z has; without it, the walk to land speaks.
void ObjectiveZone::core_command(Player& p, const std::string& text) {
    if (!w.horde) {
        w.system_chat("The core only stands in a tower defense world.", p.id);
        return;
    }
    std::vector<double> ns;
    const std::string cut = trimmed(lowered(text).substr(5));
    size_t from = 0;
    for (;;) {
        const size_t sp = cut.find(' ', from);
        const std::string one = sp == std::string::npos
                                    ? cut.substr(from)
                                    : cut.substr(from, sp - from);
        if (!one.empty()) ns.push_back(std::strtod(one.c_str(), nullptr));
        if (sp == std::string::npos) break;
        from = sp + 1;
    }
    const bool bad = ns.size() < 2 || std::isnan(ns[0]) || std::isnan(ns[1]);
    if (bad) {
        w.system_chat("usage: /core x y [z] (the cell; z, the layer its foot stands in)",
                      p.id);
        return;
    }
    int x = static_cast<int>(ns[0]), y = static_cast<int>(ns[1]);
    int foot_z = 0;
    if (ns.size() >= 3 && ns[2] >= 1.0 && ns[2] <= 62.0)
        foot_z = static_cast<int>(ns[2]);
    if (foot_z) {
        // A named layer is trusted where it stands; the walk to land
        // reads the surface, and the foot of a core in a room is not
        // sitting on it.
        x = std::min(std::max(x, 2), 509);
        y = std::min(std::max(y, 2), 509);
    } else {
        w.nearest_land(x, y);
    }
    if (x == w.horde_cfg.core_x && y == w.horde_cfg.core_y) {
        w.system_chat("The core already stands at " + std::to_string(x) + ", " +
                          std::to_string(y) + ".", p.id);
        return;
    }
    erase_core_column();
    w.horde_cfg.core_x = x;
    w.horde_cfg.core_y = y;
    build_core_column(foot_z);
    air_core_column();
    w.horde->move_core(x, y, core_top_z);
    core_resend_next = 0.0;
    core_state_send();
    w.system_chat("The core stands at " + std::to_string(x) + ", " +
                  std::to_string(y) + ".");
    w.log("the core moved to %d, %d by %s's word", x, y, p.name.c_str());
}

}  // namespace feature
}  // namespace host
