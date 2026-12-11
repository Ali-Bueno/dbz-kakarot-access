#include "world_navigation.h"
#include "hud.h"
#include "world_poi_observation.h"
#include "world_visibility_ray.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace kakarot::native {
namespace {

using namespace std::chrono_literals;

constexpr std::string_view minimap_type = "/Script/AT.AT_UIMiniMapRadar";
constexpr std::string_view icon_type = "/Script/AT.AT_UIMiniMapIcon";
constexpr std::string_view navi_type = "/Script/AT.AT_UIMiniMapNaviIcon";
constexpr std::string_view switch_type = "/Script/AT.AT_MapIconSwitchBase";
constexpr std::string_view race_type = "/Script/AT.AT_UIMiniGameRace";
constexpr std::string_view actor_type = "/Script/Engine.Actor";
constexpr std::string_view camera_type = "/Script/Engine.PlayerCameraManager";
constexpr std::string_view character_type = "/Script/AT.AT_Character";
constexpr std::string_view ally_type = "/Script/AT.ATPlayerAttributeComponent";
constexpr std::string_view playable_type = "/Script/AT.AT_CharacterPlayableBase";
constexpr std::string_view trigger_type = "/Script/Engine.TriggerBase";
constexpr std::string_view atrocious_type = "/Script/AT.ATAtrociousAttributeComponent";
constexpr std::size_t marker_batch_size = 24;
constexpr std::size_t max_marker_slots = 1024;
constexpr std::array<std::string_view, 2> marker_lists{"MapNaviIconList", "MapIconList"};
constexpr std::string_view fishing_area_type = "/Script/AT.FishingArea";
constexpr auto picker_wait_limit = 4s;
constexpr double enemy_alert_radius = 16000.0;
constexpr double aim_range = 6000.0;
constexpr double hunt_route_replan_distance = 350.0;
// The minimap's quest icons come and go for a poll or two (animated glyphs, the switch between the
// icon inside the map and the one on its rim). Auto-tracking keeps its quest through such a gap,
// and takes up a side quest only once its mark has stayed, instead of hopping between the two.
constexpr auto quest_hold = 2500ms;
constexpr auto quest_settle = 1s;

enum class Category {
    Quests, Exit, Collectibles, Medals, Characters, Courses, Companions, Enemies,
    Villainous, Drones, Hunt, Sites, Fishing, Gathering, Mining, Shops, Minigames,
    DragonBalls, Other
};

bool chainable(Category category) noexcept
{
    return category != Category::Quests && category != Category::Exit && category != Category::Companions;
}

constexpr std::array poi_categories{Category::Characters, Category::Exit, Category::Collectibles,
    Category::Medals, Category::Mining, Category::Hunt, Category::Enemies, Category::Villainous,
    Category::Drones, Category::Sites, Category::Courses, Category::Fishing, Category::Shops};
static_assert(poi_categories.size() == static_cast<std::size_t>(WorldPoiKind::Shop) + 1);

std::optional<WorldPoiKind> poi_kind(Category category)
{
    const auto it = std::find(poi_categories.begin(), poi_categories.end(), category);
    return it == poi_categories.end() ? std::nullopt : std::optional(static_cast<WorldPoiKind>(it - poi_categories.begin()));
}

bool hostile(WorldPoiKind kind) noexcept
{
    return kind == WorldPoiKind::Enemy || kind == WorldPoiKind::Villainous || kind == WorldPoiKind::Drone;
}

constexpr std::array<std::string_view, 19> category_keys{
    "radar_cat_quests", "radar_cat_exit", "radar_cat_collectibles", "radar_cat_dmedals",
    "radar_cat_npc", "radar_cat_courses", "radar_cat_companions", "radar_cat_enemies",
    "radar_cat_villainous", "radar_cat_drones", "radar_cat_hunt", "radar_cat_sites",
    "radar_cat_fishing", "radar_cat_gathering", "radar_cat_mining", "radar_cat_shops",
    "radar_cat_minigames", "radar_cat_dragonball", "radar_cat_other"
};

struct MapLabel {
    std::uint8_t type;
    Category category;
    std::string_view key;
};

constexpr MapLabel map_labels[]{
    {1, Category::Shops, "cat_food_shop"}, {2, Category::Shops, "cat_cooking_shop"},
    {3, Category::Shops, "cat_material_shop"}, {4, Category::Characters, "cat_npc"},
    {5, Category::Fishing, "cat_fishing"}, {6, Category::Gathering, "cat_collect"},
    {7, Category::Hunt, "cat_hunt"}, {8, Category::Mining, "cat_ore"},
    {10, Category::Shops, "cat_info_shop"}, {11, Category::Minigames, "radar_cat_minigames"},
    {12, Category::Minigames, "radar_cat_minigames"}, {13, Category::Minigames, "radar_cat_minigames"},
    {14, Category::Minigames, "radar_cat_minigames"}, {15, Category::Sites, "cat_practice"},
    {16, Category::Sites, "cat_practice_battle"}, {17, Category::Sites, "cat_develop"},
    {18, Category::Gathering, "cat_collect"}, {19, Category::Sites, "cat_timemachine"},
    {24, Category::Quests, "nav_main"}, {25, Category::Sites, "cat_trainroom"},
    {26, Category::Quests, "nav_sub"}, {27, Category::Sites, "cat_turtleschool"},
    {28, Category::DragonBalls, "cat_dragonball"}, {30, Category::Villainous, "cat_villainous"},
    {31, Category::Villainous, "cat_villainous_boss"}, {32, Category::Enemies, "cat_enemy_base"},
    {34, Category::Villainous, "cat_villainous"}, {35, Category::Villainous, "cat_villainous_boss"},
    {36, Category::Enemies, "cat_enemy_airship"}, {37, Category::Minigames, "radar_cat_minigames"},
    {39, Category::Sites, "cat_practice_group"}, {40, Category::Quests, "nav_sub"},
    {41, Category::Drones, "cat_drone_commander"}, {42, Category::Characters, "cat_npc"},
    {43, Category::Sites, "cat_submarine"}, {44, Category::Sites, "cat_saiyan_hangout"},
    {45, Category::Sites, "cat_medical"}, {46, Category::Sites, "cat_replay"},
    {47, Category::Quests, "nav_sub"}, {48, Category::Sites, "cat_practice_tough"},
    {49, Category::Enemies, "cat_enemy"}, {50, Category::Enemies, "cat_enemy_group"},
    {51, Category::Shops, "radar_cat_shops"}, {52, Category::Enemies, "cat_enemy_group"},
    {53, Category::Quests, "nav_sub"}, {54, Category::Shops, "radar_cat_shops"},
    {55, Category::Shops, "radar_cat_shops"}, {56, Category::Characters, "cat_npc"},
    {57, Category::Sites, "cat_return_main"}, {58, Category::Shops, "cat_restaurant"},
    {59, Category::Quests, "nav_sub"}, {61, Category::Characters, "cat_npc"},
    {62, Category::Sites, "cat_skyplatform"}, {63, Category::Gathering, "cat_collect"},
    {64, Category::Sites, "cat_bonfire"}, {66, Category::Shops, "radar_cat_shops"},
    {67, Category::Sites, "cat_floating_island"}, {68, Category::Gathering, "cat_collect"},
    {69, Category::Gathering, "cat_collect"}, {71, Category::Quests, "nav_main"},
    {72, Category::Quests, "nav_sub"},
};

MapLabel describe(std::uint8_t type)
{
    const auto row = std::lower_bound(std::begin(map_labels), std::end(map_labels), type,
        [](const auto& item, auto key) { return item.type < key; });
    return row != std::end(map_labels) && row->type == type ? *row :
        MapLabel{type, Category::Other, "radar_cat_other"};
}

struct VisibleMarker {
    ObjectRef icon;
    ObjectRef actor;
    WorldPoint position;
    MapLabel label;
    bool navi{};
    bool stateful{};
    std::size_t slot{};
    double distance{};
    std::vector<std::string> drop_names;
    std::string display_name;
    bool actor_shown{};
    std::optional<WorldPoiKind> poi;
    bool rare{};
    std::optional<unsigned> level;
    bool living{};
    bool marked_side{};
};

VisibleMarker poi_marker(const WorldPoi& point, WorldPoint player)
{
    const auto category = poi_categories[static_cast<unsigned>(point.kind)];
    return {.actor = point.actor, .position = point.position, .label = {0, category, point.label_key},
            .stateful = point.stateful, .distance = distance(player, point.position),
            .drop_names = point.drop_names, .display_name = point.label, .actor_shown = point.kind != WorldPoiKind::Exit,
            .poi = point.kind, .rare = point.rare, .level = point.level, .living = point.living};
}

struct DropEntry {
    std::string_view slug;
    std::uint16_t first;
    std::uint8_t count;
};

#include "world_item_drop_ids.inc"

std::span<const std::uint32_t> item_ids(std::string_view slug)
{
    const auto found = std::lower_bound(std::begin(drop_keys), std::end(drop_keys), slug,
        [](const auto& value, const auto key) { return value.slug < key; });
    if (found == std::end(drop_keys) || found->slug != slug) return {};
    return std::span(drop_item_ids).subspan(found->first, found->count);
}

bool item_category(Category category)
{
    return category == Category::Gathering || category == Category::Collectibles ||
           category == Category::Mining || category == Category::Hunt;
}

class UnrealWorldNavigation final : public WorldNavigationSource {
public:
    explicit UnrealWorldNavigation(Unreal421& engine) : engine_(engine), visibility_(engine) {}

    ObjectRef world() const override { return engine_.current_world(); }
    bool in_world(const ObjectRef& object) override
    {
        const auto current = world();
        return current && engine_.world_for(object) == current;
    }

    bool is_a(const ObjectRef& object, std::string_view path) override
    {
        return engine_.live(object) && engine_.is_a(object, engine_.find(path));
    }

    ObjectRef component_owner(const ObjectRef& component) override
    {
        if (!is_a(component, "/Script/Engine.ActorComponent")) return {};
        const auto header = engine_.inspect(component);
        const auto actor = header ? engine_.capture(header->outer) : ObjectRef{};
        return is_a(actor, actor_type) && in_world(actor) ? actor : ObjectRef{};
    }

    std::optional<VisibilityHit> visibility_ray(const ObjectRef& context, WorldPoint from, WorldPoint to,
                                               const ObjectRef& observer) override
    {
        return visibility_.trace(context, from, to, observer);
    }

    ObjectRef lock_on(Ui& ui, const ObjectRef& pawn) override
    {
        const auto owner = engine_.find(character_type);
        if (!in_world(pawn) || !engine_.is_a(pawn, owner)) return {};
        const auto list = engine_.field(owner, "LockonList");
        // The two shipping images register different offsets for these fields.
        if (!list || list->kind != "ObjectProperty" || list->dimension != 1 ||
            list->size != sizeof(std::uintptr_t) || list->offset != (ui.hd() ? 0x6a0 : 0x920)) return {};
        const auto component = ui.child(pawn, "LockonList");
        const auto component_class = engine_.capture(engine_.property_type(*list));
        const auto component_header = engine_.inspect(component);
        if (!component_header || component_header->outer != pawn.address ||
            engine_.name_of(component_class) != "LockonComponent" ||
            !engine_.is_a(component, component_class)) return {};
        const auto entries = engine_.field(component_class, "m_xActors");
        if (!entries || entries->kind != "ArrayProperty" || entries->offset != (ui.hd() ? 0xc8 : 0x100) ||
            entries->size != sizeof(UnrealArray) || entries->dimension != 1) return {};
        const auto item = engine_.inner_property(*entries);
        const auto actor = engine_.find(actor_type);
        if (!item || (item->kind != "ObjectProperty" && item->kind != "WeakObjectProperty") ||
            engine_.capture(engine_.property_type(*item)) != actor) return {};
        std::array<ObjectRef, 1> current{};
        const auto count = references(component, "m_xActors", 0, current);
        if (!count || !*count || *count > 32 || current.front() == pawn || !in_world(current.front()) ||
            !engine_.is_a(current.front(), actor)) return {};
        return current.front();
    }

    std::optional<WorldPoint> vector(const ObjectRef& object, WorldVector kind) override
    {
        struct Method { std::string_view owner, name, result; };
        static constexpr Method methods[]{
            {actor_type, "K2_GetActorLocation", "Vector"},
            {actor_type, "K2_GetActorRotation", "Rotator"},
            {camera_type, "GetCameraRotation", "Rotator"},
            {race_type, "GetPlayerLocation", "Vector"},
            {race_type, "GetNextCheckPointLocation", "Vector"},
        };
        const auto index = static_cast<std::size_t>(kind);
        if (index >= std::size(methods) || !engine_.live(object)) return std::nullopt;
        const auto& method = methods[index];
        auto& getter = getters_[index];
        if (!engine_.live(getter.owner) || !engine_.live(getter.function)) {
            getter = {};
            const auto owner = engine_.find(method.owner);
            const auto field = engine_.field(owner, method.name);
            if (!field || field->kind != "Function") return std::nullopt;
            const auto function = field->descriptor.object;
            const auto header = engine_.inspect(function);
            constexpr auto native = 0x00000400u;
            constexpr auto parameter = 0x80ull;
            constexpr auto return_value = 0x400ull;
            if (!header || header->outer != owner.address || engine_.parameter_size(function) != 12 ||
                !(engine_.function_flags(function).value_or(0) & native)) return std::nullopt;
            bool result{};
            for (const auto& member : engine_.fields(function)) {
                if (!(member.flags & parameter)) continue;
                if (result || !(member.flags & return_value) || member.offset != 0 || member.size != 12 ||
                    member.dimension != 1 || member.kind != "StructProperty" ||
                    engine_.name_of(engine_.capture(engine_.property_type(member))) != method.result)
                    return std::nullopt;
                result = true;
            }
            if (!result) return std::nullopt;
            getter = {owner, function};
        }
        if (!engine_.is_a(object, getter.owner)) return std::nullopt;
        alignas(16) std::array<float, 3> values{};
        if (!engine_.call(object, getter.function, values.data())) return std::nullopt;
        const WorldPoint point{values[0], values[1], values[2]};
        return finite(point) ? std::optional(point) : std::nullopt;
    }

