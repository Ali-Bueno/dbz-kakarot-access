#include "entry_menus.h"

#include <algorithm>
#include <array>

namespace kakarot::native {
namespace {

using namespace std::chrono_literals;

constexpr std::uint8_t interactive = 0;
constexpr unsigned title_confirmation_polls = 3;
constexpr auto title_settle = 2500ms;
constexpr auto title_boot_complete = 5s;
constexpr auto dialog_close_grace = 700ms;
constexpr std::string_view title_rows[] = {
    "Gametitle_List00", "Gametitle_List01", "Gametitle_List02",
    "Gametitle_List03", "Gametitle_List04", "Gametitle_List05",
    // HD adds "Tienda", pushing "Salir del juego" to a seventh row (census 2026-12-05).
    "Gametitle_List06",
};
constexpr std::string_view gameover_rows[] = {
    "List_Bar00", "List_Bar01", "List_Bar02", "List_Bar03", "List_Bar04", "List_Bar05",
};

bool visible_root(Ui& ui, const ObjectRef& widget)
{
    return ui.rendered(widget) && ui.in_viewport(widget) != false;
}

ObjectRef first_root(Ui& ui, std::string_view kind)
{
    for (const auto& candidate : ui.instances(kind))
        if (visible_root(ui, candidate)) return candidate;
    return {};
}

ObjectRef title_widget(Ui& ui)
{
    const auto host = ui.child(ui.root(UiRoot::Title), "UIGameTitleWidget");
    if (visible_root(ui, host)) return host;
    if (const auto main = first_root(ui, "Gametitle_C")) return main;
    // DRAGON BALL CARD WARRIORS, the card game launched from the title, has its own title.
    return first_root(ui, "C_Gametitle_C");
}

std::string visible_line(Ui& ui, const ObjectRef& owner, std::string_view member)
{
    return ui.visible_text(ui.child(owner, member));
}

std::string rendered_line(Ui& ui, const ObjectRef& owner, std::string_view member)
{
    const auto widget = ui.child(owner, member);
    return ui.rendered(widget) ? ui.active_text(widget) : std::string{};
}

void append_line(std::string& text, std::string_view line)
{
    if (line.empty()) return;
    if (!text.empty()) text += ", ";
    text += line;
}

std::string format_numbers(std::string pattern, std::initializer_list<int> values)
{
    std::size_t position = 0;
    for (const auto value : values) {
        position = pattern.find("%d", position);
        if (position == std::string::npos) break;
        const auto replacement = std::to_string(value);
        pattern.replace(position, 2, replacement);
        position += replacement.size();
    }
    return pattern;
}

ObjectRef save_widget(const ReadContext& context)
{
    auto& ui = context.ui;
    if (!context.gameplay) {
        const auto host = ui.at_path(ui.root(UiRoot::Title), {
            "TitleLoadMenuComponent", "m_xLoadMenu", "m_UIStartSaveLoad",
        });
        if (visible_root(ui, host)) return host;
    }

    const auto manager = ui.root(UiRoot::MenuManager);
    for (const auto source : {"m_xSaveMenu", "m_xLoadMenu"}) {
        const auto host = ui.at_path(manager, {source, "m_UIStartSaveLoad"});
        if (visible_root(ui, host)) return host;
    }

    if (const auto host = first_root(ui, "AT_UIStartSaveLoad")) return host;
    return first_root(ui, "Start_Save_Load_C");
}

struct SaveSelection {
    ObjectRef row;
    std::optional<std::int32_t> logical_index;
};

SaveSelection save_selection(Ui& ui, const ObjectRef& host)
{
    const auto window = ui.children(host, "UISaveLoadBar_List");
    if (window.empty()) return {};

    // Original runtime diff and HD bind/navigation at 0x1f75380/0x1f7a1a0.
    // BarParam_List.Num bounds the data list, including the rendered empty slots.
    const auto index_offset = ui.hd() ? 0x448u : 0x410u;
    const auto index = ui.raw<std::int32_t>(host, index_offset);
    const auto scroll = ui.raw<std::int32_t>(host, index_offset + 4);
    const auto position = ui.raw<std::int32_t>(host, index_offset + 8);
    const auto count = ui.raw<std::int32_t>(host, ui.hd() ? 0x438 : 0x400);
    if ((index && *index < 0) || (scroll && *scroll < 0) ||
        (count && (*count <= 0 || (index && *index >= *count)))) return {};

    if (index && position && scroll) {
        if (*position < 0 || static_cast<std::size_t>(*position) >= window.size() ||
            *index - *scroll != *position) return {};
        const auto row = window[static_cast<std::size_t>(*position)];
        if (ui.rendered(row)) return {row, *index};
        return {};
    }

    ObjectRef selected;
    for (std::size_t i = 0; i < window.size(); ++i) {
        if (count && scroll && static_cast<std::int64_t>(*scroll) +
                                  static_cast<std::int64_t>(i) >= *count) break;
        const auto row = window[i];
        if (!ui.rendered(row) || !ui.rendered(ui.child(row, "Border_Cursor"))) continue;
        if (selected) return {};
        selected = row;
    }
    // The fallback identifies a rendered bar. Its pooled position cannot name a save slot.
    return {selected, std::nullopt};
}

// The label, and whether it starts with the slot's own name ("Save data 03").
std::pair<std::string, bool> save_label(const ReadContext& context, const ObjectRef& row)
{
    auto& ui = context.ui;
    if (ui.rendered(ui.child(row, "Canvas_None"))) {
        // Title-screen bars put "Sin Imagen" (the thumbnail) in Txt_Nodata and
        // the real "no saved data" caption in Txt_None, under a slot name Txt_Cap00.
        auto caption = ui.first_text(row, {"Txt_None", "TextBox_CaptionNone", "Txt_Nodata"});
        if (caption.empty()) caption = context.language.text("saveload_empty");
        const auto slot = visible_line(ui, row, "Txt_Cap00");
        return {phrase({slot, caption}), !slot.empty()};
    }
    if (!ui.rendered(ui.child(row, "Canvas_Detail")) &&
        !ui.rendered(ui.child(row, "Canvas_Title"))) return {};

    const auto title = visible_line(ui, row, "TextBox_Title");
    const auto name = visible_line(ui, row, "TextBox_Name");
    if (title.empty() || name.empty()) return {};
    return {phrase({title, name, visible_line(ui, row, "TextBox_Level"),
                    visible_line(ui, row, "TextBox_Area"), visible_line(ui, row, "TextBox_PlayTime"),
                    visible_line(ui, row, "TextBox_TimeStamp")}), true};
}

ObjectRef gameover_widget(Ui& ui)
{
    const auto host = ui.child(ui.root(UiRoot::Field), "Gameover");
    return visible_root(ui, host) ? host : first_root(ui, "Gameover_C");
}

std::optional<std::int64_t> gameover_index(Ui& ui, const ObjectRef& host)
{
    if (const auto index = ui.integer(host, "CurrentSelectIndex")) return index;
    // HD reflection names this field at 0x418. Read HD through its reflected type.
    if (ui.hd()) return std::nullopt;
    return ui.raw<std::int32_t>(host, 0x3e0);
}

struct WindowKind {
    std::string_view class_name;
    std::string_view manager_member;
};

constexpr WindowKind windows[] = {
    {"Xcmn_Win01_C", "GameWindowCore"},
    {"Xcmn_Win00_C", "SystemWindowCore"},
    {"Xcmn_Win02_C", "NumberWindowCore"},
    // DRAGON BALL CARD WARRIORS' confirmation window has no manager member.
    {"C_Xcmn_Win00_C", {}},
    // System notices ("A controller was disconnected…") pause the game; their text is rich text.
    {"Xcmn_Win_System_C", {}},
};

std::vector<ObjectRef> window_candidates(Ui& ui, const WindowKind& kind)
{
    const auto owner = kind.manager_member.empty() ? ObjectRef{}
        : ui.child(ui.root(UiRoot::Windows), kind.manager_member);
    auto candidates = ui.instances(kind.class_name);
    if (owner) {
        std::erase(candidates, owner);
        candidates.insert(candidates.begin(), owner);
    }
    return candidates;
}

std::string_view game_instance_path(std::string_view path)
{
    constexpr std::string_view instance_name = "BP_ATGameInstance_C_";
    for (std::size_t begin = 0; begin < path.size();) {
        const auto end = path.find_first_of(".:", begin);
        const auto segment = path.substr(begin, end == std::string_view::npos ? end : end - begin);
        if (segment.starts_with(instance_name)) return path.substr(0, end);
        if (end == std::string_view::npos) break;
        begin = end + 1;
    }
    return {};
}

struct DialogChoice {
    ObjectRef selected;
    std::string label;
    bool present{};
    bool selectable_item{};
};

DialogChoice read_choices(Ui& ui, const ObjectRef& host)
{
    std::vector<ObjectRef> rows;
    for (const auto pool : {"WL_TextPlateCtn", "ChoicePlateCtn", "UIChoice_List"}) {
        for (const auto& row : ui.children(host, pool)) {
            if (ui.rendered(row) && std::ranges::find(rows, row) == rows.end())
                rows.push_back(row);
        }
    }
    if (rows.empty()) {
        const auto host_path = ui.path(host);
        const auto owner = game_instance_path(host_path);
        if (!owner.empty()) {
            for (const auto& row : ui.instances("Xcmn_Win00_Choice_C")) {
                if (!ui.rendered(row)) continue;
                const auto path = ui.path(row);
                const auto end = path.find_last_of(".:");
                if (end != std::string::npos && std::string_view(path).substr(0, end) == owner)
                    rows.push_back(row);
            }
        }
    }

    // The card game's window has two fixed buttons instead of a row pool.
    for (const auto member : {"Button_No", "Button_Yes"}) {
        const auto button = ui.child(host, member);
        if (ui.rendered(button)) rows.push_back(button);
    }
    // Pooled rows stay rendered without text; only labelled rows are choices.
    std::erase_if(rows, [&](const ObjectRef& row) {
        return ui.first_text(row, {"Txt_Choice", "ChoiceTxt", "Txt_Decision"}).empty();
    });

    DialogChoice choice;
    choice.present = !rows.empty();
    for (const auto& row : rows) {
        const bool marked = ui.rendered(ui.child(row, "Img_Xwin01_List")) ||
            ui.rendered(ui.child(row, "BasePlate")) || ui.rendered(ui.child(row, "Ins_Decision_On"));
        if (!marked) continue;
        if (choice.selected) return {{}, {}, true, false};
        choice.selected = row;
        choice.label = ui.first_text(row, {"Txt_Choice", "ChoiceTxt", "Txt_Decision"});
    }
    if (choice.present) return choice;

    // Reward rows and the gift picker share these plates. A rendered cursor identifies a picker.
    for (const auto& row : ui.children(host, "WL_ItemPlateCtn")) {
        if (!ui.rendered(row) || (!ui.rendered(ui.child(row, "ImgXwin01List")) &&
                                 !ui.rendered(ui.child(row, "Img_Xwin01_List")))) continue;
        if (choice.selected) return {{}, {}, true, true};
        choice.selected = row;
        choice.present = choice.selectable_item = true;
        choice.label = phrase({visible_line(ui, row, "ItemName"), visible_line(ui, row, "ItemNum")});
    }
    return choice;
}

struct DialogView {
    ObjectRef host;
    DialogChoice choice;
    std::string title;
    std::vector<std::string> body;
    bool title_modal{};
    bool guide{};
};

// A window listing Xcmn_Win01_List_C rows (difficulty, wishes) belongs to the
// choice-list reader; global Yes/No rows left over from earlier prompts stay
// rendered beside it and must not be read as its choices.
bool list_window(Ui& ui, const ObjectRef& host)
{
    for (const auto& row : ui.children(host, "WL_ItemPlateCtn"))
        if (ui.rendered(row) && ui.kind(row) == "Xcmn_Win01_List_C" && !visible_line(ui, row, "Txt_Item").empty())
            return true;
    return false;
}

DialogView read_dialog(Ui& ui, const ObjectRef& host, bool gameplay)
{
    DialogView view;
    if (!visible_root(ui, host) || list_window(ui, host)) return view;
    view.host = host;
    view.title_modal = ui.hd() && !gameplay && ui.visibility(host) == interactive;
    view.choice = read_choices(ui, host);
    view.title = rendered_line(ui, host, "Txt_Title");
    if (view.title.empty()) view.title = rendered_line(ui, host, "WL_TxtTitle");

    if (view.title_modal) {
        for (const auto member : {"Txt_Detail", "WL_TxtDetail", "Txt_Help", "WL_TxtHelp",
                                  "TextBox_Caption"}) {
            auto line = rendered_line(ui, host, member);
            if (line.empty()) continue;
            view.body.push_back(std::move(line));
            break;
        }
        return view;
    }

    for (const auto member : {"Txt_Detail", "Txt_Msg", "WL_TxtDetail", "TextBox_Caption", "Txt_Detail_Item",
                              "TextBox_OldNum", "TextBox_NewNum", "Txt_Help", "WL_TxtHelp", "WL_WorkText",
                              "Txt_00"}) {
        const auto node = ui.child(host, member);
        const bool system_text = std::string_view{member} == "Txt_00";
        if (gameplay && !system_text && !view.choice.present && ui.rendered(ui.child(node, "ExMainTxt")) &&
            !ui.rendered(ui.child(node, "mainTxt"))) view.guide = true;
        auto line = rendered_line(ui, host, member);
        if (!line.empty() && std::ranges::find(view.body, line) == view.body.end())
            view.body.push_back(std::move(line));
    }
    return view;
}

DialogView active_dialog(const ReadContext& context)
{
    auto& ui = context.ui;
    DialogView visible;
    for (const auto& kind : windows) {
        for (const auto& host : window_candidates(ui, kind)) {
            auto view = read_dialog(ui, host, context.gameplay);
            if (view.guide || (!view.choice.present && view.title.empty() && view.body.empty())) continue;
            if (view.title_modal || view.choice.present) return view;
            if (!visible.host) visible = std::move(view);
        }
    }
    return visible;
}

std::vector<std::string> reward_lines(const ReadContext& context, const ObjectRef& host)
{
    auto& ui = context.ui;
    std::vector<std::string> lines;
    const auto add = [&](std::string line) {
        if (!line.empty() && std::ranges::find(lines, line) == lines.end())
            lines.push_back(std::move(line));
    };
    for (const auto& row : ui.children(host, "WL_ItemPlateCtn")) {
        if (ui.rendered(row))
            add(phrase({rendered_line(ui, row, "ItemName"), rendered_line(ui, row, "ItemNum")}));
    }
    for (const auto& row : ui.children(host, "WL_LinkListPlateCtn")) {
        if (ui.rendered(row)) add(rendered_line(ui, row, "LinkNameText"));
    }
    for (const auto& row : ui.children(host, "WL_CheckPlateCtn")) {
        if (ui.rendered(row)) add(rendered_line(ui, row, "TxtList"));
    }
    for (const auto& row : ui.children(host, "WL_TextCmuCtn")) {
        if (!ui.rendered(row)) continue;
        const auto name = ui.first_text(row, {"Txt_Name", "WL_CharName"});
        if (name.empty()) continue;
        const auto level = rendered_line(ui, row, "Txt_Num00");
        if (level.empty()) {
            add(name);
            continue;
        }
        auto caption = context.language.text("commu_lv");
        if (const auto position = caption.find("%s"); position != std::string::npos)
            caption.replace(position, 2, level);
        add(phrase({name, caption}));
    }
    const auto detail = ui.child(host, "WL_DetailReward");
    if (ui.rendered(detail))
        add(phrase({rendered_line(ui, detail, "TxtReward"), rendered_line(ui, detail, "TxtName"),
                    rendered_line(ui, detail, "TxtNum")}));
    return lines;
}

}

void EntryMenus::clear_title()
{
    title_owner_ = {};
    title_first_row_ = {};
    title_since_ = {};
    title_polls_ = 0;
    title_settled_ = false;
}

void EntryMenus::clear_dialog()
{
    dialog_owner_ = {};
    dialog_absent_.reset();
    notice_lines_.clear();
    pending_notice_lines_.clear();
}

void EntryMenus::reset()
{
    clear_title();
    boot_done_ = false;
    agreement_owner_ = {};
    agreement_document_.reset();
    agreement_language_.clear();
    agreement_page_key_.clear();
    agreement_page_text_.clear();
    clear_dialog();
}

void EntryMenus::begin_poll(const ReadContext& context)
{
    if (context.transition) {
        reset();
    } else if (context.gameplay) {
        clear_title();
        boot_done_ = false;
    }
}

void EntryMenus::set_foreground(const Focus& focus, bool announced)
{
    if (focus.owner != title_owner_) clear_title();
    if (focus.owner != agreement_owner_) agreement_owner_ = {};
    if (announced && focus.owner == dialog_owner_)
        notice_lines_.insert(pending_notice_lines_.begin(), pending_notice_lines_.end());
    pending_notice_lines_.clear();
}

Focus EntryMenus::choice_list(const ReadContext& context)
{
    if (context.transition) return {};
    auto& ui = context.ui;
    for (const auto& host : window_candidates(ui, windows[0])) {
        if (!visible_root(ui, host)) continue;
        // Claim the window only with a single readable selection: the same
        // window also hosts plain Yes/No prompts, which the dialog reader speaks.
        ObjectRef selected;
        bool ambiguous = false;
        std::string listed;
        for (const auto& row : ui.children(host, "WL_ItemPlateCtn")) {
            if (!ui.rendered(row) || ui.kind(row) != "Xcmn_Win01_List_C") continue;
            // Pooled spare rows stay drawn, highlight plate included, with no label.
            const auto label = visible_line(ui, row, "Txt_Item");
            if (label.empty()) continue;
            const auto line = phrase({label, visible_line(ui, row, "Txt_Num")});
            listed = listed.empty() ? line : listed + ". " + line;
            if (!ui.rendered(ui.child(row, "Img_Xwin01_List"))) continue;
            ambiguous = static_cast<bool>(selected);
            if (ambiguous) break;
            selected = row;
        }
        // Rows and no highlight: a reward sheet ("Recompensas por completar:
        // Be-vida, 3"). Its rows appear one by one, and a selectable list
        // draws its highlight within a frame or two, so read it once it has
        // stayed the same for a moment.
        if (!selected && !listed.empty()) {
            if (passive_list_ != host || passive_text_ != listed) {
                passive_list_ = host;
                passive_text_ = listed;
                passive_since_ = context.now;
            }
            if (context.now - passive_since_ < std::chrono::milliseconds(400)) return {};
            return {host, rendered_line(ui, host, "Txt_Title"), std::move(listed), {}, {}, {}, "sheet"};
        }
        if (passive_list_ == host) passive_list_ = {};
        if (!selected || ambiguous) continue;
        auto item = visible_line(ui, selected, "Txt_Item");
        if (item.empty()) continue;
        // Txt_Help describes the highlighted row (difficulty picker) unless the
        // window has its own item description (gift list: "Selecciona un regalo."
        // over "Aptitud de adulto +2, amistad +3"); then it is said once with the title.
        auto title = rendered_line(ui, host, "Txt_Title");
        auto help = rendered_line(ui, host, "Txt_Help");
        auto described = rendered_line(ui, host, "Txt_Detail_Item");
        if (!described.empty()) {
            title = phrase({title, help});
            help = std::move(described);
        }
        return {host, std::move(title), std::move(item), visible_line(ui, selected, "Txt_Num"),
                std::move(help), {}, std::to_string(selected.generation)};
    }
    passive_list_ = {};
    return {};
}

Focus EntryMenus::title(const ReadContext& context)
{
    if (context.transition || context.gameplay) return {};
    auto& ui = context.ui;
    const auto host = title_widget(ui);
    // The card game's title draws as SelfHitTestInvisible while it takes input.
    const bool cards = ui.kind(host) == "C_Gametitle_C";
    const auto visibility = host ? ui.visibility(host) : std::nullopt;
    if (!host || (visibility != interactive && !(cards && visibility == std::uint8_t{4}))) {
        clear_title();
        return {};
    }
    if (title_owner_ != host) {
        clear_title();
        title_owner_ = host;
        title_since_ = context.now;
        title_settled_ = boot_done_;
    }
    if (title_polls_ < title_confirmation_polls) ++title_polls_;

    ObjectRef selected;
    for (const auto member : title_rows) {
        const auto row = ui.child(host, cards ? "C_" + std::string(member) : std::string(member));
        if (!ui.rendered(row) || !ui.rendered(ui.child(row, "Txt_Select"))) continue;
        if (selected) return Focus{host};
        selected = row;
    }

    Focus focus{host};
    const auto item = ui.first_text(selected, {"Txt_List", "Txt_Select"});
    if (item.empty()) return focus;
    if (!title_first_row_) title_first_row_ = selected;
    const bool cursor_moved = selected != title_first_row_;
    const auto held = context.now - title_since_;
    if (cursor_moved || held >= title_boot_complete) boot_done_ = true;
    title_settled_ = title_settled_ || boot_done_ || held >= title_settle;
    if (title_polls_ < title_confirmation_polls || !title_settled_) return focus;

    focus.screen = context.language.text("main_menu");
    focus.item = item;
    focus.selection_key = std::to_string(selected.generation);
    return focus;
}

Focus EntryMenus::save_load(const ReadContext& context)
{
    if (context.transition) return {};
    const auto host = save_widget(context);
    if (!host) return {};

    Focus focus{host};
    const auto selected = save_selection(context.ui, host);
    if (!selected.row) return focus;
    const auto [label, named] = save_label(context, selected.row);
    if (label.empty()) return focus;
    if (selected.logical_index) {
        const std::string ordinal = std::to_string(static_cast<std::int64_t>(*selected.logical_index) + 1);
        // A named slot needs no number; an unnamed empty one keeps it so it stays distinct.
        focus.item = named ? label : phrase({ordinal, label});
        focus.selection_key = ordinal;
    } else {
        focus.item = label;
        focus.selection_key = std::to_string(selected.row.generation);
    }
    return focus;
}

Focus EntryMenus::agreement(const ReadContext& context)
{
    if (context.transition || context.gameplay) return {};
    auto& ui = context.ui;
    auto host = ui.at_path(title_widget(ui), {"ActorTitle", "AgreementDialog"});
    if (!ui.rendered(host)) host = first_root(ui, "AT_UIXcmnAgreement");
    if (!host || ui.visibility(host) != interactive) {
        agreement_owner_ = {};
        return {};
    }

    Focus focus{host};
    focus.screen = context.language.text("agreement_screen");
    // Committed page, count and document. The requested page during a flip is not visible yet.
    const auto offset = ui.hd() ? 0x5e0u : 0x5a8u;
    const auto page = ui.raw<std::int32_t>(host, offset);
    const auto count = ui.raw<std::int32_t>(host, offset + 8);
    const auto document = ui.raw<std::int32_t>(host, offset + 12);
    if (!page || !count || !document || *count <= 0 || *count >= 32 ||
        *page < 0 || *page >= *count || *document < 0 || *document > 15) return focus;

    const auto key = std::to_string(*document) + "/" + std::to_string(*page) + "/" +
                     std::to_string(*count);
    const bool document_changed = host != agreement_owner_ || document != agreement_document_ ||
                                  agreement_language_ != context.language.code();
    if (document_changed || key != agreement_page_key_) {
        agreement_page_text_ = format_numbers(context.language.text("agreement_page_fmt"),
                                             {*page + 1, *count});
        if (document_changed) {
            constexpr std::string_view labels[] = {
                "agreement_doc_eula", "agreement_doc_privacy", "agreement_doc_kpi", "agreement_doc_kpi",
            };
            const auto id = static_cast<std::size_t>(*document);
            const auto label = id < std::size(labels)
                ? context.language.text(labels[id])
                : format_numbers(context.language.text("agreement_doc_fmt"), {*document + 1});
            agreement_page_text_ = phrase({label, agreement_page_text_});
        }
        agreement_owner_ = host;
        agreement_document_ = document;
        agreement_language_ = context.language.code();
        agreement_page_key_ = key;
    }
    focus.item = agreement_page_text_;
    focus.selection_key = key;
    return focus;
}

Focus EntryMenus::gameover(const ReadContext& context)
{
    if (context.transition) return {};
    auto& ui = context.ui;
    const auto host = gameover_widget(ui);
    if (!host) return {};

    Focus focus{host};
    focus.screen = context.language.text("gameover");
    const auto index = gameover_index(ui, host);
    if (index) {
        if (*index < 0 || *index >= static_cast<std::int64_t>(std::size(gameover_rows))) return focus;
        const auto position = static_cast<std::size_t>(*index);
        const auto rows = ui.children(host, "SelectionWidgetArray");
        auto row = position < rows.size() ? rows[position] : ObjectRef{};
        if (!ui.live(row)) row = ui.child(host, gameover_rows[position]);
        if (ui.rendered(row)) {
            focus.item = visible_line(ui, row, "Txt_List");
            focus.selection_key = std::to_string(position);
        }
        return focus;
    }

    // If the index cannot be read, relay the shown menu once without guessing focus.
    for (const auto member : gameover_rows) {
        const auto row = ui.child(host, member);
        if (ui.rendered(row)) append_line(focus.item, visible_line(ui, row, "Txt_List"));
    }
    return focus;
}

Focus EntryMenus::dialog(const ReadContext& context)
{
    if (context.transition) return {};
    pending_notice_lines_.clear();
    if (dialog_absent_ && context.now - *dialog_absent_ >= dialog_close_grace) clear_dialog();
    auto view = active_dialog(context);
    if (!view.host) {
        if (!dialog_absent_) dialog_absent_ = context.now;
        return {};
    }
    if (view.host != dialog_owner_) clear_dialog();
    dialog_owner_ = view.host;
    dialog_absent_.reset();

    Focus focus{view.host};
    focus.screen = view.title;
    if (view.choice.present || !context.gameplay) {
        for (const auto& line : view.body) {
            if (line != view.title) append_line(focus.screen, line);
        }
        // "Recibiste los siguientes emblemas de alma:" opens outside free roam (after fishing), so
        // the list it announces must be read here too, not only on the gameplay-notice path.
        if (!view.choice.present) {
            for (const auto& line : reward_lines(context, view.host))
                if (line != view.title) append_line(focus.screen, line);
        }
        focus.item = view.choice.label;
        if (view.choice.selected)
            focus.selection_key = std::to_string(view.choice.selected.generation);
        if (view.choice.selectable_item)
            focus.detail = rendered_line(context.ui, view.host, "WL_TxtDetailItem");
        return focus;
    }

    // Gameplay notices can stay painted while the underlying menu is usable.
    // Speak fresh lines, then yield until the window closes or its content changes.
    focus.interrupt = false;
    focus.protected_notice = true;
    const auto stage = [&](const std::string& line) {
        if (line.empty() || notice_lines_.contains(line) ||
            std::ranges::find(pending_notice_lines_, line) != pending_notice_lines_.end()) return false;
        pending_notice_lines_.push_back(line);
        return true;
    };
    const bool titled = stage(view.title);
    for (const auto& line : view.body)
        if (stage(line) && line != view.title) append_line(focus.screen, line);
    if (titled || (!view.title.empty() && pending_notice_lines_.empty())) {
        for (const auto& line : reward_lines(context, view.host))
            if (stage(line) && line != view.title) append_line(focus.screen, line);
    }
    return pending_notice_lines_.empty() ? Focus{} : focus;
}

}
