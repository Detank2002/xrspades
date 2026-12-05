#include "Waves.h"

#include "Bosses.h"
#include "ObjectiveZone.h"

namespace host {
namespace feature {

// /clearwave: the test bench's broom, and a cheat for the record book.
bool Waves::on_chat(Host&, int player, const std::string& text) {
    if (text.rfind("/difficulty", 0) == 0) {
        difficulty_command(player, text);
        return true;
    }
    if (text != "/clearwave") return false;
    if (w.scores) w.scores->foul(w);
    clear_wave();
    return true;
}

// Where a wave comes from, while it comes: the same ping the tutorial's
// goals use, re-sent for a corner every few seconds it still streams -
// one marker at the pack's spawn, held long enough to be walked to,
// renewed so a client mid-load still sees it once it lands. A client
// keeps a ping a player-id, so a front's ping goes out under an id of
// its own - the ten fronts' ids, the corners counted off the tenth
// player-slot - or a second front's marker would wipe the first's
// off the map. The ping wears its front's own colour, the one its
// trail sleeps on too: the marker names the front that its vapour
// pours out of.
void Waves::ping_wave_spawn(const horde::SpawnAt& s) {
    ByteWriter bw;
    bw.write_u8(static_cast<uint8_t>(PacketId::Teamplay));
    bw.write_u8(1);
    bw.write_u8(static_cast<uint8_t>(245 + s.corner));   // this front's own ping id
    bw.write_vec(Vec3{static_cast<float>(s.x) + 0.5f, static_cast<float>(s.y) + 0.5f,
                      static_cast<float>(s.z) - 1.0f});
    bw.write_f32(20.0f);
    bw.write_u8(1 | 2);
    w.write_color(bw, kFrontColour[s.corner]);
    bw.write_u8(0);
    const char* text = "The wave comes from here";
    for (const char* c = text; *c; ++c) bw.write_u8(static_cast<uint8_t>(*c));
    for (auto& o : w.players)
        if (o && o->peer && !o->loading && o->ext_teamplay && o->playing()) w.send(*o, bw);
}

// The ways in, one a front: the reading the vapour stands on - the
// traced route of every front the coming wave walks on, each such
// reading from its front's own place. While the wave walks, a
// front's reading begins at the feet of that front's own pack head -
// its leader that has come nearest the core, on the ground it
// stands on: with every beat the trail is re-said from where the
// pack has got to, the part behind said no more, and the vapour the
// leader has already crossed thins out on its own - the trail looks
// less like a plan drawn ahead of time and more like a thing
// pouring out of the walker's own feet, live. A front whose pack
// has not raised a walker yet - or has none left standing - is read
// from its anchor instead, so the way in is said whole while it
// waits; and whichever end it is read from, the sealed way in goes
// to the spade's own reading, painted the same, that the defenders
// see where the fences will be gnawed. Nothing when no front
// anchors.
bool Waves::route_reading(std::vector<FrontRead>& fronts) {
    fronts.clear();
    if (!w.horde) return false;
    // The wave whose ways in are watched: the one walking now, or the
    // next one when the world waits for it.
    const bool walking = w.horde->phase() == horde::Phase::Wave;
    const int wave = walking ? w.horde->wave() : w.horde->wave() + 1;
    const int nf = w.horde->wave_fronts(wave);
    for (int r = 0; r < nf; ++r) {
        const int corner = w.horde->ranked_corner(r);
        FrontRead fr;
        fr.corner = corner;
        int sx = 0, sy = 0;
        bool have_start = false;
        if (walking) {
            // This pack's own head: the nearest to the core of the
            // leaders its corner raised, on the ground it stands on.
            const Player* head = nullptr;
            int head_fd = -1;
            for (auto& q : w.players) {
                if (!q || !q->zombie || !q->alive || q->ahead_id >= 0) continue;
                if (q->spawn_corner != corner) continue;
                if (q->body.airborne) continue;    // no print is set in the air
                const int qx = static_cast<int>(std::floor(q->body.pos.x));
                const int qy = static_cast<int>(std::floor(q->body.pos.y));
                const int qz = static_cast<int>(std::floor(q->body.pos.z + 2.25f));
                const int fd = w.horde->distance(qx, qy, qz);
                if (fd < 0 || (head != nullptr && fd >= head_fd)) continue;
                head = q.get();
                head_fd = fd;
            }
            if (head != nullptr) {
                sx = static_cast<int>(std::floor(head->body.pos.x));
                sy = static_cast<int>(std::floor(head->body.pos.y));
                have_start = true;
            }
        }
        if (!have_start && !w.horde->corner_anchor(corner, sx, sy)) continue;
        if (!w.horde->trace_route(sx, sy, fr.cells) && w.horde_cfg.dig)
            w.horde->trace_dig(sx, sy, fr.cells);   // the sealed way in: over the walls it will take down
        // The doorstep trimmed: the core's own column is where the
        // way ends, not a tread of it. A line drawn onto the
        // pillar's own edge wavered with every re-say of the
        // marker it hung from, a jitter at the very door; the way
        // in stops one block short instead, on the ground the
        // walk itself stands on there - and the door it names is
        // read as well from a steady line as from a wavering one.
        while (!fr.cells.empty() &&
               fr.cells.back().x == w.horde_cfg.core_x &&
               fr.cells.back().y == w.horde_cfg.core_y)
            fr.cells.pop_back();
        if (fr.cells.empty()) continue;
        fronts.push_back(std::move(fr));
    }
    return !fronts.empty();
}

// The ways in, said as heavy vapour for the clients that know no
// other word for them - a bed of it laid along each front's reading, one bed every
// couple of treads so a trail reads unbroken from where it is
// walked to the core's doorstep, over the dressed ground and across
// the world's bed alike - the legs walk the bedrock as freely as any
// ground, and no wave crosses unwarned. A client that claimed the
// smoke's second version is handed the way as a path instead, drawn
// by itself, and owes these beds nothing. Each bed sits at its
// tread's floor, a cloud hardly a block across that pools rather
// than climbs, kept coming for its whole stay so the bed stays
// fresh. Every front owns a band of ids of its own - a bed's id is
// its place in its front's band, the bands stacked one a front - so
// a resend lays its vapour over the old in place, and a reading
// that no longer walks a place simply stops saying it: the vapour
// hung there thins out on its own, no clearing sweep to keep a
// stale way in on the air. The bands are the client's own budget of
// bed ids split across the fronts the blink says: one front on the
// ground takes the whole of it and its trail runs its full length,
// while a ten-front wave takes it ten ways and each trail holds
// only so many beds - and either way a trail trimmed short keeps
// the end the defence reads, the treads by the core, dropping the
// far end; what the trail drops, its ping at the site still says.
// Within a band the ids count from the doorstep outwards, so the
// beds nearest the core keep their ids while a walking trail grows
// shorter behind its advancing head. A bed is laid a tread, one
// tread one cloud - the full pour, twice the spread: a trail that
// reads as one unbroken ribbon of its colour, not beads on a
// string. A trail wears its front's own colour, held solid the
// whole way: the colour names the front, its ping the same; the one
// marker a defender cannot mistake for smoke of their own.
// Sound it carries none: a line of hisses is a racket, not a marker.
void Waves::smoke_route(const std::vector<FrontRead>& fronts) {
    if (fronts.empty()) return;
    constexpr int kStride = 1;          // a bed a tread: the full pour, twice the spread
    // forty beds of it held off the top: the acid's ten, the
    // healer's thirty
    constexpr int kBeds = 214;
    constexpr uint16_t kStay = 7;       // 0.7 s it keeps coming: the heavier pour, one blink's worth and a little over
    constexpr uint8_t kThins = 2;       // 0.2 s the last of it takes to go: it leaves like it settles, slowly
    const int per = kBeds / static_cast<int>(fronts.size());   // the budget, split across the fronts the blink says
    for (size_t f = 0; f < fronts.size(); ++f) {
        const FrontRead& fr = fronts[f];
        const uint32_t rgb = kFrontColour[fr.corner];
        const uint8_t r = static_cast<uint8_t>((rgb >> 16) & 0xFFu),
                      g = static_cast<uint8_t>((rgb >> 8) & 0xFFu),
                      b = static_cast<uint8_t>(rgb & 0xFFu);
        const int band = static_cast<int>(f) * per;
        const std::vector<horde::RouteCell>& cells = fr.cells;
        int bed = 0;
        // The doorstep's tread first, then one outwards - the ids of
        // the band count from the core, so the beds the defence
        // watches keep their ids blink to blink.
        for (size_t k = 0; k < cells.size(); ++k) {
            if (k % kStride != 0 && k + 1 != cells.size()) continue;  // the last tread is said whatever rhythm it falls on
            if (bed >= per) break;
            const horde::RouteCell& c = cells[cells.size() - 1 - k];
            ++bed;
            ByteWriter bw;
            proto::write_smoke(bw, static_cast<uint8_t>(band + bed),
                               proto::SmokeStyle::Ground,
                               Vec3{static_cast<float>(c.x) + 0.5f,
                                    static_cast<float>(c.y) + 0.5f,
                                    static_cast<float>(c.z) - 0.35f},
                               static_cast<uint8_t>(1), r, g, b, 0xE8,
                               kStay, kThins, static_cast<uint8_t>(0));
            for (auto& o : w.players)
                if (o && o->peer && !o->loading && o->ext_smoke && !o->ext_trail &&
                    o->playing()) w.send(*o, bw);
        }
    }
}

// A reading's turns, and nothing else: a way in is said as the
// cells its trace bends on, cut into stays a byte of delta can
// reach, the level held where the ground holds it - the level a
// span keeps is the drift it is allowed, and a step that leaves it
// makes a point of its own, so the line the client draws between
// the points never swings off the way the walk walks. The turns of
// a real route are a couple dozen; a way this long is said in a
// hundred bytes where its beds were twenty-five packets the blink.
void Waves::compress_waypoints(const std::vector<horde::RouteCell>& cells,
                        std::vector<proto::PathPoint>& out) const {
    out.clear();
    if (cells.empty()) return;
    constexpr int kDrift = 2;   // the level a span holds, in blocks
    constexpr int kStay = 100;  // the longest run a byte of delta says, kept shy of it
    int run = 0;
    auto push = [&](const horde::RouteCell& c) {
        proto::PathPoint p;
        p.x = static_cast<int16_t>(c.x);
        p.y = static_cast<int16_t>(c.y);
        p.z = static_cast<uint8_t>(c.z);
        out.push_back(p);
        run = 0;
    };
    push(cells.front());
    for (size_t k = 1; k + 1 < cells.size(); ++k) {
        const horde::RouteCell& prev = cells[k - 1];
        const horde::RouteCell& here = cells[k];
        const horde::RouteCell& next = cells[k + 1];
        ++run;
        const bool bend = here.x - prev.x != next.x - here.x ||
                          here.y - prev.y != next.y - here.y;
        const bool left_level = here.z > out.back().z + kDrift ||
                                here.z + kDrift < out.back().z;
        if ((bend || left_level || run >= kStay) && out.size() < 255)
            push(here);
    }
    // The doorstep itself, whatever rhythm it falls on: the line ends
    // where the walk does, not a stay short of it.
    if (out.size() < 255) push(cells.back());
}

// The ways in, said as paths - the word the smoke's second version
// knows: one packet a front, the turns of its way in that front's
// own colour, drawn whole by the client that reads it. A reading
// that has not changed is not said again until the whole set's
// refresh comes due, so a client's screen is not fed its own
// history; one that has changed is said at once, so the line
// follows the leader that walks it. The fronts that fell out of
// the reading - their pack gone down, their corner outranked - are
// the ones owed an empty path, that the client takes their line
// off the air rather than draw a way in nothing walks any more.
void Waves::trail_route(const std::vector<FrontRead>& fronts) {
    const bool again = w.world_time >= trail_resend_next;
    if (again) trail_resend_next = w.world_time + kTrailResend;
    bool seen[horde::Config::kSpawnSites] = {};
    for (const FrontRead& fr : fronts) {
        const int c = fr.corner;
        if (c < 0 || c >= horde::Config::kSpawnSites) continue;
        seen[c] = true;
        std::vector<proto::PathPoint> pts;
        compress_waypoints(fr.cells, pts);
        const bool unchanged =
            trail_sent_any[c] && trail_sent[c].size() == pts.size() &&
            std::equal(pts.begin(), pts.end(), trail_sent[c].begin(),
                       [](const proto::PathPoint& a, const proto::PathPoint& b) {
                           return a.x == b.x && a.y == b.y && a.z == b.z;
                       });
        trail_sent_any[c] = true;
        trail_sent[c] = std::move(pts);
        if (unchanged && !again) continue;
        ByteWriter bw;
        const uint32_t rgb = kFrontColour[c];
        proto::write_path(bw, static_cast<uint8_t>(c),
                          static_cast<uint8_t>((rgb >> 16) & 0xFFu),
                          static_cast<uint8_t>((rgb >> 8) & 0xFFu),
                          static_cast<uint8_t>(rgb & 0xFFu),
                          trail_sent[c]);
        for (auto& o : w.players)
            if (o && o->peer && !o->loading && o->ext_trail && o->playing()) w.send(*o, bw);
    }
    for (int c = 0; c < horde::Config::kSpawnSites; ++c) {
        if (seen[c] || !trail_sent_any[c]) continue;
        ByteWriter bw;
        proto::write_path(bw, static_cast<uint8_t>(c), 0, 0, 0,
                          std::vector<proto::PathPoint>{});
        for (auto& o : w.players)
            if (o && o->peer && !o->loading && o->ext_trail && o->playing()) w.send(*o, bw);
        trail_sent_any[c] = false;
        trail_sent[c].clear();
    }
}

// Every way in's line taken off the air at once: victory and defeat
// alike leave no way in worth drawing, and a path, unlike a bed of
// vapour, does not burn out on its own - it is owed its clear.
void Waves::clear_trails() {
    for (int c = 0; c < horde::Config::kSpawnSites; ++c) {
        if (!trail_sent_any[c]) continue;
        ByteWriter bw;
        proto::write_path(bw, static_cast<uint8_t>(c), 0, 0, 0,
                          std::vector<proto::PathPoint>{});
        for (auto& o : w.players)
            if (o && o->peer && !o->loading && o->ext_trail && o->playing()) w.send(*o, bw);
        trail_sent_any[c] = false;
        trail_sent[c].clear();
    }
}

// The test bench's broom: every walker of the standing wave put down,
// the core mended whole, and a defeat called off with it - the world
// returns to its waiting, and the next wave comes when the wait is
// over. The walkers fall where they stand, their slots go back, and
// the wave the clock had coming is owed nobody: the counting starts
// again at the next one.
// /difficulty easy|normal|hard: the match's difficulty, said to all. The
// sentries' damage and the wave's pay follow it; a word it does not know
// is answered to the asker alone.
void Waves::difficulty_command(int player, const std::string& text) {
    std::string word = text.substr(11);
    for (char& ch : word)
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    while (!word.empty() && word.front() == ' ') word.erase(0, 1);
    while (!word.empty() && word.back() == ' ') word.pop_back();
    const char* said;
    if (word == "easy") {
        w.difficulty = Difficulty::Easy;
        said = "Difficulty: easy - sentries hit 40% harder, waves pay double.";
    } else if (word == "normal") {
        w.difficulty = Difficulty::Normal;
        said = "Difficulty: normal.";
    } else if (word == "hard") {
        w.difficulty = Difficulty::Hard;
        said = "Difficulty: hard - sentries hit 20% softer, waves pay half.";
    } else {
        w.system_chat("Use /difficulty easy, /difficulty normal or /difficulty hard", player);
        return;
    }
    w.system_chat(said);
    // A changed difficulty is a different game: the record book stops
    // counting this run, as /clearwave and /dosh do.
    if (w.scores) w.scores->foul(w);
}

void Waves::clear_wave() {
    const bool defeated = w.horde->phase() == horde::Phase::Defeat;
    int down = 0;
    for (auto& qq : w.players)
        if (qq && qq->zombie && qq->alive) {
            w.kill(*qq, nullptr, kFallKill);
            ++down;
        }
    w.horde->clear_wave(w.world_time);
    // The bosses go with the wave.
    const int bosses_down = w.bosses ? w.bosses->standing() : 0;
    if (bosses_down > 0) w.bosses->clear_all();
    if (w.custom_map()) w.zone->build_core_column();
    char text[96];
    std::snprintf(text, sizeof text, "%d down; the core mends to %d",
                  down, w.horde->core_hp());
    w.system_chat(text);
    if (bosses_down > 0)
        w.system_chat(bosses_down > 1 ? "The bosses go with the wave."
                                      : "The boss goes with the wave.");
    if (defeated)
        w.system_chat("The defeat is called off; the next wave is coming.");
}

// The specials a wave stands, drawn at its start from the tuning
// tables: one or more brutes queue here and ride the due treads of
// the wave, one by one, beside the grunts. The healer takes no
// column's head: it stands for a grunt that is no group's leader,
// so the road keeps its own guide and the healer walks a heel.
void Waves::plan_specials() {
    special_due.clear();
    const int wave = w.horde->wave();
    if (w.horde->placed() == 0)
        return;   // no way in: a wave that cannot walk holds no brutes
    for (int k = 0; k < kSpecialCount; ++k) {
        const SpecialTuning& s = w.specials[static_cast<size_t>(k)];
        if (k == kBoomer)
            continue;   // it comes with its own rounds, never a plan
        if (wave < s.first_wave) continue;
        int want = 0;
        if (s.chance > 0) {
            // The chance kinds: a percentile rolled a place a wave,
            // the percentile itself climbing a notch a wave, and
            // the rolls growing by the tuning - two chances a wave
            // from the rolls wave, one more each rolls_every after.
            const int pct = std::min(100, s.chance +
                s.chance_grow * (wave - s.first_wave));
            int rolls = 1;
            if (s.rolls_wave > 0 && s.rolls_every > 0 &&
                wave >= s.rolls_wave)
                rolls = 2 + (wave - s.rolls_wave) / s.rolls_every;
            for (int roll = 0; roll < rolls; ++roll)
                if (std::uniform_int_distribution<int>(0, 99)(w.rng) <
                    pct)
                    ++want;
        } else {
            // The count kinds: one on its first wave and each
            // every_wave after it, and every wave from the grow_wave
            // on, one more standing each grow_every - counted from
            // the wave the growth begins - held at the cap the
            // tuning says, when it says one at all.
            const bool stands =
                (s.grow_wave > 0 && wave >= s.grow_wave) ||
                s.every_wave <= 0 ||
                (wave - s.first_wave) % s.every_wave == 0;
            if (!stands) continue;
            want = 1;
            if (s.grow_wave > 0 && wave >= s.grow_wave &&
                s.grow_every > 0) {
                // The climb counts its steps from the wave the
                // growth itself begins: one more each grow_every
                // of the way, and a grows_to of zero says the
                // climb never tops out.
                want = 1 + (wave - s.grow_wave) / s.grow_every;
                if (s.grows_to > 0 && want > s.grows_to)
                    want = s.grows_to;
            }
        }
        for (int j = 0; j < want; ++j)
            special_due.push_back(k);
    }
}

// The rounds the boomers own: a wave in every boomer_wave_every
// from the first, built of their kind alone, and thinned to the
// scale the tuning stands for what it walks. The word is given
// between the waves, while the coming one is still on the cloth.
bool Waves::boomer_wave(int wave) const {
    return w.boomer_wave_every > 0 &&
           wave >= w.boomer_wave_first &&
           (wave - w.boomer_wave_first) % w.boomer_wave_every == 0;
}

// The wave's announcements, its spawns, and its dead slots given back.
void Waves::horde_tick() {
    if (w.horde->phase() != horde::Phase::Wave) {
        w.horde->set_wave_scale(boomer_wave(w.horde->wave() + 1)
                                  ? w.boomer_wave_scale
                                  : 100);
        // The unborn wave's own word, said before its birth: a tranche
        // of ten from the twentieth stands the balls alone - no walker,
        // no special - and the wave is told so while it waits.
        w.horde->ball_wave_next(
            w.bosses ? Bosses::ball_wave_count(w.horde->wave() + 1) : 0);
    }
    // The first wave's countdown waits for the first defender to stand
    // in the field: a host still on the team screen loses no build time.
    if (!people_seen_) {
        for (auto& q : w.players)
            if (q && q->alive && !q->zombie && q->team == kPeople) {
                people_seen_ = true;
                break;
            }
    }
    w.horde->hold_prep(!people_seen_);
    w.horde->tick(w.world_time);
    // The balls the field still stands, said fresh every tick: the
    // running wave waits its walkers AND the balls out.
    w.horde->balls_standing(w.bosses ? w.bosses->standing() : 0);
    // The focus of the hunt: the person the hunters hold nearest most
    // between them - one name for the one field every hunter walks,
    // read fresh every tick. Nobody hunting or nobody living means
    // no name, and the field stands down and the hunters stand.
    // The Boomer holds no share of the hunt but its own short one:
    // it votes only inside the reach of its chase, and a pack with
    // no hunter left still finds a name for its boomer to run at.
    w.hunt_focus_ = nullptr;
    std::vector<int> votes(w.players.size(), 0);
    for (auto& z : w.players) {
        if (!z || !z->alive || !z->zombie) continue;
        if (z->brute != kSpitter && z->brute != kBoomer &&
            (z->brute != kLeaper || !z->hunts)) continue;
        Player* t = nullptr;
        float bd = -1.0f;
        for (auto& qq : w.players) {
            if (!qq || qq->zombie || !qq->alive || qq->spectator() ||
                qq->team != kPeople) continue;
            const float ddx = qq->body.pos.x - z->body.pos.x;
            const float ddy = qq->body.pos.y - z->body.pos.y;
            const float dd2 = ddx * ddx + ddy * ddy;
            if (t == nullptr || dd2 < bd) {
                bd = dd2;
                t = qq.get();
            }
        }
        if (t != nullptr &&
            (z->brute != kBoomer ||
             bd <= static_cast<float>(w.boomer_chase * w.boomer_chase)))
            ++votes[static_cast<size_t>(t->id)];
    }
    int focus_votes = 0;
    for (size_t i = 0; i < w.players.size(); ++i) {
        if (votes[i] > focus_votes) {
            focus_votes = votes[i];
            w.hunt_focus_ = w.players[i].get();
        }
    }
    if (w.hunt_focus_ != nullptr)
        w.horde->hunt_follow(
            static_cast<int>(std::floor(w.hunt_focus_->body.pos.x)),
            static_cast<int>(std::floor(w.hunt_focus_->body.pos.y)),
            w.world_time);
    else
        w.horde->hunt_follow(-1, -1, w.world_time);
    // The safety net: the rare wave that neither falls nor wins
    // would hold the game hostage - once the clock the wave was
    // born holding runs out, the net takes it here, and the clear
    // speaks for the rest.
    // Never while a boss stands: a boss wave ends when the boss falls.
    if (w.horde->safety_net_fired() && (!w.bosses || w.bosses->empty())) {
        w.system_chat("The safety net takes the wave: it stood too long.");
        clear_wave();
    }
    const horde::Phase ph = w.horde->phase();
    if (ph != horde_told) {
        horde_told = ph;
        switch (ph) {
            case horde::Phase::Wave:
                if (w.horde->wave() > horde_wave_told) {
                    horde_wave_told = w.horde->wave();
                    // New packs, their pings due right away, and the
                    // way in's vapour laid before the first tread is walked.
                    for (int k = 0; k < horde::Config::kSpawnSites; ++k) {
                        pack_tail[k] = -1;
                        corner_ping_next[k] = 0.0;
                    }
                    route_smoke_next = 0.0;
                    // The tranche's own birth: the balls stand in the
                    // fronts' own doors, and no walker and no special
                    // rides the wave.
                    const int balls =
                        w.bosses ? Bosses::ball_wave_count(w.horde->wave()) : 0;
                    if (balls > 0) {
                        special_due.clear();
                        w.bosses->spawn_tranche(balls);
                        // Said at once: the count above was read before
                        // the tranche stood, and a wave that saw none
                        // standing on its next tick would clear itself.
                        w.horde->balls_standing(w.bosses->standing());
                    } else
                        plan_specials();
                    char text[96];
                    if (balls > 0) {
                        std::snprintf(text, sizeof text, "Wave %d: %d boss%s coming",
                                      w.horde->wave(), balls, balls > 1 ? "es" : "");
                    } else if (w.horde->placed() == 0) {
                        // The walk priced every corner and none of them
                        // stands on it: without a spade there is no way
                        // in, and saying so beats a wave that clears
                        // itself in silence.
                        std::snprintf(text, sizeof text,
                                      "Wave %d: no way in the walk can take",
                                      w.horde->wave());
                    } else if (boomer_wave(w.horde->wave())) {
                        std::snprintf(text, sizeof text,
                                      "Wave %d: %d boomers coming",
                                      w.horde->wave(),
                                      static_cast<int>(w.horde->placed()));
                    } else {
                        std::snprintf(text, sizeof text, "Wave %d: %d zombies coming",
                                      w.horde->wave(),
                                      static_cast<int>(w.horde->placed()));
                    }
                    w.system_chat(text);
                    if (w.scores) w.scores->note_wave(w, w.horde->wave());
                }
                break;
            case horde::Phase::Intermission: {
                route_smoke_next = 0.0;  // the next wave's way in, said again at once
                char text[96];
                std::snprintf(text, sizeof text, "Wave cleared; the core mends to %d",
                              w.horde->core_hp());
                w.system_chat(text);
                // The pay of the wave: a bonus that climbs with it,
                // every hand still in the world the richer for it.
                // The difficulty scales it: double on easy, half on hard.
                const int bonus = static_cast<int>(
                    static_cast<float>(w.econ->tuning.wave_bonus + w.horde->wave()) *
                        w.difficulty_wave_pay() +
                    0.5F);
                for (auto& o : w.players) {
                    if (!o || o->zombie || o->aim_bot || !o->playing())
                        continue;
                    w.earn_zc(*o, bonus);
                    // The next wave's pouch rides the same word: topped
                    // up to the war's allowance, never taken away from,
                    // and said to the client by the store's own state.
                    const int pouch = w.grenade_allowance(*o);
                    o->grenades = std::max(o->grenades, pouch);
                    w.system_chat("Wave bonus: +" + std::to_string(bonus) +
                                " Zedcreds; " +
                                std::to_string(w.purse(*o)) + " in hand.", o->id);
                }
                break;
            }
            case horde::Phase::Victory:
                w.system_chat("Every wave is down. Victory!");
                trail_resend_next = 0.0;   // the last ways in, taken back at once
                break;
            case horde::Phase::Defeat:
                w.system_chat("The core has fallen. Defeat.");
                if (w.scores && w.scores->best() > 0) {
                    char page[96];
                    std::snprintf(page, sizeof page,
                                  "The record book holds wave %d"
                                  " on this map.",
                                  w.scores->best());
                    w.system_chat(page);
                }
                trail_resend_next = 0.0;   // and on defeat no less: the war is over
                break;
            case horde::Phase::Prep:
                route_smoke_next = 0.0;   // a restarted world says its way in at once
                break;
        }
    }
    // The way in said, every blink: the trail on the ground is the one
    // marker of where the dead walk, so while the world waits for
    // them and while they walk it alike, the reading is traced and
    // said again each beat - as beds of vapour to the clients that
    // still read them, as paths to those that draw their own lines,
    // cheaper the dozen and whole the length. The world is built
    // on under the reading's feet, and what is said follows the true
    // way in, over the dressed ground and across the bedrock the
    // legs walk as freely as any ground.
    const bool waiting = ph == horde::Phase::Prep || ph == horde::Phase::Intermission;
    if (waiting || ph == horde::Phase::Wave) {
        if (w.world_time >= route_smoke_next) {
            route_smoke_next = w.world_time + kRouteBlink;
            // One reading, said two ways: the beds of vapour for the
            // clients that know no other word, the paths for those
            // that draw their own - the trace is walked once.
            std::vector<FrontRead> fronts;
            route_reading(fronts);
            smoke_route(fronts);
            trail_route(fronts);
        }
    } else {
        // No way in is on the air any more: victory and defeat hold
        // no trails either, and what was said must be taken back.
        if (w.world_time >= trail_resend_next) {
            trail_resend_next = w.world_time + kTrailResend;
            clear_trails();
        }
    }
    std::vector<horde::SpawnAt> due;
    while (w.horde->take_due(due, w.world_time)) {
        for (const horde::SpawnAt& s : due) {
            // While the point streams, its spawn is pinged again every
            // so often: the marker survives a client's map load.
            const int c = s.corner;
            if (w.world_time >= corner_ping_next[c]) {
                corner_ping_next[c] = w.world_time + 30.0;
                ping_wave_spawn(s);
            }
            // A brute of the queue stands for a grunt: it takes
            // this tread itself, the place a grunt was to walk -
            // a walker of the wave either way, and never a wave
            // grown fat by its own specials.
            // The healer alone waits a heel: on a group's leader's tread
            // a grunt walks instead, for the road keeps its own guide.
            if (!special_due.empty()) {
                const int kind = special_due.front();
                if (kind == kHealer && s.lead) {
                    w.add_zombie(s);
                } else {
                    w.add_zombie(s, kind);
                    special_due.erase(special_due.begin());
                }
            } else if (boomer_wave(w.horde->wave())) {
                // The round is the boomer's own: each tread a
                // bladder, its dead thinned to its own scale.
                w.add_zombie(s, kBoomer);
            } else {
                w.add_zombie(s);
            }
        }
    }
    w.free_dead_zombies();
}

}  // namespace feature
}  // namespace host
