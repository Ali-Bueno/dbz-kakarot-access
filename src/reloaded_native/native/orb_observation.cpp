#include "orb_observation.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace kakarot::native {
namespace {
using namespace std::chrono_literals;

constexpr std::size_t actor_page = 32;
constexpr std::size_t slot_budget = 128;
constexpr std::size_t placement_limit = 128;
constexpr std::int32_t max_slots = 4096;
constexpr double horizon_cm = 3000;
constexpr double max_pickup_radius = 2000;
constexpr double support_tolerance_cm = 0.01;
constexpr double normal_tolerance = 0.0001;

constexpr std::uint32_t spline_vtable = 0x3f43e78;
constexpr std::uint32_t placement_vtable = 0x3f439b0;
constexpr std::uint32_t actor_flags = 0x37c;
constexpr std::uint32_t placements = 0x440;
constexpr std::uint32_t pickup_additions = 0x46c;
constexpr std::uint32_t slot_state = 0x1d0;
constexpr std::uint32_t slot_position = 0x180;
constexpr std::size_t placement_stride = 0x18;

constexpr std::string_view spline_class = "/Script/AT.ZOrbSplineActor";
constexpr std::string_view time_class = "/Script/AT.TimeOrbActor";
constexpr std::string_view character_class = "/Script/AT.AT_Character";

bool reviewed_prefix(std::uintptr_t address, std::string_view expected)
{
    std::array<std::uint8_t, 64> bytes{};
    const auto count = expected.size() / 2;
    if (expected.size() % 2 || count > bytes.size() || !guarded_copy(bytes.data(), address, count))
        return false;
    const auto hex = [](char c) { return c <= '9' ? c - '0' : c - 'A' + 10; };
    for (std::size_t i = 0; i < count; ++i) {
        if (bytes[i] != 16 * hex(expected[i * 2]) + hex(expected[i * 2 + 1])) return false;
    }
    return true;
}

bool reviewed_orb_build(std::uintptr_t base)
{
    // The exact Original contract retained in r10 nav_orbs.lua and
    // nav_native_contracts.lua. Do not use these offsets in the HD image.
    return read<std::uint16_t>(base) == 0x5a4d &&
        read<std::uint32_t>(base + 0x3c) == 504u &&
        read<std::uint32_t>(base + 504) == 0x4550u &&
        read<std::uint16_t>(base + 508) == 0x8664 &&
        read<std::uint32_t>(base + 512) == 1764349407u &&
        read<std::uint16_t>(base + 528) == 0x20b &&
        read<std::uint32_t>(base + 584) == 107003904u &&
        reviewed_prefix(base + 0x31f1860, "48895C24085556574154415541564157488DAC2450FFFFFF4881ECB001000033") &&
        reviewed_prefix(base + 0x31fa630, "48895C24085556574154415541564157488DAC2470FFFFFF4881EC9001000033") &&
        reviewed_prefix(base + 0x1734490, "48895C24084889742410574883EC208B817C030000488BF9C1E017C1F81D") &&
        reviewed_prefix(base + 0x17344d0, "488B8F40040000488B043183B8D001000000751983B8D401000000") &&
        reviewed_prefix(base + 0x172b983, "F30F10B0CC110000FF92600600000F28F8F30F58FE") &&
        reviewed_prefix(base + 0x1730fff, "80FA067713B8520000000FA3D07309F30F10816C040000C3F30F108170040000");
}

bool ordinary_actor_show_flags(std::uint32_t flags)
{
    const auto show = (flags >> 6) & 7;
    return (flags & 7) == 0 && (show == 0 || show == 3);
}

bool ordinary_slot(std::uintptr_t address, std::uintptr_t base)
{
    if (address < 0x10000 || address % alignof(std::uintptr_t) != 0 ||
        address > std::numeric_limits<std::uintptr_t>::max() - slot_state - 8 ||
        read<std::uintptr_t>(address) != base + placement_vtable) return false;
    const auto state = read<std::array<std::int32_t, 2>>(address + slot_state);
    return state && (*state)[0] == 0 && (*state)[1] == 0;
}

struct Descriptor {
    ObjectRef actor;
    std::size_t index{};
    std::uintptr_t allocation{};
};

struct ActorProof {
    ObjectRef actor;
    UnrealArray array;
    std::uintptr_t hidden_flag{};
    std::uint8_t hidden_mask{};
    bool pickup_radius_valid{};
};

bool still_shown(const ActorProof& proof)
{
    const auto hidden = read<std::uint8_t>(proof.hidden_flag);
    const auto flags = read<std::uint32_t>(proof.actor.address + actor_flags);
    return hidden && !(*hidden & proof.hidden_mask) && flags && ordinary_actor_show_flags(*flags);
}

bool same_array(UnrealArray a, UnrealArray b)
{
    return a.data == b.data && a.count == b.count && a.capacity == b.capacity;
}

std::string placement_id(const Descriptor& value)
{
    return std::to_string(value.actor.address) + ':' + std::to_string(value.index) + ':' +
           std::to_string(value.allocation);
}

}

