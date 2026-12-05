#pragma once
// The training server's shared types: the constants, the guns, the players,
// the tunings and the small helpers that the server (Server.cpp) and its
// features (Feature.h) all work with. Internal to the training server.

#include "Server.h"
#include "Economy.h"
#include "Grenade.h"
#include "Horde.h"
#include "MapGen.h"
#include "Physics.h"
#include "Protocol.h"
#include "ScoreBook.h"
#include "SolidMap.h"
#include "StoreCatalog.h"
#include "TrainingCourse.h"
#include "TrainingModes.h"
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

// The store's own table, in the names its callers already use.
namespace store = training::store;


using proto::ByteReader;
using proto::ByteWriter;
using proto::PacketId;

// pyspades/constants.py, the ones this file uses and their neighbours (kept
// whole so a row reads like the original).
[[maybe_unused]] constexpr int kWeaponKill = 0, kHeadshotKill = 1, kMeleeKill = 2, kGrenadeKill = 3,
                               kFallKill = 4, kTeamChangeKill = 5, kClassChangeKill = 6;
[[maybe_unused]] constexpr int kBuildBlock = 0, kDestroyBlock = 1, kSpadeDestroy = 2, kGrenadeDestroy = 3;
constexpr int kToolSpade = 0, kToolBlock = 1, kToolWeapon = 2;
[[maybe_unused]] constexpr int kTorso = 0, kHead = 1, kArms = 2, kLegs = 3, kMelee = 4;
constexpr int kErrorWrongVersion = 3, kErrorFull = 4;
constexpr float kMaxBlockDistance = 6.0f;
constexpr float kMaxDigDistance = 6.0f;
constexpr float kMeleeDistance = 3.0f;
constexpr int kBuildTolerance = 5;
// Player ids are a byte and 255 means nobody.
constexpr int kSlots = 255;
constexpr double kTick = 1.0 / 60.0;
constexpr size_t kMapChunk = 8192;
// Teamplay: how long a relayed ping lasts, and how often one player may send.
constexpr float kPingDuration = 10.0f;
constexpr double kPingInterval = 1.0;
// A target back on its lane after it falls.
constexpr float kTargetRespawn = 2.0f;
// On the course a person is always blue; the targets are green.
constexpr int kPeople = 0, kTargets = 1;
// A zombie fresh out of the pile walks through its own for this long,
// until the wave has settled into single file. Two is enough: they are
// born a cell apart in the clearing, and the longer window only ever
// bought the pile its twenty seconds of standing still.
constexpr double kZombieSettle = 2.0;
// The dead's own answer to the walk's two-block step - a crossing the
// field prices as one jump, though the hop it gives on its own rises a
// block and a half and dies pressed against the face it meant to clear.
// A stuck walker flings itself high enough to stand on what it could
// not climb: the vault the reading promised it, paid for in one lunge.
constexpr float kDeadPounce = -0.45f;
constexpr double kPounceWindup = 1.0;    // this long stuck before the first fling
constexpr double kPounceAgain = 1.2;     // and this long between two of them
// Close enough under the crossing for the hop: any farther off, and
// the arc falls back before the lip of the tread is reached.
constexpr float kVaultReach = 1.5f;
// Half-second windows a leader may pace without reaching a lower floor of
// the walk before the pacing itself is read as stuck. The yo-yo moves -
// a half-second's worth in every window - so the moved measure never
// calls it; the walk's distance read at the feet does. Three
// seconds of going nowhere by the field's own count, and the hop and
// the fling the standstill gets are let loose again.
constexpr int kZombieYoyoWindows = 6;
// The stuck head's licence: the road is the road, and the spade is a
// rescue only - a wall that can be walked around is walked around for
// however long the detour runs, and a maze the living raise is
// honoured to the last of its turns, for the pack that faces one paces
// and hops and never draws the spade at all. A head stuck past its
// windup, and not resting on the spade's own cadence at a wall it is
// already opening, owes the
// licence anyway: the gate opens, and the crossing the spade's field
// names is opened in turn, wall or ceiling, top down at the dig's own
// pace.
constexpr double kStuckDigWindup = 2.0;
// The milling licence: a pack pinned far from the stairs shuffles a
// little every window of its watch, and a shuffler never stands still
// long enough for the stuck windows to catch it - the moved-window
// keeps it honest, the yo-yo its own. So the dig keeps a second clock
// that movement alone cannot reset: the leader holds a milestone of
// its score, and only a reading lower by kDigWatchGain winds the
// watch again. kDigWatchSeconds of shuffling without a net gain of
// ground, and the licence is owed all the same - the wall a pack
// mills at is never far from where it mills.
constexpr double kDigWatchSeconds = 8.0;
constexpr int kDigWatchGain = 3;
// The detour licence: a road the walk can hold is a road the walker
// walks - twenty counts of detour beat a hole in a wall of four, and
// the walls a maze turns against the wave were raised on purpose.
// But a town sealed to one gate prices its detours in hundreds, and
// the head packed at a walled gate reads a road it will never finish:
// the shuffle hides it from the stuck clock, the fluctuation of the
// shuffling pack winds the watch again, and the gate stays sealed for
// as long as the wave is polite about it. So the two fields are
// weighed head to head at the feet: a walk held kDigDetour above the
// crossing the spade prices from the same floor is a detour the
// honesty of the walk cannot pay for, and the stuck head owed the
// spade all along is granted it - the dig walk names the crossing,
// and the wall it names comes down where it says, be the detour a
// hundred counts or a maze turn the better answer. The condition of
// the weighing: the leg field must read at the feet, and the stuck
// clock must have caught the head besides, for the ratio alone is a
// coin the plain flips on every march under a town it cannot judge -
// the walker that walks prices no spade, whatever the fields say.
constexpr int kDigDetour = 50;
// The half second churn of a field recomputed makes brief readings
// flicker, and a licence that flips with the flicker is a stroke, a
// step away, a stroke again. The weighing of the two fields is held
// against time: only a ratio held this long is a detour at all, and
// the moment the reading breaks - the breach opens, the march prices
// fair again - the clock stands down and the road is the road once
// more.
constexpr double kDigDetourSeconds = 2.0;
// The flight a licensed stroke cuts into a wall: three strips into
// the face, each strip standing its room one step higher than the
// strip before it, the whole lane three wide. A wall one stroke
// cannot finish is climbed a flight at a time - a staircase the
// legs walk as the spade goes on.
constexpr int kDigFlightDepth = 3;
// The shoulder the lane keeps: a trench pressed to a wall serves
// its bodies one at a time and queues the wave behind them, and
// the pack that cannot pass its own stalled head fills the lane
// the way the dead filled the gallery. So the flight stroke clears
// this many columns past each edge of the lane, at the height of
// the rooms it cuts: whatever wall stands closer than three blocks
// to the walking line comes down with the stroke.
constexpr int kDigLaneMargin = 3;
// The work holds the worker: a face a stroke has touched within this
// window is a face the worker stays on. The licence gate and the
// advice are read anew every tick, on a field recomputed every half second -
// a reading that flips sends the leader off on the legs' own way the
// very moment it flips back, and a dig that begins every other minute
// is a dig that never ends: a stroke, a walk away, a return, a stroke,
// the mill again with a spade in it. So a recent stroke buys the gate:
// while the work feeds itself, the leader keeps it, and the moment
// the strokes stop - the crossing open, the face gone - the window
// passes and the walker walks whatever the fields say again.
constexpr double kDigStaySeconds = 2.0;
// A leader stalled this long - stuck past the windup, and not already
// swinging at a wall it is opening for the line - loses its line for
// a while: a follower owed prints it cannot walk reads the field for
// itself and walks its own way down, maze street or loop, whatever the
// walk prices cheapest, so one stuck head cannot stack the wave behind
// its standstill. It is the way down the field, never the air's own
// bearing, that the strayed walk - so a walk through a maze loop moves
// away from the core in steps and nearer in the only count that
// matters, the walk's own. The line knits itself again where the
// prints and the chase resume: only the head keeps the spade, one
// breach a crossing as it always was.
constexpr double kStuckHeadDisband = 6.0;
// The pack the terrain pins past everything it has been owed - the hop,
// the fling, the licence, the line come apart - has one mercy left: the
// head and its whole line are carried down the road they read, onto a
// floor the legs count and under the room a wave is born in. Slow to
// arm and slower to re-arm, that the road, more than the mercy, stays
// the way home.
constexpr double kStuckTeleport = 15.0;
constexpr double kTeleportAgain = 20.0;
constexpr int kTeleportAhead = 12;
// The beat the probe speaks on: a walker the map asked to hear about
// says its piece on this clock and no sooner, that the log the doctor
// reads stays a line, not a scream.
constexpr double kProbeAgain = 2.0;
// The beat the way in's vapour is laid afresh on: the reading re-read,
// the beds re-said, an obstacle answered within the beat - the trail
// follows the ground, and the ground is moved on while the walk is on.
constexpr double kRouteBlink = 0.8;
// The beat every path is said again whole, changed or not: the lines are
// a few bytes the dozen, so saying them all over costs nothing next to a
// client that finished loading mid-wave and otherwise stared at a map
// its ways in were drawn on somewhere else.
constexpr double kTrailResend = 5.0;
// The purse and the store's word: the purse stops at what the wire's u16
// holds, and the word goes out again at least this often, change or not.
constexpr int kZedcredCap = 65535;
constexpr double kStoreResend = 1.0;
// A colour a spawn point: one fixed colour held solid along its whole
// way in - the trail of it and its ping alike - so a wave of many
// fronts is read as many ways in, each named by its own colour; the
// living's own smoke never comes in any of them. Orange, rose, blue,
// yellow, red, green, cyan, purple, lime, teal, one a corner.
constexpr uint32_t kFrontColour[horde::Config::kSpawnSites] = {
    0xFF8000, 0xFF38B8, 0x3098FF, 0xFFE530, 0xFF2828,
    0x40FF40, 0x00F0E8, 0xB050FF, 0xC8FF40, 0x20D0A0};

