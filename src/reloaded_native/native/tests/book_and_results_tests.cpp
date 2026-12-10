#include "../book_and_results.h"

#include <cstdlib>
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

struct FixtureUi final : Ui {
    struct Node {
        ObjectRef ref;
        std::string class_name;
        std::string object_name;
        std::string label;
        bool visible{true};
        bool viewport{true};
        std::map<std::string, ObjectRef, std::less<>> members;
        std::map<std::string, std::vector<ObjectRef>, std::less<>> arrays;
    };
    std::map<std::uint32_t, Node> state;
    std::map<UiRoot, ObjectRef> roots;

    ObjectRef add(std::string class_name, std::string object_name = {}, std::string label = {})
    {
        const auto id = static_cast<std::uint32_t>(1 + state.size());
        const ObjectRef ref{id, id * 0x1000u, 1, 1, id};
        state.emplace(id, Node{ref, std::move(class_name), std::move(object_name), std::move(label)});
        return ref;
    }
    ObjectRef put(ObjectRef parent, std::string_view field, std::string label = {})
    {
        const auto ref = add("Widget", std::string(field), std::move(label));
        node(parent).members.emplace(field, ref);
        return ref;
    }
    Node& node(ObjectRef ref) { return state.at(ref.index); }
    const Node& node(ObjectRef ref) const { return state.at(ref.index); }
    bool hd() const override { return true; }
    bool live(const ObjectRef& ref) const override
    {
        const auto found = state.find(ref.index);
        return ref && found != state.end() && found->second.ref == ref;
    }
    ObjectRef capture(std::uintptr_t) override { return {}; }
    ObjectRef find(std::string_view) override { return {}; }
    ObjectRef root(UiRoot id) override
    {
        const auto found = roots.find(id);
        return found == roots.end() ? ObjectRef{} : found->second;
    }
    std::vector<ObjectRef> instances(std::string_view class_name) override
    {
        std::vector<ObjectRef> result;
        for (const auto& [id, n] : state)
            if (n.class_name == class_name) result.push_back(n.ref);
        return result;
    }
    ObjectRef child(const ObjectRef& parent, std::string_view field) override
    {
        if (!live(parent)) return {};
        const auto found = node(parent).members.find(field);
        return found == node(parent).members.end() ? ObjectRef{} : found->second;
    }
    std::vector<ObjectRef> children(const ObjectRef& parent, std::string_view field) override
    {
        if (!live(parent)) return {};
        const auto found = node(parent).arrays.find(field);
        return found == node(parent).arrays.end() ? std::vector<ObjectRef>{} : found->second;
    }
    std::optional<std::int64_t> integer(const ObjectRef&, std::string_view) override { return {}; }
    std::string property_text(const ObjectRef&, std::string_view) override { return {}; }
    std::string name(const ObjectRef& ref) override { return live(ref) ? node(ref).object_name : ""; }
    std::string kind(const ObjectRef& ref) override { return live(ref) ? node(ref).class_name : ""; }
    std::string path(const ObjectRef&) override { return {}; }
    std::string text(const ObjectRef& ref) override { return live(ref) ? node(ref).label : ""; }
    std::optional<std::uint8_t> visibility(const ObjectRef& ref) override
    {
        return live(ref) && node(ref).visible ? std::uint8_t{0} : std::uint8_t{1};
    }
    std::optional<bool> in_viewport(const ObjectRef& ref) override
    {
        return live(ref) && node(ref).viewport;
    }
    bool on_screen(const ObjectRef& ref) override { return live(ref) && node(ref).visible && node(ref).viewport; }
    bool rendered(const ObjectRef& ref) override { return on_screen(ref); }
    bool read_bytes(const ObjectRef&, std::uint32_t, std::span<std::byte>) const override { return false; }
};

void book_reads_current_off_viewport_page(const Language& language)
{
    FixtureUi ui;
    BookAndResults reader;
    const auto manager = ui.add("MenuManager");
    ui.roots[UiRoot::MenuManager] = manager;
    const auto menu = ui.put(manager, "m_xCompZMenu");
    const auto actor = ui.put(menu, "BookActor");
    const auto current = ui.put(actor, "m_LeftTex");
    const auto stale = ui.add("RenderTarget");
    const auto page = ui.add("CompZ_Page_Contents00_C");
    ui.node(page).viewport = false;
    ui.node(page).members["RenderTarget"] = current;
    ui.put(page, "TextBox_Title", "Contents");
    const auto list = ui.put(page, "ListController");
    const auto unexplored = ui.put(list, "Row_00");
    ui.put(unexplored, "Txt_List", "Unexplored");
    const auto row = ui.put(list, "Row_01");
    ui.put(row, "Canvas_Cursor");
    const auto name = ui.put(row, "TextBox_Label_DAIMA", "Characters");
    ui.node(row).viewport = ui.node(name).viewport = false;
    ui.put(row, "Txt_Num", "7 of 43");
    ui.node(list).arrays["Item_List"] = {unexplored, row};
    const auto closed_memo = ui.add("CompZ_Memo_C");
    ui.node(closed_memo).members["RenderTarget"] = stale;
    ui.put(closed_memo, "Txt_Detail", "Archived note");

    const ReadContext context{ui, language, {}, true};
    const auto focus = reader.book(context);
    require(focus.owner == page && focus.screen == "Z Encyclopedia, Contents" &&
            focus.item == "Characters, 7 of 43", "read the displayed render target and cursor without a viewport");
    ui.node(actor).members["m_MemoLeftTex"] = stale;
    auto memo = reader.book(context);
    require(memo.owner == closed_memo && memo.item == "Archived note", "the displayed memo takes precedence");
    ui.node(closed_memo).visible = false;
    require(reader.book(context).owner == page, "the closed memo yields to the page beneath");
}

