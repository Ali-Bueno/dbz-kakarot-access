#include "notices.h"

#include <algorithm>

namespace kakarot::native {
namespace {

using namespace std::chrono_literals;

void append(std::vector<std::string>& lines, std::string text)
{
    if (!text.empty() && std::ranges::find(lines, text) == lines.end())
        lines.push_back(std::move(text));
}

bool under(std::string_view child, std::string_view owner)
{
    return !owner.empty() && child.starts_with(owner) && child.size() > owner.size() &&
        (child[owner.size()] == '.' || child[owner.size()] == ':');
}

Focus reward(Ui& ui)
{
    auto host = ui.first_on_screen("Quest_Sub_Reward_C");
    if (!host) host = ui.first_on_screen("AT_UIQuestSubReward");
    if (!host) return {};
    auto heading = ui.first_text(host, {"Txt_Title"});
    const auto window = ui.child(host, "Xcmn_Win01");
    const auto native_window = ui.child(host, "UIRewardWindow");
    if (heading.empty()) heading = ui.first_text(window, {"Txt_Title", "WL_TxtTitle"});
    if (heading.empty()) heading = ui.first_text(native_window, {"Txt_Title", "WL_TxtTitle"});
    struct RewardLine {
        float y{};
        std::string text;
    };
    const auto path = ui.path(host);
    std::vector<RewardLine> rows;
    for (const auto& row : ui.instances("Xcmn_Win01_List_C")) {
        if (!ui.rendered(row) || !under(ui.path(row), path)) continue;
        auto label = ui.first_text(row, {"Txt_Item"});
        if (label.empty()) continue;
        const auto point = ui.canvas_position(row);
        rows.push_back({point ? (*point)[1] : 0.0f,
                        phrase({label, ui.first_text(row, {"Txt_Num"})})});
    }
    if (rows.empty()) return Focus{host};
    if (rows.size() < 2 && heading.empty()) return Focus{host};
    std::stable_sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.y < b.y; });
    Focus focus{host};
    append(focus.announcements, std::move(heading));
    for (auto& row : rows) append(focus.announcements, std::move(row.text));
    return focus;
}

// True unless a panel between the widget and its WidgetTree root is faded out. The telop's
// In_INST/Out_INST animate All_Quest_Main_Telop's RenderOpacity, not the host's: the next
// credit's text is filled in while that panel is at 0 (player report 2026-12-07).
bool panels_rendered(Ui& ui, ObjectRef widget)
{
    for (int depth = 0; depth < 8; ++depth) {
        const auto panel = ui.child(ui.child(widget, "Slot"), "Parent");
        if (!panel) return true;
        if (ui.on_screen(panel) && !ui.rendered(panel)) return false;
        widget = panel;
    }
    return true;
}

// The side quest window (UAT_UIQuestSub): the same sheet offers a quest and, on finishing it, shows
// its title, description and rewards with nothing but a button to go on. The choice reader speaks
// the offer; the finished sheet has no choice, so nothing read it (player report, 2026-12-10).
Focus quest_window(Ui& ui)
{
    auto host = ui.first_on_screen("Quest_Sub_C");
    if (!host) host = ui.first_on_screen("AT_UIQuestSub");
    if (!host) return {};
    // The window fades its panels out and keeps their text.
    const auto shown = [&](const ObjectRef& owner, std::initializer_list<std::string_view> names) {
        for (const auto name : names) {
            const auto widget = ui.child(owner, name);
            if (!ui.rendered(widget) || !panels_rendered(ui, widget)) continue;
            if (auto line = speak_text(ui.text(widget)); !line.empty()) return line;
        }
        return std::string{};
    };
    Focus focus{host};
    auto rewards = quest_rewards(ui, host);
    const auto detail = shown(host, {"TextBox_Detail", "Txt_Detail"});
    // Both blocks on show: one alone is a window on its way in or out.
    if (detail.empty() || rewards.empty() ||
        shown(host, {"TextBox_RewardTitle", "Txt_Cap"}).empty()) return focus;
    append(focus.announcements, shown(host, {"TextBox_Title", "Txt_Title00", "TextBox_DetailTitle", "Dmy_Title"}));
    append(focus.announcements, detail);
    append(focus.announcements, std::move(rewards));
    return focus;
}

