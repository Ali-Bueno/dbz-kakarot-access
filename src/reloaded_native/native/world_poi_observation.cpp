#include "world_poi_observation.h"

#include "dialogue.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace kakarot::native {
namespace {

using namespace std::chrono_literals;

enum Bank : std::size_t { Npcs, Doors, Portals, Navigators, Pickups, Memories, Animals, Enemies, Drones,
                          FieldPoints, WindRoads, ActionPoints, QuestTeachers, TownTeachers, FruitTrees,
                          FishSchools };

struct ActorClass {
    std::string_view index;
    std::string_view path;
};

constexpr std::array classes{
    ActorClass{"QuestCharacter", "/Script/AT.QuestCharacter"},
    ActorClass{"ATDoorVolume", "/Script/AT.ATDoorVolume"},
    ActorClass{"Portal", "/Script/AT.Portal"},
    ActorClass{"LevelNavigator", "/Script/AT.LevelNavigator"},
    ActorClass{"AccessPointItemBase", "/Script/AT.AccessPointItemBase"},
    ActorClass{"ATFieldMemoriesActor", "/Script/AT.ATFieldMemoriesActor"},
    ActorClass{"AT_MobAnimalBase", "/Script/AT.AT_MobAnimalBase"},
    ActorClass{"AT_Character", "/Script/AT.AT_Character"},
    ActorClass{"AndroidAssaultDroneBase", "/Script/AT.AndroidAssaultDroneBase"},
    ActorClass{"FieldPointComponent", "/Script/AT.FieldPointComponent"},
    ActorClass{"ATWindRoad", "/Script/AT.ATWindRoad"},
    ActorClass{"FieldActionPointActor", "/Script/AT.FieldActionPointActor"},
    ActorClass{"QuestCharacter", "/Script/AT.QuestCharacter"},
    ActorClass{"AT_MobBase", "/Script/AT.AT_MobBase"},
    // Fruit trees (apples and the like): shaking one drops the fruit as pickups. Not an
    // AccessPointItemBase, so the pickup bank never saw them (HD census 2026-12-05: 23 in Area03).
    ActorClass{"SpawnerFruitVolume", "/Script/AT.SpawnerFruitVolume"},
    // Energetic fish and fish eggs: a school under circling birds that the player dives into.
    // A volume with an item table (AT.hpp ASmallFishSpawnVolume), no taken state.
    ActorClass{"SmallFishSpawnVolume", "/Script/AT.SmallFishSpawnVolume"},
};

constexpr std::string_view actor_type = "/Script/Engine.Actor";
constexpr std::string_view talk_type = "/Script/AT.NpcTalkComponent";
constexpr std::string_view skinned_type = "/Script/Engine.SkinnedMeshComponent";
constexpr std::string_view shape_type = "/Script/Engine.ShapeComponent";
constexpr std::string_view treasure_type = "/Script/AT.TreasureAccessPoint";
constexpr std::string_view playable_type = "/Script/AT.AT_CharacterPlayableBase";
constexpr std::string_view player_attribute = "/Script/AT.ATPlayerAttributeComponent";
constexpr std::string_view enemy_attribute = "/Script/AT.ATEnemyAttributeComponent";
constexpr std::string_view villainous_attribute = "/Script/AT.ATAtrociousAttributeComponent";
constexpr std::string_view animal_component = "/Script/AT.AnimalComponentBase";
constexpr std::string_view enemy_status = "/Script/AT.ATEnemyStatus";
constexpr std::string_view particle_type = "/Script/Engine.ParticleSystemComponent";
constexpr double local_range = 30'000;
constexpr double map_range = 100'000;
constexpr double mesh_shown_within = 40'000;
constexpr unsigned scan_budget = 24;
constexpr unsigned bank_budget = 3;
constexpr unsigned maintenance_budget = 12;
constexpr unsigned name_budget = 6;
constexpr std::size_t nearest_per_bank = 64;
constexpr std::size_t cached_names = 512;
constexpr auto sweep_interval = 750ms;

struct Evidence {
    WorldPoiKind kind{};
    std::string_view label_key;
    ObjectRef detail;
    bool stateful{}, rare{};
    ObjectRef owner;
    unsigned recipe{};
};

bool name_key(std::string_view id)
{
    constexpr std::string_view characters =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_";
    return !id.empty() && id != "None" && id.size() <= 96 && id.find_first_not_of(characters) == id.npos;
}

bool current(WorldNavigationSource& source, Ui& ui, const ObjectRef& actor)
{
    return actor && ui.live(actor) && source.in_world(actor);
}

ObjectRef component(WorldNavigationSource& source, Ui& ui, const ObjectRef& actor,
                    std::string_view member, std::string_view type)
{
    const auto object = ui.child(actor, member);
    if (!current(source, ui, object) || !source.is_a(object, type)) return {};
    return object;
}

bool shown(Ui& ui, const ObjectRef& part)
{
    return ui.integer(part, "bVisible") == 1 && ui.integer(part, "bHiddenInGame") == 0;
}

bool shown_mesh(WorldNavigationSource& source, Ui& ui, const ObjectRef& actor, std::string_view member)
{
    const auto mesh = component(source, ui, actor, member, skinned_type);
    return mesh && shown(ui, mesh) && ui.live(ui.child(mesh, "SkeletalMesh"));
}

bool overlap(WorldNavigationSource& source, Ui& ui, const ObjectRef& actor, std::string_view member)
{
    if (ui.integer(actor, "bActorEnableCollision") != 1) return false;
    const auto sphere = component(source, ui, actor, member, shape_type);
    return sphere && ui.integer(sphere, "bGenerateOverlapEvents") == 1;
}

ObjectRef talk_component(WorldNavigationSource& source, Ui& ui, const ObjectRef& actor)
{
    for (const auto member : {"NpcTalkComponent", "NPCTALK"}) {
        const auto talk = component(source, ui, actor, member, talk_type);
        if (!talk) continue;
        const auto owner = ui.child(talk, "OwnerNpc");
        if (owner && owner != actor) continue;
        if (name_key(ui.property_text(talk, "m_talkParamId"))) return talk;
        // HD reads these id fields back empty (census 2026-12-05: Gohan and Npc026 in Goku's house
        // have a live talk component but no readable id). Unknown is not "no": keep the component.
        if (ui.hd() && ui.property_text(talk, "m_talkParamId").empty()) return talk;
    }
    return {};
}

unsigned course_recipe(std::string_view id)
{
    struct Teacher {
        std::string_view script;
        std::string_view talker;
        unsigned recipe;
        bool exact_step{};
    };
    // IDs from the r10 course_teachers.lua generated from the game's talk
    // script reward records. Recipe names come from the current message table.
    static constexpr Teacher teachers[]{
        {"C1m09", "mag0001s", 96003}, {"C1m13", "mad0001s", 96002}, {"C1m36", "mad0001s", 96005},
        {"C3m17", "fad0001s", 96010}, {"C3m42", "fag0001s", 96008}, {"C3m54", "fag0001s", 96009},
        {"C3m54", "mad0002s", 96007}, {"C4m66", "fch0001s", 96012},
        {"D3m09010", "mad0001s", 96002, true}, {"D3m09011", "mad0001s", 96003, true},
        {"D3m09012", "mad0001s", 96005, true}, {"D3m09013", "mad0001s", 96007, true},
        {"D3m09014", "mad0001s", 96009, true}, {"D3m09015", "mad0001s", 96010, true},
        {"D3m09016", "mad0001s", 96012, true},
        {"Sub_Cooking_01", {}, 96004}, {"Sub_Cooking_02", {}, 96006},
        {"Sub_Cooking_03", {}, 96014}, {"Sub_Cooking_04", {}, 96015},
        {"Sub_Cpl032_01", {}, 96011}, {"Sub_Cpl041A_01", {}, 96013},
    };

    const auto split = id.find('_');
    if (split == id.npos) return 0;
    const auto script = id.substr(0, split);
    const auto tail = id.substr(split + 1);
    const auto talker = tail.substr(0, tail.find('_'));
    for (const auto& teacher : teachers) {
        if (teacher.talker.empty()) {
            if (id.starts_with(teacher.script) &&
                (id.size() == teacher.script.size() || id[teacher.script.size()] == '_')) return teacher.recipe;
        } else if (talker == teacher.talker && script.starts_with(teacher.script)) {
            const auto suffix = script.substr(teacher.script.size());
            if (teacher.exact_step ? suffix.empty() : suffix.find_first_not_of("0123456789") == suffix.npos)
                return teacher.recipe;
        }
    }
    return 0;
}

bool active_picture(Ui& ui, const ObjectRef& part)
{
    return shown(ui, part) && ui.integer(part, "bIsActive") == 1;
}

bool wind_entrance(WorldNavigationSource& source, Ui& ui, const ObjectRef& owner, ObjectRef expected = {})
{
    if (ui.integer(owner, "bAppeared") != 1 || !overlap(source, ui, owner, "StartTrigger")) return false;
    const auto icon = component(source, ui, owner, "StartPointIconComp", classes[FieldPoints].path);
    if (icon && (!expected || icon == expected) && source.component_owner(icon) == owner &&
        ui.integer(icon, "FieldPointIconType") == 2 && active_picture(ui, icon)) return true;
    if (expected) return false;
    const auto effect = component(source, ui, owner, "UseEntranceEffectComponent", particle_type);
    return effect && source.component_owner(effect) == owner && active_picture(ui, effect);
}

std::optional<Evidence> field_point(WorldNavigationSource& source, Ui& ui, const ObjectRef& part)
{
    if (!active_picture(ui, part)) return {};
    const auto owner = source.component_owner(part);
    if (!current(source, ui, owner) || !source.is_a(owner, actor_type) || ui.integer(owner, "bHidden") != 0)
        return {};
    switch (ui.integer(part, "FieldPointIconType").value_or(0)) {
    case 1: return Evidence{.kind = WorldPoiKind::Fishing, .label_key = "cat_fishing", .owner = owner};
    case 2:
        if (source.is_a(owner, classes[WindRoads].path) && wind_entrance(source, ui, owner, part))
            return Evidence{.kind = WorldPoiKind::Site, .label_key = "cat_windroad", .owner = owner};
        return {};
    case 3: return Evidence{.kind = WorldPoiKind::Hunt, .label_key = "cat_hunt", .owner = owner};
    case 9: return Evidence{.kind = WorldPoiKind::Site, .label_key = "radar_cat_sites", .owner = owner};
    default: return {};
    }
}

std::optional<Evidence> action_point(WorldNavigationSource& source, Ui& ui, const ObjectRef& actor)
{
    // These are the two unattended shop blueprints observed as actual
    // interactable actors in r10, plus the separately typed cooking bonfire.
    const auto kind = ui.kind(actor);
    if (kind != "FoodNobody_Store_BP_C" && kind != "RestaurantNobody_Store_BP_C" &&
        !source.is_a(actor, "/Script/AT.FieldActionBonfireActor")) return {};
    if (!overlap(source, ui, actor, "SphereComponent")) return {};
    if (kind == "FoodNobody_Store_BP_C") return Evidence{WorldPoiKind::Shop, "cat_food_shop", {}};
    if (kind == "RestaurantNobody_Store_BP_C") return Evidence{WorldPoiKind::Shop, "cat_restaurant", {}};
    return Evidence{WorldPoiKind::Site, "cat_bonfire", {}};
}

// Town shopkeepers are QuestCharacters of a per-shop Blueprint (HD census 2026-12-08, West City:
// Foodstuff01_Store_BP_C, Material01_Store_BP_C, Restaurant01_Store_BP_C, Information01_Store_BP_C).
std::string_view shop_key(std::string_view kind)
{
    if (kind.find("_Store_BP") == kind.npos) return {};
    constexpr std::pair<std::string_view, std::string_view> shops[]{
        {"Foodstuff", "cat_food_shop"}, {"Material", "cat_material_shop"}, {"Restaurant", "cat_restaurant"},
        {"Information", "cat_info_shop"}, {"Cooking", "cat_cooking_shop"},
    };
    for (const auto& [prefix, key] : shops) {
        if (kind.starts_with(prefix)) return key;
    }
    return "radar_cat_shops";
}

std::optional<Evidence> teacher(WorldNavigationSource& source, Ui& ui, const ObjectRef& actor, bool quest)
{
    if ((quest && ui.integer(actor, "CurrentHiddenType") != 0) ||
        (!quest && source.is_a(actor, classes[Animals].path))) return {};
    const auto talk = talk_component(source, ui, actor);
    if (!talk) return {};
    const auto recipe = course_recipe(ui.property_text(talk, "m_talkParamId"));
    if (!recipe || !shown_mesh(source, ui, actor, "Mesh")) return {};
    return Evidence{.kind = WorldPoiKind::Course, .label_key = "cat_course_teacher",
                    .detail = talk, .recipe = recipe};
}

std::optional<Evidence> character(WorldNavigationSource& source, Ui& ui, const ObjectRef& actor)
{
    if (!shown_mesh(source, ui, actor, "Mesh") || source.is_a(actor, playable_type)) return {};
    const auto attribute = ui.child(actor, "AttributeComponent");
    if (!current(source, ui, attribute) || source.is_a(attribute, player_attribute)) return {};
    if (source.is_a(attribute, villainous_attribute))
        return Evidence{WorldPoiKind::Villainous, "cat_villainous", attribute};
    if (!source.is_a(attribute, enemy_attribute)) return {};
    const auto spawn = ui.integer(actor, "SpawnType");
    const auto key = spawn == 2 ? "cat_enemy_quest" : spawn == 3 ? "cat_enemy_boss" : "cat_enemy";
    return Evidence{WorldPoiKind::Enemy, key, attribute};
}

std::optional<Evidence> pickup(WorldNavigationSource& source, Ui& ui, const ObjectRef& actor)
{
    // State_Wait is the available state. State_Taken is not the only state
    // that cannot start another interaction, including while pickup animates.
    if (ui.integer(actor, "InteractState") != 0) return {};
    const bool treasure = source.is_a(actor, treasure_type);
    if (treasure) {
        // The treasure machine also exposes State_TreasureTracking.
        const auto state = ui.integer(actor, "TreasureState");
        if (state != 0 && state != 12) return {};
    }
    const auto type = ui.kind(actor);
    if (treasure && type.find("DMedal") != type.npos)
        return Evidence{WorldPoiKind::Medal, "cat_dmedal", {}, true};
    if (type.find("MineralMiningPoint") != type.npos) {
        const bool rare = type.find("MiningPointRare") != type.npos;
        return Evidence{WorldPoiKind::Mining, rare ? "cat_ore_rare" : "cat_ore", {}, true};
    }
    const auto key = treasure ? "cat_treasure" :
        type.find("AndroidAssaultDropItem") != type.npos ? "cat_drone_part" : "cat_item";
    return Evidence{WorldPoiKind::Pickup, key, {}, true};
}

std::optional<Evidence> animal(WorldNavigationSource& source, Ui& ui, const ObjectRef& actor)
{
    if (!shown_mesh(source, ui, actor, "Mesh")) return {};
    const auto part = component(source, ui, actor, "NpcComponent", animal_component);
    if (!part) return {};
    constexpr std::array keys{"cat_animal", "animal_type_1", "animal_type_2", "animal_type_3",
                             "animal_type_4", "animal_type_5", "animal_type_6", "animal_type_7",
                             "animal_type_8", "animal_type_9"};
    const auto species = ui.integer(part, "AnimalType").value_or(0);
    const auto key = species > 0 && species < static_cast<std::int64_t>(keys.size()) ? keys[species] : keys[0];
    return Evidence{WorldPoiKind::Hunt, key, part, false, ui.integer(part, "RareFlag") == 1};
}

std::optional<Evidence> proof(WorldNavigationSource& source, Ui& ui, const ObjectRef& actor, std::size_t bank)
{
    if (!current(source, ui, actor) || !source.is_a(actor, classes[bank].path)) return {};
    if (bank == FieldPoints) return field_point(source, ui, actor);
    if (bank == Doors) {
        // The transfer trigger can itself be hidden. Its enabled overlap is
        // the live field geometry for the doorway that the player approaches.
        if (!overlap(source, ui, actor, "CollisionComponent") ||
            (!name_key(ui.property_text(actor, "DoorName")) && !name_key(ui.property_text(actor, "AreaName"))))
            return {};
        return Evidence{WorldPoiKind::Exit, "radar_cat_exit", {}};
    }
    // A volume actor is hidden by design; the tree it spawns fruit from is what the player sees.
    if (bank == FruitTrees) return Evidence{WorldPoiKind::Pickup, "cat_collect", {}};
    if (bank == FishSchools) return Evidence{WorldPoiKind::Fishing, "cat_fish_school", {}};
    if (ui.integer(actor, "bHidden") != 0) return {};

    switch (bank) {
    case Npcs: {
        if (ui.integer(actor, "CurrentHiddenType") != 0) return {};
        // The game stops drawing a character a few hundred metres away (HD 2026-12-08: a West City
        // shopkeeper at 330 m had bVisible 0), so a shop counts on its own hidden state alone.
        const auto key = shop_key(ui.kind(actor));
        if (key.empty() && !shown_mesh(source, ui, actor, "Mesh")) return {};
        const auto talk = talk_component(source, ui, actor);
        if (!key.empty()) return talk ? std::optional(Evidence{WorldPoiKind::Shop, key, talk}) : std::nullopt;
        // A story character can have no talk component: Bulma in Capsule Corp at the start of the
        // Frieza saga ("Talk to Bulma") is reached through the quest event (HD 2026-12-08,
        // Npc004_02, AREA19_C02_EVT_MAIN_01002). Listed too, but only with a name (see read()).
        return Evidence{WorldPoiKind::Npc, "cat_npc", talk};
    }
    case Portals:
    case Navigators:
        if (ui.integer(actor, "bOpened") != 0 || !overlap(source, ui, actor, "InteractSphereComponent")) return {};
        if (bank == Portals && !name_key(ui.property_text(actor, "AreaName"))) return {};
        if (bank == Navigators && !name_key(ui.property_text(actor, "NavigateLevelName")) &&
            ui.integer(actor, "bNavigateSavedLevel") != 1 && ui.integer(actor, "ReturnToMainStory") != 1) return {};
        return Evidence{WorldPoiKind::Site, "cat_portal", {}};
    case Pickups:
        return pickup(source, ui, actor);
    case Memories: {
        const auto particle = component(source, ui, actor, "ParticleComponent", particle_type);
        if (particle && active_picture(ui, particle))
            return Evidence{WorldPoiKind::Pickup, "cat_memory", particle};
        return {};
    }
    case Animals:
        return animal(source, ui, actor);
    case Enemies:
        return character(source, ui, actor);
    case Drones:
        if (!shown_mesh(source, ui, actor, "SkeletalMeshComponent")) return {};
        if (source.is_a(actor, "/Script/AT.AndroidAssaultDroneCommander"))
            return Evidence{WorldPoiKind::Drone, "cat_drone_commander", {}};
        if (source.is_a(actor, "/Script/AT.AndroidAssaultDroneSearcher"))
            return Evidence{WorldPoiKind::Drone, "cat_drone_searcher", {}};
        if (source.is_a(actor, "/Script/AT.AndroidAssaultDroneSupporter"))
            return Evidence{WorldPoiKind::Drone, "cat_drone_chaser", {}};
        return Evidence{WorldPoiKind::Drone, "cat_drone", {}};
    case WindRoads:
        if (wind_entrance(source, ui, actor)) return Evidence{WorldPoiKind::Site, "cat_windroad", {}};
        return {};
    case ActionPoints:
        return action_point(source, ui, actor);
    case QuestTeachers:
    case TownTeachers:
        return teacher(source, ui, actor, bank == QuestTeachers);
    default:
        return {};
    }
}

bool relevant(WorldPoiKind kind, std::size_t bank)
{
    switch (kind) {
    case WorldPoiKind::Npc: return bank == Npcs;
    case WorldPoiKind::Exit: return bank == Doors;
    case WorldPoiKind::Site: return bank == Portals || bank == Navigators || bank == FieldPoints ||
                                    bank == WindRoads || bank == ActionPoints;
    case WorldPoiKind::Pickup: return bank == Pickups || bank == Memories || bank == FruitTrees;
    case WorldPoiKind::Medal:
    case WorldPoiKind::Mining: return bank == Pickups;
    case WorldPoiKind::Hunt: return bank == Animals || bank == FieldPoints;
    case WorldPoiKind::Enemy:
    case WorldPoiKind::Villainous: return bank == Enemies;
    case WorldPoiKind::Drone: return bank == Drones;
    case WorldPoiKind::Course: return bank == QuestTeachers || bank == TownTeachers;
    case WorldPoiKind::Fishing: return bank == FieldPoints || bank == FishSchools;
    case WorldPoiKind::Shop: return bank == ActionPoints || bank == Npcs;
    }
    return false;
}

double range(WorldPoiKind kind, std::size_t bank)
{
    if (bank == TownTeachers) return std::numeric_limits<double>::infinity();
    switch (kind) {
    case WorldPoiKind::Medal:
    case WorldPoiKind::Site:
    case WorldPoiKind::Drone: return std::numeric_limits<double>::infinity();
    // Places, not creatures: a shop, a hunting ground, a fishing spot or a fish school is listed
    // up to 1 km away (what the player could spot from the air), not across the whole area
    // (user, 2026-12-08). Animals and characters keep the local range.
    case WorldPoiKind::Shop:
    case WorldPoiKind::Fishing:
    case WorldPoiKind::Course:
    case WorldPoiKind::Mining: return map_range;
    case WorldPoiKind::Hunt: return bank == FieldPoints ? map_range : local_range;
    default: return local_range;
    }
}

std::string enemy_id(std::string_view type)
{
    constexpr auto digits = "0123456789";
    constexpr std::string_view lower = "AT_Character_cpl";
    constexpr std::string_view upper = "AT_Character_Cpl";
    if (!type.starts_with(lower) && !type.starts_with(upper)) return {};
    const auto suffix = type.substr(lower.size());
    const auto end = suffix.find_first_not_of(digits);
    if (end != 3) return {};
    std::string result = "Cpl" + std::string(suffix.substr(0, end));
    auto tail = suffix.substr(end);
    if (tail.starts_with('_')) tail.remove_prefix(1);
    // Explicit variants use a capital letter before an underscore or a
    // costume suffix. The BP suffix itself is never a variant letter.
    const bool variant = tail.size() >= 2 && tail.front() >= 'A' && tail.front() <= 'Z' &&
        (tail[1] == '_' || tail[1] == 'c');
    result += variant ? tail.front() : 'A';
    return result;
}

std::string verified_name(std::string_view id)
{
    constexpr std::pair<std::string_view, std::string_view> names[]{
        {"Cpl001", "Goku"}, {"Cpl002", "Gohan"}, {"Cpl009", "Yajirobe"},
        {"Cpl011", "Piccolo"}, {"Cpl019", "Zarbon"},
    };
    for (const auto& [code, name] : names) {
        if (id == code) return std::string(name);
    }
    return {};
}

bool same(const WorldPoi& a, const WorldPoi& b)
{
    return a.actor == b.actor && a.kind == b.kind && a.label == b.label && a.label_key == b.label_key &&
        a.position.x == b.position.x && a.position.y == b.position.y && a.position.z == b.position.z &&
        a.stateful == b.stateful && a.rare == b.rare && a.level == b.level && a.drop_names == b.drop_names &&
        a.living == b.living;
}

}

