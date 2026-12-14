#include "Zombies.h"

#include <algorithm>

#include "ObjectiveZone.h"
#include "Turrets.h"
#include "Waves.h"

#include <cmath>

namespace host {
namespace feature {

// --- the horde ---------------------------------------------------------
// The brain's body: the players whose walk and fall it counts. A zombie
// is a player like a range target is, with no connection behind it. A
// special of the wave rides the same tread and the same corner, wearing
// its own face and paying its own bounty - the walk itself is the
// grunt walk, brute manners to come once the brutes have stood a while.
// The third word hands the walker in off the wave: a brute stood
// for a test. It walks and fights the same, and the wave neither
// counts its life nor waits on its death.
void Zombies::add_zombie(const horde::SpawnAt& at, int special, bool off_ledger) {
    int id = -1;
    for (int i = 0; i < kSlots && id < 0; ++i)
        if (!w.players[i]) id = i;
    if (id < 0) {
        if (!off_ledger)
            w.horde->on_zombie_killed();   // nowhere to stand: skipped
        return;
    }
    const SpecialTuning* st = nullptr;
    if (special >= 0 && special < kSpecialCount)
        st = &w.specials[static_cast<size_t>(special)];
    auto p = std::make_unique<Player>();
    p->id = id;
    p->named = true;
    p->name = st ? st->name : "Zombie";
    p->team = kTargets;
    p->zombie = true;
    p->born_at = w.world_time;
    if (st) {
        p->outfit = static_cast<uint8_t>(st->outfit);
        p->bounty = st->bounty;
        p->brute = special;
    }
    // The leaper draws its mind at the door: the walk with the
    // pack or the hunt alone, and the tuning says how rare the
    // hunter is.
    if (special == kLeaper) {
        p->hunts =
            std::uniform_int_distribution<int>(0, 99)(w.rng) <
            leaper_hunt_chance;
        // A hunter born on the doorstep takes a breath before its
        // first arc: the person earns their eye on the chase.
        p->leap_ready = w.world_time + 2.0;
    }
    p->off_ledger = off_ledger;
    // Single file behind the pack of its corner: a zombie with
    // nobody to follow is the leader of the pack, and reads the
    // field itself. A brute stood by hand has no corner and no
    // pack: it reads the field alone from its first step.
    const int corner = at.corner;
    const Player* tail = nullptr;
    if (corner >= 0) {
        p->spawn_corner = corner;
        if (w.waves->pack_tail[corner] >= 0)
            tail = w.players[static_cast<size_t>(w.waves->pack_tail[corner])].get();
        w.waves->pack_tail[corner] = id;
    }
    p->ahead_id = (tail && tail->zombie && tail->alive) ? tail->id : -1;
    p->client_info = true;
    p->has_spawn_at = true;
    p->spawn_at = Vec3{static_cast<float>(at.x), static_cast<float>(at.y),
                       static_cast<float>(at.z)};
    w.players[id] = std::move(p);
    w.features.join(w, id);
    ++w.bot_count;
    w.spawn(*w.players[id]);
    // Every walker is told its face, the grunts no less than
    // the brutes: the slot a grunt stands in may have worn a
    // brute, and a face the clients still remember dresses
    // the newcomer.
    dress_zombie(*w.players[id]);
}
// A zombie wears its face: told at once to every client that
// claimed the outfits, held for one still loading its world. The
// plain grunts are told their word here the same, for the slot a
// walker stands in may have worn another, and a face the clients
// still remember would dress the newcomer in it.
void Zombies::dress_zombie(Player& z) {
    ByteWriter outfits_bytes;
    proto::write_set_outfit(outfits_bytes,
                            static_cast<uint8_t>(z.id), z.outfit);
    for (auto& c : w.players) {
        if (!c || !c->ext_outfit || c->zombie || c->aim_bot) continue;
        if (c->loading) c->saved.push_back(outfits_bytes.data);
        else w.send(*c, outfits_bytes);
    }
}
// The fallen keep their slot a moment so their fall is seen, then the rest
// of the wave may have it.
void Zombies::free_dead_zombies() {
    for (auto& pp : w.players) {
        if (!pp || !pp->zombie || pp->alive || pp->free_slot_at <= 0) continue;
        if (w.world_time >= pp->free_slot_at) {
            pp.reset();
            --w.bot_count;
        }
    }
}

// The record book (ScoreBook.h): the line a map owns is the name the
// map menu knows it by, the shipped course's or the bare course's
// The acid pool words, the same two the sentry pillar colours are
// said with: the colour before the builds that wear it, and a build
// aired over a standing block repaints it, a loading client keeping
// the order it hears them in.
void Zombies::acid_colour_said() {
    ByteWriter c;
    c.write_u8(static_cast<uint8_t>(PacketId::SetColor));
    c.write_u8(kAcidBlockId);
    w.write_color(c, kAcidColour);
    w.broadcast(c, true);
}
void Zombies::acid_block_painted(int x, int y, int z) {
    ByteWriter bw;
    bw.write_u8(static_cast<uint8_t>(PacketId::BlockAction));
    bw.write_u8(kAcidBlockId);
    bw.write_u8(static_cast<uint8_t>(kBuildBlock));
    bw.write_i32(x);
    bw.write_i32(y);
    bw.write_i32(z);
    w.broadcast(bw, true);
}
// The paint come off: the colour said first and the block aired
// over its own place after, the same two words the paint was laid
// with, so a client sees the bedrock wear its own face again.
void Zombies::acid_block_repainted(int x, int y, int z, uint32_t colour) {
    ByteWriter c;
    c.write_u8(static_cast<uint8_t>(PacketId::SetColor));
    c.write_u8(kAcidBlockId);
    w.write_color(c, colour);
    w.broadcast(c, true);
    acid_block_painted(x, y, z);
}

// A brute by the word of a person: the kind named, stood at one of
// the places the waves themselves are born, drawn of the pool at
// random - the site map named or one of the built ten - on the very
// floor the march stands its own walkers on, dressed as its wave
// dresses it. A testing tool first: the wave keeps its own ledger
// without it, so its life and its death move no count, and a brute
// born at a wave door walks the way the waves walk. Says the kinds
// when the word says none.
void Zombies::brute_command(Player& p, const std::string& text) {
    const std::string word = lowered(text);
    const std::string rest =
        trimmed(word.size() < 6 ? word : word.substr(6));
    int kind = -1;
    for (int k = 0; k < kSpecialCount; ++k) {
        const SpecialTuning& s = w.specials[static_cast<size_t>(k)];
        if (rest == lowered(std::string(s.name))) kind = k;
    }
    if (kind < 0) {
        std::string list;
        for (int k = 0; k < kSpecialCount; ++k) {
            const SpecialTuning& s = w.specials[static_cast<size_t>(k)];
            const std::string one = lowered(std::string(s.name));
            if (k) list += k + 1 < kSpecialCount ? ", " : " or ";
            list += one;
        }
        w.system_chat("usage: /brute <" + list + ">", p.id);
        return;
    }
    if (!w.horde) {
        w.system_chat("The waves alone stand a brute.", p.id);
        return;
    }
    // Born where the waves are born: a site drawn of the pool at
    // random, its own floor first and one of its square around,
    // then the next site of the pool the same way, until a floor
    // the stand says yes to. That floor is the one the wave stands
    // its walkers on - never a perch over it, never a room under.
    const horde::Config& hc = w.horde->config();
    const int pool_n = w.horde->spawn_pool();
    const size_t base = w.rng() % static_cast<size_t>(pool_n);
    int sx = 0, sy = 0, sz = -1;
    for (int j = 0; j < pool_n && sz < 0; ++j) {
        const size_t k =
            (base + static_cast<size_t>(j)) % static_cast<size_t>(pool_n);
        const int x0 = hc.spawn_x[k], y0 = hc.spawn_y[k];
        for (int dx = -2; dx <= 2 && sz < 0; ++dx)
            for (int dy = -2; dy <= 2; ++dy) {
                const int f = w.horde->stand_floor(x0 + dx, y0 + dy);
                if (f >= 0) {
                    sx = x0 + dx;
                    sy = y0 + dy;
                    sz = f;
                    break;
                }
            }
    }
    if (sz < 0) {
        w.system_chat("No wave site stands a floor.", p.id);
        return;
    }
    const horde::SpawnAt at{sx, sy, sz, w.world_time, -1};
    add_zombie(at, kind, true);
    const std::string stood =
        lowered(std::string(w.specials[static_cast<size_t>(kind)].name));
    w.system_chat("The " + stood + " stands with the waves.", p.id);
}
// One frame of teeth, or of the spade: the swing the clients animate,
// closed again in the tick after.
void Zombies::show_swing(Player& p, double span) {
    p.swing_shown = true;
    p.swing_until = w.world_time + span;
    ByteWriter bw;
    bw.write_u8(static_cast<uint8_t>(PacketId::WeaponInput));
    bw.write_u8(static_cast<uint8_t>(p.id));
    bw.write_u8(1);
    w.broadcast(bw, false);
}

// The next print the follower owes a step to: the oldest print of the
// one ahead that its own feet have not stood on yet. A print is
// stood on when the walker comes within kPrintTouch of it, or past
// it at
// the shoulder's width, and it is spent
// when the walker has come nearer a later print - a print overtaken
// or flung over is behind the walk and owed no step. The ring is
// walked newest first, the nearest distance of everything later
// carried down through the ages as it goes: one pass, and the last
// print still standing is the oldest one owed. -1: nothing owed -
// the line's heel is held the plain way, at the body.
// Trodden beside: a print the walker has stepped past, inside the
// shoulder's width of its own plane. The plane is drawn between the
// print's neighbours in the walk, the one before it and the one after
// it, as far as the ring still holds either; the sequence numbers
// sort true neighbours from the ring's wrapped end.
bool Zombies::trodden_beside(const Player& a, int slot, float x, float y) {
    const uint32_t s = a.heel_seq[slot];
    const int before = (slot + Player::kHeelN - 1) % Player::kHeelN;
    const int after = (slot + 1) % Player::kHeelN;
    const bool has_before = a.heel_seq[before] != 0 && a.heel_seq[before] < s;
    const bool has_after = a.heel_seq[after] != 0 && a.heel_seq[after] > s;
    if (!has_before && !has_after) return false;
    float ax = a.heel_x[slot], ay = a.heel_y[slot];
    float bx = ax, by = ay;
    if (has_before) { ax = a.heel_x[before]; ay = a.heel_y[before]; }
    if (has_after) { bx = a.heel_x[after]; by = a.heel_y[after]; }
    const float dx = bx - ax, dy = by - ay;
    const float n = std::sqrt(dx * dx + dy * dy);
    if (n < 1e-3f) return false;
    const float rx = x - a.heel_x[slot], ry = y - a.heel_y[slot];
    if (rx * dx + ry * dy <= 0.0f) return false;   // not past it yet
    const float lat = std::fabs(rx * dy - ry * dx) / n;
    return lat < kPrintShoulder;
}

int Zombies::ahead_print(const Player& a, float x, float y) {
    int chosen = -1;
    float nearer_later = -1.0f;
    for (int k = 0; k < Player::kHeelN; ++k) {
        const int slot =
            (a.heel_head + Player::kHeelN - 1 - k) % Player::kHeelN;
        const uint32_t s = a.heel_seq[slot];
        if (s == 0) continue;                   // an empty slot is no print
        const float ddx = a.heel_x[slot] - x;
        const float ddy = a.heel_y[slot] - y;
        const float d2 = ddx * ddx + ddy * ddy;
        if (d2 >= kPrintTouch * kPrintTouch && !trodden_beside(a, slot, x, y) &&
            (nearer_later < 0.0f || nearer_later >= d2))
            chosen = slot;          // nothing later lies nearer: still owed
        nearer_later = nearer_later < 0.0f ? d2 : std::min(nearer_later, d2);
    }
    return chosen;
}

// The spade's lead: the dig walk's advice, for a walker the legs'
// walk has no honest word for - `leg_led` is that word, read at the
// feet by the caller: a straight-line walking aid is not a word.
// The crossing the dig walk hands back may be a step the legs make
// after all, a drop walked straight off (the
// dead fear no landing), or a climb beyond the jump: and a climb is
// the spade's own work. The walker plants itself facing the column
// it cannot take and empties the crossing's top off it, one voxel a
// dig_seconds - the living digger's own pace, three blocks the
// second - until what
// is left is a jump the hop and the fling can clear, and the field,
// freshly recomputed around the lowered wall, hands the whole pack
// the way over. Only the pack's head digs: one spade a crossing, one
// breach for the line to pour through; a follower steer-led by the
// dig walk walks and drops as advised, but waits at the wall for the
// breach its head opens. And what holds for a wall holds for a
// ceiling: a drop the walk promises through rock that was never
// opened is not walked but carved, its first solid voxel off, one a
// stroke, until the fall stands in honest air and the body takes it.
// False when the licence is off, the walker is aloft, or no
// clock of the pinned has run out yet; the walker is left to the
// legs' own answers. Stuck past a windup, the head earns the
// licence anyway: a wall faced long enough is worth the spade.
bool Zombies::dig_lead(Player& p, bool leg_led) {
    if (!w.horde_cfg.dig ||
        p.body.airborne) return false;
    const int cx = static_cast<int>(std::floor(p.body.pos.x));
    const int cy = static_cast<int>(std::floor(p.body.pos.y));
    const int fz = static_cast<int>(std::floor(p.body.pos.z + 2.25f));
    // The stuck head's licence: the road is the road, and the
    // spade stays holstered while the legs make ground. A head
    // stuck past the windup, and not resting on the spade's own
    // cadence at a wall it already opens, is granted the licence:
    // the wall in its face comes down - PROVIDED the walk has no
    // word for the ground it stands on. Pressed to a town wall
    // with a gate still open along it, the stuck clock owes
    // nothing: the pack crowding a head off its own advice is
    // not a wall, and the answer the field still holds is the
    // one to take - while the ground is truly sealed, here
    // alone, the licence is the only way through there is.
    const bool stuck_licence = p.stuck_at >= 0.0 &&
                               !leg_led &&
                               w.world_time - p.stuck_at >= kStuckDigWindup &&
                               w.world_time - p.spade_at >= w.horde_cfg.dig_seconds;
    // The miller's licence: stillness is only one way to be pinned.
    // A pack far from the stairs shuffles every window and so
    // never reads stuck, yet gains not a step of ground - the dig
    // watch says so where the stuck clock cannot, and the licence
    // this second reading owes opens the same wall either way.
    const bool watch_licence = p.dig_watch_at >= 0.0 &&
                               w.world_time - p.dig_watch_at >= kDigWatchSeconds &&
                               w.world_time - p.spade_at >= w.horde_cfg.dig_seconds;
    // The detour licence: the road is the road, and only the
    // mute ground, the milled pack and the held work were owed
    // the spade before now. But a town sealed to one gate prices
    // the road to its open gate in hundreds while the spade
    // prices the crossing at the walled one in tens, and the
    // head packed at the walled gate reads that road for as long
    // as the walk is taken at its word - the shuffle hides it
    // from the stuck clock, the shuffling of the pack winds the
    // watch anew, and the siege mills at the wall it should open.
    // So the stalemate is weighed instead of honoured: a head
    // the stuck clock has caught, reading at its feet a walk
    // held kDigDetour above the crossing the spade prices from
    // the same floor for kDigDetourSeconds, owes the spade after
    // all - and the crossing the dig walk names is the one that
    // comes down, detour of a hundred or honest maze turn aside.
    const bool detour_licence = leg_led &&
                                p.stuck_at >= 0.0 &&
                                p.detour_at >= 0.0 &&
                                w.world_time - p.detour_at >=
                                    kDigDetourSeconds &&
                                w.world_time - p.spade_at >=
                                    w.horde_cfg.dig_seconds;
    const bool licensed = stuck_licence || watch_licence ||
                          detour_licence;
    // The grip of work: a stroke within kDigStaySeconds keeps the
    // gate and the advice both, so a face once begun is a face
    // that gets finished, whatever the field's half-second churn
    // reads into the value of it mid-hammer.
    const bool working = w.world_time - p.spade_at < kDigStaySeconds;
    // THE ROAD IS THE ROAD: the spade is a rescue and only that.
    // A shortcut priced against the walk is a coin flipped at
    // every read of a field that recomputes every half second,
    // and a leader standing where the road and the wall price
    // alike spent its whole march swinging between the two - a
    // stroke, a step, a stroke again, and neither way ever
    // walked; and a maze the living raise is a wall to honour,
    // not the hint of a tunnel. So the leader walks its road the
    // whole way, and the spade comes out only for the pinned and
    // the milling - the stuck clock run out, the watch run down,
    // a zone walked without a step of ground gained - and a
    // stroke already landing keeps its face while the strokes
    // keep feeding it.
    if (leg_led && !licensed && !working)
        return false;
    int tx = cx, ty = cy, tz = fz;
    if (!w.horde->next_dig_step(cx, cy, fz, tx, ty, tz)) {
        // The walk only ever hands downhill over - and the wall a
        // stuck head faces prices nothing downhill, whatever its
        // height: without this second reading the licence the
        // comment above promises would be a no-op, the advice
        // silent at every wall in the land. So the licensed head -
        // or the working head, whose grip on its face outlasts a
        // reading that merely churned - reads the one column it
        // faces straight off the map:
        // solid at its own foot level, up to that run's own top,
        // chipped from the top, a stroke a voxel, until the climb
        // is one the legs make after all - and the field, freshly
        // recomputed, pours the pack through the breach.
        if (!licensed && !working) return false;
        const float ox = std::fabs(p.body.ori.x),
                    oy = std::fabs(p.body.ori.y);
        int sx = 0, sy = 0;
        if (ox > oy)
            sx = p.body.ori.x > 0.f ? 1 : -1;
        else if (oy > 1e-3f)
            sy = p.body.ori.y > 0.f ? 1 : -1;
        else
            return false;   // facing nowhere in particular: no call
        tx = cx + sx;
        ty = cy + sy;
        // A face may hang as well as stand: a lip of the hill
        // riding over a passage corners the walker as surely as
        // a chest high wall does, and the one trapped under it
        // reads solid overhead at the walking head with open air
        // below - every field and every probe keyed on the
        // chest cell saw no wall there at all, and the mouth
        // starved with the spade holstered. The lip is a face to
        // stand against the same: its run starts at the hanging
        // cell and climbs to its own crest.
        const bool hanging =
            !w.map.solid(tx, ty, fz - 1) &&
             w.map.solid(tx, ty, fz - 2);
        if (!hanging && !w.map.solid(tx, ty, fz - 1))
            return false;   // nothing to stand against at the feet
        int z = hanging ? fz - 2 : fz - 1;
        while (z > 0 && w.map.solid(tx, ty, z - 1)) --z;   // the run's top
        tz = z;
    }
    const float dx = static_cast<float>(tx) + 0.5f - p.body.pos.x;
    const float dy = static_cast<float>(ty) + 0.5f - p.body.pos.y;
    const float dl = std::sqrt(dx * dx + dy * dy);
    if (dl > 1e-3f) p.body.ori = Vec3{dx / dl, dy / dl, 0.0f};
    // The crossing against the jump: a climb the legs cannot make is
    // the column to be taken down, from its own top - the crossing's
    // surface voxel, the one the walk prices its block at. The core's
    // column is never touched, whatever its height - and the drop the
    // walk promises through a ceiling that was never opened is the
    // spade's work the same way: the first solid voxel in the fall's
    // way comes off, top down, one a stroke, until the drop is
    // honest air and the body walks it. The shaft opens beside the
    // core, above the rock of its own column, and the core's own
    // blocks are the one thing never touched.
    const int climb = tz < fz ? fz - tz : 0;
    int spade_z = -1;
    bool flight = false;
    if (climb > horde::Config::kWalkClimb) {
        // THE FRONTAL OATH: the advice hands back the crossing it
        // priced cheapest, and the cheapest crossing of a long mass
        // is a saddle over at its end - a walk along the base, a
        // stair dug SIDEWAYS into the body, a gallery that crawls
        // the wall all evening and never once tops out, for the
        // crossing it serves lies elsewhere than where the spade
        // bites. So the wall decides, not the counsel: of the four
        // neighbours, the face is the one solid at the standing head
        // whose run stands the tallest - and the stair is cut
        // entrance-first INTO that mass, a flight a stroke, over
        // the crest straight above it. No wall at the standing head
        // - a cliff across a gap, a crossing the legs would have to
        // be carried to - keeps the counsel's own column, as it
        // always was.
        int wx = cx, wy = cy, wz = -1;
        int best = -1;
        const int kFx[4] = {1, -1, 0, 0};
        const int kFy[4] = {0, 0, 1, -1};
        for (int n = 0; n < 4; ++n) {
            const int nx = cx + kFx[n], ny = cy + kFy[n];
            // The hanging face ranks here as well: open at the
            // chest and solid at the walking head is a wall the
            // body cannot walk under, and a passage mouthed
            // under such a lip starved whole packs - the old
            // probe called it no wall at all, no face was found,
            // and the spade stayed down while no surface the
            // walk could price existed under the lip. The run
            // of a hanging face climbs from its lowest hung
            // cell, and its crest ranks against the rest.
            const bool hanging =
                !w.map.solid(nx, ny, fz - 1) &&
                 w.map.solid(nx, ny, fz - 2);
            if (!hanging && !w.map.solid(nx, ny, fz - 1)) continue;
            int z0 = hanging ? fz - 2 : fz - 1;
            while (z0 > 0 && w.map.solid(nx, ny, z0 - 1)) --z0;
            const int c0 = fz - z0;
            if (c0 > best) {
                best = c0;
                wx = nx;
                wy = ny;
                wz = z0;
            }
        }
        if (best > 0) {
            tx = wx;
            ty = wy;
            tz = wz;
            spade_z = wz;
        } else {
            spade_z = tz;
        }
        flight = true;
    } else if (tz > fz) {
        for (int z = fz; z < tz; ++z) {
            if (w.map.solid(tx, ty, z)) { spade_z = z; break; }
        }
    }
    // The lane the stroke cuts runs three wide. A slot one cube
    // wide reads open to the field yet still pinches a body whose
    // box asks more room than a single column ever gives, and the
    // head chips at a breach its own legs cannot enter. So the
    // stroke takes the focus voxel and its two lateral mates at
    // once, the left and the right of it on the axis the walk
    // does not step along, and the lane is wide the whole way
    // down: the mates ride along only onto rock, the core holds
    // its blocks against any of the three, and each fallen voxel
    // carries its own BlockAction to the wire.
    const int fx = tx - cx, fy = ty - cy;
    const bool along_x = fx * fx >= fy * fy;
    const int lx = along_x ? 0 : 1;
    const int ly = along_x ? 1 : 0;
    if (spade_z >= 0) {
        p.input.mf = false;   // it works standing, not pressed at its wall
        // The line waits on its head - save the heel the line
        // has marooned: a follower pinned on a clock of its
        // own, its face one the line never opened for it,
        // swings the spade the head never swung for it. The
        // packed heel never reaches this, held within the
        // sight of its ahead as it is, and a follower on
        // walking ground draws no licence that reaches the stroke.
        if (p.ahead_id >= 0 && p.stuck_at < 0.0) return true;
        if (w.world_time < p.spade_at + w.horde_cfg.dig_seconds) return true;
        if (!w.map.solid(tx, ty, spade_z)) return true;   // the field has not caught up yet
        if (w.core_column_cell(tx, ty, spade_z)) return true;
        // The marker's ground holds the marker's word: the
        // zone takes no spade, the dead walk the last strides.
        if (w.core_zone_cell(tx, ty, spade_z)) return true;
        std::vector<Cell> removed;
        bool took = false;   // a stroke that moved nothing is no work
        if (flight) {
            // The staircase cut whole flights at a stroke: the
            // chip that came one voxel at a time walked the dead
            // into a breach their own bodies could not follow -
            // a door a cube wide is a wall to the box. So one
            // stroke takes the full flight: the strips run into
            // the face one a block, and each strip stands its
            // room a step higher than the strip before it, the
            // tread of each strip the wall mass below - never
            // touched. THE ROOM STANDS kStandHead AND HOPS TWO
            // MORE over it: a pocket just a body tall reads a
            // floor to the field and a wall to the jump, the
            // step the legs make of it being a hop that spends
            // the crown of its arc against whatever ceiling the
            // slot left standing - so a flight of body-tall
            // rooms cuts a stair the dead walk under and never
            // once take, and the gallery it mouths fills with
            // the stuck, the very cave the pack was found
            // milling in. Two clear over the stand is the arc
            // the climb asks, and the stair the stroke leaves
            // is a stair the dead actually climb.
            // The lane holds its three widths for the walk and
            // its shoulder besides: a wall standing at the side
            // of the trench presses the pack into the width of
            // its own line, and a head stalled in a pocket
            // queues the wave behind it with no room to be
            // overtaken in - the lane pressed to a cliff is a
            // second cave. So the stroke clears kDigLaneMargin
            // columns past each edge of the lane at the height
            // of the rooms it cuts, and a wall nearer than
            // three blocks to the walking line comes down with
            // the stroke: the core holds against every cell
            // still, the air rides along unharmed, and the
            // ground every tread stands on is left standing.
            for (int i = 0; i < kDigFlightDepth; ++i) {
                const int sx = tx + fx * i;
                const int sy = ty + fy * i;
                for (int j = -1 - kDigLaneMargin; j <= 1 + kDigLaneMargin; ++j) {
                    const int bx = sx + lx * j;
                    const int by = sy + ly * j;
                    for (int k = 0; k < horde::Config::kStandHead + 2; ++k) {
                        const int bz = fz - i - k;
                        if (bz < 0) continue;
                        if (!w.map.solid(bx, by, bz)) continue;
                        if (w.core_column_cell(bx, by, bz)) continue;
                        if (w.core_zone_cell(bx, by, bz)) continue;
                        if (w.map.destroy_point(bx, by, bz, &removed) <= 0)
                            continue;
                        took = true;
                        ByteWriter bw;
                        bw.write_u8(static_cast<uint8_t>(PacketId::BlockAction));
                        bw.write_u8(static_cast<uint8_t>(p.id));
                        bw.write_u8(static_cast<uint8_t>(kDestroyBlock));
                        bw.write_i32(bx);
                        bw.write_i32(by);
                        bw.write_i32(bz);
                        w.broadcast(bw, true);
                    }
                }
            }
        } else {
            for (int i = -1; i <= 1; ++i) {
                const int bx = tx + lx * i;
                const int by = ty + ly * i;
                if (i != 0 && !w.map.solid(bx, by, spade_z))
                    continue;   // a mate rides along only onto rock
                if (w.core_column_cell(bx, by, spade_z))
                    continue;   // the core holds, mate or focus
                if (w.core_zone_cell(bx, by, spade_z))
                    continue;   // its ground holds with it
                if (w.map.destroy_point(bx, by, spade_z, &removed) <= 0)
                    continue;
                took = true;
                ByteWriter bw;
                bw.write_u8(static_cast<uint8_t>(PacketId::BlockAction));
                bw.write_u8(static_cast<uint8_t>(p.id));
                bw.write_u8(static_cast<uint8_t>(kDestroyBlock));
                bw.write_i32(bx);
                bw.write_i32(by);
                bw.write_i32(spade_z);
                w.broadcast(bw, true);
            }
        }
        if (took) {
            w.touched(removed, false);
            p.spade_at = w.world_time;
            show_swing(p, w.horde_cfg.dig_seconds);
            return true;
        }
        // Nothing came off: the stroke bit bedrock or a face the
        // map had already spent, and work that moves nothing winds
        // no clock and holds no gate - the walker stands back on
        // the answers its legs owe, and the windows its stillness
        // owes score again.
        return false;
    }
    // A step, or a drop of honest air: walked, not spaded.
    p.input.mf = true;
    return true;
}

// The pack the terrain pinned, carried down its own road: every last
// resort spent - the windows counted, the hopped hops, the fling
// flung, the licence drawn, the line disbanded - and the head still
// stands on its stuck. The road it reads is the spade's own trace of
// the way home, and the first tread of it kTeleportAhead treads down
// that opens a floor the legs count, under the clearing a wave is
// born in, stands the head and its whole line up, their scores wiped
// and their order kept - the mercy walks them past the stretch the
// terrain refused, never off the road, never over a gate. What the
// walk still owes from there, the walk pays: no distance skipped
// that the route did not cross itself. Players pass through players,
// and the pile the carrying stands in one place walks apart in a
// step or two of its own - a wave born scattered reads the same.
void Zombies::teleport_pinned(Player& p) {
    if (!p.zombie || !p.alive || p.ahead_id >= 0) return;
    if (p.body.airborne) return;
    if (w.world_time - p.teleport_at < kTeleportAgain) return;
    const int cx = static_cast<int>(std::floor(p.body.pos.x));
    const int cy = static_cast<int>(std::floor(p.body.pos.y));
    // The road the pack reads: the spade's trace, the same way home
    // the advice names with - the legs' trace dies where the legs
    // do, and a head pinned is exactly there. No trace, no mercy.
    std::vector<horde::RouteCell> route;
    // The road must also run long enough to serve: a trace of a
    // few treads hands the pack nothing - the head pinned a stride
    // under the marker reads a road two treads long, and no mercy
    // rides it. Too short carries the same weight as none at all:
    // the ring takes both.
    const bool road_home = w.horde->trace_dig(cx, cy, route) &&
        route.size() > static_cast<size_t>(kTeleportAhead);
    if (!road_home) {
        // The probe: a head owed the road learns that the spade walk
        // holds no road home from where it stands - the one reading
        // a stuck map wants first.
        if (w.map_probe && w.world_time - p.probe_at >= kProbeAgain) {
            const int fz = static_cast<int>(
                std::floor(p.body.pos.z + 2.25f));
            p.probe_at = w.world_time;
            w.log("probe %d: the pinned head at %d,%d,%d reads no road"
                " home the spade walk holds",
                p.id, cx, cy, fz);
        }
        // The ring takes what the road cannot serve: a head
        // pinned where the spade walk holds no trace home - a
        // bridge, a plateau, a roof the maze raised it onto -
        // keeps its line shelved behind it to the end of time,
        // for no other mercy was written for it. So the ground
        // itself is read instead: ring by ring around the stuck
        // spot, the first floor either walk counts, and the
        // whole line rides there - back on a road, a stride
        // from where it stood, whatever terrain had swallowed
        // it.
        int bx = -1, by = 0, bz = 0;
        for (int r = 2; bx < 0 && r <= 32; ++r) {
            for (int dx = -r; dx <= r && bx < 0; ++dx) {
                const int ex = r - std::abs(dx);
                for (int dy = -ex; dy <= ex; ++dy) {
                    if (std::abs(dy) != ex && std::abs(dx) != r)
                        continue;   // the ring alone: the inner
                                    // rings were read before
                    const int qx = cx + dx, qy = cy + dy;
                    if (qx < 0 || qy < 0 || qx > 511 || qy > 511)
                        continue;
                    const int zl = w.horde->stand_floor(qx, qy);
                    if (zl < 0) continue;
                    if (w.horde->distance(qx, qy, zl) < 0 &&
                        w.horde->distance(qx, qy, zl - 1) < 0 &&
                        w.horde->dig_distance(qx, qy, zl) < 0 &&
                        w.horde->dig_distance(qx, qy, zl - 1) < 0)
                        continue;   // neither walk counts it
                    bx = qx; by = qy; bz = zl;
                    break;
                }
            }
        }
        if (bx < 0) return;   // no counted ground around: stands
        std::vector<Player*> line{&p};
        for (size_t k = 0; k < line.size(); ++k) {
            const int ahead = line[k]->id;
            for (auto& q : w.players) {
                if (!q || !q->zombie || !q->alive) continue;
                if (q->ahead_id != ahead) continue;
                line.push_back(q.get());
            }
        }
        const Vec3 dest{static_cast<float>(bx) + 0.5f,
                        static_cast<float>(by) + 0.5f,
                        static_cast<float>(bz) - 2.4f};
        for (Player* q : line) {
            q->body = physics::Body{};
            q->body.pos = dest;
            q->body.eye = dest;
            q->input = physics::Input{};
            q->foot_dist = -1;
            q->stall_windows = 0;
            q->stuck_at = -1.0;
            q->dig_watch_at = -1.0;
            q->detour_at = -1.0;
            q->walk_ref = dest;
            q->walk_ref_at = w.world_time;
            q->teleport_at = w.world_time;
            q->spade_at = -1e9;
        }
        w.log("the ring carried a pinned pack back to a walk at"
            " %d, %d", bx, by);
        return;
    }
    // The road is measured in treads, not strides: a climb's treads
    // stack over the stuck spot's own columns, and a mercy that
    // measured the carry in strides would read every tread of a
    // vertical road as a stride from where the pack stood - the pin
    // under a pyramid's floor was exactly that, treads twelve deep
    // in the way home and four cells from the wall, and no tread
    // ever cleared the old stride's test, so the mercy that owed
    // its carry carried nobody anywhere. kTeleportAhead treads down
    // the way home is the progress the mercy rides, flat or
    // climbing.
    for (size_t i = kTeleportAhead; i < route.size(); ++i) {
        const horde::RouteCell& at = route[i];
        const int zl = w.horde->stand_floor(at.x, at.y);
        if (zl < 0) continue;   // no legs-counted floor the born clear above
        // The whole line of it, link by link: whoever follows the
        // head, and whoever follows them, comes along.
        std::vector<Player*> line{&p};
        for (size_t k = 0; k < line.size(); ++k) {
            const int ahead = line[k]->id;
            for (auto& q : w.players) {
                if (!q || !q->zombie || !q->alive) continue;
                if (q->ahead_id != ahead) continue;
                line.push_back(q.get());
            }
        }
        const Vec3 dest{static_cast<float>(at.x) + 0.5f,
                        static_cast<float>(at.y) + 0.5f,
                        static_cast<float>(zl) - 2.4f};
        for (Player* q : line) {
            q->body = physics::Body{};
            q->body.pos = dest;
            q->body.eye = dest;
            q->input = physics::Input{};
            q->foot_dist = -1;
            q->stall_windows = 0;
            q->stuck_at = -1.0;
            q->dig_watch_at = -1.0;
            q->detour_at = -1.0;
            q->walk_ref = dest;
            q->walk_ref_at = w.world_time;
            q->teleport_at = w.world_time;
            q->spade_at = -1e9;   // the carried hold no face behind them
        }
        w.log("the road carried a pinned pack %d treads, to %d, %d",
            static_cast<int>(i), at.x, at.y);
        return;
    }
}

// The crossing the field prices one jump is taken as one jump. A
// plain hop with a walk behind it mounts the lip of two the way
// any player mounts it: risen alongside the face, the physics own
// climb lifts the last block and spends half the run braking on
// the tread - the sweep of the tall pounce, thrown from a
// standstill, spends the stair whole. So the walker under a
// crossing the advice prices holds the key at its approach and
// lets the physics spend it, tick after tick, the flight its own
// cadence: grounded again under the same crossing, it presses.
// The ponce stays the stuck clock alone - a wall that owes no
// jump lands the walker and keeps the fling it is owed.
void Zombies::vault_crossing(Player& p, int fz, int tz, float gap) {
    if (fz - tz != horde::Config::kWalkClimb) return;
    if (gap > kVaultReach) return;
    if (p.body.airborne) return;
    p.input.jump = true;
}

// A walker that walks out of the pack hands its line over, so the
// single file of the waves keeps both its shape and its road:
// whoever followed it follows whoever it followed, and the corner
// tail passes the same hand down. The brute was a door in the wall
// of the walk only while it walked the walk.
void Zombies::hand_pack_over(Player& p) {
    const int hand = p.ahead_id;
    for (auto& qq : w.players) {
        if (!qq || !qq->zombie || !qq->alive) continue;
        if (qq->ahead_id != p.id) continue;
        qq->ahead_id = hand;
    }
    if (p.spawn_corner >= 0 &&
        w.waves->pack_tail[p.spawn_corner] == p.id)
        w.waves->pack_tail[p.spawn_corner] = hand;
    p.ahead_id = -1;
}

// The facing column of a walker, cast on the map: the column ahead on
// the axis its aim runs down, told at the foot, the head and the sky
// over it. The body is two blocks tall where it stands, so the foot
// and the head are the two cells the way ahead would have it walk
// into, and the sky is the third.
void Zombies::face_ahead(Player& p, int cx, int cy, int fz, int& fx, int& fy, bool& foot, bool& head, bool& sky) {
    int sx = 0, sy = 0;
    if (std::fabs(p.body.ori.x) >= std::fabs(p.body.ori.y))
        sx = p.body.ori.x > 0.0f ? 1 : -1;
    else
        sy = p.body.ori.y > 0.0f ? 1 : -1;
    fx = cx + sx;
    fy = cy + sy;
    foot = w.map.solid(fx, fy, fz - 1);
    head = w.map.solid(fx, fy, fz);
    sky = w.map.solid(fx, fy, fz + 1);
}

// The hop the way ahead asks of any walker: a stair of one block or
// two under an open sky is taken the moment the face reads it, never
// held back for a stuck clock - a wall or a lip is not a stair, and
// the mind that walks the body answers those in its own words.
void Zombies::hop_step(Player& p, int cx, int cy, int fz) {
    int fx = 0, fy = 0;
    bool foot = false, head = false, sky = false;
    face_ahead(p, cx, cy, fz, fx, fy, foot, head, sky);
    if (!foot && !head) return;
    if (!sky) p.input.jump = true;
}

// The hunt of the Spitter and the Leaper: the person the horde
// names is the road, and the walk to them is the same walk the
// horde walks to the core - a field of this hunt, flooded
// from the person it names and refreshed while they hunt - so the
// way past a wall is the way of the field, around and over and never
// through, as it never was for the pack. The word of the field
// steers first; the straight press at the person is the word a
// walker falls back to where the field holds its silence. The
// Leaper presses the whole way, to the teeth; a Boomer handed the
// chase presses the same, for its burst is a tooth of contact; the
// Spitter holds its own ground inside the reach of the spit and
// lets the acid close.
// A stair either way is hopped where the face reads it, and the
// common answers hold - the hop, the fling - all but the road:
// the mercy rides the walk to the core, and the hunt never rides.
void Zombies::hunt_tick(Player& p, int cx, int cy, int fz) {
    const Player* t = w.hunt_focus_;
    if (t == nullptr || !t->alive) return;   // nobody: the hunt stands
    const float dx = t->body.pos.x - p.body.pos.x;
    const float dy = t->body.pos.y - p.body.pos.y;
    const float d = std::sqrt(dx * dx + dy * dy);
    int hx = cx, hy = cy;
    const bool stepped = w.horde->hunt_step(cx, cy, hx, hy);
    if (stepped) {
        const float ax = static_cast<float>(hx) + 0.5f -
                         p.body.pos.x;
        const float ay = static_cast<float>(hy) + 0.5f -
                         p.body.pos.y;
        const float al = std::sqrt(ax * ax + ay * ay);
        if (al > 1e-3f) p.body.ori = Vec3{ax / al, ay / al, 0.0f};
    } else if (d > 1e-3f) {
        p.body.ori = Vec3{dx / d, dy / d, 0.0f};
    }
    // The stand, kept inside the band the tuning draws: no nearer
    // than the band's own edge lets stand, and a breath the walls
    // shut out hands the walker back to the road, for a stand
    // without a riding line holds nothing.
    const float band_stand = std::max(1.0f, std::min(
        kSpitHold, static_cast<float>(spitter.range)));
    const bool breath = p.brute != kSpitter ||
                        p.spit_off <= kSpitOffShut;
    if (p.brute == kSpitter && breath && d > 1e-3f &&
        d < band_stand) {
        // The person walked the band in, the line holds, and the
        // stand keeps the distance it was made to keep: a plain
        // walk back out to the edge the band draws. The arc and
        // the pool are the only teeth this brute carries, and
        // the shuffle back is the run the hunted gets to make.
        p.body.ori = Vec3{-dx / d, -dy / d, 0.0f};
        p.input.mf = true;
        p.input.sprint = false;
    } else {
        p.input.mf = p.brute == kLeaper || p.brute == kBoomer ||
                      d > band_stand || !breath;
        p.input.sprint = d > kHuntSprint;
    }
    if (!p.body.airborne) hop_step(p, cx, cy, fz);
    // The hunt probe, at its own beat: what the field holds for
    // the column underfoot and the step it lends. A hunter lost
    // on a slope reads a field of no word about it, and the line
    // says so aloud - the reading a stuck chase
    // begins with. -1 is that silence; the step is the cell the
    // walk names, or none, and the body presses straight.
    if (w.map_probe && w.world_time - p.hunt_probe_at >= kProbeAgain) {
        p.hunt_probe_at = w.world_time;
        const int field = w.horde->hunt_reach(cx, cy);
        if (stepped)
            w.log("hunt %d: at %d,%d,%d the person is %.1f away, the "
                "field reads %d, the step is %d,%d",
                p.id, cx, cy, fz, d, field, hx, hy);
        else
            w.log("hunt %d: at %d,%d,%d the person is %.1f away, the "
                "field reads %d, no step",
                p.id, cx, cy, fz, d, field);
    }
}

// The hunter's leap, a leaper's own: the arc the chase takes when
// the ground around the person lends it. Two flights and a stand
// between them - the flight out to a perch that stands above the
// person, the coil upon it that says the pounce is owed, and the
// pounce itself, an arc at where the person is going. Every leg is
// loud: the perch is plain to see, the coil plainer in its squat,
// and both buy the hunted their beat to move.
// The coil between the two flights: a squat held half a second
// to one, the tuning holds its ceiling and the draw rides
// under it - the person earns their beat to read the squat and
// move before the pounce takes them, and the pounce owes them
// the shorter read a beat that brief buys.
double Zombies::coil_hold() {
    const double draw =
        std::uniform_real_distribution<double>(0.0, 1.0)(w.rng);
    const double top = std::max(0.5, std::min(1.0, leap_hold));
    return 0.5 + (top - 0.5) * draw;
}

void Zombies::leap_start(Player& p, const Vec3& to, const double due, const int stage) {
    p.leap_stage = stage;
    p.leap_until = w.world_time + due;
    p.leap_due = due;
    p.leap_to = to;
    const float dx = to.x - p.body.pos.x;
    const float dy = to.y - p.body.pos.y;
    const float l = std::sqrt(dx * dx + dy * dy);
    if (l > 1e-3f) p.body.ori = Vec3{dx / l, dy / l, 0.0f};
    if (!p.body.airborne) p.input.jump = true;
}

void Zombies::leap_fly(Player& p) {
    const double left = p.leap_until - w.world_time;
    const double gone = p.leap_due - left;
    if (left <= 0.0 || (!p.body.airborne && gone > 0.1)) {
        // The touchdown, or the ground that never let it go: the
        // perch coil stands next, or the chase walks on again.
        p.body.vel = Vec3{0.0f, 0.0f, 0.0f};
        if (p.leap_stage == 1) {
            p.leap_stage = 2;
            p.leap_until = w.world_time + coil_hold();
        } else {
            p.leap_stage = 0;
            p.leap_ready = w.world_time + leap_every;
        }
        return;
    }
    // The flight steers itself whole: every tick its own line and
    // its own speed, the share of what it still owes - and a lift
    // at the takeoff that thins on the way, so the road reads as
    // an arc in the air, never a throw of a dice.
    // The pounce is a homing one: the person the coil sprang
    // at keeps their feet while the flight is in the air, and a
    // flight aimed only at where they stood lands where they
    // stood - a miss the whole perch was never owed. So the
    // pounce reads its person every tick of its flight and
    // flies at where they stand, the flight steering itself
    // whole already; the perch flight keeps its fixed landing,
    // for a perch is a place, and the person is not.
    if (p.leap_stage == 3) {
        const Player* t = w.hunt_focus_;
        if (t != nullptr && t->alive) {
            p.leap_to.x = t->body.pos.x;
            p.leap_to.y = t->body.pos.y;
            p.leap_to.z = t->body.pos.z;
        }
    }
    double hold = left;
    if (hold < 0.02) hold = 0.02;
    const float inv = 32.0f * static_cast<float>(hold);
    p.input = physics::Input{};
    p.body.vel.x = (p.leap_to.x - p.body.pos.x) / inv;
    p.body.vel.y = (p.leap_to.y - p.body.pos.y) / inv;
    p.body.vel.z = (p.leap_to.z - p.body.pos.z) / inv -
                   kLeapLift * static_cast<float>(hold);
}

void Zombies::leap_tick(Player& p, int cx, int cy, int fz) {
    // The flights steer themselves; this is the rest of it.
    if (p.leap_stage == 1 || p.leap_stage == 3) return;
    const Player* t = w.hunt_focus_;
    if (t == nullptr || !t->alive) {
        if (p.leap_stage == 2) p.leap_stage = 0;
        return;   // nobody to spring at: the hunt stands
    }
    const float sdx = t->body.pos.x - p.body.pos.x;
    const float sdy = t->body.pos.y - p.body.pos.y;
    const float sd = std::sqrt(sdx * sdx + sdy * sdy);
    if (p.leap_stage == 2) {
        // The coil: it squats its ground, the person given their
        // beat to read it, and the spring takes the line to where
        // the person is going, not where they stand.
        p.input = physics::Input{};
        p.input.crouch = true;
        if (sd > 1e-3f)
            p.body.ori = Vec3{sdx / sd, sdy / sd, 0.0f};
        if (w.world_time < p.leap_until) return;
        const double due =
            std::max(0.4, std::min(1.5, static_cast<double>(sd) / 20.0));
        const float lead = static_cast<float>(due) * 0.7f;
        const int px = static_cast<int>(std::floor(
            t->body.pos.x + t->body.vel.x * 32.0f * lead));
        const int py = static_cast<int>(std::floor(
            t->body.pos.y + t->body.vel.y * 32.0f * lead));
        // The pounce lands where the person stands, at the
        // height they stand at: the ground top the old read flew
        // at is the surface under their feet, and a pounce
        // flown at the floor lands a body short of the person
        // every time. The coil aims the flight at the person,
        // and the flight itself homes in on them below.
        Vec3 to{px + 0.5f, py + 0.5f, t->body.pos.z};
        if (px < 1 || py < 1 || px > 510 || py > 510) {
            to.x = t->body.pos.x;
            to.y = t->body.pos.y;
        }
        leap_start(p, to, due, 3);
        const Vec3 at{p.body.pos.x, p.body.pos.y, p.body.pos.z + 0.6f};
        w.vapour(0, proto::SmokeStyle::Ground, at, 2, 0x80, 0x10,
               0x10, 0x70, 3, 2);
        return;
    }
    // The chase asks for its perch: no arc while the cooldown
    // stands, no arc in the air, and the person closer than half
    // a perch earns the coil at once, sprung from the ground.
    if (w.world_time < p.leap_ready || p.body.airborne) return;
    const float perch = static_cast<float>(leap_perch);
    if (sd < perch * 0.5f) {
        p.leap_stage = 2;
        p.leap_until = w.world_time + coil_hold();
        return;
    }
    // The country of the pattern: the chase walks the map until
    // the person stands about this many blocks off, and only
    // then do the two flights begin - the perch first, the
    // pounce from it.
    if (sd > static_cast<float>(leap_country))
        return;   // out of its country: it walks the map
    // The perch ring: a ledge kPerchRise above the person's own
    // ground, set perch out around them, its own side preferred.
    const int px = static_cast<int>(std::floor(t->body.pos.x));
    const int py = static_cast<int>(std::floor(t->body.pos.y));
    const int stand = w.map.get_z(px, py);
    int best_x = -1, best_y = 0, best_z = stand;
    double best = 0.0;
    static constexpr double kPi = 3.141592653589793;
    for (int a = 0; a < 24; ++a) {
        const double ang = a * (2.0 * kPi / 24.0);
        const int qx = px + static_cast<int>(std::lround(
            std::cos(ang) * leap_perch));
        const int qy = py + static_cast<int>(std::lround(
            std::sin(ang) * leap_perch));
        if (qx < 1 || qy < 1 || qx > 510 || qy > 510) continue;
        const int qz = w.map.get_z(qx, qy);
        if (qz > stand - kPerchRise) continue;   // no ledge there
        const double side =
            (qx - px) * (p.body.pos.x - t->body.pos.x) +
            (qy - py) * (p.body.pos.y - t->body.pos.y);
        const double score =
            (stand - qz) + (side > 0.0 ? 2.0 : 0.0);
        if (score > best) {
            best = score;
            best_x = qx;
            best_y = qy;
            best_z = qz;
        }
    }
    if (best_x < 0) return;   // nothing stands: it keeps walking
    const Vec3 to{best_x + 0.5f, best_y + 0.5f,
                  static_cast<float>(best_z)};
    const double due = std::max(0.8, std::min(2.2,
        static_cast<double>(std::sqrt(
            (to.x - p.body.pos.x) * (to.x - p.body.pos.x) +
            (to.y - p.body.pos.y) * (to.y - p.body.pos.y))) / 20.0));
    leap_start(p, to, due, 1);
    const Vec3 at{p.body.pos.x, p.body.pos.y, p.body.pos.z + 0.6f};
    w.vapour(0, proto::SmokeStyle::Ground, at, 2, 0x80, 0x10,
           0x10, 0x70, 3, 2);
}

// The Boomer: a bladder on legs that walks the wave to the person,
// the wall, or the core, and lights at whichever it meets first.
// The flare it walks under is a dark orange, and once the wick
// is lit the skin and the highlight blink a shade against its
// dim mate - plain red on red for the last stretch - while the
// mark it carries pulses the head the skin packs, the skull
// growing and returning quicker as the wick shortens; the end
// is a burst that
// carves the ground it stood on and bites whatever stands in it,
// its own side as much as the people's. A wall built to stop it
// becomes the very thing it answers for: the wise shoot it while
// it is still out among its own.
void Zombies::boomer_tick(Player& p) {
    if (p.brute != kBoomer) return;
    const int cx = static_cast<int>(std::floor(p.body.pos.x));
    const int cy = static_cast<int>(std::floor(p.body.pos.y));
    const int fz = static_cast<int>(std::floor(
        p.body.pos.z + 2.25f));
    if (p.bomb_at < 0.0) {
        // The unlit wick: a person in its reach, a wall it has
        // pressed against, or the core underfoot light it.
        bool met = false;
        for (auto& q : w.players) {
            if (!q || !q->alive || q->zombie) continue;
            const float dx = q->body.pos.x - p.body.pos.x;
            const float dy = q->body.pos.y - p.body.pos.y;
            if (dx * dx + dy * dy <=
                static_cast<float>(boomer_arm) *
                static_cast<float>(boomer_arm)) {
                met = true;
                break;
            }
        }
        const bool pinned = p.stuck_at >= 0.0 &&
                            w.world_time - p.stuck_at >= kBoomStuck;
        if (met || pinned || zombie_at_core(cx, cy, fz)) {
            p.bomb_at = w.world_time + boomer_fuse;
            p.bomb_beat_at = w.world_time;
            p.bomb_red = true;
        }
        return;
    }
    if (w.world_time >= p.bomb_at) {
        // The burst: it dies on its own word, and the fall says
        // the rest.
        w.kill(p, nullptr, kGrenadeKill);
        return;
    }
    // The blink, on a beat that quickens as the wick shortens:
    // the shade flips between a colour and its dim mate - plain
    // red once the last stretch begins - and the flag the mark
    // carries says the head itself, that the skin the player
    // packs may pulse its skull at the beat and flash the black
    // voxels of its head in the shade. A little smoke at its
    // feet says the count aloud.
    if (w.world_time >= p.bomb_beat_at) {
        const double rest = p.bomb_at - w.world_time;
        const double beat = std::max(
            0.12, rest * 0.5 / std::max(0.1, boomer_fuse));
        p.bomb_beat_at = w.world_time + beat;
        const bool red = rest <= boomer_red_lead;
        p.bomb_red = !p.bomb_red;
        const uint32_t shade = red
            ? (p.bomb_red ? kBoomRed : kBoomRedDim)
            : (p.bomb_red ? kBoomOrange : kBoomOrangeDim);
        w.send_mark(p, shade,
                  static_cast<uint8_t>(1) | kMarkHeadPulse);
        const Vec3 at{p.body.pos.x, p.body.pos.y,
                      p.body.pos.z + 0.5f};
        const uint8_t shade_r =
            static_cast<uint8_t>((shade >> 16) & 0xFFu);
        const uint8_t shade_g =
            static_cast<uint8_t>((shade >> 8) & 0xFFu);
        const uint8_t shade_b =
            static_cast<uint8_t>(shade & 0xFFu);
        // The bed at its feet stays, thicker than before, and a
        // column of its own colour rises off its head at every
        // beat: the beats themselves quicken as the wick goes,
        // so the plume pulses the count out loud.
        w.vapour(0, proto::SmokeStyle::Ground, at, 2,
               shade_r, shade_g, shade_b, 0x70, 2, 1);
        w.vapour(1, proto::SmokeStyle::Column, at, 1,
               shade_r, shade_g, shade_b, 0xC0, 15, 5);
    }
}

void Zombies::boom_blast(Player& p) {
    const Vec3 c{p.body.pos.x, p.body.pos.y, p.body.pos.z};
    const int bx = static_cast<int>(std::floor(c.x));
    const int by = static_cast<int>(std::floor(c.y));
    const int bz = static_cast<int>(std::floor(c.z));
    // The dig: a hole two blocks each way and four high, brooked
    // by nothing, the core's own column kept whole against it.
    std::vector<Cell> removed;
    bool dug = false;
    for (int dx = -2; dx <= 2; ++dx)
        for (int dy = -2; dy <= 2; ++dy)
            for (int dz = -3; dz <= 0; ++dz) {
                const int X = bx + dx;
                const int Y = by + dy;
                const int Z = bz + dz;
                if (!w.map.solid(X, Y, Z)) continue;
                if (w.core_column_cell(X, Y, Z)) continue;
                if (w.core_zone_cell(X, Y, Z)) continue;
                w.map.destroy_point(X, Y, Z, &removed);
                ByteWriter bw;
                bw.write_u8(static_cast<uint8_t>(PacketId::BlockAction));
                bw.write_u8(static_cast<uint8_t>(p.id));
                bw.write_u8(static_cast<uint8_t>(kDestroyBlock));
                bw.write_i32(X);
                bw.write_i32(Y);
                bw.write_i32(Z);
                w.broadcast(bw, true);
                dug = true;
            }
    if (dug) w.touched(removed, false);
    // The bite: the grenade's own blast, the same box of reach,
    // the same fall with distance, the same wall between - each
    // body it sees pays the grenade's own toll, dead side and
    // people alike, and a boomer caught in a boomer's burst goes
    // with it, the chain ending where the sight lines no longer
    // read.
    for (auto& q : w.players) {
        if (!q || !q->alive || q.get() == &p) continue;
        if (!q->playing()) continue;
        const float dmg =
            nade::blast_damage(&w.phys_map, c, q->body.pos);
        if (static_cast<int>(dmg) <= 0) continue;
        w.set_hp(*q, q->hp - static_cast<int>(dmg), nullptr,
               kGrenadeKill, &c);
    }
    // The core, when the burst reaches its ground: the dig brims
    // four cells out, and the core standing in them pays.
    if (w.horde->near_core(bx, by, 4))
        w.horde->on_core_damaged(boomer_core_hurt);
    // The say: the rocket's own burst, the one the fork stood
    // behind - a blast style the client paints at a stroke: the
    // wide clouds, the light that dies in half a second with
    // the boom riding it, then the dark smoke that climbs. A
    // client that knows no blast reads a plain cloud instead.
    const Vec3 at{bx + 0.5f, by + 0.5f, bz + 1.0f};
    w.vapour(0, proto::SmokeStyle::Blast, at, 4, 0xE0, 0x60, 0x00,
           0xB0, 8, 2);
}

// The Breaker: the core is the road entire, and the line between is
// walked as straight as the map allows the aim - no field, no
// advice, no detour a cliff asks for, and falls are walked honestly
// off every edge on the way. What stands on the line comes down:
// all of it alike, the stair of one as much as the wall, carved at
// the face, the focus column and its two mates, a cut four high at
// the walker's own pace of stroke, onto rock only - the air
// rides along unharmed and the core holds against every cell, for
// the teeth answer the core standing on its own ground, as they do
// for any walker that arrives. The charge sprints while the march
// is long, and walks the line in close. And the line is a siege of
// the last stretch only: outside breaker_dig_range blocks of the
// core the breaker walks the horde's road like any walker, and
// steer_zombie hands it to this tick at the edge of that band.
void Zombies::breaker_tick(Player& p, int cx, int cy, int fz) {
    const float dx = static_cast<float>(w.horde_cfg.core_x) + 0.5f -
                     p.body.pos.x;
    const float dy = static_cast<float>(w.horde_cfg.core_y) + 0.5f -
                     p.body.pos.y;
    const float d = std::sqrt(dx * dx + dy * dy);
    if (d > 1e-3f) p.body.ori = Vec3{dx / d, dy / d, 0.0f};
    p.input.mf = true;
    p.input.sprint = d > kBreakerCharge;
    if (p.body.airborne) return;
    int fx = 0, fy = 0;
    bool foot = false, head = false, sky = false;
    face_ahead(p, cx, cy, fz, fx, fy, foot, head, sky);
    if (!foot && !head) return;   // the line is open: walk it
    // Everything on the line comes down, even the stair of one
    // a walker would hop: the dig buys its own road twice over.
    // Only when there is no licence to dig at all does the old
    // stair-hop mercy stand in its place.
    if (!w.horde_cfg.dig) {
        if (!sky)
            p.input.jump = true;   // no licence to dig: the stair-hop
        return;
    }
    if (w.world_time < p.spade_at + breaker_stroke) return;
    // The stroke, standing at the face: the walker stops pressing
    // and works, mates onto rock only, never the core column, and
    // every voxel that comes off carries its own word to the wire.
    p.input.mf = false;
    const int lx = fx - cx != 0 ? 0 : 1;
    const int ly = fx - cx != 0 ? 1 : 0;
    bool stroked = false;
    std::vector<Cell> removed;
    // THE CORE ABOVE THE FEET: the line this walker walks is flat,
    // and a core stood over its head has no flat road to it - the
    // tank under a pyramid paces the pocket of the foundations at
    // its own level, tunnelling wall after wall that never rise a
    // block toward the marker overhead, and the pack waits on it
    // the while. So when the core's ground stands more than a
    // jump over the feet and the face ahead is a run taller than
    // the jump, the stroke climbs instead of flattening: the
    // flight the dig walk's oath cuts into a wall - strips one
    // higher a column in, their treads the mass below - goes in
    // entrance-first, over the crest of whatever it meets, and
    // the crest it tops out at is the road on, for the line is
    // aimed at the core and the core is up. A face the jump
    // could take keeps the flat road it always had: a stair of
    // one comes down, and a gentle slope is walked, not canyoned
    // a flight a stroke.
    const bool core_above =
        fz + 1 - w.zone->core_ground_z > horde::Config::kWalkClimb;
    int climb = 0;
    if (core_above && foot) {
        int z0 = fz - 1;
        while (z0 > 0 && w.map.solid(fx, fy, z0 - 1)) --z0;
        climb = fz - z0 + 1;
    }
    if (climb > horde::Config::kWalkClimb) {
        // The flight: the same strips and the same lane the oath
        // cuts, and the same guards - the core holds every cell of
        // its column, and a voxel that did not come off tells no
        // lie to the wire and winds no clock.
        const int gx = fx - cx, gy = fy - cy;
        for (int i = 0; i < kDigFlightDepth; ++i) {
            const int sx = fx + gx * i;
            const int sy = fy + gy * i;
            for (int j = -1 - kDigLaneMargin; j <= 1 + kDigLaneMargin;
                 ++j) {
                const int bx = sx + lx * j;
                const int by = sy + ly * j;
                for (int k = 0; k < horde::Config::kStandHead + 2; ++k) {
                    const int bz = fz - i - k;
                    if (bz < 0) continue;
                    if (!w.map.solid(bx, by, bz)) continue;
                    if (w.core_column_cell(bx, by, bz)) continue;
                    if (w.core_zone_cell(bx, by, bz)) continue;
                    if (w.map.destroy_point(bx, by, bz, &removed) <= 0)
                        continue;
                    ByteWriter bw;
                    bw.write_u8(static_cast<uint8_t>(
                        PacketId::BlockAction));
                    bw.write_u8(static_cast<uint8_t>(p.id));
                    bw.write_u8(static_cast<uint8_t>(kDestroyBlock));
                    bw.write_i32(bx);
                    bw.write_i32(by);
                    bw.write_i32(bz);
                    w.broadcast(bw, true);
                    stroked = true;
                }
            }
        }
    } else {
    // The cut stands four high over the ground it walks, three
    // mates wide: its own way through, and what the wave behind
    // it makes of the breach is the business of the wave. The
    // road was an experiment, and the experiment is over.
    for (int i = -1; i <= 1; ++i) {
        const int bx = fx + lx * i;
        const int by = fy + ly * i;
        for (int z = fz - 3; z <= fz; ++z) {
            if (!w.map.solid(bx, by, z)) continue;
            if (w.core_column_cell(bx, by, z)) continue;
            if (w.core_zone_cell(bx, by, z)) continue;
            if (w.map.destroy_point(bx, by, z, &removed) <= 0)
                continue;
            ByteWriter bw;
            bw.write_u8(static_cast<uint8_t>(PacketId::BlockAction));
            bw.write_u8(static_cast<uint8_t>(p.id));
            bw.write_u8(static_cast<uint8_t>(kDestroyBlock));
            bw.write_i32(bx);
            bw.write_i32(by);
            bw.write_i32(z);
            w.broadcast(bw, true);
            stroked = true;
        }
    }
    }
    if (stroked) {
        w.touched(removed, false);
        p.spade_at = w.world_time;
        show_swing(p, breaker_stroke);
    }
}

// The healer never leads: with nobody to follow it takes its place
// behind the walker nearest it, inside the span a shadow keeps - or,
// alone on the field with nothing to shadow, it walks the field
// itself, a leader of nobody for as long as it stands alone. The
// pack it sheds finds a different head, so no walker ever walks
// behind a healer.
bool Zombies::follow_the_near(Player& p) {
    Player* shadow = nullptr;
    float best = -1.0f;
    for (auto& qq : w.players) {
        if (!qq || !qq->zombie || !qq->alive || qq.get() == &p)
            continue;
        const float ddx = qq->body.pos.x - p.body.pos.x;
        const float ddy = qq->body.pos.y - p.body.pos.y;
        const float dd2 = ddx * ddx + ddy * ddy;
        if (shadow == nullptr || dd2 < best) {
            best = dd2;
            shadow = qq.get();
        }
    }
    if (shadow == nullptr || best > kHealJoin * kHealJoin) return false;
    p.ahead_id = shadow->id;
    return true;
}

// A zombie's mind: its pack walks one path - it holds at the heel of the
// zombie in front, and the one at the head reads the field, towards the
// core. The field is the walk without the spade - stairs, ramps and
// notches, never a wall hacked through - and a stuck one jumps for the
// step it could not make.
void Zombies::steer_zombie(Player& p) {
    p.input = physics::Input{};
    const int cx = static_cast<int>(std::floor(p.body.pos.x));
    const int cy = static_cast<int>(std::floor(p.body.pos.y));
    // The floor its feet are on: the lowest probe of the standing box,
    // truncated to the voxel - the same reading the surfaces are. The
    // advice is taken from HERE, so the field is read from the ground
    // the zombie truly stands on, not from whatever bargain its column
    // keeps under it; the yo-yo of a leader sent after a floor its
    // legs can never reach is advised out of existence.
    const int fz = static_cast<int>(std::floor(p.body.pos.z + 2.25f));
    // The print of the heel: every half-pace of ground truly stood
    // on is set into the ring, in the order it was walked. Nothing
    // is printed in the air - a flung body crosses ground no
    // following leg may tread; the next print says where it walked
    // on from wherever it came down.
    if (!p.body.airborne) {
        const float prx = p.body.pos.x - p.heel_ref_x;
        const float pry = p.body.pos.y - p.heel_ref_y;
        if (prx * prx + pry * pry >= 0.25f) {
            p.heel_x[p.heel_head] = p.body.pos.x;
            p.heel_y[p.heel_head] = p.body.pos.y;
            p.heel_seq[p.heel_head] = heel_stamp();
            p.heel_ref_x = p.body.pos.x;
            p.heel_ref_y = p.body.pos.y;
            p.heel_head = (p.heel_head + 1) % Player::kHeelN;
        }
    }
    // The crowd: players pass through players in this game, so the horde
    // keeps itself apart - a soft push off any of its own inside one
    // block of reach, the weight fading with the room between them.
    // A fresh one is spared for its first seconds: it walks out of the
    // pile through its own, and they walk through it, until the wave
    // has its shape back.
    // And the pack's own head is no source of the push, for the head
    // is the very door the line pours through: the breach it opens
    // stands on the ground its own two feet hold, and a heel shoved
    // off the one that opens the way is a heel kept from the way
    // forever - the pack masses at its head and pours past it, the
    // leader keeps its ground.
    Vec3 sep{};
    for (const auto& qq : w.players) {
        if (!qq || qq.get() == &p || !qq->zombie || !qq->alive) continue;
        if (qq->ahead_id < 0) continue;   // the head is the door
        if (w.world_time - qq->born_at < kZombieSettle) continue;
        const float dx = p.body.pos.x - qq->body.pos.x;
        const float dy = p.body.pos.y - qq->body.pos.y;
        const float d2 = dx * dx + dy * dy;
        if (d2 < 1e-6f) {   // stood in the same skin: part by number
            sep.x += (p.id & 1) != 0 ? 0.5f : -0.5f;
            sep.y += (p.id & 2) != 0 ? 0.5f : -0.5f;
            continue;
        }
        if (d2 >= 1.0f) continue;
        const float d = std::sqrt(d2);
        const float w = 1.0f - d;
        sep.x += dx / d * w;
        sep.y += dy / d * w;
    }
    if (zombie_at_core(cx, cy, fz)) {
        // It bites, it does not walk - but it still shuffles its
        // neighbours out of its skin. One roofing the room the core
        // hides in is not eating through the rock by standing over
        // it: it walks on, it digs, it comes down for a real bite.
        const float sl = std::sqrt(sep.x * sep.x + sep.y * sep.y);
        if (sl > 0.15f) {
            p.body.ori = Vec3{sep.x / sl, sep.y / sl, 0.0f};
            p.input.mf = true;
        }
        return;
    }
    // A Spitter rides no pack: the pack pours along its road with
    // its teeth ahead of it, and a ranged brute carried at a heel
    // walks clean past the band it was made to keep. Its own hunt
    // is its road - the stand, the arc, the walk for a riding
    // line - so it hands the pack on and walks the hunt alone.
    // The Boomer's short chase: inside the reach the tuning draws,
    // the person's own ground is its road - the burst is a tooth
    // of contact, and neither the pack's prints nor the road to
    // the core hold it out of the wick's way. Outside that reach
    // it walks the pack's road like any walker of the ramp.
    const bool boomer_chases =
        p.brute == kBoomer && w.hunt_focus_ != nullptr &&
        w.hunt_focus_->alive &&
        (w.hunt_focus_->body.pos.x - p.body.pos.x) *
            (w.hunt_focus_->body.pos.x - p.body.pos.x) +
        (w.hunt_focus_->body.pos.y - p.body.pos.y) *
            (w.hunt_focus_->body.pos.y - p.body.pos.y) <=
        static_cast<float>(w.boomer_chase * w.boomer_chase);
    // The breaker's siege is the last stretch only: out past
    // breaker_dig_range blocks of the core it walks the road the
    // whole horde walks, and its straight line begins at the edge
    // of that band - a tunnel is a tool of the siege, and the
    // siege begins where the core stands within its reach.
    const bool breaker_digs =
        p.brute == kBreaker &&
        (static_cast<float>(w.horde_cfg.core_x) + 0.5f - p.body.pos.x) *
            (static_cast<float>(w.horde_cfg.core_x) + 0.5f - p.body.pos.x) +
        (static_cast<float>(w.horde_cfg.core_y) + 0.5f - p.body.pos.y) *
            (static_cast<float>(w.horde_cfg.core_y) + 0.5f - p.body.pos.y) <=
        static_cast<float>(breaker_dig_range * breaker_dig_range);
    Player* pack_ahead = p.ahead_id >= 0
        ? w.players[static_cast<size_t>(p.ahead_id)].get() : nullptr;
    const Player* ahead =
        p.brute == kSpitter || p.brute == kBreaker ||
        (p.brute == kLeaper && p.hunts) || boomer_chases
            ? nullptr : pack_ahead;
    // The hunt owns its hunter only while the field of it speaks
    // at the feet: flooded from the person, over ground the legs
    // themselves can walk, it holds no word about a perch, a
    // tower, a town the person climbed or sealed beyond the
    // reach of the walk. And silence is not a standstill the
    // hunt answers: the press it leaves behind - straight at a
    // wall the field has no word about - is a wedge no clock of
    // the hunt opens, for the hunt never rode the mercy and
    // never drew the spade. So a hunt gone silent hands its
    // hunter to the road the whole pack walks - to the core,
    // with the clocks, the spade and the mercy that road has
    // always kept - and takes the hunter back the moment the
    // field reads again: a breach the dead open, a step the
    // person takes down off their perch, and the chase is on
    // once more. A Spitter keeps its stand even so while its
    // line rides - the arc crosses what the walk refuses - and
    // a Leaper mid pattern keeps its two flights: the pattern
    // owns its own air.
    const bool hunts_mind = p.brute == kSpitter ||
                            (p.brute == kLeaper && p.hunts);
    const bool person_live =
        w.hunt_focus_ != nullptr && w.hunt_focus_->alive;
    const bool hunt_blind = hunts_mind &&
        (!person_live ||
         (p.leap_stage == 0 &&
          w.horde->hunt_reach(cx, cy) < 0 &&
          (p.brute == kLeaper ||
           p.spit_off > kSpitOffShut)));
    if (ahead && ahead->id != p.id && ahead->zombie && ahead->alive) {
        // The heel held in the footsteps of the one ahead: a follower
        // is led by the prints its leader left - the threshold it
        // crossed, the wall it frayed along, the corner it took -
        // and never by the open air's own straight line, which
        // shaves the bend a threshold sat in and leaves the end of
        // the line stranded on the wrong side of a step the leader
        // never even saw. A spade's length of leeway once the wave
        // has its shape: close enough to hold the line, far enough
        // to let the one in front swing. A fresh one walks at the
        // heel instead - a block behind at most - for its first
        // seconds are the pile's, and the pile leaves as one body
        // or it stands and stands while the gap it waits on opens a
        // spade's length at a time.
        const float adx = ahead->body.pos.x - p.body.pos.x;
        const float ady = ahead->body.pos.y - p.body.pos.y;
        const float l = std::sqrt(adx * adx + ady * ady);
        const float leash = w.world_time - p.born_at < kZombieSettle ? 1.0f : 1.6f;
        const int print = ahead_print(*ahead, p.body.pos.x, p.body.pos.y);
        // The strayed one takes the pack's head's read: a print owed
        // behind or abreast, or nothing owed with the line's end past
        // the ring's whole depth, means the walker is off the trail -
        // and doubling back for the miss would engrave it into the
        // trail for every heel behind to walk again. So it reads the
        // field instead, the walk the whole of it shares, never the
        // open air's own bearing, and the corridor it marches is the
        // one the line marches: the nearest print ahead stands
        // unmasked, and the chase resumes on its own. And the head
        // stalled loses its line for a while the same way: stuck
        // past the disband's own patience and not swinging at a
        // wall it already opens for the line, it owes prints it
        // cannot walk, and the follower reads the field for itself,
        // a way down of its own rather than a place in a standstill
        // that never ends - the field's way out of a maze loop
        // steps away from the core and nearer all the while, the
        // walk's count being steps, not miles.
        const bool head_disbanded =
            ahead->stuck_at >= 0.0 &&
            w.world_time - ahead->stuck_at >= kStuckHeadDisband &&
            w.world_time - ahead->spade_at >= kStuckHeadDisband;
        bool strayed = (print < 0 && l > leash) || head_disbanded;
        if (print >= 0 && !strayed) {
            const float dx = ahead->heel_x[print] - p.body.pos.x;
            const float dy = ahead->heel_y[print] - p.body.pos.y;
            const float dl = std::sqrt(dx * dx + dy * dy);
            // Squared against the bearing to the one it follows: the
            // cosine of the angle between the print's pull and the
            // line's own pull, cheap and free of any square root the
            // chase below has not already paid.
            if (dl > 1e-3f &&
                (l <= 1e-3f ||
                 (dx * adx + dy * ady) / (dl * l) >= kPrintAside)) {
                p.body.ori = Vec3{dx / dl, dy / dl, 0.0f};
                p.input.mf = true;
                // The caught line climbs the treads of its own trail
                // as well: the print says which way, the field says
                // what the crossing there costs, and a tread priced
                // one jump on the way the print itself pulls gets
                // the vault ahead of the stuck clock. A face the
                // trail never climbs keeps its old answer.
                int gx = cx, gy = cy, gz = fz;
                if (!p.body.airborne &&
                    w.horde->next_step(cx, cy, fz, gx, gy, gz)) {
                    const float ex = static_cast<float>(gx) + 0.5f -
                                    p.body.pos.x;
                    const float ey = static_cast<float>(gy) + 0.5f -
                                    p.body.pos.y;
                    const float el = std::sqrt(ex * ex + ey * ey);
                    if (el > 1e-3f &&
                        (ex * dx + ey * dy) / (el * dl) >= kPrintAside)
                        vault_crossing(p, fz, gz, el);
                }
                // The catch: the run that draws a strung-out follower
                // back onto its leader's heels - kept off the stairs
                // and banks, where a run cannot take its own step.
                p.input.sprint = l > kPackCatch &&
                                std::fabs(ahead->body.pos.z - p.body.pos.z) < 0.5f;
            } else {
                strayed = true;
            }
        }
        if (strayed) {
            int tx = cx, ty = cy, tz = fz;
            // The field read from the footing, as the head reads it -
            // and, the same mercy, the cell's own read in the air.
            // The read at the feet keeps the surface the crossing it
            // names, and the climb the errand may ask on the way.
            const bool from_footing =
                !p.body.airborne &&
                w.horde->next_step(cx, cy, fz, tx, ty, tz);
            const bool led =
                from_footing || w.horde->next_step(cx, cy, tx, ty);
            if (led) {
                // The centre of the cell, never its corner.
                const float tdx = static_cast<float>(tx) + 0.5f -
                                  p.body.pos.x;
                const float tdy = static_cast<float>(ty) + 0.5f -
                                  p.body.pos.y;
                const float tdl = std::sqrt(tdx * tdx + tdy * tdy);
                if (tdl > 1e-3f) {
                    p.body.ori = Vec3{tdx / tdl, tdy / tdl, 0.0f};
                    p.input.mf = true;
                    p.input.sprint = l > kPackCatch &&
                                    std::fabs(ahead->body.pos.z - p.body.pos.z) < 0.5f;
                }
                if (from_footing)
                    vault_crossing(p, fz, tz, tdl);
            } else if (dig_lead(p, false)) {
                // The field had nothing and the spade's walk had a
                // way: the strayed one walks it - and where it
                // climbs, it is the pack's head's work to open, not
                // a heel's; the heel waits at the wall, held on the
                // line of prints it still owes.
            } else if (print >= 0) {
                // The field silent - at the core's own cell it always
                // is - the print is paid rather than the walker stand:
                // the walker stood on the walk, the trail holds it.
                const float dx = ahead->heel_x[print] - p.body.pos.x;
                const float dy = ahead->heel_y[print] - p.body.pos.y;
                const float dl = std::sqrt(dx * dx + dy * dy);
                if (dl > 1e-3f) {
                    p.body.ori = Vec3{dx / dl, dy / dl, 0.0f};
                    p.input.mf = true;
                    p.input.sprint = l > kPackCatch &&
                                    std::fabs(ahead->body.pos.z - p.body.pos.z) < 0.5f;
                }
            } else if (l > leash) {
                // Off the ring's depth with the field silent as well:
                // the air line remains, a slow walk over broken ground
                // still beats a standstill at the line's very end.
                p.body.ori = Vec3{adx / l, ady / l, 0.0f};
                p.input.mf = true;
                p.input.sprint = l > kPackCatch &&
                                std::fabs(ahead->body.pos.z - p.body.pos.z) < 0.5f;
            } else {
                p.body.ori = ahead->body.ori;
            }
        } else if (print < 0) {
            p.body.ori = ahead->body.ori;
        }
    } else {
        // Nobody to follow: it is the pack's leader now, and the field
        // leads it - around the cliffs, when it can - unless the walker
        // is a brute of a mind of its own, whose road was never the
        // walk: the hunt, the Boomer's short chase and the line
        // hand the pack over first.
        p.ahead_id = -1;
        if (hunts_mind && !hunt_blind) {
            hand_pack_over(p);
            hunt_tick(p, cx, cy, fz);
            if (p.brute == kLeaper) leap_tick(p, cx, cy, fz);
        } else if (boomer_chases) {
            hand_pack_over(p);
            hunt_tick(p, cx, cy, fz);
        } else if (breaker_digs) {
            hand_pack_over(p);
            breaker_tick(p, cx, cy, fz);
        } else if (p.brute == kHealer && follow_the_near(p)) {
            hand_pack_over(p);
            // A walker stands in its shadow: the follower branch
            // holds the healer at a heel from the next tick on.
        } else {
            if (p.brute == kHealer || hunt_blind)
                hand_pack_over(p);
        int tx = cx, ty = cy, tz = fz;
        // The field read from the footing - and when the feet are in
        // the air, or on a floor the walk has no opinion about, the
        // cell's own read instead, the one it has always had.
        // The read at the feet keeps the surface the crossing runs onto,
        // and with it the climb the advice is asking for.
        const bool from_footing =
            !p.body.airborne && w.horde->next_step(cx, cy, fz, tx, ty, tz);
        const bool led =
            from_footing || w.horde->next_step(cx, cy, tx, ty);
        // The honest word of the walk, read at the feet: ground the
        // legs reach has a word, ground they never joined has none.
        // The straight-line fallback inside the advice above is a
        // walking aid for a broken field, not a word of the walk - a
        // leader pressed to a town wall from a moat its feet are
        // stuck in paces on ground the walk is silent on, and a
        // licence gate fed the fallback would keep the spade from
        // the one walker it exists for. The advice still steers the
        // legs; only the licence is told the truth.
        const bool on_legs =
            !p.body.airborne && w.horde->distance(cx, cy, fz) >= 0;
        // The spade's second opinion, taken on the licences of the
        // pinned: the stuck clock run out, the watch run down - and
        // where the dig walk says climb, the head digs and the line
        // waits.
        const bool digs = dig_lead(p, on_legs);
        if (led && !digs) {
            // The cell handed back is a square the legs are steered into,
            // so it is its CENTRE they make for - never its corner. A
            // corner is the point four cells meet at, a line's width of
            // nowhere that belongs to no step: a walker aimed there
            // crosses the boundary as it arrives, becomes the next cell's
            // to advise, is handed a corner its own side of the line,
            // and paces across the crossing forever - there and back,
            // moving all the while, never a cell nearer. The centre is
            // one cell's own ground: once set foot in, the next advice
            // is read from inside it, and the walk goes on.
            const float dx = static_cast<float>(tx) + 0.5f - p.body.pos.x;
            const float dy = static_cast<float>(ty) + 0.5f - p.body.pos.y;
            const float l = std::sqrt(dx * dx + dy * dy);
            if (l > 1e-3f) {
                p.body.ori = Vec3{dx / l, dy / l, 0.0f};
                p.input.mf = true;
            }
            // The climb the advice priced one jump is owed the hop
            // the moment the walker stands under it - the lip of two
            // pressed at its face is the very stair the crossing
            // meant, and waiting on the stuck clock for it is what
            // filled the stairs with the milling crowd.
            if (from_footing)
                vault_crossing(p, fz, tz, l);
        }
        }   // the grunt walk ends; the brute minds closed above
    }
    // The shuffle apart, folded into the facing: a walker veers a step
    // out of a knot, a standstill in reach of its own becomes the
    // shuffle outright. Politeness stands aside for a stuck walker -
    // shuffling one off a wall it leans on would read as progress and
    // unarm the hop, and the hop is the only way out it has. It stands
    // aside for the pack's head too: the field leads it, and the crowd
    // it parts must never bend it, for the line behind goes where it
    // goes. And it has not begun for a fresh one: it is still walking
    // out of the pile it rose in.
    const float sl = std::sqrt(sep.x * sep.x + sep.y * sep.y);
    if (p.ahead_id >= 0 && w.world_time - p.born_at >= kZombieSettle &&
        sl > 0.15f && p.stuck_at < 0.0) {
        const float ox = p.body.ori.x + sep.x * 0.7f;
        const float oy = p.body.ori.y + sep.y * 0.7f;
        const float ol = std::sqrt(ox * ox + oy * oy);
        if (ol > 1e-3f) {
            p.body.ori = Vec3{ox / ol, oy / ol, 0.0f};
            p.input.mf = true;
        }
    }
    // The unstick. Progress is measured flat, over the ground it stands
    // on: a hop against a step gains none, so the jump does not wait on
    // where in its bounce the clock samples it. The walk's own answer to
    // a standstill is the hop; the spade takes walls down only where
    // the dig walk says the price is paid in. And pacing is a
    // standstill to the walk - the yo-yo of a leader that crosses to a
    // floor it cannot hold and turns back, over and over, moves a
    // window's worth in every window and so slips the moved measure
    // whole. So the leader is scored by the field itself: the distance
    // read at its feet, kept window by window, and windows without a
    // lower floor underfoot are counted until they are the yo-yo's own
    // three seconds - then the same hop and the same fling are owed,
    // for whatever the pacing faces is the thing to vault, and the
    // vault is the only way out a pacer has. A follower keeps no
    // score: holding a heel's place in the line stirs on the spot by
    // design.
    // The unstick, shelved while the spade works: a digger stands by
    // design, and its standstill is the pace of its own work - the
    // windows wait out each stroke's dig_seconds before they score
    // again, so no hop and no fling spoils the work at the wall.
    if (w.world_time - p.walk_ref_at >= 0.5 &&
        w.world_time - p.spade_at >= w.horde_cfg.dig_seconds) {
        const float moved = std::fabs(p.body.pos.x - p.walk_ref.x) +
                            std::fabs(p.body.pos.y - p.walk_ref.y);
        p.walk_ref = p.body.pos;
        p.walk_ref_at = w.world_time;
        // A pin is a place, not a pace. The window once read any
        // movement as the answer to one, but the fling of the
        // pinned is the unstick's own doing: thrown clear of
        // the face it presses, the walker lands a stride or
        // three off and walks back, moving a window's worth in
        // every window - and the clock that read that as an
        // escape never once ran to the licence, the disband or
        // the mercy it owes. The paper walk is no plainer an
        // answer: a crossing the legs cannot make reads its
        // landing the cheaper all the while, and a bounce that
        // lands on those numbers is a yo-yo the windows
        // already count. So the clock keeps the place it was
        // armed at, and holds its word while the walker stays
        // inside kStuckRadius of it; only a walker that walks
        // out of the pin's reach is released, the clock unwound.
        if (p.stuck_at >= 0.0) {
            const float sdx = std::fabs(p.body.pos.x - p.stuck_ref.x) +
                              std::fabs(p.body.pos.y - p.stuck_ref.y);
            if (sdx > kStuckRadius) p.stuck_at = -1.0;
        }
        const int fd =
            p.body.airborne ? -1 : w.horde->distance(cx, cy, fz);
        // The score off the field that leads the walker: the legs read
        // first, and where the legs run silent the spade's own count
        // stands in - the walker the dig walk leads crosses ground the
        // legs price no way over, the hill above a sealed room, the wall
        // a maze turns it against, and its progress is that walk's own
        // count, never the silence of the field it was never on. And
        // the silence of BOTH - a leader pacing with its feet nowhere
        // either walk counts - is scored window by window instead of
        // excused: the pacing is a standstill to the walk either way,
        // and only counted windows arm the hop, the fling, the spade's
        // licence and the line's disband to answer it.
        // A hunter's standstill is its design only while the
        // design itself stands: the hold of a Spitter with a
        // riding line inside its band, and the coil and the
        // flights of a Leaper mid pattern. Every other step a
        // hunter takes is walking ground, owed the clocks of any
        // walker - and scored on the hunt while the hunt speaks,
        // on the road while the hunter walks it blind, for the
        // pacing that gains none is the standstill the windows
        // below are owed by. The hold that keeps a band bounces
        // on the spot no longer, and the coil no longer springs
        // on its own perch.
        bool hunts_on_own = false;
        if (hunts_mind && person_live) {
            if (p.brute == kLeaper) {
                hunts_on_own = p.leap_stage != 0;
            } else {
                const float hdx = w.hunt_focus_->body.pos.x -
                                  p.body.pos.x;
                const float hdy = w.hunt_focus_->body.pos.y -
                                  p.body.pos.y;
                const float hdd = std::sqrt(hdx * hdx + hdy * hdy);
                const float band = std::max(1.0f, std::min(
                    kSpitHold, static_cast<float>(spitter.range)));
                hunts_on_own = p.spit_off <= kSpitOffShut &&
                              hdd <= band + 0.5f;
            }
        }
        if (hunts_on_own) p.stuck_at = -1.0;
        int score = fd >= 0 ? fd : w.horde->dig_distance(cx, cy, fz);
        if (hunts_mind && !hunts_on_own && !hunt_blind) {
            const int hunt_own = w.horde->hunt_reach(cx, cy);
            if (hunt_own >= 0) score = hunt_own;
        }
        // The dig watch, leader only: the milestone is a reading
        // kDigWatchGain lower than the one it holds, and that
        // alone winds it - the shuffle that hides a pack from the
        // stuck clock gains nothing it can cash here. Pacing where
        // neither walk reads stands the watch down: no milestone,
        // no licence owed for feet with nowhere to dig.
        if (!hunts_on_own && p.ahead_id < 0 && score >= 0) {
            if (p.dig_watch_at < 0.0 ||
                score <= p.dig_watch_dist - kDigWatchGain) {
                p.dig_watch_at = w.world_time;
                p.dig_watch_dist = score;
            }
        } else if (p.ahead_id < 0 && score < 0 &&
                   p.dig_watch_at >= 0.0) {
            p.dig_watch_at = -1.0;   // nowhere either walk reads
        }
        // The detour clock, leader only: the two walks weighed at
        // the feet, window by window. A leg field that reads, a spade
        // field that reads, and a walk held kDigDetour above the
        // spade own crossing: that alone is a detour kept out of
        // the honesty of the walk, and the clock runs on it. A
        // march that prices fair, a spade field gone silent, a
        // head off the walk or a follower in line stands the
        // clock down - the road is the road again.
        if (!hunts_on_own && p.ahead_id < 0 && fd >= 0) {
            const int dd = w.horde->dig_distance(cx, cy, fz);
            if (dd >= 0 && fd >= dd + kDigDetour) {
                if (p.detour_at < 0.0) p.detour_at = w.world_time;
            } else {
                p.detour_at = -1.0;   // the detour is off: hold
            }
        } else if (p.detour_at >= 0.0) {
            p.detour_at = -1.0;       // no weighing to hold
        }
        if (hunts_on_own || p.ahead_id >= 0 || p.body.airborne) {
            p.foot_dist = -1;          // off the walk or a step in line
            p.stall_windows = 0;
        } else if (score < 0) {
            p.foot_dist = -1;          // pacing: nowhere either walk
            ++p.stall_windows;         // counts, and the windows add up
        } else if (p.foot_dist < 0 || score < p.foot_dist) {
            p.foot_dist = score;        // a lower floor reached: it walks
            p.stall_windows = 0;
        } else {
            ++p.stall_windows;         // moving, maybe - nearer, never
        }
        if (!hunts_on_own &&
            (moved < 0.35f ||
             p.stall_windows >= kZombieYoyoWindows)) {
            // The probe the map asked for: a window stood still says
            // where the walker is, what each walk reads at its feet,
            // what the advice hands back, and what every clock of
            // the pinned has come to - one line a walker, no sooner
            // than the probe beat, that the log stays readable.
            if (w.map_probe && w.world_time - p.probe_at >= kProbeAgain) {
                p.probe_at = w.world_time;
                const int legs = p.body.airborne
                                     ? -2 : w.horde->distance(cx, cy, fz);
                const int spade = p.body.airborne
                                     ? -2 : w.horde->dig_distance(cx, cy, fz);
                int qx = cx, qy = cy, qz = fz;
                const bool has_advice = !p.body.airborne &&
                                        w.horde->next_step(cx, cy, fz,
                                                         qx, qy, qz);
                w.log("probe %d: at %d,%d,%d ahead %d, legs %d, spade %d,"
                    " advice %d -> %d,%d,%d, stuck %.1f, watch %.1f,"
                    " detour %.1f, spade_at %.1f",
                    p.id, cx, cy, fz, p.ahead_id, legs, spade,
                    static_cast<int>(has_advice), qx, qy, qz,
                    p.stuck_at < 0.0 ? -1.0 : w.world_time - p.stuck_at,
                    p.dig_watch_at < 0.0
                        ? -1.0 : w.world_time - p.dig_watch_at,
                    p.detour_at < 0.0
                        ? -1.0 : w.world_time - p.detour_at,
                    w.world_time - p.spade_at);
            }
            // A heel held is a place kept, not a standstill: within
            // the sight of the one ahead on LEVEL ground the window
            // is shelved - but a heel one step down the stair holds
            // no place at all, the place itself stands a step up,
            // and the hop the climb asks is owed however close the
            // one ahead stands: a line that cannot hop while its
            // own head is in sight is a line that never takes a
            // stair, and the mouth of it fills with the stuck.
            if (ahead && ahead->id != p.id && ahead->zombie &&
                ahead->alive) {
                const float sdx = ahead->body.pos.x - p.body.pos.x;
                const float sdy = ahead->body.pos.y - p.body.pos.y;
                if (sdx * sdx + sdy * sdy <
                    kHeelSight * kHeelSight) {
                    if (std::fabs(ahead->body.pos.z - p.body.pos.z) <
                        1.0f) {
                        // The probe: the pile each member of it can
                        // see the one ahead of stays shelved here,
                        // hop and fling and spade all disarmed - the
                        // doctor wants the shelving said out loud.
                        if (w.map_probe &&
                            w.world_time - p.probe_at >= kProbeAgain) {
                            p.probe_at = w.world_time;
                            w.log("probe %d: at %d,%d,%d shelved by sight"
                                " of ahead %d at dz %.1f",
                                p.id, cx, cy, fz, p.ahead_id,
                                static_cast<double>(
                                    ahead->body.pos.z - p.body.pos.z));
                        }
                        p.stuck_at = -1.0;
                        return;
                    }
                }
            }
            if (p.stuck_at < 0.0) {
                p.stuck_at = w.world_time;
                p.stuck_ref = p.body.pos;   // the pin itself
            }
            // The fling. The reading crosses steps two blocks tall at
            // the price of a jump, and a jump alone was never going to
            // clear one pressed against its face - the hop rises a
            // block and a half and the wall takes the rest out of it.
            // So a walker still standing after what its own hop could
            // give lunges at the step instead: thrown clear of what it
            // faces, high enough to land standing on it, shoulder to
            // the way out until the next try. Every walker has the
            // same fling in it, the pack's head as much as its heel:
            // where the leader is flung the whole line goes after.
            //
            // The fling is the whole jump of its tick: the step's own
            // jump gate writes its smaller hop over any velocity the
            // key asks with, so on the tick the lunge flies the key
            // is held back - flung once, the hop resumes next window.
            bool flung = false;
            if (w.world_time - p.stuck_at >= kPounceWindup &&
                w.world_time - p.pounce_at >= kPounceAgain && !p.body.airborne) {
                p.body.vel.z = kDeadPounce;
                p.body.vel.x += p.body.ori.x * 0.15f;
                p.body.vel.y += p.body.ori.y * 0.15f;
                p.pounce_at = w.world_time;
                flung = true;
            }
            if (!flung) p.input.jump = true;
        }
        // The moving window owes the stuck clock no answer of its
        // own any more: the pin's reach above unwinds it or holds
        // it - and the fling's own throw is movement too.
        // A heel the windows have caught as long as the mercy
        // waits on a head hands its line over. The line waits on
        // its head while the head has a way to give it: a head at
        // work on a face holds the line whole, for the breach it
        // opens is the line's own road. But a head gone on -
        // walking free beyond a crossing its heel could not
        // make - maroons it at a face the line never opened for
        // it: no licence a follower may draw, no mercy a
        // follower may ride, and the shelving sees the packed
        // heel to none of the clocks at all. Past the mercy's
        // own patience, and only where the head's spade has
        // been quiet as long, the heel hands the line over and
        // stands a head itself: the licences and the mercy are
        // its to draw, and the breach it opens pours the line
        // behind it through.
        if (p.ahead_id >= 0 && p.stuck_at >= 0.0 &&
            w.world_time - p.stuck_at >= kStuckTeleport &&
            !hunts_on_own) {
            Player* const gone_ahead =
                w.players[static_cast<size_t>(p.ahead_id)].get();
            if (!gone_ahead || !gone_ahead->zombie ||
                !gone_ahead->alive ||
                w.world_time - gone_ahead->spade_at >=
                    kStuckTeleport) {
                hand_pack_over(p);
                // A fresh patience of its own: the licence first,
                // the mercy only if the work cannot serve.
                p.stuck_at = w.world_time;
                p.stuck_ref = p.body.pos;
            }
        }
        // The last resort, asked only after the walk's own answers
        // have all failed the head: the pinned line rides its road
        // down (teleport_pinned above, for the prose of it).
        if (p.ahead_id < 0 && p.stuck_at >= 0.0 &&
            w.world_time - p.stuck_at >= kStuckTeleport &&
            // the mercy rides the road to the core: a hunter
            // wedged on walking ground rides it like any walker,
            // and only the stands the hunt itself designs stay
            // off it. The breaker rides it too, once every window
            // it owns has run out: a carver at its face lands a
            // stroke every breaker_stroke and refreshes its own
            // clock, so no stuck watch of this length ever reads
            // it pinned, where the breaker these windows have
            // caught has spent its licence, its watch and its
            // line whole - the digging line's own pace keeps the
            // carver carving, and the mercy keeps the caught one
            // moving. The work gate below says it in clock
            // terms: a stroke that moved blocks has landed within
            // the mercy's own patience, and a spade eating a wall
            // owes the mercy nothing - only a walker whose work
            // has gone silent, no face to stand against or none
            // its spade can spend, rides the road down.
            w.world_time - p.spade_at >= kStuckTeleport &&
            !hunts_on_own)
            teleport_pinned(p);
    }
}
// The teeth's reach to the core: the cells around it in the plan,
// AND the walker's own footing in the band of the column's ground -
// its own level, give or take a pounce and a block stood on. The
// plan alone says near on any height, and a grave was dug with it:
// a horde walking the hill that roofs the room the core hides in
// ate through the rock by standing over it. Now it digs, it comes
// down, and the teeth meet the core standing on its own ground.
bool Zombies::zombie_at_core(int cx, int cy, int fz) const {
    return w.horde->near_core(cx, cy, 2) && fz > w.zone->core_ground_z - 3 &&
           fz <= w.zone->core_ground_z + 1;
}
// Teeth: the core first, any person in reach second. A bite a second.
void Zombies::zombie_bite(Player& p) {
    if (w.world_time < p.next_bite) return;
    const int cx = static_cast<int>(std::floor(p.body.pos.x));
    const int cy = static_cast<int>(std::floor(p.body.pos.y));
    const int fz = static_cast<int>(std::floor(p.body.pos.z + 2.25f));
    bool bit = false;
    if (zombie_at_core(cx, cy, fz)) {
        w.horde->on_core_damaged(10);
        bit = true;
        // A fallen core has been said once ("The core has fallen"); the
        // walkers still at it do not sound the alarm again every beat.
        if (w.horde->core_hp() > 0 && w.world_time >= w.zone->core_alarm_at) {
            w.zone->core_alarm_at = w.world_time + 4.0;
            char text[96];
            std::snprintf(text, sizeof text, "The core is under attack! Core %d",
                         w.horde->core_hp());
            w.system_chat(text);
        }
    }
    // A gun in the way and at the walker's own height is gnawed at
    // like any wall the teeth come to: the pillar is two real blocks,
    // and the way a horde has always had against walls is patience,
    // at the blocks. Only a pillar that stands IN the lane pays: two
    // blocks off the line at most, and at the walker's own band of
    // height, the footing cell and two above it. A gun set on a
    // perch or beside the stream is never so much as looked at, and
    // that margin is the whole game of the placing.
    if (w.sentries) for (auto& t : w.sentries->turrets) {
        if (bit) break;
        const float gdx = static_cast<float>(t.x) + 0.5f - p.body.pos.x;
        const float gdy = static_cast<float>(t.y) + 0.5f - p.body.pos.y;
        if (gdx * gdx + gdy * gdy > 4.0f) continue;
        if (t.z > fz || t.z < fz - 2) continue;
        int bz = t.z;
        if (!w.map.solid(t.x, t.y, bz)) bz = t.z - 1;
        if (!w.map.solid(t.x, t.y, bz)) continue;
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::BlockAction));
        bw.write_u8(static_cast<uint8_t>(p.id));
        bw.write_u8(static_cast<uint8_t>(kDestroyBlock));
        bw.write_i32(t.x);
        bw.write_i32(t.y);
        bw.write_i32(bz);
        w.broadcast(bw, true);
        std::vector<Cell> removed;
        w.map.destroy_point(t.x, t.y, bz, &removed);
        w.touched(removed, false);
        bit = true;
        break;
    }
    for (auto& qq : w.players) {
        if (bit) break;
        // The Spitter keeps its band: its answer to a person is
        // the arc and never the teeth, at whatever distance the
        // hunt hands it. The core and the guns stay walls by
        // the walker's rule, and the pool of its acid is the
        // bite it lands.
        if (p.brute == kSpitter) break;
        if (!qq || qq->zombie || !qq->alive || qq->spectator() || qq->team != kPeople) continue;
        if (!near3(p.body.pos, qq->body.pos, kMeleeDistance)) continue;
        w.hit(*qq, 34, &p, kMeleeKill);
        bit = true;
        break;
    }
    if (bit) {
        p.next_bite = w.world_time + 0.8;
        show_swing(p, 0.4);   // the teeth the clients animate
    }
}

