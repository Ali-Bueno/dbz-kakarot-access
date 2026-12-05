#include "../entry_menus.h"

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>

using namespace kakarot;
using namespace kakarot::native;
using namespace std::chrono_literals;

namespace {

void require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

class FixtureUi final : public Ui {
public:
    struct Node {
        ObjectRef ref;
        std::string class_name;
        std::string object_path;
        std::string label;
        std::string active_label;
        bool exists{true};
        bool painted{true};
        std::optional<std::uint8_t> slate{std::uint8_t{0}};
        std::optional<bool> viewport;
        std::map<std::string, ObjectRef, std::less<>> members;
        std::map<std::string, std::vector<ObjectRef>, std::less<>> arrays;
        std::map<std::string, std::int64_t, std::less<>> numbers;
        std::map<std::uint32_t, std::int32_t> words;
    };

    explicit FixtureUi(bool hd_edition = false) : hd_edition_(hd_edition) {}

    ObjectRef add(std::string class_name, std::string path = {}, std::string label = {})
    {
        const auto id = static_cast<std::uint32_t>(nodes_.size() + 1);
        ObjectRef ref{id, 0x1000u + id * 0x10000u, 1, 1, id};
        Node value;
        value.ref = ref;
        value.class_name = std::move(class_name);
        value.object_path = std::move(path);
        value.label = std::move(label);
        nodes_.emplace(id, std::move(value));
        return ref;
    }

    ObjectRef attach(const ObjectRef& owner, std::string_view member, std::string label = {})
    {
        auto ref = add("Widget", {}, std::move(label));
        node(owner).members.emplace(member, ref);
        return ref;
    }

