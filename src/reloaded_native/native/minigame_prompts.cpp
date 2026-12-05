#include "minigame_prompts.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace kakarot::native {
namespace {
using namespace std::chrono_literals;

struct FishTiming {
    std::uint32_t phase, cursor, low, high, size, target;
};
constexpr FishTiming original{0x50c, 0x518, 0x520, 0x524, 0x3e0, 0x3e4};
// HD confirm tests its own hook range and requires a ring strictly smaller
// than its target. The Original closing cue uses its established wider band.
constexpr FishTiming remaster{0x544, 0x550, 0x558, 0x55c, 0x418, 0x41c};
constexpr float reaction_seconds = 0.2f;
constexpr TimingTone press_now{0.45f, 2.0f};

std::string_view pad_token(std::int64_t id)
{
    // EATPlatBtnId orders the face glyphs right, bottom, left, and top.
    static constexpr std::array<std::string_view, 21> names{
        "B", "A", "X", "Y", "RB", "RT", "R3", "LB", "LT", "L3", {},
        "Left", "Up", "Right", "Down", {}, {}, {}, {}, "Start", "Back",
    };
    if (id < 0 || static_cast<std::size_t>(id) >= names.size()) return {};
    return names[id];
}

std::string keyboard_glyph(const Language& language, std::int64_t id)
{
    constexpr auto keys = std::to_array<std::string_view>({
        "MouseX", "MouseY", "MouseScrollUp", "MouseScrollDown", "MouseWheelAxis",
        "LeftMouseButton", "RightMouseButton", "MiddleMouseButton", "ThumbMouseButton",
        "ThumbMouseButton2", "BackSpace", "Tab", "Enter", "Pause", "CapsLock",
        "Escape", "SpaceBar", "PageUp", "PageDown", "End", "Home", "Left", "Up",
        "Right", "Down", {}, {}, {}, "Insert", "Delete", "Zero", "One", "Two",
        "Three", "Four", "Five", "Six", "Seven", "Eight", "Nine",
    });
    constexpr std::int64_t initial_key = 21;
    constexpr std::int64_t first_letter = 61;
    constexpr std::int64_t last_letter = 86;
    if (id >= first_letter && id <= last_letter)
        return language.key(std::string(1, static_cast<char>('A' + id - first_letter)));
    if (id >= initial_key && id < first_letter) return language.key(keys[id - initial_key]);
    return {};
}

struct Glyph {
    std::string token;
    bool keyboard{};
};

Glyph live_button(const ReadContext& context, OptionsMenus& options, const ObjectRef& glyph)
{
    auto& ui = context.ui;
    if (!ui.rendered(glyph)) return {};
    const auto current = ui.integers(glyph, "CurrentKeyIds");
    // A controller player hears controller buttons: HD's key ids for pad glyphs fall inside the
    // Original keyboard range, so fishing read keyboard keys to a pad player (2026-12-05).
    const auto keyboard = [&]() -> Glyph {
        for (const auto id : current) {
            if (auto key = keyboard_glyph(context.language, id); !key.empty()) return {std::move(key), true};
        }
        return {};
    };
    if (!context.pad) {
        if (auto key = keyboard(); !key.token.empty()) return key;
    }
    for (const auto& slot : ui.names(glyph, "CurrentDynamicAssignInputControllerId")) {
        if (auto token = options.controller_token(context, slot); !token.empty())
            return {std::move(token), false};
    }
    const auto action = ui.property_text(glyph, "CurrentActionID");
    if (!action.empty() && action != "None") {
        if (auto token = options.controller_token(context, action); !token.empty())
            return {std::move(token), false};
    }
    for (const auto id : current) {
        if (const auto token = pad_token(id); !token.empty()) return {std::string(token), false};
    }
    for (const auto id : ui.integers(glyph, "KeyIdsForPad")) {
        if (const auto token = pad_token(id); !token.empty()) return {std::string(token), false};
    }
    return context.pad ? keyboard() : Glyph{};
}

std::string spoken_button(const Language& language, const Glyph& glyph, bool compact)
{
    if (glyph.token.empty() || glyph.keyboard) return glyph.token;
    if (compact && (glyph.token.size() <= 2 || glyph.token == "Start" || glyph.token == "Back"))
        return glyph.token;
    return language.button(glyph.token);
}

std::string mash_text(const ReadContext& context, OptionsMenus& options, const ObjectRef& mash)
{
    auto button = spoken_button(context.language,
        live_button(context, options, context.ui.child(mash, "WL_Btn")), false);
    if (button.empty()) button = context.language.text("fish_button");
    auto phrase = context.language.text("fish_mash");
    if (const auto marker = phrase.find("%s"); marker != std::string::npos) phrase.replace(marker, 2, button);
    return phrase;
}

ObjectRef active_ring(Ui& ui, const ObjectRef& fish)
{
    const auto owned = ui.child(fish, "UIBattleRushSpeedCore");
    if (ui.rendered(owned)) return owned;
    ObjectRef ring;
    for (const auto& candidate : ui.instances("AT_UIBattleRushSpeedCore")) {
        if (!ui.rendered(candidate)) continue;
        if (ring) return {};
        ring = candidate;
    }
    return ring;
}

TimingTone approaching(float distance, float span)
{
    const float proximity = 1.0f - std::clamp(distance / span, 0.0f, 1.0f);
    return {0.15f + 0.15f * proximity, 0.6f + 0.8f * proximity};
}

std::string fishing_tips(Ui& ui, const ObjectRef& fish)
{
    const auto first = ui.child(fish, "UIMgameTips");
    const auto second = ui.child(fish, "UIMgameTips01");
    const auto instruction = [&](const ObjectRef& tip) {
        return ui.rendered(tip) ? ui.first_text(tip, {"TextBox_Tips"}) : std::string{};
    };
    const auto a = instruction(first);
    const auto b = instruction(second);
    return a == b ? a : phrase({a, b});
}

struct FishPacing {
    std::uint32_t speed, laps;
};
constexpr FishPacing original_pacing{0x3ac, 0x3b0};
// HD UAT_UIMgameFishing's reflected descriptors are the first two rows in
// the property table at 0x145531CB0. The phase-1 tick at 0x141E8C960 reads
// both fields and compares the finished-lap counter with the limit.
constexpr FishPacing remaster_pacing{0x3e4, 0x3e8};
constexpr std::uint32_t hd_completed_laps = 0x554;
constexpr float speed_factor = 0.5f;
constexpr std::int32_t lap_factor = 2;

bool assist_field(Unreal421& engine, const ObjectRef& type, const ObjectRef& declaring,
                  std::string_view name, std::string_view kind, std::uint32_t offset)
{
    const auto member = engine.field(type, name);
    if (!member || (declaring && (!member->descriptor.native || member->descriptor.object != declaring)))
        return false;
    const auto live = engine.describe(member->descriptor);
    return live && live->kind == kind && live->size == 4 && live->dimension == 1 && live->offset == offset;
}

std::optional<FishPacing> assist_layout(Unreal421& engine, const ObjectRef& owner)
{
    if (!engine.live(owner)) return {};
    const auto declaring = engine.hd() ? engine.find("/Script/AT.AT_UIMgameFishing") : ObjectRef{};
    if (engine.hd() && !engine.is_a(owner, declaring)) return {};
    const auto type = engine.capture(owner.type);
    const auto layout = engine.hd() ? remaster_pacing : original_pacing;
    if (!assist_field(engine, type, declaring, "CursorSpeed", "FloatProperty", layout.speed) ||
        !assist_field(engine, type, declaring, "CursorLapLimit", "IntProperty", layout.laps)) return {};
    return layout;
}

std::optional<bool> hd_hook_active(const ObjectRef& owner)
{
    // HD's hook-entry routine at 0x141E9CA90 arms this tick bit and resets
    // the lap counter. The lap-end tick and the stop routine clear the bit.
    const auto phase = read<std::int32_t>(owner.address + remaster.phase);
    const auto flags = read<std::uint8_t>(owner.address + 0x1e4);
    if (!phase || !flags) return {};
    return *phase == 1 && (*flags & 0x08) != 0;
}

template<class T>
void write_assist(Unreal421& engine, const ObjectRef& owner, std::uint32_t offset, T value)
{
    if (!engine.live(owner)) return;
    guarded_copy(reinterpret_cast<void*>(owner.address + offset),
        reinterpret_cast<std::uintptr_t>(&value), sizeof(value));
}

}