WorldPoiObservation::WorldPoiObservation(Message message) : message_(std::move(message)) {}

WorldPoiObservation::WorldPoiObservation(Unreal421& engine)
    : WorldPoiObservation([reader = make_dialogue_engine(engine)](std::string_view id) { return reader->message(id); })
{
}

std::string WorldPoiObservation::resolve(std::string_view id)
{
    if (!name_key(id) || !message_) return {};
    auto key = std::string(id);
    if (const auto found = names_.find(key); found != names_.end()) return found->second;
    if (!lookups_) return {};
    --lookups_;
    const auto rendered = message_(id);
    if (!rendered || rendered->empty() || *rendered == id) return {};
    auto text = speak_text(*rendered);
    if (text.empty() || text.size() > 256) return {};
    if (names_.size() >= cached_names) names_.clear();
    names_.emplace(std::move(key), text);
    return text;
}

// A broken deposit keeps InteractState at Wait; the game only hides its mesh. It also hides every
// deposit past 450 m (TickIntervalTbl, MineralMiningPoint), so a hidden far one proves nothing.
bool WorldPoiObservation::mined_out(Ui& ui, const ObjectRef& deposit, double range_cm)
{
    const auto visible = ui.integer(ui.child(deposit, "MiningPointStaticMeshComp"), "bVisible");
    if (visible == 1) mined_.erase(deposit.generation);
    else if (visible == 0 && range_cm < mesh_shown_within) mined_.insert(deposit.generation);
    return mined_.contains(deposit.generation);
}

