#include "../world_poi_observation.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iostream>

namespace {
using namespace kakarot;
using namespace kakarot::native;
using namespace std::chrono_literals;

void require(bool condition, const char* message)
{
    if (condition) return;
    std::cerr << message << '\n';
    std::exit(1);
}

constexpr WorldPoint player{0, 0, 0};

struct Node {
    ObjectRef object;
    ObjectRef world;
    ObjectRef owner;
    std::string type;
    std::vector<std::string> lineage;
    std::unordered_map<std::string, std::int64_t> integer;
    std::unordered_map<std::string, ObjectRef> child;
    std::unordered_map<std::string, std::string> text;
    std::optional<WorldPoint> point;
    std::optional<std::int32_t> level;
    bool valid{true};
};

class Fixture final : public Ui, public WorldNavigationSource {
public:
    std::unordered_map<std::uintptr_t, Node> nodes;
    ObjectRef active_world;
    std::unordered_map<std::string, std::vector<ObjectRef>> classes;
    unsigned indexed{}, locations{};
    bool is_hd{};

    Fixture() { active_world = add("World"); }

    ObjectRef add(std::string type, std::string base = {})
    {
        const auto i = static_cast<unsigned>(nodes.size()) + 1;
        const ObjectRef object{i, i * 0x1000ull, i, 1, i};
        auto& node = nodes[object.address];
        node.object = object;
        node.world = active_world;
        node.type = std::move(type);
        if (!base.empty()) {
            node.lineage.push_back("/Script/AT." + base);
            classes[base].push_back(object);
        }
        return object;
    }

    Node& node(const ObjectRef& object) { return nodes.at(object.address); }

    ObjectRef actor(std::string type, std::string base, WorldPoint point = {100, 0, 0})
    {
        const auto object = add(std::move(type), std::move(base));
        auto& value = node(object);
        value.lineage.push_back("/Script/Engine.Actor");
        value.integer["bHidden"] = 0;
        value.point = point;
        return object;
    }

    ObjectRef mesh(ObjectRef object, std::string member = "Mesh")
    {
        const auto mesh = add("SkeletalMeshComponent");
        const auto asset = add("SkeletalMesh");
        auto& value = node(mesh);
        value.lineage.push_back("/Script/Engine.SkinnedMeshComponent");
        value.integer["bVisible"] = 1;
        value.integer["bHiddenInGame"] = 0;
        value.child["SkeletalMesh"] = asset;
        node(object).child[std::move(member)] = mesh;
        return mesh;
    }

    ObjectRef talk(ObjectRef owner, std::string speaker)
    {
        const auto talk = add("NpcTalkComponent", "NpcTalkComponent");
        node(talk).child["OwnerNpc"] = owner;
        node(talk).text["m_talkParamId"] = "Sub_Npc086_01_Npc086_03";
        node(talk).text["m_SpeakerId"] = std::move(speaker);
        node(owner).child["NPCTALK"] = talk;
        return talk;
    }

    ObjectRef volume(ObjectRef actor, std::string member)
    {
        const auto shape = add("BoxComponent");
        node(shape).lineage.push_back("/Script/Engine.ShapeComponent");
        node(shape).integer["bGenerateOverlapEvents"] = 1;
        node(actor).integer["bActorEnableCollision"] = 1;
        node(actor).child[std::move(member)] = shape;
        return shape;
    }

    ObjectRef field_point(ObjectRef owner, int type)
    {
        const auto part = add("FieldPointComponent", "FieldPointComponent");
        auto& value = node(part);
        value.owner = owner;
        value.integer["bVisible"] = 1;
        value.integer["bHiddenInGame"] = 0;
        value.integer["bIsActive"] = 1;
        value.integer["FieldPointIconType"] = type;
        return part;
    }

