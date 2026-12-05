#pragma once
// The horde logic for the tower defense mode: waves of zombies that
// walk to the core the players defend. Ported from the mode's Lua
// draft (xrs_td_horde.lua), same state machine and rules, onto this
// server's map; the training course host runs it. This file holds the
// logic only: waves, the flow field and the build veto. Physics,
// players and packets stay in Server.cpp, which steers the zombies it
// owns by asking this class where to step.
//
// The flow field is one flood from the core over the map's standing
// surfaces (the top of every solid run with headroom above it),
// recomputed on a debounce after every edit. A zombie steps to the
// neighbouring surface with the lowest distance: the cheapest path
// around whatever has been built since. A wall's top is one surface
// and the floor of a tunnel through it is another, so a path goes
// under a wall as well as over it, and no wall closes the town
// completely.
//
// Zombies walk, and dig only when walking fails. Besides the leg field
// there is a dig field: falls up to kFall count as reversible, and a
// climb or drop beyond the leg limits is crossed at kDigPenalty steps
// a block, the time digging that block takes at dig_seconds per
// voxel. The dig field is consulted only on a stuck licence (stuck
// clock or dig watch run out), so zombies dig through a wall only
// when walking cannot get them through. The leg field keeps its
// crossings reversible: a step of kWalkClimb up or down is a climb,
// anything more is a wall. On a map that names the core's layer, a
// one-block stair rising from a floor that layer tops costs nothing
// extra, so the stairs a map lays to its core beat any gallery under
// them. The field also keeps to the open: a cell hedged by a wall on
// either side of the step costs more than one with room on both
// sides, so a path a walker would jam on is taken only where the map
// leaves no other way in. A change of level costs the same way: each
// block of climb or drop a crossing spends costs more than a level
// step, so where the ground offers a flat way around its folds the
// wave takes it and stays one pack. On open level ground the price is
// one a step. Zombies take no falling damage, but the field never
// routes them into a fall it cannot route them out of: the flood
// takes the stairs and the ramps, and neither climbs nor pours down a
// cliff.
//
// The build veto asks the field's question the other way round: with
// the cell a player wants to build at held out as unwalkable, is there
// still a route from a spawn corner to the core? If not, and there
// was one before, the block would seal the last way in and is
// refused. When the map is already sealed (or the field is out of
// date) the veto fails open and lets the build through; a sealed
// world stays sealed to the leg field, and the dig field is the way
// through it: the scout anchors a wave on the dig field's frontier
// when the leg field cannot reach a spawn point at all, so a walled
// town still gets its waves, at the digger's own pace. The field can
// be read out cell by cell (trace_route), each cell with the surface
// the route runs on, which the host paints at that height so the way
// in can be watched.
#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <random>
#include <utility>
#include <vector>

class SolidMap;

