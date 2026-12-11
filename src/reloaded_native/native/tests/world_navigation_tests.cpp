#include "world_navigation.h"
#include "hud.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <iostream>
#include <map>
#include <stdexcept>

namespace {

using namespace kakarot;
using namespace kakarot::native;
using namespace std::chrono_literals;

struct Node {
    std::string kind;
    std::string text;
    bool live{true};
    bool rendered{true};
    ObjectRef owner;
    std::map<std::string_view, ObjectRef> children;
    std::map<std::string_view, std::vector<ObjectRef>> arrays;
    std::map<std::string_view, std::int64_t> integer;
    std::map<std::string_view, std::string> strings;
    std::map<std::uint32_t, std::uint8_t> raw;
    std::map<WorldVector, WorldPoint> vectors;
    std::optional<MarkerBounds> bounds;
    std::vector<std::string> drop_names;
};

class Fixture final : public Ui, public WorldNavigationSource {
public:
    explicit Fixture(bool hd = true) : hd_(hd) {}

    ObjectRef make(std::string kind)
    {
        const auto id = static_cast<std::uint32_t>(nodes_.size() + 1);
        nodes_[id].kind = std::move(kind);
        return {id, id * 16u, 1, 1, id};
    }

    Node& node(ObjectRef object) { return nodes_.at(object.index); }
    bool hd() const override { return hd_; }
    bool live(const ObjectRef& object) const override
    {
        const auto found = nodes_.find(object.index);
        return object && found != nodes_.end() && found->second.live;
    }
    ObjectRef capture(std::uintptr_t) override { return {}; }
    ObjectRef find(std::string_view) override { return {}; }
    ObjectRef root(UiRoot id) override
    {
        const auto found = roots.find(id);
        return found == roots.end() ? ObjectRef{} : found->second;
    }
    std::vector<ObjectRef> instances(std::string_view name) override
    {
        const auto found = indexed.find(name);
        return found == indexed.end() ? std::vector<ObjectRef>{} : found->second;
    }
    ObjectRef child(const ObjectRef& object, std::string_view name) override
    {
        if (!live(object)) return {};
        const auto found = node(object).children.find(name);
        return found == node(object).children.end() ? ObjectRef{} : found->second;
    }
    std::vector<ObjectRef> children(const ObjectRef&, std::string_view) override { return {}; }
    std::optional<std::int64_t> integer(const ObjectRef& object, std::string_view name) override
    {
        if (!live(object)) return {};
        const auto found = node(object).integer.find(name);
        return found == node(object).integer.end() ? std::nullopt : std::optional(found->second);
    }
    std::string property_text(const ObjectRef& object, std::string_view member) override
    {
        if (!live(object)) return {};
        const auto& strings = node(object).strings;
        const auto value = strings.find(member);
        return value != strings.end() ? value->second : std::string{};
    }
    std::string name(const ObjectRef& object) override { return kind(object); }
    std::string kind(const ObjectRef& object) override { return live(object) ? node(object).kind : std::string{}; }
    std::string path(const ObjectRef&) override { return {}; }
    std::string text(const ObjectRef& object) override { return live(object) ? node(object).text : std::string{}; }
    std::optional<std::uint8_t> visibility(const ObjectRef&) override { return {}; }
    bool on_screen(const ObjectRef& object) override { return live(object) && nodes_.at(object.index).rendered; }
    bool rendered(const ObjectRef& object) override { return on_screen(object); }
    bool read_bytes(const ObjectRef& object, std::uint32_t offset, std::span<std::byte> output) const override
    {
        if (!live(object) || output.size() != 1) return false;
        const auto& values = nodes_.at(object.index).raw;
        if (const auto found = values.find(offset); found != values.end()) {
            output[0] = std::byte{found->second};
            return true;
        }
        return false;
    }
    ObjectRef world() const override { return active_world; }
    bool in_world(const ObjectRef& object) override { return active_world && live(object); }
    bool is_a(const ObjectRef& object, std::string_view path) override
    {
        return live(object) && path.ends_with(node(object).kind);
    }
    ObjectRef component_owner(const ObjectRef& component) override
    {
        if (!live(component)) return {};
        const auto owner = node(component).owner;
        return is_a(owner, "/Script/Engine.Actor") || is_a(owner, "/Script/AT.ATGameMode") ? owner : ObjectRef{};
    }
    std::optional<WorldPoint> vector(const ObjectRef& object, WorldVector kind) override
    {
        if (!live(object)) return {};
        ++vector_calls;
        const auto found = node(object).vectors.find(kind);
        return found == node(object).vectors.end() ? std::nullopt : std::optional(found->second);
    }
    std::optional<MarkerBounds> bounds(const ObjectRef& object, bool) override
    {
        return live(object) ? node(object).bounds : std::nullopt;
    }
    std::vector<std::string> drop_names(Ui&, const ObjectRef& object, bool) override
    {
        return live(object) ? node(object).drop_names : std::vector<std::string>{};
    }
    std::optional<VisibilityHit> visibility_ray(const ObjectRef& actor, WorldPoint from, WorldPoint to,
                                                const ObjectRef&) override
    {
        if (action_sightline && live(actor)) return VisibilityHit{!*action_sightline, 40, 0};
        if (!probe_walls || !live(actor)) return {};
        ++ray_calls;
        return VisibilityHit{true, 700, to.y < from.y ? 0.0 : 1.0};
    }
    ObjectRef lock_on(Ui&, const ObjectRef& player) override
    {
        ++lock_reads;
        return live(player) && live(lock_target) ? lock_target : ObjectRef{};
    }
    std::optional<std::size_t> references(const ObjectRef& object, std::string_view member,
                                           std::size_t offset, std::span<ObjectRef> output) override
    {
        if (!live(object) || (member == "MapIconList" && offset == unreadable_icon_offset)) return {};
        const auto found = node(object).arrays.find(member);
        if (found == node(object).arrays.end()) return {};
        const auto& all = found->second;
        const auto count = std::min(output.size(), all.size() - std::min(offset, all.size()));
        std::copy_n(all.begin() + std::min(offset, all.size()), count, output.begin());
        return all.size();
    }

    ObjectRef add_marker(ObjectRef map, unsigned type, WorldPoint position,
                         bool visible = true, bool active = true, ObjectRef owner = {})
    {
        const auto icon = make("AT_UIMiniMapIcon");
        const auto image = make("AT_MapIconSwitchBase");
        const auto actor = make("Actor");
        node(image).raw[hd_ ? 0x3d0 : 0x398] = static_cast<std::uint8_t>(type);
        node(image).rendered = visible;
        node(actor).vectors[WorldVector::ActorLocation] = position;
        node(actor).integer["bHidden"] = 0;
        node(icon).raw[0x88] = active ? 1 : 0;
        node(icon).raw[0x89] = visible ? 1 : 0;
        node(icon).children = {{"WL_Owner", owner ? owner : map}, {"WL_Icon_ImgSw", image}, {"TargetActor", actor}};
        node(map).arrays["MapIconList"].push_back(icon);
        return icon;
    }

    ObjectRef setup_field()
    {
        active_world = make("World");
        roots[UiRoot::Field] = make("AT_UIFieldManager");
        roots[UiRoot::Hud] = make("AT_GameHUD");
        const auto map_manager = make("AT_UIMapManager");
        const auto map = make("AT_UIMiniMapRadar");
        const auto player = make("Actor");
        const auto camera = make("PlayerCameraManager");
        node(player).vectors[WorldVector::ActorLocation] = {1000, 1000, 0};
        node(camera).vectors[WorldVector::CameraRotation] = {};
        node(roots.at(UiRoot::Field)).children["MapMng"] = map_manager;
        node(map_manager).children["MinimapIns"] = map;
        node(map).children = {{"PlayerIns", player}, {"CameraMng", camera}};
        node(map).arrays = {{"MapNaviIconList", {}}, {"MapIconList", {}}};
        return map;
    }