// The sentry guns' three levels, a colour a level: a family of greens the
// client learns for its own works, the brightness counting from the top
// tier down. Red, yellow and blue stay held for the flamethrower, grenade
// and electric families to come.
constexpr int kTurretLevels = 3;
constexpr uint32_t kTurretColour[kTurretLevels] = {0x00BE00, 0x008C00, 0x005000};
// The blocks the server's guns are placed by: a nobody, whose colour the
// clients take from the last colour the nobody was said to wear, so the
// level's own colour goes out before the first block that wears it.
constexpr uint8_t kTurretBlockId = 255;

// The colour of an acid pool, and the nobody its blocks are painted by:
// the other free server id, its own word, that the sentry colours never
// wear.
constexpr uint32_t kAcidColour = 0x7F000000u | 0x5AFF3Cu;   // acid green
constexpr uint8_t kAcidBlockId = 254;
// The pool is a peril while it holds: the paint burns at whoever stands
// their ground inside it, a share of a grenade hurt a beat, until the
// melt takes the blocks out from under them - and the cells come down
// one a crumble apart once the melt clock runs out, the ground saying
// so a cell at a time rather than one lone collapse of the paint.
constexpr float kAcidBeat = 0.5f;
constexpr float kAcidCrumble = 0.12f;
// The acid's own beds of vapour, ids held off the top of the bed
// budget the way in splits: a landing claims a pair, one bed the
// burst and one the pool, and the pairs are handed out round the
// band, so a landing lays its vapour over a bed an older landing
// wore and no band of the way in ever wears a splash for its own.
constexpr uint8_t kAcidBeds = 10;
constexpr uint8_t kAcidBedFirst = 255 - kAcidBeds;
// The healer's vapour beside the acid's: beds of pale blue laid at the
// feet of the walking dead its reach holds, thinned a blink after the
// beat refreshes them. Their band sits under the acid's own ten, clear
// of the ids the route and the landings share.
constexpr float kHealBeat = 0.5f;
constexpr uint8_t kHealBeds = 30;
constexpr uint8_t kHealBedFirst = kAcidBedFirst - kHealBeds;
constexpr uint8_t kHealRed = 0xA8, kHealGreen = 0xC8, kHealBlue = 0xFF;