// The memory of the Spitter: where the people were. A sample every
// kPastBeat into the ring of its slot, held kPastKeep, read back at
// whatever lag the tuning asks.
void Zombies::remember_place(Player& p) {
    PastPlace& h = past[p.id];
    if (h.n > 0 &&
        w.world_time - h.t[(h.head + kPastN - 1) % kPastN] < kPastBeat)
        return;
    h.t[h.head] = w.world_time;
    h.x[h.head] = p.body.pos.x;
    h.y[h.head] = p.body.pos.y;
    h.z[h.head] = p.body.pos.z;
    h.head = (h.head + 1) % kPastN;
    if (h.n < kPastN) ++h.n;
}
// The place of a body ago seconds back: the newest sample that is
// old enough, read down from the newest, the oldest when none of
// them is old enough, and the body itself when none is kept.
Vec3 Zombies::was_at(int id, double ago) const {
    const Player* p = w.players[static_cast<size_t>(id)].get();
    if (!p) return Vec3{};
    const PastPlace& h = past[id];
    if (h.n == 0) return p->body.pos;
    const double want = w.world_time - ago;
    for (int i = 1; i <= h.n; ++i) {
        const int k = (h.head + kPastN - i) % kPastN;
        if (h.t[k] <= want) return Vec3{h.x[k], h.y[k], h.z[k]};
    }
    const int oldest = (h.head + kPastN - h.n) % kPastN;
    return Vec3{h.x[oldest], h.y[oldest], h.z[oldest]};
}
// The bite of a Spitter is at range: one breath of acid in an arc,
// aimed where its person stood lag seconds back, said at most one
// every `every`. The blob is a grenade the clients fly the flight
// of themselves, and the landing is the server word alone: a pool
// painted green that melts, not a crater that blasts. The teeth
// answer anything too close, as any walker.
void Zombies::spitter_tick(Player& p) {
    if (p.brute != kSpitter) return;
    // The probe of the breath: one line a beat while the debug speaks,
    // the one reading a quiet spitter wants first - the person the
    // spit would land nearest, the band the tuning asks of them, and
    // how long the next spit sits in its clock.
    if (w.map_probe && w.world_time - p.probe_at >= kProbeAgain) {
        p.probe_at = w.world_time;
        float pd2 = -1.0f;
        for (auto& qq : w.players) {
            if (!qq || qq->zombie || !qq->alive ||
                qq->team != kPeople) continue;
            const float ndx = qq->body.pos.x - p.body.pos.x;
            const float ndy = qq->body.pos.y - p.body.pos.y;
            const float dd2 = ndx * ndx + ndy * ndy;
            if (pd2 < 0.0f || dd2 < pd2) pd2 = dd2;
        }
        const float wait = static_cast<float>(
            std::max(0.0, p.next_spit - w.world_time));
        if (pd2 >= 0.0f)
            w.log("spitter %d probe: person at %.1f blocks"
                " (band %d to %d), next spit in %.1f s",
                p.id, std::sqrt(pd2), spitter.min_range,
                spitter.range, wait);
        else
            w.log("spitter %d probe: nobody living to spit at"
                ", next spit in %.1f s",
                p.id, wait);
    }
    // A second before the breath blows: bright green particles off
    // the head's origin, that a spit about to fly is said before it
    // leaves. Only a person in the band lights it - a spitter whose
    // window closes with nobody to spit at holds its breath and
    // says nothing.
    if (!p.spit_warned && w.world_time >= p.next_spit - 1.0 &&
        w.world_time < p.next_spit) {
        Player* tw = nullptr;
        float least = static_cast<float>(spitter.range);
        const float wx = p.body.pos.x, wy = p.body.pos.y;
        for (auto& qq : w.players) {
            if (!qq || qq->zombie || !qq->alive || qq->team != kPeople)
                continue;
            const float dx = qq->body.pos.x - wx;
            const float dy = qq->body.pos.y - wy;
            const float d = std::sqrt(dx * dx + dy * dy);
            if (d > least) continue;
            least = d;
            tw = qq.get();
        }
        if (tw && least >= static_cast<float>(spitter.min_range)) {
            p.spit_warned = true;
            const Vec3 at{wx, wy, p.body.pos.z + 0.5f};
            w.vapour(0, proto::SmokeStyle::Spray, at, 1,
           0x00, 0xFF, 0x00, 0xFF, 10, 3);
        }
    }
    if (w.world_time < p.next_spit) return;
    Player* t = nullptr;
    float best = static_cast<float>(spitter.range);
    const float px = p.body.pos.x, py = p.body.pos.y;
    for (auto& qq : w.players) {
        if (!qq || qq->zombie || !qq->alive || qq->team != kPeople)
            continue;
        const float dx = qq->body.pos.x - px;
        const float dy = qq->body.pos.y - py;
        const float d = std::sqrt(dx * dx + dy * dy);
        if (d > best) continue;
        best = d;
        t = qq.get();
    }
    // The clock ran out with nobody in the band: the breath it
    // owed keeps its plume unlit, and the warning is rearmed that
    // the window to come lights its own.
    if (!t || best < static_cast<float>(spitter.min_range)) {
        p.spit_warned = false;
        return;
    }
    Vec3 aim = was_at(t->id, spitter.lag);
    // The arc is owed the ground the old place stood on, not the
    // head the ring reads: a burst solved onto the head pops in
    // the open air beside the ears - the pool paints nothing, and
    // only the splash lands. A still pair of feet was soaking in
    // a hurt with nothing on the ground to say why. The aim walks
    // down to the block those feet stood on, and the burst meets
    // it face to face at the end of the ride.
    const int stand_z = static_cast<int>(std::floor(aim.z + 2.25f));
    aim.z = static_cast<float>(stand_z + 1.5f);
    // The ride: the stand stands off now, so the arc is the show, slow
    // enough to watch and step aside from. The pace asks its own
    // seconds - thirty blocks at ten a second ride three of them,
    // and climb for it - and the bounds keep the ride on the map.
    const float pace = std::max(1.0f, static_cast<float>(spitter.speed));
    const float flight = std::min(kSpitMaxFlight,
                                  std::max(kSpitMinFlight, best / pace));
    const Vec3 src{px, py, p.body.pos.z + 0.4f};
    // A grenade rides the wire in the nade's own unit of pace, a
    // thirty-second of a block a second, and the sim the server
    // flies it through takes the same: the arc that owes R blocks
    // in T seconds says R over T of them, and the climb the pull
    // asks reads in the unit the gravity takes, its own half of
    // T. Thirty blocks over three seconds ride at ten blocks a
    // second and top about thirty-six, the ride the tuning owns.
    Vec3 vel;
    vel.x = (aim.x - src.x) / (flight * nade::kBlocksPerUnit);
    vel.y = (aim.y - src.y) / (flight * nade::kBlocksPerUnit);
    vel.z = (aim.z - src.z) / (flight * nade::kBlocksPerUnit) -
            0.5f * flight;
    // The landing is the touch, not a fuse: the bolt rides its
    // arc and bursts the tick it first meets the world, at the
    // step of the sim itself - the same step every client
    // walks. The face it meets holds the burst: the ground the
    // person stands beside, the wall stood on the way. What
    // never meets the world was aimed at a body mid leap, and
    // the drop below the burst still owes the paint its place.
    Vec3 at_pos = src;
    Vec3 at_vel = vel;
    float rode = flight;
    bool touched = false;
    for (int tick = 1; tick <= 240; ++tick) {
        const float left =
            flight - static_cast<float>(tick - 1) * nade::kTickDt;
        if (left <= 0.0f) break;
        const Vec3 from = at_pos;
        at_vel.z += nade::kTickDt;
        at_pos.x +=
            at_vel.x * nade::kTickDt * nade::kBlocksPerUnit;
        at_pos.y +=
            at_vel.y * nade::kTickDt * nade::kBlocksPerUnit;
        at_pos.z +=
            at_vel.z * nade::kTickDt * nade::kBlocksPerUnit;
        const int lx = static_cast<int>(std::floor(at_pos.x));
        const int ly = static_cast<int>(std::floor(at_pos.y));
        const int lz = static_cast<int>(std::floor(at_pos.z));
        if (w.phys_map.solid(lx, ly, lz)) {
            at_pos = from;
            rode = static_cast<float>(tick) * nade::kTickDt;
            touched = true;
            break;
        }
    }
    // A ride that never met the world was aimed at a body mid
    // leap, and no puddle holds in the open sky: the burst owes
    // its paint to the ground it flew over, so the column under
    // it answers and the top of its solid takes the landing the
    // arc just missed by a stride. Sky to the bottom of the map
    // keeps the pop where it fell, and the paint says nothing.
    if (!touched) {
        const int gx = static_cast<int>(std::floor(at_pos.x));
        const int gy = static_cast<int>(std::floor(at_pos.y));
        int gz = static_cast<int>(std::floor(at_pos.z)) + 1;
        while (gz < 64 && !w.phys_map.solid(gx, gy, gz))
            ++gz;
        if (gz < 64)
            at_pos.z = static_cast<float>(gz);
    }
    // The reading written on the landing: the distance it fell
    // from the aim it was owed. Close, the line held, and the
    // stand stands; past kSpitOffShut names the wall on the way,
    // and the road is owed again until another line rides.
    const float ox = at_pos.x - aim.x, oy = at_pos.y - aim.y;
    const float oz = at_pos.z - aim.z;
    p.spit_off = std::sqrt(ox * ox + oy * oy + oz * oz);
    Grenade g{p.id, p.team, at_pos,
              w.world_time + static_cast<double>(rode)};
    g.acid = true;
    w.grenades.push_back(g);
    ByteWriter bw;
    bw.write_u8(static_cast<uint8_t>(PacketId::GrenadePacket));
    bw.write_u8(static_cast<uint8_t>(p.id));
    bw.write_f32(rode);
    bw.write_vec(src);
    bw.write_vec(vel);
    w.broadcast(bw, false);
    if (w.map_probe) {
        w.log("spitter %d spat, rode %.2f, landing %.1f, %.1f, %.1f",
            p.id, rode, at_pos.x, at_pos.y, at_pos.z);
        if (p.spit_off > kSpitOffShut)
            w.log("spitter %d breath shut, %.1f afoot of its aim -"
                " the walk takes over until a line rides again",
                p.id, p.spit_off);
    }
    p.next_spit = w.world_time + spitter.every;
    p.spit_warned = false;
}
// The flare each brute walks under, the colour of its own skin:
// green, blue, purple, red, yellow, dark orange.
uint32_t Zombies::brute_flare(int brute) {
    switch (brute) {
        case kSpitter: return 0x20FF60;
        case kTank: return 0x3080FF;
        case kHealer: return 0xA040FF;
        case kLeaper: return 0xFF3030;
        case kBreaker: return 0xFFD020;
        case kBoomer: return kBoomOrange;
        default: return 0x20FF60;
    }
}
// The landing of the acid: a pool painted green where it touches
// ground, every cell of the pool booked to melt when its clock
// runs out - the bedrock painted too, but booked its own colour
// back, for the floor of the world is never taken - and a hurt
// brought only where the spit met a body:
// nothing of the grenade blast rides out from the landing any
// more, the people hurt are the people the pool holds under their
// feet or their stand, and a step out of the paint walks the
// peril off. The core column it does not touch.
void Zombies::acid_explode(const Grenade& g) {
    // The ball's own bolt has no hand (owner -1): it lands all the same,
    // the pool and its hurt charged to no one. A spitter's spit needs its
    // spitter still in the game, on the side that spat it.
    Player* owner = nullptr;
    if (g.owner >= 0 && static_cast<size_t>(g.owner) < w.players.size())
        owner = w.players[static_cast<size_t>(g.owner)].get();
    if (!g.boss && (!owner || !owner->named || owner->team != g.team)) return;
    const Vec3& pos = g.pos;
    if (pos.x < 0 || pos.x > 512 || pos.y < 0 || pos.y > 512 ||
        pos.z < 0 || pos.z > 63) return;
    const int x = static_cast<int>(std::floor(pos.x));
    const int y = static_cast<int>(std::floor(pos.y));
    const int z = static_cast<int>(std::floor(pos.z));
    // The burst opens a cloud of green where the spit struck,
    // thinned inside a blink: the paint may fail it, the vapour
    // says the mark all the same.
    const uint8_t bed = static_cast<uint8_t>(
        kAcidBedFirst + acid_smoke_next * 2);
    acid_smoke_next = static_cast<uint8_t>(
        (acid_smoke_next + 1) % (kAcidBeds / 2));
    w.vapour(bed, proto::SmokeStyle::Cloud,
           Vec3{static_cast<float>(x) + 0.5f,
                static_cast<float>(y) + 0.5f,
                static_cast<float>(z)}, 2,
           0x5A, 0xFF, 0x3C, 0xE8, 7, 4);
    // The pool: the cells it lands in, the one under them, one ring
    // more around for each block of reach.
    std::vector<Cell> pool;
    for (int dx = -spitter.pool; dx <= spitter.pool; ++dx)
        for (int dy = -spitter.pool; dy <= spitter.pool; ++dy)
            for (int dz = 0; dz <= 1; ++dz) {
                const int cx = x + dx, cy = y + dy, cz = z + dz;
                if (!VoxelMap::valid(cx, cy, cz) ||
                    !w.map.solid(cx, cy, cz))
                    continue;
                // The floor of the world holds against the acid
                // as it holds against the people: the bedrock is
                // never rebuilt, so the pool paints it but takes
                // nothing of it, the paint owed back at the melt.
                if (w.core_column_cell(cx, cy, cz)) continue;
                // The marker's ground is off the acid as it is
                // off the spade: no paint, no melt, the sphere
                // the dead walk the last strides of.
                if (w.core_zone_cell(cx, cy, cz)) continue;
                pool.push_back(Cell{cx, cy, cz});
            }
    if (pool.empty()) return;
    acid_colour_said();
    // The hurt of the landing itself, and none beyond it: the
    // people the pool holds stood in the spit, a share of a
    // grenade hurt once, charged to the hand that spat; the pool
    // then burns whoever wades in the paint a beat at a time,
    // its own tick taking over. Both wear the fall on the wire,
    // the no one's hand death: a body the acid takes leaves no
    // burst behind it, only the ragdoll's own fall.
    const int hurt = static_cast<int>(
        100.0f * static_cast<float>(spitter.to_people));
    if (hurt > 0)
        for (auto& pp : w.players) {
            if (!pp || !pp->alive || pp->zombie || pp->spectator() ||
                pp->team != kPeople)
                continue;
            const int fx = static_cast<int>(std::floor(
                pp->body.pos.x));
            const int fy = static_cast<int>(std::floor(
                pp->body.pos.y));
            const int fz = static_cast<int>(std::floor(
                pp->body.pos.z + 2.25f));
            bool in_pool = false;
            for (const Cell& c : pool) {
                if (c.x != fx || c.y != fy) continue;
                if (c.z != fz && c.z != fz + 1) continue;
                in_pool = true;
                break;
            }
            if (in_pool)
                w.set_hp(*pp, pp->hp - hurt, owner, kFallKill,
                       &pos);
        }
    // And its breath over the paint: a bed of green kept at the
    // pool for the whole of the melt, fading as the last of the
    // blocks comes down.
    w.vapour(static_cast<uint8_t>(bed + 1),
           proto::SmokeStyle::Ground,
           Vec3{static_cast<float>(x) + 0.5f,
                static_cast<float>(y) + 0.5f,
                static_cast<float>(z) - 0.35f}, 2,
           0x5A, 0xFF, 0x3C, 0xE8,
           static_cast<uint16_t>(spitter.melt * 10.0), 8);
    int laid_cells = 0;
    for (const Cell& c : pool) {
        const uint32_t was = w.map.color(c.x, c.y, c.z);
        w.map.set(c.x, c.y, c.z, kAcidColour);
        acid_block_painted(c.x, c.y, c.z);
        // A cell a crumble apart once the clock runs out: the
        // pool falls away one at a time and the ground says so,
        // a crumble a cell, the paint holding its peril whole.
        const double at =
            w.world_time + spitter.melt +
            static_cast<double>(laid_cells) *
                static_cast<double>(kAcidCrumble);
        ++laid_cells;
        // The bedrock is painted but never taken: its cell is
        // booked to come back in its own colour at the melt. A
        // second pool over a cell still painted keeps the first
        // booking - the true colour is already said - and rides
        // its clock on to the later melt.
        if (c.z >= 62) {
            bool booked = false;
            for (AcidRestore& r : restores) {
                if (r.x != c.x || r.y != c.y || r.z != c.z)
                    continue;
                r.at = std::max(r.at, at);
                booked = true;
                break;
            }
            if (!booked && was != kAcidColour)
                restores.push_back(
                    AcidRestore{c.x, c.y, c.z, at, was});
            continue;
        }
        melts.push_back(AcidMelt{c.x, c.y, c.z, at});
    }
}
// The melts come due, a cell a pass of the tick: the block leaves
// by the hand of the acid nobody, the map edit told to the march
// and the loading clients the way any dig is.
void Zombies::acid_melt_tick() {
    for (size_t i = 0; i < melts.size();) {
        if (w.world_time < melts[i].at) {
            ++i;
            continue;
        }
        const AcidMelt m = melts[i];
        melts.erase(melts.begin() + static_cast<long>(i));
        if (!VoxelMap::valid(m.x, m.y, m.z) ||
            !w.map.solid(m.x, m.y, m.z))
            continue;
        // The booking refuses the floor of the world, and the
        // bite keeps the same word: a melt that reads the bedrock
        // or the water under it holds its crumble.
        if (m.z >= 62) continue;
        if (w.core_column_cell(m.x, m.y, m.z)) continue;
        if (w.core_zone_cell(m.x, m.y, m.z)) continue;
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::BlockAction));
        bw.write_u8(kAcidBlockId);
        bw.write_u8(static_cast<uint8_t>(kDestroyBlock));
        bw.write_i32(m.x);
        bw.write_i32(m.y);
        bw.write_i32(m.z);
        w.broadcast(bw, true);
        std::vector<Cell> removed;
        w.map.destroy_point(m.x, m.y, m.z, &removed);
        w.touched(removed, false);
    }
    // The paint comes off the bedrock the same cadence the melt
    // works at: the floor is given its own colour back, not taken,
    // and the repaint is said the way the paint was.
    for (size_t i = 0; i < restores.size();) {
        if (w.world_time < restores[i].at) {
            ++i;
            continue;
        }
        const AcidRestore r = restores[i];
        restores.erase(restores.begin() + static_cast<long>(i));
        if (!VoxelMap::valid(r.x, r.y, r.z) ||
            !w.map.solid(r.x, r.y, r.z))
            continue;
        // A hand may have aired its own colour over the paint:
        // the floor keeps whatever it wears now but the acid's.
        if (w.map.color(r.x, r.y, r.z) != kAcidColour)
            continue;
        w.map.set(r.x, r.y, r.z, r.colour);
        acid_block_repainted(r.x, r.y, r.z, r.colour);
    }
}

