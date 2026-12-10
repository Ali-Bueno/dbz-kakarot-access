#pragma once

#include "ue421.h"

#include <array>
#include <initializer_list>
#include <span>
#include <type_traits>

namespace kakarot::native {

enum class UiRoot {
    MenuManager, GameInstance, Title, Hud, Field, Battle, GameMode, SuperTraining, Windows, Count
};

// Views are read on the viewport thread. ObjectRef carries slot identity across
// frames, and every live accessor checks that identity before reading.
class Ui {
public:
    virtual ~Ui() = default;
    virtual bool hd() const = 0;
    virtual bool live(const ObjectRef& object) const = 0;
    virtual ObjectRef capture(std::uintptr_t address) = 0;
    virtual ObjectRef find(std::string_view path) = 0;
    virtual ObjectRef root(UiRoot) { return {}; }
    virtual std::vector<ObjectRef> instances(std::string_view name) = 0;
    virtual ObjectRef child(const ObjectRef& owner, std::string_view name) = 0;
    virtual std::vector<ObjectRef> children(const ObjectRef& owner, std::string_view name) = 0;
    virtual std::optional<std::int64_t> integer(const ObjectRef& owner, std::string_view name) = 0;
    virtual std::optional<std::int32_t> cursor(const ObjectRef&, std::string_view) { return {}; }
    virtual std::vector<std::int64_t> integers(const ObjectRef&, std::string_view) { return {}; }
    virtual std::vector<std::string> names(const ObjectRef&, std::string_view) { return {}; }
    virtual std::string texture(const ObjectRef&) { return {}; }
    virtual std::optional<std::array<float, 2>> canvas_position(const ObjectRef&) { return {}; }
    virtual std::optional<bool> playback_active(const ObjectRef&) { return {}; }
    virtual std::optional<double> playback_time(const ObjectRef&, bool) { return {}; }
    virtual ObjectRef movie_source(const ObjectRef&) { return {}; }
    virtual std::string property_text(const ObjectRef& owner, std::string_view name) = 0;
    virtual std::string name(const ObjectRef& object) = 0;
    virtual std::string kind(const ObjectRef& object) = 0;
    virtual std::string path(const ObjectRef& object) = 0;
    virtual std::string text(const ObjectRef& widget) = 0;
    virtual std::string active_text(const ObjectRef& widget) { return text(widget); }
    virtual std::optional<std::uint8_t> visibility(const ObjectRef& widget) = 0;
    virtual std::optional<bool> in_viewport(const ObjectRef&) { return std::nullopt; }
    virtual bool on_screen(const ObjectRef& widget) = 0;
    virtual bool rendered(const ObjectRef& widget) = 0;
    virtual bool read_bytes(const ObjectRef& owner, std::uint32_t offset,
                            std::span<std::byte> output) const = 0;

    template<typename T>
    std::optional<T> raw(const ObjectRef& owner, std::uint32_t offset) const
    {
        static_assert(std::is_trivially_copyable_v<T>);
        T value{};
        if (!read_bytes(owner, offset, std::as_writable_bytes(std::span<T>(&value, 1))))
            return std::nullopt;
        return value;
    }

    ObjectRef at_path(ObjectRef owner, std::initializer_list<std::string_view> path);
    std::vector<ObjectRef> panel_children(const ObjectRef& panel);
    ObjectRef first_on_screen(std::string_view name);
    std::string visible_text(const ObjectRef& widget);
    std::string first_text(const ObjectRef& owner, std::initializer_list<std::string_view> names);
    // The drawn row of a scrolling menu list (AT_UIMenuListBase00) for an absolute selection.
    ObjectRef list_plate(const ObjectRef& list, std::int32_t index);
};

class UnrealUi final : public Ui {
public:
    explicit UnrealUi(Unreal421& engine) : engine_(engine) {}

    bool hd() const override;
    bool live(const ObjectRef& object) const override;
    ObjectRef capture(std::uintptr_t address) override;
    ObjectRef find(std::string_view path) override;
    ObjectRef root(UiRoot id) override;
    std::vector<ObjectRef> instances(std::string_view name) override;
    ObjectRef child(const ObjectRef& owner, std::string_view name) override;
    std::vector<ObjectRef> children(const ObjectRef& owner, std::string_view name) override;
    std::optional<std::int64_t> integer(const ObjectRef& owner, std::string_view name) override;
    std::optional<std::int32_t> cursor(const ObjectRef& owner, std::string_view name) override;
    std::vector<std::int64_t> integers(const ObjectRef& owner, std::string_view name) override;
    std::vector<std::string> names(const ObjectRef& owner, std::string_view name) override;
    std::string texture(const ObjectRef& image) override;
    std::optional<std::array<float, 2>> canvas_position(const ObjectRef& widget) override;
    std::optional<bool> playback_active(const ObjectRef& player) override;
    std::optional<double> playback_time(const ObjectRef& player, bool movie) override;
    ObjectRef movie_source(const ObjectRef& player) override;
    std::string property_text(const ObjectRef& owner, std::string_view name) override;
    std::string name(const ObjectRef& object) override;
    std::string kind(const ObjectRef& object) override;
    std::string path(const ObjectRef& object) override;
    std::string text(const ObjectRef& widget) override;
    std::string active_text(const ObjectRef& widget) override;
    std::optional<std::uint8_t> visibility(const ObjectRef& widget) override;
    std::optional<bool> in_viewport(const ObjectRef& widget) override;
    bool on_screen(const ObjectRef& widget) override;
    bool rendered(const ObjectRef& widget) override;
    bool read_bytes(const ObjectRef& owner, std::uint32_t offset,
                    std::span<std::byte> output) const override;

    void begin_poll();
    ObjectRef parent(const ObjectRef& widget);
    ObjectRef visual_parent(const ObjectRef& widget);

private:
    std::optional<Field> property(const ObjectRef& owner, std::string_view name);
    bool visible_chain(const ObjectRef& widget);
    const std::vector<ObjectRef>& roots(UiRoot id);
    Unreal421& engine_;
    struct RootCache {
        std::vector<ObjectRef> owners;
        bool known{};
    };
    std::array<RootCache, static_cast<unsigned>(UiRoot::Count)> roots_;
    std::unordered_map<std::uint64_t, bool> shown_;
    std::unordered_map<std::uint64_t, bool> rendered_;
};

std::string speak_text(std::string_view text);
std::string phrase(std::initializer_list<std::string_view> parts);
std::string format(std::string_view pattern, std::initializer_list<std::string_view> arguments);

}
