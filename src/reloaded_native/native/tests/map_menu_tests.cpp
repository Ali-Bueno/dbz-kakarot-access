#include "../map_menu.h"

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

constexpr std::uint16_t up = 0x0001;
constexpr std::uint16_t down = 0x0002;
constexpr std::uint16_t confirm_button = 0x1000;
constexpr std::uint16_t info_button = 0x4000;

class MapUi final : public Ui {
public:
    struct Node {
        ObjectRef ref;
        std::string kind;
        std::string object_path;
        std::string label;
        bool exists{true};
        bool painted{true};
        std::optional<std::uint8_t> slate{std::uint8_t{0}};
        std::map<std::string, ObjectRef, std::less<>> members;
        std::map<std::uint32_t, std::pair<std::uint64_t, std::size_t>> bytes;
    };

    explicit MapUi(bool hd_edition) : hd_edition_(hd_edition) {}

    ObjectRef add(std::string kind, std::string object_path = {}, std::string label = {})
    {
        const auto id = static_cast<std::uint32_t>(nodes_.size() + 1);
        const ObjectRef ref{id, 0x10000u + id * 0x1000u, 1, 1, id};
        Node value;
        value.ref = ref;
        value.kind = std::move(kind);
        value.object_path = std::move(object_path);
        value.label = std::move(label);
        nodes_.emplace(id, std::move(value));
        return ref;
    }

    ObjectRef attach(const ObjectRef& owner, std::string_view member, std::string label = {},
                     std::string kind = "Xcmn_MultiLineText_C")
    {
        const auto ref = add(std::move(kind), {}, std::move(label));
        node(owner).members.insert_or_assign(std::string(member), ref);
        return ref;
    }

    void set(const ObjectRef& owner, std::uint32_t offset, std::int64_t value, std::size_t size)
    {
        node(owner).bytes[offset] = {static_cast<std::uint64_t>(value), size};
    }

    std::int64_t word(const ObjectRef& owner, std::uint32_t offset) const
    {
        return static_cast<std::int32_t>(nodes_.at(owner.index).bytes.at(offset).first);
    }

    Node& node(const ObjectRef& ref) { return nodes_.at(ref.index); }
    void set_root(UiRoot id, ObjectRef ref) { roots_[id] = ref; }

    bool hd() const override { return hd_edition_; }
    bool live(const ObjectRef& ref) const override
    {
        const auto found = nodes_.find(ref.index);
        return ref && found != nodes_.end() && found->second.exists && found->second.ref == ref;
    }
    ObjectRef capture(std::uintptr_t address) override
    {
        for (const auto& [id, value] : nodes_)
            if (value.ref.address == address && live(value.ref)) return value.ref;
        return {};
    }
    ObjectRef find(std::string_view) override { return {}; }
    ObjectRef root(UiRoot id) override
    {
        const auto found = roots_.find(id);
        return found == roots_.end() ? ObjectRef{} : found->second;
    }
    std::vector<ObjectRef> instances(std::string_view kind) override
    {
        std::vector<ObjectRef> matching;
        for (const auto& [id, value] : nodes_)
            if (value.kind == kind && live(value.ref)) matching.push_back(value.ref);
        return matching;
    }
    ObjectRef child(const ObjectRef& owner, std::string_view member) override
    {
        if (!live(owner)) return {};
        const auto& members = node(owner).members;
        const auto found = members.find(member);
        return found != members.end() && live(found->second) ? found->second : ObjectRef{};
    }
    std::vector<ObjectRef> children(const ObjectRef&, std::string_view) override { return {}; }
    std::optional<std::int64_t> integer(const ObjectRef&, std::string_view) override { return {}; }
    std::string property_text(const ObjectRef& owner, std::string_view member) override
    {
        return member == "Text" ? text(owner) : std::string{};
    }
    std::string name(const ObjectRef& ref) override { return path(ref); }
    std::string kind(const ObjectRef& ref) override { return live(ref) ? node(ref).kind : std::string{}; }
    std::string path(const ObjectRef& ref) override
    {
        return live(ref) ? node(ref).object_path : std::string{};
    }
    std::string text(const ObjectRef& ref) override { return live(ref) ? node(ref).label : std::string{}; }
    std::optional<std::uint8_t> visibility(const ObjectRef& ref) override
    {
        return live(ref) ? node(ref).slate : std::nullopt;
    }
    bool on_screen(const ObjectRef& ref) override
    {
        const auto slate = visibility(ref);
        return slate && (*slate == 0 || *slate == 3 || *slate == 4);
    }
    bool rendered(const ObjectRef& ref) override { return on_screen(ref) && node(ref).painted; }
    bool read_bytes(const ObjectRef& owner, std::uint32_t offset,
                    std::span<std::byte> output) const override
    {
        if (!live(owner)) return false;
        const auto& bytes = nodes_.at(owner.index).bytes;
        const auto found = bytes.find(offset);
        if (found == bytes.end() || found->second.second != output.size()) return false;
        std::memcpy(output.data(), &found->second.first, output.size());
        return true;
    }

private:
    const bool hd_edition_;
    std::map<std::uint32_t, Node> nodes_;
    std::map<UiRoot, ObjectRef> roots_;
};