// The pool, a peril the whole paint holds: the acid works on
// whoever stands their ground inside it, a share of a grenade
// hurt a beat, until the melt takes the blocks out from under
// them. A body reads touched at the cells its feet and its
// stand hold, and a melt gone past its clock bites nobody -
// that block is already on its way down.
void Zombies::acid_pool_tick() {
    if (w.world_time < acid_beat_at) return;
    acid_beat_at = w.world_time + static_cast<double>(kAcidBeat);
    const int hurt = static_cast<int>(
        100.0f * static_cast<float>(spitter.to_people));
    if (hurt <= 0) return;
    for (auto& qq : w.players) {
        if (!qq || qq->zombie || !qq->alive || qq->spectator() ||
            qq->team != kPeople) continue;
        const int fx = static_cast<int>(std::floor(qq->body.pos.x));
        const int fy = static_cast<int>(std::floor(qq->body.pos.y));
        const int fz = static_cast<int>(std::floor(
            qq->body.pos.z + 2.25f));
        bool in_pool = false;
        for (const AcidMelt& m : melts) {
            if (w.world_time >= m.at) continue;
            if (m.x != fx || m.y != fy) continue;
            if (m.z != fz && m.z != fz + 1) continue;
            in_pool = true;
            break;
        }
        if (!in_pool)
            for (const AcidRestore& r : restores) {
                if (w.world_time >= r.at) continue;
                if (r.x != fx || r.y != fy) continue;
                if (r.z != fz && r.z != fz + 1) continue;
                in_pool = true;
                break;
            }
        if (in_pool)
            w.set_hp(*qq, qq->hp - hurt, nullptr, kFallKill,
                   &qq->body.pos);
    }
}