std::string WorldPoiObservation::character_name(Ui& ui, const ObjectRef& actor)
{
    auto label = resolve(ui.property_text(actor, "speakerID"));
    if (label.empty()) label = resolve(ui.property_text(actor, "CharacterName"));
    const auto id = enemy_id(ui.kind(actor));
    if (label.empty()) label = resolve(id);
    if (label.empty() && id.size() > 6) label = verified_name(id.substr(0, 6));
    return label;
}

std::optional<WorldPoi> WorldPoiObservation::read(WorldNavigationSource& source, Ui& ui, ObjectRef indexed,
                                                std::size_t bank, WorldPoint player, bool catalog)
{
    const auto state = proof(source, ui, indexed, bank);
    if (!state) return {};
    const auto actor = state->owner ? state->owner : indexed;
    const auto point = source.vector(actor, WorldVector::ActorLocation);
    if (!point || !finite(*point)) return {};
    const auto range_cm = distance(player, *point);
    if (!std::isfinite(range_cm) || (catalog && range_cm > range(state->kind, bank))) return {};
    if (state->kind == WorldPoiKind::Mining && mined_out(ui, actor, range_cm)) return {};
    WorldPoi poi{actor, *point, state->kind, {}, state->label_key, state->stateful, state->rare, {}, {}};
    poi.living = bank == Npcs || bank == QuestTeachers || bank == TownTeachers ||
        bank == Animals || bank == Enemies || bank == Drones;
    // A shop is named by its kind ("food shop"), not by its clerk.
    if ((bank == Npcs && state->kind == WorldPoiKind::Npc) || state->recipe) {
        const auto recipe = state->recipe ? resolve("Item_" + std::to_string(state->recipe) + "_Name") : std::string{};
        poi.label = resolve(ui.property_text(actor, "speakerID"));
        if (poi.label.empty()) poi.label = resolve(ui.property_text(state->detail, "m_SpeakerId"));
        if (poi.label.empty()) {
            const auto id = ui.property_text(actor, "UniqueId");
            poi.label = resolve(id);
            if (poi.label.empty()) poi.label = verified_name(id);
        }
        if (poi.label.empty() && ui.hd()) {
            // Last resort: a placed NPC's object name can be its id (Cpl002).
            const auto id = ui.name(actor);
            poi.label = resolve(id);
            if (poi.label.empty()) poi.label = resolve(id + "A");
            if (poi.label.empty() && id.size() >= 6) poi.label = verified_name(id.substr(0, 6));
        }
        if (state->recipe) poi.label = phrase({poi.label, recipe});
        // Original drops a nameless NPC; on HD it is listed by category ("character"), as Lua did.
        // A character nobody can talk to is listed only by name (never as a bare "character").
        // The robots of a story fight (placed as Enemy1..9, nameless) stand where the level parked
        // them, not where the fight starts: 59 m under it or at the previous one (2026-12-11).
        else if (poi.label.empty() && (!ui.hd() || !state->detail || ui.name(actor).starts_with("Enemy")))
            return {};
    } else if (bank == Enemies) {
        poi.label = resolve(ui.property_text(actor, "speakerID"));
        if (poi.label.empty()) poi.label = resolve(ui.property_text(actor, "CharacterName"));
        if (poi.label.empty()) poi.label = resolve(enemy_id(ui.kind(actor)));
        // Ghidra and runtime probes establish the Original enemy-only level.
        // The same slot is a pointer for playable statuses.
        if (!ui.hd()) {
            const auto status = ui.child(state->detail, "StatusInstance");
            if (ui.live(status) && source.is_a(status, enemy_status)) {
                const auto level = ui.raw<std::int32_t>(status, 0x390);
                if (level && *level >= 1 && *level <= 999) poi.level = static_cast<unsigned>(*level);
            }
        }
    } else if (bank == Doors) {
        poi.label = resolve(ui.property_text(actor, "AreaMessageId"));
    } else if (bank == Navigators) {
        poi.label = resolve(ui.property_text(actor, "SelectableWindowTitleId"));
        if (poi.label.empty()) poi.label = resolve(ui.property_text(actor, "NotifyMessageId"));
        if (poi.label.size() > 120) poi.label.clear();
    } else if (bank == FishSchools) {
        poi.drop_names = source.drop_names(ui, actor, false);
        for (const auto& name : poi.drop_names) poi.label = poi.label.empty() ? name : poi.label + ", " + name;
    } else if (bank == Pickups || bank == Animals) {
        poi.drop_names = source.drop_names(ui, actor, bank == Animals);
        if (bank == Pickups && !poi.drop_names.empty() && poi.label_key != "cat_ore_rare")
            poi.label = poi.drop_names.front();
    } else if (bank == Memories) {
        poi.label = resolve(ui.property_text(actor, "ItemId"));
    }
    if (source.world() != world_ || !ui.live(actor) || !ui.live(indexed)) return {};
    return poi;
}

