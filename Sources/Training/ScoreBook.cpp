#include "ScoreBook.h"

#include <cctype>
#include <cstdio>

namespace host {
namespace feature {

std::string ScoreBook::name_of(const std::string& map, const std::string& fallback) {
    std::string name;
    if (map.empty()) {
        name = fallback;
    } else {
        const size_t slash = map.rfind('/');
        const size_t dot = map.rfind('.');
        const size_t from = slash == std::string::npos ? 0 : slash + 1;
        size_t till = map.size();
        if (dot != std::string::npos && dot > from) till = dot;
        if (till > from) name = map.substr(from, till - from);
    }
    if (name.empty()) name = "TheCourse";
    for (char& c : name)
        if (std::isalnum(static_cast<unsigned char>(c)) == 0 && c != '_' && c != '-') c = '_';
    return name;
}

void ScoreBook::on_start(Host& host) {
    book_.clear();
    best_ = -1;
    told_ = false;
    fouled_ = false;
    if (read) {
        // A line a map and its best wave; a line with no name or no wave is
        // skipped, and a map named twice keeps the bigger wave.
        for (const auto& line : read()) {
            if (line.first.empty() || line.second <= 0) continue;
            bool placed = false;
            for (auto& slot : book_)
                if (slot.first == line.first) {
                    placed = true;
                    if (line.second > slot.second) slot.second = line.second;
                }
            if (!placed) book_.push_back(line);
        }
    }
    for (const auto& slot : book_)
        if (slot.first == own_) best_ = slot.second;
    stand_ = best_;
    if (best_ > 0) {
        char text[160];
        std::snprintf(text, sizeof text, "the record book holds wave %d on %s", best_,
                      own_.c_str());
        host.note(text);
    }
}

void ScoreBook::note_wave(Host& host, int wave) {
    if (fouled_ || wave <= 0 || wave <= best_) return;
    // Beating a best that stood before this run is said once.
    if (stand_ >= 0 && !told_) {
        char text[96];
        std::snprintf(text, sizeof text, "Wave %d: the record falls.", wave);
        host.say(text);
        told_ = true;
    }
    best_ = wave;
    set_own(wave);
    save();
}

void ScoreBook::foul(Host& host) {
    if (fouled_) return;
    fouled_ = true;
    if (stand_ >= 0) {
        // The run began against a best: that best stands again.
        if (best_ > stand_) best_ = stand_;
        set_own(stand_);
        save();
    } else if (best_ >= 0) {
        // The run began with no best: its line goes.
        for (auto it = book_.begin(); it != book_.end();)
            if (it->first == own_)
                it = book_.erase(it);
            else
                ++it;
        best_ = -1;
        save();
    }
    host.say("The book turns its back on this run.");
}

void ScoreBook::set_own(int wave) {
    for (auto& slot : book_)
        if (slot.first == own_) {
            slot.second = wave;
            return;
        }
    book_.push_back({own_, wave});
}

void ScoreBook::save() {
    if (write) write(book_);
}

}  // namespace feature
}  // namespace host