    bool place(const ObjectRef& actor, WorldPoint position, double yaw_degrees) override
    {
        if (!is_a(actor, actor_type) || !in_world(actor) || !finite(position) || !std::isfinite(yaw_degrees))
            return false;
        const auto owner = engine_.find(actor_type);
        alignas(16) std::array<std::uint8_t, 512> parameters{};
        const auto function = [&](std::string_view name) -> ObjectRef {
            constexpr auto native = 0x00000400u;
            const auto field = engine_.field(owner, name);
            if (!field || field->kind != "Function") return {};
            const auto found = field->descriptor.object;
            const auto size = engine_.parameter_size(found);
            return size && *size <= parameters.size() && (engine_.function_flags(found).value_or(0) & native) ?
                found : ObjectRef{};
        };
        const auto offset = [&](const ObjectRef& owner_function, std::string_view name, std::string_view kind,
                                std::uint32_t size, std::string_view type = {}) -> std::optional<std::uint32_t> {
            const auto field = engine_.field(owner_function, name);
            const auto total = engine_.parameter_size(owner_function).value_or(0);
            if (!field || field->kind != kind || field->size != size || field->dimension != 1 ||
                field->offset + size > total) return std::nullopt;
            if (!type.empty() && engine_.name_of(engine_.capture(engine_.property_type(*field))) != type)
                return std::nullopt;
            return field->offset;
        };

        const auto move = function("K2_SetActorLocation");
        const auto at = offset(move, "NewLocation", "StructProperty", 12, "Vector");
        const auto teleport = offset(move, "bTeleport", "BoolProperty", 1);
        if (!move || !at || !teleport || !offset(move, "bSweep", "BoolProperty", 1)) return false;
        const std::array<float, 3> location{static_cast<float>(position.x), static_cast<float>(position.y),
                                            static_cast<float>(position.z)};
        std::memcpy(parameters.data() + *at, location.data(), sizeof(location));
        parameters[*teleport] = 1;
        if (!engine_.call(actor, move, parameters.data())) return false;

        const auto turn = function("K2_SetActorRotation");
        const auto rotation = offset(turn, "NewRotation", "StructProperty", 12, "Rotator");
        if (!turn || !rotation) return true;
        parameters = {};
        const std::array<float, 3> rotator{0.0f, static_cast<float>(yaw_degrees), 0.0f};
        std::memcpy(parameters.data() + *rotation, rotator.data(), sizeof(rotator));
        if (const auto physics = offset(turn, "bTeleportPhysics", "BoolProperty", 1)) parameters[*physics] = 1;
        engine_.call(actor, turn, parameters.data());
        return true;
    }

    void begin_marker_read(Ui& ui) override
    {
        lookup_budget_ = 6;
        const auto table = ui.at_path(ui.root(UiRoot::GameInstance), {"MessageManager", "DataTable"});
        if (table != message_table_) {
            localized_items_.clear();
            message_table_ = table;
        }
    }

    std::vector<std::string> drop_names(Ui& ui, const ObjectRef& actor, bool prey) override
    {
        if (!engine_.live(message_table_)) return {};
        auto component = ui.child(actor, "ItemTableComponent");
        if (!component && prey) component = ui.child(actor, "FieldItemTable");
        if (!engine_.live(component)) return {};
        const auto data = engine_.field(engine_.capture(component.type), "FieldItemDropData");
        if (!data || data->kind != "StructProperty" || data->dimension != 1) return {};
        const auto kind = engine_.capture(engine_.property_type(*data));
        if (!engine_.live(kind)) return {};
        std::vector<std::string> output;
        for (const auto field : {"FixedId", "NormalId"}) {
            const auto property = engine_.field(kind, field);
            if (!property || property->kind != "NameProperty" || property->size != sizeof(NameId) ||
                property->dimension != 1 || property->offset > data->size || property->size > data->size - property->offset)
                continue;
            const auto id = read<NameId>(component.address + data->offset + property->offset);
            if (!id) continue;
            const auto slug = engine_.name(*id);
            for (const auto item : item_ids(slug)) {
                auto found = localized_items_.find(item);
                if (found == localized_items_.end()) {
                    if (!lookup_budget_) continue;
                    --lookup_budget_;
                    const auto name = localized_item(item);
                    if (!name) continue;
                    found = localized_items_.emplace(item, *name).first;
                }
                if (!found->second.empty() && std::find(output.begin(), output.end(), found->second) == output.end())
                    output.push_back(found->second);
            }
        }
        return output;
    }

    std::optional<std::size_t> references(const ObjectRef& owner, std::string_view member,
                                           std::size_t offset, std::span<ObjectRef> output) override
    {
        if (!engine_.live(owner)) return std::nullopt;
        const auto field = engine_.field(engine_.capture(owner.type), member);
        if (!field || !engine_.field_live(field->descriptor)) return std::nullopt;
        auto element = *field;
        auto data = owner.address + field->offset;
        std::size_t size = field->dimension;
        if (field->kind == "ArrayProperty") {
            if (field->size != sizeof(UnrealArray) || field->dimension != 1) return std::nullopt;
            const auto header = read<UnrealArray>(data);
            const auto row = engine_.inner_property(*field);
            if (!header || !row || row->dimension != 1 || header->count < 0 || header->count > header->capacity ||
                (header->count && !header->data)) return std::nullopt;
            element = *row;
            size = static_cast<std::size_t>(header->count);
            data = header->data;
        }
        if (element.size != sizeof(std::uintptr_t) ||
            (element.kind != "ObjectProperty" && element.kind != "WeakObjectProperty"))
            return std::nullopt;
        if (offset >= size) return size;
        const auto count = std::min(size - offset, output.size());
        for (std::size_t i = 0; i < count; ++i) {
            const auto address = data + (offset + i) * element.size;
            if (element.kind == "WeakObjectProperty") {
                const auto weak = read<NameId>(address);
                if (!weak) return std::nullopt;
                if (weak->index >= 0 && weak->number > 0)
                    output[i] = engine_.capture_weak(weak->index, static_cast<std::uint32_t>(weak->number));
            } else {
                const auto pointer = read<std::uintptr_t>(address);
                if (!pointer) return std::nullopt;
                output[i] = engine_.capture(*pointer);
            }
        }
        return size;
    }

    std::optional<MarkerBounds> bounds(const ObjectRef& object, bool collision_only) override
    {
        if (!in_world(object)) return std::nullopt;
        if (!engine_.live(bounds_.base.owner) || !engine_.live(bounds_.base.function)) {
            bounds_ = {};
            const auto actor = engine_.find(actor_type);
            const auto descriptor = engine_.field(actor, "GetActorBounds");
            if (!descriptor || descriptor->kind != "Function") return std::nullopt;
            const auto function = descriptor->descriptor.object;
            const auto entry = engine_.inspect(function);
            const auto size = engine_.parameter_size(function).value_or(0);
            if (!entry || entry->outer != actor.address || size < 25 || size > 32 ||
                !(engine_.function_flags(function).value_or(0) & 0x400)) return std::nullopt;

            BoundsGetter binding{};
            unsigned seen{};
            for (const auto& field : engine_.fields(function)) {
                if (!(field.flags & 0x80)) continue; // CPF_Parm.
                if (field.dimension != 1 || field.offset > size || field.size > size - field.offset ||
                    (field.flags & 0x400)) return std::nullopt;
                const auto id = engine_.field_name(field.descriptor);
                if (!id) return std::nullopt;
                const auto name = engine_.name(*id);
                if (name == "bOnlyCollidingComponents" || name == "bIncludeFromChildActors") {
                    const auto byte = engine_.bool_byte_offset(field);
                    const auto mask = engine_.bool_mask(field);
                    if (field.kind != "BoolProperty" || byte >= field.size || !mask || (field.flags & 0x100))
                        return std::nullopt;
                    if (name == "bOnlyCollidingComponents") {
                        binding.collision = field.offset + byte;
                        binding.mask = mask;
                        seen |= 1;
                    }
                } else if (name == "Origin" || name == "BoxExtent") {
                    if (!(field.flags & 0x100) || field.kind != "StructProperty" || field.size != 12 ||
                        engine_.name_of(engine_.capture(engine_.property_type(field))) != "Vector") return std::nullopt;
                    if (name == "Origin") {
                        binding.origin = field.offset;
                        seen |= 2;
                    } else {
                        binding.extent = field.offset;
                        seen |= 4;
                    }
                } else {
                    return std::nullopt;
                }
            }
            if (seen != 7) return std::nullopt;
            binding.base = {actor, function};
            bounds_ = binding;
        }
        if (!engine_.is_a(object, bounds_.base.owner)) return std::nullopt;
        alignas(16) std::array<std::byte, 32> parameters{};
        if (collision_only) parameters[bounds_.collision] = std::byte{bounds_.mask};
        if (!engine_.call(object, bounds_.base.function, parameters.data())) return std::nullopt;
        const auto read_vector = [&](std::uint32_t offset) {
            std::array<float, 3> result{};
            std::memcpy(result.data(), parameters.data() + offset, sizeof(result));
            return WorldPoint{result[0], result[1], result[2]};
        };
        const MarkerBounds result{read_vector(bounds_.origin), read_vector(bounds_.extent)};
        const auto& extent = result.half_extent;
        return finite(result.center) && finite(extent) && extent.x > 0 && extent.y > 0 && extent.z > 0
            ? std::optional(result) : std::nullopt;
    }

private:
    struct Getter { ObjectRef owner, function; };
    struct BoundsGetter {
        Getter base;
        std::uint32_t origin{}, extent{}, collision{};
        std::uint8_t mask{};
    };
    struct MessageGetter {
        Getter base;
        ObjectRef receiver;
        std::uint32_t input{}, result{};
    };

    std::optional<std::string> localized_item(std::uint32_t item)
    {
        if (!engine_.allocator_ready()) return std::nullopt;
        if (!engine_.live(message_.base.owner) || !engine_.live(message_.base.function) || !engine_.live(message_.receiver)) {
            message_ = {};
            const auto owner = engine_.find("/Script/AT.EventBlueprintFunctionLibrary");
            const auto receiver = engine_.find("/Script/AT.Default__EventBlueprintFunctionLibrary");
            const auto method = engine_.field(owner, "GetMessageFromID");
            if (!method || method->kind != "Function" || !engine_.is_a(receiver, owner)) return std::nullopt;
            const auto function = method->descriptor.object;
            const auto header = engine_.inspect(function);
            constexpr std::uint32_t static_native = 0x2400;
            constexpr auto parameter_bytes = 2 * sizeof(UnrealArray);
            if (!header || header->outer != owner.address || engine_.parameter_size(function) != parameter_bytes ||
                (engine_.function_flags(function).value_or(0) & static_native) != static_native)
                return std::nullopt;
            std::optional<std::uint32_t> input, result;
            for (const auto& field : engine_.fields(function)) {
                if (!(field.flags & 0x80)) continue;
                if (field.kind != "StrProperty" || field.size != sizeof(UnrealArray) || field.dimension != 1 ||
                    (field.offset != 0 && field.offset != sizeof(UnrealArray))) return std::nullopt;
                if (field.flags & 0x400) {
                    if (result) return std::nullopt;
                    result = field.offset;
                } else {
                    if (input || ((field.flags & 0x100) && !(field.flags & 0x2))) return std::nullopt;
                    input = field.offset;
                }
            }
            if (!input || !result || input == result) return std::nullopt;
            message_ = {{owner, function}, receiver, *input, *result};
        }

        const auto key = L"Item_" + std::to_wstring(item) + L"_Name";
        const auto count = key.size() + 1;
        const auto bytes = count * sizeof(wchar_t);
        const auto input = engine_.allocate(bytes, alignof(wchar_t));
        if (!input) return std::nullopt;
        struct StringLifetime {
            Unreal421& engine;
            std::uintptr_t input, result{};
            ~StringLifetime() { if (result != input) engine.release(result); engine.release(input); }
        } release{engine_, input};
        std::memcpy(reinterpret_cast<void*>(input), key.c_str(), bytes);
        const UnrealArray parameter{input, static_cast<std::int32_t>(count), static_cast<std::int32_t>(count)};
        alignas(16) std::array<std::byte, 2 * sizeof(UnrealArray)> scratch{};
        std::memcpy(scratch.data() + message_.input, &parameter, sizeof(parameter));
        if (!engine_.call(message_.receiver, message_.base.function, scratch.data())) return std::nullopt;
        UnrealArray displayed{};
        std::memcpy(&displayed, scratch.data() + message_.result, sizeof(displayed));
        release.result = displayed.data;
        if (!displayed.data && !displayed.count) return std::string{};
        if (displayed.count <= 0 || displayed.count > 256 || displayed.count > displayed.capacity)
            return std::nullopt;
        const auto text = engine_.string_at(reinterpret_cast<std::uintptr_t>(scratch.data() + message_.result));
        return speak_text(text);
    }