namespace horde {

enum class Phase {
    Prep,          // before wave one: build, while the field is fresh
    Wave,          // zombies walking
    Intermission,  // a wave cleared: the core mends a little
    Victory,       // the last wave cleared
    Defeat         // the core fell
};

struct Config {
    // The cell the zombies walk to.
    int core_x = 256, core_y = 256;
    // The z layer of the core marker's top block, as the host reads it
    // from the ground the core stands on; -1 when the host has no value
    // (the tests' flat world keeps the old blanket seeding). The flood
    // starts only on the floor this names: every other surface of the
    // core's column - the hilltop of a cave that sealed the core under
    // the map - gets no distance and starts no walk, because a zombie
    // standing on it is not at the core.
    int core_top_z = -1;
    // The spawn points zombies come from: the centre of each one's reach.
    // Ten of them: the map's four corners and six more spread along its
    // edges, so later waves can open more fronts than the corners alone.
    // A wave uses as many of them, in the ranked order, as its own number
    // says; a point the field never reaches spawns nothing, whatever its
    // number.
    static constexpr int kSpawnSites = 10;
    int spawn_x[kSpawnSites] = {32, 479, 32, 479, 181, 330, 181, 330, 32, 479};
    int spawn_y[kSpawnSites] = {32, 32, 479, 479, 32, 32, 479, 479, 255, 255};
    // A site the map named may stand under a roof the terrain alone would
    // misname: the third number of its triple is the z layer of the ground
    // the wave is asked to stand on, the same trust the core foot layer
    // enjoys (-1 reads the terrain itself).
    int spawn_z[kSpawnSites] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
    // Whether the map named its spawn sites, and how many it named: the
    // named sites are then the whole pool the fronts come from, exactly
    // as named, no redraw ever moving them, and a wave that opens fewer
    // fronts than the pool holds draws them by lot (see draw_lot). A
    // map that named none keeps the ten built above and the dealing
    // quarters of roam_spawns.
    bool spawn_named = false;
    int spawn_count = kSpawnSites;
    // The spawn box width of earlier days; the clearing is five by five now.
    int spawn_size = 12;
    // Whether each wave deals its fronts a new set of centres around the
    // town (see Horde::roam): a front keeps its colour and moves its
    // ground between waves, and the centres spread evenly anew around the
    // town every wave. The set is dealt the moment the previous wave falls,
    // so the intermission trail already shows where the next wave comes
    // from. Off (the tests' deterministic reading) the centres stay as
    // named above, wave after wave.
    bool roam_spawns = false;
    // The roaming band: a centre keeps this far off the map's edge, and
    // may be drawn this far back along its ray toward the town, so the
    // centre sits somewhere in the ring around the town rather than
    // pinned to the border itself.
    static constexpr int kRoamMargin = 16;
    static constexpr int kRoamPull = 64;
    double prep_seconds = 20.0;
    double intermission_seconds = 12.0;
    // Zombies spawn at an interval, not all at once. The interval is short
    // so a wave still starting does not read as a stalled wave: the horde
    // looks like one body rising and walking.
    double spawn_interval = 0.25;
    // The waves keep coming while the ramp still has something new to
    // show: the points all open by ten, and the packs keep growing past
    // the cap. With zero the campaign never ends: whatever falls, another
    // wave stands up, and no last wave hands the game its Victory. A
    // number keeps the old campaign, for a run that wants an end; zero is
    // the value the tests rely on for an endless run.
    int wave_count_max = 0;
    int core_hp = 150;
    // How much of the core's health a cleared wave mends back.
    int core_mend = 25;
    // Safety net: a wave that stalls (zombies lost or stuck, the wave
    // never ending on its own) is cleared whole after this many seconds,
    // like the /clearwave command does. The wave count is unchanged.
    // 0 disables the net. Boss waves never load it.
    double wave_safety_seconds = 240.0;
    // How long after an edit the field is recomputed. Two seconds: the
    // licences keep their clock while ground changes under the pack, and
    // a breach the pack itself opens is still read before the licence
    // can be asked again.
    double field_period = 2.0;
    // The recompute after an edit is walked this many states a tick (the
    // field in use stands until the new one is whole, then swaps), so no
    // tick pays the whole flood; about 55 ns a state. 0 walks it whole,
    // in the tick that asks.
    int field_budget = 30000;
    // How big a wave is: the waves open fronts as they number, one
    // spawn point more a wave until the points reach their cap - and
    // the dead a wave counts climb their own ramp: five the first
    // wave, five more a wave to the fifth, ten more a wave to the
    // tenth, twenty more a wave ever after. The ramp is cut to the
    // packs each point stands, so a thin front of points field packs
    // as deep as a wide one. The whole of it is capped at
    // kWaveMaxZombies, the world's own budget of the dead - what the
    // slots cannot stand is skipped at the raising, one at a time,
    // and never a wave that waits on it.
    int spawn_point_cap = kSpawnSites;
    int wave_scale = 100;   // the share of the ramp a wave walks
    static constexpr int kWaveMaxZombies = 250;
    int wave_target(int wave) const {
        const int w = (std::max)(1, wave);
        int t;
        if (w <= 5)
            t = 5 + 5 * (w - 1);
        else if (w <= 10)
            t = 25 + 10 * (w - 5);
        else
            t = 75 + 20 * (w - 10);
        // The host may stand a wave thinner than the ramp counts: the
        // scale is its own setting, said between the waves, its floors
        // kept honest however deep it cuts.
        t = t * (std::max)(0, wave_scale) / 100;
        return (std::max)(1, t);
    }
    int wave_points(int wave) const {
        int pool = kSpawnSites;
        if (spawn_named && spawn_count >= 1 && spawn_count < kSpawnSites)
            pool = spawn_count;
        int cap = spawn_point_cap < 1
            ? 1 : (spawn_point_cap > kSpawnSites ? kSpawnSites : spawn_point_cap);
        if (cap > pool) cap = pool;   // fewer named sites than fronts to open
        const int w = (std::max)(1, wave);
        return w < cap ? w : cap;
    }
    int wave_pack(int wave) const {
        const int points = wave_points(wave);
        const int want = (std::max)(1, wave_target(wave));
        return (want + points - 1) / points;   // the ramp cut to packs
    }
    int wave_zombies(int wave) const {
        return (std::min)(kWaveMaxZombies, wave_points(wave) * wave_pack(wave));
    }
    // How zombies cross: the leg field is reversible - a step of at most
    // kWalkClimb up or down, and anything more is a wall. Zombies take no
    // falling damage, but the route never feeds them into a drop it cannot
    // lead them out of: the stairs, the ramps and the notches are the way,
    // and cliffs and pits wall both ways.
    // Beside the leg field runs the dig field, which takes what the legs
    // refuse: a fall counts up to kFall, a climb beyond the jump and a
    // drop beyond it are each crossed at kDigPenalty steps a block, and a
    // one-block stair rising toward the core's named layer is a level
    // crossing at no extra price. A drop off a ledge is not walked back
    // up, and a hollow under a floor stops outbidding the road around:
    // these crossings cost half their old price (the balance phase's
    // call). Rooms without headroom stay unreachable even to the dig
    // field: the walk stands on surfaces, and a floor a body cannot stand
    // under is none.
    // The knobs, for the balance phase to turn: `dig` enables the whole
    // licence (the field one way, the veto and the anchors stay the
    // legs' own), and dig_seconds is the pace of the work, one voxel of
    // the crossing removed per dig_seconds - the living digger's own
    // rhythm, three blocks a second. The field's price of a block is
    // kDigPenalty steps a block, and the two are separate knobs: the
    // price says which walls are worth the detour, the pace says how fast
    // a chosen one falls. z grows downward, so a climb is the negative
    // side of the delta. kWalkDrop no longer bounds a crossing: it bounds
    // a spawn. The anchor of a wave stands at its ring's own ground
    // level, never on a perch more than kWalkDrop above it.
    static constexpr int kWalkDrop = 5, kWalkClimb = 2;
    // Zombies stand three blocks tall, and no route may promise a floor
    // their bodies cannot stand under: kStandHead open voxels overhead is
    // what every counted surface asks. The two the walk once demanded were
    // too lenient - a low tunnel mouth or a canopy's hem counted as a
    // floor there, and the pack that took it piled up against a standstill
    // the terrain won, wave on wave. The walk now asks what spawns always
    // asked, one short of the clear_of four: a floor the zombies truly
    // fit.
    static constexpr int kStandHead = 3;
    static constexpr int kFall = 63, kDigPenalty = 6;
    bool dig = true;
    double dig_seconds = 1.0 / 3.0;
    // A crossing that changes floor costs extra: the pack walks best on
    // one level, and every block of climb or drop it spends is priced at
    // kLevelShy steps, so the flood keeps to the flat wherever the map
    // leaves a way around its hills and dips - a fold in the ground is
    // taken only where it is the only crossing, and the walk around it
    // is worth kLevelShy steps a block. On level ground the price is
    // zero: one step a cell.
    static constexpr int kLevelShy = 8;
    // A tread that spends the whole jump - a move of two blocks in one
    // crossing - pays kJumpShy steps on top of its own blocks of climb:
    // with two stairs side by side, one of one block and one of two, the
    // one-block stair wins where the detour is worth its price, so where
    // both stand the pack climbs one block at a time - and where the
    // tall tread is the only way up, it is walked as ever.
    static constexpr int kJumpShy = 5;
    // How many spawn points a wave comes from is the wave's own number,
    // read at wave_points: one while the route is watched, more as the
    // walk proves itself. The points are ranked by the way the walk
    // reads into each and the wave takes the first few of that order -
    // anything else is a coin toss the terrain wins.
    // How far out from its asked-for centre a corner's spawn point may be
    // sought, in rings: the anchor of a wave is the far end of the walk
    // inside that reach - the frontier, wherever the borderlands stop the
    // legs - so the corners a real map names in mountains and sea only
    // point at which quarter's border the wave walks in from.
    static constexpr int kSpawnSearch = 200;
};

// One zombie due at `at`, standing on a floor of its corner's
// clearing - the site's own floor, or one of the square's around it.
// `corner` is the corner it comes from: the wave walks as one pack per
// corner, the leader out in front and the rest following it. `lead`
// says this tread is that front's leader - the walker whose route the
// pack follows, so a special that stands for a walker may pass the
// head by and take a follower's tread instead.
struct SpawnAt {
    int x, y, z;
    double at;
    int corner;
    bool lead = false;
};

// One cell of a route: the cell on the map the line of march is painted
// on, and the surface of it the route runs on. The host builds its route
// one of these at a time and paints at that height - never on the top of
// whatever column happens to stand over the road.
struct RouteCell {
    int x, y, z;
};

class Horde {
public:
    Horde(const SolidMap& map, const Config& cfg);

