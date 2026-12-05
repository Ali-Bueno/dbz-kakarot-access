#include "shop_menus.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace kakarot::native {
namespace {

ObjectRef live_pane(Ui& ui, std::string_view kind, bool interactive = true)
{
    for (const auto& host : ui.instances(kind)) {
        if (ui.rendered(host) && (!interactive || ui.visibility(host) == 0)) return host;
    }
    return {};
}

bool ring_visible(Ui& ui)
{
    return static_cast<bool>(live_pane(ui, "Start_Top_C"));
}

std::string numbered(std::string_view prefix, unsigned index)
{
    std::string name(prefix);
    if (index < 10) name += '0';
    name += std::to_string(index);
    return name;
}

void append(std::string& line, std::string_view text, std::string_view separator = ", ")
{
    if (text.empty()) return;
    if (!line.empty()) line += separator;
    line += text;
}

std::string translation(const Language& language, std::string_view key, std::string_view fallback)
{
    auto value = language.text(key);
    return value == key ? std::string(fallback) : std::move(value);
}

std::string format_label(const Language& language, std::string_view key, std::string_view value)
{
    if (value.empty()) return {};
    auto text = language.text(key);
    if (const auto parameter = text.find("%s"); parameter != std::string::npos) {
        text.replace(parameter, 2, value);
        return text;
    }
    return std::string(value);
}

std::vector<ObjectRef> visible_rows(Ui& ui, const ObjectRef& list, std::string_view member)
{
    auto rows = ui.children(list, member);
    std::erase_if(rows, [&](const auto& row) { return !ui.rendered(row); });
    return rows;
}

std::vector<ObjectRef> numbered_rows(Ui& ui, const ObjectRef& host, std::string_view prefix,
                                     unsigned count)
{
    std::vector<ObjectRef> rows;
    for (unsigned i = 0; i < count; ++i) {
        const auto item = ui.child(host, numbered(prefix, i));
        if (ui.rendered(item)) rows.push_back(item);
    }
    return rows;
}

std::vector<ObjectRef> owned_rows(Ui& ui, const ObjectRef& host, std::string_view kind)
{
    const auto prefix = ui.path(host);
    if (prefix.empty()) return {};
    std::vector<ObjectRef> rows;
    for (const auto& row : ui.instances(kind)) {
        if (!ui.rendered(row)) continue;
        const auto path = ui.path(row);
        if (path.size() > prefix.size() && path.starts_with(prefix) &&
            (path[prefix.size()] == '.' || path[prefix.size()] == ':')) rows.push_back(row);
    }
    return rows;
}

ObjectRef painted_marker(Ui& ui, const std::vector<ObjectRef>& rows,
                         std::initializer_list<std::string_view> members)
{
    ObjectRef selected;
    for (const auto& row : rows) {
        if (!ui.rendered(row)) continue;
        const bool marked = std::ranges::any_of(members, [&](const auto member) {
            return ui.rendered(ui.child(row, member));
        });
        if (!marked) continue;
        if (selected) return {};
        selected = row;
    }
    return selected;
}

struct Selection {
    ObjectRef row;
    std::optional<std::int32_t> index;
};

Selection selected(Ui& ui, const ObjectRef& list)
{
    if (!ui.rendered(list)) return {};
    auto index = ui.cursor(list, "GetSelectValue");
    if (index && *index < 0) index.reset();
    const auto rows = ui.children(list, "ListPlateCtn");
    // These lists may recycle their rows. Use a painted cursor if supplied,
    // then the getter when its index addresses a currently rendered plate.
    const auto marked = painted_marker(ui, rows, {"Ins_Cursor_Fad", "WL_Ins_Cursor_Fad",
                                                  "Border_Cursor", "CursorFade", "SelectCursor"});
    if (marked) return {marked, index};
    if (index && static_cast<std::size_t>(*index) < rows.size() && ui.rendered(rows[*index]))
        return {rows[*index], index};
    return {{}, index};
}

std::string selection_key(const Selection& selection)
{
    std::string key;
    if (selection.index) key = std::to_string(*selection.index);
    if (selection.row) {
        key += ':';
        key += std::to_string(selection.row.generation);
    }
    return key;
}

std::string row_name(Ui& ui, const ObjectRef& row)
{
    return ui.first_text(row, {"TxtName", "Txt_List", "ListText", "TxtList", "WL_Txt_List"});
}

std::string row_number(Ui& ui, const ObjectRef& row)
{
    return ui.first_text(row, {"TxtNum", "Txt_Num", "WL_Txt_Num"});
}

std::string wallet(const ReadContext& context, const ObjectRef& host)
{
    auto& ui = context.ui;
    auto value = ui.first_text(host, {"WL_Txt_Num_Money"});
    if (value.empty()) {
        for (const auto member : {"Shop_Cmn_Money", "WL_Shop_Cmn_Money", "WL_CmnMoney"}) {
            const auto balance = ui.child(host, member);
            if (!ui.rendered(balance)) continue;
            value = ui.first_text(balance, {"Txt_Num_Money", "WL_Txt_Num_Money"});
            if (!value.empty()) break;
        }
    }
    return format_label(context.language, "shop_money_fmt", value);
}

std::vector<ObjectRef> mode_rows(Ui& ui, const ObjectRef& host)
{
    auto rows = visible_rows(ui, host, "ListBarCtn");
    if (rows.empty()) rows = numbered_rows(ui, host, "Xlist_Bar01_", 4);
    return rows;
}

bool selected_mode(std::int32_t state)
{
    // UIXLISTBAR01_STATE_ID selection and enter variants retain the real row.
    constexpr std::int32_t states[]{1, 2, 6, 7, 8, 10, 12};
    return std::ranges::find(states, state) != std::end(states);
}

ObjectRef mini_game_row(Ui& ui, const ObjectRef& host, std::int32_t id)
{
    if (id < 7 || id > 14) return {};
    const unsigned mode = id < 9 ? id - 7 : (id - 9) / 3;
    auto row = ui.child(host, numbered("Xlist_Bar01_", mode));
    if (!row) {
        const auto rows = ui.children(host, "ListBarCtn");
        if (mode < rows.size()) row = rows[mode];
    }
    if (!ui.rendered(row)) return {};
    if (id < 9) return row;

    const unsigned choice = (id - 9) % 3;
    auto sub = ui.child(row, numbered("Xlist_List03_", choice));
    if (!sub) {
        const auto rows = ui.children(row, "WL_Xlist_List03");
        if (choice < rows.size()) sub = rows[choice];
    }
    return ui.rendered(sub) ? sub : ObjectRef{};
}

std::string mini_game_detail(Ui& ui, const ObjectRef& host)
{
    auto money = ui.child(host, "Shop_Cmn_Money");
    if (!money) money = ui.child(host, "WL_Shop_Cmn_Money");
    return phrase({
        ui.first_text(host, {"Txt_Cap01", "WL_Txt_Cap01"}),
        phrase({ui.first_text(host, {"Txt_List00", "WL_Txt_List00"}),
                ui.first_text(host, {"Txt_Num_Runk", "WL_Txt_Num_Runk"})}),
        phrase({ui.first_text(host, {"Txt_List01", "WL_Txt_List01"}),
                ui.first_text(host, {"Txt_Num_Pt", "WL_Txt_Num_Pt"})}),
        phrase({ui.first_text(money, {"Txt_Pay", "WL_Txt_Pay"}),
                ui.first_text(money, {"Txt_Num_Pay", "WL_Txt_Num_Pay"})}),
    });
}

std::string array_text(Ui& ui, const ObjectRef& host, std::string_view member)
{
    std::string result;
    for (const auto& text : visible_rows(ui, host, member)) append(result, ui.active_text(text));
    return result;
}

ObjectRef widget(Ui& ui, const ObjectRef& host, std::string_view name)
{
    const auto node = ui.child(host, name);
    return node ? node : ui.child(host, "WL_" + std::string(name));
}

std::string widget_text(Ui& ui, const ObjectRef& host, std::string_view name)
{
    return ui.first_text(host, {name, "WL_" + std::string(name)});
}

struct TrainingPane {
    std::string_view kind;
    std::string_view list;
    std::string_view name;
    std::string_view tab;
    unsigned tasks;
    unsigned enemies;
    unsigned rewards;
    std::string_view skill;
    std::string_view skill_name;
    bool description;
    bool score;
    bool challenges;
};

constexpr TrainingPane training_panes[]{
    {"Shop_Training00_C", "Xlist_List04_Lay9", "Txt_Cap00", {}, 0, 0, 0, {}, {}, true, false, false},
    {"Shop_Training01_C", "Xlist_List05_Lay7", "Txt_Cap03", "Txt_Cap01", 3, 3, 2,
        "Txt_Cap04", "Txt_Name_Skill", true, false, false},
    {"Shop_Training02_C", "Xlist_List05_Lay7", "Txt_Cap03", {}, 1, 3, 5, {}, {}, true, false, false},
    {"Shop_Training03_C", "Xlist_List05_Lay7", "Txt_Cap00", {}, 3, 1, 0, {}, {}, false, true, true},
    {"Shop_Training04_C", "Xlist_List05_Lay7", "Txt_Cap03", {}, 3, 3, 5, "Txt_Skill00", {}, true, false, false},
    {"Shop_Training05_C", "Xlist_List05_Lay7", "Txt_Cap00", {}, 3, 1, 0, {}, {}, false, false, true},
};

std::string remodel_detail(Ui& ui, const ObjectRef& host)
{
    std::string requirements;
    for (const auto& row : visible_rows(ui, host, "Start_Quest_Bar00List")) {
        append(requirements, phrase({widget_text(ui, row, "Txt_Progress"), row_number(ui, row)}));
    }
    const auto detail = widget_text(ui, host, "Txt_Detail");
    if (requirements.empty()) return detail;
    return phrase({detail, widget_text(ui, host, "Txt_Cond"), requirements});
}

void append_challenges(std::string& detail, Ui& ui, const ObjectRef& host,
                       std::string_view list_name, std::string_view heading, unsigned row_count)
{
    const auto list = ui.child(host, list_name);
    if (!ui.rendered(list)) return;
    std::string challenges;
    for (const auto& row : numbered_rows(ui, list, "Xlist_Bar06_", row_count)) {
        append(challenges, phrase({
            widget_text(ui, row, "Txt_Challenge"), widget_text(ui, row, "Txt_Progress"),
            widget_text(ui, row, "Txt_Item"), row_number(ui, row),
        }));
    }
    if (!challenges.empty()) append(detail, phrase({widget_text(ui, host, heading), challenges}));
}

std::string training_detail(Ui& ui, const ObjectRef& host, const TrainingPane& pane)
{
    auto result = phrase({widget_text(ui, host, "Txt_Recommend"), widget_text(ui, host, "Txt_Num_Lv")});
    std::string tasks;
    for (unsigned i = 0; i < pane.tasks; ++i)
        append(tasks, widget_text(ui, host, numbered("Txt_Task_Detail", i)));
    if (tasks.empty()) tasks = array_text(ui, host, "WL_Txt_Task_Detail");
    if (tasks.empty()) tasks = array_text(ui, host, "Txt_Task_Details");
    append(result, tasks);

    for (unsigned i = 0; i < pane.enemies; ++i)
        append(result, phrase({widget_text(ui, host, numbered("Txt_Name_E", i)),
                               widget_text(ui, host, numbered("Txt_Lv_E", i))}));
    if (pane.score) append(result, phrase({widget_text(ui, host, "Txt_Title"),
        widget_text(ui, host, "Txt_Best"), widget_text(ui, host, "Txt_Score")}));

    std::string rewards;
    for (unsigned i = 0; i < pane.rewards; ++i) {
        const auto row = widget(ui, host, numbered("Xlist_Bar02_", i));
        if (ui.rendered(row)) append(rewards, phrase({row_name(ui, row), row_number(ui, row)}));
    }
    if (!rewards.empty()) append(result, phrase({widget_text(ui, host, "Txt_Cap00"), rewards}));
    if (!pane.skill.empty()) {
        const auto name = pane.skill_name.empty() ? std::string{} : widget_text(ui, host, pane.skill_name);
        append(result, phrase({widget_text(ui, host, pane.skill), name}));
    }
    if (pane.challenges) {
        append_challenges(result, ui, host, "Xlist_Bar06_Lay10", "Txt_Cap01", 10);
        append_challenges(result, ui, host, "Xlist_Bar06_Lay3", "Txt_Cap02", 3);
    }
    if (pane.description) append(result, widget_text(ui, host, "Txt_Detail"));
    return result;
}

std::vector<ObjectRef> visual_order(Ui& ui, const ObjectRef& host, std::string_view member)
{
    auto rows = visible_rows(ui, host, member);
    std::vector<std::pair<ObjectRef, float>> by_y;
    for (const auto& row : rows) {
        const auto position = ui.canvas_position(row);
        if (!position || !std::isfinite((*position)[1])) return rows;
        by_y.emplace_back(row, (*position)[1]);
    }
    std::ranges::stable_sort(by_y, {}, &decltype(by_y)::value_type::second);
    for (std::size_t i = 0; i < rows.size(); ++i) rows[i] = by_y[i].first;
    return rows;
}

std::string development_stats(Ui& ui, const ObjectRef& host)
{
    std::string result;
    for (const auto& row : visual_order(ui, host, "UIDevParam_List")) {
        const auto value = ui.first_text(row, {"Txt_Num_Param_L", "Txt_Status_00_01", "TextBox_ParamL"});
        if (value.empty() || value == "0") continue;
        append(result, phrase({ui.first_text(row, {"Txt_List", "TextBox_Label"}), value}));
    }
    return result;
}

std::string development_materials(Ui& ui, const ObjectRef& host)
{
    std::string result;
    for (const auto& row : visual_order(ui, host, "UIDevMaterial_List"))
        append(result, phrase({row_name(ui, row), row_number(ui, row)}));
    if (result.empty()) return {};
    return phrase({ui.first_text(host, {"Txt_Titl01", "TextBox_CaptionMaterial"}),
                   ui.first_text(host, {"Txt_Titl01_02", "TextBox_CaptionUnit"}), result});
}

std::string labelled(std::string label, std::string_view value)
{
    const auto end = label.find_last_not_of(" \t\r\n");
    if (!value.empty() && end != std::string::npos && label[end] == ':') {
        label.resize(end + 1);
        label += ' ';
        label += value;
        return label;
    }
    return phrase({label, value});
}

Focus customization(Ui& ui, const ObjectRef& host, std::string_view machine)
{
    Focus focus{host};
    auto title = phrase({machine, ui.first_text(host, {"Txt_Lv", "TextBox_Level"}),
        labelled(ui.first_text(host, {"Txt_Titl01", "TextBox_CaptionNext"}),
                 ui.first_text(host, {"Txt_Num01", "TextBox_Next"})),
        phrase({ui.first_text(host, {"Txt_Memory", "TextBox_CaptionMemory"}),
                ui.first_text(host, {"Txt_Num_Memory", "TextBox_Memory"})})});
    auto materials = ui.child(host, "Xlist_List01_Lay9_00");
    if (!materials) materials = ui.child(host, "UIXlistPowerUp");
    if (ui.rendered(materials) && ui.visibility(materials) == 0) {
        const auto choice = selected(ui, materials);
        focus.item = row_name(ui, choice.row);
        if (focus.item.empty()) return focus;
        focus.screen = phrase({title, ui.first_text(materials, {"Txt_Title", "TxtTitle"})});
        focus.value = row_number(ui, choice.row);
        focus.selection_key = selection_key(choice);
        return focus;
    }

    auto slots = ui.child(host, "Xlist_Custom00_Lay10");
    if (!slots) slots = ui.child(host, "UIXlistEquip");
    auto candidates = visible_rows(ui, slots, "Item_List");
    std::erase_if(candidates, [&](const auto& row) {
        return ui.first_text(row, {"Txt_List00", "Txt_List", "TxtName"}).empty();
    });
    auto slot = painted_marker(ui, candidates, {"Border_Cursor"});
    if (!slot && candidates.size() == 1) slot = candidates.front();
    auto colour = ui.child(host, "Shop_Custom_Color");
    if (!colour) colour = ui.child(host, "UIXlistColor");
    if (ui.rendered(colour)) {
        focus.value = labelled(ui.first_text(colour, {"Txt_Cap00", "TextBox_Caption"}),
                               ui.first_text(colour, {"Txt_Color", "TextBox_Name"}));
    }
    focus.screen = std::move(title);
    focus.item = ui.first_text(slot, {"Txt_List00", "Txt_List", "TxtName"});
    focus.detail = development_stats(ui, host);
    focus.selection_key = selection_key({slot, {}});
    return focus;
}

}