    Unreal421& engine_;
    NativeVisibilityRay visibility_;
    std::array<Getter, 5> getters_;
    BoundsGetter bounds_;
    MessageGetter message_;
    ObjectRef message_table_;
    std::unordered_map<std::uint32_t, std::string> localized_items_;
    unsigned lookup_budget_{};
};

std::optional<PlanarHeading> heading(WorldNavigationSource& source, const ObjectRef& object, WorldVector kind)
{
    if (!source.in_world(object)) return std::nullopt;
    const auto rotator = source.vector(object, kind);
    return rotator ? heading_from_yaw(rotator->y) : std::nullopt;
}

bool nonzero(const std::optional<WorldPoint>& point)
{
    return point && finite(*point) && (point->x != 0.0 || point->y != 0.0 || point->z != 0.0);
}

std::uint8_t navi_icon_type(Ui& ui, const ObjectRef& icon)
{
    const auto view = ui.child(icon, "WL_NaviIconSw");
    if (!ui.rendered(view)) return 0;
    for (const auto name : {"WL_NaviIconSwitcher", "WL_NaviBaseSwitcher"}) {
        const auto active = ui.integer(ui.child(view, name), "ActiveWidgetIndex");
        if (active == 1) return 24;
        if (active == 2) return 26;
        if (active == 3) return 59;
    }
    return 0;
}

std::optional<VisibleMarker> read_marker(WorldNavigationSource& source, Ui& ui, const ObjectRef& map,
                                         const ObjectRef& icon, bool navi)
{
    if (!source.is_a(icon, navi ? navi_type : icon_type)) return std::nullopt;
    const auto owner = ui.child(icon, "WL_Owner");
    if (owner != map && (!navi || owner)) return std::nullopt;
    ObjectRef target;
    MapLabel label{};
    bool marked_side = false;
    if (navi) {
        if (ui.raw<std::uint8_t>(icon, 0x88) != 1) return std::nullopt;
        target = ui.child(icon, "TargetActor");
        if (!target) return std::nullopt;
        const auto inner = ui.child(icon, "WL_QuestIconSw");
        const auto outer = ui.child(icon, "WL_NaviIconSw");
        const bool inner_owned = source.is_a(inner, switch_type) && ui.child(inner, "Target") == target;
        const bool inner_shown = inner_owned && ui.rendered(inner);
        const bool outer_shown = ui.rendered(outer);
        if (!inner_shown && !outer_shown && !ui.rendered(ui.child(icon, "WL_Icon_ImgSw"))) return std::nullopt;
        const auto inner_type = inner_owned ? ui.raw<std::uint8_t>(inner, ui.hd() ? 0x3d0 : 0x398) : std::nullopt;
        const auto type = inner_type && (*inner_type == 24 || *inner_type == 26 || *inner_type == 29 ||
                          *inner_type == 59 || *inner_type == 71 || *inner_type == 72)
            ? *inner_type : navi_icon_type(ui, icon);
        label = type ? describe(type) : MapLabel{0, Category::Quests, "nav_other"};
        // The game shows this progress glyph for the objective it is tracking.
        // The inner switch's actor must still match the slot after a phase change.
        marked_side = inner_owned && label.key == "nav_sub" &&
            ((inner_shown && ui.rendered(ui.child(inner, "WL_Prgrs_Navi"))) ||
             (outer_shown && ui.rendered(ui.child(outer, "WL_Navi_Prgrs_Mark"))));
    } else {
        // Release clears the owned placement. SetShown only clips its minimap drawing.
        if (ui.raw<std::uint8_t>(icon, 0x88) != 1) return std::nullopt;
        const auto image = ui.child(icon, "WL_Icon_ImgSw");
        if (!source.is_a(image, switch_type)) return std::nullopt;
        const auto type = ui.raw<std::uint8_t>(image, ui.hd() ? 0x3d0 : 0x398);
        if (!type || !*type || *type > 72) return std::nullopt;
        label = describe(*type);
        // Dragon Ball placements also appear on the full area map, regardless of range.
        if (label.category != Category::DragonBalls &&
            (ui.raw<std::uint8_t>(icon, 0x89) != 1 || !ui.rendered(image))) return std::nullopt;
        target = ui.child(icon, "TargetActor");
    }
    if (!source.in_world(target)) return std::nullopt;
    if ((label.type == 50 || label.type == 52) &&
        source.is_a(ui.child(target, "AttributeComponent"), atrocious_type)) {
        label.category = Category::Villainous;
        label.key = "cat_villainous";
    }
    // Quest/hostile event markers can designate an invisible trigger volume.
    const auto hidden = ui.integer(target, "bHidden");
    if (label.category == Category::DragonBalls && hidden != 0) return std::nullopt;
    if (hidden == 1 && label.category != Category::Quests &&
        label.category != Category::Villainous && label.category != Category::Enemies) return std::nullopt;
    const auto state = ui.integer(target, "InteractState");
    if (state == 11 || ui.integer(target, "TreasureState") == 11) return std::nullopt;
    auto approach = target;
    if (source.is_a(target, fishing_area_type)) {
        approach = ui.child(target, "FishingStartPoint");
        if (!source.is_a(approach, "/Script/AT.FishingStartPoint") || !source.in_world(approach))
            return std::nullopt;
    }
    const auto location = source.vector(approach, WorldVector::ActorLocation);
    if (!location || !finite(*location)) return std::nullopt;
    return VisibleMarker{.icon = icon, .actor = target, .position = *location, .label = label,
                         .navi = navi, .stateful = state.has_value(), .actor_shown = hidden == 0,
                         .marked_side = marked_side};
}

struct NativeInteraction {
    ObjectRef selection;
    std::string_view member;
    std::array<std::string_view, 2> managers;
    std::optional<WorldPoint> stand;
};

NativeInteraction interaction_for(WorldNavigationSource& source, Ui& ui, const VisibleMarker& marker)
{
    if (!marker.actor_shown) return {};
    for (const auto member : {"NpcTalkComponent", "NPCTALK"}) {
        const auto talk = ui.child(marker.actor, member);
        if (!source.is_a(talk, "/Script/AT.NpcTalkComponent") || source.component_owner(talk) != marker.actor)
            continue;
        const auto id = ui.property_text(talk, "m_talkParamId");
        if (id.empty() || id == "None") continue;
        const auto point = ui.child(talk, "TalkTargetPointPlayer");
        return {talk, "TalkTarget", {"NpcTalkManager"}, source.in_world(point) ?
            source.vector(point, WorldVector::ActorLocation) : std::nullopt};
    }
    if (source.is_a(marker.actor, "/Script/AT.AccessPointBase"))
        return {marker.actor, "TargetExaminedAccessPoint", {"TreasureManager", "PlacementObjectInfoManager"}};
    if (source.is_a(marker.actor, fishing_area_type))
        return {marker.actor, "CurrentFishingArea", {"FishingManager"}};
    return {};
}

bool current_action(WorldNavigationSource& source, Ui& ui, const NativeInteraction& interaction,
                    const VisibleMarker& marker, const ObjectRef& pawn, WorldPoint player)
{
    if (!interaction.selection || distance(player, marker.position) > 240.0) return false;
    const auto popup = ui.child(ui.root(UiRoot::Field), "ActionPopUp");
    const auto text = ui.at_path(popup, {"CoreAction", "ActionTxtMain"});
    if (!ui.rendered(popup) || !ui.rendered(text) || ui.text(text).empty()) return false;
    for (const auto type : interaction.managers) {
        if (type.empty()) continue;
        for (const auto& manager : ui.instances(type)) {
            if (!source.in_world(manager) || ui.child(manager, interaction.member) != interaction.selection)
                continue;
            if (distance(player, marker.position) < 1.0) return true;
            const auto sightline = source.visibility_ray(marker.actor, player, marker.position, pawn);
            return sightline && !sightline->blocking;
        }
    }
    return false;
}

FieldTargetKind approach_kind(const VisibleMarker& marker, bool manual, bool interaction) noexcept
{
    const auto group = marker.label.category;
    if (interaction) return FieldTargetKind::Interaction;
    if (group == Category::Quests) return FieldTargetKind::QuestMarker;
    // Only a live animal is stalked. A hunting ground (its field icon or minimap marker) is
    // an area: route to it and announce arrival, then the animals in it become targets.
    if (group == Category::Hunt && marker.living) return FieldTargetKind::Hunt;
    // A fish school (the birds circle above it) is a volume of water, not a spot to stand on.
    if ((group == Category::Gathering || group == Category::Hunt || marker.label.key == "cat_fish_school") &&
        !marker.stateful)
        return FieldTargetKind::GatheringArea;
    if (manual && (group == Category::Collectibles || group == Category::Medals || group == Category::DragonBalls ||
                   ((group == Category::Gathering || group == Category::Mining) && marker.stateful)))
        return FieldTargetKind::Pickup;
    return FieldTargetKind::Destination;
}

// The animals a quest row can ask for, as the game writes them (QuestHuntingConditionParam names the
// row by message id), and their E_ANIMAL_TYPE. The English text stands in without a message reader.
struct HuntedAnimal {
    std::string_view message, english, species;
};

constexpr HuntedAnimal hunted_animals[]{
    {"Npc_ex80", "Deer", "animal_type_2"},
    {"Npc_ex06", "Dinosaur", "animal_type_6"},
};

// A target being followed is left for another of its kind only when that one is clearly nearer.
bool clearly_nearer(double candidate, double followed) noexcept
{
    return candidate < followed * 0.7 - 500.0;
}

RadarFocus describe_marker(const VisibleMarker& marker, WorldPoint player, std::optional<PlanarHeading> camera)
{
    const auto difference = marker.position.z - player.z;
    const auto band = difference > 150 ? HeightBand::Above : (difference < -150 ? HeightBand::Below : HeightBand::Level);
    auto label = marker.label.key;
    if (marker.label.type == 72) label = marker.marked_side ? "nav_tracked_side_area" : "nav_side_area";
    else if (marker.marked_side) label = "nav_tracked_side";
    return {.identity = marker.actor.generation, .category_key = category_keys[static_cast<unsigned>(marker.label.category)],
            .label_key = label,
            .position = {rounded_meters(distance(player, marker.position)), band, rounded_meters(std::abs(difference)),
                         relative_direction(player, marker.position, camera)},
            .resolved_label = marker.display_name, .rare = marker.rare, .level = marker.level};
}

int quest_priority(const VisibleMarker& marker)
{
    if (marker.label.category != Category::Quests) return 0;
    const auto rank = marker.label.key == "nav_main" ? 3 : (marker.label.key == "nav_sub" ? 2 : 1);
    return marker.navi ? 3 + rank : rank;
}

std::optional<QuestKind> quest_class(const VisibleMarker& marker)
{
    if (marker.label.key == "nav_main") return QuestKind::Main;
    if (marker.label.key == "nav_sub") return QuestKind::Sub;
    return std::nullopt;
}

GuidanceSound explore_sound(const VisibleMarker& marker)
{
    const auto group = marker.label.category;
    return group == Category::Enemies || group == Category::Villainous || group == Category::Drones ?
        GuidanceSound::Enemy : GuidanceSound::Item;
}

}

struct WorldNavigation::Impl {
    explicit Impl(Unreal421& engine)
        : owned_source(std::make_unique<UnrealWorldNavigation>(engine)), source(*owned_source),
          poi(engine), terrain(std::make_unique<TerrainRoute>(engine)) {}
    Impl(WorldNavigationSource& value, TerrainSource* terrain_source) : source(value)
    {
        if (terrain_source) terrain = std::make_unique<TerrainRoute>(*terrain_source);
    }

    std::unique_ptr<WorldNavigationSource> owned_source;
    WorldNavigationSource& source;
    WorldPoiObservation poi;
    FieldGuidance field;
    RaceGuidance race;
    std::unique_ptr<TerrainRoute> terrain;
    bool route_enabled{true}, route_live{}, route_around{}, route_leaving{}, route_use_orbs{};
    std::optional<TerrainStatus> route_status;
    std::uint64_t route_target{};
    std::optional<WorldPoint> hunt_route_goal;
    std::optional<GuidanceTime> route_waiting_since, route_failure_at;
    bool route_wait_announced{};
    bool route_orbs_unavailable{};
    ObjectRef world;
    ObjectRef map;
    ObjectRef player_actor;
    ObjectRef quest_manager;
    std::optional<WorldPoint> player;
    std::optional<PlanarHeading> camera;
    std::optional<VisibleMarker> manual;
    std::optional<VisibleMarker> prior_manual;
    std::optional<VisibleMarker> sweep_wait;
    std::optional<Category> sweep_next;
    std::unordered_set<std::uint64_t> sweep_seen;
    bool manual_present{}, sweep_paused{}, sweep_present{};
    std::optional<RadarFocus> tracked;
    std::optional<RaceStatusReading> race_status;
    std::vector<VisibleMarker> building;
    std::vector<VisibleMarker> markers;
    std::vector<VisibleMarker> catalog;
    std::uint64_t poi_revision{};
    bool catalog_dirty{};
    std::vector<VisibleMarker> menu;
    std::optional<RadarFocus> focus;
    std::size_t bank{}, offset{}, selection{};
    bool scanning{}, readable{}, ready{}, icons_readable{};
    std::optional<GuidanceTime> refresh;
    bool field_open{}, opened{}, opened_by_pad{}, draining{};
    std::optional<GuidanceTime> first_tap, open_requested, drain_until;
    bool request_pad{}, moved_in_menu{};
    std::uint16_t drain_buttons{};
    bool enabled{true}, suppress_auto{}, exploring{};
    std::uint64_t announced{}, explored{};
    std::vector<std::uint64_t> searched_areas; // hunting areas reached, oldest first
    std::optional<QuestKind> quest_focus;
    std::optional<GuidanceTime> side_missing_since;
    bool side_missing_announced{};
    // A quest row locked from the picker follows that quest into its next phase: the phase's
    // marker is a new actor, so the lock remembers the quest's kind and its event level.
    std::optional<QuestKind> manual_quest;
    std::string manual_quest_level;
    std::optional<GuidanceTime> manual_lost_at;
    std::optional<GuidanceTime> preempt_until;
    // The quest objective auto-tracking last resolved, kept through a short gap in its icon.
    struct HeldQuest {
        VisibleMarker marker;
        QuestKind kind{};
        GuidanceTime seen;
    };
    std::optional<HeldQuest> held_quest;
    // The quest animal or item last followed, kept the same way.
    struct HeldTarget {
        VisibleMarker marker;
        GuidanceTime seen;
    };
    std::optional<HeldTarget> held_animal, held_item;
    std::optional<GuidanceTime> side_mark_since;
    std::optional<std::string> held_side_key;
    std::size_t companion_index{};
    std::optional<GuidanceTime> focus_ping, nearest_ping;
    std::optional<GuidanceTime> next_lock, next_enemy, enemy_at, stealth_at;
    std::uint64_t aimed{}, enemy{}, stealth_actor{};
    double enemy_range{};
    std::string_view stealth_zone;
    ObjectRef trigger_actor;
    WorldPoint trigger_position;
    std::optional<MarkerBounds> trigger_bounds;