    bool hd() const override { return is_hd; }
    bool live(const ObjectRef& object) const override
    {
        const auto found = nodes.find(object.address);
        return found != nodes.end() && found->second.valid && found->second.object == object;
    }
    ObjectRef capture(std::uintptr_t address) override
    {
        const auto found = nodes.find(address);
        return found == nodes.end() ? ObjectRef{} : found->second.object;
    }
    ObjectRef find(std::string_view) override { return {}; }
    std::vector<ObjectRef> instances(std::string_view name) override
    {
        ++indexed;
        return classes[std::string(name)];
    }
    ObjectRef child(const ObjectRef& owner, std::string_view member) override
    {
        if (!live(owner)) return {};
        const auto found = node(owner).child.find(std::string(member));
        return found == node(owner).child.end() ? ObjectRef{} : found->second;
    }
    std::vector<ObjectRef> children(const ObjectRef&, std::string_view) override { return {}; }
    std::optional<std::int64_t> integer(const ObjectRef& owner, std::string_view member) override
    {
        if (!live(owner)) return {};
        const auto found = node(owner).integer.find(std::string(member));
        if (found == node(owner).integer.end()) return {};
        return found->second;
    }
    std::string property_text(const ObjectRef& owner, std::string_view member) override
    {
        if (!live(owner)) return {};
        const auto found = node(owner).text.find(std::string(member));
        return found == node(owner).text.end() ? std::string{} : found->second;
    }
    std::string name(const ObjectRef& object) override { return kind(object); }
    std::string kind(const ObjectRef& object) override { return live(object) ? node(object).type : std::string{}; }
    std::string path(const ObjectRef&) override { return {}; }
    std::string text(const ObjectRef&) override { return {}; }
    std::optional<std::uint8_t> visibility(const ObjectRef&) override { return {}; }
    bool on_screen(const ObjectRef&) override { return false; }
    bool rendered(const ObjectRef&) override { return false; }
    bool read_bytes(const ObjectRef& owner, std::uint32_t offset, std::span<std::byte> bytes) const override
    {
        if (!live(owner) || offset != 0x390 || bytes.size() != sizeof(std::int32_t)) return false;
        const auto level = nodes.at(owner.address).level;
        if (!level) return false;
        std::memcpy(bytes.data(), &*level, bytes.size());
        return true;
    }