bool ShopMenus::Settle::observe(const ObjectRef& next, std::string_view text, unsigned required)
{
    if (owner != next || key != text) {
        owner = next;
        key = text;
        polls = 0;
    }
    if (polls < required) ++polls;
    return polls == required;
}

void ShopMenus::reset()
{
    *this = {};
}

Focus ShopMenus::list(const ReadContext& context)
{
    auto& ui = context.ui;
    if (context.transition || context.gameplay || ring_visible(ui)) return {};
    for (const auto kind : {"Shop_Top_C", "Mgame_Top_C", "Shop_Top01_C"}) {
        for (const auto& host : ui.instances(kind)) {
            if (!ui.rendered(host) || ui.visibility(host) != 0) continue;
            const auto rows = mode_rows(ui, host);
            if (rows.empty()) continue;
            const bool minigame = std::string_view(kind) == "Mgame_Top_C";
            const auto id = minigame ? ui.cursor(host, "GetSelectItem") : std::nullopt;
            ObjectRef row;
            if (id && *id >= 7 && *id <= 14) {
                row = mini_game_row(ui, host, *id);
            } else {
                for (const auto& candidate : rows) {
                    const auto state = ui.cursor(candidate, "GetState");
                    if (!state || !selected_mode(*state)) continue;
                    if (row) return Focus{host};
                    row = candidate;
                }
            }
            Focus focus{host};
            focus.item = row_name(ui, row);
            if (focus.item.empty()) return Focus{host};
            if (std::string_view(kind) == "Shop_Top01_C") {
                focus.screen = phrase({ui.first_text(host, {"Txt_List00"}),
                    ui.first_text(host, {"Txt_Cap01"}), ui.first_text(host, {"Txt_Num_Lv"})});
            }
            if (minigame) focus.detail = mini_game_detail(ui, host);
            focus.selection_key = selection_key({row, id});
            return focus;
        }
    }
    return {};
}