Focus telop(Ui& ui)
{
    constexpr std::array slots{
        "Telop_Txt_L_Top00", "Telop_Txt_L_Top01", "Telop_Txt_L_Top02",
        "Telop_Txt_R_Top00", "Telop_Txt_R_Top01", "Telop_Txt_R_Top02",
        "Telop_Txt_L_Bottom00", "Telop_Txt_L_Bottom01", "Telop_Txt_L_Bottom02",
        "Telop_Txt_R_Bottom00", "Telop_Txt_R_Bottom01", "Telop_Txt_R_Bottom02",
    };
    Focus focus;
    for (const auto& host : ui.instances("Quest_Main_Telop_C")) {
        if (!ui.rendered(host)) continue;
        if (!focus.owner) focus.owner = host;
        for (const auto member : slots) {
            const auto row = ui.child(host, member);
            if (!ui.rendered(row) || !panels_rendered(ui, row)) continue;
            const auto label = ui.first_text(row, {"Txt_Caption"});
            const auto name = ui.first_text(row, {"Txt_Name", "Txt_Name_Foreign_Lang00"});
            append(focus.announcements, phrase({label, name}));
        }
    }
    return focus;
}

Focus quest_card(Ui& ui)
{
    const auto host = ui.first_on_screen("AT_UIQuestMainStart");
    Focus focus{host};
    append(focus.announcements, ui.first_text(host, {"TitleText"}));
    return focus;
}

Focus introduction(Ui& ui)
{
    const auto host = ui.child(ui.root(UiRoot::Field), "InfoName");
    if (!ui.rendered(host)) return {};
    const auto core = ui.child(host, "InfoCoreCtn");
    Focus focus{host};
    const auto name = ui.first_text(core, {"NameTxt", "NameTxt_Large"});
    const auto alias = ui.first_text(core, {"PopularNameTxt", "PopularNameTxt_Large"});
    append(focus.announcements, phrase({name, alias}));
    return focus;
}

// The banner a town or landmark shows as the player enters it.
Focus place(Ui& ui)
{
    const auto host = ui.child(ui.root(UiRoot::Field), "InfoArea");
    const auto name = ui.child(host, "TextBox_Area");
    if (!ui.rendered(host) || !ui.rendered(name) || !panels_rendered(ui, name)) return {};
    Focus focus{host};
    append(focus.announcements, ui.first_text(host, {"TextBox_Area"}));
    return focus;
}

Focus assault(const ReadContext& context)
{
    auto& ui = context.ui;
    const auto host = ui.child(ui.root(UiRoot::Field), "AssaultEvent_Gauge");
    if (!ui.rendered(host)) return {};
    Focus focus{host};
    append(focus.announcements, ui.first_text(host, {"GaugeHeaderText"}));
    append(focus.announcements, ui.first_text(host, {"AreaEntryWarningText"}));
    append(focus.announcements, ui.first_text(host, {"CaughtWarningText"}));
    const auto count = ui.first_text(ui.child(host, "DroneCountText"), {"DroneCountText"});
    if (!count.empty()) {
        auto caption = context.language.text("assault_drone_count");
        if (const auto at = caption.find("%s"); at != std::string::npos) caption.replace(at, 2, count);
        else caption = phrase({caption, count});
        append(focus.announcements, std::move(caption));
    }
    return focus;
}

