#include "field_menu.h"

namespace kakarot::native {
namespace {

using namespace std::chrono_literals;
constexpr std::uint8_t community = 0;
constexpr std::uint8_t system = 6;
constexpr std::uint8_t community_board = 7;
constexpr std::uint8_t soul_emblems = 8;

std::optional<std::uint8_t> selected_section(Ui& ui, const ObjectRef& parent,
                                             std::string_view member, std::uint32_t cursor,
                                             bool require_rendered)
{
    const auto index = ui.raw<std::int32_t>(parent, cursor);
    if (!index || *index < 0) return {};
    const auto items = ui.children(parent, member);
    if (static_cast<std::size_t>(*index) >= items.size()) return {};
    const auto& item = items[*index];
    if (require_rendered && !ui.rendered(item)) return {};
    return ui.raw<std::uint8_t>(item, ui.hd() ? 0x43c : 0x404);
}

}

void FieldMenu::reset()
{
    *this = {};
}

std::optional<CommunityPage> FieldMenu::observe(const ReadContext& context,
                                                bool was_active, bool another_reader, bool back)
{
    auto& ui = context.ui;
    const auto now = context.now;
    if (back && was_active) back_at_ = now;
    if (another_reader) settling_ = 0;

    ObjectRef owner;
    for (const auto& candidate : ui.instances("Start_Top_C")) {
        if (ui.visibility(candidate) != 0 || !ui.rendered(candidate)) continue;
        owner = candidate;
        break;
    }
    std::optional<std::int32_t> depth;
    if (ui.hd()) {
        const auto root = ui.child(ui.root(UiRoot::MenuManager), "m_xRootMenu");
        const auto bound = ui.child(root, "m_UIStartTop");
        if (ui.rendered(bound)) {
            const auto phase = ui.raw<std::int32_t>(root, 0x130);
            if (phase == 10) {
                owner = bound;
                depth = 0;
            } else if (phase == 4 && bound == owner) {
                depth = 1;
            }
        }
    } else if (owner) {
        depth = ui.raw<std::int32_t>(owner, 0x4dc);
    }

    focus_ = {};
    if (!owner) {
        const auto entered = opened_ && now - community_at_ < 2s ? community_page_ : std::nullopt;
        opened_ = just_opened_ = was_submenu_ = false;
        settling_ = 0;
        community_page_.reset();
        return entered;
    }
    if (!opened_) just_opened_ = true;
    opened_ = true;
    focus_.owner = owner;
    const auto ring = selected_section(ui, owner, "UIStartTopList", ui.hd() ? 0x51c : 0x4e4, false);
    if (!ring) return {};
    const bool has_submenu = *ring == community || *ring == system;
    if (ui.hd() && has_submenu && !depth) return {};

    auto section = ring;
    bool submenu = false;
    if (depth == 0 && has_submenu) {
        if (*ring == system) {
            const auto selected = selected_section(ui, owner, "UIStartTopList06_Sub",
                                                   ui.hd() ? 0x524 : 0x4ec, ui.hd());
            if (selected) {
                section = selected;
                submenu = true;
            } else if (ui.hd()) {
                return {};
            }
        } else {
            const auto index = ui.raw<std::int32_t>(owner, ui.hd() ? 0x520 : 0x4e8);
            if (index && *index >= 0 && *index < 2) {
                section = *index == 0 ? community_board : soul_emblems;
                submenu = true;
            }
        }
    }
    if (!submenu && has_submenu && (was_submenu_ || another_reader || settling_ != 0) &&
        now - back_at_ > 1s && ++settling_ < 6)
        return {};
    settling_ = 0;
    was_submenu_ = submenu;
    focus_.screen = submenu ? context.language.start_list(*ring) : context.language.text("main_menu");
    focus_.item = context.language.start_list(*section);
    // Always let the committed submenu line arm its own destination. It
    // remains valid through the closing animation, which can repaint the ring.
    if (submenu && (*section == community_board || *section == soul_emblems)) {
        community_page_ = *section == community_board ? CommunityPage::Board : CommunityPage::Emblems;
        community_at_ = now;
    }
    return {};
}

}