Focus ShopMenus::common(const ReadContext& context)
{
    if (context.transition) return {};
    auto& ui = context.ui;
    const auto host = live_pane(ui, "Shop_Cmn_C");
    if (!host) return {};
    auto rows = visible_rows(ui, host, "WL_Xlist_Bar04");
    if (rows.empty()) rows = owned_rows(ui, host, "Xlist_Bar04_C");
    const auto row = painted_marker(ui, rows, {"Ins_Cursor_Fad", "WL_Ins_Cursor_Fad"});
    Focus focus{host};
    focus.item = row_name(ui, row);
    if (focus.item.empty()) return {};
    const auto& language = context.language;
    focus.screen = ui.first_text(host, {"WL_Txt_Title", "Txt_Title"});
    focus.value = phrase({
        ui.first_text(row, {"Txt_Num_Price", "WL_Txt_Num_Price"}),
        format_label(language, "shop_buy_fmt", row_number(ui, row)),
        format_label(language, "shop_have_fmt", ui.first_text(row, {"Txt_Num_Have", "WL_Txt_Num_Have"})),
        ui.first_text(row, {"Txt_Sold_Out", "WL_Txt_Sold_Out"}),
        wallet(context, host),
    });
    focus.detail = phrase({ui.first_text(host, {"WL_Txt_Detail", "Txt_Detail"}),
                           ui.first_text(host, {"WL_Txt_Stock", "Txt_Stock"})});
    focus.selection_key = std::to_string(row.generation);
    return focus;
}

