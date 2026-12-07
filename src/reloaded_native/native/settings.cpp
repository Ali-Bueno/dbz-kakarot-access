#include "settings.h"

#include "localization.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <clocale>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <utility>

namespace kakarot::native {
namespace {

constexpr std::string_view whitespace = " \t\r\n\v\f";
constexpr std::string_view utf8_bom = "\xef\xbb\xbf";

std::string_view trim(std::string_view text)
{
    const auto start = text.find_first_not_of(whitespace);
    if (start == std::string_view::npos) return {};
    return text.substr(start, text.find_last_not_of(whitespace) - start + 1);
}

std::string normalized(std::string_view text)
{
    std::string result;
    result.reserve(text.size());
    for (const char ch : text) {
        if (whitespace.find(ch) != std::string_view::npos) continue;
        result += ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + 'a' - 'A') : ch;
    }
    return result;
}

bool enabled(std::string_view raw)
{
    const auto value = normalized(raw);
    // All three boolean settings are enabled by default.
    return value != "off" && value != "false" && value != "0" && value != "no";
}

int percentage(std::string_view raw)
{
    const auto text = trim(raw);
    auto digits = text;
    if (digits.starts_with('+') || digits.starts_with('-')) digits.remove_prefix(1);
    if (digits.empty() ||
        (digits.front() != '.' && (digits.front() < '0' || digits.front() > '9'))) {
        return 100;
    }

    const std::string input(text);
    char* end = nullptr;
#ifdef _WIN32
    // The legacy config accepts decimal points regardless of the game's locale.
    const auto locale = _create_locale(LC_NUMERIC, "C");
    if (!locale) return 100;
    const double value = _strtod_l(input.c_str(), &end, locale);
    _free_locale(locale);
#else
    const double value = std::strtod(input.c_str(), &end);
#endif
    if (end != input.data() + input.size() || std::isnan(value)) return 100;
    return static_cast<int>(std::floor(std::clamp(value, 0.0, 100.0) + 0.5));
}

std::string mode(std::string_view raw)
{
    auto result = normalized(raw);
    if (result == "on" || result == "off") return result;
    return "auto";
}

std::string language_code(std::string_view raw)
{
    auto result = normalized(raw);
    if (std::ranges::find(language_codes, result) != language_codes.end()) return result;
    return "auto";
}

std::string_view on_off(bool value)
{
    return value ? "on" : "off";
}

std::filesystem::path pending_path(const std::filesystem::path& config)
{
    static std::atomic<unsigned> serial{};
    auto result = config;
    result += "." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
              "-" + std::to_string(serial.fetch_add(1, std::memory_order_relaxed)) + ".tmp";
    return result;
}

}

bool Settings::assign(Values& values, std::string_view key, std::string_view raw)
{
    if (key == "audio_cues") {
        values.audio_cues = enabled(raw);
    } else if (key == "cue_volume") {
        values.cue_volume = percentage(raw);
    } else if (key == "audio_descriptions") {
        values.audio_descriptions = enabled(raw);
    } else if (key == "action_prompts") {
        values.action_prompts = enabled(raw);
    } else if (key == "radar_autotrack") {
        values.radar_autotrack = enabled(raw);
    } else if (key == "camera_compass") {
        values.camera_compass = enabled(raw);
    } else if (key == "braille") {
        values.braille = mode(raw);
    } else if (key == "language") {
        values.language = language_code(raw);
    } else {
        return false;
    }
    return true;
}

bool Settings::load(const std::filesystem::path& user_data_directory)
{
    if (user_data_directory.empty()) return false;
    auto path = user_data_directory / "config.txt";
    Values loaded;
    bool had_entries = false;
    std::ifstream input(path, std::ios::binary);
    if (input) {
        for (std::string line; std::getline(input, line);) {
            std::string_view row(line);
            if (row.starts_with(utf8_bom)) row.remove_prefix(utf8_bom.size());
            const auto separator = row.find('=');
            if (separator == std::string_view::npos) continue;
            const auto key = trim(row.substr(0, separator));
            constexpr std::string_view key_characters =
                "_0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
            if (key.empty() || key.find_first_not_of(key_characters) != std::string_view::npos) {
                continue;
            }
            had_entries = true;
            assign(loaded, key, trim(row.substr(separator + 1)));
        }
        if (!input.eof() || input.bad()) return false;
        input.close();
    } else {
        std::error_code error;
        if (std::filesystem::exists(path, error) || error) return false;
    }

    if (!had_entries && !save(path, loaded)) return false;
    path_ = std::move(path);
    values_ = std::move(loaded);
    return true;
}

bool Settings::set(std::string_view key, std::string_view raw)
{
    auto changed = values_;
    if (!assign(changed, key, raw) || !save(path_, changed)) return false;
    values_ = std::move(changed);
    return true;
}

bool Settings::save(const std::filesystem::path& path, const Values& values)
{
    if (path.empty()) return false;
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) return false;

    const auto pending = pending_path(path);
    std::ofstream output(pending);
    if (!output) return false;
    output << "# KakarotAccess configuration.\n"
              "# Edit values after '='; keep the key names. The in-game config menu\n"
              "# (L3 + R3 in the overworld) writes this file too.\n\n"
              "# Audio navigation cues on/off (on|off)\n"
              "audio_cues = " << on_off(values.audio_cues) << "\n\n"
              "# Audio cue volume, 0-100\n"
              "cue_volume = " << values.cue_volume << "\n\n"
              "# Spoken cutscene descriptions on/off (on|off)\n"
              "audio_descriptions = " << on_off(values.audio_descriptions) << "\n\n"
              "# Say field action prompts such as Talk or Examine when they appear (on|off)\n"
              "action_prompts = " << on_off(values.action_prompts) << "\n\n"
              "# Radar auto-tracks a new objective by itself (on|off)\n"
              "radar_autotrack = " << on_off(values.radar_autotrack) << "\n\n"
              "# Say the compass point the camera faces after turning it (on|off)\n"
              "camera_compass = " << on_off(values.camera_compass) << "\n\n"
              "# Send everything spoken to a braille display too: auto "
              "(on if the screen reader supports it) | on | off\n"
              "braille = " << values.braille << "\n\n"
              "# Mod language: auto (follow the game) or a code: en es fr de it pt ru pl ja ko zh ar th\n"
              "language = " << values.language << "\n\n";
    output.close();
    if (output) {
        std::filesystem::rename(pending, path, error);
        if (!error) return true;
    }
    std::filesystem::remove(pending, error);
    return false;
}

}