// Stands in for the engine. It keeps the real engine's rule that a write or a
// confirm needs a verified layout, and it acts on the fixture's native bytes.
class FakeEngine final : public MapEngine {
public:
    explicit FakeEngine(MapUi& ui) : ui_(ui), offsets_(world_map_offsets(ui.hd())) {}

    MapLayout layout(const ObjectRef& object, MapShape shape) override
    {
        const auto found = layouts.find({object.index, shape});
        return found == layouts.end() ? default_layout : found->second;
    }
    std::optional<TravelEntry> entry(const ObjectRef& host, std::int32_t index) override
    {
        if (!ui_.live(host) || layout(host, MapShape::WorldHost) == MapLayout::Mismatch) return {};
        const auto found = tables.find(host.index);
        if (found == tables.end() || index < 0 || index >= static_cast<std::int32_t>(found->second.size()))
            return {};
        return found->second[static_cast<std::size_t>(index)];
    }
    std::string native_string(const ObjectRef& owner, std::uint32_t offset) override
    {
        const auto found = native_names.find(owner.index);
        return ui_.live(owner) && offset == offsets_.icon_name && found != native_names.end()
            ? found->second : std::string{};
    }
    std::optional<std::uint8_t> actor_icon_type(const ObjectRef& actor) override
    {
        const auto found = actor_types.find(actor.index);
        if (!ui_.live(actor) || found == actor_types.end()) return {};
        return found->second;
    }
    bool write_selection(const ObjectRef& host, std::int32_t index) override
    {
        if (layout(host, MapShape::WorldHost) != MapLayout::Verified || ui_.kind(host) != "Map_World_C")
            return false;
        const auto chosen = entry(host, index);
        if (!chosen || (!chosen->unlocked && ui_.raw<std::int32_t>(host, offsets_.state) != 6)) return false;
        writes.push_back(index);
        ui_.set(host, offsets_.selection, index, 4);
        return true;
    }
    bool confirm(const ObjectRef& host) override
    {
        if (layout(host, MapShape::WorldHost) != MapLayout::Verified) return false;
        confirmed.push_back(static_cast<std::int32_t>(ui_.word(host, offsets_.selection)));
        // The game's confirm core enters its warping phase and closes the gate.
        ui_.set(host, offsets_.state, 14, 4);
        ui_.set(host, offsets_.ready, 0, 1);
        return true;
    }

    MapLayout default_layout{MapLayout::Verified};
    std::map<std::pair<std::uint32_t, MapShape>, MapLayout> layouts;
    std::map<std::uint32_t, std::vector<TravelEntry>> tables;
    std::map<std::uint32_t, std::string> native_names;
    std::map<std::uint32_t, std::uint8_t> actor_types;
    std::vector<std::int32_t> writes;
    std::vector<std::int32_t> confirmed;

private:
    MapUi& ui_;
    const WorldMapOffsets& offsets_;
};

// One runtime: the map is the only dispatcher reader, so a claim is a commit.
struct Scene {
    Scene(bool hd, const Language& language)
        : ui(hd), engine(ui), menu(&engine), language(language), offsets(world_map_offsets(hd))
    {
        help = ui.add("Xcmn_Keyhelp_C", "/Engine/Transient.BP_ATGameInstance_C_1:Xcmn_Keyhelp_C_0");
        ui.attach(help, "Txt_Helpmsg_Main", "View current area info");
    }

    ReadContext context() { return ReadContext{ui, language, now, gameplay, transition}; }

    struct Poll {
        Focus focus;
        MapUpdate update;
    };
    Poll poll(bool speech_protected = false)
    {
        auto c = context();
        auto focus = menu.read(c);
        active = static_cast<bool>(focus.owner);
        menu.set_foreground(focus);
        MapUpdate update;
        if (active) update = menu.update(c, speech_protected);
        return {focus, update};
    }
    // Another reader above the map owns the screen this poll.
    void other_screen(const ObjectRef& owner)
    {
        active = false;
        menu.set_foreground(Focus{owner});
    }
    std::vector<Utterance> pad(std::uint16_t level, std::uint16_t pressed = 0)
    {
        ControllerSnapshot snapshot;
        snapshot.connected = true;
        snapshot.buttons = level;
        snapshot.pressed = pressed;
        return menu.pad(context(), snapshot, active);
    }
    std::vector<Utterance> tap(std::uint16_t button)
    {
        auto speech = pad(button, button);
        now += 20ms;
        auto release = pad(0);
        speech.insert(speech.end(), release.begin(), release.end());
        now += 20ms;
        return speech;
    }

