#include "dispatcher.h"
#include "descriptions.h"
#include "field_menu.h"

#include <cstring>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace {

using namespace kakarot;
using namespace kakarot::native;

const ObjectRef pooled{1, 0x1000, 0, 0, 1};
const ObjectRef current{2, 0x2000, 0, 0, 2};
const ObjectRef inactive_label{3, 0x3000, 0, 0, 3};
const ObjectRef active_label{4, 0x4000, 0, 0, 4};

class IntroView : public Ui {
public:
    bool hd() const override { return false; }
    bool live(const ObjectRef& object) const override { return object && object != retired; }
    ObjectRef capture(std::uintptr_t) override { return {}; }
    ObjectRef find(std::string_view) override { return {}; }
    std::vector<ObjectRef> instances(std::string_view) override { return {pooled, current}; }

    ObjectRef child(const ObjectRef& owner, std::string_view name) override
    {
        if (owner != current || !live(owner)) return {};
        if (name == "first") return inactive_label;
        if (name == "second") return active_label;
        return {};
    }

    std::vector<ObjectRef> children(const ObjectRef&, std::string_view) override { return {}; }
    std::optional<std::int64_t> integer(const ObjectRef&, std::string_view) override { return {}; }
    std::string property_text(const ObjectRef&, std::string_view) override { return {}; }
    std::string name(const ObjectRef&) override { return {}; }
    std::string kind(const ObjectRef&) override { return {}; }
    std::string path(const ObjectRef&) override { return {}; }

    std::string text(const ObjectRef& widget) override
    {
        if (widget == inactive_label) return "Old value";
        if (widget == active_label) return label;
        return {};
    }

    std::optional<std::uint8_t> visibility(const ObjectRef&) override { return {}; }
    bool on_screen(const ObjectRef& widget) override { return live(widget); }
    bool rendered(const ObjectRef& widget) override
    {
        return on_screen(widget) && widget != pooled && widget != inactive_label;
    }
    bool read_bytes(const ObjectRef&, std::uint32_t, std::span<std::byte>) const override { return false; }

    ObjectRef retired;
    std::string label = "Continue";
};

class RingView final : public IntroView {
public:
    const ObjectRef menu_manager{5, 0x5000, 0, 0, 5};
    const ObjectRef root_menu{6, 0x6000, 0, 0, 6};
    const ObjectRef ring{7, 0x7000, 0, 0, 7};
    const ObjectRef system{8, 0x8000, 0, 0, 8};
    const ObjectRef submenu{9, 0x9000, 0, 0, 9};

    explicit RingView(bool is_hd) : hd_(is_hd) {}
    bool hd() const override { return hd_; }
    ObjectRef root(UiRoot key) override { return key == UiRoot::MenuManager ? menu_manager : ObjectRef{}; }
    std::vector<ObjectRef> instances(std::string_view key) override
    {
        return key == "Start_Top_C" ? std::vector{ring} : std::vector<ObjectRef>{};
    }
    ObjectRef child(const ObjectRef& owner, std::string_view key) override
    {
        if (owner == menu_manager && key == "m_xRootMenu") return root_menu;
        if (owner == root_menu && key == "m_UIStartTop") return ring;
        return {};
    }
    std::vector<ObjectRef> children(const ObjectRef& owner, std::string_view key) override
    {
        if (owner != ring) return {};
        if (key == "UIStartTopList") return {system};
        if (key == "UIStartTopList06_Sub") return {submenu};
        return {};
    }
    std::optional<std::uint8_t> visibility(const ObjectRef& widget) override
    {
        if (widget == ring) return opened ? (hd_ && depth == 0 ? 3 : 0) : 1;
        return {};
    }
    bool rendered(const ObjectRef& widget) override
    {
        if (widget == ring) return opened;
        if (widget == submenu) return submenu_visible;
        return IntroView::rendered(widget);
    }
    bool read_bytes(const ObjectRef& owner, std::uint32_t offset, std::span<std::byte> output) const override
    {
        const auto copy = [&](auto value) {
            if (output.size() != sizeof(value)) return false;
            std::memcpy(output.data(), &value, sizeof(value));
            return true;
        };
        if (owner == root_menu && offset == 0x130 && hd_) return copy(depth ? 4 : 10);
        if (owner == ring && offset == (hd_ ? 0x51c : 0x4e4)) return copy(0);
        if (owner == ring && offset == 0x4dc && !hd_) return copy(depth);
        if (owner == ring && offset == (hd_ ? 0x524 : 0x4ec)) return copy(row);
        if (owner == ring && offset == (hd_ ? 0x520 : 0x4e8)) return copy(row);
        if (owner == system && offset == (hd_ ? 0x43c : 0x404)) return copy(section);
        if (owner == submenu && offset == (hd_ ? 0x43c : 0x404)) return copy(std::uint8_t{11});
        return false;
    }

