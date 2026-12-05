#include "shell_menus.h"

namespace kakarot::native {
namespace {

using namespace std::chrono_literals;

std::string two_digits(unsigned value)
{
    return (value < 10 ? "0" : "") + std::to_string(value);
}

bool belongs(std::string_view candidate, std::string_view owner)
{
    return !owner.empty() && candidate.size() > owner.size() && candidate.starts_with(owner) &&
           (candidate[owner.size()] == '.' || candidate[owner.size()] == ':');
}

void add_sentence(std::string& output, const std::string& line)
{
    if (line.empty()) return;
    if (!output.empty()) output += ". ";
    output += line;
}

}

bool ShellMenus::Settled::ready(const ObjectRef& current, const std::string& text)
{
    if (current != owner || text != key) {
        owner = current;
        key = text;
        samples = 1;
    } else if (samples < 3) {
        ++samples;
    }
    return samples == 3 && !key.empty();
}

void ShellMenus::reset()
{
    auto spoken = std::move(guide_spoken_);
    *this = {};
    guide_spoken_ = std::move(spoken);
}

Focus ShellMenus::memory(const ReadContext& context)
{
    auto& ui = context.ui;
    const auto host = ui.first_on_screen("Field_Memory_C");
    if (!host) return {};
    const auto page = ui.first_text(host, {"Txt_Msg"});
    if (page.empty()) return {};
    return Focus{host, ui.first_text(host, {"Txt_Title"}), page};
}

Focus ShellMenus::pause(const ReadContext& context, bool behind)
{
    auto& ui = context.ui;
    const auto host = ui.first_on_screen("Xcmn_Pause_C");
    const auto visibility = host ? ui.visibility(host) : std::nullopt;
    // The pause is left SelfHitTestInvisible (4) after a submenu closes, and while one is open
    // (seen on HD first; the Original showed the same silence on 2026-12-05).
    // The early entry takes only Visible; the late one (registered after every submenu reader)
    // takes 4 too, so it speaks only when no submenu above it has anything to say.
    if (!host || !(visibility == std::uint8_t{0} || (behind && visibility == std::uint8_t{4}))) return {};
    const auto heading = context.language.text("paused");
    const auto rows = ui.children(host, "ListBarArray");
    // Cursor index: 0x43c on Original, +0x38 on HD like every other widget field. HD keeps every
    // row's cursor marker drawn, so without the index the marker fallback below reads all rows.
    {
        const auto cursor = ui.raw<std::int32_t>(host, ui.hd() ? 0x474 : 0x43c);
        if (cursor && *cursor >= 0 && *cursor < 5) {
            auto row = static_cast<std::size_t>(*cursor) < rows.size() ? rows[*cursor] : ObjectRef{};
            if (!row) row = ui.child(host, "List_Bar0" + std::to_string(*cursor));
            auto label = ui.first_text(row, {"Txt_List"});
            if (!label.empty()) return Focus{host, heading, std::move(label)};
        }
    }

    std::string labels;
    std::string active;
    unsigned selected = 0;
    for (unsigned i = 0; i < 5; ++i) {
        auto row = i < rows.size() ? rows[i] : ObjectRef{};
        if (!row) row = ui.child(host, "List_Bar0" + std::to_string(i));
        if (!ui.rendered(row)) continue;
        const auto label = ui.first_text(row, {"Txt_List"});
        if (label.empty()) continue;
        labels = phrase({labels, label});
        if (ui.rendered(ui.child(row, "Pnl_Curs_All")) ||
            ui.rendered(ui.child(row, "Ins_Cursor_Fad"))) {
            active = label;
            ++selected;
        }
    }
    if (labels.empty()) return {};
    return Focus{host, heading, selected == 1 ? std::move(active) : std::move(labels)};
}

Focus ShellMenus::loading(const ReadContext& context)
{
    auto& ui = context.ui;
    const auto host = ui.first_on_screen("Loading_C");
    if (host != loading_) {
        loading_ = host;
        loading_at_ = {};
        loading_text_.clear();
    }
    if (!host) return {};
    if (context.now >= loading_at_) {
        loading_at_ = context.now + 300ms;
        loading_text_.clear();
        std::string previous;
        const auto prefix = ui.path(host);
        for (const auto widget : ui.instances("Xcmn_MultiLineText_C")) {
            if (!belongs(ui.path(widget), prefix)) continue;
            auto text = ui.active_text(widget);
            if (text.empty() || text == previous) continue;
            loading_text_ = phrase({loading_text_, text});
            previous = std::move(text);
        }
    }
    return Focus{host, {}, loading_text_};
}

Focus ShellMenus::dlc(const ReadContext& context)
{
    auto& ui = context.ui;
    const auto host = !context.gameplay ? ui.first_on_screen("Start_DLC_C") : ObjectRef{};
    if (!host || (ui.visibility(host) && ui.visibility(host) != 0)) {
        dlc_ = {};
        return {};
    }
    const auto name = ui.first_text(host, {"Txt_Title", "TxtTitle"});
    if (!dlc_.ready(host, name)) return Focus{host};
    const auto title = ui.first_text(host, {"Txt_Cap00", "TxtCap00"});
    const auto summary = ui.first_text(host, {"Txt_Story", "TxtSummary"});
    const auto description = ui.first_text(host, {"Txt_Ditaile", "TxtDetails"});
    return Focus{host, title.empty() ? context.language.start_list(14) : title, name,
                 ui.first_text(host, {"Txt_State"}), phrase({summary, description})};
}

Focus ShellMenus::story(const ReadContext& context)
{
    auto& ui = context.ui;
    const auto host = !context.gameplay ? ui.first_on_screen("Start_Quest_C") : ObjectRef{};
    if (!host) {
        story_ = {};
        return {};
    }
    const bool tasks = ui.on_screen(ui.child(host, "All_Win_Task")) &&
                       !ui.on_screen(ui.child(host, "All_Win_Story"));
    std::string title;
    if (tasks) {
        for (unsigned i = 0; i < 13; ++i) {
            auto task = ui.first_text(host, {"Txt_Story_Task" + two_digits(i)});
            if (task.empty()) continue;
            // Each objective has a check box; a ticked one is already done.
            const auto check = ui.child(host, "Xmenu_Check" + two_digits(i));
            if (ui.rendered(ui.child(check, "ImageCheck01")))
                task = context.language.text("story_task_done") + " " + task;
            add_sentence(title, task);
        }
    } else {
        title = ui.first_text(host, {"Txt_Quest_title", "Txt_Quest_title01"});
    }
    if (title.empty()) {
        story_ = {};
        return {};
    }
    if (!story_.ready(host, (tasks ? "task/" : "story/") + title)) return Focus{host};

    const auto tab = ui.first_text(host, {"Txt_Cap01"});
    if (tasks) {
        const auto category = ui.first_text(host, {"Txt_Cap03", "Txt_Cap04"});
        const auto progress = ui.first_text(host, {"Txt_Progress"});
        return Focus{host, phrase({context.language.start_list(4), tab, category, progress}), std::move(title)};
    }
    const auto kind = ui.first_text(host, {"Txt_Cap00"});
    const auto recommend = ui.first_text(host, {"Txt_Recommend"});
    const auto level = ui.first_text(host, {"Txt_Num_Lv"});
    const auto summary = ui.first_text(host, {"Txt_Detail", "Txt_Detail00"});
    std::string detail;
    if (!summary.empty()) detail = phrase({ui.first_text(host, {"Txt_Cap02"}), summary});
    std::string rewards;
    for (const auto& bar : ui.children(host, "UIRewardBar_List")) {
        if (!ui.rendered(bar)) continue;
        const auto name = ui.first_text(bar, {"TextBox_Reward", "Txt_Reward"});
        const auto amount = ui.first_text(bar, {"TextBox_Num", "Txt_Num"});
        if (!name.empty()) rewards = phrase({rewards, name, amount});
    }
    if (!rewards.empty()) add_sentence(detail, phrase({ui.first_text(host, {"Txt_Reward"}), rewards}));
    return Focus{host, phrase({context.language.start_list(4), tab}), std::move(title),
                 phrase({kind, recommend, level}), std::move(detail)};
}

Focus ShellMenus::quantity(const ReadContext& context)
{
    auto& ui = context.ui;
    const auto host = ui.first_on_screen("Xcmn_Win02_C");
    const auto input = ui.child(host, "UIListItem_Input");
    if (!ui.rendered(input)) return {};
    const auto numerator = ui.first_text(input, {"Txt_Num_Mole"});
    if (numerator.empty()) return {};
    const auto denominator = ui.first_text(input, {"Txt_Num_Denomi"});
    auto values = denominator.empty() ? numerator : numerator + "/" + denominator;
    const auto before = ui.first_text(host, {"Txt_Num_Lv00"});
    const auto after = ui.first_text(host, {"Txt_Num_Lv01"});
    values = phrase({values, before, after});
    for (const auto& row : ui.panel_children(ui.child(host, "VBox_Container"))) {
        if (row == input || !ui.rendered(row)) continue;
        const auto a = ui.first_text(row, {"Txt_Num_Mole"});
        const auto b = ui.first_text(row, {"Txt_Num_Denomi"});
        if (a.empty() && b.empty()) continue;
        const auto label = ui.first_text(row, {"Txt_List"});
        const auto progress = !a.empty() && !b.empty() ? a + "/" + b : a.empty() ? b : a;
        values = phrase({values, label, progress});
    }
    return Focus{host, ui.first_text(host, {"Txt_Detail_Item"}),
                 ui.first_text(input, {"Txt_Item_List"}), std::move(values)};
}

Focus ShellMenus::guide(const ReadContext& context, bool repeat)
{
    auto& ui = context.ui;
    const auto host = ui.first_on_screen("Battle_Tips_Tutorial_C");
    if (host != guide_) {
        guide_ = host;
        guide_headers_.clear();
        guide_candidate_.clear();
        guide_at_ = {};
    }
    if (!host || (!repeat && context.now < guide_at_)) return {};
    guide_at_ = context.now + 300ms;
    std::vector<ObjectRef> rows;
    for (unsigned i = 0; i < 9; ++i) {
        const auto row = ui.child(host, "Battle_Tips_List_0" + std::to_string(i));
        if (ui.rendered(row)) rows.push_back(row);
    }
    if (rows.empty()) {
        guide_candidate_.clear();
        return {};
    }
    const auto path = ui.path(host);
    if (guide_headers_.empty() && !path.empty()) {
        for (const auto& text : ui.instances("CFUIMultiLineTextBox")) {
            const auto child_path = ui.path(text);
            if (belongs(child_path, path) && child_path.find("Battle_Tips_List") == std::string::npos)
                guide_headers_.push_back(text);
        }
    }
    std::string line;
    for (const auto& header : guide_headers_) {
        const auto text = ui.visible_text(header);
        if (!text.empty() && text != line) line = phrase({line, text});
    }
    unsigned read = 0;
    for (const auto& row : rows) {
        const auto caption = ui.first_text(row, {"Txt_Operat"});
        const auto glyph = ui.child(row, "Txt_Btn");
        auto keys = ui.visible_text(ui.child(glyph, "ExMainTxt"));
        if (keys.empty()) keys = ui.visible_text(glyph);
        if (keys.empty() && caption.empty()) continue;
        ++read;
        line = phrase({line, keys, caption});
    }
    if (read == 0 && !path.empty()) {
        for (const auto& node : ui.instances("CFUIMultiLineTextBox")) {
            if (!ui.rendered(node)) continue;
            const auto child_path = ui.path(node);
            if (belongs(child_path, path) && child_path.find("Battle_Tips_List") != std::string::npos)
                line = phrase({line, ui.visible_text(node)});
        }
    }
    if (line.empty()) {
        guide_candidate_.clear();
        return {};
    }
    const bool settled = line == guide_candidate_;
    guide_candidate_ = line;
    if (!repeat && (!settled || guide_spoken_.contains(line))) return {};
    Focus focus{host, {}, std::move(line)};
    focus.interrupt = false;
    focus.protected_notice = true;
    return focus;
}

void ShellMenus::guide_announced(const Focus& focus)
{
    if (focus.owner == guide_ && !focus.item.empty()) guide_spoken_.insert(focus.item);
}

}