    ObjectRef world(std::string area = {})
    {
        host = ui.add("Map_World_C", "/Engine/Transient.BP_ATGameInstance_C_1:Map_World_C_2");
        ui.attach(host, "Txt_Area", std::move(area));
        ui.attach(host, "Txt_Name");
        ui.set(host, offsets.state, 12, 4);
        ui.set(host, offsets.selection, -1, 4);
        ui.set(host, offsets.ready, 1, 1);
        ui.set(host, offsets.info_icons, 0x700000, 8);
        ui.set(host, offsets.info_icons + 8, 0, 4);
        ui.set(host, offsets.info_icons + 12, 16, 4);
        return host;
    }
    ObjectRef icon(std::string name, bool unlocked = true)
    {
        const auto ref = ui.add("Map_World_Icon_C",
                                "/Engine/Transient.BP_ATGameInstance_C_1:Map_World_C_2.WidgetTree.Icon");
        ui.attach(ref, "Txt_Name", std::move(name));
        ui.set(ref, offsets.icon_dragon_ball, 0, 1);
        auto& rows = engine.tables[host.index];
        rows.push_back({ref.address, unlocked});
        ui.set(host, offsets.info_icons + 8, static_cast<std::int64_t>(rows.size()), 4);
        return ref;
    }
    void villain(const ObjectRef& icon_ref, std::uint8_t type)
    {
        const auto marker = ui.attach(icon_ref, "Map_Icon_Switch", {}, "Map_Icon_Switch_C");
        ui.set(marker, offsets.switch_type, type, 1);
    }

    MapUi ui;
    FakeEngine engine;
    MapMenu menu;
    const Language& language;
    const WorldMapOffsets& offsets;
    ObjectRef help;
    ObjectRef host;
    Clock::time_point now = Clock::time_point{} + 100s;
    bool gameplay{};
    bool transition{};
    bool active{};
};

bool said(const std::vector<Utterance>& speech, std::string_view text)
{
    for (const auto& line : speech)
        if (line.text == text) return true;
    return false;
}

void offsets_match_the_recovered_layouts()
{
    const auto& original = world_map_offsets(false);
    require(original.state == 0x508 && original.selection == 0x514 && original.ready == 0x51d &&
            original.info_icons == 0x4d0 && original.entry_stride == 0x20 && original.entry_icon == 0x08 &&
            original.entry_unlocked == 0x11 && original.icon_dragon_ball == 0x3f4 &&
            original.icon_name == 0 && original.switch_type == 0x398,
            "Original world-map offsets must match the decompiled confirm, setter and marker code");
    const auto& hd = world_map_offsets(true);
    require(hd.state == 0x540 && hd.selection == 0x54c && hd.ready == 0x555 && hd.info_icons == 0x508 &&
            hd.entry_stride == 0x20 && hd.entry_icon == 0x08 && hd.entry_unlocked == 0x11 &&
            hd.icon_dragon_ball == 0x42c && hd.icon_name == 0x430 && hd.switch_type == 0x3d0,
            "HD world-map offsets must match the HD executable");
}

void area_map_reads_name_help_and_focused_icon(const Language& language)
{
    Scene scene(false, language);
    auto& ui = scene.ui;
    // The area map leaves the minimap up, so it must not depend on its absence.
    scene.gameplay = true;
    const auto area = ui.add("Map_M_C", "/Engine/Transient.BP_ATGameInstance_C_1:Map_M_C_0");
    ui.node(area).slate = std::uint8_t{3};
    const auto title = ui.attach(area, "Txt_Name", "East Ravine Area");
    const auto hovered = ui.attach(area, "Txt_Area", "Plains");
    const auto target = ui.add("Map_Icon_Switch_C");
    const auto actor = ui.add("BP_Ore_C");
    ui.node(target).members.emplace("Target", actor);
    scene.engine.actor_types[actor.index] = 8;
    const auto details = ui.attach(area, "WL_MapDetailTxt", {}, "Map_Detail_Txt_C");
    const auto detail = ui.attach(details, "WL_Detail_Txt", "Iron Deposit");

    auto poll = scene.poll();
    require(poll.focus.owner == area && poll.focus.screen == "Area map" &&
            poll.focus.item == "East Ravine Area" && poll.focus.detail == "View current area info",
            "the area map announces its name, area banner and help line");
    require(poll.update.speech.empty(), "no icon is focused, so nothing else is spoken");

    ui.node(area).members["FocusTarget"] = target;
    poll = scene.poll();
    require(poll.update.speech.size() == 1 &&
            poll.update.speech[0].text == language.text("cat_ore") + ", Iron Deposit" &&
            poll.update.speech[0].interrupt,
            "a newly focused icon speaks its type and the game's detail text");
    require(scene.poll().update.speech.empty(), "the same focused icon is spoken once");

    ui.node(area).members.erase("FocusTarget");
    require(scene.poll().update.speech.empty(), "leaving every icon stays quiet");
    ui.node(area).members["FocusTarget"] = target;
    ui.node(detail).slate = std::uint8_t{1};
    poll = scene.poll();
    require(poll.update.speech.size() == 1 && poll.update.speech[0].text == language.text("cat_ore"),
            "returning to an icon speaks it again, without a hidden detail panel");

    scene.active = true;
    auto speech = scene.tap(info_button);
    require(speech.size() == 1 && speech[0].text == language.text("cat_ore") && speech[0].interrupt,
            "X repeats the icon under the cursor on demand");

    const auto other = ui.add("Map_Icon_Switch_C");
    ui.node(area).members["FocusTarget"] = other;
    ui.node(detail).slate = std::uint8_t{0};
    require(scene.poll(true).update.speech.empty(), "a protected notice defers the icon");
    poll = scene.poll();
    require(poll.update.speech.size() == 1 && poll.update.speech[0].text == "Iron Deposit",
            "the deferred icon speaks after the notice, with only the detail text when its type is unknown");

    ui.node(title).label.clear();
    require(scene.poll().focus.item == "Plains", "the hovered area banner is the fallback name");
    ui.node(hovered).label.clear();
    poll = scene.poll();
    require(poll.focus.item == poll.focus.screen, "with no banner the screen name stands alone");

    // A first icon on the entry poll queues behind the screen announcement.
    ui.node(area).slate = std::uint8_t{1};
    require(!scene.poll().focus.owner, "a collapsed area map closes");
    ui.node(area).slate = std::uint8_t{3};
    const auto third = ui.add("Map_Icon_Switch_C");
    ui.node(area).members["FocusTarget"] = third;
    poll = scene.poll();
    require(poll.update.speech.size() == 1 && !poll.update.speech[0].interrupt,
            "the entry poll queues the focused icon behind the screen name");
}