    bool hd_;
    bool opened{true};
    bool submenu_visible{true};
    std::int32_t depth{1};
    std::int32_t row{};
    std::uint8_t section{6};
};

void require(bool condition, const char* message)
{
    if (condition) return;
    std::cerr << message << '\n';
    std::exit(EXIT_FAILURE);
}

void field_rings(const Language& language)
{
    using namespace std::chrono_literals;
    for (const bool hd : {false, true}) {
        RingView ring(hd);
        FieldMenu field;
        const auto start = Clock::time_point{} + 30s;
        ReadContext context{ring, language, start};
        field.observe(context, false, false, false);
        require(field.focus().owner == ring.ring && field.focus().item == language.start_list(6),
                "read the real ring instead of pooled submenu rows");
        require(field.take_opened() && !field.take_opened(), "the ring opening is reported once");
        ring.depth = 0;
        context.now += 100ms;
        field.observe(context, true, false, false);
        require(!field.take_opened(), "moving inside the open ring is not an opening");
        require(field.focus().screen == language.start_list(6) && field.focus().item == language.start_list(11),
                "System submenu must use the committed row in both editions");
        ring.depth = 1;
        context.now += 100ms;
        field.observe(context, true, false, false);
        require(field.focus().owner && field.focus().item.empty(), "suppress the transition ring flash");
        context.now += 100ms;
        field.observe(context, true, false, true);
        require(field.focus().item == language.start_list(6), "an explicit Back step returns to the ring");
        ring.depth = 0;
        ring.section = 0;
        ring.row = 1;
        context.now += 100ms;
        field.observe(context, true, false, false);
        require(field.focus().item == language.start_list(8), "fixed Community rows have their own selection");
        context.now += 100ms;
        ring.opened = false;
        require(field.observe(context, true, false, false) == CommunityPage::Emblems,
                "the Emblems destination survives closing animation");
        ring.opened = true;
        context.now += 100ms;
        field.observe(context, false, false, false);
        require(field.take_opened(), "reopening the ring is an opening again");
    }
}

void description_clocks(const Language& language)
{
    DescriptionClock player;
    constexpr std::string_view opening = "C00_000_S000_MOV";
    require(cinematic_id("C02_080_S060_gdm.C02_080_S060_040_mov.usm") == "C02_080_S060_040_MOV",
            "embedded movies must use their own timeline");
    require(player.advance(opening, 0.39, true, true, false, language).empty(), "a future cue stays silent");
    require(player.advance(opening, 0.4, false, true, false, language).empty(), "a paused clock consumes no cue");
    require(!player.advance(opening, 0.44, true, true, false, language).empty(), "resume at the cue time");
    require(player.advance(opening, 0.5, true, true, false, language).empty(), "the same cue reads once");
    require(player.advance(opening, 5.2, true, true, true, language).empty(), "visible dialogue wins a cue");
    require(player.advance(opening, 5.25, true, true, false, language).empty(), "never revive a blocked cue");
    require(!player.advance(opening, 0.4, true, true, false, language).empty(), "rewind starts a new timeline");
    require(player.advance(opening, 30.9, true, true, false, language).empty(), "a seek cannot replay stale cues");
}

}