    struct RingPlacement { ObjectRef actor; RaceRing ring; };
    struct ArrowPlacement { ObjectRef actor; RaceWaypoint point; };
    ObjectRef course_host;
    std::optional<GuidanceTime> course_retry;
    std::vector<ObjectRef> ring_work, arrow_work;
    std::size_t next_ring{}, next_arrow{};
    unsigned ring_attempts{}, arrow_attempts{};
    std::vector<RingPlacement> ring_placements;
    std::vector<ArrowPlacement> arrow_placements;
    std::vector<RaceRing> visible_rings;
    std::vector<RaceWaypoint> group_arrows;
    std::vector<std::uint64_t> arrow_identities;

    void close_picker()
    {
        opened = opened_by_pad = draining = request_pad = moved_in_menu = false;
        first_tap.reset();
        open_requested.reset();
        drain_until.reset();
        menu.clear();
        focus.reset();
    }

    void clear_sweep()
    {
        sweep_wait.reset();
        sweep_next.reset();
        sweep_seen.clear();
        sweep_paused = sweep_present = false;
    }

    void close_field(bool forget_selection)
    {
        if (field_open || map) poi.reset();
        field_open = scanning = readable = ready = false;
        map = {};
        player_actor = {};
        trigger_actor = {};
        trigger_bounds.reset();
        side_missing_since.reset();
        side_missing_announced = false;
        player.reset();
        camera.reset();
        manual_present = sweep_present = false;
        drop_held_quest();
        held_animal.reset();
        held_item.reset();
        if (forget_selection) {
            manual.reset();
            prior_manual.reset();
            clear_sweep();
            companion_index = 0;
            preempt_until.reset();
            searched_areas.clear();
        }
        tracked.reset();
        announced = explored = 0;
        nearest_ping.reset();
        focus_ping.reset();
        refresh.reset();
        building.clear();
        markers.clear();
        catalog.clear();
        catalog_dirty = true;
        next_lock.reset();
        next_enemy.reset();
        aimed = enemy = stealth_actor = 0;
        stealth_zone = {};
        if (forget_selection) {
            enemy_at.reset();
            stealth_at.reset();
        }
        close_picker();
    }

    std::optional<MarkerBounds> quest_bounds(const VisibleMarker& marker)
    {
        if (marker.label.category != Category::Quests || !source.is_a(marker.actor, trigger_type))
            return std::nullopt;
        if (marker.actor != trigger_actor || distance(trigger_position, marker.position) > 20.0) {
            trigger_actor = marker.actor;
            trigger_position = marker.position;
            trigger_bounds = source.bounds(marker.actor, true);
        }
        return trigger_bounds;
    }

    std::optional<std::string> side_quest_key(Ui& ui)
    {
        const auto mode = ui.child(world, "AuthorityGameMode");
        if (!source.is_a(mode, "/Script/AT.ATGameMode") || !source.in_world(mode)) return std::nullopt;
        // A component of the game mode that no member of it points to (verified live, HD 2026-12-10).
        const auto owned = [&](const ObjectRef& manager) {
            return source.is_a(manager, "/Script/AT.QuestManager") && source.component_owner(manager) == mode;
        };
        if (!owned(quest_manager)) {
            quest_manager = {};
            for (const auto& manager : ui.instances("QuestManager"))
                if (owned(manager)) quest_manager = manager;
            if (!quest_manager) return std::nullopt;
        }
        auto id = ui.property_text(quest_manager, "NavigatedSubQuestId");
        if (id.empty()) return std::nullopt;
        return id == "None" ? std::optional(std::string{}) : std::optional(std::move(id));
    }

    static std::string event_level(Ui& ui, const ObjectRef& actor)
    {
        auto path = ui.path(actor);
        const auto end = path.find(":PersistentLevel");
        return end == std::string::npos ? std::string{} : path.substr(0, end);
    }

    void lock_quest(Ui& ui)
    {
        manual_lost_at.reset();
        manual_quest = manual && manual->label.category == Category::Quests ? quest_class(*manual) : std::nullopt;
        manual_quest_level = manual_quest ? event_level(ui, manual->actor) : std::string{};
        if (manual_quest) quest_focus = manual_quest;
    }

    // The next phase of the locked quest: same kind, preferring the same event level, then the
    // objective the game itself marks, then the nearest.
    std::optional<VisibleMarker> quest_successor(Ui& ui)
    {
        const VisibleMarker* best{};
        int best_rank = -1;
        for (const auto& marker : markers) {
            if (marker.label.category != Category::Quests || quest_class(marker) != manual_quest) continue;
            if (manual && marker.actor == manual->actor) continue;
            const int rank = (!manual_quest_level.empty() && event_level(ui, marker.actor) == manual_quest_level ? 2 : 0) +
                (marker.marked_side ? 1 : 0);
            if (rank > best_rank || (rank == best_rank && marker.distance < best->distance)) {
                best = &marker;
                best_rank = rank;
            }
        }
        return best ? revalidate(ui, *best) : std::nullopt;
    }

    std::optional<VisibleMarker> marked_side_quest(Ui& ui)
    {
        std::array<ObjectRef, 10> slots{};
        const auto count = source.references(map, marker_lists.front(), 0, slots);
        if (!count || *count > slots.size()) return std::nullopt;
        std::optional<VisibleMarker> selected;
        for (std::size_t i = 0; i < *count; ++i) {
            const auto& icon = slots[i];
            if (!icon) continue;
            const auto inner = ui.child(icon, "WL_QuestIconSw");
            const auto outer = ui.child(icon, "WL_NaviIconSw");
            if (!ui.rendered(ui.child(inner, "WL_Prgrs_Navi")) &&
                !ui.rendered(ui.child(outer, "WL_Navi_Prgrs_Mark"))) continue;
            auto proof = read_marker(source, ui, map, icon, true);
            if (!proof || !proof->marked_side) continue;
            if (selected && proof->actor != selected->actor) return std::nullopt;
            proof->slot = i;
            selected = std::move(proof);
        }
        return selected;
    }

    void drop_held_quest()
    {
        held_quest.reset();
        side_mark_since.reset();
    }

    // The held objective, when it is of this kind, recent, and its actor is still in the world.
    std::optional<VisibleMarker> held(QuestKind kind, GuidanceTime now)
    {
        if (!held_quest || held_quest->kind != kind || now - held_quest->seen >= quest_hold ||
            !source.in_world(held_quest->marker.actor)) return std::nullopt;
        if (const auto at = source.vector(held_quest->marker.actor, WorldVector::ActorLocation); at && finite(*at))
            held_quest->marker.position = *at;
        return held_quest->marker;
    }

    void reset_course()
    {
        course_host = {};
        course_retry.reset();
        ring_work.clear();
        arrow_work.clear();
        next_ring = next_arrow = 0;
        ring_attempts = arrow_attempts = 0;
        ring_placements.clear();
        arrow_placements.clear();
        visible_rings.clear();
        group_arrows.clear();
        arrow_identities.clear();
    }

    void course_geometry(Ui& ui, const ObjectRef& host, RaceObservation& observation)
    {
        if (host != course_host) {
            reset_course();
            course_host = host;
        }
        // The indexed classes are sampled once per load attempt. Work on the
        // returned handles is sliced across the race's ordinary updates.
        if ((!course_retry || observation.now >= *course_retry) &&
            next_ring == ring_work.size() && next_arrow == arrow_work.size() &&
            ((ring_placements.empty() && ring_attempts < 10) || (arrow_placements.empty() && arrow_attempts < 5))) {
            course_retry = observation.now + 3s;
            if (ring_placements.empty() && ring_attempts < 10) {
                ++ring_attempts;
                ring_work = ui.instances("BoostPointActor");
                if (ring_work.empty()) ring_work = ui.instances("BP_BoostPoint_C");
                if (ring_work.size() > 256) ring_work.resize(256);
                next_ring = 0;
            }
            if (arrow_placements.empty() && arrow_attempts < 5) {
                ++arrow_attempts;
                arrow_work = ui.instances("StaticMeshActor");
                next_arrow = 0;
            }
        }
        const auto is_visible = [&](const ObjectRef& actor) {
            return source.in_world(actor) && ui.integer(actor, "bHidden") == 0;
        };
        const auto ring_stop = std::min(next_ring + 4, ring_work.size());
        for (; next_ring < ring_stop; ++next_ring) {
            const auto& actor = ring_work[next_ring];
            if (!is_visible(actor)) continue;
            const auto position = source.vector(actor, WorldVector::ActorLocation);
            if (!position || !finite(*position)) continue;
            RaceRing ring{actor.generation, *position};
            if (const auto bounds = source.bounds(actor, false)) {
                const auto& extent = bounds->half_extent;
                if (extent.x > 0 && extent.y > 0) ring.radius = 0.7 * std::min(extent.x, extent.y);
                if (extent.z > 0) ring.half_height = extent.z;
            }
            const WorldPoint from{position->x, position->y, position->z - 150.0};
            const WorldPoint to{position->x, position->y, position->z - 8000.0};
            if (const auto floor = source.visibility_ray(actor, from, to);
                floor && floor->blocking && floor->normal_z > 0.7 && floor->distance >= 0 && floor->distance <= 7850.0)
                ring.ground_height = from.z - floor->distance;
            ring_placements.push_back({actor, ring});
        }
        const auto arrow_stop = std::min(next_arrow + 48, arrow_work.size());
        for (; next_arrow < arrow_stop; ++next_arrow) {
            const auto& actor = arrow_work[next_arrow];
            if (ui.name(actor).find("racing_Arrow") == std::string::npos || !is_visible(actor)) continue;
            const auto position = source.vector(actor, WorldVector::ActorLocation);
            if (position && finite(*position) && arrow_placements.size() < 256)
                arrow_placements.push_back({actor, {actor.generation, *position}});
        }
        visible_rings.clear();
        for (const auto& ring : ring_placements) {
            if (is_visible(ring.actor)) visible_rings.push_back(ring.ring);
        }
        observation.visible_rings = visible_rings;
        std::vector<RaceWaypoint> arrows;
        std::vector<std::uint64_t> identities;
        for (const auto& arrow : arrow_placements) {
            if (!is_visible(arrow.actor)) continue;
            arrows.push_back(arrow.point);
            identities.push_back(arrow.point.identity);
        }
        if (identities != arrow_identities) {
            arrow_identities = std::move(identities);
            group_arrows = group_race_arrows(arrows);
        }
        observation.visible_waypoints = group_arrows;
    }

    std::optional<RaceObstacle> obstacle_fan(const ObjectRef& context, WorldPoint position,
                                              std::optional<PlanarHeading> heading)
    {
        if (!context || !heading) return std::nullopt;
        const auto heading_size = std::hypot(heading->x, heading->y);
        if (!std::isfinite(heading_size) || heading_size < 0.000001) return std::nullopt;
        const auto nx = heading->x / heading_size, ny = heading->y / heading_size;
        const auto reach = std::clamp(race.ground_speed() * 1.6, 1500.0, 4500.0);
        constexpr std::array angles{0.0, -25.0, 25.0};
        std::optional<RaceObstacle> nearest;
        for (const auto degrees : angles) {
            const auto angle = degrees * std::numbers::pi / 180.0;
            const auto cosine = std::cos(angle), sine = std::sin(angle);
            const auto x = nx * cosine - ny * sine, y = nx * sine + ny * cosine;
            const auto scale = degrees == 0.0 ? 1.0 : 0.7;
            const auto length = scale * reach;
            const WorldPoint from{position.x + x * 300.0, position.y + y * 300.0, position.z + 50.0};
            const WorldPoint to{from.x + x * length, from.y + y * length, from.z};
            const auto contact = source.visibility_ray(context, from, to);
            if (!contact) return std::nullopt;
            if (contact->blocking && contact->distance >= 0 && contact->distance <= length && contact->normal_z <= 0.7) {
                const auto range = contact->distance + 300.0;
                if (!nearest || range < nearest->distance)
                    nearest = RaceObstacle{static_cast<float>(sine), range};
            }
        }
        return nearest;
    }

