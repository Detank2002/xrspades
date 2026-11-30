#include "Economy.h"

#include <algorithm>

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

}  // namespace feature
}  // namespace host