int main()
{
    using namespace std::chrono_literals;
    IntroView view;
    require(view.first_on_screen("Title") == current, "the parked title must not claim focus");
    require(view.first_text(current, {"first", "second"}) == "Continue", "a hidden sibling must not provide text");
    view.label = "New Game";
    require(view.first_text(current, {"first", "second"}) == "New Game", "pooled text must be read again");
    view.retired = current;
    require(!view.first_on_screen("Title"), "a retired view must not claim focus");
    require(view.at_path(current, {"second"}) == ObjectRef{}, "a retired owner must not yield its old child");
    require(speak_text("  <span color=red>Option</>\r\n detail  ") == "Option detail", "markup or whitespace escaped into speech");
    require(phrase({"Title", {}, "Continue"}) == "Title, Continue", "empty parts must not add verbal separators");

    view.retired = {};
    Language language;
    field_rings(language);
    description_clocks(language);
    const auto now = Clock::time_point{} + 10s;
    ReadContext context{view, language, now};
    Dispatcher readers;
    bool dialog_open = true;
    std::string dialog_item;
    std::string title_value;
    readers.add("dialog", [&](const auto&) {
        return dialog_open ? Focus{active_label, {}, dialog_item} : Focus{};
    });
    readers.add("title", [&](const auto&) {
        return Focus{current, "Main Menu", "Continue", title_value, {}, "Confirm"};
    });

    auto lines = readers.poll(context, ReadRequest::Automatic, false);
    require(lines.empty() && readers.active() == "dialog",
            "a foreground dialog with a pending label must still own dispatch");
    dialog_item = "Transfer save data";
    lines = readers.poll(context, ReadRequest::Automatic, false);
    require(lines.size() == 1 && lines[0].text == "Transfer save data", "the new visible dialog must be spoken");
    require(readers.poll(context, ReadRequest::Automatic, false).empty(), "an idle dialog must not repeat");
    dialog_item.clear();
    require(readers.poll(context, ReadRequest::Repeat, false).empty(), "repeat must not read an unpublished row");
    dialog_item = "Transfer save data";
    require(readers.poll(context, ReadRequest::Automatic, false).empty(),
            "transient blank paints must not cause a duplicate announcement");
    dialog_open = false;
    require(readers.poll(context, ReadRequest::Automatic, true).empty(), "protected speech must defer background focus");
    lines = readers.poll(context, ReadRequest::Automatic, false);
    require(lines.size() == 1 && lines[0].text == "Main Menu, Continue", "focus should return to title after protection");
    lines = readers.poll(context, ReadRequest::Controls, false);
    require(lines.size() == 1 && lines[0].text == "Confirm", "controls should use the current surface");
    title_value = "Slot 1";
    lines = readers.poll(context, ReadRequest::Automatic, false);
    require(lines.size() == 1 && lines[0].text == "Continue, Slot 1", "a current value change must be audible");
    lines = readers.poll(context, ReadRequest::Repeat, false);
    require(lines.size() == 1 && lines[0].text == "Main Menu, Continue, Slot 1", "repeat must re-read the complete current focus");

    WorldTransition transition;
    require(transition.observe(current, now) && transition.active(now), "initial world arms the grace interval");
    require(!transition.active(now + 2100ms), "a stable world must clear the grace interval");
    require(!transition.observe(std::nullopt, now + 2200ms), "an unreadable world is not a lifecycle edge");
    require(!transition.observe(ObjectRef{}, now + 2300ms), "one missing sample must not flush a live screen");
    require(transition.observe(ObjectRef{}, now + 2650ms), "a persistently missing world must retire the prior owner");
    require(transition.observe(pooled, now + 2800ms) && transition.active(now + 2800ms), "new world re-arms the gate");

    FaultIsolation faults;
    std::vector<std::pair<std::string, bool>> reports;
    faults.set_report([&](auto part, auto, bool first) { reports.emplace_back(std::string(part), first); });
    Dispatcher isolated;
    isolated.set_faults(&faults);
    std::vector<std::string> commits;
    isolated.set_commit([&](std::string_view adapter, const Focus&) { commits.emplace_back(adapter); });
    bool broken = true;
    isolated.add("broken", [&](const auto&) -> Focus {
        if (broken) throw std::out_of_range("bad row");
        return Focus{active_label, "Shop", "Senzu"};
    });
    isolated.add("title", [&](const auto&) { return Focus{current, "Main Menu", "Continue"}; });
    lines = isolated.poll(context, ReadRequest::Automatic, false);
    require(isolated.active() == "title" && lines.size() == 1, "a throwing reader must not silence the readers below it");
    require(reports.size() == 1 && reports[0] == std::pair<std::string, bool>{"broken", true},
            "the first fault must be reported as first");
    require(commits.size() == 1 && commits[0] == "title", "the screen commit must name the claiming reader");
    require(!faults.available("broken", now + 400ms), "a faulted reader must back off");
    require(faults.available("broken", now + 600ms), "a faulted reader must be retried");
    ReadContext later{view, language, now + 600ms};
    isolated.poll(later, ReadRequest::Automatic, false);
    require(reports.size() == 2 && !reports[1].second, "a repeated fault must not be reported as first");
    require(!faults.available("broken", now + 600ms + 900ms), "the second fault must back off longer");
    broken = false;
    ReadContext recovered{view, language, now + 2s};
    isolated.poll(recovered, ReadRequest::Automatic, false);
    require(isolated.active() == "broken" && commits.back() == "broken", "a reader that stops throwing must recover");
    for (unsigned i = 0; i < 20; ++i) faults.fault("loop", "again", now);
    require(faults.available("loop", now + 30s), "backoff must be capped");
}
