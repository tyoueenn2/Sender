#pragma once
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

// Include after remote_shortcuts.hpp. Bindings stay local; only action IDs cross the wire.
namespace shortcuts {
using remote_shortcuts::Action;
struct Chord {
    int mods, key;
    bool operator==(const Chord&) const = default;
};
struct Row { Action action; const char* name; Chord initial; };
// Modifier bits match Win32 MOD_ALT, MOD_CONTROL and MOD_SHIFT.
inline constexpr Row rows[] = {
    {Action::disarm, "Disarm", {3, 0x79}}, {Action::arm, "Arm", {3, 'A'}},
    {Action::show_preview, "Show preview", {3, 'V'}}, {Action::hide_preview, "Hide preview", {3, 'H'}},
    {Action::show_status, "Open status", {3, 'U'}}, {Action::capture, "Capture / replay", {3, 'C'}},
    {Action::previous_page, "Previous page", {3, 'Q'}}, {Action::next_page, "Next page", {3, 'E'}},
    {Action::next_model, "Next model", {3, 220}}
};
inline constexpr int masks[] = {3, 6, 5, 7};
inline constexpr const char* modifiers[] = {"Ctrl+Alt", "Ctrl+Shift", "Alt+Shift", "Ctrl+Alt+Shift"};
inline const std::vector<int> keys = [] {
    std::vector<int> result{0};
    for (int k = 'A'; k <= 'Z'; ++k) result.push_back(k);
    for (int k = '0'; k <= '9'; ++k) result.push_back(k);
    for (int k = 112; k <= 122; ++k) result.push_back(k);
    result.push_back(220);
    return result;
}();
inline std::string label(int key) {
    if (!key) return "Off";
    if (key == 220) return "\\";
    if (key >= 112) return "F" + std::to_string(key - 111);
    return std::string(1, char(key));
}
using Map = std::array<Chord, std::size(rows)>;
inline Map defaults() {
    Map map{};
    for (size_t i = 0; i < map.size(); ++i) map[i] = rows[i].initial;
    return map;
}
inline std::string describe(Chord chord) {
    if (!chord.key) return "Off";
    for (size_t i = 0; i < std::size(masks); ++i)
        if (chord.mods == masks[i]) return std::string(modifiers[i]) + "+" + label(chord.key);
    return "Invalid";
}
inline std::string validate(const Map& map) {
    for (size_t i = 0; i < map.size(); ++i) {
        auto c = map[i];
        if (std::find(keys.begin(), keys.end(), c.key) == keys.end() ||
            std::find(std::begin(masks), std::end(masks), c.mods) == std::end(masks))
            return "Unsupported shortcut.";
        if (!c.key) continue;
        for (size_t j = 0; j < i; ++j)
            if (map[j] == c)
                return describe(c) + " is assigned to both " + rows[j].name + " and " + rows[i].name + ".";
    }
    return {};
}
inline bool load(const std::filesystem::path& path, Map& map) {
    std::ifstream in(path);
    std::string version;
    Map tmp{};
    if (!(in >> version) || version != "hotkeys-v1") return false;
    for (size_t i = 0; i < tmp.size(); ++i) {
        int id;
        if (!(in >> id >> tmp[i].mods >> tmp[i].key) || id != int(rows[i].action)) return false;
    }
    if ((in >> version) || !in.eof() || !validate(tmp).empty()) return false;
    map = tmp;
    return true;
}
inline bool save(const std::filesystem::path& path, const Map& map) {
    if (path.empty() || !validate(map).empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) return false;
    auto temp = path;
    temp += ".tmp";
    std::ofstream out(temp, std::ios::trunc);
    out << "hotkeys-v1\n";
    for (size_t i = 0; i < map.size(); ++i)
        out << int(rows[i].action) << ' ' << map[i].mods << ' ' << map[i].key << '\n';
    out.close();
    if (!out) return false;
    std::filesystem::rename(temp, path, ec);
    return !ec;
}
} // namespace shortcuts