std::optional<float> MinigamePrompts::Motion::predict(const ObjectRef& next, float position,
                                                     Clock::time_point now)
{
    if (!std::isfinite(position)) {
        *this = {};
        return std::nullopt;
    }
    float future = position;
    if (next == object && now >= sampled) {
        const auto elapsed = now - sampled;
        const float delta = position - value;
        if (std::abs(delta) < 0.01f) {
            if (!still_since) still_since = sampled;
        } else {
            still_since.reset();
            if (elapsed >= 5ms && elapsed <= 500ms) {
                const auto seconds = std::chrono::duration<float>(elapsed).count();
                future += delta * reaction_seconds / seconds;
            }
        }
    } else {
        still_since.reset();
    }
    object = next;
    sampled = now;
    value = position;
    if (still_since && now - *still_since >= 200ms) return std::nullopt;
    return future;
}

void MinigamePrompts::clear_attempt()
{
    cursor_ = {};
    ring_ = {};
    fish_ = {};
    zone_.reset();
    phase_ = 0;
}

void MinigamePrompts::reset()
{
    restore_assist();
    clear_attempt();
    last_surface_.reset();
    result_seen_.reset();
    attempt_ = 0;
}

std::string MinigamePrompts::configured_hook_button(const ObjectRef& fish)
{
    if (!engine_ || !engine_->live(fish)) return {};
    const auto config = engine_->field(engine_->capture(fish.type), "ActionBtn00");
    if (!config || config->kind != "StructProperty" || config->dimension != 1) return {};
    const auto type = engine_->capture(engine_->property_type(*config));
    const auto keys = engine_->field(type, "KeyIdsForPad");
    if (!keys || keys->kind != "ArrayProperty" || keys->dimension != 1 ||
        keys->size != sizeof(UnrealArray) || keys->size > config->size ||
        keys->offset > config->size - keys->size) return {};
    const auto inner = engine_->inner_property(*keys);
    if (!inner || inner->size != 1 || inner->dimension != 1 ||
        (inner->kind != "EnumProperty" && inner->kind != "ByteProperty")) return {};
    const auto ids = read<UnrealArray>(fish.address + config->offset + keys->offset);
    if (!ids || !ids->data || ids->count <= 0 || ids->count > 16 || ids->capacity < ids->count) return {};
    for (std::int32_t i = 0; i < ids->count; ++i) {
        if (const auto id = read<std::uint8_t>(ids->data + i)) {
            if (const auto token = pad_token(*id); !token.empty()) return std::string(token);
        }
    }
    return {};
}

