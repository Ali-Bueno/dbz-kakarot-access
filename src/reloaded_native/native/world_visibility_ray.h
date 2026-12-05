#pragma once

#include "world_navigation.h"

#include <algorithm>
#include <bitset>
#include <cmath>
#include <cstring>

namespace kakarot::native {

class NativeVisibilityRay {
public:
    explicit NativeVisibilityRay(Unreal421& engine) : engine_(engine) {}

    std::optional<VisibilityHit> trace(const ObjectRef& context, WorldPoint from, WorldPoint to,
                                       const ObjectRef& observer = {})
    {
        const auto world = engine_.current_world();
        const auto length = distance(from, to);
        if (faulted_ || !world || engine_.world_for(context) != world ||
            !finite(from) || !finite(to) || !std::isfinite(length) || length < 1 || length > 8000)
            return std::nullopt;
        if (observer && engine_.world_for(observer) != world) return std::nullopt;
        if (!approved_) approved_ = executable_matches();
        if (!*approved_) return std::nullopt;
        if (!engine_.live(binding_.function) || !engine_.live(binding_.library)) {
            if (binding_failed_) return std::nullopt;
            if (!bind()) {
                binding_failed_ = true;
                return std::nullopt;
            }
        }

        alignas(16) std::array<std::byte, scratch_size> bytes{};
        const auto pack = [&](Slot slot, const auto& value) {
            std::memcpy(bytes.data() + binding_.offsets[slot], &value, sizeof(value));
        };
        const auto vector = [](WorldPoint p) {
            return std::array<float, 3>{static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)};
        };
        pack(Context, context.address);
        pack(Start, vector(from));
        pack(End, vector(to));
        const auto ignored_actor = observer.address;
        if (observer && observer != context)
            pack(Actors, UnrealArray{reinterpret_cast<std::uintptr_t>(&ignored_actor), 1, 1});
        bytes[binding_.ignore_self] = std::byte{binding_.ignore_mask == 0xff ? std::uint8_t{1} : binding_.ignore_mask};
        // Leave the trace channel, simple collision and debug inputs at their
        // defaults. The ignored actor array is borrowed for the const call.
        faulted_ = true;
        if (!engine_.call(binding_.library, binding_.function, bytes.data())) return std::nullopt;
        faulted_ = false;
        const auto result = std::to_integer<std::uint8_t>(bytes[binding_.return_byte]);
        if (!(result & binding_.return_mask)) return VisibilityHit{};
        if (!(std::to_integer<std::uint8_t>(bytes[binding_.blocking_byte]) & binding_.blocking_mask))
            return std::nullopt;
        float hit_distance{}, normal_z{};
        std::memcpy(&hit_distance, bytes.data() + binding_.distance, sizeof(hit_distance));
        std::memcpy(&normal_z, bytes.data() + binding_.normal_z, sizeof(normal_z));
        if (!std::isfinite(hit_distance) || hit_distance < 0 || hit_distance > length + 1 ||
            !std::isfinite(normal_z) || std::abs(normal_z) > 1.01)
            return std::nullopt;
        return VisibilityHit{true, hit_distance, normal_z};
    }

private:
    enum Slot : unsigned {
        Context, Start, End, Channel, Complex, Actors, Debug, Hit, IgnoreSelf, Color, HitColor, DrawTime, Return, Count
    };
    static constexpr std::size_t scratch_size = 256;
    struct Spec {
        std::string_view name;
        std::string_view kind;
        unsigned size;
        std::string_view structure;
    };
    static constexpr Spec parameters[Count]{
        {"WorldContextObject", "ObjectProperty", 8},
        {"Start", "StructProperty", 12, "Vector"},
        {"End", "StructProperty", 12, "Vector"},
        {"TraceChannel", "Enum", 1},
        {"bTraceComplex", "BoolProperty", 1},
        {"ActorsToIgnore", "ArrayProperty", 16},
        {"DrawDebugType", "Enum", 1},
        {"OutHit", "StructProperty", 0x88, "HitResult"},
        {"bIgnoreSelf", "BoolProperty", 1},
        {"TraceColor", "StructProperty", 16, "LinearColor"},
        {"TraceHitColor", "StructProperty", 16, "LinearColor"},
        {"DrawTime", "FloatProperty", 4},
        {"ReturnValue", "BoolProperty", 1},
    };
    struct Binding {
        ObjectRef library, function;
        std::array<unsigned, Count> offsets{};
        unsigned ignore_self{}, return_byte{}, blocking_byte{}, distance{}, normal_z{};
        std::uint8_t ignore_mask{}, return_mask{}, blocking_mask{};
    };

    bool executable_matches() const
    {
        // The static registration tables name these exact native exec thunks
        // LineTraceSingle. Both build prefixes are checked after Steam startup.
        using Prefix = std::array<std::uint8_t, 16>;
        constexpr Prefix prefix{
            0x48, 0x89, 0x5c, 0x24, 0x08, 0x55, 0x56, 0x57,
            0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57
        };
        const auto rva = engine_.hd() ? 0x459d840u : 0x31fa630u;
        return engine_.base() && read<Prefix>(engine_.base() + rva) == prefix;
    }