Focus ShopMenus::minigame_rewards(const ReadContext& context)
{
    // The race reward page: a passive sheet of condition/reward rows, paged with LB/RB.
    auto& ui = context.ui;
    const auto host = ui.first_on_screen("Mgame_Win00_C");
    if (!host || !ui.rendered(host)) return {};
    // Long lines scroll as a marquee, drawn from a sub-text the plain readers skip.
    const auto rich = [&](const ObjectRef& bar, std::string_view member) {
        const auto widget = ui.child(bar, member);
        if (!ui.rendered(widget)) return std::string{};
        std::string found;
        for (const auto part : {"mainTxt", "ExMainTxt", "SubTxt", "ExSubTxt"}) {
            auto text = ui.property_text(ui.child(widget, part), "Text");
            if (found.empty() && !text.empty()) found = std::move(text);
        }
        return speak_text(found);
    };
    std::string rows;
    for (const auto member : {"Mgame_Bar00", "Mgame_Bar00_C_0", "Mgame_Bar00_C_1", "Mgame_Bar00_C_2", "Mgame_Bar00_C_9"}) {
        const auto bar = ui.child(host, member);
        if (!ui.rendered(bar)) continue;
        auto condition = rich(bar, "Txt_Detail");
        const auto reward = rich(bar, "Txt_Item");
        if (condition.empty() && reward.empty()) continue;
        if (ui.rendered(ui.child(bar, "Icon_Clear_S")))
            condition = context.language.text("story_task_done") + " " + condition;
        if (!rows.empty()) rows += ". ";
        rows += phrase({condition, reward});
    }
    // After a race the same sheet shows the ranking: ten Mgame_Bar01_C rows
    // (rank, name, time) drawn from a list, not from the sheet's own tree.
    // The racer's row draws its highlighted copy (Txt_Name01) instead of the
    // plain name; failing that, it holds the time the result sheet just showed.
    if (rows.empty()) {
        struct Rank { int place; std::string name, time; bool own{}; };
        std::vector<Rank> ranks;
        const auto bars = ui.instances("Mgame_Bar01_C");
        for (const auto& bar : bars) {
            if (!ui.rendered(bar)) continue;
            const auto place = widget_text(ui, bar, "Txt_Rank");
            Rank rank{0, widget_text(ui, bar, "Txt_Name"), widget_text(ui, bar, "Txt_Pt")};
            if (rank.name.empty()) {
                rank.name = widget_text(ui, bar, "Txt_Name01");
                rank.time = widget_text(ui, bar, "Txt_Pt01");
                rank.own = !rank.name.empty();
            }
            for (const char digit : place)
                if (digit >= '0' && digit <= '9' && rank.place < 1000) rank.place = rank.place * 10 + (digit - '0');
            if (rank.place && !rank.name.empty()) ranks.push_back(std::move(rank));
        }
        std::sort(ranks.begin(), ranks.end(), [](const Rank& a, const Rank& b) { return a.place < b.place; });
        // The rows slide in one by one: wait for the whole table, 1 to N.
        if (!ranks.empty() && (ranks.size() != bars.size() || ranks.front().place != 1 ||
                               ranks.back().place != static_cast<int>(ranks.size())))
            return Focus{host, widget_text(ui, host, "Txt_Cap00")};
        std::string own_time;
        for (const auto& result : ui.instances("Mgame_Result_C")) {
            // The result sheet is already hidden here, so its text is read unrendered.
            own_time = speak_text(ui.text(ui.child(ui.child(result, "Txt_Num_Record"), "mainTxt")));
            if (!own_time.empty()) break;
        }
        auto own = std::find_if(ranks.begin(), ranks.end(), [](const Rank& rank) { return rank.own; });
        if (own == ranks.end())
            own = std::find_if(ranks.begin(), ranks.end(),
                               [&](const Rank& rank) { return !own_time.empty() && rank.time == own_time; });
        const auto line = [](const Rank& rank) { return phrase({std::to_string(rank.place), rank.name, rank.time}); };
        if (own != ranks.end()) {
            std::string ahead;
            if (own != ranks.begin()) ahead = line(*std::prev(own));
            if (own - ranks.begin() > 1) ahead = line(ranks.front()) + ". " + ahead;
            // "9 of 10, Goku, 1'28.828", then the times to beat.
            const auto place = format(context.language.text("race_count"),
                                      {std::to_string(own->place), std::to_string(ranks.size())});
            return Focus{host, widget_text(ui, host, "Txt_Cap00"), phrase({place, own->name, own->time}),
                         {}, ahead, {}, own_time};
        }
        // Slower than the whole table: the racer is not listed.
        if (!ranks.empty() && !own_time.empty())
            return Focus{host, widget_text(ui, host, "Txt_Cap00"),
                         format(context.language.text("race_unranked"), {own_time}), {},
                         line(ranks.front()) + ". " + line(ranks.back()), {}, own_time};
        for (const auto& rank : ranks) {
            if (!rows.empty()) rows += ". ";
            rows += line(rank);
        }
    }
    // Known gap: the condition and reward lines paint through a path no text
    // getter reaches, so an unreadable page still announces itself and its page.
    const auto page = widget_text(ui, host, "Txt_Page");
    return Focus{host, widget_text(ui, host, "Txt_Cap00"), rows.empty() ? page : phrase({page, rows}),
                 {}, {}, {}, page};
}