void MinigamePrompts::apply_assist(const ObjectRef& fish)
{
    if (!engine_ || !engine_->live(fish)) return;
    if (assist_.owner && assist_.owner != fish) {
        restore_assist();
        if (assist_.owner) return;
    }
    if (engine_->hd() && !hd_hook_active(fish).value_or(false)) {
        restore_assist();
        return;
    }

    const auto layout = assist_layout(*engine_, fish);
    if (!layout) return;
    const auto speed = read<float>(fish.address + layout->speed);
    const auto laps = read<std::int32_t>(fish.address + layout->laps);
    if (!speed || !std::isfinite(*speed) || *speed <= 0.0f ||
        !laps || *laps <= 0 || *laps > std::numeric_limits<std::int32_t>::max() / lap_factor) return;
    if (engine_->hd()) {
        const auto completed = read<std::int32_t>(fish.address + hd_completed_laps);
        if (!completed || *completed < 0 || *completed >= *laps) return;
    }

    assist_.owner = fish;
    if (!assist_.speed) assist_.speed = *speed;
    if (!assist_.laps) assist_.laps = *laps;
    if (*speed > *assist_.speed * (speed_factor + 0.05f))
        write_assist(*engine_, fish, layout->speed, *assist_.speed * speed_factor);
    if (*laps < *assist_.laps * lap_factor)
        write_assist(*engine_, fish, layout->laps, *assist_.laps * lap_factor);
}

void MinigamePrompts::restore_assist()
{
    const auto owner = assist_.owner;
    const auto layout = engine_ && owner ? assist_layout(*engine_, owner) : std::optional<FishPacing>{};
    if (layout) {
        if (assist_.speed && read<float>(owner.address + layout->speed) == *assist_.speed * speed_factor)
            write_assist(*engine_, owner, layout->speed, *assist_.speed);
        if (assist_.laps && read<std::int32_t>(owner.address + layout->laps) == *assist_.laps * lap_factor) {
            if (engine_->hd() && hd_hook_active(owner).value_or(true)) {
                const auto completed = read<std::int32_t>(owner.address + hd_completed_laps);
                // The tick checks equality. Keep the current limit until it
                // can be restored without passing the only end condition.
                if (!completed || *completed < 0 || *completed >= *assist_.laps) return;
            }
            write_assist(*engine_, owner, layout->laps, *assist_.laps);
        }
    }
    assist_ = {};
}

