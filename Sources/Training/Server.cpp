#include "Server.h"
#include "ServerWorld.h"

#include "Economy.h"
#include "Grenade.h"
#include "Horde.h"
#include "MapGen.h"
#include "ObjectiveZone.h"
#include "Physics.h"
#include "Protocol.h"
#include "ScoreBook.h"
#include "Shop.h"
#include "SolidMap.h"
#include "StoreCatalog.h"
#include "TrainingCourse.h"
#include "TrainingModes.h"
#include "Turrets.h"
#include "Waves.h"
#include "Zombies.h"
#include "Vec3.h"
#include "VoxelMap.h"
#include "WeaponTiers.h"

#include <enet/enet.h>
#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <iterator>
#include <memory>
#include <mutex>
#include <random>
#include <thread>
#include <utility>
#include <vector>

#if defined(__linux__)
#include <sched.h>
#include <time.h>
#endif

namespace host {


namespace {
// Optional timing of the server thread (HostConfig::timing): off, it costs
// one branch. Every 10 s of wall time one line says, per piece, how many
// times it ran, its average and its worst, in milliseconds.
struct TimeStat {
    long n = 0;
    double total = 0, mx = 0;
    void add(double ms) {
        ++n;
        total += ms;
        if (ms > mx) mx = ms;
    }
};
long g_packets_made = 0, g_bytes_made = 0;   // by make_packet, server thread
double ms_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(
               std::chrono::steady_clock::now() - t0).count();
}
double thread_cpu_ms() {
#if defined(__linux__)
    timespec ts;
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) == 0)
        return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
#endif
    return 0.0;
}
}  // namespace

// The server: the World its features share (ServerWorld.h), and the rest.
struct Server::Impl final : public World {
    void say(const std::string& text, int player) override { system_chat(text, player); }
    void note(const std::string& text) override { log("%s", text.c_str()); }

    // Timing: one pass of pump, the enet read, the world ticks (and the
    // horde's, the turrets' within), the send of the positions, the
    // flush, and how late the loop's wake-ups came.
    struct Timing {
        TimeStat pass, read, tick, horde, turret, update, flush, late;
        long ticks = 0;
        long max_ticks_in_pass = 0;
        double cpu0 = 0;
        std::chrono::steady_clock::time_point wall0 = std::chrono::steady_clock::now();
    } tm;
    ENetHost* host = nullptr;
    bool enet_up = false;
    // When the next world update is due: a deadline, not "a period since the
    // last", so a 60Hz update on a 120Hz loop goes out every second pass.
    double next_network = 0;
    // The map as sent to joiners, and the revision it was taken at. map_rev
    // counts edits. Re-encoding the map takes a tenth of a second or more, so
    // it is done on a worker from a snapshot, never on this thread.
    std::shared_ptr<const std::vector<uint8_t>> map_cache;
    uint64_t map_rev = 1, cache_rev = 0;
    std::unique_ptr<VoxelMap> snapshot;
    std::thread map_job;
    std::atomic<bool> job_done{false};
    bool job_running = false;
    uint64_t job_rev = 0;
    std::shared_ptr<const std::vector<uint8_t>> job_result;
    // The dead side wears a darker green, a shade off the grass they
    // walk on, that what moves on the field stays easy to tell apart.
    const uint32_t team_color[2] = {0x0000C4, 0x1B5E20};

    // Aim: the run as the server keeps it; published to cfg.aim every tick.
    training::AimStatus aim;
    double phase_until = 0;
    int shots_base = 0;          // the person's rounds fired when the run began
    double next_tutorial_check = 0;
    const uint32_t fog = 0x80E8FF;

    void log(const char* fmt, ...) override {
        if (!cfg.log) return;
        char buf[512];
        va_list ap;
        va_start(ap, fmt);
        std::vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        cfg.log(buf);
    }