// The healer's work, at the pool's own beat: every walker standing
// in its reach wears a bed of pale blue at its feet, thinned inside
// a blink and kept fresh while the healer holds its ground, and
// the walker worst hurt among them is mended by the pace of a
// second level sentry each beat - the same gun everyone buys, the
// same word of it, tuned with it. A healer mends no healer of its
// own standing, that two of them read each other whole.
void Zombies::healer_tick() {
    if (w.world_time < heal_beat_at) return;
    heal_beat_at = w.world_time + static_cast<double>(kHealBeat);
    bool any_healer = false;
    for (auto& hp : w.players) {
        if (!hp || !hp->alive || !hp->zombie || hp->brute != kHealer)
            continue;
        any_healer = true;
        break;
    }
    if (!any_healer) return;
    const float reach2 = healer_reach * healer_reach;
    // The mend is the level 2 gun's own rate of hurt.
    const TurretTuning turret_cfg = w.sentries ? w.sentries->turret_cfg : TurretTuning{};
    const int mend = static_cast<int>(
        turret_cfg.damage[1] /
        static_cast<double>(turret_cfg.interval[1]) * kHealBeat);
    for (auto& hp : w.players) {
        if (!hp || !hp->alive || !hp->zombie || hp->brute != kHealer)
            continue;
        Player* worst = nullptr;
        for (auto& qq : w.players) {
            if (!qq || !qq->zombie || !qq->alive) continue;
            const float ddx = qq->body.pos.x - hp->body.pos.x;
            const float ddy = qq->body.pos.y - hp->body.pos.y;
            if (ddx * ddx + ddy * ddy > reach2) continue;
            w.vapour(static_cast<uint8_t>(
                       kHealBedFirst + heal_bed_next),
                   proto::SmokeStyle::Ground,
                   Vec3{std::floor(qq->body.pos.x) + 0.5f,
                        std::floor(qq->body.pos.y) + 0.5f,
                        std::floor(qq->body.pos.z + 2.25f) + 0.65f},
                   1, kHealRed, kHealGreen, kHealBlue, 0xE8, 5, 3);
            heal_bed_next = static_cast<uint8_t>(
                (heal_bed_next + 1) % kHealBeds);
            // The pick reads no healer standing: a mender never
            // mends a mender, itself or another.
            if (qq->brute == kHealer) continue;
            if (worst == nullptr || qq->hp < worst->hp)
                worst = qq.get();
        }
        if (worst != nullptr && worst->hp < 100 && mend > 0)
            w.set_hp(*worst, std::min(100, worst->hp + mend),
                   nullptr, kFallKill, nullptr);
    }
}