Focus battle_result(Ui& ui)
{
    const auto host = ui.first_on_screen("Battle_Result_C");
    const auto label = ui.first_text(host, {"ImgLangExp"});
    if (label.empty()) return {};
    std::string rank;
    for (const auto member : {"RateIcon", "RateLowIcon"}) {
        const auto token = ui.texture(ui.child(host, member));
        const auto split = token.rfind('_');
        if (split == std::string::npos) continue;
        const auto value = std::string_view(token).substr(split + 1);
        if (value == "S" || value == "SS" || value == "A" || value == "B" ||
            value == "C" || value == "D" || value == "Z") {
            rank = value;
            break;
        }
    }
    std::string number;
    for (const auto& digit : ui.children(host, "CounterCtn")) {
        if (!ui.rendered(digit)) continue;
        const auto token = ui.texture(digit);
        if (token.empty() || token.back() < '0' || token.back() > '9') {
            number.clear();
            break;
        }
        number += token.back();
    }
    Focus focus{host};
    append(focus.announcements, phrase({rank, label, number}));
    return focus;
}

Focus toasts(Ui& ui)
{
    Focus focus;
    for (bool alternate : {false, true}) {
        for (const auto& host : ui.instances(alternate ? "Info_Log02_C" : "Info_Log_C")) {
            if (!ui.rendered(host)) continue;
            if (!focus.owner) focus.owner = host;
            for (unsigned i = 0; i < 5; ++i) {
                const auto name = (alternate ? "Info_Log_Bar_0" : "Info_Log_Bar0") + std::to_string(i);
                const auto row = ui.child(host, name);
                if (!ui.rendered(row)) continue;
                append(focus.announcements, ui.first_text(row, {alternate ? "TextBox" : "Txt00"}));
            }
        }
    }
    return focus;
}

Focus fish_result(const ReadContext& context)
{
    auto& ui = context.ui;
    const auto host = ui.first_on_screen("Mgame_Result_C");
    if (!host) return {};
    Focus focus{host};
    const auto time = ui.first_text(host, {"TxtNumRecord", "Txt_Num_Record"});
    const auto best = ui.first_text(host, {"TxtNumBest", "Txt_Num_Best"});
    if (!time.empty()) append(focus.announcements, phrase({ui.first_text(host, {"TxtHeadRecord", "Txt_Cap"}), time}));
    if (!best.empty()) append(focus.announcements, phrase({ui.first_text(host, {"TxtHeadBest", "Txt_Best"}), best}));
    if (!time.empty() && time == best)
        append(focus.announcements, context.language.text("result_new_record"));
    const auto skill = ui.first_text(host, {"WL_Txt_Name_Skll"});
    if (!skill.empty()) {
        const auto learned = ui.first_text(host, {"WL_Txt_Cap04", "Txt_Cap04"});
        append(focus.announcements, phrase({learned, ui.first_text(host, {"WL_Txt_Name_Char"}), skill}));
        append(focus.announcements, ui.first_text(host, {"WL_Txt_Detail"}));
    }
    const auto caught = ui.first_text(host, {"TxtName", "Txt_Name"});
    if (!caught.empty())
        append(focus.announcements, phrase({ui.first_text(host, {"TxtCap00", "Txt_Cap00"}), caught}));
    auto rows = ui.children(host, "InfoLogBarList");
    if (rows.empty()) {
        for (unsigned i = 0; i < 10; ++i) {
            const auto row = ui.child(host, "Xlist_Bar02_0" + std::to_string(i));
            if (!row) break;
            rows.push_back(row);
        }
    }
    auto heading = ui.first_text(host, {"TxtCap01", "Txt_Cap01"});
    for (const auto& row : rows) {
        if (!ui.rendered(row)) continue;
        const auto item = ui.first_text(row, {"Txt_List"});
        if (item.empty()) continue;
        append(focus.announcements, phrase({heading, item, ui.first_text(row, {"Txt_Num"})}));
        heading.clear();
    }
    return focus;
}

}

