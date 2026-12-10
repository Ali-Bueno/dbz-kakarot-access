#pragma once

#include "reader.h"

#include <functional>

namespace kakarot::native {

class CharacterMenus {
public:
    using Glyph = std::function<std::string(const ReadContext&, std::string_view)>;

    using Message = std::function<std::optional<std::string>(std::string_view id)>;

    explicit CharacterMenus(Glyph glyph = {}, Message message = {})
        : glyph_(std::move(glyph)), message_(std::move(message)) {}
    Focus skill_custom(const ReadContext& context);
    Focus skill_tree(const ReadContext& context);
    // "Zoomed in" / "zoomed out" when the skill tree's zoom has just changed.
    std::string tree_zoom(const ReadContext& context, bool tree_open);
    Focus status(const ReadContext& context);
    Focus roster(const ReadContext& context);
    Focus party(const ReadContext& context);
    std::string status_step(const ReadContext& context, int direction);
    void set_foreground(const Focus& focus);
    void reset();

private:
    void clear_party();
    void clear_palette();
    std::string button(const ReadContext& context, const ObjectRef& icon);

    Glyph glyph_;
    Message message_;
    std::optional<bool> tree_zoomed_out_;
    ObjectRef foreground_;
    ObjectRef status_owner_;
    std::size_t stat_block_{};

    ObjectRef party_owner_;
    std::optional<std::int32_t> party_index_;
    std::optional<bool> roster_side_;
    std::optional<bool> party_pending_;
    Clock::time_point party_since_{};

    ObjectRef palette_owner_;
    ObjectRef palette_list_;
    std::optional<std::int32_t> palette_list_index_;
    std::optional<std::size_t> palette_slot_;
    std::optional<std::size_t> palette_settling_;
    unsigned palette_polls_{};
    bool palette_assigning_{};
    bool palette_ready_{};
    std::string palette_group_;
    std::optional<std::size_t> palette_crossing_;
};

}
