// The training server's features (Sources/Training/Feature.h): the money
// (Economy) and the record book (ScoreBook), checked on their own, with a
// Host that only records what they say.
#include <cstdio>
#include <string>
#include <vector>

#include "Economy.h"
#include "ScoreBook.h"

namespace {

int failures = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            ++failures;                                                      \
        }                                                                    \
    } while (0)

struct TestHost : host::feature::Host {
    std::vector<std::pair<int, std::string>> said;
    std::vector<std::string> notes;
    void say(const std::string& text, int player) override { said.push_back({player, text}); }
    void note(const std::string& text) override { notes.push_back(text); }
};

void economy() {
    using host::feature::Economy;
    TestHost h;
    host::feature::FeatureSet set;
    Economy& e = set.add<Economy>();
    CHECK(set.get<Economy>() == &e);
    e.tuning.start = 24;

    // A purse opens once, with the starting money.
    CHECK(e.balance(3) == 0);
    CHECK(e.open(3));
    CHECK(e.balance(3) == 24);
    CHECK(!e.open(3));
    CHECK(e.balance(3) == 24);

    // Spending takes the price only when the purse holds it.
    CHECK(e.spend(3, 20));
    CHECK(e.balance(3) == 4);
    CHECK(!e.spend(3, 5));
    CHECK(e.balance(3) == 4);
    CHECK(!e.spend(3, -1));

    // Earning stops at the cap and never goes below 0.
    e.earn(3, 100000);
    CHECK(e.balance(3) == Economy::kCap);
    e.earn(3, 1);
    CHECK(e.balance(3) == Economy::kCap);
    e.earn(3, -200000);
    CHECK(e.balance(3) == 0);

    // A starting amount past the cap is held to it.
    e.tuning.start = 1000000;
    CHECK(e.open(4));
    CHECK(e.balance(4) == Economy::kCap);

    // A new occupant of the slot starts with no purse, and can open again.
    set.join(h, 3);
    CHECK(e.balance(3) == 0);
    e.tuning.start = 5;
    CHECK(e.open(3));
    CHECK(e.balance(3) == 5);

    // Slots out of range hold nothing and take nothing.
    e.earn(-1, 10);
    e.earn(Economy::kSlots, 10);
    CHECK(e.balance(-1) == 0);
    CHECK(!e.spend(Economy::kSlots, 0));

    // /money answers the asker; other lines are left to the server.
    CHECK(set.chat(h, 3, "/money"));
    CHECK(h.said.size() == 1 && h.said[0].first == 3 &&
          h.said[0].second == "5 Zedcreds in hand.");
    CHECK(set.chat(h, 3, "/credits"));
    CHECK(!set.chat(h, 3, "/moneybags"));
    CHECK(!set.chat(h, 3, "/kill"));
}

void scorebook() {
    using host::feature::ScoreBook;
    TestHost h;
    ScoreBook::Lines disk = {{"Other", 9}, {"Map", 4}, {"Map", 7}, {"", 3}, {"Bad", 0}};
    int writes = 0;
    auto open = [&](const std::string& map) {
        ScoreBook b(map);
        b.read = [&] { return disk; };
        b.write = [&](const ScoreBook::Lines& l) {
            disk = l;
            ++writes;
        };
        return b;
    };

    // Names: the file's name without folder or suffix, made safe.
    CHECK(ScoreBook::name_of("Maps/TD/Termina Fields.vxl", "x") == "Termina_Fields");
    CHECK(ScoreBook::name_of("", "TheCourse") == "TheCourse");
    // A name that is only a suffix keeps it, as the server always has.
    CHECK(ScoreBook::name_of("a/.vxl", "x") == "_vxl");

    {
        ScoreBook b = open("Map");
        b.on_start(h);
        // A doubled name keeps its bigger wave; empty and 0 lines are skipped.
        CHECK(b.best() == 7);
        CHECK(b.lines().size() == 2);
        b.note_wave(h, 5);  // under the best: nothing
        CHECK(writes == 0);
        b.note_wave(h, 8);  // a new best, said once, written at once
        CHECK(b.best() == 8 && writes == 1);
        b.note_wave(h, 9);
        CHECK(b.best() == 9 && writes == 2);
        int falls = 0;
        for (auto& s : h.said)
            if (s.second.find("record falls") != std::string::npos) ++falls;
        CHECK(falls == 1);
        // A cheat takes the run's best back to where it began.
        b.foul(h);
        CHECK(b.best() == 7);
        b.note_wave(h, 20);
        CHECK(b.best() == 7);
        bool back = false;
        for (auto& l : disk)
            if (l.first == "Map") back = l.second == 7;
        CHECK(back);
    }
    {
        // A map with no line: a cheat after a first best removes the line.
        ScoreBook b = open("Fresh");
        b.on_start(h);
        CHECK(b.best() == -1);
        b.note_wave(h, 3);
        CHECK(b.best() == 3);
        b.foul(h);
        CHECK(b.best() == -1);
        for (auto& l : disk) CHECK(l.first != "Fresh");
    }
    {
        // No book at all: nothing read, nothing written, no crash.
        ScoreBook b("Map");
        b.on_start(h);
        CHECK(b.best() == -1);
        b.note_wave(h, 2);
        CHECK(b.best() == 2);
    }
}

}  // namespace

int main() {
    economy();
    scorebook();
    if (failures == 0) std::printf("feature_test: all passed\n");
    return failures == 0 ? 0 : 1;
}
