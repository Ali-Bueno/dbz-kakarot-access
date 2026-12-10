#include "inventory.h"
#include "keyhelp.h"

#include <algorithm>
#include <cstring>

namespace kakarot::native {
namespace {

struct InventoryLayout {
    std::uint32_t list, selection, records, main_text, tab_title, detail_title;
    // Detail panes in spoken order: what the item does first, then where to get
    // it, then its price. Painted as: status/info caption and value, flavour
    // text, food effect/location caption and value, price.
    std::array<std::uint32_t, 6> detail;
};

constexpr InventoryLayout original_inventory{
    0x3e8, 0x618, 0x3f0, 0x4f0, 0x3b0, 0x540,
    {0x558, 0x550, 0x560, 0x528, 0x530, 0x548}
};
// HD's category commit (0x1e3ffb0), list painter (0x1e79350) and detail
// painter (0x1e52930) establish these members independently of Original.
constexpr InventoryLayout hd_inventory{
    0x420, 0x650, 0x428, 0x530, 0x3e8, 0x578,
    {0x590, 0x588, 0x598, 0x560, 0x568, 0x580}
};

struct DisplaySelection {
    NameId painted_item;
    std::int32_t selected_tab;
    std::int32_t applied_tab;
};

struct DisplayItem {
    NameId name;
    std::int32_t flags;
    std::uint8_t type;
    std::array<std::byte, 3> padding1;
    UnrealArray label;
    std::array<std::byte, 64> values;
    std::int32_t quantity;
    std::byte padding2;
    std::uint8_t show_quantity;
    std::array<std::byte, 2> padding3;
};
static_assert(sizeof(DisplayItem) == 0x68);
static_assert(offsetof(DisplayItem, type) == 0xc);
static_assert(offsetof(DisplayItem, label) == 0x10);
static_assert(offsetof(DisplayItem, quantity) == 0x60);
static_assert(offsetof(DisplayItem, show_quantity) == 0x65);

struct DisplayItems {
    UnrealArray visible;
    std::int32_t selected;
};

bool valid_string(const UnrealArray& string)
{
    return string.data >= 0x10000 && string.data % 8 == 0 && string.count >= 2 &&
        string.count <= 1024 && string.capacity >= string.count && string.capacity <= 4096;
}

std::string paint_text(Ui& ui, const ObjectRef& owner, std::uint32_t offset,
                       std::uint32_t main_text)
{
    const auto wrapper = ui.capture(ui.raw<std::uintptr_t>(owner, offset).value_or(0));
    if (!ui.rendered(wrapper)) return {};
    const auto text = ui.capture(ui.raw<std::uintptr_t>(wrapper, main_text).value_or(0));
    if (ui.kind(text) != "CFUIMultiLineTextBox" || !ui.rendered(text)) return {};
    return ui.property_text(text, "Text");
}

// EWishSelectState: choosing among the wish slots, or picking a wish from the list.
constexpr std::int64_t wish_picking = 2;
// EDragonBallBtnWishState: every slot is filled and the summon button can be reached.
constexpr std::int64_t summon_available = 3;

Focus wish_list(const ReadContext& context, const ObjectRef& host)
{
    auto& ui = context.ui;
    const auto list = ui.child(host, "UICmn00MenuList");
    Focus focus{host};
    const auto index = ui.cursor(list, "GetSelectValue");
    if (!index || *index < 0) return focus;
    const auto row = ui.list_plate(list, *index);
    focus.item = ui.first_text(row, {"TxtName", "Txt_List"});
    if (focus.item.empty()) return focus;
    focus.screen = phrase({context.language.start_list(1), ui.first_text(list, {"TxtTitle"})});
    focus.value = ui.first_text(row, {"TxtNum", "Txt_Num"});
    // The game refuses a one-time wish it already granted and marks it with this icon.
    if (ui.rendered(ui.child(row, "WL_Icon_ClearS")))
        focus.value = phrase({focus.value, context.language.text("wish_granted")});
    focus.detail = ui.first_text(host, {"TexDetail"});
    focus.selection_key = "wish/" + std::to_string(*index);
    return focus;
}

Focus wish_slots(const ReadContext& context, const ObjectRef& host)
{
    auto& ui = context.ui;
    Focus focus{host};
    const auto screen = phrase({context.language.start_list(1), ui.first_text(host, {"Txt_Title"})});
    const auto button = ui.child(host, "Start_Db_Btn_Wish");
    const auto summon = ui.first_text(button, {"Txt_Btn_Wish"});
    std::vector<std::string> wishes;
    std::optional<std::size_t> selected;
    for (const auto& bar : ui.children(host, "DragonBallMenuBarList")) {
        auto wish = ui.first_text(bar, {"TexWish"});
        if (wish.empty()) continue;
        if (ui.rendered(ui.child(bar, "Pnl_Curs_All"))) selected = wishes.size();
        wishes.push_back(std::move(wish));
    }
    if (!summon.empty() && ui.rendered(ui.child(button, "Pnl_Curs_All"))) {
        focus.screen = screen;
        focus.item = summon;
        for (const auto& wish : wishes) focus.detail = phrase({focus.detail, wish});
        focus.selection_key = "summon";
        return focus;
    }
    if (!selected) return focus;
    focus.screen = screen;
    focus.item = wishes[*selected];
    if (wishes.size() > 1)
        focus.value = format(context.language.text("gauge_fmt"),
                             {std::to_string(*selected + 1), std::to_string(wishes.size())});
    focus.detail = ui.first_text(host, {"TexDetail"});
    if (!summon.empty() && ui.integer(button, "MyDragonBallBtnWishState") == summon_available)
        focus.detail = phrase({focus.detail, format(context.language.text("wish_ready"), {summon})});
    focus.selection_key = "slot/" + std::to_string(*selected);
    return focus;
}

// Each supported Shipping executable is matched by hash at startup. Read
// the committed copy used for the selected tab's displayed rows.
Focus display_items(const ReadContext& context, Unreal421& engine, const ObjectRef& host,
                    const ObjectRef& list, const InventoryLayout& layout)
{
    auto& ui = context.ui;
    Focus focus{host};
    if (!list || ui.raw<std::uintptr_t>(host, layout.list) != list.address) return focus;
    const auto selection = ui.raw<DisplaySelection>(host, layout.selection);
    const auto header = ui.raw<DisplayItems>(list, layout.records);
    if (!selection || !header || selection->selected_tab < 0 || selection->selected_tab > 4 ||
        selection->selected_tab != selection->applied_tab) return focus;
    const auto& records = header->visible;
    if (records.data < 0x10000 || records.data % 8 != 0 || records.count < 1 ||
        records.count > 4096 || records.capacity < records.count || records.capacity > 8192 ||
        header->selected < 0 || header->selected >= records.count) return focus;
    const auto selected = records.data + std::uintptr_t(header->selected) * sizeof(DisplayItem);
    const auto item = read<DisplayItem>(selected);
    if (!item || !valid_string(item->label) || item->show_quantity > 1) return focus;
    const bool has_quantity = item->type != 0 && item->show_quantity == 1;
    if (has_quantity && (item->quantity < 0 || item->quantity > 1'000'000'000)) return focus;
    auto label = engine.string_at(selected + offsetof(DisplayItem, label));
    if (label.empty() || label.find('\0') != std::string::npos) return focus;

    const auto tab = paint_text(ui, list, layout.tab_title, layout.main_text);
    std::string detail;
    if (item->type && selection->painted_item.index == item->name.index &&
        selection->painted_item.number == item->name.number &&
        speak_text(paint_text(ui, host, layout.detail_title, layout.main_text)) == speak_text(label)) {
        for (const auto offset : layout.detail) {
            detail = phrase({detail, paint_text(ui, host, offset, layout.main_text)});
        }
    }

    const auto selection_after = ui.raw<DisplaySelection>(host, layout.selection);
    const auto header_after = ui.raw<DisplayItems>(list, layout.records);
    const auto item_after = read<DisplayItem>(selected);
    if (!selection_after || !header_after || !item_after ||
        std::memcmp(&*selection, &*selection_after, sizeof(DisplaySelection)) != 0 ||
        std::memcmp(&header->visible, &header_after->visible, sizeof(UnrealArray)) != 0 ||
        header->selected != header_after->selected ||
        std::memcmp(&*item, &*item_after, sizeof(DisplayItem)) != 0 ||
        ui.raw<std::uintptr_t>(host, layout.list) != list.address ||
        engine.string_at(selected + offsetof(DisplayItem, label)) != label) return focus;

    focus.screen = phrase({context.language.start_list(2), tab});
    focus.item = std::move(label);
    if (has_quantity) focus.value = std::to_string(item->quantity);
    focus.detail = std::move(detail);
    focus.selection_key = std::to_string(selection->selected_tab) + "/" +
        std::to_string(header->selected) + "/" + std::to_string(item->name.index) + "/" +
        std::to_string(item->name.number);
    return focus;
}

std::string format_level(std::string text, std::string_view old_level, std::string_view new_level)
{
    if (const auto first = text.find("%s"); first != std::string::npos) {
        text.replace(first, 2, old_level);
        if (const auto second = text.find("%s", first + old_level.size()); second != std::string::npos)
            text.replace(second, 2, new_level);
        return text;
    }
    return phrase({old_level, new_level});
}

}

Focus Inventory::items(const ReadContext& context)
{
    auto& ui = context.ui;
    const auto host = ui.first_on_screen("Start_Item_C");
    if (!host) return {};
    const auto list = ui.child(host, "Xmenu_List00");
    return display_items(context, engine_, host, list, ui.hd() ? hd_inventory : original_inventory);
}

Focus Inventory::use_item(const ReadContext& context)
{
    auto& ui = context.ui;
    const auto host = ui.first_on_screen("Start_Item_C");
    if (!host) return {};
    // The picker frames the target card with Pnl_Curs; food that feeds the
    // whole party frames every card at once.
    std::vector<ObjectRef> cards, marked;
    for (const auto& row : ui.children(host, "WL_Start_Party_Bars")) {
        if (!ui.rendered(row) || ui.visible_text(ui.child(row, "Txt_Name")).empty()) continue;
        cards.push_back(row);
        if (ui.rendered(ui.child(row, "Pnl_Curs"))) marked.push_back(row);
    }
    if (marked.empty()) return {};
    const auto& language = context.language;
    const auto pair = [&](std::string text, std::string_view key) {
        // "24511322/30952416" and "30952417 → 30952470" both read as two numbers.
        for (const std::string_view separator : {"/", "\xe2\x86\x92"}) {
            const auto at = text.find(separator);
            if (at == std::string::npos) continue;
            auto first = speak_text(std::string_view(text).substr(0, at));
            auto second = speak_text(std::string_view(text).substr(at + separator.size()));
            return format_level(language.text(key), first, second);
        }
        return speak_text(text);
    };
    const auto meter = [&](const ObjectRef& card, std::string_view label, std::string_view now,
                           std::string_view preview) {
        if (auto text = ui.visible_text(ui.child(card, now)); !text.empty())
            return phrase({language.text(label), pair(std::move(text), "gauge_fmt")});
        if (auto text = ui.visible_text(ui.child(card, preview)); !text.empty())
            return phrase({language.text(label), pair(std::move(text), "value_change")});
        return std::string{};
    };
    if (marked.size() > 1) {
        if (marked.size() != cards.size()) return {};
        std::string names;
        for (const auto& card : cards) names = phrase({names, ui.visible_text(ui.child(card, "Txt_Name"))});
        return Focus{host, language.text("itemuse_prompt"), format_level(language.text("itemuse_party"), names, {}),
                     {}, {}, {}, "party"};
    }
    const auto& card = marked.front();
    const auto name = ui.visible_text(ui.child(card, "Txt_Name"));
    const auto level = ui.visible_text(ui.child(card, "Txt_Lv"));
    const auto next = ui.first_text(card, {"Txt_Lv02"});
    const auto preview = !level.empty() && !next.empty()
        ? format_level(language.text("itemuse_levelup"), level, next) : level;
    return Focus{host, language.text("itemuse_prompt"),
                 phrase({name, preview, meter(card, "status_hp", "Txt_Num_Hp", "Txt_Num_Hp01"),
                         meter(card, "status_ki", "Txt_Num_Sp", "Txt_Num_Sp01")}),
                 {}, {}, {}, name};
}

Focus Inventory::dragon_balls(const ReadContext& context)
{
    auto& ui = context.ui;
    const auto host = ui.first_on_screen("AT_UIStartDragonBallMenu");
    if (!host) return {};
    auto focus = ui.integer(host, "WishSelectState") == wish_picking
        ? wish_list(context, host) : wish_slots(context, host);
    if (!focus.item.empty()) return focus;
    // Without enough balls the screen shows only its status message.
    focus.item = ui.first_text(host, {"Txt_Msg00"});
    if (!focus.item.empty()) focus.screen = context.language.start_list(1);
    return focus;
}

Focus Inventory::palette(const ReadContext& context, OptionsMenus& options)
{
    auto& ui = context.ui;
    const auto host = ui.first_on_screen("Start_Item_Customize_C");
    if (!host || ui.visibility(host) != 0) return {};
    const auto path = ui.path(host);
    if (path.empty()) return Focus{host};
    std::vector<std::pair<std::string, ObjectRef>> rows;
    for (const auto& row : ui.instances("Start_Item_Bar_C")) {
        if (!ui.rendered(row)) continue;
        auto row_path = ui.path(row);
        if (!row_path.starts_with(path + '.') && !row_path.starts_with(path + ':')) continue;
        rows.emplace_back(std::move(row_path), row);
    }
    std::ranges::sort(rows, {}, &std::pair<std::string, ObjectRef>::first);
    const auto render = [&](const ObjectRef& row) {
        auto name = ui.first_text(row, {"Txt_List"});
        if (name.empty()) return name;
        if (name.find_first_not_of("-_ ") == std::string::npos || name == "—" || name == "–")
            name = context.language.text("empty_socket");
        const auto glyph = button_glyph(context, options, ui.child(row, "Xcmn_Btn_Plat"));
        return phrase({glyph.caption, name, ui.first_text(row, {"Txt_Num"})});
    };
    unsigned marked = 0;
    std::string selected;
    std::string summary;
    for (const auto& [name, row] : rows) {
        const auto text = render(row);
        if (text.empty()) continue;
        summary = phrase({summary, text});
        if (ui.rendered(ui.child(row, "Pnl_Curs_All"))) {
            selected = text;
            ++marked;
        }
    }
    if (summary.empty()) return Focus{host};
    return Focus{host, ui.first_text(host, {"Txt_Title"}), marked == 1 ? selected : summary,
                 {}, ui.first_text(host, {"Txt_Msg"})};
}

}