void results_queue_after_settle_and_sort_digits(const Language& language)
{
    FixtureUi ui;
    std::map<std::uint32_t, BookAndResults::Atlas> material;
    BookAndResults reader(nullptr, [&](Ui&, const ObjectRef& image) {
        const auto found = material.find(image.index);
        return found == material.end() ? BookAndResults::Atlas{} : found->second;
    });
    const auto screen = ui.add("Quest_Main_Clear_C");
    const auto first = ui.add("ClearBar");
    const auto second = ui.add("ClearBar");
    ui.node(screen).arrays["UIClearBar_List"] = {first, second};
    for (const auto battle : {first, second}) ui.put(battle, "Txt_List", "Goku vs. Raditz");
    material[ui.put(first, "Image_Rank").index] = {true, 0.0f};
    material[ui.put(second, "Image_Rank").index] = {true, 1.0f / 3.0f};
    const auto detail = ui.put(first, "Quest_Main_Clear_Detail00");
    ui.put(detail, "Txt_List", "Max combo");
    material[ui.put(detail, "Image_Rank").index] = {true, 2.0f / 3.0f};
    const auto one = ui.put(detail, "Image_01");
    const auto two = ui.put(detail, "Image_02");
    const auto template_zero = ui.put(detail, "Image_00");
    material[one.index] = {true, 0.4f, 5.0f, 2.0f};
    material[two.index] = {true, 0.0f, 5.0f, 2.0f};
    material[template_zero.index] = {false, 0.0f, 5.0f, 2.0f};
    ui.node(detail).arrays["Image_PercentageList"] = {two, one, template_zero};
    ui.node(detail).visible = false;
    const auto total = ui.put(screen, "UIQuestMainClearRank");
    material[ui.put(total, "Image_Rank").index] = {true, 1.0f / 3.0f};

    ReadContext context{ui, language, {}, true};
    require(reader.results(context).announcements.empty(), "hold results through their reveal");
    context.now += 400ms;
    ui.node(detail).visible = true;
    require(reader.results(context).announcements.empty(), "a new detail restarts the settle period");
    context.now += 700ms;
    const auto focus = reader.results(context);
    require(focus.owner == screen && !focus.interrupt && focus.announcements ==
                std::vector<std::string>{"Result", "Goku vs. Raditz, S",
                    "Goku vs. Raditz, Max combo, 40, B", "Goku vs. Raditz, A", "Total, A"},
            "read complete results in page order with their native digits and distinct battle rows");
    reader.set_foreground(focus, false);
    require(reader.results(context).announcements == focus.announcements, "deferred result lines remain available");
    reader.set_foreground(focus, true);
    require(reader.results(context).announcements.empty(), "accepted result lines queue once");

    require(reader.results_input(context, 1, false) == "Goku vs. Raditz, S, 1 of 4" &&
            reader.results_input(context, 1, false) == "Max combo, 40, B, 2 of 4" &&
            reader.results_input(context, -1, false) == "Goku vs. Raditz, S, 1 of 4" &&
            reader.results_input(context, -1, false) == "Total, A, 4 of 4", "step through the result lines");
    require(reader.results_input(context, 0, true).empty(), "wait for the breakdown to open");
    context.now += 700ms;
    require(reader.results_input(context, 0, false) == "Max combo, 40, B" &&
            reader.results_input(context, 0, false).empty(), "read the breakdown once");
    ui.node(screen).visible = false;
    require(!reader.results(context).owner, "a closed result releases the foreground");
}

}

int main(int argc, char** argv)
{
    require(argc == 2, "pass the mod language directory");
    Language language;
    require(language.load(argv[1], "en"), "failed to load the English mod strings");
    book_reads_current_off_viewport_page(language);
    results_queue_after_settle_and_sort_digits(language);
    std::cout << "Book and results fixtures passed\n";
}