    ObjectRef quest_manager()
    {
        const auto mode = make("ATGameMode");
        const auto manager = make("QuestManager");
        node(active_world).children["AuthorityGameMode"] = mode;
        indexed["QuestManager"].push_back(manager);
        node(manager).owner = mode;
        node(manager).strings["NavigatedSubQuestId"] = "None";
        return manager;
    }

    ObjectRef add_quest_navi(ObjectRef map, unsigned type, WorldPoint location, bool marked)
    {
        const auto icon = make("AT_UIMiniMapNaviIcon");
        const auto inside = make("AT_MapIconSwitchBase");
        const auto actor = make("Actor");
        const auto glyph = make("Image");
        node(icon).children = {{"WL_Owner", map}, {"WL_QuestIconSw", inside}, {"TargetActor", actor}};
        node(icon).raw[0x88] = 1;
        node(inside).children = {{"Target", actor}, {"WL_Prgrs_Navi", glyph}};
        node(inside).raw[hd_ ? 0x3d0 : 0x398] = static_cast<std::uint8_t>(type);
        node(glyph).rendered = marked;
        node(actor).vectors[WorldVector::ActorLocation] = location;
        node(actor).integer["bHidden"] = 0;
        node(map).arrays["MapNaviIconList"].push_back(icon);
        return icon;
    }

    void add_enemy(ObjectRef actor, WorldPoint position, bool hidden = false)
    {
        const auto mesh = make("SkinnedMeshComponent");
        const auto asset = make("SkeletalMesh");
        const auto side = make("ATEnemyAttributeComponent");
        node(mesh).children["SkeletalMesh"] = asset;
        node(mesh).integer = {{"bVisible", 1}, {"bHiddenInGame", 0}};
        node(actor).kind = "AT_Character";
        node(actor).children = {{"Mesh", mesh}, {"AttributeComponent", side}};
        node(actor).integer = {{"bHidden", hidden}, {"SpawnType", 2}};
        node(actor).vectors = {{WorldVector::ActorLocation, position}, {WorldVector::ActorRotation, {0, 180, 0}}};
        indexed["AT_Character"].push_back(actor);
    }