    bool bool_field(const Field& field, unsigned& offset, std::uint8_t& mask) const
    {
        if (field.kind != "BoolProperty" || field.size != 1 || field.dimension != 1) return false;
        const auto byte = engine_.bool_byte_offset(field);
        mask = engine_.bool_mask(field);
        offset = field.offset + byte;
        return byte == 0 && mask;
    }

    bool bind()
    {
        const auto owner = engine_.find("/Script/Engine.KismetSystemLibrary");
        const auto library = engine_.find("/Script/Engine.Default__KismetSystemLibrary");
        const auto descriptor = engine_.field(owner, "LineTraceSingle");
        if (!descriptor || descriptor->kind != "Function" || !engine_.is_a(library, owner)) return false;
        const auto function = descriptor->descriptor.object;
        const auto header = engine_.inspect(function);
        const auto length = engine_.parameter_size(function).value_or(0);
        if (!header || header->outer != owner.address || length < 0xed || length > scratch_size ||
            (engine_.function_flags(function).value_or(0) & 0x2400) != 0x2400) return false;

        Binding result{library, function};
        std::bitset<Count> seen;
        std::bitset<scratch_size> occupied;
        ObjectRef hit;
        constexpr std::uint64_t parameter = 0x80, out_parameter = 0x100;
        constexpr std::uint64_t return_parameter = 0x400, const_parameter = 0x2;
        for (const auto& field : engine_.fields(function)) {
            if (!(field.flags & parameter)) continue;
            const auto identifier = engine_.field_name(field.descriptor);
            if (!identifier || field.dimension != 1 || field.offset > length ||
                field.size > length - field.offset) return false;
            const auto name = engine_.name(*identifier);
            const auto spec = std::find_if(std::begin(parameters), std::end(parameters),
                                           [&](const auto& item) { return item.name == name; });
            if (spec == std::end(parameters)) return false;
            const auto slot = static_cast<Slot>(spec - std::begin(parameters));
            if (seen[slot] || field.size != spec->size) return false;
            const auto output = (field.flags & out_parameter) && !(field.flags & const_parameter);
            const auto returns = static_cast<bool>(field.flags & return_parameter);
            if (returns != (slot == Return) || (slot == Hit && !output) ||
                (slot != Hit && slot != Return && output)) return false;
            if (spec->kind == "Enum") {
                if (field.kind != "ByteProperty" && field.kind != "EnumProperty") return false;
                if (field.kind == "EnumProperty") {
                    const auto inner = engine_.inner_property(field);
                    if (!inner || inner->kind != "ByteProperty" || inner->size != 1) return false;
                }
            } else if (field.kind != spec->kind) {
                return false;
            }
            if (!spec->structure.empty()) {
                const auto type = engine_.capture(engine_.property_type(field));
                if (engine_.name_of(type) != spec->structure) return false;
                if (slot == Hit) hit = type;
            }
            if (slot == Actors) {
                const auto entry = engine_.inner_property(field);
                if (!(field.flags & const_parameter) || !entry || entry->kind != "ObjectProperty" ||
                    entry->dimension != 1 || entry->size != 8 ||
                    engine_.path_of(engine_.capture(engine_.property_type(*entry))) != "/Script/Engine.Actor") return false;
            }
            for (auto offset = field.offset; offset < field.offset + field.size; ++offset) {
                if (occupied[offset]) return false;
                occupied.set(offset);
            }
            result.offsets[slot] = field.offset;
            seen.set(slot);
            if (slot == IgnoreSelf && !bool_field(field, result.ignore_self, result.ignore_mask)) return false;
            if (slot == Return && !bool_field(field, result.return_byte, result.return_mask)) return false;
        }
        if (!seen.all() || !hit) return false;

        const auto blocking = engine_.field(hit, "bBlockingHit");
        const auto range = engine_.field(hit, "Distance");
        const auto normal = engine_.field(hit, "ImpactNormal");
        if (!blocking || !bool_field(*blocking, result.blocking_byte, result.blocking_mask) ||
            result.blocking_byte >= 0x88 || !range || range->kind != "FloatProperty" ||
            range->size != 4 || range->dimension != 1 || range->offset > 0x88 - 4 ||
            !normal || normal->kind != "StructProperty" || normal->dimension != 1 ||
            normal->size != 12 || normal->offset > 0x88 - 12) return false;
        const auto normal_type = engine_.name_of(engine_.capture(engine_.property_type(*normal)));
        if (normal_type != "Vector_NetQuantizeNormal" && normal_type != "Vector") return false;
        result.blocking_byte += result.offsets[Hit];
        result.distance = result.offsets[Hit] + range->offset;
        result.normal_z = result.offsets[Hit] + normal->offset + 8;
        binding_ = result;
        return true;
    }

    Unreal421& engine_;
    Binding binding_;
    std::optional<bool> approved_;
    bool binding_failed_{};
    bool faulted_{};
};

}