    // The host clock (world_time, seconds). Moves the phases and
    // recomputes the field when it is stale.
    void tick(double now);
    // Timing on (it is also on with ZS_TD_TIMING=1 in the environment): the
    // line every 10 s of game time goes to `sink`, or to stderr without one.
    static void enable_timing(std::function<void(const std::string&)> sink);

    Phase phase() const { return phase_; }
    int wave() const { return wave_; }
    // Seconds until the current phase ends; -1 when it is not a countdown.
    double phase_left(double now) const;
    // The countdown to wave one stands still while the host holds it:
    // the first wave leaves only once a player has taken the field.
    void hold_prep(bool hold) { prep_hold_ = hold; }
    // True once the running wave outlived its clock (see
    // Config::wave_safety_seconds). Latched: the host reads it on a
    // later tick and clears the wave. The next wave start reloads the
    // net.
    bool safety_net_fired() const { return net_fired_; }

    // Zombies of this wave that are walking or waiting, as the brain counts
    // them: raised by every spawn taken, lowered by every kill the host
    // reports.
    int zombies_up() const { return up_; }
    // The wave is done when no zombie is waiting or walking and the
    // host reports no boss standing (hold_).
    bool wave_cleared() const {
        return pending_.empty() && up_ <= 0 && hold_ <= 0;
    }
    // Boss wave: the host sets the boss count of the next wave before
    // it starts. That wave then spawns no walkers and no special of
    // its own; the host spawns the bosses itself. The wave clears when
    // its walkers are down AND the standing-boss count the host
    // reports (balls_standing, every tick) is 0.
    void ball_wave_next(int balls) { ball_next_ = balls; }
    void balls_standing(int standing) { hold_ = standing; }
    // The anchor cell of a front's leader, held by scout(). The host
    // spawns the bosses there too: a boss wave enters from the same
    // fronts as a walker wave.
    void front_anchor(int rank, int& x, int& y) const {
        const int corner = ranked_corner(rank);
        x = anchor_x_[corner];
        y = anchor_y_[corner];
    }
    int core_hp() const { return core_hp_; }
    // How many zombies the last wave could truly stand up: a corner with no
    // way in the walk can take raises nothing, and the host says so when
    // the count falls short of the wave's price.
    int placed() const { return placed_; }
    // The fronts a wave `wave` comes on: its ranked first ranks that the
    // scout anchored, counted in the wave's own points - the ranks the
    // placing raises its packs on, whatever the corners are. The host
    // reads it to draw one trail a front, each in its front's own colour:
    // a wave of many fronts is watched as many ways in, not one.
    int wave_fronts(int wave) const;
    // The pool the fronts come from: the whole ten, or the sites a map
    // listed when it named any at all.
    int spawn_pool() const {
        if (!cfg_.spawn_named || cfg_.spawn_count < 1)
            return Config::kSpawnSites;
        return cfg_.spawn_count < Config::kSpawnSites
                   ? cfg_.spawn_count : Config::kSpawnSites;
    }