std::string WorldPoiObservation::animals_report(WorldNavigationSource& source, Ui& ui, WorldPoint player)
{
    const auto loaded = ui.instances(classes[Animals].index);
    ObjectRef nearest;
    auto best = std::numeric_limits<double>::infinity();
    std::size_t placed = 0;
    for (const auto& animal : loaded) {
        const auto point = current(source, ui, animal) ? source.vector(animal, WorldVector::ActorLocation) : std::nullopt;
        if (!point || !finite(*point)) continue;
        ++placed;
        const auto away = distance(player, *point);
        if (away >= best) continue;
        best = away;
        nearest = animal;
    }
    auto report = std::to_string(loaded.size()) + " animals loaded, " + std::to_string(placed) + " in this world";
    if (!nearest) return report;
    const auto mesh = ui.child(nearest, "Mesh");
    const auto value = [](std::optional<std::int64_t> read) { return read ? std::to_string(*read) : std::string("unreadable"); };
    return report + "; nearest " + ui.name(nearest) + " at " + std::to_string(static_cast<int>(best / 100)) +
        " m, listed=" + (proof(source, ui, nearest, Animals) ? "yes" : "no") +
        " hidden=" + value(ui.integer(nearest, "bHidden")) + " mesh visible=" + value(ui.integer(mesh, "bVisible")) +
        " mesh hidden=" + value(ui.integer(mesh, "bHiddenInGame")) +
        " type=" + value(ui.integer(ui.child(nearest, "NpcComponent"), "AnimalType"));
}