Focus ShopMenus::info(const ReadContext& context)
{
    if (context.transition) return {};
    auto& ui = context.ui;
    const auto host = live_pane(ui, "Shop_Info_C");
    if (!host) return {};
    auto rows = numbered_rows(ui, host, "Xlist_Bar05_", 8);
    if (rows.empty()) rows = owned_rows(ui, host, "Xlist_Bar05_C");
    const auto row = painted_marker(ui, rows, {"Ins_Cursor_Fad", "SelectCursor"});
    Focus focus{host};
    focus.item = row_name(ui, row);
    if (focus.item.empty()) return {};
    focus.screen = ui.first_text(host, {"Txt_Title", "HeaderTitle", "WL_Title"});
    focus.value = phrase({row_number(ui, row),
        ui.first_text(row, {"Txt_Sold_Out", "SoldOutText"}), wallet(context, host)});
    focus.detail = ui.first_text(host, {"Txt_Detail", "TexDetail"});
    focus.selection_key = std::to_string(row.generation);
    return focus;
}

Focus ShopMenus::shop(const ReadContext& context)
{
    if (context.transition) return {};
    auto& ui = context.ui;
    for (const auto& host : ui.instances("Shop_Top_C")) {
        if (!ui.rendered(host) || ui.visibility(host) != 0) continue;
        const auto items = ui.child(host, "WidgetSkillList");
        const auto selection = selected(ui, items);
        if (!selection.index && !selection.row) continue;
        Focus focus{host};
        const auto name = row_name(ui, selection.row);
        if (name.empty()) return focus;
        focus.screen = context.language.text("shop");
        focus.item = phrase({name, row_number(ui, selection.row)});
        focus.value = wallet(context, host);
        focus.selection_key = selection_key(selection);
        return focus;
    }
    return {};
}