    void release_route()
    {
        if (route_live) terrain->reset();
        route_live = route_around = route_leaving = route_orbs_unavailable = false;
        route_status.reset();
        route_target = 0;
        hunt_route_goal.reset();
        route_waiting_since.reset();
        route_failure_at.reset();
        route_wait_announced = false;
    }

    void update_route(const VisibleMarker* target, const NativeInteraction& interaction, bool walk_to_hunt,
                      WorldNavigationResponse& output, FieldObservation& guidance)
    {
        if (!route_enabled || !terrain || !target || opened || guidance.interaction_ready ||
            target->label.category == Category::Enemies ||
            (target->label.category == Category::Hunt && target->living && !walk_to_hunt)) {
            release_route();
            return;
        }
        if (route_target != target->actor.generation) {
            release_route();
            route_target = target->actor.generation;
        }
        route_live = true;
        auto goal = guidance.target && guidance.target->bounds ? guidance.target->bounds->center : target->position;
        if (walk_to_hunt) {
            // Keep a checked corridor while the same visible animal shifts
            // slightly. Its current position still controls aim and distance.
            if (!hunt_route_goal || distance(*hunt_route_goal, goal) >= hunt_route_replan_distance)
                hunt_route_goal = goal;
            goal = *hunt_route_goal;
        }
        const bool ground_approach = guidance.target && (guidance.target->kind == FieldTargetKind::Pickup ||
            interaction.selection || guidance.target->bounds);
        auto result = terrain->update({true, world, player_actor, route_target, goal, guidance.now, route_use_orbs,
                                       ground_approach, interaction.selection ? target->actor : ObjectRef{},
                                       interaction.stand});
        if (result.status == TerrainStatus::Route) guidance.waypoint = result.waypoint;
        // Hold the beacon only while a route is genuinely being worked out, and not for long. A
        // failed check (Fallback) used to silence it outright, so the player lost the target
        // with no way on (HD play session 2026-12-05): with no checked leg, aim at the target.
        // 0.8 s: long enough for a typical bounded search, short enough that a walking player
        // does not lose the beacon for a stride or two.
        const bool planning_long = result.status == TerrainStatus::Planning && route_waiting_since &&
            guidance.now - *route_waiting_since >= 800ms;
        guidance.pause_steering = !guidance.waypoint &&
            (result.status == TerrainStatus::Advance ||
             (result.status == TerrainStatus::Planning && !planning_long));
        guidance.flight_waypoint = guidance.waypoint && result.movement == TerrainMovement::Flying;
        guidance.allow_proximity_arrival = result.goal_leg_clear;
        if (result.at_interaction_stop) {
            guidance.face_interaction = true;
            guidance.pause_steering = false;
        }
        const bool change = route_status != result.status;
        if (result.status != TerrainStatus::Planning) route_waiting_since.reset();
        else if (!route_waiting_since) route_waiting_since = guidance.now;
        const bool announce_wait = route_waiting_since && !route_wait_announced &&
            guidance.now - *route_waiting_since >= 700ms;
        const bool announce_failure = change && result.status == TerrainStatus::Fallback &&
            (!route_failure_at || guidance.now - *route_failure_at >= 5s);
        if (announce_wait) route_wait_announced = true;
        if (announce_failure) route_failure_at = guidance.now;
        const auto orbs_unavailable = !result.orb_unavailable.empty();
        output.announce_terrain = announce_wait || announce_failure ||
                                  (result.around && !route_around) || (result.leaving && !route_leaving) || result.orb_event != OrbRouteEvent::None ||
                                  (orbs_unavailable && !route_orbs_unavailable);
        route_status = result.status;
        route_around = result.around;
        // A way out that has to be looked for again is still the same way out.
        route_leaving = result.leaving || (route_leaving && result.status != TerrainStatus::Advance &&
                                           !guidance.waypoint);
        route_orbs_unavailable = orbs_unavailable;
        output.terrain = result;
    }

    void refresh_markers(Ui& ui, GuidanceTime now)
    {
        if (!scanning) {
            if (refresh && now < *refresh) return;
            scanning = true;
            readable = false;
            icons_readable = false;
            bank = offset = 0;
            building.clear();
        }
        auto remaining = marker_batch_size;
        while (bank < marker_lists.size() && remaining) {
            std::array<ObjectRef, marker_batch_size> slots{};
            const auto total = source.references(map, marker_lists[bank], offset,
                                                 std::span(slots).first(remaining));
            if (!total || *total > max_marker_slots) {
                if (bank == 1) icons_readable = false;
                std::erase_if(building, [this](const auto& marker) { return marker.navi == (bank == 0); });
                ++bank;
                offset = 0;
                continue;
            }
            readable = true;
            if (bank == 1) icons_readable = true;
            const auto count = std::min(remaining, *total - std::min(offset, *total));
            for (std::size_t i = 0; i < count; ++i) {
                auto marker = read_marker(source, ui, map, slots[i], bank == 0);
                if (!marker) continue;
                const auto duplicate = std::find_if(building.begin(), building.end(), [&](const auto& entry) {
                    return entry.actor == marker->actor && entry.label.category == marker->label.category;
                });
                if (duplicate != building.end()) continue;
                marker->slot = offset + i;
                marker->distance = distance(*player, marker->position);
                if (!std::isfinite(marker->distance)) continue;
                if (item_category(marker->label.category)) {
                    marker->drop_names = source.drop_names(ui, marker->actor, marker->label.category == Category::Hunt);
                    const auto names = marker->label.category == Category::Mining ? 4u : 1u;
                    for (const auto& name : std::span(marker->drop_names).first(std::min<std::size_t>(names, marker->drop_names.size()))) {
                        if (!marker->display_name.empty()) marker->display_name += ", ";
                        marker->display_name += name;
                    }
                }
                if (marker->display_name.empty() &&
                    (marker->label.category == Category::Sites || marker->label.category == Category::Collectibles))
                    marker->display_name = speak_text(ui.property_text(marker->actor, "ActionName"));
                building.push_back(std::move(*marker));
            }
            remaining -= count;
            offset += count;
            if (offset >= *total) {
                ++bank;
                offset = 0;
            }
        }
        if (bank < marker_lists.size()) return;
        markers.swap(building);
        building.clear();
        scanning = false;
        ready = readable;
        refresh = now + 1200ms;
        catalog_dirty = true;
    }

    std::span<const WorldPoi> update_catalog(Ui& ui, GuidanceTime now)
    {
        const auto points = poi.update(source, ui, world, *player, now);
        if (!catalog_dirty && poi_revision == poi.revision()) return points;
        poi_revision = poi.revision();
        catalog_dirty = false;
        catalog = markers;
        std::unordered_multimap<std::uint64_t, std::size_t> icons;
        icons.reserve(markers.size());
        for (std::size_t i = 0; i < markers.size(); ++i) icons.emplace(markers[i].actor.generation, i);
        for (const auto& point : points) {
            auto marker = poi_marker(point, *player);
            const auto [first, last] = icons.equal_range(point.actor.generation);
            const auto existing = std::find_if(first, last, [&](const auto& pair) {
                return markers[pair.second].label.category == marker.label.category;
            });
            if (existing == last) {
                catalog.push_back(std::move(marker));
            } else {
                auto& entry = catalog[existing->second];
                if (point.kind == WorldPoiKind::Hunt && point.living) {
                    if (marker.drop_names.empty()) marker.drop_names = std::move(entry.drop_names);
                    entry = std::move(marker);
                } else {
                    if (entry.display_name.empty()) entry.display_name = std::move(marker.display_name);
                    if (entry.drop_names.empty()) entry.drop_names = std::move(marker.drop_names);
                }
            }
        }
        std::stable_sort(catalog.begin(), catalog.end(), [](const auto& a, const auto& b) {
            if (a.label.category != b.label.category) return a.label.category < b.label.category;
            return a.distance < b.distance;
        });
        return points;
    }

    std::optional<VisibleMarker> revalidate(Ui& ui, const VisibleMarker& marker)
    {
        if (marker.label.category == Category::Companions) {
            auto live = companion(ui, marker.actor);
            if (live && live->display_name.empty()) live->display_name = marker.display_name;
            return live;
        }
        if (marker.poi) {
            if (auto current = poi.revalidate(source, ui, world, marker.actor, *marker.poi, *player))
                return poi_marker(*current, *player);
            return std::nullopt;
        }
        std::array<ObjectRef, 1> current{};
        const auto total = source.references(map, marker_lists[marker.navi ? 0 : 1], marker.slot, current);
        if (!total || marker.slot >= *total || current.front() != marker.icon) return std::nullopt;
        auto live = read_marker(source, ui, map, marker.icon, marker.navi);
        if (!live || live->actor != marker.actor || live->label.category != marker.label.category ||
            live->label.type != marker.label.type) return std::nullopt;
        live->slot = marker.slot;
        live->drop_names = marker.drop_names;
        live->display_name = marker.display_name;
        return live;
    }

    std::string open_summary;
    bool summary_pending{};

    void queue_sweep(Category category)
    {
        sweep_wait.reset();
        sweep_next = category;
        if (poi_kind(category)) poi.request_refresh();
        refresh.reset();
        ready = scanning = false;
        suppress_auto = true;
    }

    bool retired(Ui& ui, const VisibleMarker& marker, bool present)
    {
        if (!ui.live(marker.actor)) return present;
        if (!source.in_world(marker.actor)) return false;
        if ((marker.stateful && ui.integer(marker.actor, "InteractState") == 11) ||
            ui.integer(marker.actor, "TreasureState") == 11) return true;
        if (marker.label.category != Category::Villainous && marker.actor_shown &&
            ui.integer(marker.actor, "bHidden") == 1) return true;
        if (marker.navi || (marker.label.category != Category::DragonBalls && marker.label.category != Category::Villainous))
            return false;
        std::array<ObjectRef, 1> current{};
        const auto total = source.references(map, marker_lists[1], marker.slot, current);
        // The shown bit also changes at the reveal boundary. Only the owning
        // pool can confirm that this displayed placement was released.
        return total && marker.slot < *total && current.front() == marker.icon &&
               source.is_a(marker.icon, icon_type) && ui.child(marker.icon, "WL_Owner") == map &&
               ui.raw<std::uint8_t>(marker.icon, 0x88) == 0;
    }

    void check_sweep_wait(Ui& ui)
    {
        if (!sweep_wait || sweep_paused || opened) return;
        const auto live = revalidate(ui, *sweep_wait);
        if (live) {
            sweep_present = true;
            sweep_wait->position = live->position;
            if (live->actor_shown) sweep_wait->actor_shown = true;
        }
        if (retired(ui, *sweep_wait, sweep_present) || distance(*player, sweep_wait->position) > 1200.0)
            queue_sweep(sweep_wait->label.category);
    }

    void pick_next_in_sweep(Ui& ui, WorldNavigationResponse& output)
    {
        if (!sweep_next || sweep_paused || opened || scanning || !ready || !icons_readable) return;
        if (poi_kind(*sweep_next) && !poi.ready()) return;
        unsigned attempts{};
        for (const auto& candidate : catalog) {
            if (candidate.label.category != sweep_next || sweep_seen.contains(candidate.actor.generation)) continue;
            if (attempts++ == 8) {
                refresh.reset();
                poi.request_refresh();
                return;
            }
            if (auto live = revalidate(ui, candidate)) {
                manual = std::move(live);
                manual_present = true;
                sweep_next.reset();
                suppress_auto = false;
                return;
            }
        }
        if (attempts) {
            // A newer complete enumeration can distinguish an empty group
            // from candidate visibility changing while it was scanned.
            refresh.reset();
            poi.request_refresh();
            return;
        }
        clear_sweep();
        output.sweep_done = true;
    }

    struct Hunt {
        const QuestItem* request{};
        std::string_view species;
    };

    // The unfinished quest row that counts an animal, in whatever language the game shows it.
    std::optional<Hunt> hunt(std::span<const QuestItem> requirements, QuestKind kind)
    {
        for (const auto& request : requirements.first(std::min<std::size_t>(requirements.size(), 32))) {
            if (request.kind != kind || request.have >= request.need) continue;
            const auto name = speak_text(request.name);
            if (name.empty()) continue;
            for (const auto& animal : hunted_animals)
                if (name == animal.english || name == poi.message_text(animal.message))
                    return Hunt{&request, animal.species};
        }
        return {};
    }

    static std::string progress(const QuestItem& request)
    {
        return request.name + " (" + std::to_string(request.have) + "/" + std::to_string(request.need) + ")";
    }

    // Whether a target that stopped reading a moment ago can still be there to go to.
    bool keeps(Ui& ui, const std::optional<HeldTarget>& target, GuidanceTime now)
    {
        return target && now - target->seen < quest_hold && !retired(ui, target->marker, true) &&
               ui.integer(target->marker.actor, "bHidden") != 1;
    }

