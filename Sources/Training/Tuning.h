#pragma once
// towerdefense.toml beside the server, read into a small generic shape the
// features each take their own sections from (a load_tuning of their own):
// sections under [brackets], `key = value` lines, values a number or a list
// of numbers in brackets, comments from # or ; to the end of the line.
// Unknown keys and sections are skipped by whoever reads, a malformed line
// is skipped here, and section and key names are folded to lower case.
#include <string>
#include <utility>
#include <vector>

namespace host {
namespace feature {

class Toml {
public:
    struct Value {
        std::string text;             // the value as written, trimmed
        double number = 0;            // the whole of it as one number (0 when none)
        std::vector<double> numbers;  // or as a list: [1, 2, 3], or bare 1, 2, 3
    };
    using Entry = std::pair<std::string, Value>;  // key, value

    static Toml parse(const std::string& text);

    // The lines of a section in file order (a section named twice is the
    // two put together); empty when the file has none.
    const std::vector<Entry>& section(const std::string& name) const;
    // The last value a key was given in a section, or null.
    const Value* find(const std::string& section, const std::string& key) const;
    bool empty() const { return sections_.empty(); }

private:
    std::vector<std::pair<std::string, std::vector<Entry>>> sections_;
};

}  // namespace feature
}  // namespace host
