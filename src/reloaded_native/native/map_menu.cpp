#include "map_menu.h"

#include <excpt.h>

#include <algorithm>
#include <array>
#include <utility>

namespace kakarot::native {
namespace {

using namespace std::chrono_literals;

// XInput button masks.
constexpr std::uint16_t dpad_up = 0x0001;
constexpr std::uint16_t dpad_down = 0x0002;
constexpr std::uint16_t button_a = 0x1000;
constexpr std::uint16_t button_x = 0x4000;

// Interaction timing carried over from the Lua map reader.
constexpr auto wake_window = 2s;       // stick wake after the area map closes
constexpr auto early_window = 4s;      // a direction pressed while the world map opens
constexpr auto build_throttle = 250ms; // travel list rebuild from the pad path
constexpr auto repeat_delay = 400ms;   // hold before the d-pad repeats
constexpr auto repeat_every = 250ms;
constexpr auto objective_floor = 20s;  // between two objective reviews
constexpr auto pad_gap = 250ms;        // a longer gap resynchronizes button levels
constexpr std::uint64_t read_delay_polls = 3;
constexpr unsigned counter_tries = 10;
constexpr float nudge_deflection = 0.5f;

constexpr WorldMapOffsets original_offsets{
    .state = 0x508, .selection = 0x514, .ready = 0x51d,
    .info_icons = 0x4d0, .entry_stride = 0x20, .entry_icon = 0x08, .entry_unlocked = 0x11,
    .icon_dragon_ball = 0x3f4, .icon_name = 0, .switch_type = 0x398,
};
constexpr WorldMapOffsets hd_offsets{
    .state = 0x540, .selection = 0x54c, .ready = 0x555,
    .info_icons = 0x508, .entry_stride = 0x20, .entry_icon = 0x08, .entry_unlocked = 0x11,
    .icon_dragon_ball = 0x42c, .icon_name = 0x430, .switch_type = 0x3d0,
};

// EMapIcon values the stock editions draw as villainous enemies and DLC patrols.
constexpr std::array<std::uint8_t, 6> villain_icons{30, 31, 34, 35, 50, 52};

// The radar's EMapIcon vocabulary (nav_tracker.lua ICON_NOUN, then ICON_GROUP).
struct IconWord {
    std::uint8_t type;
    std::string_view key;
};
constexpr IconWord icon_nouns[] = {
    {24, "nav_main"}, {71, "nav_main"},
    {26, "nav_sub"}, {40, "nav_sub"}, {47, "nav_sub"}, {53, "nav_sub"}, {59, "nav_sub"}, {72, "nav_sub"},
    {5, "cat_fishing"}, {6, "cat_collect"}, {7, "cat_hunt"}, {8, "cat_ore"}, {28, "cat_dragonball"},
    {1, "cat_food_shop"}, {2, "cat_cooking_shop"}, {3, "cat_material_shop"}, {58, "cat_restaurant"},
    {10, "cat_info_shop"},
    {15, "cat_practice"}, {16, "cat_practice_battle"}, {17, "cat_develop"}, {19, "cat_timemachine"},
    {25, "cat_trainroom"}, {27, "cat_turtleschool"}, {43, "cat_submarine"}, {45, "cat_medical"},
    {46, "cat_replay"}, {62, "cat_skyplatform"}, {64, "cat_bonfire"}, {39, "cat_practice_group"},
    {44, "cat_saiyan_hangout"}, {48, "cat_practice_tough"}, {57, "cat_return_main"},
    {67, "cat_floating_island"},
    {49, "cat_enemy"}, {30, "cat_villainous"}, {34, "cat_villainous"},
    {31, "cat_villainous_boss"}, {35, "cat_villainous_boss"}, {32, "cat_enemy_base"},
    {36, "cat_enemy_airship"}, {50, "cat_enemy_group"}, {52, "cat_enemy_group"},
    {41, "cat_drone_commander"},
};
constexpr IconWord icon_groups[] = {
    {24, "radar_cat_quests"}, {71, "radar_cat_quests"}, {26, "radar_cat_quests"},
    {40, "radar_cat_quests"}, {47, "radar_cat_quests"}, {53, "radar_cat_quests"},
    {59, "radar_cat_quests"}, {72, "radar_cat_quests"},
    {4, "radar_cat_npc"}, {42, "radar_cat_npc"}, {56, "radar_cat_npc"}, {61, "radar_cat_npc"},
    {41, "radar_cat_drones"}, {10, "radar_cat_shops"}, {5, "radar_cat_fishing"},
    {6, "radar_cat_gathering"}, {7, "radar_cat_hunt"}, {18, "radar_cat_gathering"},
    {63, "radar_cat_gathering"}, {68, "radar_cat_gathering"}, {69, "radar_cat_gathering"},
    {8, "radar_cat_mining"},
    {1, "radar_cat_shops"}, {2, "radar_cat_shops"}, {3, "radar_cat_shops"}, {51, "radar_cat_shops"},
    {54, "radar_cat_shops"}, {55, "radar_cat_shops"}, {58, "radar_cat_shops"}, {66, "radar_cat_shops"},
    {11, "radar_cat_minigames"}, {12, "radar_cat_minigames"}, {13, "radar_cat_minigames"},
    {14, "radar_cat_minigames"}, {37, "radar_cat_minigames"},
    {28, "radar_cat_dragonball"},
    {15, "radar_cat_sites"}, {16, "radar_cat_sites"}, {17, "radar_cat_sites"}, {19, "radar_cat_sites"},
    {25, "radar_cat_sites"}, {27, "radar_cat_sites"}, {39, "radar_cat_sites"}, {43, "radar_cat_sites"},
    {44, "radar_cat_sites"}, {45, "radar_cat_sites"}, {46, "radar_cat_sites"}, {48, "radar_cat_sites"},
    {57, "radar_cat_sites"}, {62, "radar_cat_sites"}, {64, "radar_cat_sites"}, {67, "radar_cat_sites"},
    {32, "radar_cat_enemies"}, {36, "radar_cat_enemies"}, {49, "radar_cat_enemies"},
    {50, "radar_cat_enemies"}, {52, "radar_cat_enemies"},
    {30, "radar_cat_villainous"}, {31, "radar_cat_villainous"}, {34, "radar_cat_villainous"},
    {35, "radar_cat_villainous"},
};

std::string icon_noun(const Language& language, std::uint8_t type)
{
    for (const auto& word : icon_nouns)
        if (word.type == type) return language.text(word.key);
    for (const auto& word : icon_groups)
        if (word.type == type) return language.text(word.key);
    return language.text("radar_cat_other");
}

bool villainous(std::uint8_t type)
{
    return std::ranges::find(villain_icons, type) != villain_icons.end();
}

// Replaces each %s or %d in order, like the Lua string.format calls it ports.
std::string format(std::string pattern, std::initializer_list<std::string_view> values)
{
    std::size_t next = 0;
    for (const auto value : values) {
        const auto position = pattern.find('%', next);
        if (position == std::string::npos || position + 1 >= pattern.size() ||
            (pattern[position + 1] != 's' && pattern[position + 1] != 'd')) break;
        pattern.replace(position, 2, value);
        next = position + value.size();
    }
    return pattern;
}

std::string clean(std::string_view text)
{
    return speak_text(text);
}

// "12 / 40" as two counts, the way the area map prints its collection counters.
std::optional<std::pair<int, int>> fraction(std::string_view text)
{
    const auto number = [&text]() -> std::optional<int> {
        while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
        int value = 0;
        std::size_t digits = 0;
        while (digits < text.size() && text[digits] >= '0' && text[digits] <= '9' && digits < 6)
            value = value * 10 + (text[digits++] - '0');
        if (!digits || (digits < text.size() && text[digits] >= '0' && text[digits] <= '9'))
            return std::nullopt;
        text.remove_prefix(digits);
        while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
        return value;
    };
    const auto have = number();
    if (!have || text.empty() || text.front() != '/') return std::nullopt;
    text.remove_prefix(1);
    const auto need = number();
    if (!need || !text.empty()) return std::nullopt;
    return std::pair{*have, *need};
}

// First non-empty label among the named text widgets. The Lua reader reads these
// without a visibility gate: the game clears them when nothing is hovered.
std::string first_label(Ui& ui, const ObjectRef& owner, std::initializer_list<std::string_view> names)
{
    for (const auto name : names) {
        auto line = clean(ui.text(ui.child(owner, name)));
        if (!line.empty()) return line;
    }
    return {};
}

std::string rendered_line(Ui& ui, const ObjectRef& owner, std::string_view member)
{
    const auto widget = ui.child(owner, member);
    return ui.rendered(widget) ? clean(ui.active_text(widget)) : std::string{};
}

// The help line the key help bar shows for the current screen.
std::string help_line(Ui& ui)
{
    for (const auto& bar : ui.instances("Xcmn_Keyhelp_C")) {
        if (!ui.rendered(bar) || ui.path(bar).find("/Engine/Transient") == std::string::npos) continue;
        for (const auto member : {"Txt_Helpmsg_Main", "WL_Txt_Helpmsg_Main"}) {
            auto line = rendered_line(ui, bar, member);
            if (!line.empty()) return line;
        }
    }
    return {};
}

// What the game prints for the hovered area: up to three banners (Dragon Ball,
// frenzy, villain, memorial spots) and the D medal counter, hidden when it has none.
std::string area_status(const ReadContext& context, const ObjectRef& host)
{
    auto& ui = context.ui;
    std::string status;
    for (const auto member : {"Map_List_Info_00", "Map_List_Info_01", "Map_List_Info_02"}) {
        const auto banner = ui.child(host, member);
        if (ui.rendered(banner)) status = phrase({status, first_label(ui, banner, {"Txt00"})});
    }
    if (!ui.rendered(ui.child(host, "Pnl_Medal"))) return status;
    const auto medals = first_label(ui, host, {"Txt_medal"});
    if (medals.empty()) return status;
    const auto name = context.language.text("cat_dmedal_plural");
    if (const auto counts = fraction(medals))
        return phrase({status, format(context.language.text("map_count_of"),
                                      {name, std::to_string(counts->first), std::to_string(counts->second)})});
    return phrase({status, name, medals});
}

// The news line scrolling across the top of the world map.
std::string ticker(Ui& ui, const ObjectRef& host)
{
    const auto bar = ui.child(host, "Info_Log_Bar01");
    return ui.rendered(bar) ? first_label(ui, bar, {"ScrText_Info"}) : std::string{};
}

// The overworld pause ring, by the same test the field menu reader uses to claim
// it. The world map cannot be open under it: the ring has no map entry, and the
// world map is reached only from the area map.
bool ring_open(Ui& ui)
{
    for (const auto& candidate : ui.instances("Start_Top_C"))
        if (ui.visibility(candidate) == std::uint8_t{0} && ui.rendered(candidate)) return true;
    if (!ui.hd()) return false;
    const auto root = ui.child(ui.root(UiRoot::MenuManager), "m_xRootMenu");
    const auto bound = ui.child(root, "m_UIStartTop");
    return ui.rendered(bound) && ui.raw<std::int32_t>(root, 0x130) == 10;
}

ObjectRef area_host(Ui& ui)
{
    // Map_M_C collapses on close, so the visibility chain is a clean open signal.
    for (const auto& candidate : ui.instances("Map_M_C"))
        if (ui.on_screen(candidate)) return candidate;
    return {};
}

struct WorldHost {
    ObjectRef ref;
    bool transient{};
};

WorldHost world_widget(Ui& ui)
{
    WorldHost fallback;
    for (const auto& candidate : ui.instances("Map_World_C")) {
        if (!ui.on_screen(candidate)) continue;
        if (ui.path(candidate).find("/Engine/Transient") != std::string::npos) return {candidate, true};
        if (!fallback.ref) fallback = {candidate, false};
    }
    return fallback;
}

}

const WorldMapOffsets& world_map_offsets(bool hd)
{
    return hd ? hd_offsets : original_offsets;
}

MapLayout MapMenu::layout(const ObjectRef& object, MapShape shape) const
{
    return engine_ ? engine_->layout(object, shape) : MapLayout::Unknown;
}

std::optional<MapMenu::NativeTable> MapMenu::table(Ui& ui, const ObjectRef& host,
                                                   bool require_phase) const
{
    if (!engine_ || layout(host, MapShape::WorldHost) == MapLayout::Mismatch) return std::nullopt;
    const auto& offsets = world_map_offsets(ui.hd());
    const auto phase = ui.raw<std::int32_t>(host, offsets.state);
    const auto selection = ui.raw<std::int32_t>(host, offsets.selection);
    const auto data = ui.raw<std::uintptr_t>(host, offsets.info_icons);
    const auto count = ui.raw<std::int32_t>(host, offsets.info_icons + 8);
    const auto capacity = ui.raw<std::int32_t>(host, offsets.info_icons + 12);
    if (!phase || !selection || !data || !*data || !count || *count < 1 || *count > 255 ||
        !capacity || *count > *capacity)
        return std::nullopt;
    if (require_phase && *phase != world_area_select && *phase != world_destination_select)
        return std::nullopt;
    return NativeTable{*phase, *selection, *data, *count};
}

bool MapMenu::icons_on_screen(Ui& ui, const ObjectRef& host) const
{
    if (!ui.on_screen(host)) return false;
    if (const auto native = table(ui, host, false)) {
        bool readable = false;
        for (std::int32_t index = 0; index < native->count; ++index) {
            const auto entry = engine_->entry(host, index);
            if (!entry) continue;
            readable = true;
            if (ui.on_screen(ui.capture(entry->icon))) return true;
        }
        if (readable) return false;
    }
    for (const auto& icon : ui.instances("Map_World_Icon_C"))
        if (ui.on_screen(icon)) return true;
    return false;
}

std::vector<MapMenu::TravelPoint> MapMenu::list(Ui& ui, const ObjectRef& host) const
{
    std::vector<TravelPoint> points;
    const auto native = table(ui, host, true);
    if (!native) return points;
    const auto& offsets = world_map_offsets(ui.hd());
    for (std::int32_t index = 0; index < native->count; ++index) {
        const auto entry = engine_->entry(host, index);
        // entry+0x11 gates only the d-pad stepping of destination select (state
        // 0xC); in area select every drawn area is a valid destination although
        // the byte reads 0 there (live 2026-12-04: only the off-Earth points had it).
        if (!entry || (!entry->unlocked && native->phase != world_area_select)) continue;
        const auto icon = ui.capture(entry->icon);
        // Undiscovered destinations are not drawn. Only drawn icons are offered.
        if (!ui.rendered(icon) || ui.kind(icon) != "Map_World_Icon_C") continue;
        auto name = clean(ui.text(ui.child(icon, "Txt_Name")));
        if (name.empty() && offsets.icon_name &&
            layout(icon, MapShape::WorldIcon) != MapLayout::Mismatch)
            name = clean(engine_->native_string(icon, offsets.icon_name));
        if (!name.empty()) points.push_back({index, std::move(name), icon, native->data});
    }
    return points;
}

std::string MapMenu::label(const ReadContext& context, const TravelPoint& point) const
{
    auto& ui = context.ui;
    if (!ui.rendered(point.icon)) return point.name;
    const auto& offsets = world_map_offsets(ui.hd());
    const bool ball = layout(point.icon, MapShape::WorldIcon) != MapLayout::Mismatch &&
        ui.raw<std::uint8_t>(point.icon, offsets.icon_dragon_ball) == std::uint8_t{1};
    bool villain = false;
    std::string_view quest_key;
    const auto marker = ui.child(point.icon, "Map_Icon_Switch");
    if (ui.rendered(marker) && layout(marker, MapShape::IconSwitch) != MapLayout::Mismatch) {
        const auto type = ui.raw<std::uint8_t>(marker, offsets.switch_type);
        villain = type && villainous(*type);
        if (type == 24 || type == 71) quest_key = "nav_main";
        else if (type == 26 || type == 59) quest_key = "map_side_quest";
        else if (type == 72) quest_key = "nav_side_area";
    }
    const auto ball_text = ball ? context.language.text("cat_dragonball") : std::string{};
    const auto villain_text = villain ? context.language.text("map_villainous") : std::string{};
    const auto quest_text = quest_key.empty() ? std::string{} : context.language.text(quest_key);
    return phrase({point.name, ball_text, villain_text, quest_text});
}

bool MapMenu::select(Ui& ui, const ObjectRef& host, const TravelPoint& point) const
{
    // Writes only for the visible live host the player is looking at, only for an
    // entry that is still the same unlocked, drawn icon it was when listed.
    if (!engine_ || !ui.rendered(host) || ui.kind(host) != "Map_World_C") return false;
    const auto native = table(ui, host, true);
    if (!native || native->data != point.data || point.index < 0 || point.index >= native->count)
        return false;
    const auto entry = engine_->entry(host, point.index);
    if (!entry || entry->icon != point.icon.address || !ui.rendered(point.icon) ||
        (!entry->unlocked && native->phase != world_area_select))
        return false;
    if (native->selection == point.index) return true;
    return engine_->write_selection(host, point.index);
}

bool MapMenu::confirm(Ui& ui, const ObjectRef& host, const TravelPoint& point) const
{
    // The confirm core does not re-check the unlocked byte, so select() runs first.
    const auto& offsets = world_map_offsets(ui.hd());
    const auto ready = ui.raw<std::uint8_t>(host, offsets.ready);
    if (!ready || !*ready || !select(ui, host, point)) return false;
    if (ui.raw<std::int32_t>(host, offsets.selection) != point.index) return false;
    return engine_->confirm(host);
}

Focus MapMenu::read(const ReadContext& context)
{
    ++poll_;
    view_ = {};
    wake_waiting_ = false;
    if (context.transition) return {};
    auto& ui = context.ui;
    const auto now = context.now;

    // The area map keeps the minimap up, so it is checked before the minimap gate.
    if (const auto area = area_host(ui)) {
        area_open_ = true;
        wake_disarm();
        announced_host_ = {};
        view_ = {Kind::Area, area, first_label(ui, area, {"Txt_Name", "Txt_Area"}), false};
        Focus focus{area};
        focus.screen = context.language.header(21);
        focus.item = view_.name.empty() ? focus.screen : view_.name;
        focus.detail = help_line(ui);
        return focus;
    }
    if (area_open_) {
        // The area map just closed. Unless the minimap returns below, this is the
        // world map opening, which builds its travel icons only after a cursor move.
        area_open_ = false;
        wake_until_ = now + wake_window;
        wake_at_ = now;
    }
    if (context.gameplay || ring_open(ui)) {
        // The minimap is up (free roam) or the pause ring owns the screen, so the
        // pooled world map is closed. The next opening is a new opening.
        wake_disarm();
        early_.reset();
        announced_host_ = {};
        return {};
    }

    const auto host = world_widget(ui);
    const bool icons = host.ref && icons_on_screen(ui, host.ref);
    if (wake_until_ && !icons) {
        if (now >= *wake_until_) wake_disarm();
        else if (host.ref) wake_waiting_ = true;
    }
    // The pooled host stays on screen after closing and the minimap also hides in
    // combat. Drawn travel icons are what make the world map genuinely open.
    if (!icons) return {};
    wake_disarm();
    Focus focus{host.ref};
    focus.screen = context.language.header(8);
    // X opens the area's information panel over the map: who is here and the
    // materials that can be gathered. Its rows sit in a scroll box, all listed.
    if (const auto panel = ui.child(host.ref, "Map_World_Win"); ui.rendered(panel)) {
        std::string rows;
        for (unsigned i = 0; i < 60; ++i) {
            const auto row = ui.child(panel, "Map_Win_List01_" + std::string(i < 10 ? "0" : "") + std::to_string(i));
            if (!row) break;
            if (ui.rendered(row)) rows = phrase({rows, first_label(ui, row, {"Txt_Name"})});
        }
        focus.screen = first_label(ui, panel, {"Txt_Cap00"});
        const auto none = ui.rendered(ui.child(panel, "Txt_None")) ? first_label(ui, panel, {"Txt_None"}) : std::string{};
        focus.item = phrase({none, first_label(ui, panel, {"Txt_Cap01"}), rows});
        focus.selection_key = "info";
        view_ = {Kind::World, host.ref, first_label(ui, host.ref, {"Txt_Area", "Txt_Name"}), host.transient};
        return focus;
    }
    // The hovered area. Empty means the free cursor is over open terrain.
    auto name = first_label(ui, host.ref, {"Txt_Area", "Txt_Name"});
    // Over a town or landmark the banner also names the place itself.
    if (const auto place = ui.child(host.ref, "Txt_Name"); ui.rendered(place)) {
        auto spot = first_label(ui, host.ref, {"Txt_Name"});
        if (!spot.empty() && spot != name) name = phrase({name, spot});
    }
    const bool hovered = !name.empty();
    focus.item = hovered ? std::move(name) : context.language.text("map_empty");
    if (hovered) focus.value = area_status(context, host.ref);
    focus.detail = phrase({ticker(ui, host.ref), help_line(ui)});
    view_ = {Kind::World, host.ref, focus.item, host.transient};
    return focus;
}

void MapMenu::set_foreground(const Focus& focus)
{
    const bool mine = view_.kind != Kind::None && focus.owner && focus.owner == view_.host;
    // Nothing on screen between the area map and the world map keeps the wake.
    // Any other screen taking over cancels it.
    if (focus.owner && !mine) wake_disarm();
    const auto owner = mine ? focus.owner : ObjectRef{};
    if (owner == foreground_) return;
    foreground_ = owner;
    screen_reset(true);
}

void MapMenu::screen_reset(bool keep_wake)
{
    points_.clear();
    selected_.reset();
    listed_ = false;
    built_at_.reset();
    pending_.reset();
    key_.reset();
    resync_ = true;
    hold_ = 0;
    focus_key_.reset();
    entry_poll_ = poll_;
    if (!keep_wake) wake_disarm();
    objective_at_ = poll_ + read_delay_polls;
    counts_at_ = poll_ + read_delay_polls;
    counts_tries_ = 0;
}

void MapMenu::wake_disarm()
{
    wake_until_.reset();
    wake_waiting_ = false;
}

void MapMenu::reset()
{
    view_ = {};
    foreground_ = {};
    announced_host_ = {};
    area_open_ = false;
    early_.reset();
    screen_reset(false);
    objective_at_.reset();
    counts_at_.reset();
    last_pad_.reset();
}

std::optional<Utterance> MapMenu::focus_target(const ReadContext& context, bool speech_protected)
{
    auto& ui = context.ui;
    const auto target = ui.child(view_.host, "FocusTarget");
    if (!ui.live(target)) {
        // The cursor left every icon: the next icon it reaches is new again.
        focus_key_.reset();
        return std::nullopt;
    }
    if (focus_key_ == target.generation || speech_protected) return std::nullopt;
    focus_key_ = target.generation;

    std::string noun;
    const auto actor = ui.child(target, "Target");
    if (engine_ && ui.live(actor)) {
        if (const auto type = engine_->actor_icon_type(actor)) noun = icon_noun(context.language, *type);
    }
    // The game's detail text for the focused icon, while its panel is shown.
    const auto detail = ui.child(ui.child(view_.host, "WL_MapDetailTxt"), "WL_Detail_Txt");
    const auto name = ui.on_screen(detail) ? clean(ui.text(detail)) : std::string{};
    auto text = !noun.empty() && !name.empty() ? noun + ", " + name : noun.empty() ? name : noun;
    if (text.empty()) return std::nullopt;
    // On the entry poll the screen name is still speaking: queue behind it.
    return Utterance{std::move(text), poll_ > entry_poll_, true};
}

MapUpdate MapMenu::update(const ReadContext& context, bool speech_protected)
{
    MapUpdate result;
    if (view_.kind == Kind::None || !foreground_ || context.transition) return result;
    auto& ui = context.ui;
    const auto now = context.now;
    const bool world = view_.kind == Kind::World;

    // The area map is where the player reviews the current goal. Once per opening,
    // after the map's own readout, and never twice inside the floor.
    if (objective_at_ && poll_ >= *objective_at_ && !world &&
        (!objective_said_ || now - *objective_said_ >= objective_floor)) {
        objective_at_.reset();
        objective_said_ = now;
        result.read_objective = true;
    }

    if (counts_at_ && poll_ >= *counts_at_ && !world) {
        ++counts_tries_;
        struct Counter {
            std::array<std::string_view, 2> members;
            std::string_view label;
        };
        // Native panel first, then its Blueprint twin.
        constexpr Counter counters[] = {
            {{"WL_Pnl_Medal", "Pnl_Medal"}, "cat_dmedal_plural"},
            {{"WL_Pnl_Chest", "Pnl_Treasurebox"}, "cat_chest_plural"},
        };
        std::string line;
        std::string seen;
        for (const auto& counter : counters) {
            std::string text;
            std::string found;
            for (const auto member : counter.members) {
                const auto panel = ui.child(view_.host, member);
                if (!ui.live(panel)) continue;
                const bool shown = ui.on_screen(panel);
                if (found.empty()) {
                    const auto slate = ui.visibility(panel);
                    found = std::string(member) + "(vis=" + (slate ? std::to_string(*slate) : "?") +
                            ",on=" + (shown ? "true" : "false") + ")";
                }
                if (shown) {
                    for (const auto name : {"WL_Text_Count", "Txt_Count"}) {
                        const auto node = ui.child(panel, name);
                        if (ui.on_screen(node)) text = clean(ui.text(node));
                        if (!text.empty()) break;
                    }
                }
                if (!text.empty()) break;
            }
            if (!seen.empty()) seen += ' ';
            seen += std::string(counter.label) + "=" +
                    (!text.empty() ? "\"" + text + "\"" : found.empty() ? "no panel" : "no text in " + found);
            if (text.empty()) continue;
            const auto name = context.language.text(counter.label);
            std::string part;
            if (const auto counts = fraction(text)) {
                part = format(context.language.text("map_count_of"),
                              {name, std::to_string(counts->first), std::to_string(counts->second)});
            } else {
                part = phrase({name, text});
            }
            if (!line.empty()) line += ", ";
            line += part;
        }
        if (!line.empty()) {
            counts_at_.reset();
            counts_tries_ = 0;
            result.diagnostic = "map counters -> " + seen;
            result.speech.push_back({std::move(line), false, false});
        } else if (counts_tries_ >= counter_tries) {
            counts_at_.reset();
            result.diagnostic = "map counters still unread -> " + seen;
        }
    }

    if (world) {
        if (!view_.travel_host || !ui.on_screen(view_.host)) return result;
        // Never latch an empty build: the icons may not be ready on the first poll.
        if (!listed_) {
            if (points_.empty()) points_ = list(ui, view_.host);
            // Returning from the game's own travel prompt is not a new opening.
            if (!points_.empty() && announced_host_ == view_.host) listed_ = true;
            if (!points_.empty() && !listed_) {
                listed_ = true;
                announced_host_ = view_.host;
                std::string names;
                for (const auto& point : points_) {
                    if (!names.empty()) names += ", ";
                    names += label(context, point);
                }
                auto text = format(context.language.text("map_travel_points"),
                                   {std::to_string(points_.size()), names});
                text += ". ";
                text += format(context.language.text("map_info_hint"), {context.language.button("X")});
                result.speech.push_back({std::move(text), false, true});
            }
        }
    } else if (auto line = focus_target(context, speech_protected)) {
        result.speech.push_back(std::move(*line));
    }
    return result;
}

bool MapMenu::wants_pad(Clock::time_point now, bool transition, bool map_active) const
{
    const bool owns = map_active && !transition && view_.kind != Kind::None;
    const bool opening = wake_until_.has_value() && now - wake_at_ < early_window && !transition;
    return owns || opening;
}

void MapMenu::key(MapKey value)
{
    key_ = value;
}

std::optional<float> MapMenu::stick_nudge(Clock::time_point now) const
{
    if (!wake_until_ || now >= *wake_until_ || !wake_waiting_) return std::nullopt;
    return nudge_deflection;
}

std::string MapMenu::describe(const ReadContext& context) const
{
    const auto& language = context.language;
    const auto count = std::to_string(points_.size());
    std::string text;
    if (selected_ && *selected_ < points_.size()) {
        text = format(language.text("map_info_sel"),
                      {label(context, points_[*selected_]), std::to_string(*selected_ + 1), count});
    } else if (!points_.empty()) {
        text = format(language.text("map_info_none"), {count});
    } else {
        text = language.text("map_info_empty");
    }
    // Where the free cursor sits, which can differ from the d-pad selection.
    if (!view_.name.empty()) text += ". " + format(language.text("map_info_cursor"), {view_.name});
    return text;
}

std::vector<Utterance> MapMenu::pad(const ReadContext& context, const ControllerSnapshot& pad,
                                    bool map_active)
{
    std::vector<Utterance> speech;
    const auto now = context.now;
    // Edges first, before any early return, so no press is forgotten. A level
    // already held when this reader resumes is not a new press.
    const std::uint16_t buttons = pad.connected ? pad.buttons : 0;
    if (resync_ || !last_pad_ || now - *last_pad_ > pad_gap) previous_buttons_ = buttons;
    resync_ = false;
    last_pad_ = now;
    const auto pressed = static_cast<std::uint16_t>(
        (pad.connected ? pad.pressed : 0) | (buttons & ~previous_buttons_));
    previous_buttons_ = buttons;

    const bool owns = map_active && !context.transition && view_.kind != Kind::None;
    if (!owns) {
        hold_ = 0;
        const bool opening = wake_until_.has_value() && now - wake_at_ < early_window &&
                             !context.transition;
        if (opening) {
            if (pressed & dpad_down) {
                early_ = 1;
                early_at_ = now;
            } else if (pressed & dpad_up) {
                early_ = -1;
                early_at_ = now;
            }
        }
        return speech;
    }
    if (view_.kind == Kind::Area) {
        hold_ = 0;
        // X repeats the icon under the cursor, which otherwise speaks on change only.
        if (pressed & button_x) {
            focus_key_.reset();
            if (auto line = focus_target(context, false)) {
                line->interrupt = true;
                speech.push_back(std::move(*line));
            }
        }
        return speech;
    }
    if (!view_.travel_host || !context.ui.on_screen(view_.host)) return speech;
    travel(context, view_.host, pad, pressed, speech);
    return speech;
}

void MapMenu::travel(const ReadContext& context, const ObjectRef& host, const ControllerSnapshot& pad,
                     std::uint16_t pressed, std::vector<Utterance>& speech)
{
    auto& ui = context.ui;
    const auto now = context.now;
    const std::uint16_t buttons = pad.connected ? pad.buttons : 0;
    bool down = (pressed & dpad_down) != 0;
    bool up = (pressed & dpad_up) != 0;
    const bool ok = (pressed & button_a) != 0;
    const bool info = (pressed & button_x) != 0;
    const auto command = std::exchange(key_, std::nullopt);
    // Steering the analog cursor is a choice too: the d-pad pick stops pinning
    // the game's selection, so Confirm goes where the cursor is.
    if (pad.connected && pad.lx * pad.lx + pad.ly * pad.ly > 0.5f * 0.5f && selected_) {
        selected_.reset();
        last_name_.clear();
    }

    if (points_.empty() && (!built_at_ || now - *built_at_ >= build_throttle)) {
        built_at_ = now;
        points_ = list(ui, host);
    }
    if (points_.empty()) {
        // Remember the direction and replay it once the list exists.
        if (down || command == MapKey::Next) pending_ = 1;
        else if (up || command == MapKey::Previous) pending_ = -1;
        return;
    }

    // Restore the previous choice by name, silently, after a declined prompt.
    if (!selected_ && !last_name_.empty()) {
        std::optional<std::size_t> match;
        bool ambiguous = false;
        for (std::size_t i = 0; i < points_.size(); ++i) {
            if (points_[i].name != last_name_) continue;
            if (match) {
                ambiguous = true;
                break;
            }
            match = i;
        }
        if (match && !ambiguous && select(ui, host, points_[*match])) selected_ = match;
    }

    const auto move = [&](int delta) {
        const auto count = static_cast<int>(points_.size());
        const int current = selected_ ? static_cast<int>(*selected_) : (delta > 0 ? -1 : 0);
        const auto index = static_cast<std::size_t>(((current + delta) % count + count) % count);
        if (!select(ui, host, points_[index])) return;
        selected_ = index;
        last_name_ = points_[index].name;
        speech.push_back({format(context.language.text("map_on_point"), {label(context, points_[index])}),
                          true, true});
    };
    const auto choose = [&] {
        if (selected_ && *selected_ < points_.size()) confirm(ui, host, points_[*selected_]);
    };

    if (early_ && !pending_ && now - early_at_ <= early_window) pending_ = early_;
    early_.reset();
    if (pending_) {
        const int direction = *pending_;
        pending_.reset();
        move(direction);
        (direction == 1 ? down : up) = false;
    }
    if (command == MapKey::Next) move(1);
    else if (command == MapKey::Previous) move(-1);
    else if (command == MapKey::Select) choose();

    if (down) move(1);
    else if (up) move(-1);
    // A held direction keeps stepping, paced for speech rather than key repeat.
    const int held = (buttons & dpad_down) ? 1 : (buttons & dpad_up) ? -1 : 0;
    if (held != hold_) {
        hold_ = held;
        repeat_at_ = now + repeat_delay;
    } else if (held && now >= repeat_at_) {
        repeat_at_ = now + repeat_every;
        move(held);
    }
    if (ok) choose();
    // Queued: X also opens the game's area panel, which is read with its own interrupt.
    if (info) speech.push_back({describe(context), false, true});
    // Keep the game's selection on the player's choice so a stray hover of the
    // analog cursor cannot retarget the game's own Confirm.
    if (selected_ && *selected_ < points_.size()) select(ui, host, points_[*selected_]);
}

namespace {

constexpr std::uint64_t parameter_flag = 0x80;
constexpr std::uint64_t return_flag = 0x400;

bool array_property(const Field& field)
{
    return field.kind == "ArrayProperty" && field.size == sizeof(UnrealArray) && field.dimension == 1;
}

// The selection member is a plain int32 inside a live widget. A fault leaves it
// untouched and reports failure.
bool guarded_store(std::uintptr_t target, std::int32_t value) noexcept
{
    if (target < 0x10000) return false;
    __try {
        *reinterpret_cast<volatile std::int32_t*>(target) = value;
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

}

MapLayout UnrealMapEngine::layout(const ObjectRef& object, MapShape shape)
{
    if (!engine_.live(object)) return MapLayout::Unknown;
    const auto type = engine_.capture(object.type);
    if (!type) return MapLayout::Unknown;
    const auto key = type.generation * 4 + static_cast<std::uint64_t>(shape);
    if (const auto found = layouts_.find(key); found != layouts_.end()) return found->second;
    MapLayout result = MapLayout::Unknown;
    switch (shape) {
    case MapShape::WorldHost: result = world_host(object); break;
    case MapShape::WorldIcon: result = world_icon(object); break;
    case MapShape::IconSwitch: result = icon_switch(object); break;
    }
    // An unreadable layout is asked again later rather than remembered.
    if (result != MapLayout::Unknown) {
        if (layouts_.size() >= 256) layouts_.clear();
        layouts_.emplace(key, result);
    }
    return result;
}

MapLayout UnrealMapEngine::world_host(const ObjectRef& object)
{
    const auto native = engine_.find("/Script/AT.AT_UIMapWorld");
    if (!native) return MapLayout::Unknown;
    if (!engine_.is_a(object, native)) return MapLayout::Mismatch;
    const auto& offsets = world_map_offsets(engine_.hd());
    const auto icons = engine_.field(native, "InfoIcon");
    const auto boxes = engine_.field(native, "TextBoxCtn");
    const auto later = engine_.field(native, "LoadMapIconCtn");
    if (!icons || !boxes || !later) return MapLayout::Unknown;
    // InfoIcon is where the recovered array sits. The native state block starts
    // exactly where TextBoxCtn ends and finishes before LoadMapIconCtn.
    if (!array_property(*icons) || icons->offset != offsets.info_icons ||
        !array_property(*boxes) || boxes->offset + boxes->size != offsets.state ||
        later->offset <= offsets.ready)
        return MapLayout::Mismatch;
    const auto element = engine_.inner_property(*icons);
    if (!element) return MapLayout::Unknown;
    if (element->kind != "StructProperty" || element->size != offsets.entry_stride ||
        element->dimension != 1)
        return MapLayout::Mismatch;
    const auto symbol = engine_.capture(engine_.property_type(*element));
    const auto icon = symbol ? engine_.field(symbol, "MapIcon") : std::nullopt;
    if (!icon) return MapLayout::Unknown;
    if (icon->kind != "ObjectProperty" || icon->size != sizeof(std::uintptr_t) ||
        icon->dimension != 1 || icon->offset != offsets.entry_icon)
        return MapLayout::Mismatch;
    return MapLayout::Verified;
}

MapLayout UnrealMapEngine::world_icon(const ObjectRef& object)
{
    const auto native = engine_.find("/Script/AT.AT_UIMapWorldIcon");
    if (!native) return MapLayout::Unknown;
    if (!engine_.is_a(object, native)) return MapLayout::Mismatch;
    const auto boxes = engine_.field(native, "TextBoxCtn");
    if (!boxes) return MapLayout::Unknown;
    // The Dragon Ball byte and the label follow the last reflected member.
    const auto& offsets = world_map_offsets(engine_.hd());
    if (!array_property(*boxes) || boxes->offset + boxes->size > offsets.icon_dragon_ball)
        return MapLayout::Mismatch;
    return MapLayout::Verified;
}

MapLayout UnrealMapEngine::icon_switch(const ObjectRef& object)
{
    const auto native = engine_.find("/Script/AT.AT_MapIconSwitchBase");
    if (!native) return MapLayout::Unknown;
    if (!engine_.is_a(object, native)) return MapLayout::Mismatch;
    const auto target = engine_.field(native, "Target");
    if (!target) return MapLayout::Unknown;
    // GetType reads a native byte that precedes the reflected Target pointer.
    const auto& offsets = world_map_offsets(engine_.hd());
    if (target->kind != "ObjectProperty" || target->offset <= offsets.switch_type)
        return MapLayout::Mismatch;
    return MapLayout::Verified;
}

std::optional<TravelEntry> UnrealMapEngine::entry(const ObjectRef& host, std::int32_t index)
{
    if (index < 0 || !engine_.live(host) || layout(host, MapShape::WorldHost) == MapLayout::Mismatch)
        return std::nullopt;
    const auto& offsets = world_map_offsets(engine_.hd());
    const auto base = host.address + offsets.info_icons;
    const auto data = kakarot::read<std::uintptr_t>(base);
    const auto count = kakarot::read<std::int32_t>(base + 8);
    const auto capacity = kakarot::read<std::int32_t>(base + 12);
    if (!data || !*data || !count || !capacity || *count < 1 || *count > 255 || *count > *capacity ||
        index >= *count)
        return std::nullopt;
    const auto element = *data + static_cast<std::uintptr_t>(index) * offsets.entry_stride;
    const auto icon = kakarot::read<std::uintptr_t>(element + offsets.entry_icon);
    const auto unlocked = kakarot::read<std::uint8_t>(element + offsets.entry_unlocked);
    if (!icon || !unlocked) return std::nullopt;
    return TravelEntry{*icon, *unlocked != 0};
}

std::string UnrealMapEngine::native_string(const ObjectRef& owner, std::uint32_t offset)
{
    if (!offset || !engine_.live(owner)) return {};
    return engine_.string_at(owner.address + offset);
}

ObjectRef UnrealMapEngine::component_getter(const ObjectRef& actor_class)
{
    // UActorComponent* AActor::GetComponentByClass(TSubclassOf<UActorComponent>) const
    const auto descriptor = engine_.field(actor_class, "GetComponentByClass");
    if (!descriptor || descriptor->kind != "Function") return {};
    const auto function = descriptor->descriptor.object;
    const auto header = engine_.inspect(function);
    if (!header || header->outer != actor_class.address ||
        engine_.parameter_size(function) != 2 * sizeof(std::uintptr_t))
        return {};
    bool input = false;
    bool output = false;
    for (const auto& field : engine_.fields(function)) {
        if (!(field.flags & parameter_flag)) continue;
        if (field.dimension != 1 || field.size != sizeof(std::uintptr_t)) return {};
        if (field.flags & return_flag) {
            if (output || field.kind != "ObjectProperty" || field.offset != sizeof(std::uintptr_t)) return {};
            output = true;
        } else {
            if (input || field.kind != "ClassProperty" || field.offset != 0) return {};
            input = true;
        }
    }
    return input && output ? function : ObjectRef{};
}

std::optional<std::uint8_t> UnrealMapEngine::actor_icon_type(const ObjectRef& actor)
{
    if (!engine_.live(actor)) return std::nullopt;
    const auto component_class = engine_.find("/Script/AT.ATMapIconComponent");
    const auto actor_class = engine_.find("/Script/Engine.Actor");
    if (!component_class || !actor_class || !engine_.is_a(actor, actor_class)) return std::nullopt;
    const auto function = component_getter(actor_class);
    if (!function) return std::nullopt;
    alignas(16) std::array<std::uintptr_t, 2> parameters{component_class.address, 0};
    if (!engine_.call(actor, function, parameters.data())) return std::nullopt;
    const auto component = engine_.capture(parameters[1]);
    if (!component || !engine_.is_a(component, component_class)) return std::nullopt;
    const auto type = engine_.field(engine_.capture(component.type), "MapIconType");
    if (!type || (type->kind != "ByteProperty" && type->kind != "EnumProperty") ||
        type->size != 1 || type->dimension != 1)
        return std::nullopt;
    return kakarot::read<std::uint8_t>(component.address + type->offset);
}

bool UnrealMapEngine::write_selection(const ObjectRef& host, std::int32_t index)
{
    if (layout(host, MapShape::WorldHost) != MapLayout::Verified ||
        engine_.kind_of(host) != "Map_World_C")
        return false;
    // The game's confirm core travels to whatever index it finds, locked or not.
    const auto chosen = entry(host, index);
    const auto& offsets = world_map_offsets(engine_.hd());
    const auto phase = kakarot::read<std::int32_t>(host.address + offsets.state);
    if (!chosen || !phase || (!chosen->unlocked && *phase != world_area_select)) return false;
    const auto target = host.address + offsets.selection;
    if (!guarded_store(target, index)) return false;
    return kakarot::read<std::int32_t>(target) == index;
}

ObjectRef UnrealMapEngine::confirm_function(const ObjectRef& host)
{
    const auto native = engine_.find("/Script/AT.AT_UIMapWorld");
    if (!native || !engine_.is_a(host, native)) return {};
    const auto descriptor = engine_.field(native, "InputConfirm");
    if (!descriptor || descriptor->kind != "Function") return {};
    const auto function = descriptor->descriptor.object;
    const auto header = engine_.inspect(function);
    if (!header || header->outer != native.address || engine_.parameter_size(function) != 0)
        return {};
    for (const auto& field : engine_.fields(function))
        if (field.flags & parameter_flag) return {};
    return function;
}

bool UnrealMapEngine::confirm(const ObjectRef& host)
{
    if (layout(host, MapShape::WorldHost) != MapLayout::Verified ||
        engine_.kind_of(host) != "Map_World_C")
        return false;
    const auto function = confirm_function(host);
    if (!function) return false;
    alignas(16) std::array<std::byte, 16> parameters{};
    return engine_.call(host, function, parameters.data());
}

}