void area_counters_and_objective_review(const Language& language)
{
    Scene scene(true, language);
    auto& ui = scene.ui;
    const auto area = ui.add("Map_M_C");
    ui.node(area).slate = std::uint8_t{3};
    ui.attach(area, "Txt_Name", "Plant 47");
    const auto medals = ui.attach(area, "Pnl_Medal", {}, "Map_M_Count_C");
    const auto medal_text = ui.attach(medals, "Txt_Count", " 3 / 10 ");
    const auto chests = ui.attach(area, "WL_Pnl_Chest", {}, "AT_UIMapMCount");
    ui.attach(chests, "WL_Text_Count", "1/4");

    std::vector<MapUpdate> updates;
    for (int i = 0; i < 4; ++i) {
        updates.push_back(scene.poll().update);
        scene.now += 100ms;
    }
    require(updates[0].speech.empty() && updates[1].speech.empty() && updates[2].speech.empty() &&
            !updates[0].read_objective && !updates[2].read_objective,
            "counters and the objective wait for the map's own readout");
    require(updates[3].speech.size() == 1 && updates[3].speech[0].text == "D Medals: 3 of 10, Chests: 1 of 4" &&
            !updates[3].speech[0].interrupt && updates[3].read_objective,
            "the area map reads both collection counters and reviews the objective, queued");
    require(updates[3].diagnostic.find("map counters -> ") == 0, "a spoken counter line is logged");
    require(scene.poll().update.speech.empty(), "counters are read once per opening");

    // Reopen within the floor: counters again, but no second objective review.
    ui.node(area).slate = std::uint8_t{1};
    scene.gameplay = true;
    scene.poll();
    ui.node(area).slate = std::uint8_t{3};
    const auto native_medals = ui.attach(area, "WL_Pnl_Medal", {}, "AT_UIMapMCount");
    ui.attach(native_medals, "WL_Text_Count", "all found");
    ui.node(medal_text).label = "9 / 9";
    for (int i = 0; i < 4; ++i) {
        const auto update = scene.poll().update;
        scene.now += 100ms;
        require(!update.read_objective, "the objective is not reviewed twice inside twenty seconds");
        if (i == 3)
            require(update.speech.size() == 1 && update.speech[0].text == "D Medals, all found, Chests: 1 of 4",
                    "the native counter wins over its Blueprint twin, and plain text is read as shown");
    }
    ui.node(area).slate = std::uint8_t{1};
    scene.poll();
    scene.now += 20s;
    ui.node(area).slate = std::uint8_t{3};
    bool reviewed = false;
    for (int i = 0; i < 4; ++i) reviewed = scene.poll().update.read_objective || reviewed;
    require(reviewed, "a later opening reviews the objective again");

    // Counters that never show are given up on with one log line.
    ui.node(area).slate = std::uint8_t{1};
    scene.poll();
    ui.node(medals).slate = std::uint8_t{1};
    ui.node(native_medals).slate = std::uint8_t{1};
    ui.node(chests).slate = std::uint8_t{1};
    ui.node(area).slate = std::uint8_t{3};
    std::string diagnostic;
    for (int i = 0; i < 16; ++i) {
        const auto update = scene.poll().update;
        require(update.speech.empty(), "hidden counters are not read");
        if (!update.diagnostic.empty()) diagnostic = update.diagnostic;
    }
    require(diagnostic.find("map counters still unread -> ") == 0 &&
            diagnostic.find("no text in WL_Pnl_Medal(vis=1,on=false)") != std::string::npos,
            "an unread counter is logged with what was found");
}

