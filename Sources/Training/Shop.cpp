#include "Shop.h"

#include "ObjectiveZone.h"
#include "Turrets.h"

namespace host {

// The rules the rest of the server reads of the store, asked of the Shop:
// the stock numbers when the mode has none.
int World::gun_tier(const Player& p, int gun) const {
    return shop ? shop->gun_tier(p, gun) : 0;
}
int World::gun_damage_bonus(const Player& p, int gun) const {
    return shop ? shop->gun_damage_bonus(p, gun) : 0;
}
int World::speed_bonus_pct(const Player& p) const {
    return shop ? shop->speed_bonus_pct(p) : 0;
}
bool World::weapon_open(const Player& p, int gun) const {
    return shop ? shop->weapon_open(p, gun) : true;
}
int World::store_level(const Player& p, int index) const {
    return shop ? shop->store_level(p, index) : 0;
}
int World::grenade_allowance(const Player& p) const {
    return shop ? shop->grenade_allowance(p) : 3;
}

namespace feature {

void Shop::on_join(Host&, int player) {
    if (player >= 0 && player < kSlots) account[static_cast<size_t>(player)] = Account{};
}

bool Shop::on_chat(Host&, int player, const std::string& text) {
    if (text.rfind("/buy", 0) != 0 && text.rfind("/store", 0) != 0) return false;
    store_command(*w.players[static_cast<size_t>(player)], text);
    return true;
}

// The ladder's first rungs are free to every defender: a dress
// that costs nothing is owned by all, granted here rather than
// merely priced at zero so a player who never opens the store
// still wears one. The class's stats climb with the rung.
void Shop::on_spawn(Host&, int player) {
    Player& p = *w.players[static_cast<size_t>(player)];
    if (!p.playing() || p.zombie) return;
    // The classes are the mode's own: every defender may stand
    // in any of them, the change costing only the respawn into
    // it. The unlock cards stay on the wire, their verdict
    // refusing what is already open.
    Account& a = of(p);
    a.weapon_open[0] = a.weapon_open[1] = a.weapon_open[2] = true;
    bool granted = false;
    for (size_t i = 0; i < store::kItemCount; ++i) {
        const store::Item& it = store::kItems[i];
        if (it.effect != store::kEffectWeaponSkin ||
            it.tier != 1)
            continue;
        if (store_price(static_cast<int>(i)) != 0) continue;
        if (a.level[i] >= 1) continue;
        a.level[i] = 1;
        granted = true;
    }
    if (granted) store_state_send();
}

// The war's own pouch: three grenades a wave, five once the rocket
// launcher is bought, for its rounds come out of the same pouch. The
// range keeps the three it always handed out.
int Shop::grenade_allowance(const Player& p) const {
    const int rpg = store::find_item("rpg");
    return rpg >= 0 && of(p).level[static_cast<size_t>(rpg)] >= 1 ? 5 : 3;
}

// The store's own words for its prices, said a card a line in
// store_items.txt beside the server: "sku | name | description |
// price", the same file the pak ships to the client, so what the
// shelf says and what the purse pays are the one words the host
// wrote. The TOML's own word for a card still wins when it wrote
// one, and a card the file does not name keeps its default.
void Shop::load_store_items_txt(const std::string& text) {
    if (text.empty()) {
        w.log("no Store/items.txt found: the cards stand "
              "on their own prices");
        return;
    }
    auto trimmed = [](const std::string& s) {
        size_t a = 0, b = s.size();
        while (a < b && std::isspace(static_cast<unsigned char>(s[a])))
            ++a;
        while (b > a &&
               std::isspace(static_cast<unsigned char>(s[b - 1])))
            --b;
        return s.substr(a, b - a);
    };
    int said = 0;
    size_t at = 0;
    while (at <= text.size()) {
        const size_t end = text.find('\n', at);
        const std::string line =
            text.substr(at, end == std::string::npos
                               ? std::string::npos
                               : end - at);
        at = end == std::string::npos ? text.size() + 1 : end + 1;
        const std::string cut = trimmed(line);
        if (cut.empty() || cut[0] == '#') continue;
        // The fourth field is the price; a line without one says
        // no price and only dresses the card's words.
        std::vector<std::string> fields;
        size_t f = 0;
        while (fields.size() < 4) {
            const size_t bar = cut.find('|', f);
            if (bar == std::string::npos || fields.size() == 3) {
                fields.push_back(trimmed(cut.substr(f)));
                break;
            }
            fields.push_back(trimmed(cut.substr(f, bar - f)));
            f = bar + 1;
        }
        if (fields.size() < 4) continue;
        const int index = store::find_item(fields[0].c_str());
        if (index < 0) continue;
        const char* from = fields[3].c_str();
        char* to = nullptr;
        const long price = std::strtol(from, &to, 10);
        if (to == from || price < 0) continue;
        bool said_here = false;
        for (const StorePrice& pr : store_prices)
            if (pr.index == index) said_here = true;
        if (said_here) continue;
        StorePrice pr;
        pr.index = index;
        pr.price = static_cast<int>(price);
        store_prices.push_back(pr);
        ++said;
    }
    w.log("store_items.txt: prices said for %d of %d cards", said,
        static_cast<int>(store::kItemCount));
}

// The store's own word, the smoke's sixth: one player's purse, the wave
// and core the world stands at, and what they have bought. Sent to
// EACH player on their own - a purse differs between two hands - and
// only on change, with a full word every second besides, so a
// client that finishes loading mid game is owed it too. Every number
// is clamped to its wire field, never wrapped.
void Shop::store_state_send() {
    auto clamp_to = [](long v, long hi) {
        return (std::max)(0L, (std::min)(v, hi));
    };
    // The states are built into a member kept from call to call (the
    // one sent last swaps in below), so a steady world allocates nothing.
    std::vector<proto::StoreState>& states = store_now;
    states.resize(w.players.size());
    for (size_t i = 0; i < w.players.size(); ++i) {
        states[i] = proto::StoreState{};
        // The slots are taken as they are filled, and this runs for every
        // one: an empty one has no purse to say.
        if (!w.players[i]) continue;
        Player& o = *w.players[i];
        proto::StoreState& s = states[i];
        s.zedcred = static_cast<uint16_t>(clamp_to(w.purse(o), 65535));
        s.wave = static_cast<uint8_t>(
            clamp_to(w.horde ? w.horde->wave() : 0, 255));
        s.phase = static_cast<uint8_t>(clamp_to(
            w.horde ? static_cast<int>(w.horde->phase()) : 0, 255));
        s.core_hp = static_cast<uint16_t>(
            clamp_to(w.horde ? w.horde->core_hp() : 0, 65535));
        s.core_max_hp = static_cast<uint16_t>(
            clamp_to(w.horde ? w.horde->config().core_hp : 0, 65535));
        s.weapon = static_cast<uint8_t>(o.weapon);
        s.grenades = static_cast<uint8_t>(o.grenades);
        s.blocks = static_cast<uint8_t>(o.blocks);
        size_t n = 0;
        for (size_t k = 0; k < store::kItemCount && n < 64; ++k)
            if (of(o).level[k]) {
                s.owned[n].index = static_cast<uint8_t>(k);
                s.owned[n].level = of(o).level[k];
                ++n;
            }
        s.owned_count = static_cast<uint8_t>(n);
        // The purse's own truth, one pair a card: the TOML's word,
        // the txt's, or the catalogue's - what the wire says is
        // what the buy charges, and the shelf reads the same
        // number the host wrote.
        size_t q = 0;
        for (size_t k = 0; k < store::kItemCount && q < 64; ++k) {
            const int ask = store_price(static_cast<int>(k));
            s.priced[q].index = static_cast<uint8_t>(k);
            s.priced[q].price = static_cast<uint16_t>(
                ask > 65535 ? 65535 : ask);
            ++q;
        }
        s.price_count = static_cast<uint8_t>(q);
        // The core's own cell: the sphere the server holds off
        // every hand is drawn from these four, and the client
        // holds its own predictions to them.
        s.core_x = static_cast<uint16_t>(w.horde_cfg.core_x);
        s.core_y = static_cast<uint16_t>(w.horde_cfg.core_y);
        s.core_top_z = static_cast<uint8_t>(w.zone->core_top_z);
        s.core_ground_z = static_cast<uint8_t>(w.zone->core_ground_z);
    }
    const bool again = w.world_time >= store_resend_next;
    if (again) store_resend_next = w.world_time + kStoreResend;
    for (size_t i = 0; i < w.players.size(); ++i) {
        if (!w.players[i]) continue;
        Player& o = *w.players[i];
        if (!o.peer || o.loading || !o.ext_turrets || !o.playing())
            continue;
        const proto::StoreState& s = states[i];
        if (!again && store_sent_any && i < store_sent.size() &&
            s == store_sent[i]) continue;
        ByteWriter bw;
        proto::write_store(bw, s);
        if (o.loading)
            o.saved.push_back(bw.data);
        else
            w.send(o, bw);
    }
    store_sent.swap(store_now);
    store_sent_any = true;
}

// The store's own word: /buy <sku> buys one card, /store lists what it
// carries. The server is the only place a Zedcred is counted, so a
// client's window is a view: what it asks for is asked here, and
// answered here with the purse's own answer.
void Shop::store_command(Player& p, const std::string& text) {
    if (!p.alive || !p.playing()) {
        w.system_chat("Spawn in before you buy.", p.id);
        return;
    }
    const std::string rest =
        trimmed(lowered(text).substr(text.size() < 5 ? text.size() : 5));
    if (rest.empty() || rest == "help") {
        store_category_words(p);
        return;
    }
    const int index = store::find_item(rest.c_str());
    if (index < 0) {
        w.system_chat("No such thing: /buy " + rest, p.id);
        return;
    }
    const store::Item& item = store::kItems[static_cast<size_t>(index)];
    // Already bought to its cap? An unbought card at the cap is a
    // consumable, which may always be bought another of.
    const int have = of(p).level[static_cast<size_t>(index)];
    if (item.max_level != 255 && have >= static_cast<int>(item.max_level)) {
        w.system_chat("Already bought: " + std::string(item.label), p.id);
        return;
    }
    if (item.prereq != store::kNone &&
        of(p).level[item.prereq] < 1) {
        w.system_chat("It needs " +
                        std::string(store::kItems[item.prereq].label) +
                        " first.", p.id);
        return;
    }
    const int price = store_price(static_cast<int>(index));
    if (w.purse(p) < price) {
        w.system_chat("Not enough Zedcreds: " + std::to_string(price) +
                        " asked, " + std::to_string(w.purse(p)) + " in hand.",
                    p.id);
        return;
    }
    // The card is owned the moment the verdict speaks, so the
    // effects read the new rung there: a dress re-reads its gun's
    // ladder with the rung on it, and the gun in hand climbs at
    // once instead of at its next spawn. A card that cannot be
    // carried out is refused, the ownership is taken back, and the
    // purse pays nothing.
    const int rung_before = p.gun.tier;
    ++of(p).level[static_cast<size_t>(index)];
    if (!store_apply(p, index)) {
        --of(p).level[static_cast<size_t>(index)];
        return;
    }
    w.econ->spend(p.id, price);
    // A dress that moved the held gun's rung hands it over loaded:
    // the new magazine is filled and told at once, without a reload
    // asked. The ammo card fills too; until now its fill went
    // unannounced, the owner counting the old rounds until a reload.
    const bool rung_moved = p.gun.tier != rung_before;
    if (rung_moved) p.gun.reset();
    if (rung_moved || item.effect == store::kEffectAmmo)
        w.send_gun_state(p);
    w.system_chat(std::string(item.label) + " bought for " +
                    std::to_string(price) + " Zedcreds; " +
                    std::to_string(w.purse(p)) + " in hand.", p.id);
    store_state_send();
}

// The words for what stands in the store, said to one player: the
// three sections, and what each offers.
void Shop::store_category_words(Player& p) {
    std::string text = "The store's shelves: ";
    for (int cat = 0; cat < store::kCategoryCount; ++cat) {
        if (cat) text += ", ";
        text += std::string(store::category_name(
                                static_cast<uint8_t>(cat))) + " (";
        bool first = true;
        for (size_t i = 0; i < store::kItemCount; ++i)
            if (store::kItems[i].category == cat) {
                if (!first) text += " ";
                first = false;
                text += store::kItems[i].sku;
            }
        text += ")";
    }
    text += ". Say /buy <name> for one; a class wears the best "
            "dress owned.";
    w.system_chat(text, p.id);
}

// The rung of its ladder a class fights at: the best dress tier
// owned for the gun, never below the ladder's floor of one - the
// first rung is the class's own starting shape, free to everyone.
// Zero outside Tower Defense, where the range's guns stay stock.
// The spade is gun 3: its own ladder is read the same way.
int Shop::gun_tier(const Player& p, int gun) const {
    if (gun < 0 || gun > 3) return 0;
    int best = 1;
    for (size_t i = 0; i < store::kItemCount; ++i) {
        const store::Item& it = store::kItems[i];
        if (it.effect != store::kEffectWeaponSkin || it.dress == nullptr)
            continue;
        if (static_cast<int>(it.arg) != gun) continue;
        if (of(p).level[i] < 1 || it.tier <= best) continue;
        best = it.tier;
    }
    return best;
}

// The price an item asks, the TOML's word for it when there is one.
int Shop::store_price(int index) const {
    if (index < 0 || static_cast<size_t>(index) >= store::kItemCount)
        return 0;
    const store::Item& item = store::kItems[static_cast<size_t>(index)];
    for (const StorePrice& pr : store_prices)
        if (pr.index == index) return pr.price;
    return item.price;
}

// The effect carried out. False when it cannot stand - a core at
// full health asks for no patch, a gun already carried asks for no
// ammo - and the caller refuses the buy without a word of it.
bool Shop::store_apply(Player& p, int index) {
    const store::Item& item = store::kItems[static_cast<size_t>(index)];
    switch (item.effect) {
        case store::kEffectWeapon: {
            const int gun = item.arg;
            if (gun < 0 || gun > 2) return false;
            if (of(p).weapon_open[static_cast<size_t>(gun)]) return false;
            of(p).weapon_open[static_cast<size_t>(gun)] = true;
            // The gun goes straight to the hands that bought it.
            w.set_weapon(p, gun);
            return true;
        }
        case store::kEffectGunDamage: {
            const int gun = item.arg;
            if (gun < 0 || gun > 2) return false;
            ++of(p).gun_damage_bonus[static_cast<size_t>(gun)];
            return true;
        }
        case store::kEffectAmmo: {
            p.gun.restock();
            p.gun.reset();
            return true;
        }
        case store::kEffectGrenades: {
            if (p.grenades >= 8) return false;
            ++p.grenades;
            return true;
        }
        case store::kEffectHealth: {
            if (p.hp >= 100 + of(p).max_hp_bonus) return false;
            p.hp = 100 + of(p).max_hp_bonus;
            return true;
        }
        case store::kEffectBlocks: {
            if (p.blocks >= 50) return false;
            p.blocks = std::min(50, p.blocks + 10);
            return true;
        }
        case store::kEffectMaxHp: {
            of(p).max_hp_bonus += static_cast<int>(item.arg);
            return true;
        }
        case store::kEffectSpeed: {
            of(p).speed_bonus_pct += static_cast<int>(item.arg);
            return true;
        }
        case store::kEffectCoreRepair: {
            if (!w.horde) return false;
            const int max_hp = w.horde->config().core_hp;
            if (w.horde->core_hp() >= max_hp) return false;
            const int to = std::min(max_hp, w.horde->core_hp() +
                                               static_cast<int>(item.arg));
            w.horde->on_core_damaged(w.horde->core_hp() - to);
            return true;
        }
        case store::kEffectCoreMaxHp: {
            if (!w.horde) return false;
            w.horde->add_core_max_hp(static_cast<int>(item.arg));
            return true;
        }
        case store::kEffectTurret: {
            // The word that places a pillar is the word that asks for
            // its coin, so its own verdict is the store's: it says
            // whether one stands where the eye looks, and takes what
            // it asked. A refusal takes nothing.
            if (!w.sentries) return false;
            std::string reply;
            w.sentries->turret_place(p, static_cast<int>(item.arg), reply);
            if (reply.rfind("Sentry level", 0) != 0 &&
                reply.rfind("The pillar is raised", 0) != 0 &&
                reply.rfind("Not yours", 0) != 0)
                return false;
            return true;
        }
        case store::kEffectWeaponSkin: {
            // A dress is worn, not fired - but its rung is: the
            // tier's stats take over the gun in hand at once, the
            // magazine growing into the shape the next reload
            // fills. The rest climb at their next spawn.
            const int gun = item.arg;
            if (gun >= 0 && gun <= 2 && gun == p.gun.type) {
                const int tier = gun_tier(p, gun);
                if (tier != p.gun.tier) p.gun.tier = tier;
            }
            return true;
        }
        default:
            return false;
    }
}

// --- the pie menu (extension 0x31): the wheel, served whole ----------
//
// The middle button opens a wheel of rings, and a menu a server sends
// replaces the client built-in rings entirely, ring for ring - so the
// Tower Defense ring is served first, the page the wheel opens on every
// time it is opened, and behind it the built-in rings are said again, their
// words and their marks, that nothing the wheel always offered is lost
// to the server word. A ring is six slices whatever fills them: the
// empty ones draw nothing and cannot be chosen. A slice is a chat line
// the client speaks as the player picks it, on team chat or the whole
// server by its flag: the turret words and the wave word land in the
// command own hands, the mark words carry the aimed place as their
// first numbers, and the rest are chat as they always were. The context
// bits are what the crosshair is on when the wheel opens, as the client
// numbers them.
static constexpr uint8_t kPieBlock = 1 << 0;
static constexpr uint8_t kPieTeammate = 1 << 1;
static constexpr uint8_t kPieEnemy = 1 << 2;
static constexpr uint8_t kPieSpectator = 1 << 3;
static constexpr uint8_t kPieDead = 1 << 4;
static constexpr uint8_t kPieSky = 1 << 5;
static constexpr uint8_t kPieWorld = kPieBlock | kPieSky;
static constexpr uint8_t kPiePlayer = kPieTeammate | kPieEnemy;

struct PieSliceDef {
    const char* text;
    const char* label;
    const char* tooltip;
    bool global;
};
struct PieRingDef {
    uint8_t contexts;
    const char* theme;
    PieSliceDef slices[6];
};

// The served whole. The Tower Defense ring stands in every context,
// dead and spectating with the rest, for the wave word is owed
// wherever a defender stands. The built-in rings behind it keep the
// order the client ships them: the pointing ring that marks the
// aimed place with a ping the server takes, the words said to
// no-one in particular, the warnings and the asking said to the
// player under the crosshair alone, the taunt said to the whole
// server, and the pointing ring again wherever a player is the
// ground aimed at.
static const std::vector<PieRingDef>& pie_rings() {
    static const std::vector<PieRingDef> rings = {
      {kPieBlock | kPieTeammate | kPieEnemy | kPieSpectator | kPieDead |
           kPieSky,
       "Tower Defense",
       {{"/turret1", "Turret 1", "buys a tier 1 sentry", false},
        {"/turret2", "Turret 2", "buys a tier 2 sentry", false},
        {"/turret3", "Turret 3", "buys a tier 3 sentry", false},
        {"/turretremove", "Take down", "takes down your sentries",
         false},
        {"/clearwave", "Clear wave",
         "Deactivates score tracking for this run", false},
        {"/dosh 100", "Dosh 100",
         "Deactivates score tracking for this run", false}}},
      {kPieBlock,
       "Point",
       {{"/pingmark %h Enemy Here!", "Enemy Here!", "", false},
        {"/pingmark %h Tear It Down!", "Tear It Down!", "", false},
        {"/pingmark %h Watch This Spot", "Watch This Spot", "", false},
        {"/pingmark %h Go Here!", "Go Here!", "", false},
        {"/pingmark %h Let's Dig Here", "Let's Dig Here", "", false},
        {"/pingmark %h Help Me Build", "Help Me Build", "", false}}},
      {kPieWorld | kPieDead,
       "Social",
       {{"Affirmative", "", "", false},
        {"Thank You", "", "", false},
        {"Hi!", "", "", false},
        {"Negative", "", "", false},
        {"Sorry!", "", "", false},
        {"Help Me", "", "", false}}},
      {kPieWorld | kPieDead,
       "Tactics",
       {{"Attack!", "", "", false},
        {"Get the Intel!", "", "", false},
        {"Enemy Has the Intel!", "", "", false},
        {"Fall Back!", "", "", false},
        {"Regroup on Me", "", "", false},
        {"Defend the Intel!", "", "", false}}},
      {kPieTeammate,
       "Warn",
       {{"/pm %p Above You!", "Above You!", "", false},
        {"/pm %p On Your Right!", "On Your Right!", "", false},
        {"/pm %p Behind You!", "Behind You!", "", false},
        {"/pm %p Below You!", "Below You!", "", false},
        {"/pm %p Sniper on You!", "Sniper on You!", "", false},
        {"/pm %p On Your Left!", "On Your Left!", "", false}}},
      {kPieTeammate,
       "Social",
       {{"/pm %p Affirmative", "Affirmative", "", false},
        {"/pm %p Thank You", "Thank You", "", false},
        {"/pm %p Hi!", "Hi!", "", false},
        {"/pm %p Negative", "Negative", "", false},
        {"/pm %p Sorry!", "Sorry!", "", false},
        {"/pm %p Help Me", "Help Me", "", false}}},
      {kPieTeammate,
       "Cooperate",
       {{"/pm %p Follow Me", "Follow Me", "", false},
        {"/pm %p Cover Me", "Cover Me", "", false},
        {"/pm %p Let Me Through", "Let Me Through", "", false},
        {"/pm %p Stay Here", "Stay Here", "", false},
        {"/pm %p Boost Me Up", "Boost Me Up", "", false},
        {"/pm %p Help Me Build", "Help Me Build", "", false}}},
      {kPieEnemy,
       "Taunt",
       {{"I See You", "", "", true},
        {"Nice Try", "", "", true},
        {"Miss Me?", "", "", true},
        {"Too Easy", "", "", true},
        {"Behind You...", "", "", true},
        {"Say Goodbye", "", "", true}}},
      {kPiePlayer,
       "Point",
       {{"/pingmark %h Enemy Here!", "Enemy Here!", "", false},
        {"/pingmark %h Tear It Down!", "Tear It Down!", "", false},
        {"/pingmark %h Watch This Spot", "Watch This Spot", "", false},
        {"/pingmark %h Go Here!", "Go Here!", "", false},
        {"/pingmark %h Let's Dig Here", "Let's Dig Here", "", false},
        {"/pingmark %h Help Me Build", "Help Me Build", "", false}}},
    };
    return rings;
}

// One string of the menu wire: a 0xFF the client takes for what follows
// is UTF-8, the bytes, and the NUL that ends them. Every text the menu
// serves is plain ASCII, which is UTF-8 as it stands.
static void pie_string(ByteWriter& bw, const char* s) {
    bw.write_u8(0xFF);
    bw.write_cstring(s);
}

// The whole menu on the wire, sub 0 of the pie packet, held with the
// state for a client still loading the map: served whole or refused
// whole, and a byte too many at the end leaves the client the rings it
// ships with.
void Shop::send_pie_menu(Player& p) {
    const auto& rings = pie_rings();
    ByteWriter bw;
    bw.write_u8(static_cast<uint8_t>(PacketId::PieMenu));
    bw.write_u8(0);               // the Menu sub packet
    bw.write_u8(static_cast<uint8_t>(rings.size()));
    for (const PieRingDef& ring : rings) {
        bw.write_u8(ring.contexts);
        bw.write_u8(0);           // the theme own message id: none
        pie_string(bw, ring.theme);
        for (const PieSliceDef& s : ring.slices) {
            bw.write_u8(0);       // the slice own message id: none
            bw.write_u8(s.global ? 1 : 0);
            pie_string(bw, s.text);
            pie_string(bw, s.label);
            pie_string(bw, s.tooltip);
        }
    }
    if (p.loading) p.saved.push_back(bw.data);
    else w.send(p, bw);
}

void Shop::load_tuning(const Toml& toml) {
    for (const auto& e : toml.section("store")) {
        // The store's prices, one card at a time: price_<sku> asks
        // this many Zedcreds for the card the catalogue names. A word
        // the catalogue does not know is skipped, as everywhere
        // here. Free means free, so a 0 is honoured.
        store_prices.clear();
        for (size_t i = 0; i < store::kItemCount; ++i)
            if (e.first == std::string("price_") + store::kItems[i].sku) {
                const int n = static_cast<int>(e.second.number);
                if (n >= 0) {
                    StorePrice pr;
                    pr.index = static_cast<int>(i);
                    pr.price = n;
                    store_prices.push_back(pr);
                }
                break;
            }
    }
    w.log("towerdefense.toml: store prices said for %d of %d cards",
          static_cast<int>(store_prices.size()),
          static_cast<int>(store::kItemCount));
}

}  // namespace feature
}  // namespace host