    // The corner of `rank` in the order the last wave walked its corners
    // in: rank 0 is where the wave comes from, anchored, its route truly
    // ending at the core's doorstep, the shortest first. When the terrain
    // only offers a dead end, that reads as the rank's corner too - the
    // walk takes whatever way the map leaves it.
    int ranked_corner(int rank) const {
        if (rank < 0 || rank > Config::kSpawnSites - 1) return 0;
        if (cfg_.spawn_named && rank < lot_n_) return lot_corner_[rank];
        return rank_corner_[rank];
    }
    // The settings this runs with, for the host's announcements.
    const Config& config() const { return cfg_; }

    // The cells of the zombies due by `now`, taken out of the queue.
    bool take_due(std::vector<SpawnAt>& out, double now);
    // A zombie of the walking count went down.
    void on_zombie_killed();
    // The core took a hit. Its health floors at zero and Defeat follows.
    void on_core_damaged(int amount);
    // The share of the ramp the coming wave stands, in percent.
    void set_wave_scale(int percent) { cfg_.wave_scale = percent; }
    // The core's maximum health raised: the plating a player buys in the
    // store, so both the maximum and the current health rise together,
    // and a full-health core gains the whole amount.
    void add_core_max_hp(int amount);
    // Clear the wave, as the /clearwave command does: nothing pending,
    // no zombies up, the core mended fully. A defeat is called off:
    // the game returns to intermission and the next wave follows on
    // the clock. A victory is kept.
    void clear_wave(double now);
    // Everything from the beginning: Prep again, the field as it stands.
    void restart(double now);

