#pragma once

#include "options_menus.h"

namespace kakarot::native {

struct ButtonGlyph {
    std::string caption;
    bool movement{};
};

ButtonGlyph button_glyph(const ReadContext& context, OptionsMenus& options, const ObjectRef& glyph);

class KeyHelp {
public:
    std::string read(const ReadContext& context, OptionsMenus& options);
    std::string observe(const ReadContext& context, OptionsMenus& options, std::string_view screen);
    void reset();
    // The button-help bar shows this label.
    static bool shows(Ui& ui, std::string_view label);

private:
    struct Row {
        ObjectRef label;
        ObjectRef glyph;
        std::string text;
    };
    static std::vector<Row> rows(Ui& ui);
    static std::string describe(const ReadContext& context, OptionsMenus& options,
                                const std::vector<Row>& rows, bool include_movement);

    std::string screen_;
    std::string candidate_;
    std::string spoken_;
    Clock::time_point next_{};
    std::unordered_map<std::string, Clock::time_point> recent_;
};

}