struct OrbObservation::Impl {
    explicit Impl(Unreal421& value) : engine(value) {}

    void reset()
    {
        world = pawn = {};
        generation = 0;
        rows.clear();
        retained.clear();
        page.clear();
        pool_index = actor_index = slot_index = 0;
        next_page = next_scan = {};
    }

    bool ready()
    {
        if (engine.live(spline) && engine.live(character) && hidden &&
            engine.field_live(hidden->descriptor)) return true;
        spline = engine.find(spline_class);
        time = engine.find(time_class);
        character = engine.find(character_class);
        hidden.reset();
        if (!engine.live(spline) || !engine.live(character)) return false;
        const auto effect = engine.field(spline, "ZOrbEffectType");
        if (!effect || (effect->kind != "ByteProperty" && effect->kind != "EnumProperty") ||
            effect->dimension != 1 || effect->size != 1 || effect->offset != 0x3e0) return false;
        const auto flag = engine.field(spline, "bHidden");
        if (!flag || flag->kind != "BoolProperty" || flag->dimension != 1) return false;
        const auto mask = engine.bool_mask(*flag);
        const auto byte = engine.bool_byte_offset(*flag);
        if (!mask || byte >= flag->size) return false;
        const auto array = engine.field(spline, "ZOrbArray");
        if (!array || array->kind != "ArrayProperty" || array->size != sizeof(UnrealArray) ||
            array->dimension != 1 || array->offset != placements) return false;
        const auto inner = engine.inner_property(*array);
        if (!inner || inner->kind != "StructProperty" || inner->size != placement_stride ||
            inner->dimension != 1 || engine.name_of(engine.capture(engine.property_type(*inner))) != "ZOrbSet")
            return false;
        hidden = flag;
        hidden_offset = flag->offset + byte;
        hidden_mask = mask;
        return true;
    }

    std::optional<double> radius()
    {
        if (!engine.is_a(pawn, character)) return {};
        const auto type = engine.capture(pawn.type);
        constexpr std::pair<std::string_view, std::uint32_t> curves[]{
            {"FloatRollRadiusCurve", 0x1198}, {"FloatRollThirdRadiusCurve", 0x11a0},
        };
        for (const auto& [name, offset] : curves) {
            const auto field = engine.field(type, name);
            if (!field || field->kind != "ObjectProperty" || field->size != sizeof(std::uintptr_t) ||
                field->dimension != 1 || field->offset != offset) return {};
        }
        const auto base_radius = read<float>(pawn.address + 0x11cc);
        const auto multiplier = read<float>(engine.base() + 0x3a08b04);
        if (!base_radius || !std::isfinite(*base_radius) || *base_radius <= 0 ||
            *base_radius > 100000 || !multiplier || !std::isfinite(*multiplier) ||
            std::abs(*multiplier - 0.3f) > 0.000001f) return {};
        return *base_radius * static_cast<double>(*multiplier);
    }

    std::optional<ActorProof> actor(const ObjectRef& ref)
    {
        if (!engine.live(ref) || !engine.is_a(ref, spline) ||
            (time && engine.is_a(ref, time)) || engine.world_for(ref) != world ||
            read<std::uintptr_t>(ref.address) != engine.base() + spline_vtable ||
            engine.name_of(ref).starts_with("Default__")) return {};
        const auto kind = read<std::uint8_t>(ref.address + 0x3e0);
        if (!kind || *kind > 8) return {};
        const auto array = read<UnrealArray>(ref.address + placements);
        if (!array || !array->data || array->count <= 0 || array->count > array->capacity ||
            array->capacity > max_slots || array->data > std::numeric_limits<std::uintptr_t>::max() -
                static_cast<std::size_t>(array->capacity) * placement_stride) return {};
        const auto additions = read<std::array<float, 2>>(ref.address + pickup_additions);
        const bool shape = additions && std::ranges::all_of(*additions,
            [](float value) { return std::isfinite(value) && value >= 0; });
        const ActorProof proof{ref, *array, ref.address + hidden_offset, hidden_mask, shape};
        return still_shown(proof) ? std::optional{proof} : std::nullopt;
    }