void WorldPoiObservation::sweep(WorldNavigationSource& source, Ui& ui, WorldPoint player, GuidanceTime now)
{
    if (!sweeping_) {
        if (next_ && now < *next_) return;
        sweeping_ = true;
        bank_ = 0;
    }
    unsigned queries = 0;
    unsigned inspected = 0;
    while (sweeping_ && inspected < scan_budget) {
        if (!pending_loaded_) {
            if (queries == bank_budget) break;
            ++queries;
            pending_ = ui.instances(classes[bank_].index);
            pending_loaded_ = true;
            offset_ = 0;
        }
        if (offset_ == pending_.size()) {
            pending_.clear();
            pending_loaded_ = false;
            if (++bank_ == classes.size()) {
                ready_ = true;
                sweeping_ = false;
                next_ = now + sweep_interval;
            }
            continue;
        }
        // NPC and enemy names can each need up to three message lookups.
        // Resume at the same entry if the remaining budget cannot finish it.
        if ((bank_ == Npcs || bank_ == Enemies || bank_ == QuestTeachers || bank_ == TownTeachers) &&
            lookups_ < 3) break;
        if (bank_ == Navigators && lookups_ < 2) break;
        if ((bank_ == Doors || bank_ == Memories) && !lookups_) break;
        ++inspected;
        const auto indexed = pending_[offset_++];
        auto poi = read(source, ui, indexed, bank_, player, true);
        const auto entry = std::ranges::find_if(observed_, [&](const Cached& cached) {
            return cached.indexed == indexed && cached.bank == bank_;
        });
        if (!poi) {
            if (entry != observed_.end()) observed_.erase(entry);
            continue;
        }
        if (entry != observed_.end()) {
            entry->poi = std::move(*poi);
            continue;
        }
        std::size_t count = 0;
        Cached* farthest = nullptr;
        double farthest_distance = -1;
        for (auto& cached : observed_) {
            if (cached.bank != bank_ || cached.poi.kind != poi->kind) continue;
            ++count;
            const auto range_cm = distance(player, cached.poi.position);
            if (range_cm > farthest_distance) {
                farthest = &cached;
                farthest_distance = range_cm;
            }
        }
        if (count < nearest_per_bank) observed_.push_back({std::move(*poi), bank_, indexed});
        else if (farthest && distance(player, poi->position) < farthest_distance)
            *farthest = {std::move(*poi), bank_, indexed};
    }
}

