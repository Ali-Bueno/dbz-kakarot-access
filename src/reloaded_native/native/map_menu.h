#pragma once

#include "dispatcher.h"
#include "input.h"

#include <unordered_map>

namespace kakarot::native {

// Native members behind the area map (UAT_UIMapM, Blueprint Map_M_C) and the
// world map (UAT_UIMapWorld, Blueprint Map_World_C) that reflection cannot see.
//
// Original: Ghidra decompiles of the unpacked image. The confirm core
// 0x1415C0890 reads state, ready and selection. The selection setter
// 0x1415CF800 writes selection. The d-pad walk 0x1415C0E30 skips entries whose
// unlocked byte is zero. 0x1415CBD50 sets the Dragon Ball mark. GetType
// 0x1415E38C0 reads the switch type.
// HD: InputConfirm 0x141E70510, InputUp and InputDown 0x141E70A90, selection
// setter 0x141E7EC80 (selection plus the icon label FString), Dragon Ball mark
// 0x141E7BF0D and GetType 0x141E93BD0, each re-read from the pinned HD
// executable bytes.
struct WorldMapOffsets {
    std::uint32_t state;            // int32 phase of the world map
    std::uint32_t selection;        // int32 InfoIcon index, -1 for none
    std::uint32_t ready;            // uint8, zero blocks the confirm core
    std::uint32_t info_icons;       // reflected TArray<FWorldMapsSymbol> InfoIcon
    std::uint32_t entry_stride;     // sizeof(FWorldMapsSymbol)
    std::uint32_t entry_icon;       // FWorldMapsSymbol::MapIcon
    std::uint32_t entry_unlocked;   // uint8, zero for a locked destination
    std::uint32_t icon_dragon_ball; // uint8 on the icon, one when a ball is marked
    std::uint32_t icon_name;        // FString label on the icon, zero when unused
    std::uint32_t switch_type;      // uint8 EMapIcon on an icon switch
};

const WorldMapOffsets& world_map_offsets(bool hd);

// World map phases read by the confirm core.
inline constexpr std::int32_t world_area_select = 6;
inline constexpr std::int32_t world_destination_select = 12;

// The class whose native members a read relies on.
enum class MapShape { WorldHost, WorldIcon, IconSwitch };

// Verified means the reflected layout matches the recovered offsets. Mismatch is
// evidence of another layout. Unknown means the layout could not be read.
enum class MapLayout { Unknown, Verified, Mismatch };

struct TravelEntry {
    std::uintptr_t icon{};
    bool unlocked{};
};

// Engine work the map needs beyond Ui. Reads may proceed on Unknown, but a
// selection write or a confirm call requires a Verified world-map layout.
class MapEngine {
public:
    virtual ~MapEngine() = default;
    virtual MapLayout layout(const ObjectRef& object, MapShape shape) = 0;
    // InfoIcon[index], read from the array the host owns right now.
    virtual std::optional<TravelEntry> entry(const ObjectRef& host, std::int32_t index) = 0;
    // An unreflected FString member of a live object.
    virtual std::string native_string(const ObjectRef& owner, std::uint32_t offset) = 0;
    // EMapIcon of the actor's ATMapIconComponent, through AActor::GetComponentByClass.
    virtual std::optional<std::uint8_t> actor_icon_type(const ObjectRef& actor) = 0;
    virtual bool write_selection(const ObjectRef& host, std::int32_t index) = 0;
    // UAT_UIMapWorld::InputConfirm, which opens the game's own travel prompt.
    virtual bool confirm(const ObjectRef& host) = 0;
};

// Game-thread implementation. It validates each reflected class, function and
// parameter shape before it reads a native member, writes or calls.
class UnrealMapEngine final : public MapEngine {
public:
    explicit UnrealMapEngine(Unreal421& engine) : engine_(engine) {}

    MapLayout layout(const ObjectRef& object, MapShape shape) override;
    std::optional<TravelEntry> entry(const ObjectRef& host, std::int32_t index) override;
    std::string native_string(const ObjectRef& owner, std::uint32_t offset) override;
    std::optional<std::uint8_t> actor_icon_type(const ObjectRef& actor) override;
    bool write_selection(const ObjectRef& host, std::int32_t index) override;
    bool confirm(const ObjectRef& host) override;

private:
    MapLayout world_host(const ObjectRef& object);
    MapLayout world_icon(const ObjectRef& object);
    MapLayout icon_switch(const ObjectRef& object);
    ObjectRef component_getter(const ObjectRef& actor_class);
    ObjectRef confirm_function(const ObjectRef& host);