    // A hunting quest marks areas, some of them empty, hundreds of metres apart: while a wanted
    // animal is in reach, the nearest one is the target.
    std::optional<VisibleMarker> hunted_animal(Ui& ui, std::span<const QuestItem> requirements, QuestKind focus,
                                               std::span<const WorldPoi> points, GuidanceTime now)
    {
        const auto wanted = hunt(requirements, focus);
        if (!wanted) {
            held_animal.reset();
            return {};
        }
        // The quest row counts the animal itself. Its drop table names the meat.
        const auto quarry = [&](const WorldPoi& point) {
            return point.kind == WorldPoiKind::Hunt && point.living && point.label_key == wanted->species;
        };
        std::vector<const WorldPoi*> herd;
        for (const auto& point : points)
            if (quarry(point)) herd.push_back(&point);
        const auto range = [&](const WorldPoi* point) { return distance(*player, point->position); };
        std::ranges::sort(herd, {}, range);
        if (held_animal && !herd.empty()) {
            const auto followed = std::ranges::find_if(herd, [&](const WorldPoi* point) {
                return point->actor == held_animal->marker.actor;
            });
            if (followed != herd.end() && !clearly_nearer(range(herd.front()), range(*followed)))
                std::rotate(herd.begin(), followed, followed + 1);
        }
        std::optional<VisibleMarker> target;
        for (const auto* point : std::span(herd).first(std::min<std::size_t>(herd.size(), 4))) {
            const auto live = poi.revalidate(source, ui, world, point->actor, point->kind, *player);
            if (!live || !quarry(*live)) continue;
            target = poi_marker(*live, *player);
            held_animal = HeldTarget{*target, now};
            break;
        }
        if (!target) {
            if (!keeps(ui, held_animal, now)) return {};
            target = held_animal->marker;
            if (const auto at = source.vector(target->actor, WorldVector::ActorLocation); at && finite(*at))
                target->position = *at;
        }
        target->display_name = progress(*wanted->request);
        return target;
    }

    std::optional<VisibleMarker> required_item(Ui& ui, std::span<const QuestItem> requirements, QuestKind focus,
                                               GuidanceTime now)
    {
        const auto wanted = [&](const VisibleMarker& marker) -> const QuestItem* {
            for (const auto& request : requirements.first(std::min<std::size_t>(requirements.size(), 32)))
                if (request.have < request.need && request.kind == focus &&
                    std::ranges::find(marker.drop_names, request.name) != marker.drop_names.end())
                    return &request;
            return nullptr;
        };
        std::optional<VisibleMarker> target;
        auto followed = std::numeric_limits<double>::infinity();
        if (held_item && wanted(held_item->marker)) {
            target = revalidate(ui, held_item->marker);
            if (target) followed = distance(*player, target->position);
        }
        std::vector<const VisibleMarker*> found;
        for (const auto& marker : catalog)
            if (!marker.drop_names.empty() && wanted(marker)) found.push_back(&marker);
        const auto range = [&](const VisibleMarker* marker) { return distance(*player, marker->position); };
        std::ranges::sort(found, {}, range);
        // An icon leaves the minimap between two scans: one that no longer reads is not the end of
        // the search, or the radar hops to the story marker and back (2026-12-11).
        for (const auto* marker : std::span(found).first(std::min<std::size_t>(found.size(), 4))) {
            if (target && !clearly_nearer(range(marker), followed)) break;
            if (auto live = revalidate(ui, *marker)) {
                target = std::move(live);
                break;
            }
        }
        if (target) {
            if (target->drop_names.empty() && held_item) target->drop_names = held_item->marker.drop_names;
            held_item = HeldTarget{*target, now};
        } else if (keeps(ui, held_item, now)) {
            target = held_item->marker;
        } else {
            held_item.reset();
            return std::nullopt;
        }
        const auto* request = wanted(*target);
        if (!request) return std::nullopt;
        target->display_name = progress(*request);
        return target;
    }

    bool combat_target(Ui& ui, const VisibleMarker& target)
    {
        if (opened) return false;
        const auto kind = poi_kind(target.label.category);
        if (!kind || (!hostile(*kind) && *kind != WorldPoiKind::Hunt)) return false;
        // A hostile minimap icon may be anchored to an invisible volume.
        // An actor-sourced target has already passed the live body checks.
        if (target.poi) return target.living;
        const auto visible = poi.revalidate(source, ui, world, target.actor, *kind, *player);
        return visible && visible->living;
    }

    void approach_facing(Ui& ui, const VisibleMarker* target, GuidanceTime now, WorldNavigationResponse& out)
    {
        if (!target || target->actor.generation != stealth_actor) {
            stealth_actor = target ? target->actor.generation : 0;
            stealth_zone = {};
        }
        if (!target || (stealth_at && now - *stealth_at < 2500ms) || !ui.live(target->actor)) return;
        const auto facing = heading(source, target->actor, WorldVector::ActorRotation);
        const auto relative = relative_direction(target->position, *player, facing);
        if (!relative.known) return;
        const auto zone = relative.forward > 0.34f ? "nav_stealth_front" :
            relative.forward < -0.34f ? "nav_stealth_back" : "nav_stealth_side";
        if (zone != stealth_zone) {
            stealth_zone = zone;
            stealth_at = now;
            out.stealth_key = zone;
        }
    }

    void passive_aim(Ui& ui, std::span<const WorldPoi> points, GuidanceTime now, WorldNavigationResponse& out)
    {
        if (next_lock && now < *next_lock) return;
        next_lock = now + 300ms;
        const auto locked = source.lock_on(ui, player_actor);
        if (!locked) {
            aimed = 0;
            return;
        }
        if (aimed == locked.generation) return;
        aimed = 0;
        const auto target = std::find_if(points.begin(), points.end(), [&](const auto& point) {
            return point.actor == locked && point.living;
        });
        if (target == points.end()) return;
        const auto visible = poi.revalidate(source, ui, world, locked, target->kind, *player);
        if (visible && visible->living) {
            aimed = locked.generation;
            out.aiming_at = describe_marker(poi_marker(*visible, *player), *player, camera);
        }
    }

    void proximity(Ui& ui, std::span<const WorldPoi> points, GuidanceTime now, WorldNavigationResponse& out)
    {
        if (next_enemy && now < *next_enemy) return;
        next_enemy = now + 1500ms;
        struct Candidate { const WorldPoi* point{}; double range{enemy_alert_radius}; };
        std::array<Candidate, 4> nearest{};
        const auto by_distance = [](const auto& a, const auto& b) { return a.range < b.range; };
        for (const auto& point : points) {
            if (!point.living || !hostile(point.kind)) continue;
            const auto range = distance(*player, point.position);
            auto farthest = std::max_element(nearest.begin(), nearest.end(), by_distance);
            if (range < farthest->range) *farthest = {&point, range};
        }
        std::optional<VisibleMarker> best;
        for (const auto& candidate : nearest) {
            if (!candidate.point) continue;
            const auto& point = *candidate.point;
            const auto current = poi.revalidate(source, ui, world, point.actor, point.kind, *player);
            if (!current || !current->living) continue;
            const auto range = distance(*player, current->position);
            if (range < enemy_alert_radius && (!best || range < best->distance))
                best = poi_marker(*current, *player);
        }
        if (!best) {
            enemy = 0;
            return;
        }
        if ((enemy == best->actor.generation && best->distance > enemy_range * 0.5) ||
            (enemy_at && now - *enemy_at < 8000ms)) return;
        enemy = best->actor.generation;
        enemy_range = best->distance;
        enemy_at = now;
        out.enemy_near = describe_marker(*best, *player, camera);
    }

    std::optional<VisibleMarker> companion(Ui& ui, const ObjectRef& actor)
    {
        if (!player || actor == player_actor || !source.in_world(actor) || ui.integer(actor, "bHidden") != 0)
            return std::nullopt;
        const auto attributes = ui.child(actor, "AttributeComponent");
        if (!source.is_a(attributes, ally_type) && !source.is_a(actor, playable_type)) return std::nullopt;
        const auto location = source.vector(actor, WorldVector::ActorLocation);
        if (!location || !finite(*location)) return std::nullopt;
        const auto range = distance(*player, *location);
        if (range > 30000.0) return std::nullopt;
        VisibleMarker mate{{}, actor, *location, {0, Category::Companions, "cat_companion"}, false,
                           false, 0, range};
        mate.display_name = poi.character_name(ui, actor);
        return mate;
    }

    std::size_t group_start(std::size_t item) const
    {
        const auto group = menu[item].label.category;
        while (item && menu[item - 1].label.category == group) --item;
        return item;
    }

    std::size_t group_end(std::size_t item) const
    {
        const auto group = menu[item].label.category;
        do { ++item; } while (item < menu.size() && menu[item].label.category == group);
        return item;
    }

    void update_focus(Ui& ui)
    {
        focus.reset();
        if (selection >= menu.size() || !player) return;
        if (const auto marker = revalidate(ui, menu[selection])) {
            focus = describe_marker(*marker, *player, camera);
            const auto start = group_start(selection);
            focus->index = static_cast<unsigned>(selection - start + 1);
            focus->count = static_cast<unsigned>(group_end(selection) - start);
        }
    }

    void close_to_drain(const RadarPickerInput& input)
    {
        opened = opened_by_pad = false;
        open_requested.reset();
        first_tap.reset();
        menu.clear();
        focus.reset();
        const auto held = input.pad.buttons || input.pad.lt >= 30 || input.pad.rt >= 30;
        draining = input.can_block_pad && input.pad.connected && held;
        if (draining) {
            drain_buttons = input.pad.buttons;
            drain_until = input.now + 3s;
        }
    }

    RadarNotice begin_open(Ui& ui, const RadarPickerInput& input)
    {
        const bool incomplete = !ready || !poi.ready();
        if (incomplete) {
            if (!open_requested) {
                open_requested = input.now;
                refresh.reset();
                return RadarNotice::Waiting;
            }
            if (input.now - *open_requested < picker_wait_limit) return RadarNotice::None;
        }
        open_requested.reset();
        selection = 0;
        menu = catalog;
        // Companions (Gohan following you) are party characters, not quest NPCs: list them in their
        // own group as the Lua picker did; revalidate() already tracks a Companions row.
        if (player) {
            const auto characters = ui.instances("AT_Character");
            for (const auto& actor : std::span(characters).first(std::min<std::size_t>(characters.size(), 256))) {
                if (auto mate = companion(ui, actor)) menu.push_back(std::move(*mate));
            }
            std::stable_sort(menu.begin(), menu.end(), [](const auto& a, const auto& b) {
                if (a.label.category != b.label.category) return a.label.category < b.label.category;
                return a.distance < b.distance;
            });
        }
        opened = true;
        open_summary.clear();
        summary_pending = true;
        for (std::size_t first = 0; first < menu.size();) {
            const auto group = menu[first].label.category;
            auto last = first;
            while (last < menu.size() && menu[last].label.category == group) ++last;
            if (!open_summary.empty()) open_summary += ", ";
            open_summary += std::string(category_keys[static_cast<unsigned>(group)].substr(10)) + " " +
                            std::to_string(last - first);
            first = last;
        }
        // The farthest icon the minimap itself draws: its reach around the player, for tuning ranges.
        double reach = 0;
        for (const auto& marker : markers) {
            if (!marker.navi && marker.label.category != Category::DragonBalls) reach = std::max(reach, marker.distance);
        }
        open_summary += "; minimap reach " + std::to_string(static_cast<int>(reach / 100)) + " m";
        opened_by_pad = std::exchange(request_pad, false);
        moved_in_menu = false;
        update_focus(ui);
        if (incomplete && !focus) {
            // At the cold deadline an existing catalog can still have an
            // actionable row. Keep this one-off recheck bounded.
            const auto limit = std::min<std::size_t>(menu.size(), 8);
            for (std::size_t index = 1; index < limit && !focus; ++index) {
                selection = index;
                update_focus(ui);
            }
            if (!focus) {
                close_picker();
                return RadarNotice::LoadingTimeout;
            }
        }
        if (focus) return RadarNotice::Opened;
        return menu.empty() ? RadarNotice::Empty : RadarNotice::Unavailable;
    }

    RadarNotice toggle_explore()
    {
        exploring = !exploring;
        explored = 0;
        refresh.reset();
        return exploring ? RadarNotice::ExploreOn : RadarNotice::ExploreOff;
    }

    void explore(Ui& ui, GuidanceTime now, WorldNavigationResponse& output)
    {
        if (!exploring || opened || !player) return;
        const VisibleMarker* focus_candidate{};
        const VisibleMarker* near_candidate{};
        double nearest = 20000.0, focused = 20000.0;
        constexpr double cone = 0.8191520443; // 35 degrees.
        for (const auto& marker : catalog) {
            const auto range = distance(*player, marker.position);
            if (range > 20000.0 || !ui.live(marker.actor)) continue;
            if (!near_candidate || range < nearest) {
                near_candidate = &marker;
                nearest = range;
            }
            if (camera && (!focus_candidate || range < focused)) {
                const auto relative = relative_direction(*player, marker.position, camera);
                if (relative.known && relative.forward >= cone) {
                    focus_candidate = &marker;
                    focused = range;
                }
            }
        }
        auto live_focus = focus_candidate ? revalidate(ui, *focus_candidate) : std::nullopt;
        if (live_focus) {
            const auto relative = relative_direction(*player, live_focus->position, camera);
            if (!relative.known || relative.forward < cone || distance(*player, live_focus->position) > 20000.0)
                live_focus.reset();
        }
        const auto current_focus = live_focus ? live_focus->actor.generation : 0;
        if (current_focus != explored && live_focus)
            output.explore_focus = describe_marker(*live_focus, *player, camera);
        explored = current_focus;
        const auto ping = [&](const VisibleMarker& marker, float scale) {
            const auto relative = relative_direction(*player, marker.position, camera);
            const auto t = std::clamp(distance(*player, marker.position) / 20000.0, 0.0, 1.0);
            output.explore_cues[output.explore_cue_count++] = {
                explore_sound(marker), relative.pan, static_cast<float>(0.9 - 0.5 * t) * scale,
                behind_pitch(relative.forward)};
        };
        if (live_focus && (!focus_ping || now - *focus_ping >= 900ms)) {
            focus_ping = now;
            ping(*live_focus, 1.0f);
        }
        if (near_candidate && near_candidate->actor.generation != current_focus &&
            (!nearest_ping || now - *nearest_ping >= 1500ms)) {
            if (const auto live = revalidate(ui, *near_candidate); live && distance(*player, live->position) <= 20000.0) {
                nearest_ping = now;
                ping(*live, 0.5f);
            }
        }
    }