    std::map<UiRoot, ObjectRef> roots;
    std::map<std::string_view, std::vector<ObjectRef>> indexed;
    ObjectRef active_world;
    ObjectRef lock_target;
    std::optional<std::size_t> unreadable_icon_offset;
    unsigned vector_calls{};
    unsigned ray_calls{};
    unsigned lock_reads{};
    bool probe_walls{};
    std::optional<bool> action_sightline;

private:
    std::map<unsigned, Node> nodes_;
    bool hd_;
};

void check(bool condition, const char* description)
{
    if (!condition) throw std::runtime_error(description);
}

void warm_picker(WorldNavigation& nav, Fixture& ui, WorldNavigationObservation& world)
{
    // Let the actor banks finish their bounded scans. The caller owns the
    // initial observation so it can assert any immediate output.
    for (unsigned i = 0; i < 6; ++i) {
        world.now += 100ms;
        nav.observe(ui, world);
    }
}

bool notice(const WorldNavigationResponse& response, FieldNotice kind)
{
    return std::ranges::find(response.field.speech(), kind) != response.field.speech().end();
}

void picker_admits_only_live_visible_owned_markers(bool hd)
{
    Fixture ui(hd);
    const auto map = ui.setup_field();
    const auto visible_quest = ui.add_marker(map, 24, {5000, 1000, 0});
    ui.add_marker(map, 8, {2000, 1000, 0}, false);
    ui.add_marker(map, 28, {2200, 1000, 0}, true, false);
    ui.add_marker(map, 28, {2400, 1000, 0}, true, true, ui.make("OtherMinimap"));
    const auto visible_ball = ui.add_marker(map, 28, {3800, 1000, 0});
    WorldNavigation nav(ui);
    WorldNavigationObservation world{.gameplay = true};
    auto response = nav.observe(ui, world);
    check(response.field_open && response.tracking_started && response.tracking_started->label_key == "nav_main",
          "the active visible quest marker starts tracking automatically");
    warm_picker(nav, ui, world);
    RadarPickerInput input{.now = world.now, .keyboard = RadarCommand::Toggle, .can_block_keyboard = true};
    auto menu = nav.picker(ui, input);
    check(menu.notice == RadarNotice::Opened && menu.focus && menu.focus->category_key == "radar_cat_quests" &&
          menu.lease_keyboard && !menu.lease_pad, "keyboard-only picker opens at the visible quest");
    input.keyboard = RadarCommand::NextCategory;
    menu = nav.picker(ui, input);
    check(menu.notice == RadarNotice::Category && menu.focus && menu.focus->category_key == "radar_cat_dragonball" &&
          menu.focus->count == 1, "inactive, hidden and other-minimap markers never enter the picker");

    const auto actor = ui.node(visible_ball).children.at("TargetActor");
    ui.node(actor).live = false;
    input.keyboard = RadarCommand::Select;
    menu = nav.picker(ui, input);
    check(menu.notice == RadarNotice::Unavailable && !menu.lease_keyboard && !nav.picker_open(),
          "retiring the focused actor withdraws the selection and releases the keyboard");
    check(nav.tracking() && nav.tracking()->identity == ui.node(visible_quest).children.at("TargetActor").generation,
          "failed selection leaves the existing tracked quest intact");
    const auto reads = ui.vector_calls;
    world.transition = true;
    response = nav.observe(ui, world);
    check(!response.field_open && response.field.silence && !nav.tracking() && ui.vector_calls == reads,
          "the transition gate halts vector reads and clears previously guided targets");
}

void area_map_dragon_balls_remain_trackable_outside_the_minimap_circle(bool hd)
{
    Fixture ui(hd);
    const auto map = ui.setup_field();
    const auto distant = ui.add_marker(map, 28, {55000, 1000, 0}, false);
    const auto actor = ui.node(distant).children.at("TargetActor");
    const auto unavailable = ui.add_marker(map, 28, {2000, 1000, 0}, false, false);
    const auto hidden = ui.add_marker(map, 28, {3000, 1000, 0}, false);
    ui.node(ui.node(hidden).children.at("TargetActor")).integer["bHidden"] = 1;
    ui.add_marker(map, 28, {4000, 1000, 0}, false, true, ui.make("OtherMinimap"));
    WorldNavigation nav(ui);
    WorldNavigationObservation world{.gameplay = true};
    nav.observe(ui, world);
    warm_picker(nav, ui, world);
    RadarPickerInput input{.now = world.now, .keyboard = RadarCommand::Toggle, .can_block_keyboard = true};
    auto menu = nav.picker(ui, input);
    check(menu.notice == RadarNotice::Opened && menu.focus && menu.focus->identity == actor.generation &&
          menu.focus->count == 1 && menu.focus->position.distance_m == 540,
          "the picker exposes an owned area-map Dragon Ball outside the minimap circle");
    input.keyboard = RadarCommand::Select;
    check(nav.picker(ui, input).notice == RadarNotice::Selected, "the distant Dragon Ball can be selected");
    world.now += 100ms;
    auto response = nav.observe(ui, world);
    check(nav.tracking() && nav.tracking()->identity == actor.generation && response.field.cue &&
          response.field.cue->sound == GuidanceSound::Beacon,
          "minimap clipping alone does not interrupt Dragon Ball guidance");

    const auto second_actor = ui.node(unavailable).children.at("TargetActor");
    ui.node(unavailable).raw[0x88] = 1;
    ui.node(distant).raw[0x88] = 0;
    for (unsigned i = 0; i < 8 && (!nav.tracking() || nav.tracking()->identity != second_actor.generation); ++i) {
        world.now += 100ms;
        response = nav.observe(ui, world);
    }
    check(!response.sweep_done && nav.tracking() && nav.tracking()->identity == second_actor.generation,
          "native release advances guidance to the next ball even outside the minimap circle");
}

void a_picked_side_quest_follows_its_next_phase()
{
    // HD play session 2026-12-05: a side quest locked from the picker went silent after its
    // step was done, because the next phase's marker is a different actor.
    Fixture ui;
    const auto map = ui.setup_field();
    const auto step = ui.add_marker(map, 26, {1500, 1000, 0});
    ui.add_marker(map, 24, {9000, 1000, 0});
    WorldNavigation nav(ui);
    WorldNavigationObservation world{.gameplay = true};
    nav.observe(ui, world);
    warm_picker(nav, ui, world);
    RadarPickerInput input{.now = world.now, .keyboard = RadarCommand::Toggle, .can_block_keyboard = true};
    auto menu = nav.picker(ui, input);
    check(menu.focus && menu.focus->label_key == "nav_sub", "the nearest quest row is the side quest");
    input.keyboard = RadarCommand::Select;
    nav.picker(ui, input);
    check(nav.tracking() && nav.tracking()->identity == ui.node(step).children.at("TargetActor").generation,
          "selecting the side quest locks onto its current step");
    ui.node(step).raw[0x88] = 0;
    const auto next = ui.add_marker(map, 26, {2500, 1000, 0});
    const auto next_actor = ui.node(next).children.at("TargetActor").generation;
    world.now = input.now;
    for (unsigned i = 0; i < 40 && (!nav.tracking() || nav.tracking()->identity != next_actor); ++i) {
        world.now += 100ms;
        nav.observe(ui, world);
    }
    check(nav.tracking() && nav.tracking()->identity == next_actor,
          "the lock follows the side quest to its next phase instead of the main quest");
}

void checked_navigation_is_default_and_holds_unverified_cues()
{
    class UnavailableTerrain final : public TerrainSource {
    public:
        std::optional<TerrainSample> sample(const ObjectRef&, const ObjectRef&) override { return {}; }
        TerrainHit trace(TerrainProbe, const TerrainSample&, WorldPoint, WorldPoint) override { return {}; }
    } terrain;
    Fixture ui;
    const auto map = ui.setup_field();
    ui.add_marker(map, 24, {1070, 1000, 0});
    WorldNavigation nav(ui, &terrain);
    WorldNavigationObservation world{.gameplay = true};
    auto response = nav.observe(ui, world);
    check(response.terrain && response.terrain->status == TerrainStatus::Fallback && response.announce_terrain,
          "the default guidance attempts a checked route and reports an unavailable result");
    // A failed check no longer silences the beacon (it left the player stranded, 2026-12-05):
    // it points straight at the target, but still never claims arrival across geometry.
    check(response.field.position && response.field.cue && response.field.cue->sound == GuidanceSound::Beacon &&
              !notice(response, FieldNotice::AtMarker) && !notice(response, FieldNotice::Arrived),
          "an unverified approach keeps the beacon but offers no arrival across geometry");
    check(!nav.toggle_route(), "the existing toggle lets the player select a direct bearing");
    world.now += 100ms;
    response = nav.observe(ui, world);
    check(!response.terrain && notice(response, FieldNotice::AtMarker),
          "explicit direct mode identifies the marker when reached");
}

void quest_npc_requires_its_own_visible_action()
{
    Fixture ui;
    const auto map = ui.setup_field();
    const auto icon = ui.add_marker(map, 24, {1080, 1000, 0});
    const auto npc = ui.node(icon).children.at("TargetActor");
    const auto talk = ui.make("NpcTalkComponent");
    const auto other = ui.make("NpcTalkComponent");
    const auto manager = ui.make("NpcTalkManager");
    const auto popup = ui.make("AT_UICmnActionPopUp");
    const auto core = ui.make("AT_UICmnActionPopUpCore");
    const auto label = ui.make("TextBlock");
    ui.node(npc).children["NpcTalkComponent"] = talk;
    ui.node(talk).owner = npc;
    ui.node(talk).strings["m_talkParamId"] = "StoryTalk";
    ui.node(ui.roots.at(UiRoot::Field)).children["ActionPopUp"] = popup;
    ui.node(popup).children["CoreAction"] = core;
    ui.node(core).children["ActionTxtMain"] = label;
    ui.node(label).text = "Talk";
    ui.indexed["NpcTalkManager"].push_back(manager);
    ui.node(manager).children["TalkTarget"] = other;
    ui.action_sightline = true;

    WorldNavigation nav(ui);
    WorldNavigationObservation world{.gameplay = true};
    auto out = nav.observe(ui, world);
    check(out.field.cue && out.field.cue->sound == GuidanceSound::Beacon &&
          !notice(out, FieldNotice::InteractionReady), "another NPC's Talk prompt never completes the route");

    ui.node(manager).children["TalkTarget"] = talk;
    ui.action_sightline = false;
    world.now += 1s;
    out = nav.observe(ui, world);
    check(!notice(out, FieldNotice::InteractionReady), "a wall blocks arrival even when Talk is selected");

    ui.action_sightline = true;
    ui.node(label).rendered = false;
    world.now += 1s;
    out = nav.observe(ui, world);
    check(!notice(out, FieldNotice::InteractionReady), "hidden native prompts cannot complete an approach");

    ui.node(label).rendered = true;
    world.now += 1s;
    out = nav.observe(ui, world);
    check(out.field.cue && out.field.cue->sound == GuidanceSound::Arrival &&
          notice(out, FieldNotice::InteractionReady), "the exact reachable NPC's Talk prompt completes the route");
}

void fishing_markers_use_the_linked_start_point()
{
    Fixture ui;
    const auto map = ui.setup_field();
    const auto icon = ui.add_marker(map, 5, {8000, 2000, 0});
    const auto area = ui.node(icon).children.at("TargetActor");
    const auto start = ui.make("FishingStartPoint");
    ui.node(area).kind = "FishingArea";
    ui.node(area).children["FishingStartPoint"] = start;
    ui.node(start).vectors[WorldVector::ActorLocation] = {3000, 1000, 0};
    WorldNavigation nav(ui);
    WorldNavigationObservation world{.gameplay = true};
    nav.observe(ui, world);
    warm_picker(nav, ui, world);
    const auto response = nav.picker(ui, {.now = world.now, .keyboard = RadarCommand::Toggle, .can_block_keyboard = true});
    check(response.focus && response.focus->label_key == "cat_fishing" && response.focus->position.distance_m == 20,
          "the fishing marker guides to the linked entrance at the bank");
}

void race_read_comes_from_the_rendered_hud_owner()
{
    Fixture ui;
    ui.setup_field();
    const auto manager = ui.make("AT_UIMiniGameManager");
    const auto hud = ui.make("AT_UIMiniGameRace");
    const auto count = ui.make("TextBlock");
    const auto hidden_timer = ui.make("Timer");
    const auto value = ui.make("TextBlock");
    ui.node(ui.root(UiRoot::Hud)).children["UIMiniGameManager"] = manager;
    ui.node(manager).children["UIMiniGameRace"] = hud;
    ui.node(hud).children = {{"WL_Txt_Num_Cp", count}, {"WL_Mgame_Race_List01", hidden_timer}};
    ui.node(hud).vectors = {{WorldVector::RaceCheckpoint, {1000, 11000, 0}}, {WorldVector::RacePlayer, {1000, 1000, 0}}};
    ui.node(count).text = "03/08";
    ui.node(hidden_timer).children["WL_Txt_Num_Time"] = value;
    ui.node(hidden_timer).rendered = false;
    ui.node(value).text = "0'09.800";
    WorldNavigation nav(ui);
    auto response = nav.observe(ui, {.gameplay = true});
    check(response.race.owns_audio && response.race.cue && !response.field_open && nav.race_status() &&
          nav.race_status()->checkpoint == "03/08" && nav.race_status()->timers[1].text.empty(),
          "race HUD owns checkpoint guidance and excludes hidden timers");
    ui.node(hud).rendered = false;
    response = nav.observe(ui, {.now = GuidanceTime{} + 100ms, .gameplay = true});
    check(response.race.owns_audio && response.race.silence && !nav.race_status(),
          "hidden race HUD only retains the audio grace period");
}

void side_guidance_follows_the_owned_marked_objective(bool hd)
{
    Fixture ui(hd);
    const auto map = ui.setup_field();
    ui.add_marker(map, 24, {5000, 1000, 0});
    ui.add_marker(map, 26, {2000, 1000, 0});
    const auto closer = ui.add_quest_navi(map, 26, {2500, 1000, 0}, false);
    const auto selected = ui.add_quest_navi(map, 72, {6000, 1000, 0}, false);
    const auto actor = ui.node(selected).children.at("TargetActor");
    const auto inner = ui.node(selected).children.at("WL_QuestIconSw");
    const auto glyph = ui.node(inner).children.at("WL_Prgrs_Navi");
    const auto manager = ui.quest_manager();
    WorldNavigation nav(ui);
    WorldNavigationObservation input{.gameplay = true};
    nav.observe(ui, input);
    check(nav.tracking() && nav.tracking()->label_key == "nav_main", "default prioritizes the visible main quest");
    input.now += 200ms;
    ui.node(manager).strings["NavigatedSubQuestId"] = "A_Sub_Quest";
    ui.node(glyph).rendered = true;
    nav.objective_changed(QuestKind::Sub, {}, true, input.now);
    nav.observe(ui, input);
    check(nav.tracking() && nav.tracking()->identity == actor.generation &&
          nav.tracking()->label_key == "nav_tracked_side_area",
          "a tracked side quest uses its marked region even with two closer quest markers");
    input.now += 200ms;
    nav.objective_changed(QuestKind::Main, {}, true, input.now);
    nav.observe(ui, input);
    check(nav.tracking() && nav.tracking()->identity == actor.generation,
          "a background main quest update keeps the game's marked side quest");
    const auto closer_switch = ui.node(closer).children.at("WL_QuestIconSw");
    const auto closer_glyph = ui.node(closer_switch).children.at("WL_Prgrs_Navi");
    ui.node(closer_glyph).rendered = true;
    input.now += 100ms;
    nav.observe(ui, input);
    check(nav.tracking() && nav.tracking()->identity == actor.generation,
          "a second mark for a poll keeps the side quest being followed");
    input.now += 3s;
    nav.observe(ui, input);
    check(!nav.tracking(), "two distinct marked actors leave the selected side quest unresolved");
    ui.node(closer_glyph).rendered = false;
    ui.node(inner).children["Target"] = ui.node(closer).children.at("TargetActor");
    input.now += 100ms;
    nav.observe(ui, input);
    check(!nav.tracking(), "a stale marked glyph with a different underlying actor is never used");
    input.now += 200ms;
    ui.node(glyph).rendered = false;
    ui.node(manager).strings["NavigatedSubQuestId"] = "None";
    nav.objective_changed({}, QuestKind::Sub, true, input.now);
    nav.observe(ui, input);
    check(nav.tracking() && nav.tracking()->label_key == "nav_main", "confirmed side-quest finish releases its focus");
}

void a_blinking_side_mark_does_not_bounce_the_radar(bool hd)
{
    // No quest manager: the game does not say which quest it navigates, only the icon's mark does.
    Fixture ui(hd);
    const auto map = ui.setup_field();
    ui.add_marker(map, 24, {5000, 1000, 0});
    const auto side = ui.add_quest_navi(map, 26, {6000, 1000, 0}, false);
    const auto actor = ui.node(side).children.at("TargetActor");
    const auto glyph = ui.node(ui.node(side).children.at("WL_QuestIconSw")).children.at("WL_Prgrs_Navi");
    WorldNavigation nav(ui);
    WorldNavigationObservation input{.gameplay = true};
    unsigned changes{};
    std::uint64_t last{};
    const auto run = [&](unsigned polls, auto mark) {
        for (unsigned i = 0; i < polls; ++i) {
            ui.node(glyph).rendered = mark(i);
            nav.observe(ui, input);
            const auto now = nav.tracking() ? nav.tracking()->identity : 0;
            changes += i > 0 && now != last;
            last = now;
            input.now += 100ms;
        }
    };
    run(30, [](unsigned) { return false; });
    check(nav.tracking() && nav.tracking()->label_key == "nav_main", "the main quest is followed first");
    changes = 0;
    run(60, [](unsigned i) { return i % 6 < 3; });
    check(changes == 0 && nav.tracking()->label_key == "nav_main", "a blinking side mark does not take the radar");
    run(30, [](unsigned) { return true; });
    check(nav.tracking() && nav.tracking()->identity == actor.generation, "a side mark that stays takes the radar");
    changes = 0;
    run(60, [](unsigned i) { return i % 10 < 3; });
    check(changes == 0, "a blinking mark does not drop the side quest being followed");
    run(40, [](unsigned) { return false; });
    check(nav.tracking() && nav.tracking()->label_key == "nav_main", "a side mark that is gone hands the radar back");
}

void companion_cycle_only_admits_visible_allies()
{
    Fixture ui;
    const auto map = ui.setup_field();
    ui.add_marker(map, 24, {5000, 1000, 0});
    const auto ally = ui.make("Actor");
    const auto hidden = ui.make("Actor");
    const auto enemy = ui.make("Actor");
    const auto player_attributes = ui.make("ATPlayerAttributeComponent");
    const auto enemy_attributes = ui.make("ATEnemyAttributeComponent");
    for (const auto actor : {ally, hidden, enemy}) {
        ui.node(actor).vectors[WorldVector::ActorLocation] = {3000, 1000, 0};
        ui.node(actor).children["AttributeComponent"] = actor == enemy ? enemy_attributes : player_attributes;
        ui.node(actor).integer["bHidden"] = actor == hidden;
    }
    ui.indexed["AT_Character"] = {enemy, hidden, ally};
    WorldNavigation nav(ui);
    nav.observe(ui, {.gameplay = true});
    const auto companion = nav.cycle_companion(ui);
    check(companion.notice == CompanionNotice::Tracking && companion.focus &&
          companion.focus->identity == ally.generation && companion.focus->count == 1 &&
          companion.focus->label_key == "cat_companion",
          "companion cycling excludes hidden party actors and enemies");
    check(nav.cycle_companion(ui).notice == CompanionNotice::Quest,
          "cycling beyond the last visible ally returns to quest mode");
}

void active_trigger_uses_its_owned_collision_bounds()
{
    Fixture ui;
    const auto map = ui.setup_field();
    const auto icon = ui.add_marker(map, 24, {2500, 1000, 0});
    const auto actor = ui.node(icon).children.at("TargetActor");
    ui.node(actor).kind = "TriggerBase";
    ui.node(actor).bounds = MarkerBounds{{2500, 1000, 0}, {1600, 250, 200}};
    WorldNavigation nav(ui);
    const auto out = nav.observe(ui, {.gameplay = true});
    check(out.field.cue && out.field.cue->sound == GuidanceSound::Arrival,
          "the current trigger volume is reached beyond the marker's origin radius");
}

void race_collects_only_visible_course_objects()
{
    Fixture ui;
    ui.setup_field();
    const auto manager = ui.make("AT_UIMiniGameManager");
    const auto hud = ui.make("AT_UIMiniGameRace");
    ui.node(ui.root(UiRoot::Hud)).children["UIMiniGameManager"] = manager;
    ui.node(manager).children["UIMiniGameRace"] = hud;
    ui.node(hud).vectors = {{WorldVector::RaceCheckpoint, {1000, 11000, 0}}, {WorldVector::RacePlayer, {1000, 1000, 0}}};
    const auto hidden = ui.make("BoostPointActor");
    const auto visible = ui.make("BoostPointActor");
    ui.node(hidden).integer["bHidden"] = 1;
    ui.node(visible).integer["bHidden"] = 0;
    ui.node(hidden).vectors[WorldVector::ActorLocation] = {1000, 2000, 0};
    ui.node(visible).vectors[WorldVector::ActorLocation] = {1000, 4000, 0};
    ui.indexed["BoostPointActor"] = {hidden, visible};
    WorldNavigation nav(ui);
    auto response = nav.observe(ui, {.gameplay = true});
    check(response.race.cue && response.race.cue->sound == GuidanceSound::Item,
          "a visible boost on the owned race HUD's route becomes the primary cue");
    ui.node(visible).integer["bHidden"] = 1;
    response = nav.observe(ui, {.now = GuidanceTime{} + 1000ms, .gameplay = true});
    check(response.race.cue && response.race.cue->sound == GuidanceSound::Beacon,
          "a hidden ring immediately hands the beacon back to the actual checkpoint");
}

void visible_checklist_item_can_override_generic_quest_markers()
{
    Fixture ui;
    const auto map = ui.setup_field();
    ui.add_marker(map, 24, {6500, 1000, 0});
    const auto icon = ui.add_marker(map, 6, {1800, 1000, 0});
    const auto item = ui.node(icon).children.at("TargetActor");
    ui.node(item).integer["InteractState"] = 1;
    ui.node(item).drop_names = {"Wood", "Namekian Fruit"};
    const std::array requirements{QuestItem{QuestKind::Main, "Namekian Fruit", 1, 3}};
    WorldNavigation nav(ui);
    WorldNavigationObservation input{.gameplay = true, .requirements = requirements};
    auto response = nav.observe(ui, input);
    check(response.tracking_started && response.tracking_started->identity == item.generation &&
          response.tracking_started->resolved_label == "Namekian Fruit (1/3)" && response.field.cue &&
          response.field.cue->sound == GuidanceSound::Beacon,
          "matching a visible checklist row selects the known alternate drop with a tight arrival radius");
    ui.node(item).integer["TreasureState"] = 11;
    input.now += 100ms;
    response = nav.observe(ui, input);
    check(response.tracking_started && response.tracking_started->label_key == "nav_main",
          "a taken item cannot keep overriding the currently visible quest marker");
}

void dinosaur_checklist_tracks_the_visible_animal(bool hd)
{
    class HuntTerrain final : public TerrainSource {
    public:
        std::optional<TerrainSample> sample(const ObjectRef&, const ObjectRef&) override { return {}; }
        TerrainHit trace(TerrainProbe, const TerrainSample&, WorldPoint, WorldPoint) override { return {}; }
    } terrain;
    Fixture ui(hd);
    const auto map = ui.setup_field();
    const auto story = ui.add_marker(map, 24, {6500, 1000, 0});
    const auto add_animal = [&](unsigned type, WorldPoint position, bool hidden = false) {
        const auto animal = ui.make("AT_MobAnimalBase");
        const auto mesh = ui.make("SkinnedMeshComponent");
        const auto species = ui.make("AnimalComponentBase");
        ui.node(animal).children = {{"Mesh", mesh}, {"NpcComponent", species}};
        ui.node(animal).integer["bHidden"] = hidden;
        ui.node(animal).vectors[WorldVector::ActorLocation] = position;
        ui.node(animal).drop_names = {"Dino Meat"};
        ui.node(mesh).children["SkeletalMesh"] = ui.make("SkeletalMesh");
        ui.node(mesh).integer = {{"bVisible", 1}, {"bHiddenInGame", 0}};
        ui.node(species).integer["AnimalType"] = type;
        ui.indexed["AT_MobAnimalBase"].push_back(animal);
        return animal;
    };
    add_animal(5, {1700, 1000, 0});
    add_animal(6, {2000, 1000, 0}, true);
    const auto dinosaur = add_animal(6, {4500, 1000, 0});
    const auto hunt_icon = ui.add_marker(map, 7, {4500, 1000, 0});
    ui.node(hunt_icon).children["TargetActor"] = dinosaur;
    std::array requirements{QuestItem{QuestKind::Main, "Dinosaur", 0, 1}};
    WorldNavigation nav(ui, &terrain);
    WorldNavigationObservation input{.gameplay = true, .requirements = requirements};
    ui.action_sightline = false;
    bool routed = false;
    for (unsigned i = 0; i < 8; ++i) {
        const auto response = nav.observe(ui, input);
        routed |= response.terrain.has_value();
        check(!notice(response, FieldNotice::OnTarget), "a blocked view cannot announce a dinosaur lined up");
        input.now += 100ms;
    }
    check(routed, "the visible dinosaur gets checked walking guidance when the sightline is blocked");
    ui.action_sightline = true;
    bool aligned = false;
    for (unsigned i = 0; i < 8; ++i) {
        aligned |= notice(nav.observe(ui, input), FieldNotice::OnTarget);
        input.now += 100ms;
    }
    const auto tracked = nav.tracking();
    check(tracked && tracked->identity == dinosaur.generation && tracked->resolved_label == "Dinosaur (0/1)" && aligned,
          "the dinosaur objective tracks and aligns on the shown dinosaur by species instead of its meat drop");
    requirements.front().have = 1;
    nav.observe(ui, input);
    const auto after = nav.tracking();
    check(after && after->identity == ui.node(story).children.at("TargetActor").generation,
          "the completed hunt counter returns tracking to the visible story marker");

    RadarPickerInput pick{.now = input.now, .pad = {.connected = true, .buttons = 0x0080, .pressed = 0x0080},
                         .can_block_pad = true};
    nav.picker(ui, pick);
    pick.now += 410ms;
    pick.pad.buttons = pick.pad.pressed = 0;
    auto row = nav.picker(ui, pick);
    check(row.notice == RadarNotice::Opened && row.focus && row.focus->category_key == "radar_cat_quests",
          "the controller picker offers the current main objective");
    pick.pad.buttons = pick.pad.pressed = 0x0200;
    nav.picker(ui, pick);
    pick.pad.buttons = pick.pad.pressed = 0x0002;
    row = nav.picker(ui, pick);
    check(row.focus && row.focus->identity == dinosaur.generation && row.focus->label_key == "animal_type_6" &&
          row.focus->resolved_label.empty() && row.focus->count == 2,
          "the living dinosaur's picker row speaks its species when its map icon is also present");

    nav.toggle_route();
    pick.pad.buttons = pick.pad.pressed = 0x0100;
    nav.picker(ui, pick);
    pick.pad.buttons = pick.pad.pressed = 0x1000;
    row = nav.picker(ui, pick);
    check(row.focus && row.focus->label_key == "nav_main", "the hunt starts by selecting the displayed quest marker");
    requirements.front().have = 0;
    ui.node(ui.node(map).children.at("PlayerIns")).vectors[WorldVector::ActorLocation] = {6500, 1000, 0};
    input.now = pick.now + 100ms;
    check(notice(nav.observe(ui, input), FieldNotice::AtMarker), "the marker arrival describes the hunt area");
    input.now += 100ms;
    nav.observe(ui, input);
    check(nav.tracking() && nav.tracking()->identity == dinosaur.generation,
          "reaching the hunt area hands the active objective back to the visible animal");
}

void a_deer_hunt_follows_the_nearest_deer_then_the_unsearched_areas(bool hd)
{
    Fixture ui(hd);
    const auto map = ui.setup_field();
    const auto area = [&](WorldPoint position) {
        return ui.node(ui.add_marker(map, 24, position)).children.at("TargetActor");
    };
    const auto first = area({1000, 1000, 0}), second = area({21000, 1000, 0}), third = area({-39000, 1000, 0});
    const auto add_deer = [&](WorldPoint position) {
        const auto deer = ui.make("AT_MobAnimalBase");
        const auto mesh = ui.make("SkinnedMeshComponent");
        const auto species = ui.make("AnimalComponentBase");
        ui.node(deer).children = {{"Mesh", mesh}, {"NpcComponent", species}};
        ui.node(deer).integer["bHidden"] = 0;
        ui.node(deer).vectors[WorldVector::ActorLocation] = position;
        ui.node(mesh).children["SkeletalMesh"] = ui.make("SkeletalMesh");
        ui.node(mesh).integer = {{"bVisible", 1}, {"bHiddenInGame", 0}};
        ui.node(species).integer["AnimalType"] = 2;
        ui.indexed["AT_MobAnimalBase"].push_back(deer);
        return deer;
    };
    const auto near = add_deer({4000, 1000, 0});
    const auto beside = add_deer({5000, 1000, 0});
    const auto far = add_deer({-20000, 1000, 0});
    std::array requirements{QuestItem{QuestKind::Main, "Deer", 0, 3}};
    WorldNavigation nav(ui);
    WorldNavigationObservation input{.gameplay = true, .requirements = requirements};
    const auto run = [&](unsigned polls) {
        for (unsigned i = 0; i < polls; ++i) {
            nav.observe(ui, input);
            input.now += 100ms;
        }
        return nav.tracking() ? nav.tracking()->identity : 0;
    };
    const auto move = [&](WorldPoint position) {
        ui.node(ui.node(map).children.at("PlayerIns")).vectors[WorldVector::ActorLocation] = position;
    };
    move({3000, 1000, 0});
    check(run(40) == near.generation && nav.tracking()->resolved_label == "Deer (0/3)",
          "a deer hunt goes for the nearest deer, not for the area marker");
    move({4600, 1000, 0});
    check(run(10) == near.generation, "a deer a little nearer does not steal the radar");
    ui.node(near).live = false;
    requirements.front().have = 1;
    check(run(40) == beside.generation, "after a catch the deer beside it is next, not one on the far side");
    ui.node(beside).live = false;
    requirements.front().have = 2;
    check(run(40) == far.generation, "the last deer in reach is next");
    ui.node(far).live = false;
    check(run(40) == first.generation, "with no deer left the nearest area is followed");
    move({1000, 1000, 0});
    run(5);
    check(run(5) == second.generation, "an empty area hands over to the nearest unsearched one");
    move({4000, 1000, 0});
    check(run(40) == second.generation, "leaving an empty area does not turn the player back to it");
    move({21000, 1000, 0});
    run(5);
    check(run(40) == third.generation, "every area is searched before any is repeated");
    move({-39000, 1000, 0});
    run(5);
    check(run(40) == first.generation, "once all are searched the round starts again");
}

void manual_sweep_waits_for_pickup_and_then_visits_the_next_owned_marker()
{
    Fixture ui;
    const auto map = ui.setup_field();
    const auto nearby = ui.add_marker(map, 8, {1060, 1000, 0});
    const auto next = ui.add_marker(map, 8, {4000, 1000, 0});
    ui.add_marker(map, 6, {1300, 1000, 0});
    const auto first_actor = ui.node(nearby).children.at("TargetActor");
    const auto next_actor = ui.node(next).children.at("TargetActor");
    for (const auto actor : {first_actor, next_actor}) ui.node(actor).integer["InteractState"] = 1;
    WorldNavigation nav(ui);
    WorldNavigationObservation world{.gameplay = true};
    nav.observe(ui, world);
    warm_picker(nav, ui, world);
    RadarPickerInput input{.now = world.now, .keyboard = RadarCommand::Toggle, .can_block_keyboard = true};
    nav.picker(ui, input);
    input.keyboard = RadarCommand::NextCategory;
    nav.picker(ui, input);
    input.keyboard = RadarCommand::Select;
    check(nav.picker(ui, input).notice == RadarNotice::Selected, "the first material can be hand-picked");
    world.now += 100ms;
    auto event = nav.observe(ui, world);
    check(event.field.cue && event.field.cue->sound == GuidanceSound::Arrival && !nav.tracking(),
          "manual arrival cues once and waits quietly for pickup or departure");
    world.muted = true;
    world.now += 100ms;
    nav.observe(ui, world);
    ui.node(nearby).raw[0x89] = 0;
    world.muted = false;
    world.now += 100ms;
    event = nav.observe(ui, world);
    check(!event.tracking_started && !event.sweep_done,
          "a pause and transient marker visibility do not advance the sweep");
    ui.node(first_actor).integer["InteractState"] = 11;
    for (unsigned i = 0; i < 8 && !event.tracking_started; ++i) {
        world.now += 100ms;
        event = nav.observe(ui, world);
    }
    check(event.tracking_started && event.tracking_started->identity == next_actor.generation,
          "confirmed pickup starts the nearest unvisited same-category target");
    const auto player = ui.node(map).children.at("PlayerIns");
    ui.node(player).vectors[WorldVector::ActorLocation] = {4000, 1000, 0};
    world.now += 100ms;
    event = nav.observe(ui, world);
    check(event.field.cue && event.field.cue->sound == GuidanceSound::Arrival, "the second object independently arrives");
    ui.node(player).vectors[WorldVector::ActorLocation] = {5300, 1000, 0};
    for (unsigned i = 0; i < 8 && !event.sweep_done; ++i) {
        world.now += 100ms;
        event = nav.observe(ui, world);
    }
    check(event.sweep_done && !event.tracking_started, "walking away from the final reached spot ends the sweep");
    world.now += 100ms;
    check(!nav.observe(ui, world).sweep_done, "sweep completion is spoken once");
}

void incomplete_marker_bank_does_not_complete_a_sweep()
{
    Fixture ui;
    const auto map = ui.setup_field();
    const auto first = ui.add_marker(map, 8, {1060, 1000, 0});
    const auto first_actor = ui.node(first).children.at("TargetActor");
    ui.node(first_actor).integer["InteractState"] = 1;
    for (unsigned i = 0; i < 24; ++i) ui.add_marker(map, 1, {10000.0 + i, 1000, 0});
    WorldNavigation nav(ui);
    WorldNavigationObservation world{.gameplay = true};
    nav.observe(ui, world);
    warm_picker(nav, ui, world);
    RadarPickerInput input{.now = world.now, .keyboard = RadarCommand::Toggle, .can_block_keyboard = true};
    check(nav.picker(ui, input).notice == RadarNotice::Opened, "a complete marker bank opens the picker");
    input.keyboard = RadarCommand::Select;
    check(nav.picker(ui, input).notice == RadarNotice::Selected, "the visible mining marker is selectable");
    world.now += 100ms;
    const auto arrival = nav.observe(ui, world);
    check(arrival.field.cue && arrival.field.cue->sound == GuidanceSound::Arrival, "the first mining point is reached");
    ui.node(first_actor).integer["InteractState"] = 11;
    ui.unreadable_icon_offset = 24;
    for (unsigned i = 0; i < 8; ++i) {
        world.now += 100ms;
        check(!nav.observe(ui, world).sweep_done, "a missing later marker page does not prove an empty group");
    }
    ui.unreadable_icon_offset.reset();
    world.now += 1300ms;
    check(!nav.observe(ui, world).sweep_done, "the first page alone still does not complete the sweep");
    world.now += 100ms;
    check(nav.observe(ui, world).sweep_done, "a subsequent complete marker read can confirm the sweep is finished");
}

void a_mid_approach_gap_does_not_advance_the_sweep()
{
    Fixture ui;
    const auto map = ui.setup_field();
    const auto first = ui.node(ui.add_marker(map, 8, {5000, 1000, 0})).children.at("TargetActor");
    const auto later = ui.node(ui.add_marker(map, 8, {8000, 1000, 0})).children.at("TargetActor");
    WorldNavigation nav(ui);
    WorldNavigationObservation world{.gameplay = true};
    nav.observe(ui, world);
    warm_picker(nav, ui, world);
    RadarPickerInput input{.now = world.now, .keyboard = RadarCommand::Toggle, .can_block_keyboard = true};
    nav.picker(ui, input);
    input.keyboard = RadarCommand::Select;
    check(nav.picker(ui, input).notice == RadarNotice::Selected, "an approaching mining target can be picked");
    world.now += 100ms;
    nav.observe(ui, world);
    check(nav.tracking() && nav.tracking()->identity == first.generation, "the first actor is tracked before the pause");
    world.muted = true;
    world.now += 100ms;
    nav.observe(ui, world);
    ui.node(first).live = false;
    world.muted = false;
    for (unsigned i = 0; i < 5; ++i) {
        world.now += 100ms;
        const auto event = nav.observe(ui, world);
        check(!event.tracking_started && !event.sweep_done,
              "a missing actor across an unobserved menu gap does not schedule the next item");
    }
    ui.node(first).live = true;
    world.now += 100ms;
    const auto resumed = nav.observe(ui, world);
    check(resumed.tracking_started && resumed.tracking_started->identity == first.generation,
          "the approach reacquires its original actor when it is observed again");
    ui.node(first).live = false;
    WorldNavigationResponse handoff;
    for (unsigned i = 0; i < 8 && !handoff.tracking_started; ++i) {
        world.now += 100ms;
        handoff = nav.observe(ui, world);
    }
    check(handoff.tracking_started && handoff.tracking_started->identity == later.generation,
          "an actor that actually retires during observation advances the sweep");
}

void cold_picker_can_wait_four_seconds_for_a_live_catalog()
{
    Fixture ui;
    const auto map = ui.setup_field();
    ui.node(map).arrays.clear();
    WorldNavigation nav(ui);
    WorldNavigationObservation world{.gameplay = true};
    nav.observe(ui, world);
    RadarPickerInput input{.keyboard = RadarCommand::Toggle, .can_block_keyboard = true};
    check(nav.picker(ui, input).notice == RadarNotice::Waiting, "the first open asks for the cold catalog");
    input.keyboard = RadarCommand::None;
    input.now += 3999ms;
    auto result = nav.picker(ui, input);
    check(result.notice == RadarNotice::None && result.lease_keyboard && !nav.picker_open(),
          "the deferred request remains pending almost four seconds");
    input.now += 1ms;
    result = nav.picker(ui, input);
    check(result.notice == RadarNotice::LoadingTimeout && !result.lease_keyboard && !nav.picker_open(),
          "the cold deadline reports unavailable data and releases the keyboard");

    ui.node(map).arrays["MapNaviIconList"] = {};
    const auto icon = ui.add_marker(map, 24, {4000, 1000, 0});
    WorldNavigation partial(ui);
    partial.observe(ui, world);
    input = {.keyboard = RadarCommand::Toggle, .can_block_keyboard = true};
    check(partial.picker(ui, input).notice == RadarNotice::Waiting,
          "an initial live minimap row can wait for actor banks");
    input.keyboard = RadarCommand::None;
    input.now += 4000ms;
    result = partial.picker(ui, input);
    check(result.notice == RadarNotice::Opened && result.focus &&
          result.focus->identity == ui.node(icon).children.at("TargetActor").generation,
          "at the cap the picker presents a positively revalidated row from the existing catalog");
}

void owned_field_points_are_trackable_without_becoming_combat_actors()
{
    Fixture ui;
    const auto map = ui.setup_field();
    const auto add_field_point = [&](unsigned type, WorldPoint position, bool active = true) {
        const auto actor = ui.make("Actor");
        const auto part = ui.make("FieldPointComponent");
        ui.node(part).owner = actor;
        ui.node(part).integer = {
            {"FieldPointIconType", type}, {"bVisible", 1}, {"bHiddenInGame", 0}, {"bIsActive", active}};
        ui.node(actor).integer["bHidden"] = 0;
        ui.node(actor).vectors = {{WorldVector::ActorLocation, position}, {WorldVector::ActorRotation, {0, 180, 0}}};
        ui.indexed["FieldPointComponent"].push_back(part);
        return actor;
    };
    const auto hunt = add_field_point(3, {3500, 1000, 0});
    const auto fishing = add_field_point(1, {4000, 1000, 0});
    add_field_point(1, {1500, 1000, 0}, false);
    // 590 m away: past the 300 m range of a live animal, still a place the player can head for.
    add_field_point(3, {60000, 1000, 0});
    ui.lock_target = hunt;
    WorldNavigation nav(ui);
    WorldNavigationObservation world{.gameplay = true};
    nav.observe(ui, world);
    warm_picker(nav, ui, world);
    RadarPickerInput input{.now = world.now, .keyboard = RadarCommand::Toggle, .can_block_keyboard = true};
    auto item = nav.picker(ui, input);
    check(item.focus && item.focus->identity == hunt.generation && item.focus->category_key == "radar_cat_hunt" &&
          item.focus->count == 2,
          "shown hunting grounds appear under Hunt without a minimap icon, far ones included");
    input.keyboard = RadarCommand::NextCategory;
    item = nav.picker(ui, input);
    check(item.focus && item.focus->identity == fishing.generation && item.focus->category_key == "radar_cat_fishing" &&
          item.focus->count == 1, "an owned active fishing pillar gets the Fishing category and an inactive one is excluded");
    input.keyboard = RadarCommand::PreviousCategory;
    nav.picker(ui, input);
    input.keyboard = RadarCommand::Select;
    check(nav.picker(ui, input).notice == RadarNotice::Selected,
          "the live field pillar is independently selectable");
    world.now += 300ms;
    const auto event = nav.observe(ui, world);
    check(event.field.cue && event.field.cue->sound == GuidanceSound::Beacon && !notice(event, FieldNotice::OnTarget) &&
          event.stealth_key.empty() && !event.aiming_at,
          "a hunt locator gives directional guidance without claiming a living reticle, facing, or aim lock");
    ui.node(ui.node(map).children.at("PlayerIns")).vectors[WorldVector::ActorLocation] = {3300, 1000, 0};
    world.now += 300ms;
    check(notice(nav.observe(ui, world), FieldNotice::ArrivedArea),
          "reaching a hunting ground announces the area instead of stalking it forever");
}

void combat_cues_require_an_actor_and_keep_their_own_cadence()
{
    Fixture ui;
    const auto map = ui.setup_field();
    const auto icon = ui.add_marker(map, 49, {4000, 1000, 0});
    const auto enemy = ui.node(icon).children.at("TargetActor");
    ui.add_enemy(enemy, {4000, 1000, 0});
    const auto hidden = ui.make("AT_Character");
    ui.add_enemy(hidden, {2000, 1000, 0}, true);
    ui.lock_target = hidden;
    WorldNavigation nav(ui);
    WorldNavigationObservation world{.gameplay = true};
    nav.observe(ui, world);
    warm_picker(nav, ui, world);
    RadarPickerInput input{.now = world.now, .keyboard = RadarCommand::Toggle, .can_block_keyboard = true};
    auto menu = nav.picker(ui, input);
    check(menu.focus && menu.focus->count == 1 && menu.focus->identity == enemy.generation,
          "the same world actor and minimap icon produce one picker row, excluding the dormant actor");
    input.keyboard = RadarCommand::Select;
    check(nav.picker(ui, input).notice == RadarNotice::Selected, "the rendered combat actor can be chosen");
    world.now += 100ms;
    auto event = nav.observe(ui, world);
    check(notice(event, FieldNotice::OnTarget) && event.stealth_key == "nav_stealth_front" && !event.aiming_at,
          "centered visible body and facing emit cues while the hidden lock target stays quiet");
    ui.lock_target = enemy;
    ui.node(enemy).vectors[WorldVector::ActorRotation] = {};
    world.now += 300ms;
    event = nav.observe(ui, world);
    check(event.aiming_at && event.aiming_at->identity == enemy.generation &&
          event.aiming_at->label_key == "cat_enemy_quest" && !notice(event, FieldNotice::OnTarget) &&
          event.stealth_key.empty(), "a proved lock speaks once and the other cues keep their edge and cadence");
    world.now += 1500ms;
    event = nav.observe(ui, world);
    check(!event.aiming_at && event.enemy_near && event.enemy_near->identity == enemy.generation,
          "the passive alert excludes the closer hidden actor and reports the actual hostile body");
    world.now += 1000ms;
    event = nav.observe(ui, world);
    check(event.stealth_key == "nav_stealth_back" && !event.enemy_near,
          "approach facing repeats on a changed zone after its interval");
    ui.node(enemy).integer["bHidden"] = 1;
    const auto camera = ui.node(map).children.at("CameraMng");
    ui.node(camera).vectors[WorldVector::CameraRotation] = {0, 90, 0};
    world.now += 100ms;
    nav.observe(ui, world);
    ui.node(camera).vectors[WorldVector::CameraRotation] = {};
    world.now += 100ms;
    event = nav.observe(ui, world);
    check(!notice(event, FieldNotice::OnTarget) && event.stealth_key.empty(),
          "a surviving icon cannot manufacture a reticle or facing from a parked body");
    world.muted = true;
    world.now += 500ms;
    const auto reads = ui.lock_reads;
    event = nav.observe(ui, world);
    check(!event.field_open && !event.aiming_at && !event.enemy_near && ui.lock_reads == reads,
          "world gating suspends the lock and proximity readers");
}

void race_obstacles_require_repeated_wall_hits_in_the_directional_fan()
{
    Fixture ui;
    ui.setup_field();
    const auto manager = ui.make("AT_UIMiniGameManager");
    const auto hud = ui.make("AT_UIMiniGameRace");
    const auto controller = ui.make("PlayerController");
    const auto pawn = ui.make("Actor");
    ui.node(ui.root(UiRoot::Hud)).children = {{"UIMiniGameManager", manager}, {"PlayerOwner", controller}};
    ui.node(manager).children["UIMiniGameRace"] = hud;
    ui.node(controller).children["Pawn"] = pawn;
    ui.node(pawn).vectors = {{WorldVector::ActorLocation, {1000, 1000, 0}}, {WorldVector::ActorRotation, {}}};
    ui.node(hud).vectors = {{WorldVector::RaceCheckpoint, {1000, 16000, 0}}, {WorldVector::RacePlayer, {1000, 1000, 0}}};
    ui.probe_walls = true;
    WorldNavigation nav(ui);
    WorldNavigationObservation input{.gameplay = true};
    const auto first = nav.observe(ui, input);
    check(first.race.cue && first.race.cue->sound == GuidanceSound::Beacon && ui.ray_calls == 3,
          "the active racer reads one three-ray fan but the checkpoint cue plays first");
    input.now += 100ms;
    nav.observe(ui, input);
    input.now += 100ms;
    const auto third = nav.observe(ui, input);
    check(third.race.cue && third.race.cue->sound == GuidanceSound::Enemy && third.race.cue->pan < -0.4f,
          "a confirmed left wall is cued between pings while flat-ground hits are ignored");
    input.transition = true;
    const auto rays = ui.ray_calls;
    nav.observe(ui, input);
    check(ui.ray_calls == rays, "race visibility probes stay silent during world transitions");
}

}

