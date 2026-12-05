#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace kakarot {

struct ObjectRef
{
    std::uint32_t index{};
    std::uintptr_t address{};
    std::uintptr_t type{};
    std::uint32_t serial{};
    std::uint64_t generation{};

    explicit operator bool() const { return address != 0; }
    bool operator==(const ObjectRef&) const = default;
};

// The engine adapter publishes and retires slots on the game thread. A registry
// reference never survives a slot retirement, even if Unreal reuses its address.
class ObjectIndex
{
public:
    void reserve(std::size_t expected_objects)
    {
        entries_.reserve(expected_objects);
    }

    ObjectRef publish(std::uint32_t index, std::uintptr_t address,
                      std::uintptr_t type, std::uint32_t serial)
    {
        if (!address || !type) {
            retire(index);
            return {};
        }
        const auto current = resolve(index);
        if (current.address == address && current.type == type && current.serial == serial)
            return current;

        retire(index);
        ObjectRef ref{index, address, type, serial, ++generation_};
        entries_.emplace(index, ref);
        by_type_[type].insert(index);
        return ref;
    }

    ObjectRef resolve(std::uint32_t index) const
    {
        const auto entry = entries_.find(index);
        return entry == entries_.end() ? ObjectRef{} : entry->second;
    }

    bool matches(const ObjectRef& ref) const
    {
        return ref && resolve(ref.index) == ref;
    }

    std::vector<ObjectRef> for_class(std::uintptr_t type) const
    {
        const auto group = by_type_.find(type);
        if (group == by_type_.end()) return {};
        std::vector<ObjectRef> result;
        result.reserve(group->second.size());
        for (const auto index : group->second)
            result.push_back(entries_.at(index));
        return result;
    }

    void retire(std::uint32_t index)
    {
        const auto entry = entries_.find(index);
        if (entry == entries_.end()) return;
        const auto group = by_type_.find(entry->second.type);
        group->second.erase(index);
        if (group->second.empty()) by_type_.erase(group);
        entries_.erase(entry);
    }

    void clear()
    {
        entries_.clear();
        by_type_.clear();
    }

private:
    std::uint64_t generation_{};
    std::unordered_map<std::uint32_t, ObjectRef> entries_;
    std::unordered_map<std::uintptr_t, std::unordered_set<std::uint32_t>> by_type_;
};

}