Focus ShopMenus::training(const ReadContext& context)
{
    auto& ui = context.ui;
    const auto host = context.transition ? ObjectRef{} : live_pane(ui, "Shop_Training_C");
    const auto list = ui.child(host, "Xlist_List05_Lay7");
    const auto title = ui.first_text(list, {"Txt_Title", "TxtTitle"});
    if (title.empty()) {
        empty_training_ = {};
        return {};
    }
    const auto selection = selected(ui, list);
    Focus focus{host};
    focus.item = ui.first_text(host, {"Txt_Cap00"});
    if (focus.item.empty()) focus.item = row_name(ui, selection.row);
    const auto tab = ui.first_text(host, {"Txt_Cap01"});
    if (focus.item.empty()) {
        const auto rows = visible_rows(ui, list, "ListPlateCtn");
        if (std::ranges::any_of(rows, [&](const auto& row) { return !row_name(ui, row).empty(); })) {
            empty_training_ = {};
            return focus;
        }
        if (!empty_training_.observe(host, tab, 4)) return focus;
        focus.screen = phrase({title, tab});
        focus.item = context.language.text("list_empty");
        return focus;
    }
    empty_training_ = {};
    focus.screen = phrase({title, tab});
    focus.value = phrase({
        format_label(context.language, "ki_required_fmt", ui.first_text(host, {"Txt_Cap03"})),
        phrase({ui.first_text(host, {"Txt_Recommend"}), ui.first_text(host, {"Txt_Num_Lv"})}),
        ui.first_text(ui.child(host, "Start_Quest_Bar00_00"), {"Txt_Progress"}),
    });
    focus.detail = phrase({ui.first_text(host, {"Txt_Detail"}), ui.first_text(host, {"Txt_Task"}),
                           ui.first_text(host, {"Txt_Cond"})});
    focus.selection_key = selection_key(selection);
    return focus;
}