    // Whether a block at (x, y, z) may be built: false only when it would
    // seal every route from a spawn corner to the core. One flood answers
    // the one column; the field itself is refreshed by the debounce, not
    // by the veto - a veto that ran its own floods would ask three floods
    // per brick, and a server that stalls on one such read reads to the
    // client as gone for good.
    bool can_build(int x, int y, int z);
    // The same question for a whole line of blocks at once, its columns
    // given as (x, y) pairs: one flood holds them all out together, where
    // a brick a cell asked a flood each - a flank of a pyramid is fifty
    // floods no client should wait out. Asked together, the line cannot
    // slip past the veto what its bricks alone would pass: two that seal
    // between them what neither seals alone are caught in the one ask.
    bool can_build_line(const std::vector<std::pair<int, int>>& columns);
    // The map changed (built or destroyed): the field follows, debounced.
    void on_map_edited();
    // The core moved to a cell already standing there (its column built
    // and aired on request): top_z is the layer of its new top block, and
    // the field walks to the new place at its next recompute, the same
    // debounce an edit has.
    void move_core(int x, int y, int top_z);

    // Where a zombie at cell (x, y) should step: the neighbour of the lowest
    // field distance, which heads to the core around obstacles. False when
    // no step helps (at the core, or nowhere reachable); a straight step
    // towards the core is tried first as the fallback, so a broken field
    // walk is a slow walk, not a standstill.
    bool next_step(int x, int y, int& tx, int& ty);
    // The same advice for a walker whose feet are at z: the read is taken
    // from the floor the body stands on, not the cell's cheapest one -
    // which can be a tunnel's floor the legs can never reach from where
    // they are, and a walker sent chasing it paces between the cell it
    // holds and the cell it is told to want, forever. Every neighbour's
    // candidate floor is measured against that footing, so the step handed
    // back is one the legs can make without letting go of the ground.
    // False on the same terms as the two-argument read; the host falls
    // back to that one when the feet are in the air or on a floor the walk
    // has no data about. The surface the crossing runs onto is handed back
    // in tz as well: the floor the advice is priced against. A tread two
    // above the feet prices as a climb with its own vault, not a
    // standstill at a wall face; the straight line the broken field walks
    // and the core cell both keep tz at what the caller reached in with:
    // no route data, no price.
    bool next_step(int x, int y, int z, int& tx, int& ty, int& tz);
    // The dig advice: the same downhill read taken on the dig field, the
    // one that crosses what the legs refuse - a fall may be taken and a
    // climb may be dug through, both at the dig field's own prices - so
    // the step handed back is not always one the legs can make: `tz` is
    // the floor the crossing runs onto, a climb of more than kWalkClimb
    // over the walker's feet is the host's signal to draw the spade, and
    // a drop is walked off - zombies take no falling damage. False where
    // the dig field is silent, or downhill has nothing to say; nothing is
    // steered towards the core on a straight line here, for the dig
    // advice is only asked where the leg advice has already failed, and
    // a straight line through a wall is how the wall got its crowd.
    // Consulted only on a stuck licence.
    bool next_dig_step(int x, int y, int z, int& tx, int& ty, int& tz);
    // Whether a cell is within `cells` of the core in the plan - the
    // height is no part of it; the host's zombie_at_core adds the
    // column's level, so a walker stands ON things, not near them.
    bool near_core(int x, int y, int cells) const;
    // The advice of the hunt: the same downhill read taken on a field
    // the hunt owns, flooded from the person the host names by
    // hunt_follow. The crossings and their prices are the same walk, so
    // a hunter walks around a wall as the pack does, never through it.
    // At the hunted cell no step helps; off the hunt field the advice
    // heads straight for the person, terrain permitting - a slow press,
    // not a standstill. False when no person is hunted, or nothing
    // helps.
    bool hunt_step(int x, int y, int& tx, int& ty);
    // The player the hunt field leads to, told every tick by the host: the
    // field follows at its own cadence, one flood while the player keeps
    // their cell, a flood the moment they take another. An invalid player
    // stands the field down entirely.
    void hunt_follow(int px, int py, double now);
    // The probe readout for the host: the distance the hunt field holds
    // for the column a hunter stands in, kUnreachable when the walk has
    // no data about it - the number the map debug asks of a lost
    // chase.
    int hunt_reach(int x, int y) const;