void world_map_gate(const Language& language, bool hd)
{
    Scene scene(hd, language);
    auto& ui = scene.ui;
    scene.world();
    const auto icon = scene.icon("Goku's House");

    scene.gameplay = true;
    require(!scene.poll().focus.owner, "the minimap means free roam, so the pooled world map is closed");
    scene.gameplay = false;

    const auto ring = ui.add("Start_Top_C");
    require(!scene.poll().focus.owner, "the open pause ring owns the screen, so the map does not overlap it");
    ui.node(ring).slate = std::uint8_t{1};

    ui.node(icon).slate = std::uint8_t{1};
    require(!scene.poll().focus.owner, "a host without drawn travel icons is not an open world map");
    ui.node(icon).slate = std::uint8_t{0};

    auto poll = scene.poll();
    require(poll.focus.owner == scene.host && poll.focus.screen == "World map" &&
            poll.focus.item == "empty terrain" && poll.focus.detail == "View current area info",
            "drawn travel icons open the world map, over open terrain");
    ui.node(ui.child(scene.host, "Txt_Area")).label = "Ginger Town";
    require(scene.poll().focus.item == "Ginger Town", "the hovered area is the focused item");

    const auto banner = ui.attach(scene.host, "Map_List_Info_00", {}, "Map_List_Info_C");
    ui.attach(banner, "Txt00", "A Dragon Ball appeared!");
    const auto unused = ui.attach(scene.host, "Map_List_Info_01", {}, "Map_List_Info_C");
    ui.attach(unused, "Txt00", "Mineral Madness!");
    ui.node(unused).slate = std::uint8_t{1};
    const auto medals = ui.attach(scene.host, "Pnl_Medal", {}, "CanvasPanel");
    ui.attach(scene.host, "Txt_medal", "3/10");
    const auto ticker = ui.attach(scene.host, "Info_Log_Bar01", {}, "Info_Log_Bar01_C");
    ui.attach(ticker, "ScrText_Info", "Ginger Town is in a frenzy!");
    poll = scene.poll();
    require(poll.focus.value == "A Dragon Ball appeared!, D Medals: 3 of 10",
            "the hovered area's shown banners and D medal count follow its name");
    require(poll.focus.detail == "Ginger Town is in a frenzy!, View current area info",
            "the world-map news line precedes the key help");
    ui.node(medals).slate = std::uint8_t{1};
    require(scene.poll().focus.value == "A Dragon Ball appeared!", "a hidden medal panel means no medals here");
    ui.node(ui.child(scene.host, "Txt_Area")).label = {};
    require(scene.poll().focus.value.empty(), "open terrain has no area status");
    ui.node(ui.child(scene.host, "Txt_Area")).label = "Ginger Town";
    ui.node(banner).slate = std::uint8_t{1};
    ui.node(ticker).slate = std::uint8_t{1};

    if (hd) {
        const auto manager = ui.add("MenuManager");
        const auto root = ui.attach(manager, "m_xRootMenu", {}, "RootMenu");
        ui.attach(root, "m_UIStartTop", {}, "Start_Top_C");
        ui.node(ui.child(root, "m_UIStartTop")).slate = std::uint8_t{1};
        ui.set(root, 0x130, 10, 4);
        ui.set_root(UiRoot::MenuManager, manager);
        require(scene.poll().focus.owner == scene.host, "a parked ring widget does not close the map");
        ui.node(ui.child(root, "m_UIStartTop")).slate = std::uint8_t{3};
        require(!scene.poll().focus.owner, "the HD ring phase owns the screen");
        ui.set(root, 0x130, 4, 4);
        require(scene.poll().focus.owner == scene.host, "outside the ring phase the map owns it again");
    }

    // Without a readable native table the open signal falls back to the icon class.
    scene.engine.layouts[{scene.host.index, MapShape::WorldHost}] = MapLayout::Mismatch;
    require(scene.poll().focus.owner == scene.host, "the icon class still shows the map is open");
    require(scene.poll().update.speech.empty(), "a contradicted native layout lists nothing");
    scene.active = true;
    require(scene.tap(down).empty() && scene.engine.writes.empty(),
            "a contradicted native layout never writes the selection");

    scene.transition = true;
    require(!scene.poll().focus.owner, "a map transition releases the reader");
}

