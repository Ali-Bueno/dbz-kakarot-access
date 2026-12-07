#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace kakarot::native {

class Settings {
public:
    bool load(const std::filesystem::path& user_data_directory);
    bool set(std::string_view key, std::string_view raw);

    bool cues_enabled() const { return values_.audio_cues; }
    int cue_volume() const { return values_.cue_volume; }
    double cue_gain() const { return values_.cue_volume / 100.0; }
    bool descriptions_enabled() const { return values_.audio_descriptions; }
    bool action_prompts_enabled() const { return values_.action_prompts; }
    bool autotrack_enabled() const { return values_.radar_autotrack; }
    bool compass_enabled() const { return values_.camera_compass; }
    std::string_view braille() const { return values_.braille; }
    std::string_view language() const { return values_.language; }

private:
    struct Values {
        bool audio_cues = true;
        int cue_volume = 100;
        bool audio_descriptions = true;
        bool action_prompts = true;
        bool radar_autotrack = true;
        bool camera_compass = true;
        std::string braille = "auto";
        std::string language = "auto";
    };

    static bool assign(Values& values, std::string_view key, std::string_view raw);
    static bool save(const std::filesystem::path& path, const Values& values);

    std::filesystem::path path_;
    Values values_;
};

}
