#include "Tuning.h"

#include <cctype>
#include <cstdlib>

namespace host {
namespace feature {

namespace {

// The whitespace of a line off both ends, and a word folded to lower case,
// so a file the host writes reads the same whatever hand it was written with.
std::string trimmed(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r");
    if (a == std::string::npos) return {};
    const size_t b = s.find_last_not_of(" \t\r");
    return s.substr(a, b - a + 1);
}
std::string lowered(std::string s) {
    for (char& c : s)
        c = static_cast<char>(::tolower(static_cast<unsigned char>(c)));
    return s;
}

void list_of(const std::string& s, std::vector<double>& out) {
    out.clear();
    std::string body = s;
    const size_t open = s.find('['), shut = s.rfind(']');
    if (open != std::string::npos && shut != std::string::npos && shut > open)
        body = s.substr(open + 1, shut - open - 1);
    size_t from = 0;
    for (;;) {
        const size_t comma = body.find(',', from);
        const std::string one = comma == std::string::npos
                                    ? body.substr(from)
                                    : body.substr(from, comma - from);
        const std::string cut = trimmed(one);
        if (!cut.empty()) out.push_back(std::strtod(cut.c_str(), nullptr));
        if (comma == std::string::npos) break;
        from = comma + 1;
    }
}

}  // namespace

Toml Toml::parse(const std::string& text) {
    Toml toml;
    long into = -1;   // the section being read; none yet, or a broken header
    size_t from = 0;
    while (from <= text.size()) {
        const size_t nl = text.find('\n', from);
        std::string line = nl == std::string::npos ? text.substr(from)
                                                   : text.substr(from, nl - from);
        if (nl == std::string::npos && line.empty() && from > 0) break;
        from = nl == std::string::npos ? text.size() + 1 : nl + 1;
        for (const char mark : {'#', ';'}) {
            const size_t at = line.find(mark);
            if (at != std::string::npos) line.resize(at);
        }
        line = trimmed(line);
        if (line.empty()) continue;
        if (line.front() == '[') {
            const size_t shut = line.find(']');
            into = -1;
            if (shut != std::string::npos) {
                const std::string name = lowered(trimmed(line.substr(1, shut - 1)));
                for (size_t i = 0; i < toml.sections_.size(); ++i)
                    if (toml.sections_[i].first == name) into = static_cast<long>(i);
                if (into < 0) {
                    toml.sections_.push_back({name, {}});
                    into = static_cast<long>(toml.sections_.size()) - 1;
                }
            }
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos || into < 0) continue;
        Value v;
        v.text = trimmed(line.substr(eq + 1));
        v.number = std::strtod(v.text.c_str(), nullptr);
        list_of(v.text, v.numbers);
        toml.sections_[static_cast<size_t>(into)].second.push_back({lowered(trimmed(line.substr(0, eq))), std::move(v)});
    }
    return toml;
}

const std::vector<Toml::Entry>& Toml::section(const std::string& name) const {
    static const std::vector<Entry> none;
    for (const auto& s : sections_)
        if (s.first == name) return s.second;
    return none;
}

const Toml::Value* Toml::find(const std::string& name, const std::string& key) const {
    const Value* last = nullptr;
    for (const auto& e : section(name))
        if (e.first == key) last = &e.second;
    return last;
}

}  // namespace feature
}  // namespace host