    // The anchor the last wave walked in from at `corner`: on a map that
    // named its sites, the named ground itself - the first cell the walk
    // reaches at the asked layer within the sweep - the point wherever it
    // stands, the ground beside it wherever it does not; on any other map
    // the frontier of the walk within kSpawnSearch rings of the centre
    // its corner asked of, at its own ground level, kept from the wave
    // and its placing. False when the corner reach holds no footing (a
    // corner with no anchor raises nothing).
    bool corner_anchor(int corner, int& x, int& y) const;
    // The anchors of the corners and the ranking of their ways in: the
    // reading the waves place themselves by, and the one the host paints
    // the way in from while the world waits or walks. place_wave asks it
    // before the wave starts; tick keeps it fresh through the waiting
    // phases, wherever the field under it was recomputed. Asked in the
    // open, for the tests read the anchors outright.
    void scout();
    // The way in from a cell, read off the walk: the cells one at a time,
    // each a legal crossing downhill, until the core's doorstep, each with
    // the surface the route runs on. The route handed back is the pack's
    // line of march - the host paints it so the way can be watched.
    // False when the cell is not on the walk at all.
    bool trace_route(int x, int y, std::vector<RouteCell>& out);
    // The ground a carried pack may stand on: the floor of the cell the
    // legs themselves count, opened under the clearing a wave spawns in -
    // five square, four open high. The last resort the host keeps for a
    // pack the terrain pins rides the road to this ground only (see
    // teleport_pinned on the host side): it lands on honest legs-ground,
    // never over a gate. -1 when the cell holds no floor a zombie can
    // stand on.
    int stand_floor(int x, int y) const;
    // The same read off the dig field: the crossing downhill may be a
    // wall's top or a drop, for the dig field takes them - the route
    // handed back is the spade's line of march, painted the same way, so
    // a walled town can see where its fences will be gnawed.
    // False on the same terms.
    bool trace_dig(int x, int y, std::vector<RouteCell>& out);

    // For tests: the field's distance from the core, or -1 unreachable.
    int distance(int x, int y) const;
    // The field's distance of the floor a body at z stands on - the walk's
    // own measure of whether a walker is getting anywhere, read at the
    // feet. The cell's cheapest floor can be one the legs never touch;
    // this one is the floor they are on, or -1 when no floor of the
    // column near z is on the walk.
    int distance(int x, int y, int z) const;
    // The same read off the dig field: the dig route home from the
    // floor a body at z stands on, or -1 when no floor of the column
    // near z is on that walk. A walker the spade leads crosses ground
    // the legs price no way over, and its progress is the dig field's
    // own count, not the leg field's silence.
    int dig_distance(int x, int y, int z) const;

private:
    // The most standing surfaces one column may carry: a wall's top and the
    // floor of the tunnel through it are two; anything stacking deeper than
    // this is not stood on today.
    static constexpr int kSurfMax = 4;

    // The clearing a wave spawns in: this many cells each way around the
    // site (so five by five), four voxels high.
    static constexpr int kRoomHalf = 2;

