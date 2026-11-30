#include "Economy.h"

#include <algorithm>
#include <cstdio>

namespace host {
namespace feature {

int Economy::balance(int player) const {
    return valid(player) ? purses_[static_cast<size_t>(player)].money : 0;
}

void Economy::earn(int player, long amount) {
    if (!valid(player)) return;
    Purse& p = purses_[static_cast<size_t>(player)];
    const long sum = static_cast<long>(p.money) + amount;
    p.money = static_cast<int>((std::max)(0L, (std::min)(sum, static_cast<long>(kCap))));
}

bool Economy::spend(int player, int price) {
    if (!valid(player) || price < 0) return false;
    Purse& p = purses_[static_cast<size_t>(player)];
    if (p.money < price) return false;
    p.money -= price;
    return true;
}

bool Economy::open(int player) {
    if (!valid(player)) return false;
    Purse& p = purses_[static_cast<size_t>(player)];
    if (p.opened) return false;
    p.opened = true;
    p.money = (std::min)((std::max)(tuning.start, 0), kCap);
    return true;
}

void Economy::on_join(Host&, int player) {
    if (valid(player)) purses_[static_cast<size_t>(player)] = Purse{};
}

bool Economy::on_chat(Host& host, int player, const std::string& text) {
    if (text != "/money" && text != "/credits") return false;
    host.say(std::to_string(balance(player)) + " Zedcreds in hand.", player);
    return true;
}

void Economy::load_tuning(const Toml& toml, Host& host) {
    for (const auto& e : toml.section("economy")) {
        const std::string& key = e.first;
        // The whole of the value as one int; each field then takes
        // its own fence, the floors and caps of the table above.
        const int n = static_cast<int>(e.second.number);
        if (key == "zedcred_per_kill") {
            tuning.per_kill = std::max(0, n);
        } else if (key == "zedcred_start") {
            tuning.start = std::max(0, n);
        } else if (key == "wave_bonus_base") {
            tuning.wave_bonus = std::max(0, n);
        } else if (key == "turret_price_base") {
            tuning.price_base = std::max(1, n);
        } else if (key == "turret_price_step") {
            tuning.price_step = std::max(0, n);
        } else if (key == "upgrade1_price" || key == "upgrade2_price") {
            const int i = key == "upgrade1_price" ? 0 : 1;
            tuning.upgrade[i] = std::max(0, n);
        } else if (key == "turret_refund") {
            tuning.refund = std::min(100, std::max(0, n));
        }
    }
    char line[256];
    std::snprintf(line, sizeof line,
                  "towerdefense.toml: economy kill %d, start %d, bonus %d, "
                  "turret %d+%d, upgrades %d/%d, refund %d%%",
                  tuning.per_kill, tuning.start, tuning.wave_bonus,
                  tuning.price_base, tuning.price_step,
                  tuning.upgrade[0], tuning.upgrade[1], tuning.refund);
    host.note(line);
}

}  // namespace feature
}  // namespace host