void world_map_lists_drawn_unlocked_destinations(const Language& language, bool hd)
{
    Scene scene(hd, language);
    auto& ui = scene.ui;
    scene.world();
    const auto house = scene.icon("Goku's House");
    ui.set(house, scene.offsets.icon_dragon_ball, 1, 1);
    scene.icon("Locked Place", false);
    const auto hidden = scene.icon("Hidden Place");
    ui.node(hidden).slate = std::uint8_t{1};
    const auto unnamed = scene.icon({});
    scene.engine.native_names[unnamed.index] = "Kame House";
    const auto swamp = scene.icon("Blake Swamp");
    scene.villain(swamp, 30);
    // Not drawn yet: the native phase is outside area and destination select.
    ui.set(scene.host, scene.offsets.state, 0, 4);

    auto poll = scene.poll();
    require(poll.focus.owner == scene.host && poll.update.speech.empty(),
            "an unready destination table is not latched as an empty list");
    ui.set(scene.host, scene.offsets.state, 6, 4);
    poll = scene.poll();
    const std::string expected = hd
        ? "4 travel points: Goku's House, Dragon Ball, Locked Place, Kame House, Blake Swamp, villainous enemies. "
          "press X button for details"
        : "3 travel points: Goku's House, Dragon Ball, Locked Place, Blake Swamp, villainous enemies. "
          "press X button for details";
    require(poll.update.speech.size() == 1 && poll.update.speech[0].text == expected &&
            !poll.update.speech[0].interrupt && poll.update.speech[0].no_requeue,
            "area select lists every drawn, named point in native order with its visible marks");
    require(scene.poll().update.speech.empty(), "the list is announced once per opening");

    // The game's travel prompt takes over and the player declines it.
    const auto prompt = ui.add("Xcmn_Win01_C");
    scene.other_screen(prompt);
    require(scene.poll().update.speech.empty(), "returning from the travel prompt is not a new opening");

    // A real reopening announces again.
    scene.gameplay = true;
    scene.poll();
    scene.gameplay = false;
    require(scene.poll().update.speech.size() == 1, "a new opening lists the destinations again");

    // Evidence of another icon layout drops the marks rather than guessing them.
    scene.engine.layouts[{house.index, MapShape::WorldIcon}] = MapLayout::Mismatch;
    scene.engine.layouts[{ui.child(swamp, "Map_Icon_Switch").index, MapShape::IconSwitch}] = MapLayout::Mismatch;
    scene.gameplay = true;
    scene.poll();
    scene.gameplay = false;
    poll = scene.poll();
    require(poll.update.speech.size() == 1 && poll.update.speech[0].text.find("Dragon Ball") == std::string::npos &&
            poll.update.speech[0].text.find("villainous") == std::string::npos,
            "marks behind a contradicted layout are not read");
}

void world_map_reads_a_drawn_side_quest_badge(const Language& language, bool hd)
{
    Scene scene(hd, language);
    scene.world();
    const auto visible = scene.icon("West Area");
    const auto clipped = scene.icon("East Area");
    scene.villain(visible, 26);
    scene.villain(clipped, 26);
    scene.ui.node(scene.ui.child(clipped, "Map_Icon_Switch")).slate = std::uint8_t{1};
    const auto result = scene.poll();
    require(result.update.speech.size() == 1 &&
            result.update.speech[0].text.find("West Area, Side quest") != std::string::npos &&
            result.update.speech[0].text.find("East Area, Side quest") == std::string::npos,
            "only the visible world map side-quest badge names its travel destination");
}

