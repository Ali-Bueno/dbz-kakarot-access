#include "keyhelp.h"

#include <algorithm>

namespace kakarot::native {
namespace {

bool movement_texture(std::string_view name)
{
    return name == "Btn_Key_Ud" || name == "Btn_Key_Lr" || name == "Btn_Key_All" ||
           name.starts_with("Stk_");
}

// The key-help textures carry PlayStation names whatever pad is shown; speak
// them with the same Xbox-style names as every other button in the mod.
std::string_view glyph_button(std::string_view texture)
{
    static constexpr std::pair<std::string_view, std::string_view> names[]{
        {"Btn_L1", "LB"}, {"Btn_R1", "RB"}, {"Btn_L2", "LT"}, {"Btn_R2", "RT"}, {"Btn_L3", "L3"},
        {"Btn_R3", "R3"}, {"Btn_Options", "Start"}, {"Btn_Pad", "Back"},
    };
    for (const auto& [name, token] : names)
        if (name == texture) return token;
    return {};
}

std::string_view pad_button(std::int64_t value)
{
    static constexpr std::array<std::string_view, 21> by_slot{
        "B", "A", "X", "Y", "RB", "RT", "R3", "LB", "LT", "L3", {},
        "Left", "Up", "Right", "Down", {}, {}, {}, {}, "Start", "Back",
    };
    if (value < 0 || static_cast<std::size_t>(value) >= by_slot.size()) return {};
    return by_slot[value];
}

}

ButtonGlyph button_glyph(const ReadContext& context, OptionsMenus& options, const ObjectRef& glyph)
{
    auto& ui = context.ui;
    if (!ui.rendered(glyph)) return {};
    std::string caption;
    bool only_movement = true;
    bool has_texture = false;
    for (unsigned i = 0; i < 4; ++i) {
        const auto texture = ui.texture(ui.child(glyph, "Dmy_Btn_0" + std::to_string(i)));
        if (texture.empty()) continue;
        has_texture = true;
        const bool movement = movement_texture(texture);
        only_movement = only_movement && movement;
        const auto pad = glyph_button(texture);
        auto text = pad.empty() ? context.language.keyhelp(texture) : context.language.button(pad);
        if (text.empty() && movement) text = options.glyph(context, texture);
        if (text.empty()) continue;
        if (!caption.empty()) caption += context.language.text("combo_join");
        caption += text;
    }
    const bool navigation = has_texture && only_movement;
    if (!caption.empty()) return {std::move(caption), navigation};

    for (const auto& slot : ui.names(glyph, "CurrentDynamicAssignInputControllerId")) {
        if (auto bound = options.glyph(context, slot); !bound.empty())
            return {std::move(bound), navigation};
    }
    const auto action = ui.property_text(glyph, "CurrentActionID");
    if (!action.empty() && action != "None") {
        if (auto bound = options.glyph(context, action); !bound.empty())
            return {std::move(bound), navigation};
    }
    for (const auto list : {"KeyIdsForPad", "CurrentKeyIds"}) {
        for (const auto id : ui.integers(glyph, list)) {
            if (const auto token = pad_button(id); !token.empty())
                return {context.language.button(token), navigation || (id >= 11 && id <= 14)};
        }
    }
    return {{}, navigation};
}

std::vector<KeyHelp::Row> KeyHelp::rows(Ui& ui)
{
    for (const auto& bar : ui.instances("Xcmn_Keyhelp_C")) {
        if (!ui.rendered(bar) || !ui.path(bar).starts_with("/Engine/Transient")) continue;
        std::vector<Row> result;
        for (unsigned i = 1; i <= 9; ++i) {
            const auto suffix = "0" + std::to_string(i);
            const auto label = ui.child(bar, "Txt_Keyhelp_" + suffix);
            auto text = ui.visible_text(label);
            if (text.empty()) continue;
            result.push_back({label, ui.child(bar, "Xcmn_Btn_Plat_" + suffix), std::move(text)});
        }
        if (!result.empty()) return result;
    }
    return {};
}

bool KeyHelp::shows(Ui& ui, std::string_view label)
{
    const auto entries = rows(ui);
    return !label.empty() && std::ranges::find(entries, label, &Row::text) != entries.end();
}

std::string KeyHelp::describe(const ReadContext& context, OptionsMenus& options,
                              const std::vector<Row>& entries, bool include_movement)
{
    struct Placed {
        float x;
        std::string text;
    };
    std::vector<Placed> lines;
    bool all_placed = true;
    for (const auto& row : entries) {
        const auto glyph = button_glyph(context, options, row.glyph);
        if (!include_movement && glyph.movement) continue;
        auto point = context.ui.canvas_position(row.glyph);
        if (!point) point = context.ui.canvas_position(row.label);
        all_placed = all_placed && point.has_value();
        const auto text = glyph.caption.empty() ? row.text : glyph.caption + ": " + row.text;
        lines.push_back({point ? (*point)[0] : 0.0f, text});
    }
    if (all_placed)
        std::stable_sort(lines.begin(), lines.end(), [](const auto& a, const auto& b) { return a.x < b.x; });
    std::string result;
    for (const auto& line : lines) result = phrase({result, line.text});
    return options.format_markup(context, result);
}

std::string KeyHelp::read(const ReadContext& context, OptionsMenus& options)
{
    auto text = describe(context, options, rows(context.ui), true);
    return text.empty() ? context.language.text("no_keyhelp") : std::move(text);
}

std::string KeyHelp::observe(const ReadContext& context, OptionsMenus& options, std::string_view screen)
{
    using namespace std::chrono_literals;
    if (screen != screen_) {
        reset();
        screen_ = screen;
    }
    if (screen_.empty() || context.now < next_) return {};
    next_ = context.now + 400ms;
    const auto entries = rows(context.ui);
    std::string signature;
    for (const auto& row : entries) {
        signature += row.text;
        signature += '\n';
    }
    if (signature.empty() || signature == spoken_) {
        candidate_.clear();
        return {};
    }
    if (signature != candidate_) {
        candidate_ = std::move(signature);
        return {};
    }
    spoken_ = std::move(signature);
    auto text = describe(context, options, entries, screen_ == "map");
    if (text.empty()) return {};
    std::erase_if(recent_, [&](const auto& line) { return context.now - line.second >= 30s; });
    if (recent_.contains(text)) return {};
    recent_.emplace(text, context.now);
    return text;
}

void KeyHelp::reset()
{
    screen_.clear();
    candidate_.clear();
    spoken_.clear();
    next_ = {};
}

}
