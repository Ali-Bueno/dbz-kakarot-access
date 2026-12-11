#pragma once

#include "object_index.h"

#include <atomic>
#include <cstddef>
#include <deque>
#include <optional>
#include <string>
#include <string_view>

namespace kakarot {

struct NameId
{
    std::int32_t index{};
    std::int32_t number{};
};

struct UnrealArray
{
    std::uintptr_t data{};
    std::int32_t count{};
    std::int32_t capacity{};
};

struct ObjectHeader
{
    std::uintptr_t vtable{};
    std::uint32_t flags{};
    std::int32_t index{};
    std::uintptr_t type{};
    NameId name{};
    std::uintptr_t outer{};
};

enum class Edition { Original, Hd };

struct FieldRef
{
    // For a UField this is the UObject itself. HD FFields instead borrow the
    // validated UStruct or UFunction that owns their metadata.
    ObjectRef object{};
    std::uintptr_t native{};

    std::uintptr_t address() const { return native ? native : object.address; }
};

struct Field
{
    FieldRef descriptor{};
    std::string kind;
    std::uint32_t offset{};
    std::uint32_t size{};
    std::uint32_t dimension{};
    std::uint64_t flags{};
};

bool guarded_copy(void* target, std::uintptr_t source, std::size_t length) noexcept;

template<typename T>
std::optional<T> read(std::uintptr_t address) noexcept
{
    T result{};
    if (!guarded_copy(&result, address, sizeof result)) return std::nullopt;
    return result;
}

// Reflection and object lifetimes for the two identified Steam x64 editions.
class Unreal421
{
public:
    explicit Unreal421(std::uintptr_t image_base, Edition edition = Edition::Original)
        : base_(image_base), edition_(edition) {}
    bool hd() const { return edition_ == Edition::Hd; }

    void reserve_index();
    bool ready() const;
    void index_slice();
    void set_viewport(std::uintptr_t viewport);
    void retire_slot(std::uint32_t index);
    void reset();
    bool initial_index_complete() const { return initial_index_complete_; }
    std::uint64_t late_serials() const { return objects_.late_serials(); }

    ObjectRef capture(std::uintptr_t address);
    ObjectRef capture_weak(std::int32_t index, std::uint32_t serial);
    ObjectRef world_for(const ObjectRef& object);
    ObjectRef current_world() const;
    std::optional<ObjectRef> world_observation() const;
    ObjectRef game_instance();
    bool live(const ObjectRef& object) const;
    std::optional<ObjectHeader> inspect(const ObjectRef& object) const;
    std::string name(NameId id);
    std::optional<NameId> find_name(std::wstring_view value);
    std::string name_of(const ObjectRef& object);
    std::string path_of(const ObjectRef& object);
    std::string kind_of(const ObjectRef& object);
    ObjectRef super(const ObjectRef& type);
    bool is_a(const ObjectRef& object, const ObjectRef& type);
    std::vector<ObjectRef> instances(std::string_view class_name);
    ObjectRef find(std::string_view path);
    std::optional<Field> field(const ObjectRef& type, std::string_view member);
    std::vector<Field> fields(const ObjectRef& type);
    std::vector<Field> struct_fields(const ObjectRef& type);
    std::optional<Field> describe(const FieldRef& field);
    bool field_live(const FieldRef& field) const;
    std::optional<NameId> field_name(const FieldRef& field) const;
    std::uintptr_t property_type(const Field& field) const;
    std::optional<Field> inner_property(const Field& field);
    std::uint32_t bool_byte_offset(const Field& field) const;
    std::uint8_t bool_mask(const Field& field) const;
    std::optional<std::uint16_t> parameter_size(const ObjectRef& function) const;
    std::optional<std::uint32_t> function_flags(const ObjectRef& function) const;
    std::string string_at(std::uintptr_t address) const;
    std::string text_at(std::uintptr_t address);
    bool call(const ObjectRef& object, const ObjectRef& function, void* parameters) const;
    // Exception code of the ProcessEvent fault that disabled engine calls, or 0.
    unsigned long call_fault() const { return call_fault_.load(std::memory_order_relaxed); }
    std::uintptr_t allocate(std::size_t bytes, std::uint32_t alignment) const;
    bool allocator_ready() const;
    void release(std::uintptr_t allocation) const;
    bool rendered_text_getter(const ObjectRef& widget, const ObjectRef& function);
    void release_text(std::uintptr_t storage) const noexcept;
    std::uintptr_t base() const { return base_; }

private:
    struct ObjectArray
    {
        std::uintptr_t chunks{};
        std::uintptr_t preallocated{};
        std::int32_t capacity{};
        std::int32_t count{};
        std::int32_t chunk_capacity{};
        std::int32_t chunk_count{};
    };
    struct Slot
    {
        std::uintptr_t address{};
        std::uint32_t flags{};
        std::int32_t cluster{};
        std::uint32_t serial{};
        std::uint32_t padding{};
    };

    std::optional<ObjectArray> array() const;
    std::optional<Slot> slot(const ObjectArray& array, std::uint32_t index) const;
    ObjectRef publish(const Slot& slot, const ObjectHeader& object, std::uint32_t index);
    std::string pooled_name(std::uint32_t index) const;
    bool class_subobject(const ObjectHeader& header);
    void forget_leaf(std::uint32_t index);
    // FNames compare case-insensitively, and the first spelling registered wins: the Original
    // prints AT_CharacterBase's "speakerID", HD prints "SpeakerId". Member lookup follows the engine.
    struct NameHash
    {
        std::size_t operator()(std::string_view text) const noexcept;
    };
    struct NameEqual
    {
        bool operator()(std::string_view a, std::string_view b) const noexcept;
    };
    struct Layout
    {
        ObjectRef type;
        std::unordered_map<std::string, Field, NameHash, NameEqual> members;
    };
    std::uintptr_t base_{};
    Edition edition_{};
    ObjectIndex objects_;
    std::unordered_map<std::int32_t, std::string> names_;
    std::unordered_map<std::string, std::vector<ObjectRef>> class_lookup_;
    std::unordered_map<std::string, std::unordered_set<std::uint32_t>> static_lookup_;
    std::unordered_map<std::uintptr_t, ObjectRef> indexed_types_;
    std::unordered_map<std::string, ObjectRef> path_lookup_;
    std::unordered_map<std::uintptr_t, Layout> layouts_;
    std::unordered_map<std::uint64_t, bool> class_outers_;
    std::deque<Slot> indexed_slots_;
    std::deque<std::string> indexed_names_;
    ObjectRef world_;
    bool world_readable_{};
    std::uint32_t cursor_{};
    bool initial_index_complete_{};
    mutable std::atomic<unsigned long> call_fault_{};
};

}