    // --- sending ----------------------------------------------------------
    void send(Player& p, const ByteWriter& bw, bool reliable = true) override {
        if (!p.peer) return;
        ENetPacket* pkt = make_packet(bw, reliable);
        if (enet_peer_send(p.peer, 0, pkt) < 0) enet_packet_destroy(pkt);
    }
    static ENetPacket* make_packet(const ByteWriter& bw, bool reliable) {
        ++g_packets_made;
        g_bytes_made += static_cast<long>(bw.data.size());
        return enet_packet_create(bw.data.data(), bw.data.size(),
                                  reliable ? ENET_PACKET_FLAG_RELIABLE
                                           : (ENET_PACKET_FLAG_UNSEQUENCED |
                                              ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT));
    }
    // pyspades broadcast_contained: everybody with an id, except `sender`, on
    // `team` if given. A player still loading the map gets it after the map if
    // `save`, and never otherwise. One packet for everybody: ENet counts its
    // references, so a relay is not a copy per recipient.
    void broadcast(const ByteWriter& bw, bool save, int sender = -1, int team = -2,
                   bool reliable = true) override {
        ENetPacket* pkt = nullptr;
        for (auto& pp : players) {
            if (!pp || pp->id == sender) continue;
            if (team != -2 && pp->team != team) continue;
            if (pp->loading) {
                if (save) pp->saved.push_back(bw.data);
            } else if (pp->peer) {
                if (!pkt) pkt = make_packet(bw, reliable);
                enet_peer_send(pp->peer, 0, pkt);
            }
        }
        if (pkt && pkt->referenceCount == 0) enet_packet_destroy(pkt);
    }
    void system_chat(const std::string& text, int to = -1) override {
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::ChatMessage));
        bw.write_u8(255);
        bw.write_u8(static_cast<uint8_t>(proto::ChatType::System));
        bw.write_cstring(text);
        if (to >= 0 && players[to]) send(*players[to], bw);
        else broadcast(bw, false);
    }

    // --- the map ----------------------------------------------------------
    // The map of the tower defense: the .vxl the settings name, the one
    // the game itself carries, or the built course. The settings .txt a
    // map calls its own is read beside whichever of the two it was;
    // the maps of the mode ship their parameters in it.
    bool load_map(std::string& err) {
        if (tower_defense_mode() && !cfg.map_data.empty()) {
            if (!map.load_vxl(reinterpret_cast<const uint8_t*>(cfg.map_data.data()),
                              cfg.map_data.size(), err))
                return false;
            if (!cfg.map_name.empty())
                log("the named map %s rides the game files",
                    cfg.map_name.c_str());
            read_map_settings(cfg.map_settings);
            map.to_solid_map(phys_map);
            return true;
        }
        if (tower_defense_mode() && !cfg.map_file.empty()) {
            std::ifstream in(cfg.map_file, std::ios::binary);
            if (!in) {
                err = "cannot open the map file: " + cfg.map_file;
                return false;
            }
            std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)),
                                      std::istreambuf_iterator<char>());
            if (data.empty()) {
                err = "the map file is empty: " + cfg.map_file;
                return false;
            }
            if (!map.load_vxl(data.data(), data.size(), err)) return false;
            const std::string side = sibling_settings_file(cfg.map_file);
            // The map says its own address, and its settings file theirs:
            // a path the eye believes in and a path the game really opens
            // are two different things, and a settings file the game cannot
            // see reads like settings that were never there.
            log("the tower defense plays the map at <%s>, the settings "
                "beside it at <%s>",
                cfg.map_file.c_str(), side.c_str());
            std::ifstream txt(side, std::ios::binary);
            if (txt) {
                const std::string settings((std::istreambuf_iterator<char>(txt)),
                                           std::istreambuf_iterator<char>());
                read_map_settings(settings);
            } else {
                log("no settings file beside the map: the map stands on "
                    "its own");
                read_map_settings("");
            }
            map.to_solid_map(phys_map);
            return true;
        }
        if (!cfg.map_vxl.empty() &&
            map.load_vxl(reinterpret_cast<const uint8_t*>(cfg.map_vxl.data()), cfg.map_vxl.size(),
                         err)) {
            log("the course replaced by a map of the player's (cg_debugTrainingMap)");
        } else {
            if (!cfg.map_vxl.empty())
                log("cg_debugTrainingMap: %s", err.c_str());
            generate_training_map(map);
            generate_aim_arena(map, static_cast<int>(cfg.scenario));
        }
        map.to_solid_map(phys_map);
        return true;
    }

    // The .txt that stands beside a .vxl from disk, when there is one: the
    // same name with the settings extension on it.
    static std::string sibling_settings_file(const std::string& vxl) {
        std::string side = vxl;
        const size_t dot = side.rfind('.');
        if (dot != std::string::npos) side.resize(dot);
        side += ".txt";
        return side;
    }

    // The settings the mode's own maps carry, the pyspades flavour: a
    // Python-flavoured literal whose extensions dict is the one part read.
    // Keys are quoted words or bare words - a hand that skips the quotes
    // loses nothing, Python reads a bare word the same - and every value
    // a number, a bare true or false, a quoted word, or a list of numbers;
    // the name and the description of the file itself pass over unread (a
    // quote inside a quoted word would lie to a simpler reader), and so is
    // any key the host does not owe. Nothing is owed: a map without the
    // file, or without a key, keeps what it already stood on. A dict that
    // closes early on a sign the reader cannot take says so, for a quiet
    // half read in a field log reads like settings that were never there.
    // The core_position the vocabulary knows is a cell of the map, and it
    // may name the core's foot besides: a third number is the layer the
    // bottom block of its column stands in (61, say, on the bedrock of a
    // room inside the hill), and where the core stands at the map's own
    // cell its column is two blocks from that layer - get_z cannot read
    // a room under a roof, it would name the hill above the core's head.
    void read_map_settings(const std::string& text) {
        map_core_x = map_core_y = map_core_z = -1;
        map_probe = 0;
        map_spawn_x.clear();
        map_spawn_y.clear();
        map_spawn_z.clear();
        if (text.empty()) return;
        auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
        auto word_char = [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
        };
        auto skip_quoted = [&](size_t& i) {
            const char quote = text[i++];
            while (i < text.size() && text[i] != quote) {
                if (text[i] == '\\' && i + 1 < text.size()) ++i;
                ++i;
            }
            if (i < text.size()) ++i;
        };
        size_t at = 0, dict = std::string::npos;
        while ((at = text.find("extensions", at)) != std::string::npos) {
            size_t eq = at + 10;
            if (at > 0 && word_char(text[at - 1])) {
                ++at;
                continue;
            }
            while (eq < text.size() && blank(text[eq])) ++eq;
            if (eq >= text.size() || text[eq] != '=') {
                at += 10;
                continue;
            }
            size_t open = eq + 1;
            while (open < text.size() && blank(text[open])) ++open;
            if (open >= text.size() || text[open] != '{') {
                at += 10;
                continue;
            }
            dict = open;
            break;
        }
        if (dict == std::string::npos) {
            log("map settings: no extensions read");
            return;
        }
        size_t i = dict + 1;
        int keys_read = 0;
        for (;;) {
            while (i < text.size() && (blank(text[i]) || text[i] == ',')) ++i;
            if (i >= text.size() || text[i] == '}') break;
            // A comment the map maker left inside speaks Python: the
            // rest of its own line stays unread, the keys around it live.
            if (text[i] == '#') {
                while (i < text.size() && text[i] != '\n') ++i;
                continue;
            }
            std::string key;
            if (text[i] == '\'' || text[i] == '"') {
                const char quote = text[i++];
                while (i < text.size() && text[i] != quote) {
                    if (text[i] == '\\' && i + 1 < text.size()) {
                        ++i;
                        key += text[i];
                    } else {
                        key += text[i];
                    }
                    ++i;
                }
                if (i >= text.size()) break;
                ++i;
            } else if (word_char(text[i])) {
                // A bare word stands where Python needs no quote: the
                // hand that writes the settings this way loses nothing.
                while (i < text.size() && word_char(text[i])) {
                    key += text[i];
                    ++i;
                }
            } else {
                break;
            }
            while (i < text.size() && blank(text[i])) ++i;
            if (i >= text.size() || (text[i] != ':' && text[i] != '='))
                break;
            ++i;
            while (i < text.size() && blank(text[i])) ++i;
            std::vector<double> ns;
            std::vector<std::vector<double>> rows;
            if (i < text.size() && text[i] == '[') {
                // A list of lists - the sites a map would name its
                // zombies at, each its own list - reads its own outer
                // bracket to the last, for the flat read would stop at
                // the first closing bracket it meets.
                size_t ditto = i + 1;
                while (ditto < text.size() && blank(text[ditto])) ++ditto;
                if (ditto < text.size() && text[ditto] == '[') {
                    size_t shut = i;
                    size_t depth = 0;
                    while (shut < text.size()) {
                        if (text[shut] == '[') ++depth;
                        else if (text[shut] == ']') {
                            if (--depth == 0) break;
                        }
                        ++shut;
                    }
                    if (shut >= text.size()) break;
                    size_t at = ditto;
                    for (;;) {
                        while (at < text.size() &&
                               (blank(text[at]) || text[at] == ','))
                            ++at;
                        if (at >= text.size() || at > shut || text[at] != '[')
                            break;
                        size_t close = at + 1;
                        while (close < shut && text[close] != ']') ++close;
                        if (close >= shut) break;
                        std::vector<double> one;
                        size_t from = at + 1;
                        for (;;) {
                            const size_t comma = text.find(',', from);
                            const std::string row =
                                comma == std::string::npos || comma > close
                                    ? text.substr(from, close - from)
                                    : text.substr(from, comma - from);
                            const std::string cut = trimmed(row);
                            if (!cut.empty()) one.push_back(
                                std::strtod(cut.c_str(), nullptr));
                            if (comma == std::string::npos || comma > close)
                                break;
                            from = comma + 1;
                        }
                        rows.push_back(one);
                        at = close + 1;
                    }
                    i = shut + 1;
                } else {
                    size_t shut = i + 1;
                    while (shut < text.size() && text[shut] != ']') ++shut;
                    if (shut >= text.size()) break;
                    size_t from = i + 1;
                    for (;;) {
                        const size_t comma = text.find(',', from);
                        const std::string one =
                            comma == std::string::npos || comma > shut
                                ? text.substr(from, shut - from)
                                : text.substr(from, comma - from);
                        const std::string cut = trimmed(one);
                        if (!cut.empty())
                            ns.push_back(std::strtod(cut.c_str(), nullptr));
                        if (comma == std::string::npos || comma > shut) break;
                        from = comma + 1;
                    }
                    i = shut + 1;
                }
            } else if (i < text.size() && (text[i] == '\'' || text[i] == '"')) {
                skip_quoted(i);
            } else {
                size_t end = i;
                while (end < text.size() && text[end] != ',' && text[end] != '}' &&
                       !blank(text[end]))
                    ++end;
                const std::string cut = trimmed(text.substr(i, end - i));
                // A bare true or false - the plain words a hand would
                // sooner write than a number - stand for one and nought.
                const std::string cut_l = lowered(cut);
                if (cut_l == "true")
                    ns.push_back(1.0);
                else if (cut_l == "false")
                    ns.push_back(0.0);
                else if (!cut.empty())
                    ns.push_back(std::strtod(cut.c_str(), nullptr));
                i = end;
            }
            ++keys_read;
            const std::string key_l = lowered(key);
            // The sites the map names its zombie fronts at, site by
            // site: a pair names a cell, a triple names the ground
            // layer the site stands on besides. The world holds ten
            // sites at most - the first ten stand.
            if (key_l == "zombie_spawn_position" && !rows.empty()) {
                for (const std::vector<double>& row : rows) {
                    if (row.size() < 2) continue;
                    if (map_spawn_x.size() >=
                        static_cast<size_t>(horde::Config::kSpawnSites))
                        break;
                    map_spawn_x.push_back(static_cast<int>(row[0]));
                    map_spawn_y.push_back(static_cast<int>(row[1]));
                    map_spawn_z.push_back(row.size() >= 3
                                             ? static_cast<int>(row[2]) : -1);
                }
            } else if ((key_l == "core_position" || key_l == "core") &&
                       ns.size() >= 2) {
                map_core_x = static_cast<int>(ns[0]);
                map_core_y = static_cast<int>(ns[1]);
                if (ns.size() >= 3) map_core_z = static_cast<int>(ns[2]);
            } else if (key_l == "zombie_debug" && !ns.empty()) {
                map_probe = ns[0] >= 0.5 ? 1 : 0;
            }
        }
        // A dict that closes early - one stray sign and the rest of it
        // dies unread - says so here, loud: the half the reader kept
        // would pass for settings otherwise, and the quiet loss takes a
        // whole session of field logs to find.
        const bool closed_early = i < text.size() && text[i] != '}';
        if (closed_early)
            log("map settings: the extensions dict closed early: "
                "%d keys stood",
                keys_read);
        if (!map_spawn_x.empty())
            log("map settings: %d zombie spawn sites named",
                static_cast<int>(map_spawn_x.size()));
        if (map_core_x >= 0 && map_core_z >= 0)
            log("map settings: core at %d, %d, foot layer %d",
                map_core_x, map_core_y, map_core_z);
        else if (map_core_x >= 0)
            log("map settings: core at %d, %d", map_core_x, map_core_y);
        else
            log("map settings: no core_position; the settings' own cell stands");
        if (map_probe)
            log("map settings: the zombie debug probe speaks for the pinned");
    }
    bool aim_mode() const { return cfg.mode == training::Mode::Aim; }
    bool custom_map() const override { return !cfg.map_file.empty(); }
    bool tower_defense_mode() const {
        return cfg.mode == training::Mode::TowerDefense;
    }
    // The spawn sites the map settings list, when they list any (the
    // zombie_spawn_position key): the fronts come from these cells, in
    // the order the file lists them, and no site is added beyond them.
    std::vector<int> map_spawn_x, map_spawn_y, map_spawn_z;
    void serve_maps() {
        if (job_running && job_done.load()) {
            map_job.join();
            job_running = false;
            map_cache = job_result;
            cache_rev = job_rev;
        }
        bool waiting = false;
        for (auto& pp : players) {
            if (!pp || !pp->loading || pp->map_data) continue;
            if (map_cache && cache_rev >= pp->need_rev) start_map(*pp);
            else waiting = true;
        }
        if (!waiting || job_running) return;
        if (!snapshot) snapshot = std::make_unique<VoxelMap>();
        *snapshot = map;
        job_rev = map_rev;
        job_done = false;
        job_running = true;
        map_job = std::thread([this]() {
            job_result = std::make_shared<const std::vector<uint8_t>>(snapshot->save_compressed());
            job_done = true;
        });
    }
    void start_map(Player& p) {
        p.map_data = map_cache;
        p.map_off = 0;
        ByteWriter start;
        start.write_u8(static_cast<uint8_t>(PacketId::MapStart));
        start.write_u32(static_cast<uint32_t>(p.map_data->size()));
        send(p, start);
    }
    void touched(const std::vector<Cell>& cells, bool solid) override {
        for (const Cell& c : cells) phys_map.set_block(c.x, c.y, c.z, solid);
        if (cells.empty()) return;
        ++map_rev;
        if (horde) horde->on_map_edited();   // the field follows every edit
    }

    // pyspades get_random_location: a land column in the box, on its top.
    Vec3 random_location(int x1, int y1, int x2, int y2) {
        int x, y;
        map.random_point(x1, y1, x2, y2, rng, x, y);
        return Vec3{static_cast<float>(x), static_cast<float>(y), static_cast<float>(map.get_z(x, y))};
    }

    // --- StateData --------------------------------------------------------
    // Territory control with no territories: the course has nothing to
    // capture, so it is never won. The horde is capture the flag, with
    // nothing to capture: team 0's flag stands for the core, and the
    // server never picks an intel up, so it stands there the whole game.
    // The client draws an intel - Models/MapObjects/Intel.kv6 - at the
    // flag's place, which is what the core is drawn as.
    ByteWriter state_data(int player_id) {
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::StateData));
        bw.write_u8(static_cast<uint8_t>(player_id));
        write_color(bw, fog);
        write_color(bw, team_color[0]);
        write_color(bw, team_color[1]);
        bw.write_fixed_string("Blue", 10);
        bw.write_fixed_string(tower_defense_mode() ? "Zombies" : "Green", 10);
        if (tower_defense_mode()) {
            bw.write_u8(0);                    // Capture the Flag
            bw.write_u8(0);                    // captures: team 0
            bw.write_u8(0);                    // captures: the horde
            bw.write_u8(10);                   // captures to win: never reached
            bw.write_u8(0);                    // nobody holds an intel
            bw.write_vec(zone->core_intel_pos());    // team 0's flag: the core
            bw.write_vec(zone->under_core());        // team 1's flag, buried
            bw.write_vec(zone->core_base_pos());    // team 0's base: the tent
            bw.write_vec(zone->under_core());        // team 1's base, buried
        } else {
            bw.write_u8(1);
            bw.write_u8(0);
        }
        for (size_t i = 0; i < 16; ++i)
            for (int k = 0; k < 13; ++k) bw.write_u8(0);
        return bw;
    }

    // --- connecting -------------------------------------------------------
    void on_connect(ENetPeer* peer, uint32_t version) {
        if (version != proto::PROTOCOL_VERSION) {
            enet_peer_disconnect(peer, kErrorWrongVersion);
            return;
        }
        int id = -1;
        int count = 0;
        for (int i = 0; i < kSlots; ++i) {
            if (players[i]) ++count;
            else if (id < 0) id = i;
        }
        if (id < 0 || count >= cfg.max_players + bot_count) {
            enet_peer_disconnect(peer, kErrorFull);
            return;
        }
        // ENet's packet throttle drops unreliable packets when the round trip
        // grows, which is a guess about a congested internet link. On
        // loopback it only makes things worse: a deceleration of zero holds the
        // throttle open, and ENet passes the setting to the client's end too.
        enet_peer_throttle_configure(peer, ENET_PEER_PACKET_THROTTLE_INTERVAL,
                                     ENET_PEER_PACKET_THROTTLE_SCALE, 0);
        peer->packetThrottle = ENET_PEER_PACKET_THROTTLE_SCALE;
        auto p = std::make_unique<Player>();
        p->peer = peer;
        p->id = id;
        p->loading = true;
        peer->data = p.get();
        // What arrives after the map: everybody already here, then the state.
        for (auto& o : players) {
            if (!o || !o->named) continue;
            ByteWriter bw;
            bw.write_u8(static_cast<uint8_t>(PacketId::ExistingPlayer));
            bw.write_u8(static_cast<uint8_t>(o->id));
            bw.write_u8(static_cast<uint8_t>(static_cast<int8_t>(o->team)));
            bw.write_u8(static_cast<uint8_t>(o->weapon));
            bw.write_u8(static_cast<uint8_t>(o->tool));
            bw.write_u32(static_cast<uint32_t>(o->kills));
            write_color(bw, o->color);
            bw.write_cstring(o->name);
            p->saved.push_back(bw.data);
        }
        p->saved.push_back(state_data(id).data);
        p->need_rev = map_rev;
        players[id] = std::move(p);
        features.join(*this, id);
        Player& pr = *players[id];
        // MapStart goes first, before anything but the handshake; it waits for
        // a map at least as new as this moment (serve_maps).
        if (map_cache && cache_rev >= pr.need_rev) start_map(pr);
        send_handshake(pr);
        log("player #%d connecting", id);
    }
    void send_handshake(Player& p) {
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::VersionHandshakeInit));
        bw.write_u32(42);
        send(p, bw);
    }
    // Map chunks this pass may still send, across every joining player.
    int chunk_budget = 0;
    void continue_map(Player& p) {
        if (!p.loading || !p.map_data) return;
        // Loopback has no loss and no queue worth speaking of: keep a few
        // hundred KB in flight and the whole map is over in well under a
        // second, where pyspades' ten chunks a frame take several.
        int sent = 0;
        while (p.map_off < p.map_data->size() && sent < 32 && chunk_budget > 0 &&
               p.peer->reliableDataInTransit < 512 * 1024) {
            --chunk_budget;
            const size_t n = std::min(kMapChunk, p.map_data->size() - p.map_off);
            ByteWriter bw;
            bw.write_u8(static_cast<uint8_t>(PacketId::MapChunk));
            bw.write_bytes(p.map_data->data() + p.map_off, n);
            send(p, bw);
            p.map_off += n;
            ++sent;
        }
        if (p.map_off < p.map_data->size()) return;
        p.map_data.reset();
        p.loading = false;
        for (auto& d : p.saved) {
            ENetPacket* pkt = enet_packet_create(d.data(), d.size(), ENET_PACKET_FLAG_RELIABLE);
            enet_peer_send(p.peer, 0, pkt);
        }
        p.saved.clear();
        // The store's own word, now that the client is in the world and can
        // hear it: a store that only arrived on the next five-second
        // refresh would leave the store's button hidden for five seconds
        // after the map was drawn.
        if (shop) shop->store_state_send();
    }

    void on_disconnect(Player& p) {
        if (p.named) {
            ByteWriter bw;
            bw.write_u8(static_cast<uint8_t>(PacketId::PlayerLeft));
            bw.write_u8(static_cast<uint8_t>(p.id));
            broadcast(bw, true, p.id);
            log("%s left", p.name.c_str());
        }
        players[p.id].reset();
    }

    // --- a player's life --------------------------------------------------
    void set_weapon(Player& p, int weapon) override {
        p.weapon = std::min(std::max(weapon, 0), 2);
        p.gun = Gun{};
        p.gun.type = p.weapon;
        p.gun.tier = gun_tier(p, p.weapon);
        p.gun.reset();
    }

    void refill(Player& p) {
        p.hp = 100;
        p.grenades = grenade_allowance(p);
        p.blocks = 50;
        p.gun.restock();
    }

    // The gun's own two counts, told to its owner alone: the clip it
    // holds and the reserve behind it, the same word a finished reload
    // speaks, which the owner reads as a plain resync when no reload of
    // theirs is playing. Each count is a byte on the wire, so a reserve
    // past 255 is said as 255.
    void send_gun_state(Player& p) override {
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::WeaponReload));
        bw.write_u8(static_cast<uint8_t>(p.id));
        bw.write_u8(static_cast<uint8_t>(std::max(0, p.gun.ammo)));
        const int reserve = std::min(255, std::max(0, p.gun.stock));
        bw.write_u8(static_cast<uint8_t>(reserve));
        send(p, bw);
    }

    // Training never runs out: a person nearly out of reserve ammo, grenades or
    // blocks is given more (Restock: health, grenades, blocks and reserve to
    // full on the client too). Only when nearly out, since a restock plays its
    // sound; not in the middle of a reload, which carries on with what it had.
    void keep_stocked(Player& p) {
        // The war hands its grenades out by the wave alone and keeps no
        // nurse on the field: the range restocks its own, the war does not.
        if (tower_defense_mode()) return;
        if (!p.peer || !p.alive || p.aim_bot || p.zombie || p.gun.reloading) return;
        const bool low = p.gun.stock <= p.gun.spec().clip || p.grenades <= 0 || p.blocks <= 10;
        if (!low || world_time - p.last_restock < 1.5) return;
        p.last_restock = world_time;
        refill(p);
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::Restock));
        bw.write_u8(static_cast<uint8_t>(p.id));
        send(p, bw);
    }

    // A target on its lane of the range, a person at the start.
    Vec3 spawn_location(Player& p) {
        if (p.zombie && p.has_spawn_at) return p.spawn_at;
        if (p.aim_bot && p.has_spawn_at) return p.spawn_at;
        if (tower_defense_mode())
            return random_location(horde_cfg.core_x - 2, horde_cfg.core_y - 2,
                                   horde_cfg.core_x + 3, horde_cfg.core_y + 3);
        if (aim_mode() && !p.aim_bot)
            return Vec3{static_cast<float>(training::kAimSpawnX), static_cast<float>(training::kAimSpawnY),
                        static_cast<float>(map.get_z(training::kAimSpawnX, training::kAimSpawnY))};
        if (p.lane >= 0) {
            const int x = training::kLaneX[p.lane];
            return Vec3{static_cast<float>(x), 256.0f, static_cast<float>(map.get_z(x, 256))};
        }
        return random_location(training::kSpawnX - 2, training::kSpawnY - 2, training::kSpawnX + 3,
                               training::kSpawnY + 3);
    }

    void spawn(Player& p) override {
        p.respawn_at = -1;
        if (p.team == -2) return;
        // The purse opens once: the first rise of a person - never a
        // walker, never a range target - is where the opening hand of
        // the economy lands.
        if (tower_defense_mode() && econ && p.playing() && !p.zombie &&
            econ->open(p.id))
            system_chat(std::to_string(purse(p)) + " Zedcreds in hand.", p.id);
        // The ladder's free dresses (the Shop) and the like.
        features.spawn(*this, p.id);
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::CreatePlayer));
        bw.write_u8(static_cast<uint8_t>(p.id));
        bw.write_u8(static_cast<uint8_t>(p.weapon));
        bw.write_u8(static_cast<uint8_t>(static_cast<int8_t>(p.team)));
        if (!p.spectator()) {
            Vec3 at = spawn_location(p);
            at.x += 0.5f;
            at.y += 0.5f;
            at.z -= 2.4f;
            p.body = physics::Body{};
            p.body.pos = at;
            p.body.eye = at;
            p.body.ori = Vec3{p.team == 0 ? 1.0f : -1.0f, 0, 0};
            p.input = physics::Input{};
            p.net_input = 0;
            p.swing_shown = false;
            p.stuck_at = -1.0;
            p.stuck_ref = p.body.pos;
            p.spade_at = -1e9;   // a fresh rise owes no workgate
            p.foot_dist = -1;
            p.stall_windows = 0;
            p.dig_watch_at = -1.0;
            p.detour_at = -1.0;
            p.alive = true;
            p.tool = kToolWeapon;
            if (p.zombie) p.tool = kToolSpade;   // it never fires a shot
            p.gun.type = p.weapon;
            p.gun.tier = gun_tier(p, p.weapon);
            p.gun.reset();
            refill(p);
            bw.write_vec(at);
        } else {
            p.alive = false;
            bw.write_vec(Vec3{0, 0, 0});
        }
        bw.write_cstring(p.name);
        broadcast(bw, true);
        // The slot remembers a face: whoever is no walker stands
        // where one may have stood, and a client that was told a
        // face for the slot still draws it. So the team word is
        // said at their every spawn - the word erases the held
        // face, and the usual parts draw them again.
        if (!p.zombie) {
            ByteWriter outfits_bytes;
            proto::write_set_outfit(outfits_bytes,
                                    static_cast<uint8_t>(p.id),
                                    static_cast<uint8_t>(255));
            for (auto& c : players) {
                if (!c || !c->ext_outfit || c->zombie || c->aim_bot)
                    continue;
                if (c->loading) c->saved.push_back(outfits_bytes.data);
                else send(*c, outfits_bytes);
            }
        }
        if (!p.client_info) send_handshake(p);
        p.appeared_at = world_time;
        if (p.aim_bot) {
            p.home_y = p.body.pos.y;
            p.strafe_until = 0;
            if (cfg.highlight_targets) send_mark(p);
        } else if (p.zombie) {
            p.walk_ref = p.body.pos;
            p.walk_ref_at = world_time;
            p.foot_dist = -1;
            p.stall_windows = 0;
            // Its hands, not a gun: a spade, drawn by the grunts' Tool model.
            ByteWriter tool;
            tool.write_u8(static_cast<uint8_t>(PacketId::SetTool));
            tool.write_u8(static_cast<uint8_t>(p.id));
            tool.write_u8(static_cast<uint8_t>(kToolSpade));
            broadcast(tool, true);
            // A brute stands out of the crowd from the door, its
            // silhouette flared the colour of its skin - and the mark
            // dies with the body, the slot free for the next walker.
            if (p.brute >= 0 && tower_defense_mode())
                send_mark(p, feature::Zombies::brute_flare(p.brute), 1);
        }
    }

    float respawn_seconds(const Player& p) const {
        if (p.aim_bot) return static_cast<float>(p.respawn_delay);
        return p.lane >= 0 ? kTargetRespawn : cfg.respawn_sec;
    }
    void schedule_respawn(Player& p) {
        if (p.respawn_at < 0) p.respawn_at = world_time + respawn_seconds(p);
    }

    void kill(Player& p, Player* by, int kill_type) override {
        if (!p.alive) return;
        if (p.zombie && horde && zombies) zombies->fallen(p, by);
        if (p.aim_bot) {
            if (by && !by->aim_bot && aim.phase == training::AimPhase::Running) {
                aim.kills += 1;
                aim.ttk_sum += static_cast<float>(world_time - p.appeared_at);
                aim.ttk_count += 1;
            }
            place_aim_bot(p, true);
        }
        p.alive = false;
        p.hp = 0;
        p.gun.reset();
        p.lamp = false; // every client puts it out on the Kill Action
        float delay = respawn_seconds(p);
        if (p.zombie) delay = 2.0f;   // its slot is freed, not a respawn
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::KillAction));
        bw.write_u8(static_cast<uint8_t>(p.id));
        bw.write_u8(static_cast<uint8_t>(by ? by->id : p.id));
        bw.write_u8(static_cast<uint8_t>(kill_type));
        bw.write_u8(static_cast<uint8_t>(std::min(255, static_cast<int>(delay) + 1)));
        broadcast(bw, true);
        if (by && by != &p) by->kills += 1;
        // A boomer dies as it lived: loudly. Any road out of the
        // world ends in the burst, the shot as much as the wick.
        if (zombies && p.zombie && p.brute == kBoomer)
            zombies->boom_blast(p);
        if (p.zombie) {
            p.respawn_at = -1;
            p.free_slot_at = world_time + delay;
        } else {
            p.respawn_at = world_time + delay;
        }
    }

    void set_hp(Player& p, int value, Player* by, int kill_type, const Vec3* source) override {
        // The tank's hide: each hurt leaves it standing a share of
        // itself, and the rounds a volley pays whole come a tenth at a
        // time, gathering on the hide until a whole rounds off. A heal
        // reads the other way and rides through untouched.
        if (zombies) value = zombies->tank_hide(p, value);
        p.hp = std::max(0, std::min(100, value));
        if (p.hp <= 0) {
            kill(p, by, kill_type);
            return;
        }
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::SetHP));
        bw.write_u8(static_cast<uint8_t>(p.hp));
        bw.write_u8(kill_type == kFallKill ? 0 : 1);
        Vec3 src{0, 0, 0};
        if (source) src = *source;
        else if (by && by != &p) src = by->body.pos;
        bw.write_vec(src);
        send(p, bw);
    }

    void hit(Player& victim, int amount, Player* by, int kill_type) override {
        if (!victim.alive) return;
        if (by && by != &victim && by->team == victim.team) return;
        set_hp(victim, victim.hp - amount, by, kill_type, nullptr);
    }

    // --- the range's targets ----------------------------------------------
    // The server's own players, with no connection behind them: they walk a
    // line and fall over, which needs no AI.
    void add_targets() {
        for (int lane = 0; lane < training::kLaneCount; ++lane) {
            int id = -1;
            for (int i = 0; i < kSlots && id < 0; ++i)
                if (!players[i]) id = i;
            if (id < 0) return;
            auto p = std::make_unique<Player>();
            p->id = id;
            p->named = true;
            p->name = "Target " + std::to_string(lane + 1);
            p->team = kTargets;
            p->lane = lane;
            p->client_info = true; // nobody to send a handshake to
            players[id] = std::move(p);
            features.join(*this, id);
            spawn(*players[id]);
        }
    }
    // Across the corridor and back: face the end it is going to and walk.
    void steer_target(Player& p) {
        auto end = [&] { return p.to_far ? training::kLaneY1 : training::kLaneY0; };
        if (std::fabs(p.body.pos.y - end()) < 0.75f) p.to_far = !p.to_far;
        p.body.ori = Vec3{0.0f, end() > p.body.pos.y ? 1.0f : -1.0f, 0.0f};
        p.input = physics::Input{};
        p.input.mf = true;
    }

    // --- the aim scenarios --------------------------------------------------
    Player* person() {
        for (auto& pp : players)
            if (pp && pp->peer && pp->playing()) return pp.get();
        return nullptr;
    }
    int bots_for(training::Scenario sc) const {
        switch (sc) {
            case training::Scenario::Gridshot: return 3;
            case training::Scenario::Flick: return 1;
            case training::Scenario::Tracking: return 1;
            case training::Scenario::StrafeDuel: return 2;
            case training::Scenario::LongRange: return training::kFarLaneCount;
            default: return 1;
        }
    }
    void add_aim_bots() {
        const int n = bots_for(cfg.scenario);
        for (int k = 0; k < n; ++k) {
            int id = -1;
            for (int i = 0; i < kSlots && id < 0; ++i)
                if (!players[i]) id = i;
            if (id < 0) return;
            auto p = std::make_unique<Player>();
            p->id = id;
            p->named = true;
            p->name = "Target " + std::to_string(k + 1);
            p->team = kTargets;
            p->aim_bot = true;
            if (cfg.scenario == training::Scenario::LongRange) p->far_lane = k;
            p->client_info = true;
            players[id] = std::move(p);
            features.join(*this, id);
            ++bot_count;
            place_aim_bot(*players[id], false);
            spawn(*players[id]);
        }
    }
    // A ground voxel at `x`, `y` in the arena, kept off its walls.
    Vec3 arena_ground(float fx, float fy) {
        const int x = std::min(std::max(static_cast<int>(fx), training::kArenaX0 + 2), training::kArenaX1 - 2);
        const int y = std::min(std::max(static_cast<int>(fy), training::kArenaY0 + 2), training::kArenaY1 - 2);
        return Vec3{static_cast<float>(x), static_cast<float>(y), static_cast<float>(map.get_z(x, y))};
    }
    // Somewhere around the player's spot: `deg` either side of straight ahead,
    // between `d0` and `d1` blocks out.
    Vec3 arena_arc(float deg, float d0, float d1) {
        const float a = uniform(-deg, deg) * 3.14159265f / 180.0f, d = uniform(d0, d1);
        return arena_ground(training::kAimSpawnX + std::cos(a) * d, training::kAimSpawnY + std::sin(a) * d);
    }
    bool clear_of_bots(const Player& self, const Vec3& at, float gap) {
        for (auto& pp : players) {
            if (!pp || pp.get() == &self || !pp->aim_bot || !pp->alive) continue;
            if (std::fabs(pp->body.pos.x - at.x) < gap && std::fabs(pp->body.pos.y - at.y) < gap) return false;
        }
        return true;
    }
    // Where an aim target comes back, and after how long; `pinged` sends the
    // spot ahead of it in Flick.
    void place_aim_bot(Player& p, bool pinged) {
        using training::Scenario;
        Vec3 at{};
        double delay = 0.0;
        for (int tries = 0; tries < 20; ++tries) {
            switch (cfg.scenario) {
                case Scenario::Gridshot: {
                    const int st = std::uniform_int_distribution<int>(0, training::kStandCount - 1)(rng);
                    at = arena_ground(uniform(training::kStandX[st] + 1.0f,
                                              training::kStandX[st] + training::kStandDepth - 1.0f),
                                      uniform(training::kStandY0 + 1.0f, training::kStandY1 - 1.0f));
                    break;
                }
                case Scenario::Flick: at = arena_arc(70.0f, 10.0f, 32.0f); break;
                case Scenario::Tracking: at = arena_ground(training::kAimSpawnX + 20.0f, training::kAimSpawnY); break;
                case Scenario::StrafeDuel: at = arena_arc(45.0f, 15.0f, 35.0f); break;
                case Scenario::LongRange:
                    at = arena_ground(static_cast<float>(training::kFarLaneX[std::max(0, p.far_lane)]),
                                      uniform(training::kFarLaneY0, training::kFarLaneY1));
                    break;
                default: at = arena_arc(45.0f, 15.0f, 30.0f); break;
            }
            if (clear_of_bots(p, at, 3.0f)) break;
        }
        switch (cfg.scenario) {
            case Scenario::Gridshot: delay = 0.0; break;
            case Scenario::Flick: delay = uniform(0.35f, 0.7f); break;
            case Scenario::StrafeDuel: delay = 0.6; break;
            case Scenario::LongRange: delay = 1.0; break;
            default: delay = 0.5; break;
        }
        p.spawn_at = at;
        p.has_spawn_at = true;
        p.respawn_delay = delay;
        if (pinged && cfg.scenario == Scenario::Flick)
            send_ping(Vec3{at.x + 0.5f, at.y + 0.5f, at.z - 1.5f}, static_cast<float>(delay) + 0.2f, 0xFF9020, "");
    }
    // The aim targets' own minds: still, strafing and jumping, or walking.
    void steer_aim_bot(Player& p) {
        using training::Scenario;
        p.input = physics::Input{};
        const Player* who = person();
        // Facing the player, always.
        if (who) {
            float dx = who->body.pos.x - p.body.pos.x, dy = who->body.pos.y - p.body.pos.y;
            const float l = std::sqrt(dx * dx + dy * dy);
            if (l > 1e-3f) p.body.ori = Vec3{dx / l, dy / l, 0.0f};
        }
        switch (cfg.scenario) {
            case Scenario::Tracking:
            case Scenario::StrafeDuel: {
                if (world_time >= p.strafe_until) {
                    const float stop = cfg.scenario == Scenario::StrafeDuel ? 0.3f : 0.1f;
                    p.strafe = uniform(0.0f, 1.0f) < stop ? 0 : (uniform(0.0f, 1.0f) < 0.5f ? -1 : 1);
                    p.strafe_until = world_time + uniform(0.35f, 1.4f);
                }
                // Back towards where it started when it strays too far: whichever
                // way it steps, turned round if that takes it further out.
                const float off = p.body.pos.y - p.home_y;
                // Judged now and then, as a turn takes the body a moment.
                if (std::fabs(off) > 9.0f && world_time >= p.recover_at) {
                    if (p.strafe == 0) p.strafe = 1;
                    else if ((off > 0.0f) == (p.body.vel.y > 0.0f)) p.strafe = -p.strafe;
                    p.strafe_until = world_time + 0.6;
                    p.recover_at = world_time + 0.4;
                }
                p.input.ml = p.strafe < 0;
                p.input.mr = p.strafe > 0;
                if (world_time >= p.next_jump) {
                    p.input.jump = p.body.vel.z >= 0 && p.body.vel.z < 0.017f;
                    p.next_jump = world_time + uniform(1.5f, 4.0f);
                }
                break;
            }
            case Scenario::LongRange: {
                const float end = p.to_far ? training::kFarLaneY1 : training::kFarLaneY0;
                if (std::fabs(p.body.pos.y - end) < 0.75f) p.to_far = !p.to_far;
                p.body.ori = Vec3{0.0f, end > p.body.pos.y ? 1.0f : -1.0f, 0.0f};
                p.input.mf = true;
                break;
            }
            default: break;  // still
        }
    }
    // when it has none.
    std::string score_name_of() const {
        const std::string& own = !cfg.map_name.empty() ? cfg.map_name : cfg.map_file;
        return feature::ScoreBook::name_of(
            own, cfg.map_data.empty() ? "TheCourse" : "Termina_FieldsTD");
    }
    // The cheat words, /dosh and /clearwave, shut the run out of the book.
    void foul_score() {
        if (scores) scores->foul(*this);
    }

    // /dosh: a fistful of Zedcreds out of thin air - at the price the
    // foul above puts on the run it reaches into.
    void dosh_command(Player& p, const std::string& text) {
        const long give = std::strtol(text.c_str() + 5, nullptr, 10);
        if (give <= 0 || give > 100000) {
            system_chat("The dosh reads nothing: /dosh 50", p.id);
            return;
        }
        earn_zc(p, give);
        char said[96];
        std::snprintf(said, sizeof said, "%ld more Zedcreds in hand.",
                      give);
        system_chat(said, p.id);
        foul_score();
    }

    // towerdefense.toml beside the server, seen again at every start of
    // a tower defense world: sections under [brackets], `key = value`
    // lines, values a number or a list of numbers in brackets, comments
    // from # or ; to the end of the line. Unknown keys and sections are
    // skipped, a malformed line is skipped, and no file at all changes
    // nothing: the defaults are the game as the fork always played it.
    void load_turrets_tuning() {
        if (cfg.tuning_toml.empty()) {
            log("no towerdefense.toml found: the guns stand "
                "on their own defaults");
            return;
        }
        const std::string& text = cfg.tuning_toml;
        // The guns' section is the Turrets feature's tuning.
        TurretTuning& turret_cfg = sentries->turret_cfg;
        // The store's prices are the Shop's.
        std::vector<StorePrice>& store_prices = shop->store_prices;
        // The walkers' tunings are the Zombies'.
        SpitterTuning& spitter = zombies->spitter;
        float& healer_reach = zombies->healer_reach;
        double& breaker_stroke = zombies->breaker_stroke;
        double& breaker_dig_range = zombies->breaker_dig_range;
        int& leaper_hunt_chance = zombies->leaper_hunt_chance;
        double& leap_every = zombies->leap_every;
        double& leap_hold = zombies->leap_hold;
        int& leap_perch = zombies->leap_perch;
        int& leap_country = zombies->leap_country;
        double& boomer_fuse = zombies->boomer_fuse;
        double& boomer_arm = zombies->boomer_arm;
        double& boomer_red_lead = zombies->boomer_red_lead;
        int& boomer_core_hurt = zombies->boomer_core_hurt;
        auto number = [](const std::string& s) {
            return std::strtod(s.c_str(), nullptr);
        };
        auto numbers = [](const std::string& s, std::vector<double>& out) {
            out.clear();
            std::string body = s;
            const size_t open = s.find('['), shut = s.rfind(']');
            if (open != std::string::npos && shut != std::string::npos && shut > open)
                body = s.substr(open + 1, shut - open - 1);
            size_t from = 0;
            for (;;) {
                const size_t comma = body.find(',', from);
                const std::string one = comma == std::string::npos
                                            ? body.substr(from)
                                            : body.substr(from, comma - from);
                const std::string cut = trimmed(one);
                if (!cut.empty()) out.push_back(std::strtod(cut.c_str(), nullptr));
                if (comma == std::string::npos) break;
                from = comma + 1;
            }
        };
        std::string section;
        size_t from = 0;
        while (from <= text.size()) {
            const size_t nl = text.find('\n', from);
            std::string line = nl == std::string::npos ? text.substr(from)
                                                       : text.substr(from, nl - from);
            if (nl == std::string::npos && line.empty() && from > 0) break;
            from = nl == std::string::npos ? text.size() + 1 : nl + 1;
            for (const char mark : {'#', ';'}) {
                const size_t at = line.find(mark);
                if (at != std::string::npos) line.resize(at);
            }
            line = trimmed(line);
            if (line.empty()) continue;
            if (line.front() == '[') {
                const size_t shut = line.find(']');
                section = shut == std::string::npos ? std::string{}
                                                    : lowered(trimmed(line.substr(1, shut - 1)));
                continue;
            }
            const size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            const std::string key = lowered(trimmed(line.substr(0, eq)));
            const std::string value = trimmed(line.substr(eq + 1));
            if (section == "economy") {
                // The whole of the value as one int; each field then takes
                // its own fence, the floors and caps of the table above.
                const int n = static_cast<int>(number(value));
                if (key == "zedcred_per_kill") {
                    econ->tuning.per_kill = std::max(0, n);
                } else if (key == "zedcred_start") {
                    econ->tuning.start = std::max(0, n);
                } else if (key == "wave_bonus_base") {
                    econ->tuning.wave_bonus = std::max(0, n);
                } else if (key == "turret_price_base") {
                    econ->tuning.price_base = std::max(1, n);
                } else if (key == "turret_price_step") {
                    econ->tuning.price_step = std::max(0, n);
                } else if (key == "upgrade1_price" || key == "upgrade2_price") {
                    const int i = key == "upgrade1_price" ? 0 : 1;
                    econ->tuning.upgrade[i] = std::max(0, n);
                } else if (key == "turret_refund") {
                    econ->tuning.refund = std::min(100, std::max(0, n));
                }
                continue;
            }
            if (section == "store") {
                // The store's prices, one card at a time: price_<sku> asks
                // this many Zedcreds for the card the catalogue names. A word
                // the catalogue does not know is skipped, as everywhere
                // here. Free means free, so a 0 is honoured.
                store_prices.clear();
                for (size_t i = 0; i < store::kItemCount; ++i)
                    if (key == std::string("price_") + store::kItems[i].sku) {
                        const int n = static_cast<int>(number(value));
                        if (n >= 0) {
                            StorePrice pr;
                            pr.index = static_cast<int>(i);
                            pr.price = n;
                            store_prices.push_back(pr);
                        }
                        break;
                    }
                continue;
            }
            if (section == "specials") {
                // The brutes of the wave, said by their own words: one
                // table stands, six names read, each field its fence.
                // A hole in the table would send a null word to the
                // scan and fall the server, so the boomer is named too.
                static const char* const kWords[kSpecialCount] = {
                    "spitter", "tank", "healer", "leaper", "breaker",
                    "boomer"};
                int kind = -1;
                for (int k = 0; k < kSpecialCount; ++k)
                    if (key.rfind(kWords[k], 0) == 0) {
                        kind = k;
                        break;
                    }
                // The lone keys stand apart from the brute words: the
                // scan above would name a brute off their prefix and
                // swallow them unread, so they step out of the scan.
                if (key == "healer_with_tank_wave" || key == "healer_reach" ||
                    key == "breaker_stroke" ||
                    key == "breaker_dig_range" || key == "leaper_hunt_chance" ||
                    key == "leaper_leap_every" || key == "leaper_leap_hold" ||
                    key == "leaper_leap_perch" ||
                    key == "leaper_leap_country" ||
                    key == "boomer_wave_first" ||
                    key == "boomer_wave_every" || key == "boomer_wave_scale" ||
                    key == "boomer_fuse" || key == "boomer_red_lead" ||
                    key == "boomer_arm" || key == "boomer_core_hurt" ||
                    key == "boomer_chase")
                    kind = -1;
                if (kind >= 0) {
                    // What the key still holds after the name: the field.
                    const std::string field =
                        key.substr(std::string(kWords[kind]).size());
                    SpecialTuning& s = specials[static_cast<size_t>(kind)];
                    const int n = static_cast<int>(number(value));
                    if (field == "bounty") {
                        s.bounty = std::max(0, n);
                    } else if (field == "first_wave") {
                        s.first_wave = std::max(1, n);
                    } else if (field == "chance") {
                        s.chance = std::min(100, std::max(0, n));
                    } else if (field == "chance_grow") {
                        s.chance_grow = std::max(0, n);
                    } else if (field == "rolls_wave") {
                        s.rolls_wave = std::max(0, n);
                    } else if (field == "rolls_every") {
                        s.rolls_every = std::max(0, n);
                    } else if (field == "every_wave") {
                        s.every_wave = std::max(0, n);
                    } else if (field == "grow_wave") {
                        s.grow_wave = std::max(0, n);
                    } else if (field == "grow_every") {
                        s.grow_every = std::max(0, n);
                    } else if (field == "grows_to") {
                        s.grows_to = std::max(0, n);
                    } else if (field == "keeps") {
                        s.keeps = std::min(100, std::max(1, n));
                    } else if (kind == kSpitter && field == "_spit_every") {
                        spitter.every = std::max(0.1, number(value));
                    } else if (kind == kSpitter && field == "_spit_range") {
                        spitter.range = std::max(1, n);
                    } else if (kind == kSpitter && field == "_spit_min") {
                        spitter.min_range =
                            std::min(spitter.range - 1, std::max(0, n));
                    } else if (kind == kSpitter && field == "_spit_lag") {
                        spitter.lag = std::min(
                            std::max(0.0, number(value)), feature::Zombies::kPastKeep);
                    } else if (kind == kSpitter && field == "_spit_speed") {
                        spitter.speed = std::max(0.5, number(value));
                    } else if (kind == kSpitter &&
                               field == "_acid_to_people") {
                        spitter.to_people = std::max(0.0, number(value));
                    } else if (kind == kSpitter && field == "_acid_melt") {
                        spitter.melt = std::max(0.0, number(value));
                    } else if (kind == kSpitter && field == "_acid_pool") {
                        spitter.pool = std::min(3, std::max(0, n));
                    }
                } else if (key == "healer_with_tank_wave") {
                    // The wave the two bullies of the count may share.
                    healer_tank_together = std::max(
                        0, static_cast<int>(number(value)));
                } else if (key == "healer_reach") {
                    healer_reach = std::max(
                        4.0f, static_cast<float>(number(value)));
                } else if (key == "breaker_stroke") {
                    breaker_stroke = std::max(0.05, number(value));
                } else if (key == "breaker_dig_range") {
                    breaker_dig_range = std::max(0.0, number(value));
                } else if (key == "leaper_hunt_chance") {
                    leaper_hunt_chance = std::min(
                        100, std::max(0, static_cast<int>(number(value))));
                } else if (key == "leaper_leap_every") {
                    leap_every = std::max(0.5, number(value));
                } else if (key == "leaper_leap_hold") {
                    leap_hold = std::max(0.1, number(value));
                } else if (key == "leaper_leap_perch") {
                    leap_perch = std::min(128, std::max(
                        10, static_cast<int>(number(value))));
                } else if (key == "leaper_leap_country") {
                    leap_country = std::min(128, std::max(
                        20, static_cast<int>(number(value))));
                } else if (key == "boomer_wave_first") {
                    boomer_wave_first = std::max(
                        1, static_cast<int>(number(value)));
                } else if (key == "boomer_wave_every") {
                    boomer_wave_every = std::max(
                        0, static_cast<int>(number(value)));
                } else if (key == "boomer_wave_scale") {
                    boomer_wave_scale = std::min(100, std::max(
                        5, static_cast<int>(number(value))));
                } else if (key == "boomer_fuse") {
                    boomer_fuse = std::max(0.5, number(value));
                } else if (key == "boomer_chase") {
                    boomer_chase = std::max(0.0, number(value));
                } else if (key == "boomer_red_lead") {
                    boomer_red_lead = std::max(0.5, number(value));
                } else if (key == "boomer_arm") {
                    boomer_arm = std::max(1.0, number(value));
                } else if (key == "boomer_core_hurt") {
                    boomer_core_hurt = std::max(
                        0, static_cast<int>(number(value)));
                }
                continue;
            }
            if (section != "turrets") continue;
            if (key == "range") {
                turret_cfg.range = std::max(1.0f, static_cast<float>(number(value)));
            } else if (key == "scan_interval") {
                turret_cfg.scan = std::max(0.05, number(value));
            } else if (key == "place_range") {
                turret_cfg.place_range = std::min(16.0f, std::max(1.0f, static_cast<float>(number(value))));
            } else if (key == "damage" || key == "interval") {
                std::vector<double> ns;
                numbers(value, ns);
                for (size_t i = 0; i < ns.size() && i < kTurretLevels; ++i) {
                    if (key == "damage") {
                        if (ns[i] >= 0) turret_cfg.damage[i] = static_cast<int>(ns[i]);
                    } else {
                        turret_cfg.interval[i] = std::max(0.05, ns[i]);
                    }
                }
            }
        }
        log("towerdefense.toml: turrets range %.0f, scan %.2f, place %.0f, "
            "damage %d/%d/%d, interval %.2f/%.2f/%.2f",
            static_cast<double>(turret_cfg.range), turret_cfg.scan,
            static_cast<double>(turret_cfg.place_range),
            turret_cfg.damage[0], turret_cfg.damage[1], turret_cfg.damage[2],
            turret_cfg.interval[0], turret_cfg.interval[1], turret_cfg.interval[2]);
        log("towerdefense.toml: economy kill %d, start %d, bonus %d, "
            "turret %d+%d, upgrades %d/%d, refund %d%%",
            econ->tuning.per_kill, econ->tuning.start, econ->tuning.wave_bonus,
            econ->tuning.price_base, econ->tuning.price_step,
            econ->tuning.upgrade[0], econ->tuning.upgrade[1], econ->tuning.refund);
        log("towerdefense.toml: store prices said for %d of %d cards",
            static_cast<int>(store_prices.size()),
            static_cast<int>(store::kItemCount));

        log("towerdefense.toml: specials first waves %d/%d/%d/%d/%d/%d, "
            "bounties %d/%d/%d/%d/%d/%d",
            specials[0].first_wave, specials[1].first_wave,
            specials[2].first_wave, specials[3].first_wave,
            specials[4].first_wave, specials[5].first_wave,
            specials[0].bounty, specials[1].bounty,
            specials[2].bounty, specials[3].bounty,
            specials[4].bounty, specials[5].bounty);
        log("towerdefense.toml: spitter spit every %.1f, span %d-%d, "
            "lag %.1f, speed %.1f, acid %.2f of a hurt, melts in %.1f, "
            "pool %d",
            static_cast<double>(spitter.every), spitter.range,
            spitter.min_range, static_cast<double>(spitter.lag),
            spitter.speed, spitter.to_people, spitter.melt,
            spitter.pool);
    }

    // One block's worth of the pillar, aired to the clients as the work of
    // the server's own nobody: a block built by a player that is not one
    // is drawn in the last colour the nobody was said to wear, so the
    // level's colour is said - the SetColor - before the builds that wear
    // it, and the packets a loading client keeps go out in that order.
    void turret_colour_said(uint32_t rgb) override {
        ByteWriter c;
        c.write_u8(static_cast<uint8_t>(PacketId::SetColor));
        c.write_u8(kTurretBlockId);
        write_color(c, rgb);
        broadcast(c, true);
    }
    void turret_block_built(int x, int y, int z) override {
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::BlockAction));
        bw.write_u8(kTurretBlockId);
        bw.write_u8(static_cast<uint8_t>(kBuildBlock));
        bw.write_i32(x);
        bw.write_i32(y);
        bw.write_i32(z);
        broadcast(bw, true);
    }

    // /va: the map after this one, of those the game files carry. A world
    // cannot swap its own ground under the feet of a client mid-game, so it
    // only asks the menu thread - the flag read when the mode starts again -
    // and says which map to pick then; leaving and pressing Tower Defense
    // plays it.
    void map_advance_command(Player& p) {
        if (cfg.map_roster.empty()) {
            system_chat("Map advance: no other map stands beside the course "
                        "in the game files.", p.id);
            return;
        }
        std::string next = cfg.map_roster[0];
        for (size_t i = 0; i < cfg.map_roster.size(); i++) {
            if (cfg.map_name == cfg.map_roster[i]) {
                next = cfg.map_roster[(i + 1) % cfg.map_roster.size()];
                break;
            }
        }
        std::string name = next;
        const size_t slash = name.rfind('/');
        if (slash != std::string::npos) name = name.substr(slash + 1);
        const size_t dot = name.rfind('.');
        if (dot != std::string::npos) name = name.substr(0, dot);
        if (cfg.tower_defense) {
            std::lock_guard<std::mutex> lock(cfg.tower_defense->mutex);
            cfg.tower_defense->map_advance = true;
        }
        system_chat("Map advance: " + name + " stands next - leave and press "
                     "Tower Defense to play it.", p.id);
    }

    // Vapour on a bed id: the spit's landing wears it twice - a cloud
    // of green that breaks open where it struck and thins inside a
    // blink, and a bed of green held over its paint for the whole of
    // the melt - and the healer lays its pale blue at the feet of the
    // dead it works among. Neither hisses, and both ride bands held
    // off the top of the client's own bed budget, said to every smoke
    // the client claimed: a way read as paths wears these all the same.
    void vapour(const uint8_t id, const proto::SmokeStyle style,
                const Vec3& at, const uint8_t radius, const uint8_t red,
                const uint8_t green, const uint8_t blue,
                const uint8_t opacity, const uint16_t stay,
                const uint8_t fade) override {
        ByteWriter bw;
        proto::write_smoke(bw, id, style, at, radius, red, green, blue,
                           opacity, stay, fade, static_cast<uint8_t>(0));
        for (auto& o : players)
            if (o && o->peer && !o->loading && o->ext_smoke &&
                o->playing()) send(*o, bw);
    }

    // Whether `who` is looking at `t`: their view's ray passing within a body's
    // half width of it, from the eye down to the knees.
    static bool aimed_at(const Player& who, const Player& t) {
        const Vec3& o = who.body.pos;
        const Vec3& d = who.body.ori;
        for (int i = 0; i <= 4; ++i) {
            const Vec3 c{t.body.pos.x, t.body.pos.y, t.body.pos.z + 0.45f * static_cast<float>(i)};
            const Vec3 v{c.x - o.x, c.y - o.y, c.z - o.z};
            const float along = v.x * d.x + v.y * d.y + v.z * d.z;
            if (along <= 0.0f) continue;
            const Vec3 q{v.x - d.x * along, v.y - d.y * along, v.z - d.z * along};
            if (q.x * q.x + q.y * q.y + q.z * q.z < 0.6f * 0.6f) return true;
        }
        return false;
    }
    void reset_run() {
        const int run = aim.run + 1;
        aim = training::AimStatus{};
        aim.scenario = cfg.scenario;
        aim.run = run;
        aim.phase = training::AimPhase::Waiting;
        for (auto& pp : players) {
            if (!pp || !pp->aim_bot) continue;
            place_aim_bot(*pp, false);
            if (pp->alive) {
                pp->alive = false;   // back at a fresh spot at once, without a kill
                spawn(*pp);
            } else {
                pp->respawn_at = world_time;
            }
        }
    }
    void aim_tick(float dt) {
        using training::AimPhase;
        // The client's restart, or a run nobody is left to play.
        bool restart = false;
        if (cfg.aim) {
            std::lock_guard<std::mutex> lk(cfg.aim->mutex);
            restart = cfg.aim->restart;
            cfg.aim->restart = false;
        }
        Player* who = person();
        if (restart) {
            reset_run();
            if (who && who->alive) spawn(*who);  // back on the spot
        }
        if (!who && aim.phase != AimPhase::Waiting) reset_run();
        switch (aim.phase) {
            case AimPhase::Waiting:
                if (who && who->alive) {
                    aim.phase = AimPhase::Countdown;
                    aim.weapon = who->weapon;
                    phase_until = world_time + training::kCountdownSeconds;
                }
                break;
            case AimPhase::Countdown:
                aim.countdown = static_cast<float>(std::max(0.0, phase_until - world_time));
                if (world_time >= phase_until) {
                    aim.phase = AimPhase::Running;
                    phase_until = world_time + training::kRunSeconds;
                    shots_base = who ? who->gun.fired_by(world_time) : 0;
                    // The targets' clocks start with the run.
                    for (auto& pp : players)
                        if (pp && pp->aim_bot) pp->appeared_at = world_time;
                }
                break;
            case AimPhase::Running:
                aim.elapsed += dt;
                aim.time_left = static_cast<float>(std::max(0.0, phase_until - world_time));
                if (who) {
                    aim.shots = std::max(0, who->gun.fired_by(world_time) - shots_base);
                    if (who->alive && cfg.scenario == training::Scenario::Tracking) {
                        for (auto& pp : players)
                            if (pp && pp->aim_bot && pp->alive && aimed_at(*who, *pp)) {
                                aim.on_target += dt;
                                break;
                            }
                    }
                }
                if (world_time >= phase_until) {
                    aim.phase = AimPhase::Finished;
                    aim.time_left = 0.0f;
                    log("aim run %d over: %d kills, %d of %d shots hit", aim.run, aim.kills, aim.hits, aim.shots);
                }
                break;
            case AimPhase::Finished: break;
        }
        if (cfg.aim) {
            std::lock_guard<std::mutex> lk(cfg.aim->mutex);
            cfg.aim->status = aim;
        }
    }

    // --- Teamplay from the server: pings and marks --------------------------
    void send_ping(const Vec3& at, float duration, uint32_t rgb, const std::string& reason) {
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::Teamplay));
        bw.write_u8(1);                       // Ping
        bw.write_u8(255);                     // the server's own
        bw.write_vec(at);
        bw.write_f32(duration);
        bw.write_u8(1 | 2);                   // in the world and on the minimap
        write_color(bw, rgb);
        bw.write_u8(0);
        for (char ch : reason) bw.write_u8(static_cast<uint8_t>(ch));
        for (auto& o : players)
            if (o && o->peer && !o->loading && o->ext_teamplay) send(*o, bw);
    }
    void send_mark(const Player& target, uint32_t rgb = 0x20FF60,
                   uint8_t flags = 0) override {
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::Teamplay));
        bw.write_u8(2);                       // ESP Mark
        bw.write_u8(static_cast<uint8_t>(target.id));
        bw.write_f32(std::numeric_limits<float>::infinity());
        bw.write_u8(1);                       // the body's outline
        bw.write_u8(flags);
        write_color(bw, rgb);
        bw.write_u8(0);
        for (auto& o : players)
            if (o && o->peer && !o->loading && o->ext_teamplay) send(*o, bw);
    }

    // --- the tutorial's pings: where the next step is -------------------------
    void tutorial_tick() {
        if (world_time < next_tutorial_check) return;
        next_tutorial_check = world_time + 0.25;
        using namespace training;
        for (auto& pp : players) {
            if (!pp || !pp->peer || !pp->playing() || !pp->ext_teamplay) continue;
            Player& p = *pp;
            for (int st = 0; st < StepCount; ++st)
                if (p.alive && step_reached(st, p.body.pos.x, p.kills)) p.steps_done |= 1 << st;
            int next = -1;
            for (int st = 0; st < StepCount && next < 0; ++st)
                if (!(p.steps_done & (1 << st))) next = st;
            if (next == p.pinged_step) continue;
            p.pinged_step = next;
            struct Goal { float x, z; const char* what; };
            const float up = static_cast<float>(kFloorZ - kLedgeRise);
            const Goal goals[StepCount] = {
              {static_cast<float>(kRange.x0 + 6), kFloorZ - 1.0f, "Walk to the range"},
              {static_cast<float>(kLaneX[0]), kFloorZ - 2.5f, "Shoot 3 targets"},
              {static_cast<float>(kDigWall.x0), kFloorZ - 2.0f, "Dig through"},
              {static_cast<float>(kLedgeX + 1), up - 1.0f, "Build up here"},
              {static_cast<float>(kPlug.x0), up - 1.5f, "Blow it open"},
              {static_cast<float>(kFinish.x0 + 6), up - 1.0f, "Finish"},
            };
            ByteWriter bw;
            bw.write_u8(static_cast<uint8_t>(PacketId::Teamplay));
            bw.write_u8(1);
            bw.write_u8(255);
            if (next < 0) {
                bw.write_vec(Vec3{0, 0, 0});
                bw.write_f32(0.0f);           // all done: no more ping
            } else {
                bw.write_vec(Vec3{goals[next].x, 256.5f, goals[next].z});
                bw.write_f32(std::numeric_limits<float>::infinity());
            }
            bw.write_u8(1 | 2);
            write_color(bw, 0xFFC830);
            bw.write_u8(0);
            if (next >= 0)
                for (const char* c = goals[next].what; *c; ++c) bw.write_u8(static_cast<uint8_t>(*c));
            send(p, bw);
        }
    }

    // --- the world --------------------------------------------------------
    void world_tick() {
        const float dt = static_cast<float>(kTick);
        for (auto& pp : players) {
            if (!pp) continue;
            Player& p = *pp;
            if (p.gun.update(world_time)) {
                // Tower Defense never runs out of rounds: the reserve is
                // topped back up behind every answer, so the count the
                // packet carries never falls.
                if (tower_defense_mode()) p.gun.restock();
                send_gun_state(p);
            }
            if (!p.alive) {
                if (p.respawn_at >= 0 && world_time >= p.respawn_at) spawn(p);
                continue;
            }
            if (!p.playing()) continue;
            if (p.lane >= 0) steer_target(p);
            if (p.aim_bot) steer_aim_bot(p);
            features.steer(*this, p);
            keep_stocked(p);
            features.before_step(*this, p);
            p.input.holding_gun = p.tool == kToolWeapon;
            p.input.secondary_fire = p.secondary;
            // Light feet: every step of the store's perk is a tenth of the
            // pace the same physics runs. The client keeps its own measure
            // and is never told, so the two must agree - which they do,
            // because the numbers come from the same table.
            const float move_scale =
                1.0f + 0.1f * static_cast<float>(speed_bonus_pct(p));
            p.input.move_scale = move_scale;
            const physics::StepResult r = physics::step(phys_map, p.body, p.input, dt);
            p.input.jump = false;
            // The fallen have no fear of falling: a cliff on the map's rim is
            // a walk down, not a death.
            if (r.fall_damage > 0 && !p.zombie)
                set_hp(p, p.hp - r.fall_damage, nullptr, kFallKill, nullptr);
            if (!p.alive) continue;
            features.after_step(*this, p);
            if (p.body.pos.z > 64.0f || !finite3(p.body.pos)) kill(p, nullptr, kFallKill);
        }
        if (aim_mode()) aim_tick(dt);
        else if (tower_defense_mode()) {
            const auto th = std::chrono::steady_clock::now();
            features.step(*this);
            if (cfg.timing) tm.horde.add(ms_since(th));
            // The features' own beat (the guns first, then the core's
            // word), after the horde's, so a scan never looks at a wave
            // before the wave takes its step; then the store's word.
            const auto tt = std::chrono::steady_clock::now();
            features.tick(*this);
            if (cfg.timing) tm.turret.add(ms_since(tt));
        } else {
            tutorial_tick();
        }
        for (size_t i = 0; i < grenades.size();) {
            if (world_time >= grenades[i].explode_at) {
                const Grenade g = grenades[i];
                grenades.erase(grenades.begin() + static_cast<long>(i));
                explode(g);
            } else {
                ++i;
            }
        }
        features.settle(*this);
    }

    void explode(const Grenade& g) {
        if (g.acid) {
            if (zombies) zombies->acid_explode(g);
            return;
        }
        Player* owner = players[g.owner].get();
        if (!owner || !owner->named || owner->team != g.team || owner->spectator()) return;
        const Vec3& pos = g.pos;
        if (pos.x < 0 || pos.x > 512 || pos.y < 0 || pos.y > 512 || pos.z < 0 || pos.z > 63) return;
        // The rocket's burst pays one and a half times the grenade's:
        // the hurt on the people and the bite in the blocks both.
        const float scale = g.rocket ? 1.5f : 1.0f;
        for (auto& pp : players) {
            if (!pp || !pp->alive) continue;
            if (pp.get() != owner && pp->team == owner->team) continue;
            const float dmg = nade::blast_damage(&phys_map, pos, pp->body.pos,
                                                 scale);
            if (static_cast<int>(dmg) <= 0) continue;
            set_hp(*pp, pp->hp - static_cast<int>(dmg), owner, kGrenadeKill, &pos);
        }
        const int x = static_cast<int>(std::floor(pos.x));
        const int y = static_cast<int>(std::floor(pos.y));
        const int z = static_cast<int>(std::floor(pos.z));
        std::vector<Cell> removed;
        // The bite in the blocks: the grenade's own cube, grown by
        // the rocket's one and a half into a rounded pocket - the
        // cells out to one and a half times the cube's own corner,
        // the 5x5x5 span without its heavy corners. The 3x3x3 heart
        // rides out on the grenade's own packet (every client
        // unmakes that cube by itself); the ring the rocket adds
        // beyond it rides out one block at a time, the same word
        // the horde's spades speak.
        const float reach = scale * std::sqrt(3.0f);
        const int span = static_cast<int>(reach);
        std::vector<Cell> ring;
        for (int dx = -span; dx <= span; ++dx)
            for (int dy = -span; dy <= span; ++dy)
                for (int dz = -span; dz <= span; ++dz) {
                    const float d = std::sqrt(static_cast<float>(
                        dx * dx + dy * dy + dz * dz));
                    if (d > reach) continue;
                    const int nx = x + dx, ny = y + dy, nz = z + dz;
                    // The ring keeps the floor of the world: the
                    // bedrock is never said on the wire, for the
                    // client takes the word at face value and the
                    // map itself already holds below.
                    if (nz >= 62) continue;
                    if (core_column_cell(nx, ny, nz)) continue;  // the core holds
                    if (core_zone_cell(nx, ny, nz)) continue;  // ground too
                    const bool outside = dx < -1 || dx > 1 || dy < -1
                                         || dy > 1 || dz < -1 || dz > 1;
                    if (g.rocket && outside) {
                        if (!map.solid(nx, ny, nz)) continue;
                        ring.push_back(Cell{nx, ny, nz});
                    }
                    map.destroy_point(nx, ny, nz, &removed);
                }
        touched(removed, false);
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::BlockAction));
        bw.write_u8(static_cast<uint8_t>(owner->id));
        bw.write_u8(kGrenadeDestroy);
        bw.write_i32(x);
        bw.write_i32(y);
        bw.write_i32(z);
        broadcast(bw, true);
        for (const Cell& c : ring) {
            ByteWriter cellw;
            cellw.write_u8(static_cast<uint8_t>(PacketId::BlockAction));
            cellw.write_u8(static_cast<uint8_t>(owner->id));
            cellw.write_u8(static_cast<uint8_t>(kDestroyBlock));
            cellw.write_i32(c.x);
            cellw.write_i32(c.y);
            cellw.write_i32(c.z);
            broadcast(cellw, true);
        }
    }


    void world_update() {
        int highest = -1;
        for (int i = 0; i < kSlots; ++i)
            if (players[i] && players[i]->named) highest = i;
        if (highest < 0) return;
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::WorldUpdate));
        for (int i = 0; i <= highest; ++i) {
            const Player* p = players[i].get();
            if (p && p->named && p->playing()) {
                bw.write_vec(p->body.pos);
                bw.write_vec(p->body.ori);
            } else {
                bw.write_vec(Vec3{0, 0, 0});
                bw.write_vec(Vec3{0, 0, 0});
            }
        }
        ENetPacket* pkt = nullptr;
        for (auto& pp : players) {
            if (!pp || pp->loading || !pp->peer) continue;
            if (!pkt) pkt = make_packet(bw, false);
            enet_peer_send(pp->peer, 0, pkt);
        }
        if (pkt && pkt->referenceCount == 0) enet_packet_destroy(pkt);
    }

    // --- packets from clients ---------------------------------------------
    void on_packet(Player& p, const uint8_t* data, size_t len) {
        if (len < 1) return;
        ByteReader br(data + 1, len - 1);
        const double now = world_time;
        switch (static_cast<PacketId>(data[0])) {
            case PacketId::ExistingPlayer: on_join(p, br); break;
            case PacketId::VersionHandshakeResponse: {
                ByteWriter bw;
                bw.write_u8(static_cast<uint8_t>(PacketId::VersionGet));
                send(p, bw);
            } break;
            case PacketId::VersionResponse: {
                p.client_info = true;
                // Offered: kick reasons, Teamplay, the lights (flashlights and
                // the time of day), message types, the outfits and the smoke -
                // the smoke at its third version, whose paths draw a way in
                // whole and whose sentry guns are said over their own blocks,
                // so a client that knows them is sent neither vapour it does
                // not need nor a pillar without its works. A horde world adds
                // the pie menu on top: the wheel the middle button opens is
                // served whole, its Tower Defense page first, and a client that
                // claimed it drops the rings it ships with for the server
                // word. Anywhere else the wheel keeps its own.
                ByteWriter bw;
                bw.write_u8(static_cast<uint8_t>(PacketId::ExtensionInfo));
                bw.write_u8(tower_defense_mode() ? 8 : 5);
                if (tower_defense_mode()) {
                    bw.write_u8(static_cast<uint8_t>(proto::Extension::PieMenu));
                    bw.write_u8(1);
                }
                bw.write_u8(static_cast<uint8_t>(proto::Extension::ChatType));
                bw.write_u8(1);
                bw.write_u8(static_cast<uint8_t>(proto::Extension::Teamplay));
                bw.write_u8(1);
                bw.write_u8(static_cast<uint8_t>(proto::Extension::KickReason));
                bw.write_u8(1);
                bw.write_u8(static_cast<uint8_t>(proto::Extension::Flashlight));
                bw.write_u8(1);
                bw.write_u8(static_cast<uint8_t>(proto::Extension::DaytimeWeather));
                bw.write_u8(1);
                if (tower_defense_mode()) {
                    bw.write_u8(static_cast<uint8_t>(proto::Extension::PlayerOutfit));
                    bw.write_u8(1);
                    bw.write_u8(static_cast<uint8_t>(proto::Extension::Smoke));
                    bw.write_u8(3);   // paths that draw a way in, sentry guns over their blocks
                }
                send(p, bw);
            } break;
            case PacketId::ExtensionInfo: {
                proto::ExtensionInfoMsg m;
                if (!proto::read_extension_info(br, m)) break;
                const bool tp = m.offers(proto::Extension::Teamplay);
                if (tp && !p.ext_teamplay) {
                    ByteWriter bw;
                    bw.write_u8(static_cast<uint8_t>(PacketId::Teamplay));
                    bw.write_u8(0);                 // Config
                    bw.write_u8(1 | 2 | 4);         // team ESP, pings, compass
                    bw.write_f32(0.0f);             // north: toward y = 0
                    bw.write_f32(-1.0f);
                    send(p, bw);
                }
                p.ext_teamplay = tp;
                // The time of day first: a client that claimed it does not draw
                // the world until it knows whether it is night.
                if (m.offers(proto::Extension::DaytimeWeather)) {
                    ByteWriter sky;
                    proto::write_daytime_sky(sky, cfg.night ? proto::kMidnight : proto::kNoon);
                    send(p, sky);
                }
                const bool fl = m.offers(proto::Extension::Flashlight);
                if (fl && !p.ext_flashlight) {
                    // Whose lamps are lit, after the state the client is loading.
                    ByteWriter state;
                    proto::write_flashlight_state(state, lit_lamps());
                    if (p.loading) p.saved.push_back(state.data);
                    else send(p, state);
                }
                p.ext_flashlight = fl;
                const bool po = m.offers(proto::Extension::PlayerOutfit);
                if (po && !p.ext_outfit) {
                    // Team 1 wears the walking dead in the tower defense
                    // alone: outfit 64, which its holders draw from
                    // Models/Player/Custom as the grunts. An outfit shows at
                    // its player's next spawn, and every wave the horde
                    // raises is one. The training's targets stand on the
                    // same team number and stay in the usual parts.
                    if (tower_defense_mode()) {
                        ByteWriter outfits_bytes;
                        proto::write_team_outfit(outfits_bytes, 1, proto::kOutfitZombie);
                        // The specials already standing are said again, so a
                        // latecomer sees the true faces of the wave in progress.
                        for (auto& z : players) {
                            if (!z || !z->zombie ||
                                z->outfit == proto::kOutfitZombie)
                                continue;
                            proto::write_set_outfit(
                                outfits_bytes, static_cast<uint8_t>(z->id),
                                z->outfit);
                        }
                        if (p.loading) p.saved.push_back(outfits_bytes.data);
                        else send(p, outfits_bytes);
                    }
                }
                p.ext_outfit = po;
                // The way in's smoke, whatever phase is running: its columns
                // are sent on their own cycle the moment a smoke-claiming
                // client finishes loading, so nothing is owed on the claim.
                p.ext_smoke = m.offers(proto::Extension::Smoke);
                // The paths are the same extension's second version: a
                // client that claimed v2 draws the ways in itself, as lines,
                // and is owed the beds no more; one that claimed v1 is
                // served the vapour as it always was.
                p.ext_trail = m.version_of(proto::Extension::Smoke) >= 2;
                // The sentry guns are the same extension's third word: a
                // client that claimed v3 draws the works over the blocks
                // itself. It is told the whole set of them for the claim -
                // held for it if it is still loading - and whichever state
                // later, the same five-second whole the paths are refreshed
                // on and at once whenever it changes, so a client that
                // finished loading mid-game is never left staring at guns
                // it cannot see.
                p.ext_turrets = m.version_of(proto::Extension::Smoke) >= 3;
                if (p.ext_turrets && sentries && !sentries->turrets.empty()) {
                    ByteWriter guns;
                    proto::write_turrets(guns, sentries->turret_state_now());
                    if (p.loading) p.saved.push_back(guns.data);
                    else send(p, guns);
                }
                // The pie menu: the wheel is the server word now, so it is
                // owed at once - held with the state for a client still
                // loading the map - rings and slices whole, for a client
                // that claimed it opens the server wheel or none at all.
                p.ext_piemenu = tower_defense_mode() &&
                                m.offers(proto::Extension::PieMenu);
                if (p.ext_piemenu && shop) shop->send_pie_menu(p);
            } break;
            case PacketId::Flashlight: on_flashlight(p, br); break;
            case PacketId::Teamplay: on_teamplay(p, br); break;
            case PacketId::ChatMessage: on_chat(p, br); break;
            case PacketId::ChangeWeapon: {
                if (!p.named || !br.can_read(2)) break;
                br.read_u8();
                const int w = br.read_u8();
                if (w > 2) break;
                // A gun the store has not sold is not a gun this player may
                // hold: the rifle is always theirs, and the rest are bought
                // with Zedcreds one way or another.
                if (tower_defense_mode() && !weapon_open(p, w)) {
                    const int index = w == 1 ? 1 : 2;   // SMG, Shotgun
                    const std::string label =
                        store::kItems[static_cast<size_t>(index)].label;
                    system_chat(std::string("Buy the ") + label +
                                    " in the store first.",
                                p.id);
                    break;
                }
                set_weapon(p, w);
                ByteWriter bw;
                bw.write_u8(static_cast<uint8_t>(PacketId::ChangeWeapon));
                bw.write_u8(static_cast<uint8_t>(p.id));
                bw.write_u8(static_cast<uint8_t>(w));
                broadcast(bw, true);
                kill(p, nullptr, kClassChangeKill);
            } break;
            case PacketId::ChangeTeam: {
                if (!p.named || !br.can_read(2)) break;
                br.read_u8();
                int t = static_cast<int8_t>(br.read_u8());
                t = (t == 0 || t == 1) ? kPeople : -1;
                if (t == p.team) break;
                const bool was_spectator = p.spectator();
                p.team = t;
                ByteWriter bw;
                bw.write_u8(static_cast<uint8_t>(PacketId::ChangeTeam));
                bw.write_u8(static_cast<uint8_t>(p.id));
                bw.write_u8(static_cast<uint8_t>(static_cast<int8_t>(t)));
                broadcast(bw, true);
                if (was_spectator || !p.alive) schedule_respawn(p);
                else kill(p, nullptr, kTeamChangeKill);
            } break;
            default: break;
        }
        if (!p.alive) return;

        switch (static_cast<PacketId>(data[0])) {
            case PacketId::PositionData: {
                if (!br.can_read(12)) break;
                const Vec3 v = br.read_vec();
                if (!finite3(v)) break;
                // Taken as sent, at any rate: there is no internet between the
                // client and here.
                p.body.pos = v;
                p.body.eye = v;
            } break;
            case PacketId::OrientationData: {
                if (!br.can_read(12)) break;
                Vec3 o = br.read_vec();
                const float l = std::sqrt(o.x * o.x + o.y * o.y + o.z * o.z);
                if (!finite3(o) || l < 1e-4f) break;
                p.body.ori = Vec3{o.x / l, o.y / l, o.z / l};
            } break;
            case PacketId::InputData: {
                if (!br.can_read(2)) break;
                br.read_u8();
                uint8_t f = br.read_u8();
                p.input.mf = f & 1;
                p.input.mb = (f >> 1) & 1;
                p.input.ml = (f >> 2) & 1;
                p.input.mr = (f >> 3) & 1;
                bool jump = (f >> 4) & 1;
                if (jump && !(p.body.vel.z >= 0 && p.body.vel.z < 0.017f)) jump = false;
                p.input.jump = jump;
                const bool crouch = (f >> 5) & 1;
                if (crouch != p.body.crouching) physics::set_crouch(phys_map, p.body, crouch);
                p.input.crouch = crouch;
                p.input.sneak = (f >> 6) & 1;
                p.input.sprint = (f >> 7) & 1;
                if (!jump) f &= static_cast<uint8_t>(~0x10u);
                ByteWriter bw;
                bw.write_u8(static_cast<uint8_t>(PacketId::InputData));
                bw.write_u8(static_cast<uint8_t>(p.id));
                bw.write_u8(f);
                broadcast(bw, false, p.id, -2, false);
            } break;
            case PacketId::WeaponInput: {
                if (!br.can_read(2)) break;
                br.read_u8();
                const uint8_t f = br.read_u8();
                const bool primary = f & 1, secondary = (f >> 1) & 1;
                if (primary != p.primary && p.tool == kToolWeapon) p.gun.set_shoot(primary, now);
                if (secondary != p.secondary && secondary && p.tool == kToolBlock) {
                    p.line_start = p.body.pos;
                    p.line_started = true;
                }
                p.primary = primary;
                p.secondary = secondary;
                ByteWriter bw;
                bw.write_u8(static_cast<uint8_t>(PacketId::WeaponInput));
                bw.write_u8(static_cast<uint8_t>(p.id));
                bw.write_u8(f & 3);
                broadcast(bw, false, p.id);
            } break;
            case PacketId::WeaponReload: {
                p.gun.reload(now);
                ByteWriter bw;
                bw.write_u8(static_cast<uint8_t>(PacketId::WeaponReload));
                bw.write_u8(static_cast<uint8_t>(p.id));
                bw.write_u8(0);
                bw.write_u8(0);
                broadcast(bw, false, p.id);
            } break;
            case PacketId::HitPacket: on_hit(p, br); break;
            case PacketId::GrenadePacket: on_grenade(p, br); break;
            case PacketId::SetTool: {
                if (!br.can_read(2) || !p.named) break;
                br.read_u8();
                const int tool = br.read_u8();
                if (tool > 3) break;
                if (p.tool == kToolWeapon) p.gun.set_shoot(false, now);
                p.tool = tool;
                if (tool == kToolWeapon) p.gun.set_shoot(p.primary, now);
                ByteWriter bw;
                bw.write_u8(static_cast<uint8_t>(PacketId::SetTool));
                bw.write_u8(static_cast<uint8_t>(p.id));
                bw.write_u8(static_cast<uint8_t>(tool));
                broadcast(bw, true, p.id);
            } break;
            case PacketId::SetColor: {
                if (!br.can_read(4) || !p.named) break;
                br.read_u8();
                const uint32_t b = br.read_u8(), g = br.read_u8(), r = br.read_u8();
                p.color = b | (g << 8) | (r << 16);
                ByteWriter bw;
                bw.write_u8(static_cast<uint8_t>(PacketId::SetColor));
                bw.write_u8(static_cast<uint8_t>(p.id));
                write_color(bw, p.color);
                broadcast(bw, true, p.id);
            } break;
            case PacketId::BlockAction: on_block_action(p, br); break;
            case PacketId::BlockLine: on_block_line(p, br); break;
            default: break;
        }
    }

    void on_join(Player& p, ByteReader& br) {
        if (p.team == 0 || p.team == 1) return;   // only from limbo or spectating
        if (!br.can_read(3)) return;
        br.read_u8();
        const int team = static_cast<int8_t>(br.read_u8());
        const int weapon = br.read_u8();
        std::string name;
        if (br.can_read(1)) {
            br.read_u8();                         // tool
            if (br.can_read(7)) {
                br.read_u32();                    // kills
                br.read_u8(); br.read_u8(); br.read_u8();
                name = br.read_cstring();
            }
        }
        p.team = (team == 0 || team == 1) ? kPeople : -1;
        if (!p.named) {
            name = sanitise_name(name);
            if (name.empty()) name = "Deuce";
            std::string candidate = name;
            for (int i = 1;; ++i) {
                bool taken = false;
                for (auto& o : players) {
                    if (!o || !o->named || o.get() == &p) continue;
                    std::string a = o->name, b = candidate;
                    std::transform(a.begin(), a.end(), a.begin(), ::tolower);
                    std::transform(b.begin(), b.end(), b.begin(), ::tolower);
                    if (a == b) { taken = true; break; }
                }
                if (!taken) break;
                candidate = name + std::to_string(i);
            }
            p.name = candidate;
            p.named = true;
            log("%s joined", p.name.c_str());
        }
        set_weapon(p, weapon > 2 ? 0 : weapon);
        // The dead are announced to a newcomer as fallen, or it draws them
        // standing about.
        for (auto& o : players) {
            if (!o || o.get() == &p || !o->named || o->alive || o->spectator()) continue;
            ByteWriter bw;
            bw.write_u8(static_cast<uint8_t>(PacketId::KillAction));
            bw.write_u8(static_cast<uint8_t>(o->id));
            bw.write_u8(static_cast<uint8_t>(o->id));
            bw.write_u8(kFallKill);
            bw.write_u8(0);
            send(p, bw);
        }
        spawn(p);
        // The targets' outlines, for one who joins after they were placed.
        if (cfg.highlight_targets)
            for (auto& o : players)
                if (o && o->aim_bot && o->alive) send_mark(*o);
        // The brutes of a field in play stand flaring for the new eye
        // as well, the same colours the field wears them in.
        if (tower_defense_mode())
            for (auto& o : players)
                if (o && o->alive && o->zombie && o->brute >= 0)
                    send_mark(*o, feature::Zombies::brute_flare(o->brute), 1);
        p.pinged_step = -1;   // the tutorial's next goal, pinged again
    }

    void on_hit(Player& p, ByteReader& br) {
        if (!br.can_read(2)) return;
        const int target = br.read_u8();
        const int value = br.read_u8();
        if (target >= kSlots || !players[target] || target == p.id) return;
        Player& victim = *players[target];
        if (!victim.alive || value > kMelee) return;
        const bool melee = value == kMelee;
        int amount;
        if (melee) {
            if (p.tool != kToolSpade && p.tool != kToolWeapon) return;
            // The spade's own ladder: the reach of the swing and
            // what it does to what stands in it.
            const training::tiers::SpadeSpec& sp =
                training::tiers::kSpade[gun_tier(p, 3)];
            if (!near3(p.body.pos, victim.body.pos,
                       kMeleeDistance * sp.range))
                return;
            amount = sp.melee_damage;
        } else {
            if (p.tool != kToolWeapon || p.gun.is_empty(world_time)) return;
            // The damage bands the store sold, paid one shot at a time.
            amount =
                p.gun.spec().damage[value] + gun_damage_bonus(p, p.gun.type);
        }
        const int kill_type = melee ? kMeleeKill : value == kHead ? kHeadshotKill : kWeaponKill;
        if (victim.aim_bot) {
            // Only the run's own hits count, and only the run's targets take them.
            if (aim.phase != training::AimPhase::Running) return;
            if (!melee) {
                // A shot's pellets arrive together: one hit per shot, and one
                // headshot if any of them was.
                if (world_time - p.last_hit_at > 0.03) {
                    aim.hits += 1;
                    p.head_this_shot = false;
                }
                p.last_hit_at = world_time;
                if (value == kHead && !p.head_this_shot) {
                    aim.headshots += 1;
                    p.head_this_shot = true;
                }
            }
            if (cfg.scenario == training::Scenario::Tracking) return;  // it never falls
            if (training::one_shot(cfg.scenario)) {
                kill(victim, &p, kill_type);
                return;
            }
        }
        hit(victim, amount, &p, kill_type);
    }

    void on_grenade(Player& p, ByteReader& br) {
        if (!br.can_read(29)) return;
        br.read_u8();
        float fuse = br.read_f32();
        Vec3 pos = br.read_vec();
        Vec3 vel = br.read_vec();
        if (!std::isfinite(fuse) || !finite3(pos) || !finite3(vel)) return;
        // A fuse below zero is the wire's word for the RPG's rocket:
        // the client dressed as the rocket launcher sends it on the
        // release of its trigger, the direction in the velocity. The
        // flight is known the moment it leaves the tube - straight,
        // a block a tick - so the burst is booked now and the whole
        // room sees the same rocket fly to it.
        if (fuse < 0.0f) {
            const int rpg = store::find_item("rpg");
            if (rpg < 0 || store_level(p, rpg) < 1)
                return;   // the dress was never bought: no rocket, no spend
            if (p.grenades <= 0) return;
            p.grenades -= 1;
            if (!near3(pos, p.body.pos, 10.0f)) pos = p.body.pos;
            const float len = std::sqrt(vel.x * vel.x + vel.y * vel.y
                                       + vel.z * vel.z);
            if (len < 0.01f) return;
            const Vec3 dir{vel.x / len, vel.y / len, vel.z / len};
            const nade::RocketImpact at = nade::rocket_impact(&phys_map, pos, dir);
            grenades.push_back(Grenade{p.id, p.team, at.pos,
                                       world_time + at.t, false, true});
            ByteWriter bw;
            bw.write_u8(static_cast<uint8_t>(PacketId::GrenadePacket));
            bw.write_u8(static_cast<uint8_t>(p.id));
            bw.write_f32(-1.0f);
            bw.write_vec(pos);
            bw.write_vec(dir);
            broadcast(bw, false, p.id);
            return;
        }
        if (p.grenades <= 0) return;
        p.grenades -= 1;
        if (!near3(pos, p.body.pos, 10.0f)) pos = p.body.pos;
        fuse = std::min(fuse, 3.0f);
        Vec3 rel{vel.x - p.body.vel.x, vel.y - p.body.vel.y, vel.z - p.body.vel.z};
        const float l = std::sqrt(rel.x * rel.x + rel.y * rel.y + rel.z * rel.z);
        if (l > 2.0f) {
            rel = Vec3{rel.x / l * 2.0f, rel.y / l * 2.0f, rel.z / l * 2.0f};
            vel = Vec3{rel.x + p.body.vel.x, rel.y + p.body.vel.y, rel.z + p.body.vel.z};
        }
        // Where it goes off is known now: the same flight every client
        // simulates. The map may change under it in three seconds; pyspades'
        // moving object would see that and this does not, which costs a
        // grenade landing on a block somebody dug out mid-flight.
        const nade::Impact at = nade::simulate(&phys_map, pos, vel, std::max(fuse, 0.0f));
        grenades.push_back(Grenade{p.id, p.team, at.pos, world_time + std::max(fuse, 0.0f)});
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::GrenadePacket));
        bw.write_u8(static_cast<uint8_t>(p.id));
        bw.write_f32(fuse);
        bw.write_vec(pos);
        bw.write_vec(vel);
        broadcast(bw, false, p.id);
    }

    void on_block_action(Player& p, ByteReader& br) {
        if (!br.can_read(14)) return;
        br.read_u8();
        const int value = br.read_u8();
        const proto::IVec3 c = br.read_ivec();
        const int x = c.x, y = c.y, z = c.z;
        if (value == kGrenadeDestroy || value > kGrenadeDestroy) return;
        if (z >= 62 || !VoxelMap::valid(x, y, z)) return;
        const Vec3& pos = p.body.pos;
        auto within = [&](float d) {
            return std::fabs(pos.x - x) < d && std::fabs(pos.y - y) < d && std::fabs(pos.z - z) < d;
        };
        if (value == kBuildBlock) {
            // The marker's ground is off the builders: the refusal
            // spends no block, the same word the seal veto speaks.
            if (core_zone_cell(x, y, z)) {
                system_chat("The core's ground takes no brick.", p.id);
                return;
            }
            // Tower Defense spends no block: the range stands its
            // builders in a standing fifty, refilled without a word.
            p.blocks -= tower_defense_mode() ? 0 : 1;
            if (p.blocks < -kBuildTolerance || !within(kMaxBlockDistance)) return;
            if (horde && !horde->can_build(x, y, z)) {
                // a refusal spends no block
                p.blocks += tower_defense_mode() ? 0 : 1;
                system_chat("That block would seal the last way in.", p.id);
                return;
            }
            if (!map.build_point(x, y, z, p.color | 0x7F000000u)) return;
            touched({Cell{x, y, z}}, true);
        } else {
            if (p.tool == kToolWeapon && p.gun.is_empty(world_time)) return;
            if (!map.solid(x, y, z)) return;
            if (core_column_cell(x, y, z)) {
                system_chat("The core cannot be torn down.", p.id);
                return;
            }
            if (core_zone_cell(x, y, z)) {
                system_chat("The core's ground takes no spade.", p.id);
                return;
            }
            if (p.tool == kToolSpade &&
                !within(kMaxDigDistance *
                        training::tiers::kSpade[gun_tier(p, 3)].range))
                return;
            std::vector<Cell> removed;
            if (value == kDestroyBlock) {
                if (map.destroy_point(x, y, z, &removed)) p.blocks = std::min(50, p.blocks + 1);
            } else {
                map.destroy_point(x, y, z, &removed);
                map.destroy_point(x, y, z + 1, &removed);
                map.destroy_point(x, y, z - 1, &removed);
            }
            touched(removed, false);
        }
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::BlockAction));
        bw.write_u8(static_cast<uint8_t>(p.id));
        bw.write_u8(static_cast<uint8_t>(value));
        bw.write_i32(x);
        bw.write_i32(y);
        bw.write_i32(z);
        broadcast(bw, true);
    }

    void on_block_line(Player& p, ByteReader& br) {
        if (!br.can_read(25) || !p.line_started) return;
        br.read_u8();
        const proto::IVec3 a = br.read_ivec();
        const proto::IVec3 b = br.read_ivec();
        if (!VoxelMap::valid(a.x, a.y, a.z) || !VoxelMap::valid(b.x, b.y, b.z)) return;
        auto within = [](const Vec3& v, const proto::IVec3& c) {
            return std::fabs(v.x - c.x) < kMaxBlockDistance && std::fabs(v.y - c.y) < kMaxBlockDistance &&
                   std::fabs(v.z - c.z) < kMaxBlockDistance;
        };
        if (!within(p.body.pos, b) || !within(p.line_start, a)) return;
        if (!map.has_neighbors(a.x, a.y, a.z) || !map.has_neighbors(b.x, b.y, b.z)) return;
        const std::vector<Cell> pts = cube_line(a.x, a.y, a.z, b.x, b.y, b.z);
        if (pts.empty() || static_cast<int>(pts.size()) > p.blocks + kBuildTolerance) return;
        // The veto asks once for the whole line, its columns together,
        // where the old word asked a walk a cell: a long line was a
        // stall the client's timeout read as a server gone quiet, and
        // bricks that seal together what none seals alone slipped the
        // ask a cell never caught.
        std::vector<std::pair<int, int>> columns;
        for (const Cell& c : pts) {
            if (map.solid(c.x, c.y, c.z)) continue;
            // The marker's ground is off the builders here too: a
            // line that crosses it is refused whole, the same word
            // the seal veto speaks for a line.
            if (core_zone_cell(c.x, c.y, c.z)) {
                system_chat("The core's ground takes no brick.", p.id);
                return;
            }
            columns.emplace_back(c.x, c.y);
        }
        if (horde && !horde->can_build_line(columns)) {
            system_chat("That line would seal the last way in.", p.id);
            return;   // a refusal spends no block and builds no brick
        }
        std::vector<Cell> built;
        for (const Cell& c : pts) {
            if (map.solid(c.x, c.y, c.z)) continue;
            if (!map.build_point(c.x, c.y, c.z, p.color | 0x7F000000u)) break;
            built.push_back(c);
        }
        touched(built, true);
        // A line of blocks spends none on the Tower Defense range either.
        p.blocks -= tower_defense_mode() ? 0 : static_cast<int>(pts.size());
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::BlockLine));
        bw.write_u8(static_cast<uint8_t>(p.id));
        bw.write_ivec(a.x, a.y, a.z);
        bw.write_ivec(b.x, b.y, b.z);
        broadcast(bw, true);
    }

    // The pointing slices land as this: the aimed place in three numbers
    // the client filled in for the %h of its own, then the words. The word
    // is parsed back into a ping, in the colour of the team that said it,
    // in the world and on the minimap alike, at the pace the ping button
    // keeps: kPingInterval between the marks, whatever said them.
    void ping_mark_command(Player& p, const std::string& text) {
        if (!p.alive || !p.playing()) return;
        if (world_time - p.last_ping < kPingInterval) return;
        std::vector<double> ns;
        // The word is kept as it was said, case and all: the numbers parse
        // the same whatever their case, and the words of the reason are
        // the words the wheel drew.
        const std::string cut = trimmed(text.substr(9));
        size_t from = 0;
        for (;;) {
            const size_t sp = cut.find(' ', from);
            const std::string one = sp == std::string::npos
                                        ? cut.substr(from)
                                        : cut.substr(from, sp - from);
            if (!one.empty()) ns.push_back(std::strtod(one.c_str(), nullptr));
            if (ns.size() == 3) break;
            if (sp == std::string::npos) break;
            from = sp + 1;
        }
        std::string reason = "";
        if (ns.size() == 3) {
            const size_t sp = cut.find(' ', from);
            reason = sp == std::string::npos ? "" : cut.substr(sp + 1);
        }
        const bool bad = ns.size() < 3 || std::isnan(ns[0]) ||
                          std::isnan(ns[1]) || std::isnan(ns[2]);
        if (bad || ns[0] < 0.0 || ns[0] > 512.0 || ns[1] < 0.0 ||
            ns[1] > 512.0 || ns[2] < 0.0 || ns[2] > 64.0) {
            system_chat("usage: /pingmark x y z <what to say>", p.id);
            return;
        }
        p.last_ping = world_time;
        if (reason.size() > proto::kTeamplayReasonMax)
            reason.resize(proto::kTeamplayReasonMax);
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::Teamplay));
        bw.write_u8(1);               // Ping
        bw.write_u8(static_cast<uint8_t>(p.id));
        bw.write_vec(Vec3{static_cast<float>(ns[0]), static_cast<float>(ns[1]),
                          static_cast<float>(ns[2])});
        bw.write_f32(kPingDuration);
        bw.write_u8(1 | 2);           // in the world and on the minimap
        write_color(bw, p.team == 0 ? 0x3070FF : 0x30E040);
        bw.write_u8(0);
        for (char ch : reason) bw.write_u8(static_cast<uint8_t>(ch));
        for (auto& o : players) {
            if (!o || o->loading || !o->ext_teamplay || o->team != p.team)
                continue;
            send(*o, bw);
        }
    }

    // The word said to the one player alone: "/pm #N words", the aimed
    // player the client names for the %p of its own. The words are spoken
    // as the sender team read, to the named player only - the same line
    // the team reads, word for word, minus everybody else.
    void pm_command(Player& p, const std::string& text) {
        const std::string rest = trimmed(text.substr(3));
        size_t digits = 0;
        if (digits < rest.size() && rest[digits] == '#') ++digits;
        const size_t start = digits;
        while (digits < rest.size() && rest[digits] >= '0' &&
               rest[digits] <= '9')
            ++digits;
        if (digits == start || digits >= rest.size() || rest[digits] != ' ') {
            system_chat("usage: /pm <player> <message>", p.id);
            return;
        }
        int dest = 0;
        for (size_t i = start; i < digits; ++i)
            dest = dest * 10 + (rest[i] - '0');
        if (dest < 0 || dest >= kSlots || !players[dest] ||
            !players[dest]->named) {
            system_chat("No such player to tell.", p.id);
            return;
        }
        const std::string message = trimmed(rest.substr(digits + 1));
        if (message.empty()) {
            system_chat("usage: /pm <player> <message>", p.id);
            return;
        }
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::ChatMessage));
        bw.write_u8(static_cast<uint8_t>(p.id));
        bw.write_u8(1);               // the team read, to the one alone
        bw.write_cstring(message);
        send(*players[dest], bw);
    }

    void on_chat(Player& p, ByteReader& br) {
        if (!p.named || !br.can_read(2)) return;
        br.read_u8();
        const int type = br.read_u8();
        std::string text;
        while (br.can_read(1)) {
            const char ch = static_cast<char>(br.read_u8());
            if (ch == 0) break;
            text.push_back(ch == '\r' || ch == '\n' ? ' ' : ch);
        }
        if (text.size() > 108) text.resize(108);
        if (!text.empty() && text[0] == '/') {
            if (features.chat(*this, p.id, text)) {
                // a feature answered it (Feature.h)
            } else if (text == "/kill" && p.alive) kill(p, nullptr, kFallKill);
            else if (text == "/restart" && aim_mode()) {
                reset_run();
                if (p.alive) spawn(p);
            } else if (tower_defense_mode() &&
                       text.rfind("/dosh", 0) == 0) {
                dosh_command(p, text);
            }
            else if (text.rfind("/pingmark", 0) == 0)
                ping_mark_command(p, text);
            else if (text.rfind("/pm", 0) == 0)
                pm_command(p, text);
            else if (tower_defense_mode() &&
                       (text == "/va" || text == "/mapadvance")) {
                map_advance_command(p);
            } else if (tower_defense_mode())
                system_chat("Commands here: /clearwave, /dosh, /kill, "
                            "/turret, /core, /money, /va, /brute, /buy",
                            p.id);
            else system_chat(aim_mode() ? "Commands here: /restart, /kill"
                                        : "Commands here: /kill", p.id);
            return;
        }
        const bool all = type == static_cast<int>(proto::ChatType::All);
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::ChatMessage));
        bw.write_u8(static_cast<uint8_t>(p.id));
        bw.write_u8(all ? 0 : 1);
        bw.write_cstring(text);
        broadcast(bw, false, -1, all ? -2 : p.team);
    }

    // --- lamps (Flashlight, extension 0x32) --------------------------------
    std::vector<bool> lit_lamps() const {
        std::vector<bool> lit(kSlots, false);
        for (const auto& pp : players)
            if (pp && pp->lamp) lit[static_cast<size_t>(pp->id)] = true;
        return lit;
    }
    // To everybody who claimed the extension, the switcher too: that echo is
    // what lights it. Saved for a client still loading, which applies it once
    // its world exists.
    void send_lamp(const Player& owner) {
        ByteWriter bw;
        proto::write_flashlight_light(bw, static_cast<uint8_t>(owner.id), owner.lamp);
        for (auto& pp : players) {
            if (!pp || !pp->ext_flashlight) continue;
            if (pp->loading) pp->saved.push_back(bw.data);
            else send(*pp, bw);
        }
    }
    void on_flashlight(Player& p, ByteReader& br) {
        proto::FlashlightMsg m;
        if (!p.ext_flashlight || !proto::read_flashlight(br, m)) return;
        if (m.sub != proto::FlashlightSub::Light) return;   // the rest are ours to send
        // The dead and the spectators carry no lamp; Kill Action puts one out.
        if (!p.alive || p.spectator()) return;
        if (p.lamp == m.on) return;
        p.lamp = m.on;
        send_lamp(p);
    }

    // Teamplay ping (sub 1), client to server: relayed to every teammate that
    // claimed the extension, the sender filled in by us.
    void on_teamplay(Player& p, ByteReader& br) {
        if (!br.can_read(1) || br.read_u8() != 1) return;
        if (!p.alive || !p.playing()) return;
        if (!br.can_read(21)) return;
        br.read_u8();                 // sender: ours to fill
        const Vec3 at = br.read_vec();
        br.read_f32();
        br.read_u8();
        br.read_u8(); br.read_u8(); br.read_u8();
        br.read_u8();
        std::string reason;
        while (br.can_read(1) && reason.size() < proto::kTeamplayReasonMax)
            reason.push_back(static_cast<char>(br.read_u8()));
        if (!finite3(at) || at.x < 0 || at.x > 512 || at.y < 0 || at.y > 512 || at.z < 0 || at.z > 64) return;
        if (world_time - p.last_ping < kPingInterval) return;
        p.last_ping = world_time;
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::Teamplay));
        bw.write_u8(1);
        bw.write_u8(static_cast<uint8_t>(p.id));
        bw.write_vec(at);
        bw.write_f32(kPingDuration);
        bw.write_u8(0);
        write_color(bw, p.team == 0 ? 0x3070FF : 0x30E040);
        bw.write_u8(0);
        for (char ch : reason) bw.write_u8(static_cast<uint8_t>(ch));
        for (auto& o : players) {
            if (!o || o->loading || !o->ext_teamplay || o->team != p.team) continue;
            send(*o, bw);
        }
    }

    // --- the loop ---------------------------------------------------------
    void pump(int wait_ms) {
        const auto pass0 = std::chrono::steady_clock::now();
        ENetEvent ev;
        auto take = [&]() {
            switch (ev.type) {
                case ENET_EVENT_TYPE_CONNECT: on_connect(ev.peer, ev.data); break;
                case ENET_EVENT_TYPE_DISCONNECT:
                    if (ev.peer->data) on_disconnect(*static_cast<Player*>(ev.peer->data));
                    ev.peer->data = nullptr;
                    break;
                case ENET_EVENT_TYPE_RECEIVE:
                    if (ev.peer->data)
                        on_packet(*static_cast<Player*>(ev.peer->data), ev.packet->data, ev.packet->dataLength);
                    enet_packet_destroy(ev.packet);
                    break;
                default: break;
            }
        };
        // Read until the socket is empty: ENet reads at most 256 datagrams a
        // service, and a full read means there may be more.
        uint32_t read_before = host->totalReceivedPackets;
        int r = enet_host_service(host, &ev, static_cast<enet_uint32>(std::max(wait_ms, 0)));
        for (int round = 1;; ++round) {
            while (r > 0) {
                take();
                r = enet_host_check_events(host, &ev);
            }
            if (r < 0 || host->totalReceivedPackets - read_before < 256 || round >= 16) break;
            read_before = host->totalReceivedPackets;
            r = enet_host_service(host, &ev, 0);
        }
        if (cfg.timing) tm.read.add(ms_since(pass0));
        serve_maps();
        chunk_budget = 24;
        for (auto& pp : players)
            if (pp && pp->loading) continue_map(*pp);
        const double t = now_sec();
        int ticks = 0;
        while (t - world_time > kTick && ticks < 30) {
            world_time += kTick;
            const auto tw = std::chrono::steady_clock::now();
            world_tick();
            if (cfg.timing) tm.tick.add(ms_since(tw));
            ++ticks;
        }
        if (cfg.timing) {
            tm.ticks += ticks;
            if (ticks > tm.max_ticks_in_pass) tm.max_ticks_in_pass = ticks;
        }
        if (t - world_time > 1.0) world_time = t;   // a stall: do not try to catch up
        const double period = 1.0 / std::max(1, cfg.update_rate);
        if (t >= next_network) {
            // Behind by more than a period (a stall): start again from now.
            next_network = t - next_network > period ? t + period : next_network + period;
            const auto tu = std::chrono::steady_clock::now();
            world_update();
            if (cfg.timing) tm.update.add(ms_since(tu));
        }
        const auto tf = std::chrono::steady_clock::now();
        enet_host_flush(host);
        if (cfg.timing) {
            tm.flush.add(ms_since(tf));
            tm.pass.add(ms_since(pass0));
            timing_report();
        }
    }

    void timing_report() {
        const double wall = ms_since(tm.wall0);
        if (wall < 10000.0) return;
        const double cpu = thread_cpu_ms();
        auto s = [](const TimeStat& t, char* out, size_t cap) {
            std::snprintf(out, cap, "%.2f/%.2f", t.n ? t.total / t.n : 0.0, t.mx);
        };
        char pass[32], read[32], tick[32], horde[32], turret[32], upd[32], fl[32], late[32];
        s(tm.pass, pass, sizeof pass);
        s(tm.read, read, sizeof read);
        s(tm.tick, tick, sizeof tick);
        s(tm.horde, horde, sizeof horde);
        s(tm.turret, turret, sizeof turret);
        s(tm.update, upd, sizeof upd);
        s(tm.flush, fl, sizeof fl);
        s(tm.late, late, sizeof late);
        int core = -1;
#if defined(__linux__)
        core = sched_getcpu();
#endif
        int zombies = 0;
        for (auto& pp : players)
            if (pp && pp->zombie && pp->alive) ++zombies;
        log("timing (avg/max ms) passes=%ld pass %s read %s | ticks=%ld (max %ld in a pass) "
            "tick %s horde %s turret %s | update n=%ld %s flush %s late %s | "
            "packets made %ld, %.1f KB | cpu %.1f%% core %d zombies %d",
            tm.pass.n, pass, read, tm.ticks, tm.max_ticks_in_pass, tick, horde, turret,
            tm.update.n, upd, fl, late, g_packets_made, g_bytes_made / 1024.0,
            wall > 0 ? 100.0 * (cpu - tm.cpu0) / wall : 0.0, core, zombies);
        tm = Timing();
        tm.cpu0 = cpu;
        g_packets_made = g_bytes_made = 0;
    }
};