    Node& node(const ObjectRef& ref) { return nodes_.at(ref.index); }
    const Node& node(const ObjectRef& ref) const { return nodes_.at(ref.index); }
    bool hd() const override { return hd_edition_; }
    bool live(const ObjectRef& ref) const override
    {
        const auto found = nodes_.find(ref.index);
        return ref && found != nodes_.end() && found->second.exists && found->second.ref == ref;
    }
    ObjectRef capture(std::uintptr_t address) override
    {
        for (const auto& [id, n] : nodes_)
            if (n.ref.address == address && live(n.ref)) return n.ref;
        return {};
    }
    ObjectRef find(std::string_view path_) override
    {
        for (const auto& [id, n] : nodes_)
            if (n.object_path == path_ && live(n.ref)) return n.ref;
        return {};
    }
    std::vector<ObjectRef> instances(std::string_view class_name) override
    {
        std::vector<ObjectRef> matching;
        for (const auto& [id, n] : nodes_)
            if (n.class_name == class_name && live(n.ref)) matching.push_back(n.ref);
        return matching;
    }
    ObjectRef child(const ObjectRef& owner, std::string_view member) override
    {
        if (!live(owner)) return {};
        const auto& members = node(owner).members;
        const auto found = members.find(member);
        return found != members.end() && live(found->second) ? found->second : ObjectRef{};
    }
    std::vector<ObjectRef> children(const ObjectRef& owner, std::string_view member) override
    {
        if (!live(owner)) return {};
        const auto& arrays = node(owner).arrays;
        const auto found = arrays.find(member);
        return found != arrays.end() ? found->second : std::vector<ObjectRef>{};
    }
    std::optional<std::int64_t> integer(const ObjectRef& owner, std::string_view member) override
    {
        if (!live(owner)) return std::nullopt;
        const auto& numbers = node(owner).numbers;
        const auto found = numbers.find(member);
        return found != numbers.end() ? std::optional{found->second} : std::nullopt;
    }
    std::string property_text(const ObjectRef& owner, std::string_view member) override
    {
        return member == "Text" ? text(owner) : std::string{};
    }
    std::string name(const ObjectRef& ref) override
    {
        const auto full = path(ref);
        const auto split = full.find_last_of(".:");
        return split == std::string::npos ? full : full.substr(split + 1);
    }
    std::string kind(const ObjectRef& ref) override
    {
        return live(ref) ? node(ref).class_name : std::string{};
    }
    std::string path(const ObjectRef& ref) override
    {
        return live(ref) ? node(ref).object_path : std::string{};
    }
    std::string text(const ObjectRef& ref) override
    {
        return live(ref) ? node(ref).label : std::string{};
    }
    std::string active_text(const ObjectRef& ref) override
    {
        return live(ref) && !node(ref).active_label.empty() ? node(ref).active_label : text(ref);
    }
    std::optional<std::uint8_t> visibility(const ObjectRef& ref) override
    {
        return live(ref) ? node(ref).slate : std::nullopt;
    }
    std::optional<bool> in_viewport(const ObjectRef& ref) override
    {
        return live(ref) ? node(ref).viewport : std::nullopt;
    }
    bool on_screen(const ObjectRef& ref) override
    {
        const auto flag = visibility(ref);
        return flag && (*flag == 0 || *flag == 3 || *flag == 4);
    }
    bool rendered(const ObjectRef& ref) override
    {
        return on_screen(ref) && node(ref).painted;
    }
    bool read_bytes(const ObjectRef& owner, std::uint32_t offset,
                    std::span<std::byte> output) const override
    {
        if (!live(owner) || output.size() != sizeof(std::int32_t)) return false;
        const auto& words = node(owner).words;
        const auto value = words.find(offset);
        if (value == words.end()) return false;
        std::memcpy(output.data(), &value->second, sizeof(value->second));
        return true;
    }

private:
    const bool hd_edition_;
    std::map<std::uint32_t, Node> nodes_;
};

void title_reads_selected_row_after_boot_entry(const Language& language)
{
    FixtureUi ui(true);
    EntryMenus reader;
    const auto host = ui.add("Gametitle_C");
    const auto continue_row = ui.attach(host, "Gametitle_List00");
    ui.attach(continue_row, "Txt_List", "Continue");
    const auto continue_select = ui.attach(continue_row, "Txt_Select");
    const auto dlc_row = ui.attach(host, "Gametitle_List04");
    ui.attach(dlc_row, "Txt_List", "Transfer Save Data");
    const auto dlc_select = ui.attach(dlc_row, "Txt_Select");
    ui.node(dlc_select).slate = std::uint8_t{1};

    ReadContext context{ui, language, {}};
    const auto poll = [&](std::chrono::milliseconds elapsed) {
        context.now = Clock::time_point{} + elapsed;
        reader.begin_poll(context);
        auto focus = reader.title(context);
        reader.set_foreground(focus);
        return focus;
    };
    ui.node(host).slate = std::uint8_t{3};
    require(!poll(0ms).owner, "noninteractive intro title must yield");
    ui.node(host).slate = std::uint8_t{0};
    require(poll(100ms).item.empty() && poll(200ms).item.empty() && poll(300ms).item.empty(),
            "boot must hold the underlying title through short startup gaps");
    require(poll(2600ms).item == "Continue", "boot settle must read the visible Continue label");
    ui.node(continue_select).slate = std::uint8_t{1};
    ui.node(dlc_select).slate = std::uint8_t{0};
    require(poll(2700ms).item == "Transfer Save Data", "read the actual dynamic title label");
    reader.set_foreground(Focus{ui.add("Options")});
    require(poll(2800ms).item.empty() && poll(2900ms).item.empty(),
            "keep title confirmation on returning from an overlay");
    require(poll(3000ms).item == "Transfer Save Data", "cursor movement ends the boot hold");
    ui.node(host).viewport = false;
    require(!poll(3100ms).owner, "title detached from the viewport is not a foreground screen");
}

void save_reads_the_logical_ordinal_and_visible_slot(const Language& language, bool hd)
{
    FixtureUi ui(hd);
    EntryMenus reader;
    const auto host = ui.add(hd ? "Start_Save_Load_C" : "AT_UIStartSaveLoad");
    const auto first = ui.add("SaveBar");
    const auto second = ui.add("SaveBar");
    const auto third = ui.add("SaveBar");
    ui.node(host).arrays["UISaveLoadBar_List"] = {first, second, third};
    ui.attach(first, "Canvas_None");
    ui.attach(first, "Txt_Nodata", "Blank");
    const auto first_cursor = ui.attach(first, "Border_Cursor");
    ui.node(first_cursor).slate = std::uint8_t{1};
    const auto empty = ui.attach(third, "Canvas_None");
    ui.node(empty).slate = std::uint8_t{1};
    ui.attach(third, "Txt_Nodata", "No save data");
    ui.attach(third, "Canvas_Title");
    ui.attach(third, "TextBox_Title", "Auto Save");
    const auto name = ui.attach(third, "TextBox_Name", "Gohan");
    ui.attach(third, "TextBox_Level", "Level 28");
    const auto hidden_area = ui.attach(third, "TextBox_Area", "Outdated area");
    ui.node(hidden_area).slate = std::uint8_t{1};
    ui.attach(third, "TextBox_TimeStamp", "12:35");
    ui.attach(third, "Border_Cursor");
    ui.node(host).words = hd ? std::map<std::uint32_t, std::int32_t>{{0x448, 7}, {0x44c, 5}, {0x450, 2}, {0x438, 8}}
                            : std::map<std::uint32_t, std::int32_t>{{0x410, 7}, {0x414, 5}, {0x418, 2}, {0x400, 8}};

    const ReadContext context{ui, language, {}};
    const auto focus = reader.save_load(context);
    require(focus.owner == host && focus.item == "Auto Save, Gohan, Level 28, 12:35",
            "save reader must read the selected bar's visible values without a redundant ordinal");
    ui.node(name).painted = false;
    require(reader.save_load(context).item.empty(), "do not announce a half-filled recycled bar");
    ui.node(empty).slate = std::uint8_t{0};
    require(reader.save_load(context).item == "8, No save data",
            "a rendered empty slot wins over stale filled text");
    const auto count_offset = hd ? 0x438u : 0x400u;
    ui.node(host).words[count_offset] = 7;
    require(reader.save_load(context).item.empty(), "do not announce a pooled row beyond the logical end");
    ui.node(host).words[count_offset] = 8;
    ui.node(host).words[hd ? 0x448u : 0x410u] = 6;
    require(reader.save_load(context).item.empty(), "a conflicting index and window cursor must wait for paint");
    ui.node(host).words.clear();
    require(reader.save_load(context).item == "No save data",
            "a rendered cursor without a logical index cannot supply a slot number");
    ui.node(first_cursor).slate = std::uint8_t{0};
    require(reader.save_load(context).item.empty(), "ambiguous highlighted save rows must wait");
    ui.node(host).viewport = false;
    require(!reader.save_load(context).owner, "a cleared save viewport must release the reader");
}

void dialog_follows_the_active_renderer_and_shared_owner(const Language& language)
{
    FixtureUi ui(true);
    EntryMenus reader;
    const auto host = ui.add("Xcmn_Win01_C", "/Engine/Transient.BP_ATGameInstance_C_4:Xcmn_Win01_C_0");
    const auto detail = ui.attach(host, "Txt_Detail", "Old parked plain text");
    ui.node(detail).active_label = "Checking the original save.";
    const auto first = ui.add("Xcmn_Win00_Choice_C",
                              "/Engine/Transient.BP_ATGameInstance_C_4:Xcmn_Win00_Choice_C_3");
    const auto second = ui.add("Xcmn_Win00_Choice_C",
                               "/Engine/Transient.BP_ATGameInstance_C_4:Xcmn_Win00_Choice_C_6");
    const auto stale = ui.add("Xcmn_Win00_Choice_C",
                              "/Engine/Transient.BP_ATGameInstance_C_4:OtherWidget.Xcmn_Win00_Choice_C_7");
    const auto other = ui.add("Xcmn_Win00_Choice_C",
                              "/Engine/Transient.BP_ATGameInstance_C_3:Xcmn_Win00_Choice_C_1");
    ui.attach(stale, "Txt_Choice", "Nested stale");
    ui.attach(stale, "Img_Xwin01_List");
    ui.attach(other, "Txt_Choice", "Old world");
    ui.attach(other, "Img_Xwin01_List");
    ui.attach(first, "Txt_Choice", "Transfer");
    ui.attach(second, "Txt_Choice", "Keep current data");
    const auto first_highlight = ui.attach(first, "Img_Xwin01_List");
    const auto second_highlight = ui.attach(second, "Img_Xwin01_List");
    ui.node(first).slate = ui.node(second).slate = std::uint8_t{1};

    ReadContext context{ui, language, {}};
    const auto notice = reader.dialog(context);
    require(notice.owner == host && notice.screen == "Checking the original save.",
            "the HD transfer modal must speak its active renderer and own the foreground");
    require(reader.dialog(context).screen == notice.screen, "an open modal must preserve its repeat snapshot");
    ui.node(detail).active_label = "Transfer save data?";
    ui.node(first).slate = ui.node(second).slate = std::uint8_t{0};
    ui.node(first_highlight).slate = std::uint8_t{1};
    auto focus = reader.dialog(context);
    require(focus.screen == "Transfer save data?" && focus.item == "Keep current data",
            "a confirmation must read the highlighted choice from the same direct owner");
    ui.node(second_highlight).slate = std::uint8_t{1};
    require(reader.dialog(context).item.empty(), "do not choose the first row while the cursor is unresolved");
    ui.node(host).viewport = false;
    require(!reader.dialog(context).owner, "an off-viewport window cannot claim via stale choice widgets");
    ui.node(host).viewport.reset();
    ui.node(host).slate = std::uint8_t{1};
    require(!reader.dialog(context).owner, "a closed modal must yield immediately");
}

void difficulty_reads_the_owned_choice_and_description(const Language& language)
{
    FixtureUi ui;
    EntryMenus reader;
    const auto host = ui.add("Xcmn_Win01_C");
    ui.attach(host, "Txt_Title", "Difficulty Settings");
    ui.attach(host, "Txt_Detail", "Select a difficulty.");
    const auto description = ui.attach(host, "Txt_Help", "Standard fight rules.");
    const auto row = ui.add("Xcmn_Win01_List_C");
    ui.attach(row, "Txt_Item", "Normal");
    const auto highlight = ui.attach(row, "Img_Xwin01_List");
    const auto unrelated = ui.add("Xcmn_Win01_List_C");
    ui.attach(unrelated, "Txt_Item", "Reward pool");
    ui.attach(unrelated, "Img_Xwin01_List");
    ui.node(host).arrays["WL_ItemPlateCtn"] = {row};

    const ReadContext context{ui, language, {}};
    auto focus = reader.choice_list(context);
    require(focus.owner == host && focus.screen == "Difficulty Settings" &&
            focus.item == "Normal" && focus.detail == "Standard fight rules.",
            "the difficulty picker reads the highlighted row owned by its window");
    ui.node(description).label = "Recommended difficulty.";
    require(reader.choice_list(context).detail == "Recommended difficulty.",
            "the difficulty picker reads the live option description");
    ui.node(highlight).slate = std::uint8_t{1};
    require(!reader.choice_list(context).owner, "an unrelated reward row cannot establish a selection");

    // A reward sheet in the same kind of window: rows and no highlight.
    FixtureUi sheet_ui;
    const auto sheet = sheet_ui.add("Xcmn_Win01_C");
    sheet_ui.attach(sheet, "Txt_Title", "Completion rewards");
    const auto reward = sheet_ui.add("Xcmn_Win01_List_C");
    sheet_ui.attach(reward, "Txt_Item", "Be-vida");
    sheet_ui.attach(reward, "Txt_Num", "3");
    const auto spare = sheet_ui.add("Xcmn_Win01_List_C");
    sheet_ui.attach(spare, "Img_Xwin01_List");
    sheet_ui.node(sheet).arrays["WL_ItemPlateCtn"] = {reward, spare, spare};
    EntryMenus sheet_reader;
    ReadContext later{sheet_ui, language, {}};
    require(!sheet_reader.choice_list(later).owner, "a list without a highlight waits before it is read as a sheet");
    later.now += std::chrono::milliseconds(500);
    focus = sheet_reader.choice_list(later);
    require(focus.owner == sheet && focus.screen == "Completion rewards" && focus.item == "Be-vida, 3",
            "a reward sheet in a list window reads its title and rows");
}

void controller_disconnect_notice_is_read(const Language& language)
{
    FixtureUi ui;
    EntryMenus reader;
    const auto host = ui.add("Xcmn_Win_System_C");
    ui.attach(host, "Txt_00", "A controller was disconnected. Reconnect it.");
    ReadContext context{ui, language, {}, false};
    const auto focus = reader.dialog(context);
    require(focus.owner == host && focus.screen == "A controller was disconnected. Reconnect it.",
            "the system window that pauses on a controller disconnect is read");
}

void notice_yields_after_an_accepted_utterance(const Language& language)
{
    FixtureUi ui;
    EntryMenus reader;
    const auto host = ui.add("Xcmn_Win00_C");
    ui.attach(host, "Txt_Detail", "Saving game.");
    ReadContext context{ui, language, {}, true};
    auto focus = reader.dialog(context);
    require(focus.owner == host && focus.screen == "Saving game.", "a displayed gameplay notice is readable");
    reader.set_foreground(focus, false);
    focus = reader.dialog(context);
    require(focus.owner == host && focus.screen == "Saving game.",
            "a deferred utterance keeps its live notice until accepted");
    reader.set_foreground(focus, true);
    require(!reader.dialog(context).owner, "an already spoken nonmodal notice yields");
    ui.node(host).slate = std::uint8_t{1};
    require(!reader.dialog(context).owner, "a closed notice stays quiet");
    context.now += 800ms;
    ui.node(host).slate = std::uint8_t{0};
    require(reader.dialog(context).screen == "Saving game.", "an identical notice can recur after a real close");
}

void agreement_uses_committed_page_and_valid_document(const Language& language, bool hd)
{
    FixtureUi ui(hd);
    EntryMenus reader;
    const auto host = ui.add("AT_UIXcmnAgreement");
    const auto page = hd ? 0x5e0u : 0x5a8u;
    ui.node(host).words = {{page, 0}, {page + 4, 2}, {page + 8, 3}, {page + 12, 1}};
    const ReadContext context{ui, language, {}};
    auto focus = reader.agreement(context);
    require(focus.owner == host && focus.screen == language.text("agreement_screen") &&
            focus.item == "Privacy policy, page 1 of 3", "agreement must read the committed document and page");
    require(reader.agreement(context).item == focus.item, "unchanged agreement stays stable");
    ui.node(host).words[page] = 1;
    focus = reader.agreement(context);
    require(focus.item == "page 2 of 3" && reader.agreement(context).item == focus.item,
            "a same-document page flip reads the new page once");
    ui.node(host).words[page + 12] = 2;
    require(reader.agreement(context).item == "Data analysis, page 2 of 3",
            "document changes announce the new document label");
    ui.node(host).words[page] = 3;
    focus = reader.agreement(context);
    require(focus.owner == host && focus.item.empty(), "invalid new page metadata is not announced");
}

void gameover_uses_the_rendered_owner_and_native_selection(const Language& language)
{
    FixtureUi ui(true);
    EntryMenus reader;
    const auto host = ui.add("Gameover_C");
    ui.node(host).slate = std::uint8_t{4};
    ui.node(host).viewport = true;
    const auto retry = ui.attach(host, "List_Bar00");
    ui.attach(retry, "Txt_List", "Try Again");
    const auto load = ui.attach(host, "List_Bar01");
    ui.attach(load, "Txt_List", "Load");
    const auto title = ui.attach(host, "List_Bar02");
    ui.attach(title, "Txt_List", "Return to Main Menu");
    ui.node(host).arrays["SelectionWidgetArray"] = {retry, load, title};
    ui.node(host).numbers["CurrentSelectIndex"] = 2;
    const ReadContext context{ui, language, {}, true};
    const auto focus = reader.gameover(context);
    require(focus.owner == host && focus.item == "Return to Main Menu",
            "the live SelfHitTestInvisible game-over menu uses its real selected row");
    ui.node(host).viewport = false;
    require(!reader.gameover(context).owner, "a detached defeat menu cannot beat other gameplay readers");
}

}

int main(int argc, char** argv)
{
    require(argc == 2, "pass the mod language directory");
    Language language;
    require(language.load(argv[1], "en"), "failed to load the English mod strings");
    title_reads_selected_row_after_boot_entry(language);
    save_reads_the_logical_ordinal_and_visible_slot(language, false);
    save_reads_the_logical_ordinal_and_visible_slot(language, true);
    dialog_follows_the_active_renderer_and_shared_owner(language);
    difficulty_reads_the_owned_choice_and_description(language);
    notice_yields_after_an_accepted_utterance(language);
    controller_disconnect_notice_is_read(language);
    agreement_uses_committed_page_and_valid_document(language, false);
    agreement_uses_committed_page_and_valid_document(language, true);
    gameover_uses_the_rendered_owner_and_native_selection(language);
    std::cout << "Entry menu fixtures passed\n";
}
