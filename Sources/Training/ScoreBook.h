#pragma once
// The record book: the best wave each map has stood. The game keeps the
// book (in the user's folder) and hands it over through `read` and `write`;
// this feature reads it as a world opens, raises a map's line the moment a
// run passes it, and shuts a run out once a cheat is used.
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "Feature.h"

namespace host {
namespace feature {

class ScoreBook : public Feature {
public:
    using Lines = std::vector<std::pair<std::string, int>>;

    // Unset: no book is kept.
    std::function<Lines()> read;
    std::function<void(const Lines&)> write;

    // The line's name for a map: the file's name without folder and
    // suffix, made safe for the book's plain lines. `fallback` names a map
    // that has no name of its own.
    static std::string name_of(const std::string& map, const std::string& fallback);

    explicit ScoreBook(std::string map) : own_(std::move(map)) {}

    const char* name() const override { return "scorebook"; }

    // Opens the book for this map (call as a world opens).
    void on_start(Host& host) override;
    // The run stands at this wave: a new best is written at once.
    void note_wave(Host& host, int wave);
    // A cheat was used: the run counts for nothing, and a best it set is
    // taken back.
    void foul(Host& host);

    int best() const { return best_; }
    const std::string& map() const { return own_; }
    const Lines& lines() const { return book_; }

private:
    void save();
    void set_own(int wave);

    std::string own_;
    Lines book_;
    int best_ = -1;
    int stand_ = -1;      // the best this run began against
    bool told_ = false;   // the fall of the old best, said once
    bool fouled_ = false;
};

}  // namespace feature
}  // namespace host