// The catch of the pack: a follower runs once its leader stands more than
// this far ahead. Every heel of the line walks at the same pace as the one
// it holds, so the ground never closes a gap on its own - whatever a hop, a
// fling or a wave's first streaming out of the pile put between two walkers
// stays between them, and the column rides strung out at whatever spacing
// history happened to leave it. The run is the physics' own sprint, a third
// again the walk: the leeway closes at that rate while the column keeps its
// pace, and inside the leeway the follower walks the trail as it always has.
// A run cannot climb - the sprint spends the step a walker otherwise takes
// in its stride - so it is kept for the floor its ahead stands on as well:
// at a stair, a bank, a sill, the pack crosses the way it always did.
constexpr float kPackCatch = 0.8f;

// The hunt and the charge, the measures of the brute minds: the run a
// hunter runs while the hunted is a long way off, and the distance that
// turns the charge back to a walk. The hop and the fling in between stay
// the common answer every walker already owes.
constexpr float kHuntSprint = 6.0f;
constexpr float kBreakerCharge = 24.0f;
// The span a shadow keeps: a healer with nobody to follow takes its
// place behind the walker nearest it inside this many blocks.
constexpr float kHealJoin = 24.0f;
// The stand of the Spitter: the acid works from its own ground, and the
// walker keeps this stand off the hunted, in and out of the field,
// while the slow arc does the closing - a ride the hunted watches come
// and steps aside from.
constexpr float kSpitHold = 30.0f;
// How much afoot a landing reads as a breath shut out: the arc went at
// its person and never arrived, so a wall stood on the way, and the
// stand is worth nothing until the walker has moved to a line the
// acid can ride again.
constexpr float kSpitOffShut = 3.0f;
// The bounds of the ride itself, in flight seconds: nothing asked
// quicker than a hop off the lip, and none longer than the ceiling
// of fuse a client flies - a bolt crosses three seconds of sky and
// no more, so a ride asked longer never comes, and the pace of the
// ride is what the tuning slows.
constexpr float kSpitMinFlight = 0.6f;
constexpr float kSpitMaxFlight = nade::kMaxFuse;

// A print stepped past at this width of its side is trodden too. The
// half-pace disc catches a walker that comes to its print - but a heel at
// a run carries its own turning: it can cross the trail's end skimming
// past the disc without entering it, and a print it has already overtaken,
// standing behind it now, is owed a step of doubling back - a zigzag in
// the open that spends the whole run's gain and more. A print the walker
// has passed inside this width of its plane is spent like one stood on.
// The footsteps keep their exactness where it matters: a wall is met
// before its print's plane is crossed, so the print on the doorway's far
// side stays owed until the door is truly walked through.
constexpr float kPrintShoulder = 1.0f;

// The reach a print is spent within - the width of the miss a walker may
// make and still have paid for it. A trail bends, and the one that takes
// a bend at a run carries its turn wide of the very print the bend stood
// on: within half a pace of it the leg never came, and outside the
// shoulder's plane the leg never crossed, so the print stood owed
// behind a walker already past it - a step of doubling back, then
// written into that walker's own prints for every heel behind it to
// walk over again, the one zigzag become the whole line's. So the
// half-pace disc was a stamp collector's: exact, and exacting. The
// print is spent within this reach instead, and the miss a bend made
// costs the walk nothing. The prints keep their exactness where it
// counts: the trail still falls every half a pace, and the doorway's
// print stands a pace past the wall's far face, so a door is walked
// through still, and not crossed at the wall.
constexpr float kPrintTouch = 0.7f;

// A print owed abreast of the walker, or behind it, is the print of a
// miss - a bend carried wide, a bank that threw the leg off the trail -
// and paying it in full costs the line the walk back and the walk again
// over the same ground, both printed for every heel behind to replay:
// one miss become the whole line's zigzag. So the print is aimed at
// only while it stands ahead of the walker by this much of the bearing
// to the one it follows; owed at less, the walker has strayed, and it
// is the field that leads it until the line takes it back.
constexpr float kPrintAside = 0.5f;

// The heel's own sight: a follower this close to the one it follows is
// not stuck - it is parked. The line's heel holds its place by stirring
// on the spot, a print owed it every half a pace, and the held heel is
// the shape the line itself has settled into. The window, reading that
// stirring as a standstill, hopped it on the spot and flung it through
// the backs of its own - the vault that clears a wall shoving aside a
// walker that was standing where it belonged - and the line zigged and
// zagged at the price of all the run had gained on it. So within this
// sight of the one ahead the window is shelved: the follower parks, and
// its ahead walks on past the sight the window takes it back - the first
// hop and then the vault, for a wall behind a heel still gives way.
constexpr float kHeelSight = 3.0f;

// The pin's own reach: the stuck clock holds its word while the
// walker stays inside this of the place it was pinned at, and
// unwinds only for one that truly walks out of it - the fling's
// throw and the walk back to the face it presses both stay inside
// it, and a walker on its way somewhere leaves it within a window
// or two of honest walking.
constexpr float kStuckRadius = 6.0f;

// The number of the next heel print: from one, so a zero marks an empty
// slot and never a print. The count outlives every walk the world keeps.
inline uint32_t heel_stamp() {
    static uint32_t n = 0;
    if (++n == 0) n = 1;
    return n;
}

// towerdefense.toml: its own few mercies - the whitespace of a line
// off both ends, and a word folded to lower case, so a file the host
// writes reads the same whatever hand it was written with.
inline std::string trimmed(std::string s) {
    const size_t a = s.find_first_not_of(" \t\r");
    if (a == std::string::npos) return {};
    const size_t b = s.find_last_not_of(" \t\r");
    return s.substr(a, b - a + 1);
}
inline std::string lowered(std::string s) {
    for (char& c : s)
        c = static_cast<char>(::tolower(static_cast<unsigned char>(c)));
    return s;
}