// ---------------------------------------------------------------------------

Server::Server(const HostConfig& cfg) : impl_(std::make_unique<Impl>()) { impl_->cfg = cfg; }

Server::~Server() {
    if (impl_->host) {
        for (auto& p : impl_->players)
            if (p && p->peer) enet_peer_disconnect_now(p->peer, 5);
        enet_host_destroy(impl_->host);
    }
    if (impl_->map_job.joinable()) impl_->map_job.join();
    if (impl_->enet_up) enet_deinitialize();
}

bool Server::start(std::string& err) {
    Impl& s = *impl_;
    // WSAStartup on Windows, nothing elsewhere. It counts, so the server's own
    // call and the game's do not undo each other.
    if (enet_initialize() != 0) { err = "cannot start networking"; return false; }
    s.enet_up = true;
    if (s.cfg.timing) horde::Horde::enable_timing(s.cfg.log);
    std::string map_err;
    if (!s.load_map(map_err)) { err = map_err; return false; }
    if (s.aim_mode()) {
        s.aim.scenario = s.cfg.scenario;
        s.add_aim_bots();
    } else if (s.tower_defense_mode()) {
        // The corners of the map are the spawns, the middle the core; the map
        // is flat open land everywhere outside the course's corridor. On a
        // .vxl of coastline the cells the settings ask for can be at sea, so
        // each is walked in to the nearest land.
        // The map's own settings, when they named the core's cell, outrank
        // the settings' word: a shipped course knows where its towns stand,
        // whatever a setting the player never touched would have it at.
        if (s.map_core_x >= 0) {
            s.cfg.core_x = s.map_core_x;
            s.cfg.core_y = s.map_core_y;
        }
        s.horde_cfg.core_x = s.cfg.core_x;
        s.horde_cfg.core_y = s.cfg.core_y;
        // The waves deal their own quarters this side: every wave redraws
        // the asked-for centres round the town, spread even and shuffled,
        // so no colour keeps the same corner game long. (The Horde's own
        // default stays the settings' fixed quarters - its tests read
        // them deterministically.) A map that named its spawn sites is
        // spared the dealing: the named ground stands, wave after wave,
        // and each wave draws the fronts it opens from the named pool
        // by lot.
        s.horde_cfg.roam_spawns = true;
        // The map that named the core's foot layer is trusted as it
        // stands: the walk to land would drag the core of a room in the
        // hill out to the surface, the one thing its z exists to prevent.
        if (s.map_core_z < 1 || s.map_core_z > 62)
            s.nearest_land(s.horde_cfg.core_x, s.horde_cfg.core_y);
        // The sites the map named are the whole pool the fronts come
        // from, in the file order, and the wave that opens fewer
        // fronts than the pool holds draws them by lot. A site that
        // named its ground layer is trusted as it stands, the walk to
        // land spared it like the core of the room inside the hill; a
        // site that named none walks to the nearest land, as ever.
        const size_t named_sites = s.map_spawn_x.size();
        if (named_sites > 0) {
            int sites = static_cast<int>(named_sites);
            if (sites > horde::Config::kSpawnSites)
                sites = horde::Config::kSpawnSites;
            s.horde_cfg.spawn_named = true;
            s.horde_cfg.spawn_count = sites;
            for (int k = 0; k < sites; ++k) {
                int x = s.map_spawn_x[static_cast<size_t>(k)];
                int y = s.map_spawn_y[static_cast<size_t>(k)];
                int z = s.map_spawn_z[static_cast<size_t>(k)];
                if (x < 2) x = 2;
                if (y < 2) y = 2;
                if (x > 509) x = 509;
                if (y > 509) y = 509;
                if (z < 1 || z > 62) z = -1;
                if (z < 0) s.nearest_land(x, y);
                s.horde_cfg.spawn_x[k] = x;
                s.horde_cfg.spawn_y[k] = y;
                s.horde_cfg.spawn_z[k] = z;
            }
        } else {
            for (int k = 0; k < horde::Config::kSpawnSites; ++k) {
                int x = s.horde_cfg.spawn_x[k], y = s.horde_cfg.spawn_y[k];
                s.nearest_land(x, y);
                s.horde_cfg.spawn_x[k] = x;
                s.horde_cfg.spawn_y[k] = y;
            }
        }
        // The host's own word for the guns' tables, when it wrote one:
        // towerdefense.toml in the directory the server runs in, seen
        // again at every start of a tower defense world.
        // Tower defense's features: the money, the record book the game
        // keeps for it, the sentry guns and the core.
        s.econ = &s.features.add<feature::Economy>();
        s.scores = &s.features.add<feature::ScoreBook>(s.score_name_of());
        s.scores->read = s.cfg.read_scores;
        s.scores->write = s.cfg.write_scores;
        // The guns before the core: each tick they say their word to
        // the clients in this order.
        s.sentries = &s.features.add<feature::Turrets>(s);
        s.zone = &s.features.add<feature::ObjectiveZone>(s);
        // The store last: its word to the clients follows the guns' and the
        // core's each tick.
        s.shop = &s.features.add<feature::Shop>(s);
        s.waves = &s.features.add<feature::Waves>(s);
        s.zombies = &s.features.add<feature::Zombies>(s);
        s.load_turrets_tuning();
        // The store's words for its prices, from the same file the pak
        // ships: what the shelf says is what the purse pays.
        s.shop->load_store_items_txt(s.cfg.store_items);
        s.zone->build_core_column();
        s.map.to_solid_map(s.phys_map);
        s.horde = std::make_unique<horde::Horde>(s.phys_map, s.horde_cfg);
    } else {
        s.add_targets();
        s.bot_count = training::kLaneCount;
    }
    s.map_cache = std::make_shared<const std::vector<uint8_t>>(s.map.save_compressed());
    s.cache_rev = s.map_rev;
    ENetAddress addr;
    enet_address_set_host(&addr, "127.0.0.1");
    addr.port = s.cfg.port;
    s.host = enet_host_create(&addr, s.cfg.max_players + 2, 1, 0, 0);
    if (!s.host) {
        err = "cannot listen on 127.0.0.1:" + std::to_string(s.cfg.port) + " (is something already using it?)";
        return false;
    }
    // The range coder on the way in only. Clients compress what they send and
    // flag it, so it has to be decoded; what the server sends goes plain,
    // which every ENet peer reads, and over loopback the coder saves nothing.
    {
        ENetCompressor inbound{};
        inbound.context = enet_range_coder_create();
        inbound.decompress = enet_range_coder_decompress;
        inbound.destroy = enet_range_coder_destroy;
        if (inbound.context) enet_host_compress(s.host, &inbound);
        else enet_host_compress_with_range_coder(s.host);
    }
    s.world_time = now_sec();
    s.next_network = s.world_time;
    if (s.horde) {
        s.horde->restart(s.world_time);
        s.system_chat("Build while it is quiet: the first wave comes in twenty seconds.");
        s.features.start(s);
        if (s.scores && s.scores->best() > 0) {
            char page[96];
            std::snprintf(page, sizeof page,
                          "The record book holds wave %d on this map.",
                          s.scores->best());
            s.system_chat(page);
        }
    }
    s.log("training course on 127.0.0.1:%u, %d world updates a second",
          static_cast<unsigned>(s.cfg.port), s.cfg.update_rate);
    return true;
}