std::span<const WorldPoi> WorldPoiObservation::update(WorldNavigationSource& source, Ui& ui, ObjectRef world,
                                                     WorldPoint player, GuidanceTime now)
{
    if (!world || world != source.world() || !ui.live(world) || !finite(player)) {
        if (world_) reset();
        return {};
    }
    if (world_ != world) {
        reset();
        world_ = world;
    }
    lookups_ = name_budget;
    std::erase_if(observed_, [&](const Cached& cached) {
        return !ui.live(cached.poi.actor) || !ui.live(cached.indexed);
    });
    const auto checks = std::min<std::size_t>(observed_.size(), maintenance_budget);
    for (std::size_t i = 0; i < checks && !observed_.empty(); ++i) {
        if (prune_ >= observed_.size()) prune_ = 0;
        const auto& cached = observed_[prune_];
        const auto state = proof(source, ui, cached.indexed, cached.bank);
        if (state && state->kind == cached.poi.kind && state->label_key == cached.poi.label_key &&
            (!state->owner || state->owner == cached.poi.actor)) {
            ++prune_;
        } else {
            observed_.erase(observed_.begin() + static_cast<std::ptrdiff_t>(prune_));
        }
    }
    sweep(source, ui, player, now);

    // Exits share the local range: indoors the way out is always close, and in
    // the open world a far door is the entrance to someone's house, not an exit.
    std::vector<WorldPoi> result;
    std::unordered_map<std::uint64_t, std::uint32_t> kinds;
    for (const auto& cached : observed_) {
        const auto& poi = cached.poi;
        if (distance(player, poi.position) > range(poi.kind, cached.bank)) continue;
        const auto mask = std::uint32_t{1} << static_cast<unsigned>(poi.kind);
        auto& seen = kinds[poi.actor.generation];
        if (seen & mask) continue;
        seen |= mask;
        result.push_back(poi);
    }
    if (!std::ranges::equal(result, published_, same)) {
        published_ = std::move(result);
        ++revision_;
    }
    return published_;
}

