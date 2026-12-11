#include "ue421.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <iterator>

namespace kakarot {
namespace {
constexpr std::uintptr_t name_array_rva = 0x5b9a5a8;
constexpr std::uintptr_t object_array_rva = 0x5b9e7f0;
constexpr std::uint32_t objects_per_chunk = 65536;
constexpr std::uint32_t names_per_chunk = 16384;
constexpr std::uint32_t name_chunks = 128;
constexpr std::uint32_t object_unavailable = 0x38000000;
constexpr std::uint32_t object_destroying = 0x00018000;
constexpr std::uint32_t object_template = 0x30;
constexpr std::uintptr_t process_event_rva = 0x2047a10;
constexpr std::uintptr_t malloc_rva = 0x5a8c1f8;
constexpr std::uintptr_t malloc_function_rva = 0x1df3420;
constexpr std::uintptr_t free_function_rva = 0x1de8e00;
constexpr std::uintptr_t name_find_rva = 0x1eb3490;
constexpr std::uintptr_t rendered_text_thunk_rva = 0x1aa0f30;
constexpr std::uintptr_t hd_name_pool_rva = 0x6e7fd40;
constexpr std::uintptr_t hd_object_array_rva = 0x6ebc090;
constexpr std::uintptr_t hd_process_event_rva = 0x29625f0;
constexpr std::uintptr_t hd_rendered_text_thunk_rva = 0x235aa10;
constexpr std::uintptr_t hd_name_find_rva = 0x276f660;
constexpr std::uintptr_t hd_malloc_rva = 0x6e378f8;
constexpr std::uintptr_t hd_malloc_function_rva = 0x2667440;
constexpr std::uintptr_t hd_free_function_rva = 0x2666430;

// Allocator and name-table calls are not fault-guarded: a fault there means
// the engine's own state is corrupt, and swallowing it would leave its locks held.
std::uintptr_t allocate_with_engine(std::uintptr_t entry, std::uintptr_t allocator,
                                    std::size_t bytes, std::uint32_t alignment)
{
    using Malloc = std::uintptr_t(*)(std::uintptr_t, std::size_t, std::uint32_t);
    return reinterpret_cast<Malloc>(entry)(allocator, bytes, alignment);
}

void lookup_engine_name(std::uintptr_t entry, NameId* target, const wchar_t* value)
{
    using NameConstructor = void(*)(NameId*, const wchar_t*, unsigned);
    // EFindName::FNAME_Find requests a lookup without adding to the name table.
    reinterpret_cast<NameConstructor>(entry)(target, value, 0);
}

void free_with_engine(std::uintptr_t entry, std::uintptr_t allocator, std::uintptr_t allocation)
{
    using Free = void(*)(std::uintptr_t, std::uintptr_t);
    reinterpret_cast<Free>(entry)(allocator, allocation);
}

int record_fault(unsigned long code, std::atomic<unsigned long>& fault) noexcept
{
    fault.store(code ? code : 1, std::memory_order_relaxed);
    return EXCEPTION_EXECUTE_HANDLER;
}

// A fault inside ProcessEvent is survived once and then latched: every later
// engine call is refused, because the interrupted frame may have left state behind.
bool invoke_event(std::uintptr_t entry, std::uintptr_t object, std::uintptr_t function,
                  void* parameters, std::atomic<unsigned long>& fault) noexcept
{
    using ProcessEvent = void(*)(std::uintptr_t, std::uintptr_t, void*);
    __try {
        reinterpret_cast<ProcessEvent>(entry)(object, function, parameters);
        return true;
    }
    __except (record_fault(GetExceptionCode(), fault)) {
        return false;
    }
}

std::string utf8(std::wstring_view text)
{
    if (text.empty()) return {};
    const int length = static_cast<int>(text.size());
    const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), length,
                                         nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) return {};
    std::string result(bytes, '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), length,
                            result.data(), bytes, nullptr, nullptr) != bytes)
        return {};
    return result;
}

template<typename Character>
std::basic_string<Character> terminated(std::uintptr_t address)
{
    // Read in bounded blocks. Stop on the actual terminator even when it lies
    // next to the end of a readable page.
    constexpr std::size_t limit = 1024;
    std::basic_string<Character> text;
    for (std::size_t done = 0; done < limit;) {
        std::array<Character, 32> block{};
        const auto current = address + done * sizeof(Character);
        const auto page_remaining = (0x1000 - (current & 0xfff)) / sizeof(Character);
        const auto length = std::min({block.size(), limit - done, page_remaining});
        if (!length || !guarded_copy(block.data(), current, length * sizeof(Character)))
            return {};
        const auto end = std::find(block.begin(), block.begin() + length, Character{});
        text.append(block.begin(), end);
        if (end != block.begin() + length) return text;
        done += length;
    }
    return {};
}
}

