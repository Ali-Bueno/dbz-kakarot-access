#include "options_menus.h"

#include <algorithm>
#include <charconv>

namespace kakarot::native {
namespace {
using namespace std::chrono_literals;

constexpr std::string_view controller_slot = "Controller_Btn_";
constexpr std::pair<std::string_view, std::string_view> pad_keys[] = {
    {"Gamepad_FaceButton_Bottom", "A"}, {"Gamepad_FaceButton_Right", "B"},
    {"Gamepad_FaceButton_Left", "X"}, {"Gamepad_FaceButton_Top", "Y"},
    {"Gamepad_LeftShoulder", "LB"}, {"Gamepad_RightShoulder", "RB"},
    {"Gamepad_LeftTrigger", "LT"}, {"Gamepad_RightTrigger", "RT"},
    {"Gamepad_LeftThumbstick", "L3"}, {"Gamepad_RightThumbstick", "R3"},
    {"Gamepad_Special_Right", "Start"}, {"Gamepad_Special_Left", "Back"},
};

std::string_view physical_token(std::string_view key)
{
    for (const auto& [name, token] : pad_keys)
        if (name == key) return token;
    return {};
}

std::string_view slot_token(std::string_view id)
{
    if (id.starts_with("KeyConfig_")) id.remove_prefix(10);
    if (id.starts_with(controller_slot)) return id.substr(controller_slot.size());
    return {};
}

bool visible_root(Ui& ui, const ObjectRef& widget)
{
    return ui.rendered(widget) && ui.in_viewport(widget) != false;
}

ObjectRef painted_child(Ui& ui, const ObjectRef& owner, std::initializer_list<std::string_view> names)
{
    for (const auto name : names) {
        auto node = ui.child(owner, name);
        if (ui.rendered(node)) return node;
    }
    return {};
}

std::string line(Ui& ui, const ObjectRef& owner, std::initializer_list<std::string_view> names)
{
    for (const auto name : names) {
        const auto node = ui.child(owner, name);
        if (!ui.rendered(node)) continue;
        auto text = ui.active_text(node);
        if (!text.empty()) return text;
    }
    return {};
}

bool confirming(Ui& ui, const ObjectRef& host)
{
    // The agreement stays drawn but non-interactive while Options is in use; only Visible means open.
    const auto agreement = ui.child(host, "AgreementDialog");
    if (visible_root(ui, agreement) && ui.visibility(agreement) == 0) return true;
    const auto windows = ui.root(UiRoot::Windows);
    for (const auto member : {"SystemWindowCore", "GameWindowCore", "NumberWindowCore"}) {
        const auto window = ui.child(windows, member);
        if (!visible_root(ui, window) || ui.visibility(window) != 0) continue;
        if (std::string_view(member) == "NumberWindowCore") return true;
        for (const auto array : {"WL_TextPlateCtn", "UIChoice_List"}) {
            // Pooled rows stay rendered when unused; a live choice has a label.
            for (const auto& choice : ui.children(window, array))
                if (ui.rendered(choice) && !ui.first_text(choice, {"Txt_Choice", "ChoiceTxt"}).empty())
                    return true;
        }
    }
    return false;
}

std::vector<ObjectRef> option_rows(Ui& ui, const ObjectRef& host)
{
    const auto list = ui.child(host, "UIXlistOption");
    auto rows = ui.children(list, "ListPlateCtn");
    if (!rows.empty()) return rows;

    const auto host_path = ui.path(host);
    if (host_path.empty()) return {};
    for (const auto& row : ui.instances("Xlist_Bar03_C")) {
        if (!ui.rendered(row)) continue;
        const auto path = ui.path(row);
        if (path.starts_with(host_path + ".") || path.starts_with(host_path + ":")) rows.push_back(row);
    }
    std::ranges::sort(rows, [&ui](const auto& left, const auto& right) {
        return ui.path(left) < ui.path(right);
    });
    return rows;
}

ObjectRef chosen_row(Ui& ui, const std::vector<ObjectRef>& rows)
{
    for (const auto& row : rows)
        if (ui.rendered(row) && painted_child(ui, row, {"Ins_Cursor_Fad", "CursorFade"})) return row;
    return {};
}

std::string keyhelp_detail(Ui& ui)
{
    for (const auto& bar : ui.instances("Xcmn_Keyhelp_C")) {
        if (!ui.rendered(bar) || ui.path(bar).find("/Engine/Transient") == std::string::npos) continue;
        auto text = line(ui, bar, {"Txt_Helpmsg_Main", "WL_Txt_Helpmsg_Main"});
        if (!text.empty()) return text;
    }
    return {};
}

std::string volume(Ui& ui, const ObjectRef& gauge)
{
    constexpr unsigned segment_count = 20;
    unsigned on = 0;
    for (unsigned i = 0; i < segment_count; ++i) {
        std::string name = "Ins_System_On";
        if (i < 10) name += '0';
        name += std::to_string(i);
        const auto segment = ui.child(gauge, name);
        if (!ui.live(segment)) return {};
        if (ui.rendered(segment)) ++on;
    }
    return std::to_string(on * 100 / segment_count) + '%';
}

std::string_view attribute(std::string_view markup, std::string_view name)
{
    for (auto offset = markup.find(name); offset != std::string_view::npos;
         offset = markup.find(name, offset + name.size())) {
        if (offset > 0 && markup[offset - 1] != ' ' && markup[offset - 1] != '\t') continue;
        auto value = markup.substr(offset + name.size());
        const auto opening = value.find_first_not_of(" \t");
        if (opening == std::string_view::npos || value[opening] != '=') continue;
        value.remove_prefix(opening + 1);
        const auto quote = value.find_first_not_of(" \t");
        if (quote == std::string_view::npos || (value[quote] != '"' && value[quote] != '\'')) continue;
        const auto closing = value.find(value[quote], quote + 1);
        if (closing != std::string_view::npos) return value.substr(quote + 1, closing - quote - 1);
    }
    return {};
}

std::string_view icon_id(std::string_view markup)
{
    const auto at = markup.find("<inputicon");
    if (at == std::string_view::npos) return {};
    const auto tag = markup.substr(at, markup.find('>', at) - at);
    auto id = attribute(tag, "KeyConfigId");
    return id.empty() ? attribute(tag, "id") : id;
}

std::string read_field_text(Unreal421& engine, std::uintptr_t address, const Field& field)
{
    if (field.kind == "StrProperty" && field.size == sizeof(UnrealArray))
        return engine.string_at(address + field.offset);
    if (field.kind == "NameProperty" && field.size == sizeof(NameId)) {
        if (auto id = read<NameId>(address + field.offset)) return engine.name(*id);
    }
    return {};
}

std::optional<unsigned> numbered_button(std::string_view icon)
{
    if (!icon.starts_with("Btn")) return std::nullopt;
    icon.remove_prefix(3);
    if (icon.starts_with('_')) icon.remove_prefix(1);
    if (icon.empty()) return std::nullopt;
    unsigned number = 0;
    const auto end = icon.data() + icon.size();
    const auto parsed = std::from_chars(icon.data(), end, number);
    return parsed.ec == std::errc{} && parsed.ptr == end && number < 4
        ? std::optional{number} : std::nullopt;
}

}

Focus OptionsMenus::options(const ReadContext& context)
{
    if (context.transition) {
        options_owner_ = {};
        return {};
    }
    auto& ui = context.ui;
    ObjectRef host;
    for (const auto& candidate : ui.instances("Start_Option_C")) {
        if (visible_root(ui, candidate) && ui.visibility(candidate) == 0) {
            host = candidate;
            break;
        }
    }
    if (host != options_owner_) {
        options_owner_ = host;
        overflow_polls_ = 0;
        overflow_hint_.clear();
        overflow_tab_.clear();
        icon_asset_ = {};
        next_icons_ = {};
        next_pending_ = {};
    }
    if (!host || confirming(ui, host)) {
        overflow_polls_ = 0;
        return {};
    }

    Focus focus{host};
    const auto rows = option_rows(ui, host);
    if (rows.empty()) return focus;
    auto tab = line(ui, host, {"Txt_Title_Steam", "TextBox_Category", "Txt_Title", "TextBox_Title"});
    if (tab.empty()) tab = context.language.header(3);
    const auto detail = keyhelp_detail(ui);
    const auto row = chosen_row(ui, rows);
    std::string save;
    if (row) {
        overflow_polls_ = 0;
        focus.item = line(ui, row, {"Txt_List", "ListText"});
        // The last pooled slot duplicates the previous row when its overflow
        // action is highlighted. A real last selection has its own label.
        if (rows.size() > 1 && row == rows.back() && !focus.item.empty() &&
            focus.item == line(ui, rows[rows.size() - 2], {"Txt_List", "ListText"})) {
            save = line(ui, row, {"Txt_Enter", "EnterText"});
            if (save.empty()) save = context.language.text("save_changes");
        }
    } else if (!detail.empty()) {
        if (overflow_tab_ != tab || overflow_hint_ != detail) overflow_polls_ = 0;
        overflow_tab_ = tab;
        overflow_hint_ = detail;
        if (overflow_polls_ < 2) ++overflow_polls_;
        if (overflow_polls_ >= 2) {
            for (const auto& candidate : rows) {
                if (!ui.rendered(candidate)) continue;
                save = line(ui, candidate, {"Txt_Enter", "EnterText"});
                if (!save.empty()) break;
            }
        }
    } else {
        overflow_polls_ = 0;
    }

    if (!save.empty()) {
        focus.screen = std::move(tab);
        focus.item = std::move(save);
        focus.selection_key = "save_changes";
        focus.detail = detail;
        return focus;
    }
    if (!row || focus.item.empty()) return Focus{host};

    const auto mode = painted_child(ui, row, {"Txt_Mode", "ModeText"});
    const auto rich = painted_child(ui, mode, {"ExMainTxt"});
    if (rich) {
        const auto markup = ui.property_text(rich, "Text");
        if (const auto id = icon_id(markup); !id.empty()) focus.value = binding(context, id);
    }
    if (focus.value.empty()) {
        if (const auto gauge = painted_child(ui, row, {"Xlist_Bar_03_Gauge", "Bar03Gauge"})) {
            focus.value = volume(ui, gauge);
        } else if (painted_child(ui, row, {"Xmenu_Arrow01_L", "ArrowLeft", "Xmenu_Arrow01_R", "ArrowRight"})) {
            focus.value = line(ui, row, {"Txt_Mode", "ModeText", "Txt_Mode_Scroll", "ModeTextScroll"});
        }
    }
    focus.screen = std::move(tab);
    focus.detail = detail;
    focus.selection_key = std::to_string(row.generation);
    return focus;
}

Focus OptionsMenus::tutorials(const ReadContext& context)
{
    if (context.transition) return {};
    auto& ui = context.ui;
    const auto host = ui.first_on_screen("AT_UIStartTips");
    if (!visible_root(ui, host) || confirming(ui, host)) return {};
    const auto book = ui.first_on_screen("Tips_C");
    if (visible_root(ui, book)) return {};
    Focus focus{host};
    const auto list = ui.child(host, "UIXlistTutorial");
    const auto row = chosen_row(ui, ui.children(list, "ListPlateCtn"));
    // Claim only on readable text: HD leaves the closed list's window in the viewport, and an
    // empty claim here silenced the pause menu underneath (2026-12-05).
    if (!row) return {};

    focus.item = line(ui, row, {"Txt_List", "ListText"});
    if (focus.item.empty()) return {};
    const auto category = line(ui, host, {"TextBox_Category"});
    focus.screen = phrase({context.language.start_list(12), category});
    focus.selection_key = std::to_string(row.generation);
    return focus;
}

Focus OptionsMenus::tips(const ReadContext& context)
{
    auto& ui = context.ui;
    auto host = ui.first_on_screen("Tips_C");
    if (!visible_root(ui, host)) host = {};
    if (host != tip_owner_) {
        tip_owner_ = host;
        tip_content_.clear();
        tip_polls_ = 0;
    }
    if (!host) return {};
    const auto waiting = [&]() {
        tip_content_.clear();
        tip_polls_ = 0;
        return Focus{host};
    };

    std::array<ObjectRef, 2> windows{ui.child(host, "Tips_Win00"), ui.child(host, "Tips_Win01")};
    if (!windows[0] || !windows[1]) {
        const auto native_windows = ui.children(host, "UITipsWin_List");
        if (native_windows.size() == 2) std::copy(native_windows.begin(), native_windows.end(), windows.begin());
    }
    // Front window index: UAT_UITips @0x420 on Original, +0x38 on HD like every other widget field.
    // HD keeps the previous page's window drawn AND titled after a page turn, so this index is the
    // only way to tell the pages apart there; trust it only when it names a drawn, titled window.
    const auto front = ui.raw<std::int32_t>(host, ui.hd() ? 0x458 : 0x420);
    ObjectRef window;
    if (front && *front >= 0 && *front < 2 &&
        (!ui.hd() || (ui.rendered(windows[static_cast<unsigned>(*front)]) &&
                      !line(ui, windows[static_cast<unsigned>(*front)], {"TextBox_Title", "Txt_Title"}).empty()))) {
        window = windows[static_cast<unsigned>(*front)];
    } else {
        // HD keeps the back window drawn too, empty: only a titled one counts.
        for (const auto& candidate : windows) {
            if (!ui.rendered(candidate) || line(ui, candidate, {"TextBox_Title", "Txt_Title"}).empty()) continue;
            if (window) return waiting();
            window = candidate;
        }
    }
    if (!ui.rendered(window)) return waiting();

    Focus focus{host};
    // The HD title-screen notices name their texts by the Blueprint widget
    // names only (Txt_Title, Txt_Subtitle, Txt_Detail00).
    focus.screen = line(ui, window, {"TextBox_Title", "Txt_Title"});
    const auto subtitle = line(ui, window, {"TextBox_SubTitle", "Txt_Subtitle"});
    auto page = line(ui, window, {"TextBox_Page", "Txt_Page"});
    if (!ui.hd() && !page.empty()) {
        if (const auto current = ui.raw<std::int32_t>(host, 0x424)) {
            const auto end = page.data() + page.size();
            int number = 0;
            const auto parsed = std::from_chars(page.data(), end, number);
            if (parsed.ec != std::errc{} || number <= 0 || number - 1 != *current) page.clear();
        }
    }
    focus.item = phrase({subtitle, page});
    focus.selection_key = std::to_string(window.generation) + ":" + focus.item;
    if (painted_child(ui, window, {"Canvas_KeyTips"})) {
        constexpr std::string_view items[] = {
            "Tips_List00_L00_00", "Tips_List00_L00_01", "Tips_List00_L00_02",
            "Tips_List00_L01_00", "Tips_List00_L01_01", "Tips_List00_L01_02",
            "Tips_List00_R00_00", "Tips_List00_R00_01", "Tips_List00_R00_02",
            "Tips_List00_R01_00", "Tips_List00_R01_02", "Tips_List00_R01_03",
        };
        for (const auto item : items) {
            const auto row = ui.child(window, item);
            if (!ui.rendered(row)) continue;
            const auto label = line(ui, row, {"Txt_Detail"});
            const auto key = line(ui, row, {"Txt_Btn"});
            if (!label.empty()) focus.detail = phrase({focus.detail, label, key});
        }
        focus.controls = focus.detail;
    } else {
        constexpr std::pair<std::string_view, std::string_view> layouts[] = {
            {"Canvas_TextOnly", "TextBox_TextOnly"},
            {"Canvas_TextAndImage", "TextBox_TextAndImage"},
            {"Canvas_BNID", "TextBox_BNID"},
            {"Canvas_BigImage", "TextBox_Detail03"},
        };
        for (const auto& [canvas, member] : layouts) {
            if (!painted_child(ui, window, {canvas})) continue;
            focus.detail = line(ui, window, {member});
            break;
        }
        if (focus.detail.empty()) {
            for (const auto member : {"Txt_Detail00", "Txt_Detail01", "Txt_Detail02", "Txt_Detail03"})
                focus.detail = phrase({focus.detail, line(ui, window, {member})});
        }
    }
    if (focus.screen.empty() && focus.item.empty() && focus.detail.empty()) return waiting();
    auto content = focus.selection_key + '\n' + focus.screen + '\n' + focus.item + '\n' + focus.detail;
    if (content != tip_content_) {
        tip_content_ = std::move(content);
        tip_polls_ = 0;
    }
    if (tip_polls_ < 2) ++tip_polls_;
    return tip_polls_ == 2 ? focus : Focus{host};
}

void OptionsMenus::reset()
{
    options_owner_ = {};
    overflow_tab_.clear();
    overflow_hint_.clear();
    overflow_polls_ = 0;
    tip_owner_ = {};
    tip_content_.clear();
    tip_polls_ = 0;
    icon_asset_ = {};
    icons_.clear();
    action_buttons_.clear();
    indexed_buttons_ = {};
    pending_buttons_.clear();
    next_icons_ = {};
    next_pending_ = {};
}

std::string OptionsMenus::saved_key(const ReadContext& context, std::string_view member)
{
    if (!engine_ || context.transition) return {};
    auto& ui = context.ui;
    const auto save = ui.at_path(ui.root(UiRoot::GameInstance), {"SaveManager", "SaveSystem"});
    if (!engine_->live(save)) return {};
    const auto layout = engine_->field(engine_->capture(save.type), "InputAssign");
    if (!layout || layout->kind != "StructProperty" || layout->dimension != 1) return {};
    const auto type = engine_->capture(engine_->property_type(*layout));
    const auto key = engine_->field(type, member);
    if (!key || key->kind != "NameProperty" || key->dimension != 1 ||
        key->size > layout->size || key->offset > layout->size - key->size) return {};
    auto result = read_field_text(*engine_, save.address + layout->offset, *key);
    if (result == "None" || result == "Invalid") return {};
    return result;
}

void OptionsMenus::refresh_pending(const ReadContext& context)
{
    if (!engine_ || engine_->hd() || context.transition || context.now < next_pending_) return;
    next_pending_ = context.now + 300ms;
    pending_buttons_.clear();

    // Original executable only. The game's glyph resolver reads this map
    // (FUN_141a66300), and its save routine copies the controller assignments.
    constexpr std::uintptr_t map_offset = 0x569c3b0;
    constexpr std::uintptr_t stride = 0x18;
    const auto address = engine_->base() + map_offset;
    const auto entries = read<UnrealArray>(address);
    if (!entries || !entries->data || entries->count <= 0 || entries->count > 512 ||
        entries->capacity < entries->count) return;

    decltype(pending_buttons_) observed;
    for (std::int32_t i = 0; i < entries->count; ++i) {
        const auto item = read<std::array<NameId, 2>>(entries->data + std::uintptr_t(i) * stride);
        if (!item || (*item)[0].number || (*item)[1].number) continue;
        const auto key = engine_->name((*item)[0]);
        const auto token = slot_token(key);
        if (token.empty()) continue;
        if (std::ranges::none_of(pad_keys, [&](const auto& button) { return button.second == token; }))
            continue;
        const auto physical = physical_token(engine_->name((*item)[1]));
        if (physical.empty() || observed.contains(std::string(token)) ||
            std::ranges::any_of(observed, [&](const auto& pair) { return pair.second == physical; })) return;
        observed.emplace(token, physical);
    }
    if (observed.size() == std::size(pad_keys)) pending_buttons_ = std::move(observed);
}

std::string OptionsMenus::physical_button_token(const ReadContext& context, std::string_view slot)
{
    if (slot.empty()) return {};
    refresh_pending(context);
    if (!context.transition) {
        if (const auto pending = pending_buttons_.find(std::string(slot)); pending != pending_buttons_.end())
            return pending->second;
        const auto key = saved_key(context, std::string(controller_slot) + std::string(slot));
        if (const auto known = physical_token(key); !known.empty()) return std::string(known);
    }
    return std::string(slot);
}

void OptionsMenus::refresh_icons(const ReadContext& context)
{
    if (!engine_ || context.transition) return;
    if (icon_asset_ && engine_->live(icon_asset_)) return;
    if (context.now < next_icons_) return;
    next_icons_ = context.now + 5s;
    icon_asset_ = {};
    icons_.clear();
    action_buttons_.clear();
    indexed_buttons_ = {};
    const auto asset = context.ui.find("/Game/CFramework/DataAssets/CFTextIconData.CFTextIconData");
    if (!engine_->live(asset)) return;
    const auto list = engine_->field(engine_->capture(asset.type), "KeyConfigList");
    if (!list || list->kind != "ArrayProperty" || list->dimension != 1 ||
        list->size != sizeof(UnrealArray)) return;
    const auto entries = read<UnrealArray>(asset.address + list->offset);
    const auto inner = engine_->inner_property(*list);
    if (!entries || !entries->data || entries->count <= 0 || entries->count > 1024 ||
        entries->capacity < entries->count || !inner || inner->kind != "StructProperty" ||
        inner->dimension != 1 || inner->size == 0 || inner->size > 512) return;

    const auto row_type = engine_->capture(engine_->property_type(*inner));
    const auto find_member = [&](std::string_view name) {
        const auto field = engine_->field(row_type, name);
        if (!field || field->dimension != 1 || field->size > inner->size ||
            field->offset > inner->size - field->size) return std::optional<Field>{};
        return field;
    };
    const auto name = find_member("ConfigName");
    const auto icon = find_member("IconName");
    const auto action = find_member("DynamicAssignInputId");
    const auto controller = find_member("DynamicAssignInputControllerId");
    if (!name || !icon || !action || !controller) return;
    for (std::int32_t i = 0; i < entries->count; ++i) {
        const auto address = entries->data + std::uintptr_t(i) * inner->size;
        auto config = read_field_text(*engine_, address, *name);
        auto symbol = read_field_text(*engine_, address, *icon);
        auto dynamic = read_field_text(*engine_, address, *action);
        auto slot = read_field_text(*engine_, address, *controller);
        if (!slot.empty()) {
            if (!dynamic.empty()) action_buttons_.try_emplace(dynamic, slot);
            if (const auto j = numbered_button(symbol); j && indexed_buttons_[*j].empty())
                indexed_buttons_[*j] = slot;
        }
        if (!config.empty()) icons_.insert_or_assign(std::move(config),
            IconBinding{std::move(dynamic), std::move(slot), std::move(symbol)});
    }
    if (!icons_.empty() || !action_buttons_.empty()) icon_asset_ = asset;
}

std::string OptionsMenus::controller_token(const ReadContext& context, std::string_view id)
{
    if (const auto slot = slot_token(id); !slot.empty()) return physical_button_token(context, slot);
    auto symbol = id;
    if (!context.transition) {
        refresh_icons(context);
        if (const auto config = icons_.find(std::string(id)); config != icons_.end()) {
            if (const auto slot = slot_token(config->second.controller); !slot.empty())
                return physical_button_token(context, slot);
            if (const auto action = action_buttons_.find(config->second.dynamic); action != action_buttons_.end()) {
                if (const auto slot = slot_token(action->second); !slot.empty())
                    return physical_button_token(context, slot);
            }
            if (!config->second.icon.empty()) symbol = config->second.icon;
        }
        if (const auto action = action_buttons_.find(std::string(id)); action != action_buttons_.end()) {
            if (const auto slot = slot_token(action->second); !slot.empty())
                return physical_button_token(context, slot);
        }
        if (const auto index = numbered_button(symbol)) {
            if (const auto slot = slot_token(indexed_buttons_[*index]); !slot.empty())
                return physical_button_token(context, slot);
        }
    }
    return {};
}

std::string OptionsMenus::glyph(const ReadContext& context, std::string_view id)
{
    const auto& language = context.language;
    if (const auto token = controller_token(context, id); !token.empty()) return language.button(token);
    auto symbol = id;
    if (!context.transition) {
        if (const auto config = icons_.find(std::string(id)); config != icons_.end() && !config->second.icon.empty())
            symbol = config->second.icon;
    }
    if (symbol == "Decide") return language.text("btn_decide");
    if (symbol == "Cancel") return language.text("btn_cancel");
    if (symbol == "Btn_Key_Up") return language.button("Up");
    if (symbol == "Btn_Key_Dwn") return language.button("Down");
    if (symbol == "Btn_Key_L") return language.button("Left");
    if (symbol == "Btn_Key_R") return language.button("Right");
    if (symbol == "Stk_Nut_L" || symbol == "Stk_L") return language.text("stick_l");
    if (symbol == "Stk_Nut_R" || symbol == "Stk_R") return language.text("stick_r");
    if (symbol == "Btn_Key_Ud") return language.text("dpad_ud");
    if (symbol == "Btn_Key_Lr") return language.text("dpad_lr");
    if (symbol.starts_with("Btn_Key") || symbol == "Btn_Pad") return language.text("dpad");
    return language.keyhelp(symbol);
}

std::string OptionsMenus::binding(const ReadContext& context, std::string_view id)
{
    if (const auto slot = slot_token(id); !slot.empty())
        return context.language.button(physical_button_token(context, slot));
    auto action = id;
    if (action.starts_with("KeyConfig_")) action.remove_prefix(10);
    auto key = saved_key(context, action);
    if (key.empty()) {
        refresh_icons(context);
        if (const auto config = icons_.find(std::string(id)); config != icons_.end() &&
            !config->second.dynamic.empty() && slot_token(config->second.dynamic).empty()) {
            key = saved_key(context, config->second.dynamic);
        }
    }
    if (!key.empty()) return context.language.text("keyboard_prefix") + context.language.key(key);
    auto equivalent = glyph(context, id);
    return equivalent.empty() ? std::string{} : context.language.text("controller_prefix") + equivalent;
}

std::string OptionsMenus::format_markup(const ReadContext& context, std::string_view markup)
{
    std::string line;
    for (std::size_t start = 0; start < markup.size();) {
        const auto open = markup.find('<', start);
        line += markup.substr(start, open == std::string_view::npos ? open : open - start);
        if (open == std::string_view::npos) break;
        const auto close = markup.find('>', open + 1);
        if (close == std::string_view::npos) {
            line += markup.substr(open);
            break;
        }
        const auto tag = markup.substr(open, close - open + 1);
        if (tag.starts_with("<inputicon ") || tag.starts_with("<inputicon\t")) {
            const auto id = icon_id(tag);
            line += ' ';
            if (id == "Plus" || id == "Icon_Plus") line += context.language.text("combo_join");
            else line += glyph(context, id);
        }
        line += ' ';
        start = close + 1;
    }
    return speak_text(line);
}

namespace {
constexpr std::uint16_t dpad_up = 0x0001, dpad_down = 0x0002, dpad_left = 0x0004, dpad_right = 0x0008;
constexpr std::uint16_t left_thumb = 0x0040, right_thumb = 0x0080;
constexpr std::uint16_t accept = 0x1000, cancel = 0x2000;
constexpr auto drain_timeout = 3s;
constexpr int option_count = 8;

template<std::size_t N>
std::string_view cycle(const std::array<std::string_view, N>& values, std::string_view current, int step)
{
    const auto it = std::ranges::find(values, current);
    const int index = it == values.end() ? 0 : static_cast<int>(it - values.begin());
    constexpr int length = static_cast<int>(N);
    return values[(index + length + step) % length];
}
}

void ConfigMenu::reset()
{
    *this = {};
}

ConfigEvent ConfigMenu::close(Clock::time_point now, std::uint16_t buttons)
{
    open_ = false;
    draining_ = true;
    drain_buttons_ = buttons;
    drain_deadline_ = now + drain_timeout;
    return ConfigEvent::Closed;
}

ConfigEvent ConfigMenu::step(const ControllerSnapshot& pad, Settings& settings, Clock::time_point now,
                             bool field_ready, bool competing_modal, bool transition)
{
    if (transition || !pad.connected) {
        reset();
        return ConfigEvent::None;
    }
    const auto pressed = pad.pressed | (pad.buttons & ~previous_buttons_);
    previous_buttons_ = pad.buttons;
    if (competing_modal) return ConfigEvent::None;
    if (draining_) {
        if (drain_buttons_ != pad.buttons) {
            drain_buttons_ = pad.buttons;
            drain_deadline_ = now + drain_timeout;
        }
        if ((pad.buttons == 0 && pad.lt < 30 && pad.rt < 30) || now >= drain_deadline_)
            draining_ = false;
        return ConfigEvent::None;
    }

    const bool chord = (pressed & right_thumb) && (pad.buttons & left_thumb);
    if (!open_) {
        if (!chord || !field_ready) return ConfigEvent::None;
        option_ = ConfigOption::AudioCues;
        open_ = true;
        return ConfigEvent::Opened;
    }
    if (!field_ready || chord || (pressed & cancel)) return close(now, pad.buttons);
    if (pressed & (dpad_up | dpad_down)) {
        const int step = (pressed & dpad_down) ? 1 : -1;
        option_ = static_cast<ConfigOption>((static_cast<int>(option_) + option_count + step) % option_count);
        return ConfigEvent::Selection;
    }
    if (pressed & (dpad_right | accept)) return change(settings, 1);
    if (pressed & dpad_left) return change(settings, -1);
    return ConfigEvent::None;
}

ConfigEvent ConfigMenu::change(Settings& settings, int direction) const
{
    constexpr std::array<std::string_view, 3> modes{"auto", "on", "off"};
    bool written = false;
    switch (option_) {
    case ConfigOption::AudioCues:
        written = settings.set("audio_cues", settings.cues_enabled() ? "off" : "on");
        break;
    case ConfigOption::CueVolume:
        written = settings.set("cue_volume", std::to_string(settings.cue_volume() + 10 * direction));
        break;
    case ConfigOption::AudioDescriptions:
        written = settings.set("audio_descriptions", settings.descriptions_enabled() ? "off" : "on");
        break;
    case ConfigOption::ActionPrompts:
        written = settings.set("action_prompts", settings.action_prompts_enabled() ? "off" : "on");
        break;
    case ConfigOption::RadarAutotrack:
        written = settings.set("radar_autotrack", settings.autotrack_enabled() ? "off" : "on");
        break;
    case ConfigOption::CameraCompass:
        written = settings.set("camera_compass", settings.compass_enabled() ? "off" : "on");
        break;
    case ConfigOption::Braille:
        written = settings.set("braille", cycle(modes, settings.braille(), direction));
        break;
    case ConfigOption::Language:
        written = settings.set("language", cycle(language_codes, settings.language(), direction));
        break;
    }
    return written ? ConfigEvent::Changed : ConfigEvent::WriteFailed;
}

std::string ConfigMenu::repeat(const Settings& settings, const Language& language) const
{
    if (!open_) return {};
    const auto on_off = [&](bool enabled) { return language.text(enabled ? "cfg_on" : "cfg_off"); };
    switch (option_) {
    case ConfigOption::AudioCues:
        return phrase({language.text("cfg_audio_cues"), on_off(settings.cues_enabled())});
    case ConfigOption::CueVolume: {
        auto value = language.text("cfg_pct");
        if (const auto marker = value.find("%d"); marker != std::string::npos)
            value.replace(marker, 2, std::to_string(settings.cue_volume()));
        return phrase({language.text("cfg_cue_volume"), value});
    }
    case ConfigOption::AudioDescriptions:
        return phrase({language.text("cfg_audio_descriptions"), on_off(settings.descriptions_enabled())});
    case ConfigOption::ActionPrompts:
        return phrase({language.text("cfg_action_prompts"), on_off(settings.action_prompts_enabled())});
    case ConfigOption::RadarAutotrack:
        return phrase({language.text("cfg_radar_autotrack"), on_off(settings.autotrack_enabled())});
    case ConfigOption::CameraCompass:
        return phrase({language.text("cfg_camera_compass"), on_off(settings.compass_enabled())});
    case ConfigOption::Braille:
        return phrase({language.text("cfg_braille"),
            settings.braille() == "auto" ? language.text("cfg_auto") : on_off(settings.braille() == "on")});
    case ConfigOption::Language:
        return phrase({language.text("cfg_language"), language.language_name(settings.language())});
    }
    return {};
}

}
