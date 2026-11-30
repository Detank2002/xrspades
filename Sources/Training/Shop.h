#pragma once
// The store of a mode: what a defender buys with the Economy's Zedcreds.
// It owns each player's account (the cards bought, the guns opened, the
// damage bands, the plating and the pace paid for), the prices the host
// changed, /buy and /store, the store's word to the clients, the weapon
// ladders' rung a class fights at, and the pie menu the store's chat words
// are served in. The rest of the server asks it through World (gun_tier,
// gun_damage_bonus, speed_bonus_pct, weapon_open, store_level,
// grenade_allowance), which answer the stock numbers when the mode has no
// Shop. The numbers of the ladders are WeaponTiers.h's, which the client
// reads too.
//
// The cards are paid with the Economy's purses, so the mode that adds the
// Shop adds an Economy too; a card that places a sentry calls the Turrets.
#include <array>
#include <string>
#include <vector>

#include "Feature.h"
#include "Tuning.h"
#include "ServerWorld.h"

namespace host {
namespace feature {

class Shop : public Feature {
public:
    explicit Shop(World& w) : w(w) {}

    const char* name() const override { return "shop"; }
    // The [store] section of towerdefense.toml (the prices), and the summary line.
    void load_tuning(const Toml& toml);
    // A player slot is a new person: the account starts empty.
    void on_join(Host&, int player) override;
    // /buy <sku> and /store.
    bool on_chat(Host&, int player, const std::string& text) override;
    // A defender rises: the free dresses, owned by all.
    void on_spawn(Host&, int player) override;
    // The store's periodic word to the clients.
    void on_tick(Host&) override { store_state_send(); }

    // The store's prices the host changed by word, and what the wire last
    // said each player's purse was, so a change is the only thing sent.
    std::vector<StorePrice> store_prices;
    std::vector<proto::StoreState> store_sent;
    std::vector<proto::StoreState> store_now;   // built again each call, kept so no call allocates
    bool store_sent_any = false;
    double store_resend_next = 0.0;

    // A player's store: which gun they have bought open, the damage bands
    // they have paid for, and the perks and plating that stand. Levels are
    // times bought, indexed by StoreCatalog::kItems. They survive death,
    // and are never given back.
    struct Account {
        uint8_t level[store::kItemCount] = {};
        int gun_damage_bonus[3] = {};  // paid damage bands, by gun
        bool weapon_open[3] = {true, false, false};  // the rifle is always yours
        int max_hp_bonus = 0;          // Tough skin's standing
        int speed_bonus_pct = 0;       // Light feet's standing
    };
    std::array<Account, kSlots> account;
    Account& of(const Player& p) { return account[static_cast<size_t>(p.id)]; }
    const Account& of(const Player& p) const { return account[static_cast<size_t>(p.id)]; }

    int gun_damage_bonus(const Player& p, int gun) const { return of(p).gun_damage_bonus[gun]; }
    int speed_bonus_pct(const Player& p) const { return of(p).speed_bonus_pct; }
    bool weapon_open(const Player& p, int gun) const { return of(p).weapon_open[gun]; }
    int store_level(const Player& p, int index) const { return of(p).level[index]; }
    int grenade_allowance(const Player& p) const;

    void load_store_items_txt(const std::string& text);
    void store_state_send();
    void store_command(Player& p, const std::string& text);
    void store_category_words(Player& p);
    int gun_tier(const Player& p, int gun) const;
    int store_price(int index) const;
    bool store_apply(Player& p, int index);
    void send_pie_menu(Player& p);

private:
    World& w;
};

}  // namespace feature
}  // namespace host