MinigameFrame MinigamePrompts::observe(const ReadContext& context, OptionsMenus& options)
{
    if (context.transition) {
        reset();
        return {};
    }
    auto& ui = context.ui;
    const auto now = context.now;
    const auto fish = ui.first_on_screen("AT_UIMgameFishing");
    const auto mash = ui.first_on_screen("AT_UIQteMashAlert");
    const auto popup = ui.first_on_screen("AT_UIMiniGamePop");
    if (fish || mash || popup) last_surface_ = now;
    if (last_surface_ && now - *last_surface_ < 30s) {
        if (ui.first_on_screen("Mgame_Result_C")) result_seen_ = now;
        if (result_seen_ && now - *result_seen_ < 3s) {
            restore_assist();
            clear_attempt();
            return {};
        }
    }

    MinigameFrame frame;
    const auto popup_text = popup ? phrase({ui.first_text(popup, {"TextTitle"}),
                                            ui.first_text(popup, {"TextSub"})}) : std::string{};
    if (fish) {
        apply_assist(fish);
        const auto core = active_ring(ui, fish);
        const auto hook_glyph = ui.child(fish, "Xcmn_Btn_Plat_00");
        const auto& timing = ui.hd() ? remaster : original;
        const auto native_phase = ui.raw<std::int32_t>(fish, timing.phase);
        const auto lo = ui.raw<float>(fish, timing.low);
        const auto hi = ui.raw<float>(fish, timing.high);
        const bool reel = core || native_phase == 2;
        const bool hook = !reel && (native_phase == 1 || (!native_phase && ui.rendered(hook_glyph)));
        const unsigned phase = reel ? 2 : hook ? 1 : 0;
        if (fish != fish_ || (hook && (phase_ != 1 || lo != zone_))) {
            cursor_ = {};
            ring_ = {};
            ++attempt_;
        }
        fish_ = fish;
        zone_ = lo;
        phase_ = phase;
        frame.focus.owner = core ? core : fish;
        frame.focus.detail = fishing_tips(ui, fish);
        if (reel) {
            cursor_ = {};
            if (core) {
                const auto glyph = live_button(context, options, ui.child(core, "Xcmn_Btn_Plat"));
                frame.focus.item = spoken_button(context.language, glyph, true);
            }
            if (frame.focus.item.empty() && native_phase == 2)
                frame.focus.item = context.language.text("fish_hooked");
            const bool live_ring = core && (!ui.hd() ||
                (native_phase == 2 && ui.raw<std::uint8_t>(core, 0x430) == 1 &&
                 ui.raw<std::uint8_t>(core, 0x431) == 0));
            if (live_ring) {
                const auto size = ui.raw<float>(core, timing.size);
                const auto target = ui.raw<float>(core, timing.target);
                if (size && target && std::isfinite(*target) && *target > 0.0f && *size > 0.0f) {
                    if (const auto future = ring_.predict(core, *size, now)) {
                        const float upper = ui.hd() ? *target : *target * 1.5f;
                        const float lower = ui.hd() ? 0.0f : *target * 0.5f;
                        const bool ready = ui.hd()
                            ? (*size < upper || (*future > 0.0f && *future < upper))
                            : (*future <= upper && *size >= lower);
                        if (ready) frame.tone = press_now;
                        else if (*size > *target) frame.tone = approaching(*size - upper, 540.0f);
                    }
                } else {
                    ring_ = {};
                }
            } else {
                ring_ = {};
            }
        } else if (hook) {
            ring_ = {};
            auto glyph = live_button(context, options, hook_glyph);
            if (glyph.token.empty() && ui.rendered(hook_glyph)) glyph.token = configured_hook_button(fish);
            frame.focus.item = spoken_button(context.language, glyph, true);
            if (native_phase == 1 && lo && hi && std::isfinite(*lo) && std::isfinite(*hi) && *hi > *lo) {
                if (const auto position = ui.raw<float>(fish, timing.cursor)) {
                    if (const auto future = cursor_.predict(fish, *position, now)) {
                        const auto within = [&](float value) { return value >= *lo && value <= *hi; };
                        if (within(*position) || within(*future)) frame.tone = press_now;
                        else frame.tone = approaching(*position < *lo ? *lo - *position : *position - *hi, 36.0f);
                    }
                } else {
                    cursor_ = {};
                }
            } else {
                cursor_ = {};
            }
        } else {
            cursor_ = {};
            ring_ = {};
        }
        frame.focus.selection_key = std::to_string(attempt_) + ':' + std::to_string(phase_);
        if (hook && !frame.focus.detail.empty()) frame.focus.selection_key += ':' + frame.focus.detail;
    } else {
        restore_assist();
        clear_attempt();
    }

    if (mash) {
        frame.focus.owner = mash;
        frame.focus.item = mash_text(context, options, mash);
        frame.focus.selection_key = "mash";
    }
    if (!popup_text.empty()) {
        if (!frame.focus.owner) {
            frame.focus.owner = popup;
            frame.focus.item = popup_text;
        } else {
            frame.focus.detail = phrase({popup_text, frame.focus.detail});
        }
    }
    return frame;
}

}