void travel_selection_writes_only_the_chosen_unlocked_point(const Language& language, bool hd)
{
    Scene scene(hd, language);
    auto& ui = scene.ui;
    scene.world();
    const auto house = scene.icon("Goku's House");
    ui.set(house, scene.offsets.icon_dragon_ball, 1, 1);
    scene.icon("Locked Place", false);
    const auto swamp = scene.icon("Blake Swamp");
    scene.poll();
    scene.active = true;

    auto speech = scene.tap(down);
    require(said(speech, "on Goku's House, Dragon Ball, press confirm") && speech[0].interrupt &&
            scene.engine.writes == std::vector<std::int32_t>{0},
            "down selects the first point and writes its native index");
    speech = scene.tap(down);
    require(said(speech, "on Blake Swamp, press confirm") && scene.engine.writes.back() == 2,
            "the next point skips the locked entry and writes its own native index");
    speech = scene.tap(down);
    require(said(speech, "on Goku's House, Dragon Ball, press confirm"), "the list wraps forward");
    speech = scene.tap(up);
    require(said(speech, "on Blake Swamp, press confirm"), "the list wraps backward");

    speech = scene.tap(info_button);
    require(said(speech, "selected Blake Swamp, 2 of 2. cursor on empty terrain"),
            "X describes the selection and where the analog cursor is");

    // A hover by the analog cursor moves the game's selection: it is pinned back.
    ui.set(scene.host, scene.offsets.selection, 1, 4);
    scene.pad(0);
    require(ui.word(scene.host, scene.offsets.selection) == 2, "the player's choice is pinned");

    const auto writes = scene.engine.writes.size();
    scene.pad(0);
    require(scene.engine.writes.size() == writes, "an unchanged selection is not written again");

    ui.set(scene.host, scene.offsets.ready, 0, 1);
    scene.tap(confirm_button);
    require(scene.engine.confirmed.empty(), "the game's confirm gate is respected");
    ui.set(scene.host, scene.offsets.ready, 1, 1);
    scene.tap(confirm_button);
    require(scene.engine.confirmed == std::vector<std::int32_t>{2}, "A confirms the chosen point");
    scene.tap(confirm_button);
    require(scene.engine.confirmed.size() == 1, "the warping phase cannot be confirmed again");

    // Back to destination select: guards on a changed table.
    ui.set(scene.host, scene.offsets.state, 12, 4);
    ui.set(scene.host, scene.offsets.ready, 1, 1);
    scene.engine.tables[scene.host.index][2].unlocked = false;
    const auto before = scene.engine.writes.size();
    speech = scene.tap(up);
    require(said(speech, "on Goku's House, Dragon Ball, press confirm"), "an unlocked point is still reachable");
    speech = scene.tap(up);
    require(speech.empty() && scene.engine.writes.size() == before + 1,
            "a point locked after listing is neither selected nor spoken");
    scene.engine.tables[scene.host.index][2].unlocked = true;

    ui.set(scene.host, scene.offsets.info_icons, 0x710000, 8);
    require(scene.tap(down).empty(), "a rebuilt destination array invalidates the listed points");
    ui.set(scene.host, scene.offsets.info_icons, 0x700000, 8);

    ui.node(scene.host).kind = "Map_World_Other_C";
    require(scene.tap(down).empty(), "only the world map widget receives the selection");
    ui.node(scene.host).kind = "Map_World_C";

    scene.engine.default_layout = MapLayout::Unknown;
    require(scene.tap(down).empty(), "an unverified layout reads but never writes");
    scene.engine.default_layout = MapLayout::Verified;

    ui.node(swamp).painted = false;
    speech = scene.tap(down);
    require(!said(speech, "on Blake Swamp, press confirm"), "a fading point is not chosen");

    scene.active = false;
    const auto quiet = scene.engine.writes.size();
    require(scene.tap(down).empty() && scene.engine.writes.size() == quiet,
            "the pad does nothing while another reader owns the screen");
}