// /brute.
bool Zombies::on_chat(Host&, int player, const std::string& text) {
    if (text.rfind("/brute", 0) != 0) return false;
    brute_command(*w.players[static_cast<size_t>(player)], text);
    return true;
}

// A walker's input is set, then what a player's own client would tell
// everybody, the horde tells for it: the clients animate its walk by it.
void Zombies::on_steer(Host&, Player& p) {
    if (!p.zombie) return;
    steer_zombie(p);
    const uint8_t f = (p.input.mf ? 1u : 0u) | (p.input.mb ? 2u : 0u) |
                      (p.input.ml ? 4u : 0u) | (p.input.mr ? 8u : 0u) |
                      (p.input.jump ? 16u : 0u);
    if (f != p.net_input) {
        p.net_input = f;
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::InputData));
        bw.write_u8(static_cast<uint8_t>(p.id));
        bw.write_u8(static_cast<uint8_t>(f));
        w.broadcast(bw, false);
    }
    if (p.swing_shown && w.world_time >= p.swing_until) {
        p.swing_shown = false;
        ByteWriter bw;
        bw.write_u8(static_cast<uint8_t>(PacketId::WeaponInput));
        bw.write_u8(static_cast<uint8_t>(p.id));
        bw.write_u8(0);
        w.broadcast(bw, false);
    }
}