    std::optional<std::pair<Descriptor, WorldPoint>> slot(const ActorProof& proof, std::size_t index,
                                                          WorldPoint position, std::uintptr_t expected)
    {
        if (index >= static_cast<std::size_t>(proof.array.count)) return {};
        const auto address = proof.array.data + index * placement_stride;
        const auto allocation = read<std::uintptr_t>(address);
        if (!allocation || (expected && *allocation != expected) || !ordinary_slot(*allocation, engine.base()))
            return {};
        const auto raw = read<std::array<float, 3>>(*allocation + slot_position);
        if (!raw) return {};
        const WorldPoint center{(*raw)[0], (*raw)[1], (*raw)[2]};
        if (!finite(center) || distance(position, center) > horizon_cm) return {};
        const auto array = read<UnrealArray>(proof.actor.address + placements);
        if (!array || !same_array(*array, proof.array) || !engine.live(proof.actor) ||
            read<std::uintptr_t>(address) != *allocation || !ordinary_slot(*allocation, engine.base()) ||
            !still_shown(proof)) return {};
        return std::pair{Descriptor{proof.actor, index, *allocation}, center};
    }

    OrbSnapshot observe(const ObjectRef& requested_world, const ObjectRef& requested_pawn,
                        const TerrainSample& terrain, GuidanceTime now)
    {
        if (engine.hd()) {
            reset();
            return {{}, "HD orb render state, placement identity, pickup radius, and trace admission are unverified"};
        }
        if (!build) build = reviewed_orb_build(engine.base());
        if (!*build) {
            reset();
            return {{}, "Original orb executable identity or render and pickup code prefixes do not match"};
        }
        if (!engine.live(requested_world) || !engine.live(requested_pawn) || !terrain.generation ||
            !finite(terrain.position) || engine.current_world() != requested_world ||
            engine.world_for(requested_pawn) != requested_world) {
            reset();
            return {{}, "current orb world or player is unavailable"};
        }
        if (!ready()) {
            reset();
            return {{}, "Original orb actor show flags, effect enum, or ZOrbArray reflection is unavailable"};
        }
        if (world != requested_world || pawn != requested_pawn || generation != terrain.generation) {
            reset();
            world = requested_world;
            pawn = requested_pawn;
            generation = terrain.generation;
        }
        const auto base_radius = radius();
        if (terrain.movement == TerrainMovement::Ground && !base_radius)
            return {{}, "Original pawn pickup radius metadata is unavailable"};

        rows.clear();
        std::vector<Descriptor> selected;
        std::unordered_set<std::string> seen;
        std::unordered_map<std::uint64_t, std::optional<ActorProof>> proofs;
        const auto proof = [&](const ObjectRef& ref) -> const std::optional<ActorProof>& {
            auto [it, inserted] = proofs.try_emplace(ref.generation);
            if (inserted) it->second = actor(ref);
            return it->second;
        };
        const auto add = [&](const ActorProof& verified, std::size_t index, std::uintptr_t expected) {
            if (rows.size() >= placement_limit) return;
            const auto observed = slot(verified, index, terrain.position, expected);
            if (!observed) return;
            auto id = placement_id(observed->first);
            if (!seen.insert(id).second) return;
            rows.push_back({std::move(id), observed->second,
                verified.pickup_radius_valid ? base_radius : std::nullopt, world.generation, generation});
            selected.push_back(observed->first);
        };

        // Every published candidate is revalidated on every call. Discovery
        // of new slots alone runs on the slower r10 sampling cadence.
        for (const auto& candidate : retained) {
            if (const auto& verified = proof(candidate.actor))
                add(*verified, candidate.index, candidate.allocation);
        }
        if (now >= next_scan) {
            next_scan = now + 500ms;
            if (actor_index >= page.size() && now >= next_page) {
                next_page = now + 2s;
                const auto pool = engine.instances("ZOrbSplineActor");
                page.clear();
                for (std::size_t i = 0; i < std::min(pool.size(), actor_page); ++i) {
                    if (pool_index >= pool.size()) pool_index = 0;
                    page.push_back(pool[pool_index++]);
                }
                actor_index = slot_index = 0;
            }
            for (std::size_t queried = 0; actor_index < page.size() && queried < slot_budget;) {
                const auto& verified = proof(page[actor_index]);
                if (!verified || slot_index >= static_cast<std::size_t>(verified->array.count)) {
                    ++actor_index;
                    slot_index = 0;
                    continue;
                }
                add(*verified, slot_index++, 0);
                ++queried;
            }
        }
        retained = std::move(selected);
        if (engine.current_world() != world || !engine.live(pawn)) {
            reset();
            return {{}, "orb world or player changed during the snapshot"};
        }
        return {rows, {}};
    }