std::optional<WorldPoi> WorldPoiObservation::revalidate(WorldNavigationSource& source, Ui& ui, ObjectRef world,
                                                       ObjectRef actor, WorldPoiKind kind, WorldPoint player)
{
    if (!world || world != world_ || world != source.world() || !ui.live(world) || !finite(player)) return {};
    // An indexed field component is remembered by slot identity. Looking up
    // all components again here could choose a different pillar on the actor.
    for (const auto& cached : observed_) {
        if (cached.poi.actor != actor || cached.poi.kind != kind) continue;
        const auto poi = read(source, ui, cached.indexed, cached.bank, player, false);
        if (poi && poi->actor == actor && poi->kind == kind && poi->label_key == cached.poi.label_key) return poi;
        return {};
    }
    for (std::size_t bank = 0; bank < classes.size(); ++bank) {
        if (bank == FieldPoints || !relevant(kind, bank)) continue;
        const auto poi = read(source, ui, actor, bank, player, false);
        if (poi && poi->kind == kind) return poi;
    }
    return {};
}

void WorldPoiObservation::request_refresh() noexcept
{
    next_.reset();
    ready_ = false;
}

void WorldPoiObservation::reset()
{
    world_ = {};
    observed_.clear();
    published_.clear();
    pending_.clear();
    names_.clear();
    mined_.clear();
    next_.reset();
    bank_ = offset_ = prune_ = 0;
    lookups_ = name_budget;
    ready_ = sweeping_ = pending_loaded_ = false;
    ++revision_;
}

}