void Zombies::on_before_step(Host&, Player& p) {
    if (p.peer && p.alive && !p.zombie) remember_place(p);
    // A leaper in flight owes the sky its own hand: the arc is
    // steered here, before the world steps the body.
    if (p.zombie && (p.leap_stage == 1 || p.leap_stage == 3)) leap_fly(p);
}

void Zombies::on_after_step(Host&, Player& p) {
    if (!p.zombie) return;
    zombie_bite(p);
    spitter_tick(p);
    boomer_tick(p);
}

// These ran in every mode before, with nothing to do outside tower
// defense: no acid pool is booked and no healer stands.
void Zombies::on_settle(Host&) {
    acid_melt_tick();
    acid_pool_tick();
    healer_tick();
}

// A walker down: the ledger it stood on, the bounty to the hand that
// felled it, the pack closing its line.
void Zombies::fallen(Player& p, Player* by) {
    // A brute stood off the wave pays no toll of it: the ledger
    // counts its own walkers alone.
    if (!p.off_ledger)
        w.horde->on_zombie_killed();
    // A walker down pays its bounty to the hand that felled it -
    // the shooter, or the builder of a gun, when the gun spent
    // the round - and nothing to a fall of its own.
    const int pay = p.bounty > 0 ? p.bounty : w.econ->tuning.per_kill;
    if (by && by != &p && !by->zombie && !by->aim_bot)
        w.earn_zc(*by, pay);
    // The pack does not lose its way with a fallen mate: whoever
    // followed it follows whoever it followed.
    const int fallen_ahead = p.ahead_id;
    for (auto& qq : w.players)
        if (qq && qq->zombie && qq->ahead_id == p.id) qq->ahead_id = fallen_ahead;
    p.ahead_id = -1;
}