    ObjectRef world() const override { return active_world; }
    bool in_world(const ObjectRef& object) override { return live(object) && node(object).world == active_world; }
    bool is_a(const ObjectRef& object, std::string_view type) override
    {
        return live(object) && std::ranges::find(node(object).lineage, type) != node(object).lineage.end();
    }
    ObjectRef component_owner(const ObjectRef& object) override
    {
        if (!in_world(object)) return {};
        const auto owner = node(object).owner;
        return in_world(owner) && is_a(owner, "/Script/Engine.Actor") ? owner : ObjectRef{};
    }
    std::optional<WorldPoint> vector(const ObjectRef& object, WorldVector type) override
    {
        ++locations;
        return type == WorldVector::ActorLocation && live(object) ? node(object).point : std::nullopt;
    }
    std::vector<std::string> drop_names(Ui&, const ObjectRef& object, bool prey) override
    {
        const auto label = property_text(object, prey ? "hunt drop" : "item");
        return label.empty() ? std::vector<std::string>{} : std::vector{label};
    }
    std::optional<std::size_t> references(const ObjectRef&, std::string_view, std::size_t,
                                         std::span<ObjectRef>) override { return {}; }
};

const WorldPoi* find(std::span<const WorldPoi> items, ObjectRef actor)
{
    for (const auto& item : items) {
        if (item.actor == actor) return &item;
    }
    return nullptr;
}

std::span<const WorldPoi> scan(Fixture& f, WorldPoiObservation& reader, GuidanceTime now = {})
{
    std::span<const WorldPoi> result;
    for (unsigned i = 0; i < 120; ++i) {
        const auto reads = f.locations;
        const auto indexes = f.indexed;
        result = reader.update(f, f, f.world(), player, now + 20ms * i);
        require(f.locations - reads <= 24 && f.indexed - indexes <= 3,
                "one poll must bound indexed class queries and new position reads");
        if (reader.ready()) return result;
    }
    require(false, "the bounded sweep must finish");
    return {};
}

void genuinely_present_named_characters()
{
    Fixture f;
    const auto child = f.actor("QuestCharacterBase_C", "QuestCharacter");
    const auto child_mesh = f.mesh(child);
    f.node(child).integer["CurrentHiddenType"] = 0;
    f.talk(child, "Npc_ex675");

    const auto hidden = f.actor("QuestCharacterBase_C", "QuestCharacter");
    f.mesh(hidden);
    f.talk(hidden, "Npc_ex675");
    f.node(hidden).integer["CurrentHiddenType"] = 1;
    const auto item = f.actor("QuestCharacterBase_C", "QuestCharacter");
    f.mesh(item);
    f.node(item).integer["CurrentHiddenType"] = 0;
    f.node(item).text["speakerID"] = "Npc_ex675";
    const auto foreign = f.actor("QuestCharacterBase_C", "QuestCharacter", {100, 20, 0});
    f.mesh(foreign);
    f.talk(foreign, "Npc_ex675");
    f.node(foreign).integer["CurrentHiddenType"] = 0;
    f.node(foreign).world = f.add("OtherWorld");

    unsigned resolves = 0;
    WorldPoiObservation reader([&](std::string_view id) -> std::optional<std::string> {
        ++resolves;
        return id == "Npc_ex675" ? std::optional<std::string>{"Namekian Child"} : std::nullopt;
    });
    const auto current = scan(f, reader);
    const auto listed = [&](const ObjectRef& actor) {
        return std::ranges::find_if(current, [&](const WorldPoi& poi) {
            return poi.actor == actor && poi.kind == WorldPoiKind::Npc && poi.label == "Namekian Child" && poi.living;
        }) != current.end();
    };
    // A named story character with no talk component is listed too: Bulma in Capsule Corp starts
    // her conversation through the quest event (HD 2026-12-08).
    require(current.size() == 2 && listed(child) && listed(item) && resolves <= 2,
            "only visible, present NPCs in this world are listed, by their localized speaker name");
    const auto rev = reader.revision();
    f.node(child_mesh).integer["bHiddenInGame"] = 1;
    require(!reader.revalidate(f, f, f.world(), child, WorldPoiKind::Npc, player),
            "the previous NPC cannot be selected after its mesh is hidden");
    const auto after = reader.update(f, f, f.world(), player, 150ms + GuidanceTime{});
    require(after.size() == 1 && after[0].actor == item && reader.revision() > rev,
            "a dropped positive visibility check removes the published row immediately");
}

void visible_pickups_and_enabled_exits()
{
    Fixture f;
    const auto door = f.actor("BP_Door_C", "ATDoorVolume", {5'000, 0, 0});
    f.node(door).integer["bHidden"] = 1;
    f.node(door).text["DoorName"] = "Goku_House_Door";
    f.node(door).text["AreaMessageId"] = "Area_GokuHouse_Name";
    const auto collision = f.volume(door, "CollisionComponent");
    const auto far_door = f.actor("BP_Door_C", "ATDoorVolume", {40'000, 0, 0});
    f.node(far_door).text["DoorName"] = "Kame_House_Door";
    f.node(far_door).text["AreaMessageId"] = "Area_GokuHouse_Name";
    f.volume(far_door, "CollisionComponent");
    const auto portal = f.actor("BP_AreaPortal_C", "Portal");
    f.node(portal).text["AreaName"] = "Area02";
    f.node(portal).integer["bOpened"] = 0;
    f.volume(portal, "InteractSphereComponent");
    const auto item = f.actor("FieldFruit_BP_C", "AccessPointItemBase");
    f.node(item).integer["InteractState"] = 0;
    f.node(item).text["item"] = "Apple";
    const auto taken = f.actor("DMedalTreasure_BP_C", "AccessPointItemBase");
    f.node(taken).lineage.push_back("/Script/AT.TreasureAccessPoint");
    f.node(taken).integer["InteractState"] = 0;
    f.node(taken).integer["TreasureState"] = 11;
    const auto medal = f.actor("DMedalTreasure_BP_C", "AccessPointItemBase", {40'000, 0, 0});
    f.node(medal).lineage.push_back("/Script/AT.TreasureAccessPoint");
    f.node(medal).integer["InteractState"] = 0;
    f.node(medal).integer["TreasureState"] = 12;
    const auto ore = f.actor("MineralMiningPointRare_BP_C", "AccessPointItemBase");
    f.node(ore).integer["InteractState"] = 0;
    f.node(ore).text["item"] = "Refined Iron";
    const auto mined = f.actor("MineralMiningPointNormal_BP_C", "AccessPointItemBase");
    f.node(mined).integer["InteractState"] = 0;
    const auto mined_mesh = f.add("StaticMeshComponent");
    f.node(mined_mesh).integer["bVisible"] = 0;
    f.node(mined).child["MiningPointStaticMeshComp"] = mined_mesh;
    const auto distant = f.actor("MineralMiningPointNormal_BP_C", "AccessPointItemBase", {60'000, 0, 0});
    f.node(distant).integer["InteractState"] = 0;
    const auto distant_mesh = f.add("StaticMeshComponent");
    f.node(distant_mesh).integer["bVisible"] = 0;
    f.node(distant).child["MiningPointStaticMeshComp"] = distant_mesh;
    const auto stale = f.actor("Pool_Fruit_C", "AccessPointItemBase");
    f.node(stale).integer["InteractState"] = 2;

    WorldPoiObservation reader([](std::string_view id) -> std::optional<std::string> {
        return id == "Area_GokuHouse_Name" ? std::optional<std::string>{"Goku's House"} : std::nullopt;
    });
    const auto rows = scan(f, reader);
    const auto* exit = find(rows, door);
    const auto* named = find(rows, item);
    const auto* special = find(rows, medal);
    const auto* mineral = find(rows, ore);
    require(!find(rows, mined) && find(rows, distant),
            "a broken deposit leaves the radar; one hidden by distance stays");
    require(exit && exit->kind == WorldPoiKind::Exit && exit->label == "Goku's House" &&
            !find(rows, far_door) && find(rows, portal) && find(rows, portal)->kind == WorldPoiKind::Site,
            "a near enabled door is an exit, a far one is not, and a configured portal is a travel site");
    require(named && named->kind == WorldPoiKind::Pickup && named->stateful && named->label == "Apple" &&
            special && special->kind == WorldPoiKind::Medal && mineral &&
            mineral->kind == WorldPoiKind::Mining && mineral->label_key == "cat_ore_rare" &&
            mineral->drop_names == std::vector<std::string>{"Refined Iron"},
            "available item, rare ore, and uncollected medal keep their categories and native names");
    require(!find(rows, taken) && !find(rows, stale),
            "taken treasure and pickups in the middle of handling do not produce rows");
    f.node(collision).integer["bGenerateOverlapEvents"] = 0;
    f.node(item).integer["InteractState"] = 11;
    const auto after = reader.update(f, f, f.world(), player, 300ms + GuidanceTime{});
    require(!find(after, door) && !find(after, item),
            "disabled exits and just-collected items drop out before the next indexed sweep");
}

void wildlife_and_hostiles_need_distinct_positive_ownership()
{
    Fixture f;
    const auto enemy = f.actor("AT_Character_cpl064c01_BP_C", "AT_Character");
    f.mesh(enemy);
    const auto hostile = f.add("ATEnemyAttributeComponent", "ATEnemyAttributeComponent");
    const auto status = f.add("ATEnemyStatus", "ATEnemyStatus");
    f.node(hostile).child["StatusInstance"] = status;
    f.node(status).level = 12;
    f.node(enemy).child["AttributeComponent"] = hostile;
    const auto ally = f.actor("SummerKrillin", "AT_Character");
    f.mesh(ally);
    const auto friendly = f.add("ATSupportPlayerAttributeComponent", "ATPlayerAttributeComponent");
    f.node(ally).child["AttributeComponent"] = friendly;
    const auto unknown = f.actor("UnknownPawn", "AT_Character");
    f.mesh(unknown);
    const auto villain = f.actor("VillainousEnemy", "AT_Character");
    f.mesh(villain);
    f.node(villain).child["AttributeComponent"] = f.add("ATAtrociousAttributeComponent", "ATAtrociousAttributeComponent");
    const auto prey = f.actor("A009b_BP_C", "AT_MobAnimalBase");
    f.mesh(prey);
    const auto species = f.add("AnimalComponentBase", "AnimalComponentBase");
    f.node(prey).child["NpcComponent"] = species;
    f.node(species).integer["AnimalType"] = 9;
    f.node(species).integer["RareFlag"] = 1;
    const auto drone = f.actor("AndroidAssaultDroneCommander_BP_C", "AndroidAssaultDroneBase");
    f.node(drone).lineage.push_back("/Script/AT.AndroidAssaultDroneCommander");
    const auto drone_mesh = f.mesh(drone, "SkeletalMeshComponent");

    WorldPoiObservation reader([](std::string_view id) -> std::optional<std::string> {
        return id == "Cpl064A" ? std::optional<std::string>{"Frieza Force Officer"} : std::nullopt;
    });
    const auto rows = scan(f, reader);
    const auto* combat = find(rows, enemy);
    const auto* animal = find(rows, prey);
    require(combat && combat->kind == WorldPoiKind::Enemy && combat->label == "Frieza Force Officer" &&
            combat->level == 12u && combat->living && !find(rows, unknown) && !find(rows, ally),
            "an exact live hostile attribute component supplies enemy identity and Original status level");
    require(animal && animal->kind == WorldPoiKind::Hunt && animal->label_key == "animal_type_9" &&
            animal->rare && animal->living && find(rows, villain) && find(rows, villain)->kind == WorldPoiKind::Villainous &&
            find(rows, drone) && find(rows, drone)->label_key == "cat_drone_commander",
            "wildlife, villainous enemies, and visible drones remain distinct radar categories");
    f.is_hd = true;
    require(!reader.revalidate(f, f, f.world(), enemy, WorldPoiKind::Enemy, player)->level,
            "HD never reads the Original status offset");
    f.node(drone_mesh).integer["bVisible"] = 0;
    f.node(enemy).object.generation++;
    require(!reader.revalidate(f, f, f.world(), drone, WorldPoiKind::Drone, player) &&
            !reader.revalidate(f, f, f.world(), enemy, WorldPoiKind::Enemy, player),
            "hidden meshes and recycled actors cannot remain active aim or tracking candidates");
}

void story_fight_robots_are_not_characters()
{
    Fixture f;
    f.is_hd = true;
    const auto add = [&](const char* name) {
        const auto who = f.actor(name, "QuestCharacter");
        f.mesh(who);
        f.node(who).integer["CurrentHiddenType"] = 0;
        f.talk(who, {});
        return who;
    };
    const auto robot = add("Enemy4");
    const auto stranger = add("Stranger");
    WorldPoiObservation reader;
    const auto rows = scan(f, reader);
    require(!find(rows, robot) && find(rows, stranger),
            "a robot parked for a story fight is not listed, an unnamed character still is");
}

void active_fields_and_wind_entrances()
{
    Fixture f;
    const auto fish = f.actor("FishingStartPoint", "FishingStartPoint", {290, 12, 0});
    const auto fish_icon = f.field_point(fish, 1);
    const auto dino = f.actor("DinoArea", "DinoArea");
    const auto dino_icon = f.field_point(dino, 3);
    const auto jump = f.actor("FloatingIslandJump", "Jump");
    f.field_point(jump, 9);
    const auto inactive = f.actor("InactivePillar", "LevelMarker");
    const auto inactive_icon = f.field_point(inactive, 1);
    f.node(inactive_icon).integer["bIsActive"] = 0;
    const auto outside = f.actor("HiddenFishingStart", "FishingStartPoint");
    f.node(outside).integer["bHidden"] = 1;
    f.field_point(outside, 1);
    const auto race = f.actor("RacePillar", "LevelMarker");
    f.field_point(race, 5);

    const auto wind = f.actor("ATWindRoad", "ATWindRoad");
    const auto entrance = f.field_point(wind, 2);
    f.node(wind).child["StartPointIconComp"] = entrance;
    f.node(wind).integer["bAppeared"] = 1;
    f.volume(wind, "StartTrigger");
    const auto preloaded = f.actor("ATWindRoad", "ATWindRoad");
    f.node(preloaded).child["StartPointIconComp"] = f.field_point(preloaded, 2);
    f.node(preloaded).integer["bAppeared"] = 0;
    f.volume(preloaded, "StartTrigger");

    WorldPoiObservation reader;
    const auto rows = scan(f, reader);
    const auto* fishing = find(rows, fish);
    const auto* hunt = find(rows, dino);
    require(fishing && fishing->kind == WorldPoiKind::Fishing && fishing->position.x == 290 &&
            !fishing->living && hunt && hunt->kind == WorldPoiKind::Hunt && !hunt->living &&
            find(rows, jump) && find(rows, jump)->kind == WorldPoiKind::Site,
            "only proved field icons lead to their live actor and correct radar category");
    require(!find(rows, inactive) && !find(rows, outside) && !find(rows, race) && !find(rows, preloaded),
            "inactive, hidden and unrelated field point kinds remain unavailable");
    require(find(rows, wind) && find(rows, wind)->label_key == "cat_windroad" &&
            std::ranges::count_if(rows, [&](const WorldPoi& row) { return row.actor == wind; }) == 1,
            "the appeared and enabled wind entrance deduplicates its matching indexed pillar");

    f.node(fish_icon).owner = jump;
    f.node(dino_icon).integer["bVisible"] = 0;
    f.node(wind).integer["bAppeared"] = 0;
    require(!reader.revalidate(f, f, f.world(), fish, WorldPoiKind::Fishing, player) &&
            !reader.revalidate(f, f, f.world(), dino, WorldPoiKind::Hunt, player) &&
            !reader.revalidate(f, f, f.world(), wind, WorldPoiKind::Site, player),
            "replaced owners, hidden pillars, and no-longer-appeared wind entrances cannot be reused");
}

void authored_full_course_teachers()
{
    Fixture f;
    const auto named = f.actor("QuestCharacterBase_C", "QuestCharacter");
    f.mesh(named);
    const auto named_talk = f.talk(named, "NamedCook");
    f.node(named).integer["CurrentHiddenType"] = 0;
    f.node(named_talk).text["m_talkParamId"] = "C3m54051_fag0001s_p1";
    const auto town = f.actor("StandStaticMob_C", "AT_MobBase", {110'000, 0, 0});
    f.mesh(town);
    const auto town_talk = f.talk(town, {});
    f.node(town_talk).text["m_talkParamId"] = "D3m09011_mad0001s";
    const auto quest = f.actor("QuestCharacterBase_C", "QuestCharacter");
    f.mesh(quest);
    f.node(quest).integer["CurrentHiddenType"] = 0;
    const auto quest_talk = f.talk(quest, {});
    f.node(quest_talk).text["m_talkParamId"] = "Sub_Cooking_01_Mob_01";
    const auto other = f.actor("SitStaticMob_C", "AT_MobBase");
    f.mesh(other);
    const auto other_talk = f.talk(other, {});
    f.node(other_talk).text["m_talkParamId"] = "D3m090110_mad0001s";
    const auto hidden = f.actor("QuestCharacterBase_C", "QuestCharacter");
    f.mesh(hidden);
    f.node(hidden).integer["CurrentHiddenType"] = 1;
    f.node(f.talk(hidden, {})).text["m_talkParamId"] = "Sub_Cooking_02_Mob_01";

    WorldPoiObservation reader([](std::string_view key) -> std::optional<std::string> {
        if (key == "NamedCook") return "Chef";
        if (key == "Item_96009_Name") return "Pasta Course";
        if (key == "Item_96003_Name") return "Ramen Course";
        if (key == "Item_96004_Name") return "Meat Course";
        return {};
    });
    const auto rows = scan(f, reader);
    const auto course = std::ranges::find_if(rows, [&](const WorldPoi& row) {
        return row.actor == named && row.kind == WorldPoiKind::Course;
    });
    require(course != rows.end() && course->label.find("Chef") != std::string::npos &&
            course->label.find("Pasta Course") != std::string::npos &&
            std::ranges::any_of(rows, [&](const WorldPoi& row) {
                return row.actor == named && row.kind == WorldPoiKind::Npc;
            }), "a named NPC can appear under Characters and their current full-course recipe");
    require(find(rows, town) && find(rows, town)->kind == WorldPoiKind::Course &&
            find(rows, town)->label == "Ramen Course" && find(rows, quest) &&
            find(rows, quest)->label == "Meat Course" && !find(rows, other) && !find(rows, hidden),
            "exact step and subquest rules distinguish active nearby and distant teachers");
    f.node(named_talk).text["m_talkParamId"] = "C3m54051_fag0002s_p1";
    require(!reader.revalidate(f, f, f.world(), named, WorldPoiKind::Course, player),
            "a new talk script for the same actor must independently teach a verified recipe");
}

void precise_available_unattended_shops()
{
    Fixture f;
    const auto food = f.actor("FoodNobody_Store_BP_C", "FieldActionPointActor");
    const auto restaurant = f.actor("RestaurantNobody_Store_BP_C", "FieldActionPointActor");
    const auto bonfire = f.actor("BP_BonfireActor_C", "FieldActionPointActor");
    const auto unknown = f.actor("DecorationStore_BP_C", "FieldActionPointActor");
    const auto closed = f.actor("FoodNobody_Store_BP_C", "FieldActionPointActor");
    f.node(bonfire).lineage.push_back("/Script/AT.FieldActionBonfireActor");
    const auto sphere = f.volume(food, "SphereComponent");
    f.volume(restaurant, "SphereComponent");
    f.volume(bonfire, "SphereComponent");
    f.volume(unknown, "SphereComponent");
    f.volume(closed, "SphereComponent");
    f.node(closed).integer["bActorEnableCollision"] = 0;

    WorldPoiObservation reader;
    const auto rows = scan(f, reader);
    require(rows.size() == 3 && find(rows, food) && find(rows, food)->kind == WorldPoiKind::Shop &&
            find(rows, food)->label_key == "cat_food_shop" && find(rows, restaurant) &&
            find(rows, restaurant)->label_key == "cat_restaurant" && find(rows, bonfire) &&
            find(rows, bonfire)->kind == WorldPoiKind::Site && find(rows, bonfire)->label_key == "cat_bonfire",
            "the two proven unattended shops and the cooking bonfire retain their rendered categories");
    f.node(sphere).integer["bGenerateOverlapEvents"] = 0;
    require(!reader.revalidate(f, f, f.world(), food, WorldPoiKind::Shop, player),
            "a disabled shop interaction cannot remain a tracked point");
}

void limits_fairness_and_world_transitions()
{
    Fixture f;
    for (unsigned i = 0; i < 38; ++i) {
        const auto npc = f.actor("QuestCharacterBase_C", "QuestCharacter");
        f.mesh(npc);
        f.node(npc).integer["CurrentHiddenType"] = 0;
        f.node(npc).text["speakerID"] = "unknown" + std::to_string(i);
        f.talk(npc, "unknown_talk" + std::to_string(i));
    }
    const auto item = f.actor("FieldFruit_BP_C", "AccessPointItemBase");
    f.node(item).integer["InteractState"] = 0;
    unsigned calls = 0;
    WorldPoiObservation reader([&](std::string_view) -> std::optional<std::string> {
        ++calls;
        return {};
    });
    const auto first = reader.update(f, f, f.world(), player, {});
    require(!reader.ready() && first.empty() && calls > 0 && calls <= 6,
            "a long unknown-name bank yields after its bounded resolver budget");
    const auto rows = scan(f, reader, GuidanceTime{} + 20ms);
    require(find(rows, item) && rows.size() == 1,
            "unnameable NPCs cannot permanently starve later verified categories");
    reader.request_refresh();
    require(!reader.ready(), "a forced refresh waits for a fresh indexed sweep");
    const auto old = f.world();
    const auto revision = reader.revision();
    f.active_world = f.add("World");
    require(reader.update(f, f, f.world(), player, GuidanceTime{} + 3s).empty() &&
            reader.revision() > revision && !reader.revalidate(f, f, old, item, WorldPoiKind::Pickup, player),
            "a world change discards both sampled rows and old tracking authority");
}
}

int main()
{
    genuinely_present_named_characters();
    visible_pickups_and_enabled_exits();
    wildlife_and_hostiles_need_distinct_positive_ownership();
    story_fight_robots_are_not_characters();
    active_fields_and_wind_entrances();
    authored_full_course_teachers();
    precise_available_unattended_shops();
    limits_fairness_and_world_transitions();
}
