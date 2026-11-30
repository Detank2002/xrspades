#pragma once
// A feature of the training server: one piece of a game mode (the money,
// the score book, ...) that a mode turns on by adding it to the server's
// FeatureSet, instead of the server asking "is this tower defense" in each
// place the piece reaches. A feature owns its state and speaks to the
// server only through Host, so another mode - or, behind its own protocol
// extension, another server - can use it as it is.
//
// The server calls each hook of every feature it holds, in the order they
// were added. Features that need each other (a kill paying a bounty, a cheat
// spoiling the record) are joined by the mode that adds them, not by each
// other.
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace host {

struct Player;

namespace feature {

// What a feature may ask of the server it runs in.
class Host {
public:
    virtual ~Host() = default;
    // A line of chat from the server: to one player, or to all (-1).
    virtual void say(const std::string& text, int player = -1) = 0;
    // A line in the server's log.
    virtual void note(const std::string& text) = 0;
};

class Feature {
public:
    virtual ~Feature() = default;
    virtual const char* name() const = 0;
    // A world opens (the server starts, or a mode starts again).
    virtual void on_start(Host&) {}
    // A player slot gets a new occupant, a joining player or a bot.
    virtual void on_join(Host&, int /*player*/) {}
    // A player's chat line; true when the feature answered it, which ends
    // the line's handling.
    virtual bool on_chat(Host&, int /*player*/, const std::string& /*text*/) { return false; }
    // The first beat of a tick of the world, before the on_tick of any
    // feature: the horde's own step.
    virtual void on_step(Host&) {}
    // A tick of the world, after the horde's: the feature's own beat, and
    // its periodic word to the clients.
    virtual void on_tick(Host&) {}
    // A body rises into the world, before its birth is said to the clients.
    virtual void on_spawn(Host&, int /*player*/) {}
    // A living body about to be stepped by the physics, in the player loop
    // of a tick: its input is set (steer), then its own hand taken
    // (before_step; after the server's own restock), and once it has
    // stepped and still lives, what it does with the step (after_step).
    virtual void on_steer(Host&, Player&) {}
    virtual void on_before_step(Host&, Player&) {}
    virtual void on_after_step(Host&, Player&) {}
    // The last beat of a tick of the world, after the grenades.
    virtual void on_settle(Host&) {}
};

class FeatureSet {
public:
    template <class T, class... Args> T& add(Args&&... args) {
        auto made = std::make_unique<T>(std::forward<Args>(args)...);
        T& ref = *made;
        list_.push_back(std::move(made));
        return ref;
    }
    // The feature of that type, or null when the mode did not add it.
    template <class T> T* get() const {
        for (const auto& f : list_)
            if (auto* t = dynamic_cast<T*>(f.get())) return t;
        return nullptr;
    }
    bool empty() const { return list_.empty(); }

    void start(Host& h) {
        for (auto& f : list_) f->on_start(h);
    }
    void join(Host& h, int player) {
        for (auto& f : list_) f->on_join(h, player);
    }
    void step(Host& h) {
        for (auto& f : list_) f->on_step(h);
    }
    void tick(Host& h) {
        for (auto& f : list_) f->on_tick(h);
    }
    void spawn(Host& h, int player) {
        for (auto& f : list_) f->on_spawn(h, player);
    }
    void steer(Host& h, Player& p) {
        for (auto& f : list_) f->on_steer(h, p);
    }
    void before_step(Host& h, Player& p) {
        for (auto& f : list_) f->on_before_step(h, p);
    }
    void after_step(Host& h, Player& p) {
        for (auto& f : list_) f->on_after_step(h, p);
    }
    void settle(Host& h) {
        for (auto& f : list_) f->on_settle(h);
    }
    bool chat(Host& h, int player, const std::string& text) {
        for (auto& f : list_)
            if (f->on_chat(h, player, text)) return true;
        return false;
    }

private:
    std::vector<std::unique_ptr<Feature>> list_;
};

}  // namespace feature
}  // namespace host