    RaceResponse update_race(Ui& ui, const WorldNavigationObservation& input)
    {
        RaceObservation observation{.now = input.now, .muted = input.muted,
                                    .transition = input.transition || !world, .stick_pushed = input.stick_pushed};
        race_status.reset();
        if (observation.transition) {
            reset_course();
            return race.update(observation);
        }
        const auto hud = ui.root(UiRoot::Hud);
        const auto host = ui.at_path(hud, {"UIMiniGameManager", "UIMiniGameRace"});
        observation.rendered_hud = source.is_a(host, race_type) && ui.rendered(host);
        if (!observation.rendered_hud || observation.muted) {
            auto response = race.update(observation);
            if (!response.owns_audio) reset_course();
            return response;
        }

        auto& status = race_status.emplace();
        status.checkpoint = ui.visible_text(ui.child(host, "WL_Txt_Num_Cp"));
        observation.visible_checkpoint = status.checkpoint;
        constexpr std::string_view rows[]{"WL_Mgame_Race_List00", "WL_Mgame_Race_List01"};
        for (std::size_t i = 0; i < std::size(rows); ++i) {
            const auto row = ui.child(host, rows[i]);
            if (!ui.rendered(row)) continue;
            auto& timer = status.timers[i];
            timer.text = ui.visible_text(ui.child(row, "WL_Txt_Num_Time"));
            if (!timer.text.empty()) {
                timer.title = ui.visible_text(ui.child(row, "WL_Txt_Title"));
                timer.seconds = race_timer_seconds(timer.text);
            }
        }
        observation.visible_limit_seconds = status.timers[1].seconds;
        observation.checkpoint = source.vector(host, WorldVector::RaceCheckpoint);
        observation.player = source.vector(host, WorldVector::RacePlayer);
        ObjectRef robot_actor;
        if (!nonzero(observation.player)) observation.player.reset();
        if (nonzero(observation.checkpoint)) {
            const auto owner = ui.child(hud, "PlayerOwner");
            const auto pawn = ui.child(owner, "Pawn");
            if (source.in_world(pawn)) {
                if (const auto position = source.vector(pawn, WorldVector::ActorLocation)) {
                    observation.pawn = RaceBody{*position, heading(source, pawn, WorldVector::ActorRotation)};
                }
            }
            if (observation.player || observation.pawn) course_geometry(ui, host, observation);
            observation.camera = heading(source, ui.child(owner, "PlayerCameraManager"), WorldVector::CameraRotation);
            if (observation.player) {
                const auto robots = ui.instances("TwinFootBP_C");
                for (const auto& robot : std::span(robots).first(std::min<std::size_t>(robots.size(), 4))) {
                    if (!source.in_world(robot) || ui.integer(robot, "bHidden") != 0) continue;
                    const auto position = source.vector(robot, WorldVector::ActorLocation);
                    if (!position || distance(*position, *observation.player) > 1000.0) continue;
                    observation.robot = RaceBody{*position, heading(source, robot, WorldVector::ActorRotation)};
                    observation.surveyed_course = walking_robot_course();
                    robot_actor = robot;
                    break;
                }
            }
            const auto player = observation.player ? observation.player :
                (observation.pawn ? std::optional(observation.pawn->position) : std::nullopt);
            if (player) {
                std::optional<PlanarHeading> forward;
                if (observation.robot) forward = observation.robot->forward;
                if (!forward && observation.pawn && distance(observation.pawn->position, *player) <= 1000.0)
                    forward = observation.pawn->forward;
                if (!forward) forward = race.motion_heading();
                if (!forward) forward = observation.camera;
                observation.obstacle = obstacle_fan(robot_actor ? robot_actor : pawn, *player, forward);
            }
        }
        auto response = race.update(observation);
        if (response.recover) {
            const auto& target = *response.recover;
            const bool placed = robot_actor &&
                source.place(robot_actor, {target.position.x, target.position.y, target.position.z + 200.0},
                             target.yaw_degrees);
            if (placed && response.notice_count < response.notices.size())
                response.notices[response.notice_count++] = RaceNotice::Recovered;
            status.recovered = placed ? 1 : -1;
        }
        status.distance_m = response.checkpoint_distance_m;
        return response;
    }
};

WorldNavigation::WorldNavigation(Unreal421& engine) : impl_(std::make_unique<Impl>(engine)) {}
WorldNavigation::WorldNavigation(WorldNavigationSource& source, TerrainSource* terrain)
    : impl_(std::make_unique<Impl>(source, terrain)) {}
WorldNavigation::~WorldNavigation() = default;

void WorldNavigation::reset() noexcept
{
    impl_->close_field(true);
    impl_->field.reset();
    impl_->race.reset();
    impl_->reset_course();
    impl_->race_status.reset();
    impl_->release_route();
    impl_->world = {};
}

bool WorldNavigation::toggle_radar() noexcept
{
    auto& state = *impl_;
    state.enabled = !state.enabled;
    state.suppress_auto = false;
    state.manual.reset();
    state.prior_manual.reset();
    state.manual_present = false;
    state.clear_sweep();
    state.quest_focus.reset();
    state.preempt_until.reset();
    state.companion_index = 0;
    state.tracked.reset();
    state.announced = 0;
    state.refresh.reset();
    return state.enabled;
}

bool WorldNavigation::toggle_route() noexcept
{
    auto& state = *impl_;
    state.route_enabled = !state.route_enabled;
    state.route_use_orbs = state.route_enabled;
    state.release_route();
    return state.route_enabled;
}

bool WorldNavigation::picker_open() const noexcept { return impl_->opened; }
std::optional<RadarFocus> WorldNavigation::picker_focus() const { return impl_->focus; }
std::optional<RadarFocus> WorldNavigation::tracking() const { return impl_->tracked; }
std::optional<TerrainStatus> WorldNavigation::route_status() const noexcept { return impl_->route_status; }
bool WorldNavigation::side_objective_missing() const noexcept { return impl_->side_missing_since.has_value(); }
const std::optional<RaceStatusReading>& WorldNavigation::race_status() const noexcept { return impl_->race_status; }

void WorldNavigation::objective_changed(std::optional<QuestKind> advanced, std::optional<QuestKind> finished,
                                        bool autotrack, GuidanceTime now) noexcept
{
    auto& state = *impl_;
    // The text of an objective changed: its icon is gone for good, not for a moment.
    if (state.held_quest && (advanced == state.held_quest->kind || finished == state.held_quest->kind))
        state.drop_held_quest();
    if (finished && finished == state.quest_focus) {
        state.quest_focus.reset();
        state.preempt_until.reset();
    }
    if (!state.enabled || !autotrack || !advanced || (state.quest_focus && state.quest_focus != advanced)) return;
    state.quest_focus = advanced;
    if (!state.preempt_until || now >= *state.preempt_until) {
        state.preempt_until = now + 4500ms;
        state.refresh.reset();
    }
    if (!state.manual) state.suppress_auto = false;
}

CompanionResponse WorldNavigation::cycle_companion(Ui& ui)
{
    auto& state = *impl_;
    if (!state.field_open || state.opened || state.source.world() != state.world || !ui.rendered(state.map)) return {};
    std::vector<VisibleMarker> companions;
    const auto characters = ui.instances("AT_Character");
    for (const auto& actor : std::span(characters).first(std::min<std::size_t>(characters.size(), 256))) {
        if (const auto companion = state.companion(ui, actor)) companions.push_back(*companion);
    }
    std::stable_sort(companions.begin(), companions.end(), [](const auto& a, const auto& b) { return a.distance < b.distance; });
    if (companions.empty()) {
        state.companion_index = 0;
        return {};
    }
    state.prior_manual.reset();
    state.clear_sweep();
    state.preempt_until.reset();
    state.suppress_auto = false;
    if (state.companion_index >= companions.size()) {
        state.companion_index = 0;
        state.manual.reset();
        state.manual_present = false;
        state.tracked.reset();
        state.announced = 0;
        return {CompanionNotice::Quest};
    }
    state.manual = companions[state.companion_index++];
    state.manual_present = true;
    state.enabled = true;
    state.tracked = describe_marker(*state.manual, *state.player, state.camera);
    state.tracked->index = static_cast<unsigned>(state.companion_index);
    state.tracked->count = static_cast<unsigned>(companions.size());
    state.announced = state.manual->actor.generation;
    return {CompanionNotice::Tracking, state.tracked};
}

