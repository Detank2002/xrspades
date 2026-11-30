#pragma once
// The money of a mode: a purse for every player slot, what a kill and a
// cleared wave pay, and the prices of building. It owns the purses; the
// server and the other features earn and spend through it. A purse never
// goes below 0 or above kCap, the most the client's store state can carry.
#include <array>
#include <string>

#include "Feature.h"
#include "Tuning.h"

namespace host {
namespace feature {

struct EconomyTuning {
    int per_kill = 1;        // the bounty of a grunt; specials ask more
    int start = 24;          // the purse on a player's first spawn
    int wave_bonus = 10;     // plus the number of the wave, on a clear
    int price_base = 5;      // a first turret, before the step
    int price_step = 2;      // by each turret the builder already has
    int upgrade[2] = {10, 30};  // raising a turret to level 2, then 3
    int refund = 70;         // percent back when a turret is taken down
};

class Economy : public Feature {
public:
    static constexpr int kCap = 65535;
    static constexpr int kSlots = 256;

    EconomyTuning tuning;

    const char* name() const override { return "economy"; }
    // The [economy] section of towerdefense.toml, each field within its
    // fence, and the summary line of it.
    void load_tuning(const Toml& toml, Host& host);

    int balance(int player) const;
    // Adds (or with a negative amount takes) money, kept within 0..kCap.
    void earn(int player, long amount);
    // Takes the price when the purse holds it; false (and nothing taken)
    // when it does not.
    bool spend(int player, int price);
    // The purse opens once, on a player's first spawn, with the starting
    // money; true when it opened now.
    bool open(int player);

    // A new occupant of the slot starts with no purse.
    void on_join(Host&, int player) override;
    // /money and /credits say what is in hand.
    bool on_chat(Host& host, int player, const std::string& text) override;

private:
    struct Purse {
        int money = 0;
        bool opened = false;
    };
    std::array<Purse, kSlots> purses_{};
    static bool valid(int player) { return player >= 0 && player < kSlots; }
};

}  // namespace feature
}  // namespace host