Focus ShopMenus::trainroom(const ReadContext& context)
{
    if (context.transition) return {};
    auto& ui = context.ui;
    for (const auto& pane : training_panes) {
        const auto host = live_pane(ui, pane.kind);
        if (!host) continue;
        const auto items = widget(ui, host, pane.list);
        const auto choice = selected(ui, items);
        Focus focus{host};
        focus.item = widget_text(ui, host, pane.name);
        if (focus.item.empty()) focus.item = row_name(ui, choice.row);
        if (focus.item.empty()) continue;
        const auto title = ui.first_text(items, {"Txt_Title", "TxtTitle"});
        const auto tab = pane.tab.empty() ? std::string{} : widget_text(ui, host, pane.tab);
        focus.screen = phrase({title, tab});
        focus.selection_key = selection_key(choice);
        focus.detail = pane.tasks == 0 ? remodel_detail(ui, host) : training_detail(ui, host, pane);
        return focus;
    }
    return {};
}

Focus ShopMenus::develop(const ReadContext& context)
{
    if (context.transition) return {};
    auto& ui = context.ui;
    if (const auto result = live_pane(ui, "Shop_Develop_Result_C", false)) {
        auto message = ui.first_text(result, {"Txt_Detail00", "TextBox_Message"});
        if (!message.empty()) {
            Focus focus{result};
            focus.screen = ui.first_text(result, {"Txt_Titl00", "TextBox_Title"});
            focus.item = std::move(message);
            focus.detail = development_stats(ui, result);
            return focus;
        }
    }
    if (const auto custom = live_pane(ui, "Shop_Develop_Custom_C")) {
        const auto name = ui.first_text(custom, {"Txt_Titl00", "TextBox_Name"});
        if (!name.empty()) return customization(ui, custom, name);
    }
    const auto host = live_pane(ui, "Shop_Develop_Dev_C");
    if (!host) return {};
    auto items = ui.child(host, "Xlist_List_00_Lay9");
    if (!items) items = ui.child(host, "UIXlistItem");
    const auto choice = selected(ui, items);
    const auto title = ui.first_text(items, {"Txt_Title", "TxtTitle"});
    Focus focus{host};
    focus.item = ui.first_text(host, {"Txt_Title00", "TextBox_CaptionName"});
    if (focus.item.empty()) focus.item = row_name(ui, choice.row);
    if (focus.item.empty()) return title.empty() ? Focus{} : Focus{host};
    focus.screen = title;
    const auto materials = development_materials(ui, host);
    focus.detail = phrase({development_stats(ui, host), materials});
    focus.selection_key = phrase({selection_key(choice), materials});
    return focus;
}

Focus ShopMenus::quest_retry(const ReadContext& context)
{
    auto& ui = context.ui;
    const auto host = (context.transition || context.gameplay) ? ObjectRef{} :
        live_pane(ui, "AT_UIQuestRetry");
    if (!host) {
        retry_ = {};
        return {};
    }
    const auto list = ui.child(host, "Xlist_List07_Lay8");
    const auto selection = selected(ui, list);
    const auto main = ui.first_text(host, {"Txt_Story_Main"});
    Focus focus{host};
    focus.item = phrase({ui.first_text(selection.row, {"Txt_List00"}),
                         ui.first_text(selection.row, {"Txt_List01"})});
    if (focus.item.empty()) focus.item = main;
    if (focus.item.empty()) {
        retry_ = {};
        return {};
    }
    const auto description = ui.first_text(host, {"Txt_Story_Detail"});
    if (main != focus.item) append(focus.detail, main);
    append(focus.detail, description, ". ");
    const auto episodes = array_text(ui, host, "Txt_Story_Sub_List");
    if (!episodes.empty()) append(focus.detail, phrase({
        translation(context.language, "questretry_substories", "Episodes"), episodes}), ". ");
    const auto battles = array_text(ui, host, "Txt_List_Battle_List");
    if (!battles.empty()) append(focus.detail, phrase({
        translation(context.language, "questretry_battles", "Battles"), battles}), ". ");
    focus.selection_key = phrase({selection_key(selection), focus.item, main, description});
    if (!retry_.observe(host, focus.selection_key, 3)) return Focus{host};
    focus.screen = ui.first_text(host, {"Txt_Cap00"});
    if (focus.screen.empty()) focus.screen = translation(context.language, "questretry_screen", "Time machine");
    return focus;
}