void travel_input_timing(const Language& language)
{
    Scene scene(false, language);
    auto& ui = scene.ui;
    const auto hide = [&](const ObjectRef& a, const ObjectRef& b, std::uint8_t slate) {
        ui.node(a).slate = slate;
        ui.node(b).slate = slate;
    };

    // The world map opens from the area map and draws its icons late.
    const auto area = ui.add("Map_M_C");
    ui.node(area).slate = std::uint8_t{3};
    scene.poll();
    scene.world();
    const auto house = scene.icon("Goku's House");
    const auto swamp = scene.icon("Blake Swamp");
    hide(house, swamp, 1);
    ui.node(area).slate = std::uint8_t{1};
    require(!scene.poll().focus.owner, "no drawn icons yet");
    require(scene.menu.wants_pad(scene.now, false, false), "the opening world map wants the pad");
    require(scene.menu.stick_nudge(scene.now) == 0.5f, "the opening world map asks for the icon wake");
    scene.now += 100ms;
    scene.tap(down);
    hide(house, swamp, 0);
    auto poll = scene.poll();
    require(poll.focus.owner == scene.host && !scene.menu.stick_nudge(scene.now),
            "drawn icons open the map and end the wake");
    auto speech = scene.pad(0);
    require(said(speech, "on Goku's House, press confirm"),
            "a direction pressed while the map was opening is replayed once");
    require(scene.pad(0).empty(), "the early press is replayed only once");

    // A press before the list exists is remembered, not dropped.
    scene.gameplay = true;
    scene.poll();
    scene.gameplay = false;
    ui.set(scene.host, scene.offsets.state, 0, 4);
    scene.poll();
    require(scene.tap(down).empty(), "no list yet");
    ui.set(scene.host, scene.offsets.state, 12, 4);
    scene.now += 300ms;
    speech = scene.pad(0);
    require(said(speech, "on Blake Swamp, press confirm"),
            "the remembered press moves on from the silently restored choice once the list exists");

    // Auto-repeat paced for speech.
    speech = scene.pad(down, down);
    require(said(speech, "on Goku's House, press confirm"), "the first press steps at once");
    scene.now += 300ms;
    require(scene.pad(down).empty(), "a short hold does not repeat");
    scene.now += 100ms;
    require(said(scene.pad(down), "on Blake Swamp, press confirm"), "a long hold starts repeating");
    scene.now += 200ms;
    require(scene.pad(down).empty(), "repeats are spaced");
    scene.now += 50ms;
    require(said(scene.pad(down), "on Goku's House, press confirm"), "the repeat continues while held");

    // A direction held across the travel prompt is not a new press.
    const auto prompt = ui.add("Xcmn_Win01_C");
    scene.other_screen(prompt);
    scene.now += 20ms;
    scene.pad(down);
    scene.poll();
    scene.now += 20ms;
    require(scene.pad(down).empty(), "returning with the direction still held does not step");
    scene.now += 20ms;
    scene.pad(0);

    // A level edge between two samples counts even without a latched edge.
    scene.now += 20ms;
    require(said(scene.pad(up), "on Blake Swamp, press confirm"), "a level edge between samples is a press");
    scene.now += 20ms;
    scene.pad(0);

    // Keyboard equivalents.
    scene.menu.key(MapKey::Next);
    require(said(scene.pad(0), "on Goku's House, press confirm"), "the down arrow moves like the d-pad");
    scene.menu.key(MapKey::Select);
    scene.pad(0);
    require(scene.engine.confirmed == std::vector<std::int32_t>{0}, "Enter confirms like A");

    // Declining the prompt restores the choice silently by name.
    ui.set(scene.host, scene.offsets.state, 12, 4);
    ui.set(scene.host, scene.offsets.ready, 1, 1);
    ui.set(scene.host, scene.offsets.selection, -1, 4);
    scene.other_screen(prompt);
    scene.poll();
    require(scene.pad(0).empty(), "the restored choice is silent");
    require(ui.word(scene.host, scene.offsets.selection) == 0, "the restored choice is written back");
    require(said(scene.tap(down), "on Blake Swamp, press confirm"), "movement continues from the restored choice");

    // Another screen taking over while the world map opens cancels the opening.
    scene.gameplay = true;
    scene.poll();
    scene.gameplay = false;
    ui.node(area).slate = std::uint8_t{3};
    scene.poll();
    ui.node(area).slate = std::uint8_t{1};
    hide(house, swamp, 1);
    scene.poll();
    require(scene.menu.wants_pad(scene.now, false, false), "the wake opens again");
    scene.other_screen(prompt);
    require(!scene.menu.wants_pad(scene.now, false, false) && !scene.menu.stick_nudge(scene.now),
            "another screen taking over cancels the opening");

    // An early press older than the window is dropped, and the wake expires.
    ui.node(area).slate = std::uint8_t{3};
    scene.poll();
    ui.node(area).slate = std::uint8_t{1};
    scene.poll();
    scene.tap(down);
    scene.now += 1500ms;
    scene.poll();
    require(scene.menu.stick_nudge(scene.now) == 0.5f, "the wake is still open after a second and a half");
    scene.now += 600ms;
    scene.poll();
    require(!scene.menu.stick_nudge(scene.now) && !scene.menu.wants_pad(scene.now, false, false),
            "the wake expires after two seconds");
    scene.now += 2500ms;
    hide(house, swamp, 0);
    scene.poll();
    speech = scene.pad(0);
    require(!said(speech, "on Goku's House, press confirm") && !said(speech, "on Blake Swamp, press confirm"),
            "an early press older than four seconds is dropped");

    // The minimap returning cancels an opening.
    ui.node(area).slate = std::uint8_t{3};
    scene.poll();
    ui.node(area).slate = std::uint8_t{1};
    scene.gameplay = true;
    scene.poll();
    require(!scene.menu.wants_pad(scene.now, false, false) && !scene.menu.stick_nudge(scene.now),
            "the minimap returning means the area map closed to gameplay");

    // A transition during the opening owns nothing.
    require(!scene.menu.wants_pad(scene.now, true, true), "a transition releases the pad");

    // Ambiguous names are never restored.
    scene.gameplay = false;
    ui.node(ui.child(house, "Txt_Name")).label = "Same";
    ui.node(ui.child(swamp, "Txt_Name")).label = "Same";
    scene.poll();
    scene.tap(down);
    scene.other_screen(prompt);
    scene.poll();
    speech = scene.tap(info_button);
    require(said(speech, "no destination selected, 2 travel points. cursor on empty terrain"),
            "a name shared by two points is not restored");

    // With no destinations the info key says so.
    scene.engine.tables[scene.host.index].clear();
    ui.set(scene.host, scene.offsets.info_icons + 8, 0, 4);
    hide(house, swamp, 1);
    scene.menu.reset();
    require(!scene.menu.wants_pad(scene.now, false, true), "a reset map owns nothing");
}
}

int main(int argc, char** argv)
{
    require(argc == 2, "pass the mod language directory");
    Language language;
    require(language.load(argv[1], "en"), "failed to load the English mod strings");
    offsets_match_the_recovered_layouts();
    area_map_reads_name_help_and_focused_icon(language);
    area_counters_and_objective_review(language);
    for (const bool hd : {false, true}) {
        world_map_gate(language, hd);
        world_map_lists_drawn_unlocked_destinations(language, hd);
        world_map_reads_a_drawn_side_quest_badge(language, hd);
        travel_selection_writes_only_the_chosen_unlocked_point(language, hd);
    }
    travel_input_timing(language);
    std::cout << "Map menu fixtures passed for Original and HD\n";
}