std::string quest_rewards(Ui& ui, const ObjectRef& window)
{
    std::string rewards;
    const auto add = [&](const ObjectRef& row) {
        if (!ui.rendered(row)) return;
        const auto name = ui.first_text(row, {"TextBox_Name", "Txt_Item"});
        if (!name.empty()) rewards = phrase({rewards, name + ' ' + ui.first_text(row, {"TextBox_Num", "Txt_Num"})});
    };
    const auto rows = ui.children(window, "UIListParts_List");
    for (const auto& row : rows) add(row);
    if (rows.empty()) {
        for (unsigned i = 0; i < 6; ++i) add(ui.child(window, "List_Parts0" + std::to_string(i)));
    }
    if (rewards.empty()) return {};
    return phrase({ui.first_text(window, {"TextBox_RewardTitle", "Txt_Cap"}), rewards});
}

Focus Notices::read(const ReadContext& context, Notice notice)
{
    auto& ui = context.ui;
    Focus candidate;
    auto retain = 100ms;
    unsigned samples = 1;
    bool requeue = true;
    // How long a line must stay on screen without a break before it is spoken.
    Clock::duration settle{};
    switch (notice) {
    case Notice::Reward: candidate = reward(ui); retain = 300ms; break;
    // Offering a quest, the sheet is up for a moment before its Yes/No: leave it to that.
    case Notice::QuestWindow: candidate = quest_window(ui); retain = 2s; settle = 1500ms; break;
    case Notice::Telop: candidate = telop(ui); break;
    case Notice::QuestCard: candidate = quest_card(ui); break;
    // A character card stays up for seconds; skipping a cinematic fires its card for an instant
    // (HD, 2026-12-05: "Píkoro, el rival de Goku" spoken right after a skip). Wait it out.
    case Notice::Intro: candidate = introduction(ui); retain = 30s; samples = 2; requeue = false; settle = 700ms; break;
    case Notice::Place: candidate = place(ui); retain = 2s; samples = 2; settle = 300ms; break;
    case Notice::Assault: candidate = assault(context); retain = 3s; break;
    case Notice::BattleResult: candidate = battle_result(ui); retain = 500ms; break;
    // The pooled bars flash their old text for a poll when the HUD comes back after a load.
    case Notice::Toast: candidate = toasts(ui); retain = 1500ms; settle = 300ms; break;
    case Notice::FishResult: candidate = fish_result(context); retain = 500ms; break;
    case Notice::Count: return {};
    }
    const auto now = context.now;
    auto& state = notices_[static_cast<std::size_t>(notice)];
    if (state.owner && candidate.owner && state.owner != candidate.owner) state.lines.clear();
    if (candidate.owner) state.owner = candidate.owner;
    std::erase_if(state.lines, [&](const auto& entry) {
        const auto& [line, seen] = entry;
        return now - seen.last >= retain && std::ranges::find(candidate.announcements, line) ==
            candidate.announcements.end();
    });
    std::erase_if(candidate.announcements, [&](const auto& line) {
        auto [it, inserted] = state.lines.try_emplace(line, Seen{now, now});
        auto& seen = it->second;
        if (now - seen.last > 300ms) seen.first = now;  // a break restarts the settle wait
        seen.last = now;
        if (seen.samples < samples) ++seen.samples;
        return seen.spoken || seen.samples < samples || now - seen.first < settle;
    });
    if (candidate.announcements.empty()) return {};
    candidate.interrupt = false;
    candidate.no_requeue = !requeue;
    return candidate;
}

void Notices::announced(Notice notice, const Focus& focus)
{
    auto& state = notices_[static_cast<std::size_t>(notice)];
    if (focus.owner != state.owner) return;
    for (const auto& line : focus.announcements) {
        if (const auto found = state.lines.find(line); found != state.lines.end())
            found->second.spoken = true;
    }
}

void Notices::reset()
{
    // A toast read before a load is not news after it.
    auto toasts = std::move(notices_[static_cast<std::size_t>(Notice::Toast)]);
    notices_ = {};
    notices_[static_cast<std::size_t>(Notice::Toast)] = std::move(toasts);
}

}