    void recompute();
    int ground(int x, int y);
    // One cell's standing surfaces: every solid run top with the two voxels
    // above it open. fill_surfaces scans the column once; the rest read the
    // cache. surface() gives the k-th surface's z, surf_count how many the
    // column carries; best_state gives the surface with the lowest field
    // distance (or -1 when the cell is off the walk).
    void fill_surfaces(int x, int y);
    int surf_count(int x, int y);
    int surface(int x, int y, int k);
    int best_state(int x, int y) const;
    // The best surface of the hunt, the same read on the hunt field.
    int best_hunt_state(int x, int y) const;
    // The dig walk's own read of the same two: the surface with the lowest
    // dig distance, and the reached floor that meets the feet at z.
    int best_dig_state(int x, int y) const;
    int near_dig_state(int x, int y, int z) const;
    // The standing surface of the column the walk has reached that meets
    // the feet at z: of the floors that carry the body, the one just
    // under the soles. -1 when no floor the field reaches is near the
    // asking height. Ties keep the cheaper floor.
    int near_state(int x, int y, int z) const;
    // A body's standing room at the given floor: the walk demands three
    // open voxels - zombies stand three tall - and a spawn asks four, one
    // voxel of margin. A spawn place asks it of its own column and of
    // every side, so no wave member spawns inside a wall.
    bool clear_of(int x, int y, int z) const;
    // The clearing a wave spawns in: five cells square, four voxels high,
    // every column of the square open above the floor at z. The road
    // names its site; the square gives the wave its room - the map has no
    // voxels past its edges, so a border cell's missing side is sky.
    bool box_clear(int x, int y, int z) const;
    bool reach_spawn(const std::vector<uint16_t>& dist) const;
    // A flood in flight: the ring of buckets and where the walk stands in
    // it, so a walk can be spread over calls.
    struct FloodRun {
        std::vector<uint32_t> ring[512];
        std::vector<uint16_t>* dist = nullptr;
        int block_x = -1, block_y = -1;
        bool dig = false;
        const std::vector<int32_t>* held = nullptr;
        const int* box = nullptr;
        int pending = 0;   // entries in the ring
        int d = 0;         // the distance being settled
        size_t bi = 0;     // how far into its bucket
    };
    void flood_begin(FloodRun& r, std::vector<uint16_t>& dist, int block_x,
                     int block_y, bool dig, int seed_x = -1, int seed_y = -1,
                     const std::vector<int32_t>* held = nullptr,
                     const int* box = nullptr);
    bool flood_run(FloodRun& r, size_t budget);
    void refresh_surfaces();
    void field_job_begin();
    void field_job_step();
    void swap_tables();
    void flood(std::vector<uint16_t>& dist, int block_x, int block_y, bool dig,
               int seed_x = -1, int seed_y = -1,
               // further columns held out of the walk together, as
               // sorted cell indices: the line veto's one ask
               const std::vector<int32_t>* held = nullptr,
               // the walk's box {x0, y0, x1, y1}, inclusive: states
               // outside it are never entered (the hunt's own reach)
               const int* box = nullptr);
    // The asked-for centres, dealt at the horde's birth and again the
    // moment each wave falls when roam_spawns is on: the corners'
    // quarters shuffle round the compass and each centre is drawn
    // inside its own quarter's ring band around the town, so the
    // wave's fronts spread round it wherever the terrain then lets
    // their ways run - and the intermission that follows a fall
    // already paints the trail of the round the next wave stands in.
    // Informs the scout's reading and the veto's (both read
    // roam_x_/roam_y_).
    void roam();
    // The fronts of the wave the reading prepares, drawn from the named
    // pool by lot when the wave opens fewer of them than the pool holds
    // (a map that named no site keeps the scout ranking whole).
    void draw_lot();
    void begin_wave(double now);
    void place_wave(double now);

