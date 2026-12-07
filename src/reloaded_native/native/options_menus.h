#pragma once

#include "input.h"
#include "reader.h"
#include "settings.h"

namespace kakarot::native {

class OptionsMenus {
public:
    explicit OptionsMenus(Unreal421* engine = nullptr) : engine_(engine) {}

    Focus options(const ReadContext& context);
    Focus tutorials(const ReadContext& context);
    Focus tips(const ReadContext& context);
    std::string controller_token(const ReadContext& context, std::string_view id);
    std::string glyph(const ReadContext& context, std::string_view id);
    std::string format_markup(const ReadContext& context, std::string_view markup);
    void reset();

private:
    struct IconBinding {
        std::string dynamic;
        std::string controller;
        std::string icon;
    };

    std::string binding(const ReadContext& context, std::string_view id);
    std::string saved_key(const ReadContext& context, std::string_view member);
    std::string physical_button_token(const ReadContext& context, std::string_view slot);
    void refresh_pending(const ReadContext& context);
    void refresh_icons(const ReadContext& context);

    Unreal421* engine_{};
    ObjectRef options_owner_;
    std::string overflow_tab_;
    std::string overflow_hint_;
    unsigned overflow_polls_{};
    ObjectRef tip_owner_;
    std::string tip_content_;
    unsigned tip_polls_{};
    ObjectRef icon_asset_;
    std::unordered_map<std::string, IconBinding> icons_;
    std::unordered_map<std::string, std::string> action_buttons_;
    std::array<std::string, 4> indexed_buttons_;
    std::unordered_map<std::string, std::string> pending_buttons_;
    Clock::time_point next_icons_{};
    Clock::time_point next_pending_{};
};

enum class ConfigOption { AudioCues, CueVolume, AudioDescriptions, ActionPrompts, RadarAutotrack, CameraCompass, Braille, Language };
enum class ConfigEvent { None, Opened, Closed, Selection, Changed, WriteFailed };

class ConfigMenu {
public:
    ConfigEvent step(const ControllerSnapshot& pad, Settings& settings, Clock::time_point now,
                     bool field_ready, bool competing_modal, bool transition);
    std::string repeat(const Settings& settings, const Language& language) const;
    void reset();

    bool open() const { return open_; }
    bool owns_pad() const { return open_ || draining_; }
    ConfigOption option() const { return option_; }

private:
    ConfigEvent change(Settings& settings, int direction) const;
    ConfigEvent close(Clock::time_point now, std::uint16_t buttons);

    bool open_{};
    bool draining_{};
    ConfigOption option_{ConfigOption::AudioCues};
    std::uint16_t previous_buttons_{};
    std::uint16_t drain_buttons_{};
    Clock::time_point drain_deadline_{};
};

}