namespace {

// The game's placeholder for a recipe not learned yet: "¿?"/"???" for names, "---" for values.
bool placeholder(std::string_view text)
{
    bool marks = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto c = static_cast<unsigned char>(text[i]);
        if (c == 0xC2 && i + 1 < text.size() && static_cast<unsigned char>(text[i + 1]) == 0xBF) {
            ++i;  // UTF-8 inverted question mark
            marks = true;
        } else if (c == '?' || c == '-') {
            marks = true;
        } else if (c != '/' && c != ' ') {
            return false;
        }
    }
    return marks;
}

}

Focus ShopMenus::cooking(const ReadContext& context)
{
    auto& ui = context.ui;
    if (context.transition) {
        cooking_entry_ = {};
        return {};
    }
    ObjectRef body;
    ObjectRef notice;
    std::string notice_text;
    for (const auto& host : ui.instances("Shop_Cook_C")) {
        if (!body && ui.rendered(host) && ui.visibility(host) == 0) body = host;
        const auto banner = ui.child(host, "WL_CookingComp");
        if (ui.rendered(banner)) {
            notice_text = ui.first_text(banner, {"WL_Text"});
            if (!notice_text.empty()) {
                notice = banner;
                break;
            }
        }
        const auto result = ui.child(host, "WL_CookingResult");
        if (ui.rendered(result)) {
            notice_text = array_text(ui, result, "TextBoxCtn");
            if (!notice_text.empty()) {
                notice = result;
                break;
            }
        }
    }
    if (notice != notice_owner_ || notice_text != notice_text_) {
        notice_owner_ = notice;
        notice_text_ = std::move(notice_text);
        notice_spoken_ = false;
    }
    if (notice && !notice_spoken_) {
        Focus focus{notice};
        focus.item = notice_text_;
        focus.selection_key = std::to_string(notice.generation);
        return focus;
    }
    if (!body || context.gameplay || ring_visible(ui) ||
        !mode_rows(ui, ui.child(body, "WL_CookingTop")).empty()) {
        cooking_entry_ = {};
        return {};
    }

    const auto panel = ui.child(body, "CookMenuList");
    const auto list = ui.child(panel, "WL_Shop_Cmn_List");
    const auto selection = selected(ui, list);
    if (!selection.index && !selection.row) {
        cooking_entry_ = {};
        return {};
    }
    Focus focus{body};
    focus.item = ui.first_text(panel, {"WL_CookWin_Cap_Title"});
    const auto item = row_name(ui, selection.row);
    if (focus.item.empty()) focus.item = item;
    if (focus.item.empty()) {
        cooking_entry_ = {};
        return {};
    }
    if (!cooking_entry_.observe(body, {}, 5)) return Focus{body};

    focus.screen = phrase({context.language.header(13), ui.first_text(panel, {"WL_Txt_GenreTitle"})});
    focus.selection_key = phrase({selection_key(selection), focus.item});
    if (placeholder(focus.item)) {
        // A banquet not learned yet: every field is a placeholder, so say what it means instead
        // of reading "¿?, ---, ---/---" (HD play session 2026-12-05).
        focus.item = context.language.text("cook_unknown");
        return focus;
    }
    if (!item.empty() && speak_text(focus.item) == speak_text(item)) focus.value = row_number(ui, selection.row);
    for (const auto member : {"Txt_Detail00_01", "Txt_Detail00_02", "Txt_Detail00_03",
         "Txt_Detail01_01", "Txt_Detail01_02", "Txt_Detail01_03", "Txt_Detail02"})
        if (auto text = ui.first_text(body, {member}); !placeholder(text)) append(focus.detail, text);
    for (unsigned i = 0; i < 32; ++i) {
        const auto ingredient = ui.child(body, numbered("Shop_Cmn_Bar_01_", i));
        if (!ingredient) break;
        if (ui.rendered(ingredient) && !placeholder(row_name(ui, ingredient)))
            append(focus.detail, phrase({row_name(ui, ingredient), row_number(ui, ingredient)}));
    }
    if (auto text = ui.first_text(body, {"Txt_Detail03"}); !placeholder(text)) append(focus.detail, text);
    return focus;
}

void ShopMenus::set_foreground(const Focus& focus, bool announced)
{
    if (announced && notice_owner_ && focus.owner == notice_owner_ && focus.item == notice_text_)
        notice_spoken_ = true;
}

}
