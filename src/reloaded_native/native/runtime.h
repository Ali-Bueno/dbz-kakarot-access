#pragma once

#include "audio.h"
#include "book_and_results.h"
#include "census.h"
#include "character_menus.h"
#include "community.h"
#include "descriptions.h"
#include "dialogue.h"
#include "dispatcher.h"
#include "entry_menus.h"
#include "field_menu.h"
#include "hud.h"
#include "input.h"
#include "inventory.h"
#include "keyhelp.h"
#include "map_menu.h"
#include "minigame_prompts.h"
#include "notices.h"
#include "options_menus.h"
#include "shell_menus.h"
#include "shop_menus.h"
#include "speech.h"
#include "world_navigation.h"

#include <filesystem>
#include <fstream>

namespace kakarot::native {

// One viewport thread owns game calls and menus. Speech schedules backend
// work on its own thread and never uses the Unreal interface.
class Runtime {
public:
    Runtime(Unreal421& engine, const std::filesystem::path& mod_directory,
            std::filesystem::path log_path, std::filesystem::path user_data);
    bool start();
    bool ready() const;
    void frame(bool foreground);
    void log(std::string_view line);
    std::uint64_t speech_calls() const;
    // Announces a fault that escaped every reader guard; the caller backs off.
    void report_frame_fault(std::string_view what, unsigned count);
    // Releases what the runtime installed in the game (input import patches, speech worker)
    // before a development host swaps the core. Destroy the runtime right after.
    void stop();
    // One development-pipe command (dev_commands.cpp, reference/dev-tools.md). Read-only except
    // `pad`, which presses buttons like a player would.
    std::string dev_command(std::string_view line);

private:
    template<typename Work>
    void guarded(std::string_view part, Clock::time_point now, Work&& work)
    {
        if (!faults_.available(part, now)) return;
        try {
            work();
        } catch (const std::exception& error) {
            faults_.fault(part, error.what(), now);
        } catch (...) {
            faults_.fault(part, "unknown exception", now);
        }
    }
    void report_fault(std::string_view part, std::string_view what, bool first);
    void watch_engine_calls();
    void register_readers();
    void register_notice(std::string_view id, Notice notice);
    void suspend();
    enum Key : unsigned {
        Repeat = 1u << 0, Controls = 1u << 1, ToggleControls = 1u << 2,
        TestVoice = 1u << 3, Silence = 1u << 4, ToggleReader = 1u << 5, Back = 1u << 6,
        Objective = 1u << 7, StatNext = 1u << 8, StatPrevious = 1u << 9,
        Radar = 1u << 10, Route = 1u << 11, Where = 1u << 12, Companion = 1u << 13,
        Picker = 1u << 14, Up = 1u << 15, Down = 1u << 16, Left = 1u << 17,
        Right = 1u << 18, Confirm = 1u << 19, Census = 1u << 20
    };
    void write_census();
    unsigned read_keys();
    void poll(const ControllerSnapshot& pad, const ControllerSnapshot& map_pad,
              unsigned keys, Clock::time_point now);
    void refresh_language();
    void read_action_prompt(const ReadContext& context, std::string_view active, Clock::time_point now);
    void read_config(ConfigEvent event);
    bool submit(std::vector<Utterance> lines);
    void read_map(const ReadContext& context, const ControllerSnapshot& pad, unsigned keys,
                  bool active);
    void read_world(const ReadContext& context, const ControllerSnapshot& pad, unsigned keys,
                    std::string_view active);
    void play_cue(const GuidanceCue& cue);
    void log_route(const std::optional<TerrainResult>& terrain, Clock::time_point now);
    std::string race_status() const;
    std::string player_state();

    Unreal421& engine_;
    std::filesystem::path mod_directory_;
    std::filesystem::path log_path_;
    std::filesystem::path user_data_;
    UnrealUi ui_;
    std::shared_ptr<DialogueEngine> engine_calls_;
    Language language_;
    Settings settings_;
    Speech speech_;
    Controller controller_;
    CueAudio audio_;
    FaultIsolation faults_;
    Dispatcher dispatcher_;
    WorldTransition transition_;
    bool engine_fault_reported_{};
    EntryMenus entry_;
    Community community_;
    FieldMenu field_;
    Inventory inventory_;
    OptionsMenus options_;
    CharacterMenus characters_;
    ShopMenus shops_;
    ConfigMenu config_;
    ShellMenus shell_;
    BookAndResults books_;
    MinigamePrompts minigames_;
    std::optional<TimingTone> fishing_tone_;
    KeyHelp keyhelp_;
    Notices notices_;
    QuestHud quest_;
    BattleHealth battle_;
    SupportGauges support_;
    Descriptions descriptions_;
    Dialogue dialogue_;
    UnrealMapEngine map_engine_;
    MapMenu map_;
    WorldNavigation navigation_;
    // Last logged route transition (status + reason), so fallbacks and replans are logged once.
    std::string route_logged_;
    std::optional<Clock::time_point> route_logged_at_;
    std::optional<Clock::time_point> route_planning_since_;
    bool route_stuck_spoken_{};
    CameraCompass compass_;
    // Last field guidance frame, for the development pipe's `route` command.
    struct RouteSnapshot {
        Clock::time_point at;
        FieldResponse field;
        std::optional<TerrainResult> terrain;
        std::string reason;
        std::optional<RadarFocus> tracking;
    };
    std::optional<RouteSnapshot> route_snapshot_;
    std::vector<std::pair<std::string, Notice>> notice_ids_;
    std::array<bool, 256> key_down_{};
    bool picker_keyboard_drain_{};
    // Field action prompt ("Talk", "Examine"): last spoken text and when it went away.
    std::string action_spoken_;
    std::optional<Clock::time_point> action_gone_;
    std::uint32_t pad_packet_{};
    std::optional<Clock::time_point> pad_used_;
    unsigned pending_keys_{};
    Clock::time_point next_input_{};
    Clock::time_point next_poll_{};
    Clock::time_point language_probe_{};
    Clock::time_point world_probe_{};
    std::string language_source_;
    bool foreground_{};
    bool focus_lost_{};
    bool reader_enabled_{true};
    bool controls_auto_{true};
    bool repeat_guide_{};
    bool world_muted_{};
    std::optional<RaceAim> race_aim_;
    bool tone_live_{};
    std::uint16_t pad_pressed_{};
    std::uint16_t pad_released_{};
};

}