    Unreal421& engine;
    ObjectRef world, pawn, spline, time, character;
    std::optional<Field> hidden;
    std::uint32_t hidden_offset{};
    std::uint8_t hidden_mask{};
    std::uint64_t generation{};
    std::optional<bool> build;
    std::vector<OrbPlacement> rows;
    std::vector<Descriptor> retained;
    std::vector<ObjectRef> page;
    std::size_t pool_index{}, actor_index{}, slot_index{};
    GuidanceTime next_page{}, next_scan{};
};

OrbObservation::OrbObservation(Unreal421& engine) : impl_(std::make_unique<Impl>(engine)) {}
OrbObservation::~OrbObservation() = default;

OrbSnapshot OrbObservation::observe(const ObjectRef& world, const ObjectRef& pawn,
                                    const TerrainSample& terrain, GuidanceTime now)
{
    return impl_->observe(world, pawn, terrain, now);
}

void OrbObservation::reset()
{
    impl_->reset();
}

OrbAdmission admit_orb(const OrbPlacement& orb, const TerrainSample& terrain,
                       std::uint64_t world, const OrbProbe& probe)
{
    if (orb.id.empty() || !world || orb.world != world || !terrain.generation ||
        orb.generation != terrain.generation || !finite(orb.point) || !finite(terrain.position)) return {};
    if (terrain.movement == TerrainMovement::Flying) {
        // The scheduled capsule route must still reach this exact point.
        return {OrbAdmissionStatus::Verified, orb.point};
    }
    if (terrain.movement != TerrainMovement::Ground || !probe ||
        !orb.pickup_radius || !std::isfinite(*orb.pickup_radius) || *orb.pickup_radius <= 0 ||
        *orb.pickup_radius > max_pickup_radius || !std::isfinite(terrain.half_height) ||
        !std::isfinite(terrain.floor_clearance) || !std::isfinite(terrain.walkable_floor_z) ||
        terrain.half_height <= 0 || terrain.floor_clearance < 0 ||
        terrain.walkable_floor_z <= 0 || terrain.walkable_floor_z > 1) return {};
    const auto center = orb.point;
    const double z = center.z - terrain.half_height - terrain.floor_clearance;
    const double reach = *orb.pickup_radius;
    const auto support = probe(TerrainProbe::Line, {center.x, center.y, z + reach},
                               {center.x, center.y, z - reach});
    if (!support) return {OrbAdmissionStatus::Deferred};
    if (support->status != TerrainHitStatus::Hit || !finite(support->point) || !finite(support->normal) ||
        !std::isfinite(support->distance_cm) || support->distance_cm < 0 ||
        std::abs(support->point.x - center.x) > support_tolerance_cm ||
        std::abs(support->point.y - center.y) > support_tolerance_cm ||
        support->normal.z < terrain.walkable_floor_z || support->normal.z > 1 + normal_tolerance) return {};
    const WorldPoint landing{center.x, center.y, support->point.z + terrain.half_height + terrain.floor_clearance};
    if (!finite(landing) || distance(landing, center) >= reach) return {};
    const auto clear = probe(TerrainProbe::Capsule, landing, landing);
    if (!clear) return {OrbAdmissionStatus::Deferred};
    return clear->status == TerrainHitStatus::Clear
        ? OrbAdmission{OrbAdmissionStatus::Verified, landing} : OrbAdmission{};
}

}