int main()
{
    try {
        picker_admits_only_live_visible_owned_markers(false);
        picker_admits_only_live_visible_owned_markers(true);
        area_map_dragon_balls_remain_trackable_outside_the_minimap_circle(false);
        area_map_dragon_balls_remain_trackable_outside_the_minimap_circle(true);
        a_picked_side_quest_follows_its_next_phase();
        checked_navigation_is_default_and_holds_unverified_cues();
    quest_npc_requires_its_own_visible_action();
        fishing_markers_use_the_linked_start_point();
        race_read_comes_from_the_rendered_hud_owner();
        side_guidance_follows_the_owned_marked_objective(false);
        a_blinking_side_mark_does_not_bounce_the_radar(false);
        side_guidance_follows_the_owned_marked_objective(true);
        a_blinking_side_mark_does_not_bounce_the_radar(true);
        companion_cycle_only_admits_visible_allies();
        active_trigger_uses_its_owned_collision_bounds();
        race_collects_only_visible_course_objects();
        visible_checklist_item_can_override_generic_quest_markers();
        dinosaur_checklist_tracks_the_visible_animal(false);
        dinosaur_checklist_tracks_the_visible_animal(true);
        a_deer_hunt_follows_the_nearest_deer_then_the_unsearched_areas(false);
        a_deer_hunt_follows_the_nearest_deer_then_the_unsearched_areas(true);
        manual_sweep_waits_for_pickup_and_then_visits_the_next_owned_marker();
        incomplete_marker_bank_does_not_complete_a_sweep();
        a_mid_approach_gap_does_not_advance_the_sweep();
        cold_picker_can_wait_four_seconds_for_a_live_catalog();
        owned_field_points_are_trackable_without_becoming_combat_actors();
        combat_cues_require_an_actor_and_keep_their_own_cadence();
        race_obstacles_require_repeated_wall_hits_in_the_directional_fan();
        std::cout << "Owned world navigation fixtures passed for Original and HD.\n";
        return 0;
    } catch (const std::exception& failure) {
        std::cerr << failure.what() << '\n';
        return 1;
    }
}