    const SolidMap& map_;
    Config cfg_;
    Phase phase_ = Phase::Prep;
    int wave_ = 0;
    int up_ = 0;
    int core_hp_;
    double phase_until_ = 0.0;
    // The Prep countdown holds while the host says nobody has spawned.
    bool prep_hold_ = false;
    std::vector<SpawnAt> pending_;
    // The field: a distance per standing surface (kSurfMax of them a cell),
    // and the z of every surface the columns carry, scanned once a recompute
    // (surf_n_ of -1: this column is not scanned yet).
    std::vector<uint16_t> dist_;
    // The spade's own field: the same surfaces, the dig walk's own prices
    // on the crossings between them. Its distance is never higher than
    // the legs' own, and it is only read on the licences of the pinned.
    std::vector<uint16_t> dig_dist_;
    // The hunt field: the same surfaces, the same prices, flooded from
    // the person the host names instead of the core, at most once each
    // kHuntRefresh while the person holds their cell, and the moment
    // they take another. One walk for every hunter, as the core field
    // is one walk for every grunt.
    std::vector<uint16_t> hunt_dist_;
    int hunt_x_ = -1, hunt_y_ = -1;
    double hunt_at_ = -1e9;
    static constexpr double kHuntRefresh = 1.0;
    // The hunt flood runs at most every kHuntGap seconds, and only
    // inside kHuntRadius cells of the person (hunt_box_: x0, y0, x1, y1).
    static constexpr double kHuntGap = 0.25;
    static constexpr int kHuntRadius = 96;
    int hunt_box_[4] = {0, 0, -1, -1};
    std::vector<int16_t> surf_z_;
    // The column each cached scan was read from: a recompute rescans only
    // the columns that differ.
    std::vector<uint64_t> col_snap_;
    // The veto's walk, kept between asks, and the flood's bucket ring
    // (kRing a power of two above the dearest crossing).
    std::vector<uint16_t> veto_dist_;
    static constexpr int kRing = 512;
    FloodRun run_;
    // The incremental recompute: its own run, spare surface tables and
    // spare distances, built beside the field in use.
    FloodRun job_;
    std::vector<int16_t> bz_;
    std::vector<int8_t> bn_;
    std::vector<uint64_t> bsnap_;
    std::vector<uint16_t> bdist_core_, bdist_dig_;
    bool job_active_ = false;
    int job_stage_ = 0;
    std::vector<int8_t> surf_n_;
    bool field_dirty_ = false;
    double field_at_ = 0.0;
    // Whether the anchors and the ranking still stand on the field as it
    // was last recomputed: false once the field moved, scouted again by
    // the next tick's waiting phase or the next wave's placing.
    bool scouted_ = false;
    // Safety net deadline: the running wave outlives it at
    // wave_deadline_at_. -1 when no wave runs, when the net is off,
    // or on a boss wave. net_fired_ latches the firing; the next wave
    // start reloads the net.
    double wave_deadline_at_ = -1.0;
    bool net_fired_ = false;
    // Where the wave last walked in from, one anchor a spawn point (-1
    // for none): the route the host paints is traced from here.
    int anchor_x_[Config::kSpawnSites] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
    int anchor_y_[Config::kSpawnSites] = {0};
    // The layer the anchor itself stands on, the scout's own read of its
    // cell: on a map that named its sites, the ground the name asked for,
    // whatever floor the walk likes better there - the wave spawns on it,
    // not on the roof the legs reach first. -1 for none.
    int anchor_z_[Config::kSpawnSites] = {-1, -1, -1, -1, -1,
                                        -1, -1, -1, -1, -1};
    // The spawn points in the order the last wave walked them (rank 0
    // first), and how many zombies that wave truly spawned.
    int rank_corner_[Config::kSpawnSites] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
    int placed_ = 0;
    int ball_next_ = 0;  // boss count of the next wave, set by the host
    int ball_now_ = 0;   // boss count of the running wave
    int hold_ = 0;       // bosses the host reports standing; the wave does
                         // not clear while it is above 0
    // The asked-for centres the scout sweeps round and the veto reads:
    // the settings' own until the horde roams them (see roam()). The
    // deterministic tests get the settings' quarters; the game deals
    // its own, at birth and again as each wave falls.
    int roam_x_[Config::kSpawnSites] = {};
    int roam_y_[Config::kSpawnSites] = {};
    // The fronts drawn by lot for the wave draw_lot prepared: the corners
    // a named pool wave truly comes from, in scout order between them,
    // kept across field edits so a walking wave never re deals the set
    // it already placed.
    int lot_corner_[Config::kSpawnSites] = {};
    int lot_n_ = 0;
    int lot_wave_ = -1;
    std::mt19937 rng_{std::random_device{}()};
};

}  // namespace horde