    Unreal421& engine_;
    // Keyed by the class reference generation and shape. A republished class
    // slot has a new generation, so a cached answer cannot outlive its class.
    std::unordered_map<std::uint64_t, MapLayout> layouts_;
};

enum class MapKey { Next, Previous, Select };

struct MapUpdate {
    std::vector<Utterance> speech;
    // Speak the current quest objective, queued, as the area map's review.
    bool read_objective{};
    // One log line, empty when there is nothing to record.
    std::string diagnostic;
};

// Area map and world map. Reading is separate from input: read() and update()
// only read, and pad() performs the player's own selection and confirmation.
//
// Root wiring, per runtime poll:
//   dispatcher reader "map"  -> read()            (registered after "options")
//   after dispatcher.poll    -> set_foreground(dispatcher.focus())
//   while "map" is active    -> update()
// Per controller sample (20 ms), always: pad(), even when the map is closed, so
// a direction held while the map opens is not taken for a new press.
class MapMenu {
public:
    explicit MapMenu(MapEngine* engine = nullptr) : engine_(engine) {}

    Focus read(const ReadContext& context);
    void set_foreground(const Focus& focus);
    MapUpdate update(const ReadContext& context, bool speech_protected);

    // True while the map wants every controller sample: it owns the screen, or
    // the world map is still opening and an early direction must be kept.
    bool wants_pad(Clock::time_point now, bool transition, bool map_active) const;
    std::vector<Utterance> pad(const ReadContext& context, const ControllerSnapshot& pad,
                               bool map_active);
    // Keyboard equivalents for the travel list. Used on the next pad() call.
    void key(MapKey key);

    // Request the existing world-map cursor wake while the game is creating
    // its travel icons. The input hook yields to physical controller input.
    std::optional<float> stick_nudge(Clock::time_point now) const;

    // Transition or loss of focus. The last chosen destination survives.
    void reset();

private:
    enum class Kind { None, Area, World };
    struct View {
        Kind kind{Kind::None};
        ObjectRef host;
        std::string name;
        bool travel_host{};
    };
    struct TravelPoint {
        std::int32_t index{};
        std::string name;
        ObjectRef icon;
        std::uintptr_t data{};
    };
    struct NativeTable {
        std::int32_t phase{};
        std::int32_t selection{-1};
        std::uintptr_t data{};
        std::int32_t count{};
    };

    MapLayout layout(const ObjectRef& object, MapShape shape) const;
    std::optional<NativeTable> table(Ui& ui, const ObjectRef& host, bool require_phase) const;
    bool icons_on_screen(Ui& ui, const ObjectRef& host) const;
    std::vector<TravelPoint> list(Ui& ui, const ObjectRef& host) const;
    std::string label(const ReadContext& context, const TravelPoint& point) const;
    bool select(Ui& ui, const ObjectRef& host, const TravelPoint& point) const;
    bool confirm(Ui& ui, const ObjectRef& host, const TravelPoint& point) const;
    std::optional<Utterance> focus_target(const ReadContext& context, bool speech_protected);
    std::string describe(const ReadContext& context) const;
    void travel(const ReadContext& context, const ObjectRef& host, const ControllerSnapshot& pad,
                std::uint16_t pressed, std::vector<Utterance>& speech);
    void screen_reset(bool keep_wake);
    void wake_disarm();

    MapEngine* engine_{};
    View view_;
    ObjectRef foreground_;
    std::uint64_t poll_{};

    // Area map.
    bool area_open_{};
    std::optional<std::uint64_t> focus_key_;
    std::uint64_t entry_poll_{};
    std::optional<std::uint64_t> objective_at_;
    std::optional<Clock::time_point> objective_said_;
    std::optional<std::uint64_t> counts_at_;
    unsigned counts_tries_{};

    // World map opening.
    std::optional<Clock::time_point> wake_until_;
    Clock::time_point wake_at_{};
    bool wake_waiting_{};
    std::optional<int> early_;
    Clock::time_point early_at_{};

    // Travel list.
    std::vector<TravelPoint> points_;
    std::optional<std::size_t> selected_;
    std::string last_name_;
    bool listed_{};
    ObjectRef announced_host_;
    std::optional<Clock::time_point> built_at_;
    std::optional<int> pending_;
    std::optional<MapKey> key_;
    std::uint16_t previous_buttons_{};
    std::optional<Clock::time_point> last_pad_;
    bool resync_{true};
    int hold_{};
    Clock::time_point repeat_at_{};
};

}