WorldNavigationResponse WorldNavigation::observe(Ui& ui, const WorldNavigationObservation& input)
{
    auto& state = *impl_;
    WorldNavigationResponse out;
    const auto current_world = input.transition ? ObjectRef{} : state.source.world();
    const auto changed_world = current_world != state.world;
    const auto was_open = state.field_open;
    const auto race_ended = changed_world && state.race.update({.now = input.now, .transition = true}).silence;
    if (changed_world) {
        state.close_field(true);
        state.reset_course();
        state.release_route();
        state.world = current_world;
        state.suppress_auto = false;
    }
    out.race = state.update_race(ui, input);
    out.race.silence |= race_ended;
    const auto map = current_world && input.gameplay && !input.muted && !out.race.owns_audio
        ? ui.at_path(ui.root(UiRoot::Field), {"MapMng", "MinimapIns"}) : ObjectRef{};
    if (!state.source.is_a(map, minimap_type) || !ui.rendered(map)) {
        state.close_field(false);
        state.release_route();
        out.field = state.field.update({.now = input.now});
        out.field.silence |= was_open;
        return out;
    }
    if (state.map && map != state.map) state.close_field(true);
    state.map = map;
    auto pawn = ui.child(map, "PlayerIns");
    // In a vehicle the controlled pawn is the vehicle: keep the minimap's character then.
    const auto controlled = ui.at_path(ui.root(UiRoot::Hud), {"PlayerOwner", "Pawn"});
    if (!state.source.in_world(pawn) ||
        (state.source.in_world(controlled) && state.source.is_a(controlled, "/Script/AT.AT_Character")))
        pawn = controlled;
    state.player_actor = pawn;
    state.player = state.source.in_world(pawn) ? state.source.vector(pawn, WorldVector::ActorLocation) : std::nullopt;
    state.field_open = state.player.has_value();
    out.field_open = state.field_open;
    if (!state.field_open) {
        state.close_field(false);
        state.release_route();
        out.field = state.field.update({.now = input.now});
        out.field.silence |= was_open;
        return out;
    }
    state.camera = heading(state.source, ui.child(map, "CameraMng"), WorldVector::CameraRotation);
    if (!state.camera) {
        const auto manager = ui.at_path(ui.root(UiRoot::Hud), {"PlayerOwner", "PlayerCameraManager"});
        state.camera = heading(state.source, manager, WorldVector::CameraRotation);
    }
    out.camera = state.camera;
    state.source.begin_marker_read(ui);
    const auto preempt = state.preempt_until && input.now < *state.preempt_until;
    if (state.enabled && !preempt) state.check_sweep_wait(ui);
    const bool radar_view = state.exploring || state.opened || state.open_requested || state.first_tap;
    if ((state.enabled && input.autotrack && !state.suppress_auto) || radar_view ||
        (state.enabled && state.sweep_next && !state.sweep_paused) || (state.enabled && state.manual_lost_at))
        state.refresh_markers(ui, input.now);
    const auto points = state.enabled || radar_view ? state.update_catalog(ui, input.now) : std::span<const WorldPoi>{};
    if (state.opened) state.update_focus(ui);

    const bool hunting = state.hunt(input.requirements, QuestKind::Main).has_value();
    if (!hunting) state.searched_areas.clear();

    if (state.enabled && !preempt) state.pick_next_in_sweep(ui, out);
    std::optional<VisibleMarker> target;
    if (state.enabled && state.manual) {
        target = state.revalidate(ui, *state.manual);
        if (target) state.manual_present = true;
        const bool quest_lock = state.manual_quest && state.manual->label.category == Category::Quests;
        if (target || !quest_lock || state.opened) {
            state.manual_lost_at.reset();
        } else if (!state.manual_lost_at) {
            state.manual_lost_at = input.now;
            state.refresh.reset();
        } else if (input.now - *state.manual_lost_at >= 1500ms) {
            // The locked phase marker is gone: the quest moved on. Follow it, or hand back to
            // auto-tracking, instead of holding a dead lock that silences the radar.
            if (auto next = state.quest_successor(ui)) {
                state.manual = std::move(next);
                state.manual_present = true;
                state.manual_quest_level = state.event_level(ui, state.manual->actor);
                state.manual_lost_at.reset();
                state.field.reset();
                target = state.manual;
            } else if (input.now - *state.manual_lost_at >= 6s) {
                state.manual.reset();
                state.manual_present = false;
                state.manual_quest.reset();
                state.manual_lost_at.reset();
                state.suppress_auto = false;
            }
        }
        if (!target && !preempt && !state.opened && chainable(state.manual->label.category) &&
            state.retired(ui, *state.manual, state.manual_present)) {
            state.sweep_seen.insert(state.manual->actor.generation);
            state.queue_sweep(state.manual->label.category);
            state.manual.reset();
            state.manual_present = false;
        }
    }
    bool quest_item{};
    bool missing_side{};
    const auto sweeping = state.sweep_wait || state.sweep_next;
    if (state.enabled && input.autotrack && !state.suppress_auto &&
        ((!state.manual && (!sweeping || state.sweep_paused)) || preempt)) {
        const auto game_side = state.side_quest_key(ui);
        auto side = game_side && game_side->empty() ? std::nullopt : state.marked_side_quest(ui);
        if (game_side != state.held_side_key) {
            state.held_side_key = game_side;
            state.drop_held_quest();
        }
        // The game does not say which quest it navigates: believe a side mark once it has stayed.
        if (!game_side && side && state.quest_focus != QuestKind::Sub && state.held(QuestKind::Main, input.now)) {
            if (!state.side_mark_since) state.side_mark_since = input.now;
            if (input.now - *state.side_mark_since < quest_settle) side.reset();
        } else if (!side) {
            state.side_mark_since.reset();
        }
        const bool mark_seen = side.has_value();
        if (!side && !(game_side && game_side->empty())) side = state.held(QuestKind::Sub, input.now);
        const bool tracking_side = side || (game_side ? !game_side->empty() : state.quest_focus == QuestKind::Sub);
        const auto quest_kind = tracking_side ? QuestKind::Sub : QuestKind::Main;
        auto objective = state.hunted_animal(ui, input.requirements, quest_kind, points, input.now);
        if (!objective) objective = state.required_item(ui, input.requirements, quest_kind, input.now);
        // Once the last animal in reach is caught, the nearest area is next, not the one held before.
        else if (!tracking_side) state.held_quest.reset();
        const bool item = objective.has_value();
        if (!objective && side) {
            if (mark_seen) state.held_quest = Impl::HeldQuest{*side, QuestKind::Sub, input.now};
            objective = std::move(side);
        }
        if (!objective && !tracking_side) {
            const auto searched = [&](const VisibleMarker& marker) {
                return std::ranges::find(state.searched_areas, marker.actor.generation) != state.searched_areas.end();
            };
            const auto choose = [&](auto accept) {
                const VisibleMarker* best{};
                for (const auto& marker : state.markers) {
                    if (!quest_priority(marker) || quest_class(marker) == QuestKind::Sub || !accept(marker)) continue;
                    // Between two equal objectives keep the one being followed.
                    const auto rank = [&](const VisibleMarker& entry) {
                        return quest_priority(entry) * 2 +
                            (state.held_quest && state.held_quest->marker.actor == entry.actor);
                    };
                    // Markers are read now and then: measure from where the player is now.
                    if (!best || rank(marker) > rank(*best) ||
                        (rank(marker) == rank(*best) && distance(*state.player, best->position) >
                                                            distance(*state.player, marker.position)))
                        best = &marker;
                }
                return best;
            };
            const auto* best = choose([&](const auto& marker) { return !searched(marker); });
            if (!best && !state.searched_areas.empty()) {
                // Every hunting area has been visited: go round again, the one just left last.
                state.searched_areas.erase(state.searched_areas.begin(), state.searched_areas.end() - 1);
                best = choose([&](const auto& marker) { return !searched(marker); });
                if (!best) best = choose([&](const auto& marker) {
                    return ground_distance(*state.player, marker.position) > 800;
                });
            }
            if (best) objective = state.revalidate(ui, *best);
            const auto held = state.held(QuestKind::Main, input.now);
            if (held && !searched(*held) &&
                (!objective || (held->actor != objective->actor && quest_priority(*held) > quest_priority(*objective))))
                objective = held;
            else if (objective)
                state.held_quest = Impl::HeldQuest{*objective, QuestKind::Main, input.now};
        }
        missing_side = tracking_side && !objective && !target;
        if (objective) {
            state.sweep_paused |= sweeping;
            if (state.manual && state.manual->actor != objective->actor) {
                state.prior_manual = std::move(state.manual);
                state.manual.reset();
                state.manual_present = false;
                state.sweep_paused |= chainable(state.prior_manual->label.category);
            }
            if (!state.manual) {
                target = std::move(objective);
                quest_item = item;
            }
            state.preempt_until.reset();
        }
    }
    if (missing_side) {
        if (!state.side_missing_since) state.side_missing_since = input.now;
        if (!state.side_missing_announced && input.now - *state.side_missing_since >= 1s) {
            out.side_objective_unavailable = true;
            state.side_missing_announced = true;
        }
    } else {
        state.side_missing_since.reset();
        state.side_missing_announced = false;
    }
    std::optional<FieldTarget> field_target;
    NativeInteraction interaction{};
    if (target) {
        auto report = describe_marker(*target, *state.player, state.camera);
        if (state.tracked && state.tracked->identity == report.identity && target->label.category == Category::Companions) {
            report.index = state.tracked->index;
            report.count = state.tracked->count;
        }
        state.tracked = report;
        interaction = interaction_for(state.source, ui, *target);
        field_target = FieldTarget{target->actor.generation, target->position,
            approach_kind(*target, state.manual.has_value() || quest_item, !!interaction.selection),
            state.quest_bounds(*target)};
        if (state.announced != target->actor.generation) {
            out.tracking_started = state.tracked;
            const auto key = state.side_quest_key(ui);
            out.tracking_reason = std::string(state.manual ? "picked" : quest_item ? "quest item" : "auto") +
                ", game side quest " + (!key ? "unreadable" : key->empty() ? "none" : *key);
        }
        state.announced = target->actor.generation;
    } else {
        state.tracked.reset();
    }
    FieldObservation observation{.now = input.now, .field_open = true, .world_identity = current_world.generation,
                                 .player = state.player, .camera = state.camera, .target = field_target};
    if (target && !state.opened)
        observation.interaction_ready = current_action(state.source, ui, interaction, *target,
                                                       state.player_actor, *state.player);
    const auto combat = target && state.combat_target(ui, *target);
    const bool hunt = combat && target->label.category == Category::Hunt;
    bool hunt_sightline = false;
    if (combat) {
        const auto reticle = relative_direction(*state.player, target->position, state.camera);
        const bool within_range = distance(*state.player, target->position) <= aim_range;
        if (hunt && within_range) {
            const auto contact = state.source.visibility_ray(target->actor, *state.player, target->position,
                                                            state.player_actor);
            hunt_sightline = contact && !contact->blocking;
        }
        observation.reticle_on_target = within_range && (!hunt || hunt_sightline) &&
            reticle.known && reticle.forward > 0.0f && std::abs(reticle.pan) <= 0.12f;
    }
    state.update_route(target ? &*target : nullptr, interaction, hunt && !hunt_sightline, out, observation);
    out.field = state.field.update(observation);
    const auto arrived = out.field.cue && out.field.cue->sound == GuidanceSound::Arrival;
    const bool resume_hunt = target && arrived && input.autotrack && hunting &&
        target->label.key == "nav_main";
    if (resume_hunt &&
        std::ranges::find(state.searched_areas, target->actor.generation) == state.searched_areas.end()) {
        state.searched_areas.push_back(target->actor.generation);
        out.hunt_report = state.poi.animals_report(state.source, ui, *state.player);
    }
    state.approach_facing(ui, combat && !arrived ? &*target : nullptr, input.now, out);
    if (state.manual && arrived && !resume_hunt && state.manual_quest && state.manual->label.category == Category::Quests) {
        // Reaching a quest step is not the end of the quest: keep the lock so that the next
        // phase is followed when this marker goes away.
    } else if (state.manual && arrived) {
        if (target && chainable(target->label.category)) {
            state.sweep_seen.insert(target->actor.generation);
            state.sweep_wait = std::move(target);
            state.sweep_present = true;
        }
        state.manual.reset();
        state.manual_present = false;
        state.suppress_auto = !resume_hunt;
        state.tracked.reset();
        state.field.reset();
    }
    if (state.enabled && !state.opened) {
        state.passive_aim(ui, points, input.now, out);
        state.proximity(ui, points, input.now, out);
    }
    state.explore(ui, input.now, out);
    return out;
}

RadarPickerResponse WorldNavigation::picker(Ui& ui, const RadarPickerInput& input)
{
    auto& state = *impl_;
    RadarPickerResponse out;
    const bool usable_pad = input.pad.connected && input.can_block_pad;
    if (!state.field_open || !state.player || input.modal_busy || state.source.world() != state.world ||
        !ui.rendered(state.map) || ((state.opened_by_pad || state.request_pad) && !usable_pad)) {
        if (state.opened) out.notice = RadarNotice::Closed;
        state.close_picker();
        return out;
    }

    const bool right_stick = usable_pad && (input.pad.pressed & 0x0080) && !(input.pad.buttons & 0x0040);
    auto command = input.can_block_keyboard ? input.keyboard : RadarCommand::None;
    if (state.draining) {
        if (input.pad.buttons != state.drain_buttons) {
            state.drain_buttons = input.pad.buttons;
            state.drain_until = input.now + 3s;
        }
        const bool neutral = !input.pad.buttons && input.pad.lt < 30 && input.pad.rt < 30;
        state.draining = usable_pad && !neutral && state.drain_until && input.now < *state.drain_until;
        out.lease_pad = state.draining;
        return out;
    }
    if (state.opened && usable_pad && command == RadarCommand::None) {
        const auto pressed = input.pad.pressed;
        if (pressed & 0x1000) command = RadarCommand::Select;
        else if (right_stick) command = RadarCommand::Toggle;
        else if (pressed & 0x2000) command = RadarCommand::Stop;
        else if (pressed & 0x0200) command = RadarCommand::NextCategory;
        else if (pressed & 0x0100) command = RadarCommand::PreviousCategory;
        else if (pressed & 0x0002) command = RadarCommand::NextItem;
        else if (pressed & 0x0001) command = RadarCommand::PreviousItem;
    }

    if (!state.opened) {
        if (command == RadarCommand::Toggle) {
            state.request_pad = false;
            state.first_tap.reset();
            out.notice = state.begin_open(ui, input);
        } else if (right_stick) {
            if (state.first_tap && input.now - *state.first_tap <= 400ms) {
                state.first_tap.reset();
                state.open_requested.reset();
                out.notice = state.toggle_explore();
            } else {
                state.first_tap = input.now;
                state.open_requested.reset();
                state.request_pad = true;
            }
        } else if (state.open_requested) {
            out.notice = state.begin_open(ui, input);
        } else if (state.first_tap && input.now - *state.first_tap >= 400ms && usable_pad) {
            out.notice = state.begin_open(ui, input);
        }
    } else if (command == RadarCommand::Toggle) {
        const auto explore = right_stick && state.first_tap && !state.moved_in_menu &&
                             input.now - *state.first_tap <= 680ms;
        state.close_to_drain(input);
        out.notice = explore ? state.toggle_explore() : RadarNotice::Closed;
    } else if (command == RadarCommand::Stop) {
        const auto resume_category = state.sweep_wait ? std::optional(state.sweep_wait->label.category) :
            (state.prior_manual ? std::optional(state.prior_manual->label.category) : state.sweep_next);
        const auto resume_sweep = state.sweep_paused && resume_category && chainable(*resume_category);
        if (resume_sweep) {
            state.sweep_paused = false;
            state.queue_sweep(*resume_category);
            state.manual.reset();
        } else {
            state.clear_sweep();
            state.manual = state.prior_manual ? state.revalidate(ui, *state.prior_manual) : std::nullopt;
            state.lock_quest(ui);
        }
        state.prior_manual.reset();
        state.preempt_until.reset();
        state.suppress_auto = !state.manual;
        state.manual_present = state.manual.has_value();
        state.companion_index = 0;
        state.tracked = state.manual ? std::optional(describe_marker(*state.manual, *state.player, state.camera)) : std::nullopt;
        state.announced = state.tracked ? state.tracked->identity : 0;
        out.focus = state.tracked;
        state.close_to_drain(input);
        out.notice = resume_sweep ? RadarNotice::Closed : (out.focus ? RadarNotice::Selected : RadarNotice::Stopped);
    } else if (command == RadarCommand::Select) {
        state.update_focus(ui);
        if (state.focus) {
            if (auto selected = state.revalidate(ui, state.menu[state.selection])) {
                state.manual = std::move(selected);
                state.manual_present = true;
                state.lock_quest(ui);
                state.clear_sweep();
                state.enabled = true;
                state.suppress_auto = false;
                state.prior_manual.reset();
                state.preempt_until.reset();
                state.companion_index = 0;
                state.announced = state.manual->actor.generation;
                state.tracked = state.focus;
                out.focus = state.focus;
            }
        }
        state.close_to_drain(input);
        out.notice = out.focus ? RadarNotice::Selected : RadarNotice::Unavailable;
    } else if (command != RadarCommand::None && !state.menu.empty()) {
        state.moved_in_menu = true;
        const auto start = state.group_start(state.selection);
        const auto stop = state.group_end(state.selection);
        if (command == RadarCommand::NextCategory)
            state.selection = stop == state.menu.size() ? 0 : stop;
        if (command == RadarCommand::PreviousCategory)
            state.selection = state.group_start(start ? start - 1 : state.menu.size() - 1);
        if (command == RadarCommand::NextItem)
            state.selection = state.selection + 1 == stop ? start : state.selection + 1;
        if (command == RadarCommand::PreviousItem)
            state.selection = state.selection == start ? stop - 1 : state.selection - 1;
        state.update_focus(ui);
        out.notice = !state.focus ? RadarNotice::Unavailable :
            (command == RadarCommand::NextCategory || command == RadarCommand::PreviousCategory ?
                RadarNotice::Category : RadarNotice::Item);
    }

    out.lease_pad = usable_pad && (state.opened || state.draining);
    out.lease_keyboard = input.can_block_keyboard && (state.opened || (state.open_requested && !state.request_pad));
    if (state.opened) out.focus = state.focus;
    if (std::exchange(state.summary_pending, false)) out.summary = state.open_summary;
    return out;
}

}