inline double now_sec() {
    static const auto t0 = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

inline bool finite3(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

inline bool near3(const Vec3& a, const Vec3& b, float d) {
    return std::fabs(a.x - b.x) < d && std::fabs(a.y - b.y) < d && std::fabs(a.z - b.z) < d;
}

// --- the guns: pyspades/weapon.py -------------------------------------------
//
// The magazine is modelled because the replies depend on it: a reload that
// finishes is announced to its owner with the new clip and reserve, and that
// packet is how the client learns the reload is over. The numbers live in
// WeaponTiers.h - one row a rung of the ladder the store sells, rung 0 the
// classic table - so the client that aims and reloads by the same table can
// never disagree with the server that pays the damage out of it.
constexpr int kClipTolerance = 10;

struct Gun {
    int type = 0;
    int tier = 0;   // the ladder's rung: 0 the stock gun, 1-3 the store's
    int ammo = 10, stock = 50;
    // Rounds fired, ever, for the aim scenarios' accuracy (see fired_by).
    int fired = 0;
    bool shoot = false, reloading = false;
    double shoot_time = 0, next_shot = 0, reload_at = 0;

    const training::tiers::GunSpec& spec() const {
        return training::tiers::kGuns[type][tier];
    }
    void reset() {
        shoot = false;
        reloading = false;
        ammo = spec().clip;
        stock = spec().stock;
    }
    void restock() { stock = spec().stock; }
    int get_ammo(double now, bool no_max = false) const {
        int a = ammo;
        if (shoot) a = ammo - std::max(0, static_cast<int>(std::ceil((now - shoot_time) / spec().delay)));
        return no_max ? a : std::max(0, a);
    }
    bool is_empty(double now) const { return get_ammo(now, true) < -kClipTolerance || !shoot; }
    void set_shoot(bool v, double now) {
        if (v == shoot) return;
        if (v) {
            if (ammo <= 0) return;
            if (reloading && !spec().slow) return;
            shoot_time = std::max(now, next_shot);
            reloading = false;
        } else {
            const int before = ammo;
            ammo = get_ammo(now, true);
            next_shot = shoot_time + spec().delay * (before - ammo);
            // No more than the magazine held: a trigger held on an empty one
            // fires nothing.
            fired += std::min(std::max(0, before), std::max(0, before - ammo));
        }
        shoot = v;
    }
    // Rounds fired by `now`, those of a trigger still held included.
    int fired_by(double now) const {
        if (!shoot) return fired;
        return fired + std::min(std::max(0, ammo), std::max(0, ammo - get_ammo(now, true)));
    }
    void reload(double now) {
        if (reloading) return;
        const int a = get_ammo(now);
        if (!stock || a >= spec().clip) return;
        if (spec().slow && shoot && a) return;
        set_shoot(false, now);
        reloading = true;
        ammo = a;
        reload_at = now + spec().reload_time;
    }
    // True when a reload step finished just now: the owner is told.
    bool update(double now) {
        if (!reloading || now < reload_at) return false;
        reloading = false;
        if (spec().slow) {
            ammo += 1;
            stock -= 1;
            reload(now);
        } else {
            const int left = std::max(0, stock - (spec().clip - ammo));
            ammo += stock - left;
            stock = left;
        }
        return true;
    }
};

// world_c.cpp cube_line: the block line every client draws, voxel for voxel.
inline std::vector<Cell> cube_line(int x1, int y1, int z1, int x2, int y2, int z2) {
    std::vector<Cell> out;
    Cell c{x1, y1, z1};
    const int ddx = x2 - x1, ddy = y2 - y1, ddz = z2 - z1;
    const int sx = ddx < 0 ? -1 : 1, sy = ddy < 0 ? -1 : 1, sz = ddz < 0 ? -1 : 1;
    const long kFar = 0x3fffffff / 512;
    long dx, dy, dz, dxi, dyi, dzi;
    auto la = [](long v) { return v < 0 ? -v : v; };
    if (la(ddx) >= la(ddy) && la(ddx) >= la(ddz)) {
        dxi = 1024; dx = 512;
        dyi = !ddy ? kFar : la(ddx * 1024L / ddy); dy = dyi / 2;
        dzi = !ddz ? kFar : la(ddx * 1024L / ddz); dz = dzi / 2;
    } else if (la(ddy) >= la(ddz)) {
        dyi = 1024; dy = 512;
        dxi = !ddx ? kFar : la(ddy * 1024L / ddx); dx = dxi / 2;
        dzi = !ddz ? kFar : la(ddy * 1024L / ddz); dz = dzi / 2;
    } else {
        dzi = 1024; dz = 512;
        dxi = !ddx ? kFar : la(ddz * 1024L / ddx); dx = dxi / 2;
        dyi = !ddy ? kFar : la(ddz * 1024L / ddy); dy = dyi / 2;
    }
    if (sx >= 0) dx = dxi - dx;
    if (sy >= 0) dy = dyi - dy;
    if (sz >= 0) dz = dzi - dz;
    for (;;) {
        out.push_back(c);
        if (out.size() >= 64) return out;
        if (c.x == x2 && c.y == y2 && c.z == z2) return out;
        if (dz <= dx && dz <= dy) {
            c.z += sz;
            if (c.z < 0 || c.z >= 64) return out;
            dz += dzi;
        } else if (dx < dy) {
            c.x += sx;
            if (c.x < 0 || c.x >= 512) return out;
            dx += dxi;
        } else {
            c.y += sy;
            if (c.y < 0 || c.y >= 512) return out;
            dy += dyi;
        }
    }
}

inline std::string sanitise_name(std::string s) {
    std::string out;
    for (char ch : s) {
        if (ch == '%' || ch == '#' || ch == '\r' || ch == '\n' || ch == 0) continue;
        out.push_back(ch);
    }
    if (out.size() > 15) out.resize(15);
    return out;
}


// ---------------------------------------------------------------------------

struct Player {
    ENetPeer* peer = nullptr;
    int id = -1;
    // Map transfer: the compressed map, how much is sent, and what was
    // broadcast meanwhile that this player must see after it.
    std::shared_ptr<const std::vector<uint8_t>> map_data;
    // The map revision this player needs at least: edits after it reach them
    // through `saved`, edits before it must be in the snapshot they are sent.
    uint64_t need_rev = 0;
    size_t map_off = 0;
    bool loading = false;
    std::vector<std::vector<uint8_t>> saved;

    bool named = false;
    std::string name;
    int team = -2;          // -2 not chosen yet, -1 spectator, 0 blue, 1 green
    int weapon = 0;
    int tool = kToolWeapon;
    uint32_t color = 0x707070;   // 0xRRGGBB
    int kills = 0;
    // The coin of the horde, the Zedcred, is kept by the Economy feature
    // (Economy.h), by player slot.
    // The store's own account is kept by the Shop feature (Shop.h), by
    // player slot.
    // One of the walking dead worth more than a grunt wears its own outfit
    // and pays its own bounty; a grunt wears 64 and pays the rate.
    uint8_t outfit = 64;         // the outfit the client dresses it with
    int bounty = 0;              // a special asks it; a grunt pays the rate

    bool alive = false;
    int hp = 0;
    // The dust of the hurts a tank stands: the share a volley pays in
    // rounds, come whole a whole at a time.
    double hide_dust = 0.0;
    int grenades = 3, blocks = 50;
    Gun gun;
    physics::Body body;
    physics::Input input;
    bool primary = false, secondary = false;
    Vec3 line_start{};
    bool line_started = false;
    double respawn_at = -1;
    double last_ping = -1e9;

    bool client_info = false;
    // A target the server owns and walks along this lane of the range itself
    // (no connection behind it); -1 for everybody else.
    int lane = -1;
    bool to_far = true;      // which end of the lane it is walking to
    bool ext_teamplay = false;
    bool ext_flashlight = false;   // claimed Flashlight (0x32)
    bool ext_outfit = false;      // claimed Player Outfit (0x35)
    bool ext_smoke = false;       // claimed Smoke (0x3F), version whatever
    bool ext_trail = false;       // claimed Smoke v2: the ways in as paths, not beds
    bool ext_turrets = false;     // claimed Smoke v3: the sentry guns, drawn over their blocks
    bool ext_piemenu = false;    // claimed Pie Menu (0x31): the wheel served whole
    // The walk and jump flags the zombies' clients were last told, and the
    // bite whose swing packet has yet to be closed. Real players tell the
    // clients these things themselves; the horde is told for them.
    uint8_t net_input = 0;
    bool swing_shown = false;
    double swing_until = 0.0;

    // Aim: a target of the scenario, which the server moves itself.
    bool aim_bot = false;
    int far_lane = -1;             // Long range's lane
    bool has_spawn_at = false;     // where it comes back: a ground voxel
    Vec3 spawn_at{};
    double appeared_at = 0;        // when it last spawned, for the time to kill
    double respawn_delay = 0;
    int strafe = 0;                // -1, 0 or 1: which way it is stepping
    double strafe_until = 0, next_jump = 0, recover_at = 0;
    float home_y = 0;
    // A person: when they were last restocked, and the shot their last hit
    // belonged to (a shotgun's pellets arrive together).
    double last_restock = -1e9;
    double last_hit_at = -1e9;
    // The boss's own shot clock: the eye's ray last paid the ball's
    // hide at this time, held to the gun's own cadence.
    double boss_hit_at = -1e9;
    // A person's last hurt: for kInvulnTime after it no further hurt
    // lands (the boss's crush and its splash cannot stack in a blink).
    double hurt_at = -1.0;
    bool head_this_shot = false;
    // Tutorial: the steps done (bits of training::Step) and the one pinged.
    int steps_done = 0;
    int pinged_step = -1;
    bool lamp = false;             // its flashlight is lit

    // Horde: one of the wave's walkers. Horde.h holds the brain, this holds
    // its legs and its teeth.
    bool zombie = false;
    double born_at = -1e9;       // when it rose, for the pile's settle window
    double next_bite = 0.0;      // a bite a second once it has one to bite
    // Which brute this walker stands as, one of SpecialKind, or -1 for a
    // plain grunt: the wave dressed it, the behaviour reads it.
    int brute = -1;
    // The leapers are two minds under one skin: most walk with the
    // pack like any grunt, a rare few hunt the living on their own -
    // which one it is, the spawner draws at the turn of the roll.
    bool hunts = false;
    // The hunter's leap: the leg it stands on - none, the flight out to
    // the perch, the coil upon it, the flight of the pounce itself -
    // and, for a flight, the place it lands, the seconds it owes, and
    // the earliest the chase may ask for its perch again.
    int leap_stage = 0;
    double leap_until = -1.0;
    double leap_due = 1.0;
    double leap_ready = 0.0;
    Vec3 leap_to{0.0f, 0.0f, 0.0f};
    // The boomer's wick: when it burns out - -1 keeps it unlit - the
    // beat it last blinked on, and the shade it wears this blink.
    double bomb_at = -1.0;
    double bomb_beat_at = 0.0;
    bool bomb_red = false;
    // A brute stood by the word of a person, not by the wave: it walks
    // and bites all the same, yet the wave keeps its ledger without it.
    bool off_ledger = false;
    // The Spitter clock: when its next breath of acid may leave it.
    double next_spit = 0.0;
    // The last breath gone afoot: how much its landing fell from the
    // aim the arc was owed. Zero says nothing yet - a clean line, the
    // stand holds - and past kSpitOffShut says the wall on the way,
    // which hands the stand back to the road until another line rides.
    float spit_off = 0.0f;
    // The breath told before it flies: the green plume at the head was
    // lit for the spit about to leave, and one window lights it once.
    bool spit_warned = false;
    Vec3 walk_ref{};             // where it last stood, to catch a stuck one
    double walk_ref_at = 0.0;
    double free_slot_at = 0.0;   // dead: when its slot goes back to the wave
    // Its pack: the zombie it follows in single file, or -1 when it reads
    // the field itself - the pack's leader, or the last of a broken line.
    int ahead_id = -1;
    // When it stopped making progress: a stuck one jumps for a way out;
    // the spade comes out only where the dig walk says it pays.
    double stuck_at = -1.0;
    // The place the stuck clock was armed at: the pin itself, that the
    // clock holds its word against the bounce of its own rescue - the
    // fling throws the pinned clear of the face it presses and it
    // walks back, and movement alone is no answer to a pin (see
    // kStuckRadius and the unstick below).
    Vec3 stuck_ref{};
    // The walk's distance read at its feet, kept window by window: the
    // moving-stuck's tell. The score is the legs' read where the legs
    // lead, and the spade walk's own where they fall silent and the
    // spade is the one leading. A leader that has not reached a lower
    // reading for kZombieYoyoWindows is pacing - the yo-yo, and the
    // same when neither walk reads anything underfoot - and is owed the
    // standstill's way out. Followers keep no score: a heel that holds
    // its place in the line stirs on the spot by design.
    int foot_dist = -1;
    int stall_windows = 0;
    // The dig watch: the absolute clock the licence reads as its
    // second opinion. stuck_at is stillness, and a milling pack is
    // never still; the watch measures ground instead - dig_watch_dist
    // is the last milestone of a score, and only a reading kDigWatchGain
    // lower than the milestone winds dig_watch_at again. A leader whose
    // watch runs out has milled a whole kDigWatchSeconds without gaining
    // a step of ground, however busy its feet were, and the spade is
    // owed. A leader off every walk - pacing where neither field
    // reads - holds no milestone, and the watch stands down: nowhere
    // to dig, no licence owed for pacing alone.
    double dig_watch_at = -1.0;
    int dig_watch_dist = 0;
    // The detour clock, leader only: the walk and the spade weighed
    // at the feet. A walk held kDigDetour above the crossing the
    // spade reads from the same floor, held for kDigDetourSeconds at
    // a stretch, is a detour the stuck head at the wall owes its
    // spade. The clock runs only while the ratio holds: a march that
    // prices fair, a leg field gone silent, a leader off the walk or
    // a pack of followers stands the clock down, and the road is
    // the road again.
    double detour_at = -1.0;
    // When it last flung itself at the step it could not climb.
    double pounce_at = -1e9;
    // When it last spoke its probe line: the debug a map asks for
    // keeps its peace until this clock comes round again.
    double probe_at = -1e9;
    // When its hunt last spoke its probe line: the chasers carry
    // their own clock, for their beat shares no slot with the
    // breath probe of the spit.
    double hunt_probe_at = -1e9;
    // When its line last rode the last resort down the road: the mercy
    // re-arms slower than anything else the stuck are owed, that the
    // road, more than the carrying, stays the way home.
    double teleport_at = -1e9;
    // When its spade last took a block off what it faces: the pace of the
    // dig, one voxel a dig_seconds, and the tell that tells the unstick
    // its windows apart - a digger stands by design, and the hop and the
    // fling would only spoil its work.
    double spade_at = -1e9;
    // The spawn point it walked in on: the corner its pack belongs to, so
    // a front's trail says itself from its own pack's head, in its own
    // colour. A person's is nobody's.
    int spawn_corner = -1;
    // Its heel prints: the places its feet were set, half a pace apart,
    // kept in a ring in the order they were walked - the pack's memory
    // of the way it holds. The line does not follow the body in front;
    // it follows the ground that body has walked over, so the file
    // crosses a threshold where its leader crossed it and turns where
    // its leader turned, and never takes the open air's straight line
    // across a bend no leg ever made. No print is set aloft: a fling
    // crosses ground no following foot may tread.
    static constexpr int kHeelN = 64;   // paces of prints, in a ring
    float heel_x[kHeelN] = {};
    float heel_y[kHeelN] = {};
    uint32_t heel_seq[kHeelN] = {};    // the print's number, 0 = an empty slot
    int heel_head = 0;                  // where the next print is set
    float heel_ref_x = 0.0f, heel_ref_y = 0.0f;   // the last print's place

    bool spectator() const { return team == -1; }
    bool playing() const { return named && (team == 0 || team == 1); }
};

// The tuning of the sentry guns, as the towerdefense.toml of the host
// says it: the sight of a gun, how often it looks around, the distance
// off the eye the ground may be to found a gun on, and for each level
// the damage a shot does and the seconds between shots; the defaults
// are those of the machine gun family.
// The sentry family walks the classes of the real guns: the light SMG
// that bodies the base gun, its raising to the MG, and at last the
// spinning Minigun - a level buys weight of round or rate of fire,
// never both at once, and no level outclasses a whole park of
// guns standing below it.
// The tower defense's difficulty, set by /difficulty for one match.
enum class Difficulty { Normal, Easy, Hard };
constexpr float kEasyTurretDamage = 1.4F;  // easy: sentries hit 40% harder
constexpr float kEasyWavePay = 2.0F;       // easy: the wave pays double
constexpr float kHardTurretDamage = 0.8F;  // hard: sentries hit 20% softer
constexpr float kHardWavePay = 0.5F;       // hard: the wave pays half
// A person just hurt takes no more hurt for this long.
constexpr double kInvulnTime = 0.75;

struct TurretTuning {
    float range = 48.0f;
    double scan = 0.25;
    float place_range = 8.0f;
    int damage[kTurretLevels] = {4, 7, 7};
    double interval[kTurretLevels] = {0.17, 0.17, 0.066};
};

// The coin of the horde, the Zedcred: a kill pays it, a wave cleared adds
// a bonus on top, and a sentry is bought and raised with it. A new gun
// climbs a flat step by each pillar standing already - the park stays
// buyable as long as the game runs - and a raising is a fixed price the
// park never touches. towerdefense.toml says all of it again, by the same word
// as the tables above.
using EconomyTuning = ::host::feature::EconomyTuning;
static_assert(kTurretLevels - 1 == 2, "EconomyTuning::upgrade holds a price per raising");
static_assert(kZedcredCap == ::host::feature::Economy::kCap, "the purse's cap is the wire's");

// The brutes of the horde, six specials, each its own face and its own
// toll. A special with a chance set rolls its percentile once a wave for
// a place - the chance itself climbing a notch a wave - and the rolls
// grow by the wave the tuning says. One with no chance stands by count:
// one wave each every_wave, and every wave from the wave its growth
// starts, when one more stands each so many waves, held at a cap. The
// tank keeps a share of each hurt standing; the healer holds the tank's
// waves until the wave the tuning names and walks beside it from there.
// towerdefense.toml says all of it again, by the same word as the table
// here.
enum SpecialKind { kSpitter = 0, kTank, kHealer, kLeaper, kBreaker, kBoomer,
                   kSpecialCount };
struct SpecialTuning {
    const char* name = "";
    int outfit = 64;         // the number the client dresses it with
    int bounty = 0;          // the Zedcreds its kill pays over the grunt rate
    int first_wave = 0;      // the first wave it may stand in
    int chance = 0;          // percent by the wave, when it has a chance
    int chance_grow = 0;     // the chance climbs this much a wave
    int rolls_wave = 0;      // two chances a wave from this wave on
    int rolls_every = 0;     // and one chance more each so many waves
    int every_wave = 0;      // 0: every wave; n: one wave each n
    int grow_wave = 0;       // every wave from here, the count climbing
    int grow_every = 0;      // one more standing each so many waves
    int grows_to = 0;        // the growth holds at this count
    int keeps = 100;         // the share of a hurt it stands, its hide
};

// The breath of the Spitter, as towerdefense.toml says it: how often a
// spit may leave it, the span it picks its person from and the floor
// inside it no arc owes its rider, the lag its aim is read through -
// where a body stood, not where it stands - the pace the arc rides at
// (the slower the ride, the higher the climb its landing owes), the
// share of a grenade hurt its acid does to people, how long the ground
// it lands on is held before it melts, and the reach of the pool
// painted where it lands.
struct SpitterTuning {
    double every = 2.5;    // seconds between its spits
    int range = 30;        // blocks it picks its person from
    int min_range = 3;     // under this the teeth answer, not the pool
    double lag = 0.5;      // seconds back its aim is read at
    double speed = 10.0;   // blocks a second the arc rides at
    double to_people = 0.15;   // of a grenade hurt on people
    double melt = 5.0;     // seconds the paint holds before the melt
    int pool = 1;          // blocks around the landing the pool holds
};

// One placed gun: a pillar of two real blocks the server aims and fires.
// The blocks are the game's own map - walked on, shot at, torn down like
// any wall - and the entity is only the server's own play upon them: what
// it has found to shoot, when it looks next, and the aim as the wire
// quantizes it for the clients that draw the works over the blocks.
struct Turret {
    uint8_t id = 0;              // the wire's own name for it, 1..255
    int level = 1;               // 1..3: an index of the tuning tables
    int x = 0, y = 0;            // the pillar's own column
    int z = 0;                   // the pillar's LOWER block; the upper is z - 1
    int owner = -1;               // the builder, whose the kills are
    int aim_id = -1;              // the walker it is on, when it is on one
    bool locked = false;
    bool boss_aim = false;        // the aim is on a boss, not a walker
    uint8_t yaw_pack = 0, pitch_pack = 0;   // the aim, quantized for the wire
    double next_scan = 0.0, next_fire = 0.0;
    // What its buyer sank into it, base and raisings alike: the word that
    // takes it back down returns part of this to the builder.
    int spent = 0;
};

struct Grenade {
    int owner;
    int team;
    Vec3 pos;
    double explode_at;
    bool acid = false;   // the breath of a Spitter: a pool, not a crater
    bool rocket = false;   // the RPG's round: a burst 1.5x the grenade's
    bool boss = false;   // the ball's own bolt: acid, and the ball owes it
    bool head = false;   // the fury's own throw: a boomer's head, a burst
                         // a quarter of a grenade's, on the people alone
};

// One price the store's host changed from the default, by the item's
// index in StoreCatalog::kItems.
struct StorePrice {
    int index = -1;
    int price = 0;
};

namespace feature {
class ObjectiveZone;
class Turrets;
class Shop;
class Waves;
class Zombies;
class Bosses;
}

// What the server shares with its features: the state more than one of
// them reads, and the services they call, which the server (Server::Impl)
// provides. A feature holds a World& and reaches the server only here.
struct World : feature::Host {
    // The mode's features (Feature.h): set up by Server::start for the
    // mode, empty for the modes that use none. The pointers below point
    // into it, null when the mode lacks that feature.
    feature::FeatureSet features;
    feature::Economy* econ = nullptr;
    feature::ScoreBook* scores = nullptr;
    feature::ObjectiveZone* zone = nullptr;
    feature::Turrets* sentries = nullptr;
    feature::Shop* shop = nullptr;
    feature::Waves* waves = nullptr;
    feature::Zombies* zombies = nullptr;
    feature::Bosses* bosses = nullptr;

    HostConfig cfg;
    std::vector<Grenade> grenades;
    int bot_count = 0;
    // The map asking for the pinned walkers to say their piece in the
    // log, one ladder a walker a probe beat: the settings of the map
    // carry the switch, for the stuck a map cannot see stays stuck
    // until the one reading it learns why.
    int map_probe = 0;

    VoxelMap map;
    SolidMap phys_map;
    std::array<std::unique_ptr<Player>, kSlots> players{};
    double world_time = 0;      // the physics clock: advanced in fixed ticks
    std::mt19937 rng{std::random_device{}()};
    // The horde's brain, and what its host remembers between its ticks.
    horde::Config horde_cfg;
    std::unique_ptr<horde::Horde> horde;
    // The cell the map's own settings .txt named, or -1 when it did not:
    // a map that knows where its towns stand overrides the cell the
    // settings would have it at - and the layer it may name besides is
    // the one the core's foot block stands in at that place, above the
    // bedrock of the room its town hides in, named so the core can stand
    // inside and not on the hill above it.
    int map_core_x = -1, map_core_y = -1, map_core_z = -1;

    // The person the hunters all walk to, the one the hunt field floods
    // from - named afresh by the hunting horde each tick it ticks.
    Player* hunt_focus_ = nullptr;
    // The rounds the boomers own (Waves::boomer_wave), and the boomer's own
    // short chase: inside this many blocks of a living person, the pack's
    // road to the core ends and the person's own ground begins - the burst
    // is a tooth of contact, and the chase is the road that runs it home.
    int boomer_wave_first = 6;
    int boomer_wave_every = 5;
    int boomer_wave_scale = 60;
    double boomer_chase = 30.0;
    // The match's difficulty (/difficulty): scales the sentries' damage and
    // the wave's pay. Per match, never saved.
    Difficulty difficulty = Difficulty::Normal;
    float difficulty_turret_scale() const {
        return difficulty == Difficulty::Easy   ? kEasyTurretDamage
               : difficulty == Difficulty::Hard ? kHardTurretDamage
                                                : 1.0F;
    }
    float difficulty_wave_pay() const {
        return difficulty == Difficulty::Easy   ? kEasyWavePay
               : difficulty == Difficulty::Hard ? kHardWavePay
                                                : 1.0F;
    }
    // The six brutes, as the table above reads them; the waves draw the
    // specials of a common wave from it. The boomer owns no place in
    // that plan - it walks only the rounds the tuning gives it whole.
    // The tank wears the plain Zombie set as a placeholder, until its
    // own model stands.
    SpecialTuning specials[kSpecialCount] = {
        {"Spitter", 65, 5, 3, 0, 0, 0, 0, 0, 4, 1, 0, 100},
        {"Tank", 69, 10, 3, 0, 0, 0, 0, 0, 3, 1, 0, 20},
        {"Healer", 67, 8, 10, 0, 0, 0, 0, 0, 10, 3, 0, 100},
        {"Leaper", 66, 6, 7, 40, 4, 10, 3, 0, 0, 0, 0, 100},
        {"Breaker", 68, 7, 8, 60, 0, 0, 0, 0, 0, 0, 0, 100},
        {"Boomer", 70, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    };

    static void write_color(ByteWriter& bw, uint32_t rgb) {
        bw.write_u8(static_cast<uint8_t>(rgb));
        bw.write_u8(static_cast<uint8_t>(rgb >> 8));
        bw.write_u8(static_cast<uint8_t>(rgb >> 16));
    }

    int purse(const Player& p) const { return econ ? econ->balance(p.id) : 0; }
    // Zedcreds earned or granted: the purse stops at the cap, so no sum of
    // bounties, bonuses and /dosh can grow it past what the wire holds.
    void earn_zc(Player& p, long amount) {
        if (econ) econ->earn(p.id, amount);
    }

    // The nearest land column to (x, y): the one asked for when its bedrock
    // layer is solid, and the first land found scanning rings out otherwise
    // - a core or a spawn offshore would stand in the water.
    void nearest_land(int& x, int& y) const {
        const auto land = [this](int cx, int cy) { return map.solid(cx, cy, 62); };
        const int cx = std::min(std::max(x, 2), 509), cy = std::min(std::max(y, 2), 509);
        x = cx;
        y = cy;
        if (land(cx, cy)) return;
        for (int r = 1; r <= 509; ++r) {
            for (int dx = -r; dx <= r; ++dx) {
                const int px = cx + dx;
                if (px < 0 || px > 511 || cx != px && false) continue;
                if (cy - r >= 0 && land(px, cy - r)) { x = px; y = cy - r; return; }
                if (cy + r <= 511 && land(px, cy + r)) { x = px; y = cy + r; return; }
            }
            for (int dy = -r + 1; dy <= r - 1; ++dy) {
                const int py = cy + dy;
                if (py < 0 || py > 511) continue;
                if (cx - r >= 0 && land(cx - r, py)) { x = cx - r; y = py; return; }
                if (cx + r <= 511 && land(cx + r, py)) { x = cx + r; y = py; return; }
            }
        }
    }

    // The core's cells, asked of the ObjectiveZone; false without one.
    // Defined in ObjectiveZone.cpp.
    bool core_column_cell(int x, int y, int z) const;
    bool core_zone_cell(int x, int y, int z) const;

    // What the store decides, asked of the Shop; the stock numbers without
    // one. Defined in Shop.cpp.
    int gun_tier(const Player& p, int gun) const;
    int gun_damage_bonus(const Player& p, int gun) const;
    int speed_bonus_pct(const Player& p) const;
    bool weapon_open(const Player& p, int gun) const;
    int store_level(const Player& p, int index) const;
    int grenade_allowance(const Player& p) const;

    // --- services the server provides -----------------------------------
    virtual void log(const char* fmt, ...) = 0;
    virtual void send(Player& p, const ByteWriter& bw, bool reliable = true) = 0;
    virtual void broadcast(const ByteWriter& bw, bool save, int sender = -1, int team = -2,
                           bool reliable = true) = 0;
    virtual void system_chat(const std::string& text, int to = -1) = 0;
    // A body's health set: the hurt, the kill and its credit, as a hit does.
    virtual void set_hp(Player& p, int value, Player* by, int kill_type,
                        const Vec3* source) = 0;
    // A player's class changed: the gun, and the rung of its ladder.
    virtual void set_weapon(Player& p, int weapon) = 0;
    // The gun's own two counts, told to its owner alone.
    virtual void send_gun_state(Player& p) = 0;
    // Cells of the map changed: the physics and the horde's field follow.
    virtual void touched(const std::vector<Cell>& cells, bool solid) = 0;
    // A walker of the wave raised at a spawn tread (a special when named; a
    // brute stood off the wave pays no toll of it), and the dead walkers'
    // slots given back.
    // Defined in Zombies.cpp: nothing without the feature.
    void add_zombie(const horde::SpawnAt& at, int special = -1, bool off_ledger = false);
    void free_dead_zombies();
    // A body raised in its place (its first spawn or a respawn).
    virtual void spawn(Player& p) = 0;
    // A body hurt by a hit of a kind of its own.
    virtual void hit(Player& victim, int amount, Player* by, int kill_type) = 0;
    // A bed of vapour said to the clients that claimed the smoke.
    virtual void vapour(const uint8_t id, const proto::SmokeStyle style, const Vec3& at,
                        const uint8_t radius, const uint8_t red, const uint8_t green,
                        const uint8_t blue, const uint8_t opacity, const uint16_t stay,
                        const uint8_t fade) = 0;
    // A body's outline marked for the clients that claimed the marks.
    virtual void send_mark(const Player& target, uint32_t rgb = 0x20FF60,
                           uint8_t flags = 0) = 0;
    float uniform(float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); }
    // A body killed outright.
    virtual void kill(Player& p, Player* by, int kill_type) = 0;
    // Whether the map is a file's or the built course (the core column is
    // built again on a file's after a wave is cleared).
    virtual bool custom_map() const = 0;
    // A block placed by the server's own nobody, its colour said first.
    virtual void turret_colour_said(uint32_t rgb) = 0;
    virtual void turret_block_built(int x, int y, int z) = 0;
};

}  // namespace host