static_assert(sizeof(ObjectHeader) == 0x28);
static_assert(sizeof(UnrealArray) == 0x10);

bool guarded_copy(void* target, std::uintptr_t source, std::size_t length) noexcept
{
    if (!target || source < 0x10000 || length > 8 * 1024 * 1024 ||
        source + length < source)
        return false;
    __try {
        std::memcpy(target, reinterpret_cast<const void*>(source), length);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

std::optional<Unreal421::ObjectArray> Unreal421::array() const
{
    const auto value = read<ObjectArray>(base_ + (hd() ? hd_object_array_rva : object_array_rva));
    if (!value || !value->chunks || value->count <= 0 ||
        value->count > value->capacity || value->capacity > 8'388'608 ||
        value->chunk_count <= 0 || value->chunk_count > value->chunk_capacity ||
        value->chunk_capacity > 128 ||
        static_cast<std::uint32_t>(value->count) >
            static_cast<std::uint32_t>(value->chunk_count) * objects_per_chunk)
        return std::nullopt;
    return value;
}

std::optional<Unreal421::Slot> Unreal421::slot(const ObjectArray& array,
                                               std::uint32_t index) const
{
    static_assert(sizeof(Slot) == 24);
    if (index >= static_cast<std::uint32_t>(array.count)) return std::nullopt;
    const auto chunk = read<std::uintptr_t>(array.chunks + (index / objects_per_chunk) * 8);
    if (!chunk || !*chunk) return std::nullopt;
    return read<Slot>(*chunk + (index % objects_per_chunk) * sizeof(Slot));
}

bool Unreal421::ready() const
{
    if (hd()) {
        const auto block = read<std::uintptr_t>(base_ + hd_name_pool_rva + 0x10).value_or(0);
        constexpr std::array<std::uint8_t, 6> first_name{0x1e, 0x01, 'N', 'o', 'n', 'e'};
        return read<std::array<std::uint8_t, 6>>(block) == first_name &&
               array().has_value();
    }
    constexpr std::array<std::uint8_t, 15> expected{
        0x48, 0x83, 0xec, 0x28, 0x48, 0x8b, 0x05, 0xdd,
        0xfa, 0xcd, 0x03, 0x48, 0x85, 0xc0, 0x75
    };
    return read<std::array<std::uint8_t, expected.size()>>(base_ + 0x1ebaac0) == expected &&
           array().has_value() &&
           read<std::uintptr_t>(base_ + name_array_rva).value_or(0) != 0;
}

void Unreal421::reserve_index()
{
    // The original Steam build has roughly 265,000 slots during startup.
    // Allocate the hash buckets before installing the game-thread hook.
    constexpr std::size_t startup_slots = 350'000;
    objects_.reserve(startup_slots);
    names_.reserve(startup_slots);
    static_lookup_.reserve(startup_slots);
}

void Unreal421::set_viewport(std::uintptr_t viewport)
{
    const auto pointer = read<std::uintptr_t>(viewport + 0x90);
    world_ = capture(pointer.value_or(0));
    if (world_ && kind_of(world_) != "World") world_ = {};
    world_readable_ = pointer && (!*pointer || world_);
}

ObjectRef Unreal421::current_world() const
{
    return live(world_) ? world_ : ObjectRef{};
}

std::optional<ObjectRef> Unreal421::world_observation() const
{
    if (!world_readable_ || (world_ && !live(world_))) return std::nullopt;
    return world_;
}

ObjectRef Unreal421::game_instance()
{
    const auto world = current_world();
    if (!world) return {};
    return capture(read<std::uintptr_t>(world.address + (hd() ? 0x180 : 0x190)).value_or(0));
}

ObjectRef Unreal421::world_for(const ObjectRef& object)
{
    if (!live(object) || !live(world_)) return {};
    const auto instance = read<std::uintptr_t>(
        world_.address + (hd() ? 0x180 : 0x190)).value_or(0);
    auto cursor = object;
    for (unsigned i = 0; cursor && i < 24; ++i) {
        if (cursor == world_ || (instance && cursor.address == instance)) return world_;
        const auto node = inspect(cursor);
        if (!node) return {};
        const auto outer = capture(node->outer);
        if (outer && outer != world_ && outer.type == world_.type && kind_of(cursor) == "Level") {
            // A streamed level keeps its package's world as its Outer.
            const auto type = capture(cursor.type);
            const auto owner = field(type, "OwningWorld");
            if (!owner || owner->kind != "ObjectProperty" || owner->dimension != 1 ||
                owner->size != sizeof(std::uintptr_t) ||
                read<std::uintptr_t>(cursor.address + owner->offset) != world_.address) return {};
            const auto visible = field(type, "bIsVisible");
            if (!visible || visible->kind != "BoolProperty" || visible->dimension != 1) return {};
            const auto byte = bool_byte_offset(*visible);
            const auto mask = bool_mask(*visible);
            if (!mask || byte >= visible->size) return {};
            return (read<std::uint8_t>(cursor.address + visible->offset + byte).value_or(0) & mask) ? world_ : ObjectRef{};
        }
        cursor = outer;
    }
    return {};
}

ObjectRef Unreal421::publish(const Slot& item, const ObjectHeader& header,
                             std::uint32_t index)
{
    if (!item.address || (item.flags & object_unavailable) ||
        (header.flags & object_destroying) || header.index < 0 ||
        static_cast<std::uint32_t>(header.index) != index || !header.type) {
        objects_.retire(index);
        return {};
    }
    return objects_.publish(index, item.address, header.type, item.serial);
}

ObjectRef Unreal421::capture(std::uintptr_t address)
{
    const auto header = read<ObjectHeader>(address);
    const auto current = array();
    if (!header || header->index < 0 || !current) return {};
    const auto index = static_cast<std::uint32_t>(header->index);
    const auto item = slot(*current, index);
    if (!item || item->address != address) return {};
    return publish(*item, *header, index);
}

ObjectRef Unreal421::capture_weak(std::int32_t index, std::uint32_t serial)
{
    if (index < 0 || serial == 0) return {};
    const auto current = array();
    if (!current) return {};
    const auto item = slot(*current, static_cast<std::uint32_t>(index));
    if (!item || item->serial != serial) return {};
    return capture(item->address);
}

bool Unreal421::live(const ObjectRef& object) const
{
    if (!objects_.matches(object)) return false;
    const auto current = array();
    if (!current) return false;
    const auto item = slot(*current, object.index);
    // A serial appearing on a known object is not a new object (see ObjectIndex::publish).
    const auto serial = objects_.resolve(object.index).serial;
    if (!item || item->address != object.address || (serial && item->serial != serial) ||
        (item->flags & object_unavailable))
        return false;
    const auto header = read<ObjectHeader>(object.address);
    return header && header->index == static_cast<std::int32_t>(object.index) &&
           header->type == object.type && !(header->flags & object_destroying);
}

std::optional<ObjectHeader> Unreal421::inspect(const ObjectRef& object) const
{
    return live(object) ? read<ObjectHeader>(object.address) : std::nullopt;
}

std::string Unreal421::pooled_name(std::uint32_t index) const
{
    constexpr std::uint32_t block_bytes = 131'072;
    const auto pool = base_ + hd_name_pool_rva;
    const auto block_index = index >> 16;
    const auto cursor_block = read<std::uint32_t>(pool + 8);
    if (!cursor_block || *cursor_block >= 8192 || block_index > *cursor_block) return {};
    const auto end = block_index == *cursor_block
        ? read<std::uint32_t>(pool + 0xc).value_or(0) : block_bytes;
    const auto offset = (index & 0xffff) * 2;
    if (end > block_bytes || offset + 2 > end) return {};
    const auto block = read<std::uintptr_t>(pool + 0x10 + block_index * 8).value_or(0);
    const auto header = read<std::uint16_t>(block + offset).value_or(0);
    const auto length = static_cast<std::size_t>(header >> 6);
    if (!block || !length) return {};
    if (header & 1) {
        std::wstring text(length, L'\0');
        const auto bytes = length * sizeof(wchar_t);
        return offset + 2 + bytes <= end && guarded_copy(text.data(), block + offset + 2, bytes)
            ? utf8(text) : std::string{};
    }
    std::string text(length, '\0');
    if (offset + 2 + length > end || !guarded_copy(text.data(), block + offset + 2, length))
        return {};
    return text;
}

std::string Unreal421::name(NameId id)
{
    if (id.index < 0 || id.number < 0) return {};
    const auto cached = names_.find(id.index);
    if (cached != names_.end()) {
        return id.number == 0 ? cached->second
                              : cached->second + "_" + std::to_string(id.number - 1);
    }
    std::string value;
    if (hd()) {
        value = pooled_name(static_cast<std::uint32_t>(id.index));
    } else {
        if (id.index >= name_chunks * names_per_chunk) return {};
        const auto table = read<std::uintptr_t>(base_ + name_array_rva);
        if (!table || !*table) return {};
        const auto count = read<std::uint32_t>(*table + 0x400);
        if (!count || static_cast<std::uint32_t>(id.index) >= *count) return {};
        const auto chunk = read<std::uintptr_t>(*table + (id.index / names_per_chunk) * 8);
        if (!chunk || !*chunk) return {};
        const auto entry = read<std::uintptr_t>(*chunk + (id.index % names_per_chunk) * 8);
        if (!entry || !*entry) return {};
        const auto wide = read<std::uint8_t>(*entry);
        if (!wide) return {};
        value = (*wide & 1) ? utf8(terminated<wchar_t>(*entry + 0x10))
                            : terminated<char>(*entry + 0x10);
    }
    if (value.empty()) return {};
    names_.emplace(id.index, value);
    if (id.number) value += "_" + std::to_string(id.number - 1);
    return value;
}

std::optional<NameId> Unreal421::find_name(std::wstring_view value)
{
    constexpr std::array<std::uint8_t, 12> expected{
        0x40, 0x53, 0x48, 0x83, 0xec, 0x30, 0x48, 0x8b, 0xd9, 0x48, 0x85, 0xd2
    };
    constexpr std::array<std::uint8_t, 12> hd_expected{
        0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x30, 0x48, 0x8b
    };
    const auto entry = base_ + (hd() ? hd_name_find_rva : name_find_rva);
    if (value.empty() || value.size() > 1024 || value.find(L'\0') != value.npos ||
        read<std::array<std::uint8_t, expected.size()>>(entry) != (hd() ? hd_expected : expected))
        return std::nullopt;
    const std::wstring terminated_name(value);
    NameId result{};
    lookup_engine_name(entry, &result, terminated_name.c_str());
    if (result.index < 0 || result.number < 0) return std::nullopt;
    if (result.index == 0 && _wcsicmp(terminated_name.c_str(), L"None") != 0)
        return std::nullopt;
    return result;
}

std::string Unreal421::name_of(const ObjectRef& object)
{
    const auto header = inspect(object);
    return header ? name(header->name) : std::string{};
}

std::string Unreal421::path_of(const ObjectRef& object)
{
    std::vector<std::string> segments;
    auto node = object;
    while (node && segments.size() < 32) {
        const auto header = inspect(node);
        if (!header) return {};
        auto part = name(header->name);
        if (part.empty()) return {};
        segments.push_back(std::move(part));
        if (!header->outer) {
            std::string path = segments.back();
            for (std::size_t i = segments.size() - 1; i > 0; --i) {
                path += (segments.size() - i == 2 && path.starts_with('/')) ? ':' : '.';
                path += segments[i - 1];
            }
            return path;
        }
        node = capture(header->outer);
    }
    return {};
}

std::string Unreal421::kind_of(const ObjectRef& object)
{
    if (!live(object)) return {};
    return name_of(capture(object.type));
}

ObjectRef Unreal421::super(const ObjectRef& type)
{
    if (!live(type)) return {};
    return capture(read<std::uintptr_t>(type.address + (hd() ? 0x40 : 0x30)).value_or(0));
}

bool Unreal421::is_a(const ObjectRef& object, const ObjectRef& type)
{
    if (!live(object) || !live(type)) return false;
    auto node = capture(object.type);
    for (unsigned n = 0; node && n < 64; ++n) {
        if (node.address == type.address) return true;
        node = super(node);
    }
    return false;
}

void Unreal421::index_slice()
{
    const auto current = array();
    if (!current) return;
    if (static_cast<std::size_t>(current->count) < indexed_slots_.size()) reset();
    const auto start = std::chrono::steady_clock::now();
    for (std::uint32_t n = 0; n < 16'384;) {
        if (cursor_ >= static_cast<std::uint32_t>(current->count)) {
            initial_index_complete_ = true;
            cursor_ = 0;
            break;
        }
        const auto chunk = read<std::uintptr_t>(current->chunks + (cursor_ / objects_per_chunk) * 8);
        const auto count = std::min({64u, objects_per_chunk - cursor_ % objects_per_chunk,
                                      static_cast<std::uint32_t>(current->count) - cursor_});
        std::array<Slot, 64> batch{};
        if (!chunk || !*chunk ||
            !guarded_copy(batch.data(), *chunk + (cursor_ % objects_per_chunk) * sizeof(Slot),
                          count * sizeof(Slot))) {
            break;
        }
        const auto covered = cursor_ + count;
        if (covered > indexed_slots_.size()) {
            indexed_slots_.resize(covered);
            indexed_names_.resize(covered);
        }
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto index = cursor_++;
            const auto& item = batch[i];
            auto& previous = indexed_slots_[index];
            if (item.address == previous.address && item.serial == previous.serial &&
                item.flags == previous.flags)
                continue;
            forget_leaf(index);
            const auto header = read<ObjectHeader>(item.address);
            if (!header || header->index < 0 ||
                static_cast<std::uint32_t>(header->index) != index) {
                objects_.retire(index);
                // A non-null object may still be under construction. Revisit the slot.
                if (!item.address) previous = item;
                continue;
            }
            const auto ref = publish(item, *header, index);
            previous = item;
            if (ref) {
                const auto found = indexed_types_.find(ref.type);
                if (found == indexed_types_.end() || !live(found->second)) {
                    const auto type = capture(ref.type);
                    if (type) {
                        indexed_types_.insert_or_assign(ref.type, type);
                        auto parent = type;
                        for (unsigned d = 0; parent && d < 64; ++d) {
                            const auto short_name = name_of(parent);
                            if (!short_name.empty()) class_lookup_[short_name].push_back(type);
                            const auto next = super(parent);
                            if (next == parent) break;
                            parent = next;
                        }
                    }
                }
                auto& object_name = indexed_names_[index];
                object_name = name(header->name);
                if (!object_name.empty()) static_lookup_[object_name].insert(index);
            }
        }
        n += count;
        if (std::chrono::steady_clock::now() - start > std::chrono::microseconds(600))
            break;
    }
}

void Unreal421::retire_slot(std::uint32_t index)
{
    objects_.retire(index);
    forget_leaf(index);
    if (index < indexed_slots_.size()) indexed_slots_[index] = {};
}

void Unreal421::forget_leaf(std::uint32_t index)
{
    if (index >= indexed_names_.size() || indexed_names_[index].empty()) return;
    auto& previous = indexed_names_[index];
    const auto it = static_lookup_.find(previous);
    if (it != static_lookup_.end()) {
        it->second.erase(index);
        if (it->second.empty()) static_lookup_.erase(it);
    }
    previous.clear();
}

void Unreal421::reset()
{
    objects_.clear();
    class_lookup_.clear();
    static_lookup_.clear();
    indexed_types_.clear();
    indexed_slots_.clear();
    indexed_names_.clear();
    path_lookup_.clear();
    layouts_.clear();
    world_ = {};
    world_readable_ = false;
    initial_index_complete_ = false;
    cursor_ = 0;
}

std::vector<ObjectRef> Unreal421::instances(std::string_view class_name)
{
    std::vector<ObjectRef> result;
    const auto lookup = class_lookup_.find(std::string(class_name));
    if (lookup == class_lookup_.end()) return result;
    for (const auto& type : lookup->second) {
        if (!live(type)) continue;
        for (const auto& object : objects_.for_class(type.address)) {
            const auto header = inspect(object);
            if (header && !(header->flags & object_template) && !class_subobject(*header))
                result.push_back(object);
        }
    }
    std::sort(result.begin(), result.end(),
              [](const auto& a, const auto& b) { return a.index < b.index; });
    return result;
}

// A widget owned by a class, a class default object or an archetype (a
// Blueprint's WidgetTree or its WidgetArchetype) is design-time data, not a
// live widget, even when the cooked build leaves the widget's own flags clear.
bool Unreal421::class_subobject(const ObjectHeader& header)
{
    auto outer = header.outer;
    for (unsigned depth = 0; outer && depth < 8; ++depth) {
        const auto ref = capture(outer);
        const auto owner = read<ObjectHeader>(outer);
        if (!ref || !owner) return false;
        // Keyed by generation: a reused address gets a new one.
        auto cached = class_outers_.find(ref.generation);
        if (cached == class_outers_.end()) {
            if (class_outers_.size() > 65'536) class_outers_.clear();
            const bool design = (owner->flags & object_template) || kind_of(ref).ends_with("Class");
            cached = class_outers_.emplace(ref.generation, design).first;
        }
        if (cached->second) return true;
        outer = owner->outer;
    }
    return false;
}

ObjectRef Unreal421::find(std::string_view path)
{
    if (const auto cached = path_lookup_.find(std::string(path)); cached != path_lookup_.end()) {
        if (live(cached->second)) return cached->second;
        path_lookup_.erase(cached);
    }
    const auto cut = path.find_last_of(".:");
    if (cut == std::string_view::npos) return {};
    const auto short_name = path.substr(cut + 1);
    const auto values = static_lookup_.find(std::string(short_name));
    if (values == static_lookup_.end()) return {};
    for (const auto index : values->second) {
        const auto object = objects_.resolve(index);
        if (live(object) && path_of(object) == path) {
            path_lookup_.insert_or_assign(std::string(path), object);
            return object;
        }
    }
    return {};
}

bool Unreal421::field_live(const FieldRef& value) const
{
    if (!live(value.object)) return false;
    if (!value.native) return true;
    if (!hd()) return false;
    auto node = value.native;
    for (unsigned depth = 0; node && depth < 8; ++depth) {
        const auto owner = read<std::uintptr_t>(node + 0x10).value_or(0);
        const auto is_object = read<std::uint8_t>(node + 0x18);
        if (!owner || !is_object || *is_object > 1) return false;
        if (*is_object) return owner == value.object.address;
        node = owner;
    }
    return false;
}

std::optional<NameId> Unreal421::field_name(const FieldRef& field) const
{
    if (!field_live(field)) return std::nullopt;
    return read<NameId>(field.address() + (field.native ? 0x28 : 0x18));
}

std::optional<Field> Unreal421::describe(const FieldRef& value)
{
    if (!field_live(value)) return std::nullopt;
    const auto address = value.address();
    std::string kind;
    if (value.native) {
        const auto type = read<std::uintptr_t>(address + 8).value_or(0);
        if (const auto id = read<NameId>(type)) kind = name(*id);
    } else {
        kind = kind_of(value.object);
    }
    if (kind == "Function") return Field{value, kind};
    if (!kind.ends_with("Property")) return std::nullopt;
    const auto dimension = read<std::uint32_t>(address + (value.native ? 0x38 : 0x30));
    const auto size = read<std::uint32_t>(address + (value.native ? 0x3c : 0x34));
    const auto flags = read<std::uint64_t>(address + (value.native ? 0x40 : 0x38));
    const auto offset = read<std::uint32_t>(address + (value.native ? 0x4c : 0x44));
    if (!dimension || !size || !flags || !offset || !*dimension || *dimension > 4096 ||
        !*size || *size > 65536 || *offset > 1'048'576)
        return std::nullopt;
    return Field{value, kind, *offset, *size, *dimension, *flags};
}

std::uintptr_t Unreal421::property_type(const Field& field) const
{
    return read<std::uintptr_t>(field.descriptor.address() +
                               (field.descriptor.native ? 0x78 : 0x70)).value_or(0);
}

std::optional<Field> Unreal421::inner_property(const Field& field)
{
    const auto address = property_type(field);
    if (!address) return std::nullopt;
    if (!field.descriptor.native) return describe({capture(address)});
    if (read<std::uintptr_t>(address + 0x10) != field.descriptor.native ||
        read<std::uint8_t>(address + 0x18) != 0)
        return std::nullopt;
    return describe({field.descriptor.object, address});
}

std::uint32_t Unreal421::bool_byte_offset(const Field& field) const
{
    return read<std::uint8_t>(field.descriptor.address() +
                             (field.descriptor.native ? 0x79 : 0x71)).value_or(0);
}

std::uint8_t Unreal421::bool_mask(const Field& field) const
{
    return read<std::uint8_t>(field.descriptor.address() +
                             (field.descriptor.native ? 0x7b : 0x73)).value_or(0);
}

std::optional<std::uint16_t> Unreal421::parameter_size(const ObjectRef& function) const
{
    return read<std::uint16_t>(function.address + (hd() ? 0xb6 : 0x8e));
}

std::optional<std::uint32_t> Unreal421::function_flags(const ObjectRef& function) const
{
    return read<std::uint32_t>(function.address + (hd() ? 0xb0 : 0x88));
}

std::vector<Field> Unreal421::fields(const ObjectRef& type)
{
    std::vector<Field> result;
    if (!live(type)) return result;
    if (hd()) {
        auto property = read<std::uintptr_t>(type.address + 0x50).value_or(0);
        for (unsigned n = 0; property && n < 4096; ++n) {
            if (read<std::uintptr_t>(property + 0x10) != type.address ||
                read<std::uint8_t>(property + 0x18) != 1)
                break;
            if (auto value = describe({type, property})) result.push_back(std::move(*value));
            const auto next = read<std::uintptr_t>(property + 0x20).value_or(0);
            if (next == property) break;
            property = next;
        }
    }
    auto node = capture(read<std::uintptr_t>(type.address + (hd() ? 0x48 : 0x38)).value_or(0));
    for (std::size_t n = 0; node && n < 4096; ++n) {
        if (auto value = describe({node})) result.push_back(std::move(*value));
        const auto next = capture(read<std::uintptr_t>(node.address + 0x28).value_or(0));
        if (next == node) break;
        node = next;
    }
    return result;
}

std::vector<Field> Unreal421::struct_fields(const ObjectRef& type)
{
    std::vector<Field> result;
    auto cursor = type;
    for (unsigned depth = 0; cursor && depth < 64; ++depth) {
        auto local = fields(cursor);
        result.insert(result.end(), std::make_move_iterator(local.begin()),
                      std::make_move_iterator(local.end()));
        const auto parent = super(cursor);
        if (parent == cursor) break;
        cursor = parent;
    }
    return result;
}

namespace {
constexpr char fold(char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
}

std::size_t Unreal421::NameHash::operator()(std::string_view text) const noexcept
{
    std::size_t hash = 14695981039346656037ull;
    for (const auto c : text) hash = (hash ^ static_cast<unsigned char>(fold(c))) * 1099511628211ull;
    return hash;
}

bool Unreal421::NameEqual::operator()(std::string_view a, std::string_view b) const noexcept
{
    return a.size() == b.size() &&
        std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return fold(x) == fold(y); });
}

std::optional<Field> Unreal421::field(const ObjectRef& type, std::string_view member)
{
    auto node = type;
    for (unsigned n = 0; node && n < 64; ++n) {
        if (!live(node)) break;
        auto& layout = layouts_[node.address];
        if (layout.type != node) {
            layout = {node, {}};
            for (auto& value : fields(node)) {
                const auto id = field_name(value.descriptor);
                if (!id) continue;
                auto key = name(*id);
                if (!key.empty()) layout.members.emplace(std::move(key), std::move(value));
            }
        }
        const auto match = layout.members.find(std::string(member));
        if (match != layout.members.end() && field_live(match->second.descriptor))
            return match->second;
        node = super(node);
    }
    return std::nullopt;
}

std::string Unreal421::string_at(std::uintptr_t address) const
{
    const auto value = read<UnrealArray>(address);
    if (!value || value->count <= 0 || value->count > value->capacity ||
        value->count > 32'768)
        return {};
    std::wstring text(value->count, L'\0');
    if (!guarded_copy(text.data(), value->data, text.size() * sizeof(wchar_t)) ||
        text.back() != L'\0')
        return {};
    text.pop_back();
    return utf8(text);
}

bool Unreal421::call(const ObjectRef& object, const ObjectRef& function,
                     void* parameters) const
{
    constexpr std::array<std::uint8_t, 12> expected{
        0x40, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57
    };
    const auto entry = base_ + (hd() ? hd_process_event_rva : process_event_rva);
    if (call_fault_.load(std::memory_order_relaxed) || !live(object) || !live(function) ||
        read<std::array<std::uint8_t, expected.size()>>(entry) != expected)
        return false;
    return invoke_event(entry, object.address, function.address, parameters, call_fault_);
}

void Unreal421::release(std::uintptr_t allocation) const
{
    if (!allocation || !allocator_ready()) return;
    const auto allocator = read<std::uintptr_t>(base_ + (hd() ? hd_malloc_rva : malloc_rva)).value_or(0);
    free_with_engine(base_ + (hd() ? hd_free_function_rva : free_function_rva), allocator, allocation);
}

std::uintptr_t Unreal421::allocate(std::size_t bytes, std::uint32_t alignment) const
{
    if (!bytes || bytes > 1'048'576 || !allocator_ready()) return 0;
    const auto allocator = read<std::uintptr_t>(base_ + (hd() ? hd_malloc_rva : malloc_rva)).value_or(0);
    return allocate_with_engine(base_ + (hd() ? hd_malloc_function_rva : malloc_function_rva),
                                allocator, bytes, alignment);
}

bool Unreal421::allocator_ready() const
{
    const auto allocator = read<std::uintptr_t>(base_ + (hd() ? hd_malloc_rva : malloc_rva)).value_or(0);
    const auto vtable = read<std::uintptr_t>(allocator).value_or(0);
    const auto malloc_entry = base_ + (hd() ? hd_malloc_function_rva : malloc_function_rva);
    const auto free_entry = base_ + (hd() ? hd_free_function_rva : free_function_rva);
    constexpr std::array<std::uint8_t, 10> malloc_signature{
        0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10
    };
    constexpr std::array<std::uint8_t, 10> free_signature{
        0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x20
    };
    return read<std::uintptr_t>(vtable + 2 * 8) == malloc_entry &&
           read<std::uintptr_t>(vtable + (hd() ? 6 : 4) * 8) == free_entry &&
           read<std::array<std::uint8_t, 10>>(malloc_entry) == malloc_signature &&
           read<std::array<std::uint8_t, 10>>(free_entry) == free_signature;
}

bool Unreal421::rendered_text_getter(const ObjectRef& widget, const ObjectRef& function)
{
    const auto wrapper = find("/Script/CFramework.CFUIXcmnMultiLineText");
    const auto meta = inspect(function);
    constexpr std::array<std::uint8_t, 16> release_signature{
        0xf0, 0x0f, 0xc1, 0x43, 0x08, 0x83, 0xf8, 0x01,
        0x75, 0x1d, 0x48, 0x8b, 0x03, 0x48, 0x8b, 0xcb
    };
    const auto thunk = base_ + (hd() ? hd_rendered_text_thunk_rva : rendered_text_thunk_rva);
    if (!wrapper || !meta || meta->outer != wrapper.address ||
        name(meta->name) != "GetText" || !is_a(widget, wrapper) ||
        read<std::uintptr_t>(function.address + (hd() ? 0xd8 : 0xb0)) != thunk ||
        read<std::array<std::uint8_t, release_signature.size()>>(
            thunk + (hd() ? 0x60 : 0x49)) != release_signature)
        return false;

    // The native getter selects the rich renderer or the plain renderer.
    // Its selected child must still be a live UObject before the call.
    const auto use_rich = read<std::uint8_t>(widget.address + (hd() ? 0x5b6 : 0x576));
    if (!use_rich) return false;
    const auto child = field(wrapper, *use_rich ? "WL_ExBtnMainText" : "WL_MainText");
    const unsigned plain_renderer = hd() ? 0x530 : 0x4f0;
    if (!child || child->kind != "ObjectProperty" ||
        child->offset != plain_renderer + (*use_rich ? 0x10u : 0u)) return false;
    return static_cast<bool>(capture(read<std::uintptr_t>(
        widget.address + child->offset).value_or(0)));
}

void Unreal421::release_text(std::uintptr_t storage) const noexcept
{
    // This is the shared-reference release emitted inside this build's GetText thunk.
    // The FText returned to the caller owns one strong reference.
    using Destroy = void(*)(std::uintptr_t);
    using Delete = void(*)(std::uintptr_t, unsigned);
    __try {
        const auto controller = *reinterpret_cast<const std::uintptr_t*>(storage + 8);
        if (!controller) return;
        auto* strong = reinterpret_cast<volatile LONG*>(controller + 8);
        auto* weak = reinterpret_cast<volatile LONG*>(controller + 12);
        if (InterlockedDecrement(strong) != 0) return;
        auto* vtable = *reinterpret_cast<const std::uintptr_t**>(controller);
        reinterpret_cast<Destroy>(vtable[0])(controller);
        if (InterlockedDecrement(weak) != 0) return;
        vtable = *reinterpret_cast<const std::uintptr_t**>(controller);
        reinterpret_cast<Delete>(vtable[1])(controller, 1);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

std::string Unreal421::text_at(std::uintptr_t address)
{
    if (!allocator_ready() || !read<std::uintptr_t>(address).value_or(0)) return {};
    const auto library = find("/Script/Engine.Default__KismetTextLibrary");
    if (!library) return {};
    const auto function = field(capture(library.type), "Conv_TextToString");
    if (!function || function->kind != "Function") return {};
    const auto count = parameter_size(function->descriptor.object);
    if (!count || !*count || *count > 128) return {};
    const auto props = fields(function->descriptor.object);
    const auto input = std::find_if(props.begin(), props.end(), [](const auto& prop) {
        return prop.kind == "TextProperty" && (prop.flags & 0x80) && !(prop.flags & 0x400);
    });
    const auto output = std::find_if(props.begin(), props.end(), [](const auto& prop) {
        return prop.kind == "StrProperty" && (prop.flags & 0x400);
    });
    if (input == props.end() || output == props.end() ||
        input->size != 24 || output->size != 16 ||
        input->offset + input->size > *count || output->offset + output->size > *count)
        return {};
    alignas(16) std::array<std::byte, 128> parameters{};
    if (!guarded_copy(parameters.data() + input->offset, address, input->size) ||
        !call(library, function->descriptor.object, parameters.data()))
        return {};
    const auto buffer = reinterpret_cast<std::uintptr_t>(parameters.data() + output->offset);
    const auto allocation = read<UnrealArray>(buffer);
    auto text = string_at(buffer);
    if (allocation) release(allocation->data);
    return text;
}

}
