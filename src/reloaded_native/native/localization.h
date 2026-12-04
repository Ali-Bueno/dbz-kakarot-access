#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>

namespace kakarot::native {

inline constexpr std::array<std::string_view, 15> language_codes{
    "auto", "en", "es", "es_mx", "fr", "de", "it", "pt", "ru", "pl", "ja", "ko", "zh", "ar", "th",
};

class Language {
public:
    // Reports whether a selected locale or its base has an editable file.
    // Built-in fallbacks remain available when those files are missing.
    bool load(const std::filesystem::path& directory, std::string_view code);
    std::string text(std::string_view key) const;
    std::string header(std::uint8_t id) const;
    std::string start_list(std::uint8_t id) const;
    std::string button(std::string_view token) const;
    std::string key(std::string_view token) const;
    std::string keyhelp(std::string_view token) const;
    std::string section(std::string_view token) const;
    std::string language_name(std::string_view code) const;
    std::string_view code() const { return code_; }

private:
    std::string lookup_nested(std::string name, std::string_view fallback = {}) const;

    std::string code_ = "en";
    std::unordered_map<std::string, std::string> entries_;
    std::unordered_map<std::string, std::string> english_entries_;
};

}
