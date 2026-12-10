#include "character_menus.h"
#include "keyhelp.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>

namespace kakarot::native {
namespace {

using namespace std::chrono_literals;

constexpr std::string_view bar_names[] = {
    "Start_Char_Bar00", "Start_Char_Bar01", "Start_Char_Bar02",
    "Start_Char_Bar03", "Start_Char_Bar04", "Start_Char_Bar05",
};

void append(std::string& text, std::string_view line)
{
    if (line.empty()) return;
    if (!text.empty()) text += ", ";
    text += line;
}

std::string format(std::string pattern, std::initializer_list<std::string_view> values)
{
    std::size_t next = 0;
    for (const auto value : values) {
        auto position = pattern.find('%', next);
        while (position != std::string::npos && position + 1 < pattern.size() &&
               pattern[position + 1] != 's' && pattern[position + 1] != 'd')
            position = pattern.find('%', position + 1);
        if (position == std::string::npos || position + 1 >= pattern.size()) break;
        pattern.replace(position, 2, value);
        next = position + value.size();
    }
    return pattern;
}

std::string text(Ui& ui, const ObjectRef& widget)
{
    return ui.rendered(widget) ? ui.active_text(widget) : std::string{};
}

std::string line(Ui& ui, const ObjectRef& host, std::string_view member)
{
    return text(ui, ui.child(host, member));
}

std::string one_line(Ui& ui, const ObjectRef& host, std::initializer_list<std::string_view> members)
{
    for (const auto member : members) {
        auto value = line(ui, host, member);
        if (!value.empty()) return value;
    }
    return {};
}

bool open(Ui& ui, const ObjectRef& host)
{
    return ui.rendered(host) && ui.in_viewport(host) != false;
}

ObjectRef menu_host(Ui& ui, const ObjectRef& owner, std::initializer_list<std::string_view> classes)
{
    if (open(ui, owner)) return owner;
    for (const auto kind : classes) {
        for (const auto& host : ui.instances(kind))
            if (open(ui, host)) return host;
    }
    return {};
}

std::vector<ObjectRef> bars(Ui& ui, const ObjectRef& host, std::string_view array, std::size_t count)
{
    auto rows = ui.children(host, array);
    if (rows.size() == count) return rows;
    rows.clear();
    for (std::size_t index = 0; index < count; ++index)
        rows.push_back(ui.child(host, bar_names[index]));
    return rows;
}

ObjectRef marked_bar(Ui& ui, const std::vector<ObjectRef>& rows)
{
    ObjectRef choice;
    for (const auto& row : rows) {
        if (!ui.rendered(row) || (!ui.rendered(ui.child(row, "Pnl_Curs_All")) &&
                                 !ui.rendered(ui.child(row, "Img_Curs00")))) continue;
        if (choice) return {};
        choice = row;
    }
    return choice;
}

std::string roster_label(Ui& ui, const ObjectRef& row, bool placeholder)
{
    if (!ui.rendered(row)) return {};
    auto name = one_line(ui, row, {"Txt_Name", "Txt_Name_Guest"});
    if (name.empty()) return placeholder ? line(ui, row, "Txt_None") : std::string{};
    return phrase({name, line(ui, row, "Txt_Lv"), line(ui, row, "Txt_Power"), line(ui, row, "Txt_Power_Num")});
}

std::string gauge_value(const Language& language, std::string value)
{
    const auto slash = value.find('/');
    if (slash == std::string::npos) return value;
    const auto number = [](std::string_view part) {
        return !part.empty() && part.find_first_of("0123456789") != std::string_view::npos &&
               part.find_first_not_of("0123456789., ") == std::string_view::npos;
    };
    const auto before = std::string_view(value).substr(0, slash);
    const auto after = std::string_view(value).substr(slash + 1);
    return number(before) && number(after)
        ? format(language.text("gauge_fmt"), {speak_text(before), speak_text(after)}) : value;
}

std::string gauge(const ReadContext& context, const ObjectRef& hud, std::string_view semantic)
{
    auto& ui = context.ui;
    if (!ui.rendered(hud)) return {};
    for (const auto name : {"HpGauge", "SpGauge"}) {
        // The gauge is a UObject. Its TextBox_Number is the rendered widget.
        auto total = line(ui, ui.child(hud, name), "TextBox_Number");
        if (!total.empty()) return phrase({context.language.text(semantic), gauge_value(context.language, total)});
    }
    return {};
}

void append_breakdown(Ui& ui, std::string& heading, const ObjectRef& host,
                      std::string_view labels_name, std::string_view values_name)
{
    const auto labels = ui.children(host, labels_name);
    const auto values = ui.children(host, values_name);
    for (std::size_t i = 0; i < labels.size(); ++i) {
        auto label = text(ui, labels[i]);
        if (label.empty()) continue;
        if (i < values.size()) append(label, text(ui, values[i]));
        append(heading, label);
    }
}

std::vector<ObjectRef> stat_widgets(Ui& ui, const ObjectRef& host)
{
    auto values = ui.children(host, "WL_Start_Char_List01");
    if (values.empty()) {
        const auto path = ui.path(host);
        if (!path.empty()) {
            for (const auto& candidate : ui.instances("AT_UIStartStatusList01")) {
                const auto child_path = ui.path(candidate);
                if (child_path.starts_with(path + ".") || child_path.starts_with(path + ":"))
                    values.push_back(candidate);
            }
        }
    }
    std::erase_if(values, [&](const auto& row) { return !ui.rendered(row); });
    std::vector<std::pair<ObjectRef, float>> positions;
    for (const auto& value : values) {
        const auto coordinates = ui.canvas_position(value);
        if (!coordinates || !std::isfinite((*coordinates)[1])) return values;
        positions.emplace_back(value, (*coordinates)[1]);
    }
    std::stable_sort(positions.begin(), positions.end(), [](const auto& a, const auto& b) {
        return a.second < b.second;
    });
    for (std::size_t i = 0; i < positions.size(); ++i) values[i] = positions[i].first;
    return values;
}

bool dashes(std::string normalized)
{
    for (const auto dash : {"–", "—"}) {
        std::size_t next = 0;
        while ((next = normalized.find(dash, next)) != std::string::npos)
            normalized.replace(next, std::char_traits<char>::length(dash), "-");
    }
    return !normalized.empty() && normalized.find_first_not_of("- ") == std::string::npos;
}

std::string plate_name(Ui& ui, const ObjectRef& plate)
{
    return one_line(ui, plate, {"SkillNameTxt", "SkillNameRegistrationTxt", "SuperPassiveNameTxt"});
}

std::string skill_value(const ReadContext& context, const ObjectRef& host,
                        std::string_view level_field, std::string_view ki_field)
{
    const auto level = line(context.ui, host, level_field);
    const auto ki = line(context.ui, host, ki_field);
    return phrase({level.empty() ? std::string{} : format(context.language.text("skill_level"), {level}),
                   ki.empty() ? std::string{} : format(context.language.text("skill_ki"), {ki})});
}

std::optional<std::uint8_t> tree_state(Ui& ui, const ObjectRef& tree)
{
    if (!ui.rendered(tree)) return std::nullopt;

    // Original OnInputDecide at 0x141664ab0. HD OnInputDecide at 0x141f0dcf0
    // and the native panel FName comparison at 0x141f02130. The FName check
    // ties the row in WL_PanelTbl to the hovered node in the native grid.
    const auto delta = ui.hd() ? 0x38u : 0u;
    const auto col = ui.raw<std::int32_t>(tree, 0x15f8 + delta);
    const auto row = ui.raw<std::int32_t>(tree, 0x15fc + delta);
    if (!col || !row || *col < 0 || *col >= 30 || *row < 0) return std::nullopt;
    const auto max_col = ui.raw<std::int32_t>(tree, 0x15ec + delta);
    const auto max_row = ui.raw<std::int32_t>(tree, 0x15f4 + delta);
    if ((max_col && *max_col > 0 && *col > *max_col) ||
        (max_row && *max_row > 0 && *row > *max_row)) return std::nullopt;
    const auto grid_begin = 0x4ccu + delta;
    const auto ids_offset = 0x1538u + delta;
    const auto cell = static_cast<std::uint64_t>(*row) * 30 + static_cast<std::uint64_t>(*col);
    if (cell >= (ids_offset - grid_begin) / sizeof(std::int32_t)) return std::nullopt;
    const auto selected = ui.raw<std::int32_t>(tree, grid_begin + static_cast<std::uint32_t>(cell) * 4);
    if (!selected || *selected <= 0) return std::nullopt;
    const auto index = static_cast<std::size_t>(*selected - 1);
    const auto nodes = ui.children(tree, "WL_PanelTbl");
    if (index >= nodes.size() || !ui.rendered(nodes[index])) return std::nullopt;

    const auto ids = ui.raw<UnrealArray>(tree, ids_offset);
    if (!ids || !ids->data || ids->count <= 0 || ids->capacity < ids->count ||
        index >= static_cast<std::size_t>(ids->count) ||
        ids->data > std::numeric_limits<std::uintptr_t>::max() - index * sizeof(NameId)) return std::nullopt;
    const auto id = kakarot::read<NameId>(ids->data + index * sizeof(NameId));
    const auto node_id = ui.raw<NameId>(nodes[index], 0x418 + delta);
    if (!id || !node_id || id->index != node_id->index || id->number != node_id->number) return std::nullopt;
    const auto state = ui.raw<std::uint8_t>(nodes[index], 0x460 + delta);
    return state && *state <= 10 ? state : std::nullopt;
}

std::pair<std::string, std::string> orb_grids(const ReadContext& context, const ObjectRef& host)
{
    constexpr std::string_view colors[] = {"orb_red", "orb_blue", "orb_green", "orb_purple", "orb_silver", "orb_gold"};
    auto& ui = context.ui;
    const auto rows = ui.children(host, "WL_Skilltree_Zorb00");
    std::pair<std::string, std::string> result;
    for (std::size_t i = 0; i < std::min(rows.size(), 2 * std::size(colors)); ++i) {
        if (!ui.rendered(rows[i])) continue;
        const auto number = speak_text(line(ui, rows[i], "Txt_Zorb_Num"));
        if (number.empty() || number.find_first_not_of("0123456789., ") != std::string::npos ||
            number.find_first_of("123456789") == std::string::npos) continue;
        auto& grid = i < std::size(colors) ? result.first : result.second;
        append(grid, context.language.text(colors[i % std::size(colors)]) + " " + number);
    }
    return result;
}

}

Focus CharacterMenus::roster(const ReadContext& context)
{
    if (context.transition) return {};
    auto& ui = context.ui;
    const auto owner = ui.at_path(ui.root(UiRoot::MenuManager), {"m_xCharacterMenu", "MenuUI"});
    const auto host = menu_host(ui, owner, {"AT_UIStartChar", "Start_Char_C"});
    if (!host) return {};
    const auto index = ui.cursor(host, "GetCursorIndex");
    if (index && *index < 0) return {};
    const auto rows = bars(ui, host, "WL_StartCharBarList", std::size(bar_names));
    const auto view = ui.cursor(host, "GetViewIndex");
    ObjectRef row;
    if (index && view) {
        const auto slot = static_cast<std::int64_t>(*index) - *view;
        if (*view >= 0 && slot >= 0 && static_cast<std::size_t>(slot) < rows.size())
            row = rows[static_cast<std::size_t>(slot)];
    } else {
        row = marked_bar(ui, rows);
    }
    if (!index && !row) return {};
    auto label = roster_label(ui, row, false);
    if (label.empty()) return Focus{host};
    return {host, context.language.start_list(5), std::move(label), {}, {}, {},
            std::to_string(index ? static_cast<std::uint64_t>(*index) : row.generation)};
}

Focus CharacterMenus::party(const ReadContext& context)
{
    if (context.transition) return {};
    auto& ui = context.ui;
    const auto manager = ui.child(ui.root(UiRoot::MenuManager), "m_xPartyMenu");
    auto mapped = ui.child(manager, "MenuUI");
    if (!open(ui, mapped)) mapped = ui.child(manager, "StartPartyMenu");
    if (!open(ui, mapped)) mapped = ui.at_path(ui.root(UiRoot::SuperTraining), {"StartPartyMenu"});
    const auto host = menu_host(ui, mapped, {"AT_UIStartParty", "Start_Party_C"});
    if (!host || ui.visibility(host) != std::uint8_t{0}) {
        clear_party();
        return {};
    }
    const auto list = ui.child(host, "WL_Start_Party_List");
    if (!ui.rendered(list)) return {};
    if (host != party_owner_) {
        clear_party();
        party_owner_ = host;
    }
    auto index = ui.raw<std::int32_t>(host, ui.hd() ? 0x458 : 0x420);
    if (index && (*index < 0 || *index > 2)) index.reset();
    const auto selected = marked_bar(ui, bars(ui, host, "WL_Start_Char_Bar", 4));
    if (!index && !selected) return {};

    const bool moved = index && index != party_index_;
    party_index_ = index;
    const bool want_roster = !moved && static_cast<bool>(selected);
    if (!roster_side_ || moved) {
        roster_side_ = want_roster;
        party_pending_.reset();
    } else if (roster_side_ == want_roster) {
        party_pending_.reset();
    } else if (party_pending_ != want_roster) {
        party_pending_ = want_roster;
        party_since_ = context.now;
    } else if (context.now - party_since_ >= 300ms) {
        roster_side_ = want_roster;
        party_pending_.reset();
    }
    if (roster_side_ == true) {
        auto label = roster_label(ui, selected, true);
        if (label.empty()) return Focus{host};
        const auto caption = line(ui, host, "WL_Txt_Cap01");
        return {host, caption.empty() ? context.language.text("party_charlist") : caption,
                std::move(label), {}, {}, {}, std::to_string(selected.generation)};
    }
    constexpr std::string_view slots[] = {"Start_Party_Bar00", "Start_Party_Spo00", "Start_Party_Spo01"};
    const auto row = index ? ui.child(list, slots[*index]) : ObjectRef{};
    if (!ui.rendered(row)) return Focus{host};
    const auto role = one_line(ui, row, {"Txt_Player", "Txt_Suport"});
    const auto name = line(ui, row, "Txt_Name");
    const auto label = name.empty() ? phrase({role, line(ui, row, "Txt_None")})
                                   : phrase({role, name, line(ui, row, "Txt_Lv")});
    if (label.empty()) return Focus{host};
    return {host, context.language.start_list(3), label, {}, {}, {}, "slot/" + std::to_string(*index)};
}

Focus CharacterMenus::status(const ReadContext& context)
{
    if (context.transition) return {};
    auto& ui = context.ui;
    const auto owner = ui.at_path(ui.root(UiRoot::MenuManager), {"m_xStatusMenu", "MenuUI"});
    const auto host = menu_host(ui, owner, {"AT_UIStartStatus", "Start_Status_C"});
    if (host != status_owner_) {
        status_owner_ = host;
        stat_block_ = 0;
    }
    if (!host) return {};
    const auto name = line(ui, host, "WL_Txt_Name");
    const auto power = line(ui, host, "WL_Txt_Power_Num");
    if (name.empty() || power.empty()) return Focus{host};
    return {host, {}, phrase({
        name, line(ui, host, "WL_Txt_Lv"), line(ui, host, "WL_Txt_Title"), line(ui, host, "WL_Txt_Num"),
        gauge(context, ui.child(host, "WL_Start_Char_Hud_Hp"), "status_hp"),
        gauge(context, ui.child(host, "WL_Start_Char_Hud_Sp"), "status_ki"),
        line(ui, host, "WL_Txt_Power"), power}),
    };
}

std::string CharacterMenus::status_step(const ReadContext& context, int direction)
{
    auto& ui = context.ui;
    if (context.transition || !status_owner_ || foreground_ != status_owner_ ||
        !open(ui, status_owner_) || !direction) return {};
    std::vector<std::string> blocks;
    constexpr std::pair<std::string_view, std::string_view> meters[] = {
        {"WL_Start_Char_Hud_Hp", "status_hp"}, {"WL_Start_Char_Hud_Sp", "status_ki"},
    };
    for (const auto& [member, label] : meters) {
        const auto hud = ui.child(status_owner_, member);
        if (!ui.rendered(hud)) continue;
        auto block = gauge(context, hud, label);
        append_breakdown(ui, block, hud, "TxtStatus", "TxtStatusNum");
        if (!block.empty()) blocks.push_back(std::move(block));
    }
    for (const auto& row : stat_widgets(ui, status_owner_)) {
        auto block = phrase({line(ui, row, "WL_Txt_Power"), line(ui, row, "WL_Txt_Power_Num")});
        append_breakdown(ui, block, row, "TxtStatusList", "TxtStatusNumList");
        if (!block.empty()) blocks.push_back(std::move(block));
    }
    if (blocks.empty()) return {};
    if (direction > 0) stat_block_ = stat_block_ >= blocks.size() ? 1 : stat_block_ + 1;
    else stat_block_ = stat_block_ < 2 || stat_block_ > blocks.size() ? blocks.size() : stat_block_ - 1;
    return phrase({blocks[stat_block_ - 1], format(context.language.text("status_pos"),
                  {std::to_string(stat_block_), std::to_string(blocks.size())})});
}

Focus CharacterMenus::skill_tree(const ReadContext& context)
{
    if (context.transition) return {};
    auto& ui = context.ui;
    const auto host = menu_host(ui, {}, {"Start_Skilltree_C"});
    if (!host) return {};
    auto item = line(ui, host, "Txt_Skillname");
    if (item.empty()) return Focus{host};
    Focus focus{host};
    focus.screen = phrase({line(ui, host, "Txt_Name"), context.language.text("skilltree_screen")});
    focus.item = std::move(item);
    const auto tree = ui.child(host, "UISkillTree");
    const auto state = tree_state(ui, tree);
    const auto padlock = ui.at_path(tree, {"Skilltree_Cursor", "WL_ImgIconMicon"});
    const bool locked = state ? *state <= 1 : ui.rendered(padlock);
    const bool acquired = state == 2 || state == 5 || state == 8;
    const auto [needed, owned] = orb_grids(context, host);
    focus.value = phrase({
        locked ? context.language.text("skill_locked") : std::string{},
        acquired ? context.language.text("skill_acquired") : std::string{},
        skill_value(context, host, "Txt_Lv_Num", "Txt_Energy_Num"),
        needed.empty() ? std::string{} : format(context.language.text("skill_needs"), {needed}),
    });
    focus.detail = phrase({line(ui, host, "Txt_Detail"),
        owned.empty() ? std::string{} : format(context.language.text("skill_owned"), {owned})});
    return focus;
}

std::string CharacterMenus::tree_zoom(const ReadContext& context, bool tree_open)
{
    if (!tree_open) tree_zoomed_out_.reset();
    if (!tree_open || !message_) return {};
    // The zoom is native state; the button-help bar names the opposite action.
    const auto label = [&](std::string_view id) { return message_(id).value_or(std::string{}); };
    const bool out = KeyHelp::shows(context.ui, label("comm_panel_zoomin"));
    if (!out && !KeyHelp::shows(context.ui, label("comm_panel_zoomout"))) return {};
    const auto before = std::exchange(tree_zoomed_out_, out);
    if (!before || *before == out) return {};
    return context.language.text(out ? "skilltree_zoomed_out" : "skilltree_zoomed_in");
}

std::string CharacterMenus::button(const ReadContext& context, const ObjectRef& icon)
{
    auto& ui = context.ui;
    if (!ui.rendered(icon)) return {};
    const auto resolve = [&](std::string_view id) {
        if (id.empty() || id == "None") return std::string{};
        if (glyph_) return glyph_(context, id);
        constexpr std::string_view controller = "Controller_Btn_";
        return id.starts_with(controller) ? context.language.button(id.substr(controller.size())) : std::string{};
    };
    for (const auto& id : ui.names(icon, "CurrentDynamicAssignInputControllerId"))
        if (auto spoken = resolve(id); !spoken.empty()) return spoken;
    if (auto spoken = resolve(ui.property_text(icon, "CurrentActionID")); !spoken.empty()) return spoken;
    constexpr std::string_view tokens[] = {
        "B", "A", "X", "Y", "RB", "RT", "R3", "LB", "LT", "L3", "",
        "Left", "Up", "Right", "Down", "", "", "", "", "Start", "Back",
    };
    for (const auto mask : {"KeyIdsForPad", "CurrentKeyIds"}) {
        for (const auto id : ui.integers(icon, mask)) {
            if (id < 0 || id >= static_cast<std::int64_t>(std::size(tokens)) || tokens[id].empty()) continue;
            if (auto spoken = resolve("Controller_Btn_" + std::string(tokens[id])); !spoken.empty())
                return spoken;
        }
    }
    return {};
}

Focus CharacterMenus::skill_custom(const ReadContext& context)
{
    if (context.transition) return {};
    auto& ui = context.ui;
    const auto host = menu_host(ui, {}, {"Start_Skillcustom_C"});
    if (host != palette_owner_) {
        clear_palette();
        palette_owner_ = host;
    }
    if (!host) return {};

    Focus focus{host};
    const auto list = ui.child(host, "SkillListMenu");
    const auto plates = ui.children(host, "CategoryPlateCtn");
    std::optional<std::size_t> slot;
    for (std::size_t i = 0; i < plates.size(); ++i) {
        const auto& plate = plates[i];
        if (!ui.rendered(plate) || !ui.rendered(ui.child(plate, "SelectActiveBorder")) ||
            ui.rendered(ui.child(plate, "BaseBlinkImage"))) continue;
        if (slot) {
            slot.reset();
            break;
        }
        slot = i;
    }
    const auto index = ui.rendered(list) ? ui.cursor(list, "GetSelectValue") : std::nullopt;
    const auto pane = line(ui, host, "SkillNameTxt");
    const auto describe = [&](std::string_view expected) {
        if (pane.empty() || speak_text(pane) != speak_text(expected)) return;
        focus.value = skill_value(context, host, "SkillLevelTxt", "SkillSpTxt");
        focus.detail = line(ui, host, "SkillDetailTxt");
    };
    const bool slot_moved = slot && palette_slot_ && slot != palette_slot_;
    const bool list_moved = list == palette_list_ && index && *index >= 0 &&
                            palette_list_index_ && index != palette_list_index_;
    if (slot) palette_slot_ = slot;
    palette_list_ = list;
    palette_list_index_ = index && *index >= 0 ? index : std::nullopt;
    if (slot_moved) {
        if (palette_assigning_) {
            palette_ready_ = false;
            palette_polls_ = 0;
            palette_crossing_.reset();
            palette_group_.clear();
        }
        palette_assigning_ = false;
    }
    if (list_moved) palette_assigning_ = true;
    if (palette_assigning_) {
        const auto rows = ui.children(list, "ListPlateCtn");
        if (!index || *index < 0 || static_cast<std::size_t>(*index) >= rows.size()) return focus;
        const auto row = rows[static_cast<std::size_t>(*index)];
        if (!ui.rendered(row)) return focus;
        focus.item = one_line(ui, row, {"TxtName", "Txt_List"});
        if (focus.item.empty() || dashes(speak_text(focus.item))) return Focus{host};
        focus.screen = context.language.text("skill_assign");
        focus.selection_key = "assignment/" + std::to_string(*index);
        describe(focus.item);
        return focus;
    }

    if (!slot) return focus;
    if (!palette_ready_) {
        if (palette_settling_ != slot) {
            palette_settling_ = slot;
            palette_polls_ = 1;
        } else {
            ++palette_polls_;
        }
        if (palette_polls_ < 3) return focus;
        palette_ready_ = true;
    }
    const auto plate = plates[*slot];
    const auto name = plate_name(ui, plate);
    if (name.empty()) return focus;
    const auto icon = ui.child(plate, "ButtonIconImage");
    auto category = line(ui, host, "CategoryTitleTxt");
    auto group = line(ui, host, ui.rendered(icon) ? "Active1stGroupTitleText" : "Active2ndGroupTitleText");
    if (group == category) group.clear();
    if (group != palette_group_) {
        palette_group_ = group;
        palette_crossing_ = slot;
    }
    if (palette_crossing_ != slot) palette_crossing_.reset();
    focus.screen = phrase({line(ui, host, "CharNameTxt"), category});
    focus.selection_key = "slot/" + std::to_string(*slot);
    const auto group_prefix = palette_crossing_ == slot ? group : std::string{};
    const bool empty = dashes(speak_text(name));
    focus.item = phrase({group_prefix, button(context, icon),
                         empty ? context.language.text("skill_empty") : name});
    if (!empty) describe(name);
    return focus;
}

void CharacterMenus::clear_party()
{
    party_owner_ = {};
    party_index_.reset();
    roster_side_.reset();
    party_pending_.reset();
    party_since_ = {};
}

void CharacterMenus::clear_palette()
{
    palette_owner_ = {};
    palette_list_ = {};
    palette_list_index_.reset();
    palette_slot_.reset();
    palette_settling_.reset();
    palette_polls_ = 0;
    palette_assigning_ = false;
    palette_ready_ = false;
    palette_group_.clear();
    palette_crossing_.reset();
}

void CharacterMenus::set_foreground(const Focus& focus)
{
    foreground_ = focus.owner;
    if (foreground_ != status_owner_) {
        status_owner_ = {};
        stat_block_ = 0;
    }
    if (foreground_ != party_owner_) clear_party();
    if (foreground_ != palette_owner_) clear_palette();
}

void CharacterMenus::reset()
{
    foreground_ = status_owner_ = {};
    stat_block_ = 0;
    tree_zoomed_out_.reset();
    clear_party();
    clear_palette();
}

}