// The tank's hide: each hurt leaves it standing a share of itself, and
// the rounds a volley pays whole come a tenth at a time, gathering on
// the hide until a whole rounds off. A heal reads the other way and rides
// through untouched.
int Zombies::tank_hide(Player& p, int value) {
    if (p.zombie && p.brute == kTank && value < p.hp) {
        const double owed = p.hide_dust +
            (p.hp - value) *
            w.specials[static_cast<size_t>(kTank)].keeps / 100.0;
        const int whole = static_cast<int>(owed);
        p.hide_dust = owed - static_cast<double>(whole);
        value = p.hp - whole;
    }
    return value;
}

// The World's way to the walkers: nothing without the feature.
void Zombies::load_tuning(const Toml& toml) {
    for (const auto& e : toml.section("specials")) {
        const std::string& key = e.first;
        const double value = e.second.number;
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
            SpecialTuning& s = w.specials[static_cast<size_t>(kind)];
            const int n = static_cast<int>(value);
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
                spitter.every = std::max(0.1, value);
            } else if (kind == kSpitter && field == "_spit_range") {
                spitter.range = std::max(1, n);
            } else if (kind == kSpitter && field == "_spit_min") {
                spitter.min_range =
                    std::min(spitter.range - 1, std::max(0, n));
            } else if (kind == kSpitter && field == "_spit_lag") {
                spitter.lag = std::min(
                    std::max(0.0, value), kPastKeep);
            } else if (kind == kSpitter && field == "_spit_speed") {
                spitter.speed = std::max(0.5, value);
            } else if (kind == kSpitter &&
                       field == "_acid_to_people") {
                spitter.to_people = std::max(0.0, value);
            } else if (kind == kSpitter && field == "_acid_melt") {
                spitter.melt = std::max(0.0, value);
            } else if (kind == kSpitter && field == "_acid_pool") {
                spitter.pool = std::min(3, std::max(0, n));
            }
        } else if (key == "healer_with_tank_wave") {
            // Retired: the healer no longer holds the tank's waves, it
            // stands for a grunt no column leads. Read and left, so an
            // older file still says nothing wrong.
        } else if (key == "healer_reach") {
            healer_reach = std::max(4.0f, static_cast<float>(value));
        } else if (key == "breaker_stroke") {
            breaker_stroke = std::max(0.05, value);
        } else if (key == "breaker_dig_range") {
            breaker_dig_range = std::max(0.0, value);
        } else if (key == "leaper_hunt_chance") {
            leaper_hunt_chance = std::min(
                100, std::max(0, static_cast<int>(value)));
        } else if (key == "leaper_leap_every") {
            leap_every = std::max(0.5, value);
        } else if (key == "leaper_leap_hold") {
            leap_hold = std::max(0.1, value);
        } else if (key == "leaper_leap_perch") {
            leap_perch = std::min(128, std::max(
                10, static_cast<int>(value)));
        } else if (key == "leaper_leap_country") {
            leap_country = std::min(128, std::max(
                20, static_cast<int>(value)));
        } else if (key == "boomer_wave_first") {
            w.boomer_wave_first = std::max(1, static_cast<int>(value));
        } else if (key == "boomer_wave_every") {
            w.boomer_wave_every = std::max(0, static_cast<int>(value));
        } else if (key == "boomer_wave_scale") {
            w.boomer_wave_scale = std::min(100, std::max(
                5, static_cast<int>(value)));
        } else if (key == "boomer_fuse") {
            boomer_fuse = std::max(0.5, value);
        } else if (key == "boomer_chase") {
            w.boomer_chase = std::max(0.0, value);
        } else if (key == "boomer_red_lead") {
            boomer_red_lead = std::max(0.5, value);
        } else if (key == "boomer_arm") {
            boomer_arm = std::max(1.0, value);
        } else if (key == "boomer_core_hurt") {
            boomer_core_hurt = std::max(0, static_cast<int>(value));
        }
    }
    const SpecialTuning* specials = w.specials;
    w.log("towerdefense.toml: specials first waves %d/%d/%d/%d/%d/%d, "
          "bounties %d/%d/%d/%d/%d/%d",
          specials[0].first_wave, specials[1].first_wave,
          specials[2].first_wave, specials[3].first_wave,
          specials[4].first_wave, specials[5].first_wave,
          specials[0].bounty, specials[1].bounty,
          specials[2].bounty, specials[3].bounty,
          specials[4].bounty, specials[5].bounty);
    w.log("towerdefense.toml: spitter spit every %.1f, span %d-%d, "
          "lag %.1f, speed %.1f, acid %.2f of a hurt, melts in %.1f, "
          "pool %d",
          static_cast<double>(spitter.every), spitter.range,
          spitter.min_range, static_cast<double>(spitter.lag),
          spitter.speed, spitter.to_people, spitter.melt,
          spitter.pool);
}

}  // namespace feature

void World::add_zombie(const horde::SpawnAt& at, int special, bool off_ledger) {
    if (zombies) zombies->add_zombie(at, special, off_ledger);
}

void World::free_dead_zombies() {
    if (zombies) zombies->free_dead_zombies();
}

}  // namespace host