void Server::pump(int wait_ms) { impl_->pump(wait_ms); }

void Server::run(const std::atomic<bool>& stop) {
    // A fixed cycle: take everything that has arrived, run the world, send
    // once. On Windows a sleep lasts a multiple of the system timer, 15.6ms
    // unless somebody asks for finer, which would halve the world updates:
    // this asks for 1ms for as long as the server runs.
#ifdef _WIN32
    timeBeginPeriod(1);
    struct EndPeriod { ~EndPeriod() { timeEndPeriod(1); } } end_period;
#endif
    const double cycle = 1.0 / std::max(120, impl_->cfg.update_rate);
    auto next = std::chrono::steady_clock::now();
    const auto step = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::duration<double>(cycle));
    while (!stop.load(std::memory_order_relaxed)) {
        impl_->pump(0);
        next += step;
        const auto now = std::chrono::steady_clock::now();
        if (next < now) {
            next = now;   // behind: do not try to catch up
        } else {
            std::this_thread::sleep_until(next);
            if (impl_->cfg.timing)
                impl_->tm.late.add(ms_since(next));   // the wake-up's lateness
        }
    }
}

int Server::player_count() const {
    int n = 0;
    for (auto& p : impl_->players)
        if (p && p->named) ++n;
    return n;
}
int Server::player_hp(int id) const {
    if (id < 0 || id >= kSlots || !impl_->players[id] || !impl_->players[id]->alive) return -1;
    return impl_->players[id]->hp;
}
bool Server::player_alive(int id) const { return player_hp(id) > 0; }
int Server::player_team(int id) const {
    if (id < 0 || id >= kSlots || !impl_->players[id]) return -2;
    return impl_->players[id]->team;
}
bool Server::player_position(int id, float& x, float& y, float& z) const {
    if (id < 0 || id >= kSlots || !impl_->players[id] || !impl_->players[id]->alive) return false;
    const Vec3& p = impl_->players[id]->body.pos;
    x = p.x, y = p.y, z = p.z;
    return true;
}
bool Server::map_solid(int x, int y, int z) const {
    return VoxelMap::valid(x, y, z) && impl_->map.solid(x, y, z);
}

}  // namespace host

