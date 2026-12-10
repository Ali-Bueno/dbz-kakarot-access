#include "runtime.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <cstdio>
#include <mutex>
#include <utility>

namespace kakarot::native {
namespace {

using namespace std::chrono_literals;
constexpr std::uint16_t pad_back = 0x2000; // XInput B.

// Which program holds the foreground: executable and window class only, never a title.
std::string foreground_owner()
{
    const auto window = GetForegroundWindow();
    if (!window) return "no window";
    DWORD id{};
    GetWindowThreadProcessId(window, &id);
    std::string owner = "process " + std::to_string(id);
    if (const auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id)) {
        wchar_t path[MAX_PATH]{};
        DWORD size = MAX_PATH;
        if (QueryFullProcessImageNameW(process, 0, path, &size)) {
            std::wstring_view name(path, size);
            name.remove_prefix(name.find_last_of(L"\\/") + 1);
            char narrow[MAX_PATH * 3]{};
            const auto length = WideCharToMultiByte(CP_UTF8, 0, name.data(), static_cast<int>(name.size()),
                                                    narrow, sizeof narrow, nullptr, nullptr);
            if (length > 0) owner.assign(narrow, static_cast<std::size_t>(length));
        }
        CloseHandle(process);
    }
    char window_class[128]{};
    if (GetClassNameA(window, window_class, sizeof window_class) > 0)
        owner += " (" + std::string(window_class) + ")";
    return owner;
}

bool key_down(int key)
{
    return (GetAsyncKeyState(key) & 0x8000) != 0;
}

struct LogLine {
    std::filesystem::path path;
    std::string text;
};

void CALLBACK write_log(PTP_CALLBACK_INSTANCE, void* pending) noexcept
{
    // Pool callbacks run concurrently: unserialized appends tear lines into each other.
    static std::mutex writing;
    const std::unique_ptr<LogLine> line(static_cast<LogLine*>(pending));
    try {
        std::lock_guard lock(writing);
        std::ofstream file(line->path, std::ios::app | std::ios::binary);
        if (file) file << line->text << '\n';
    } catch (...) {
        // A diagnostic must never interrupt the reader or the game.
    }
}

}

Runtime::Runtime(Unreal421& engine, const std::filesystem::path& mod_directory,
                 std::filesystem::path log_path, std::filesystem::path user_data)
    : engine_(engine), mod_directory_(mod_directory), log_path_(std::move(log_path)),
      user_data_(std::move(user_data)), ui_(engine), engine_calls_(make_dialogue_engine(engine)),
      community_(&engine, [this](std::string_view id) { return engine_calls_->message(id); }),
      inventory_(engine),
      options_(&engine), characters_([this](const auto& c, auto glyph) { return options_.glyph(c, glyph); },
                  [this](std::string_view id) { return engine_calls_->message(id); }),
      books_(&engine), minigames_(&engine),
      support_([this](const auto& widget, const auto& animation) { return engine_calls_->animation_playing(widget, animation); }),
      descriptions_(engine), dialogue_(&engine),
      map_engine_(engine), map_(&map_engine_), navigation_(engine)
{
    register_readers();
}

void Runtime::register_readers()
{
    dispatcher_.set_formatter([this](const auto& c, auto text) { return options_.format_markup(c, text); });
    faults_.set_report([this](auto part, auto what, bool first) { report_fault(part, what, first); });
    dispatcher_.set_faults(&faults_);
    dispatcher_.set_commit([this](std::string_view adapter, const Focus& focus) {
        log("[KakarotAccess.Reloaded] screen -> " + (adapter.empty() ? std::string("none")
            : std::string(adapter) + (focus.screen.empty() ? "" : " | " + focus.screen)));
    });
    register_notice("questreward", Notice::Reward);
    dispatcher_.add("choicelist", [this](const auto& c) { return entry_.choice_list(c); });
    dispatcher_.add("memory", [this](const auto& c) { return shell_.memory(c); });
    dispatcher_.add("results", [this](const auto& c) { return books_.results(c); });
    dispatcher_.add("numberwin", [this](const auto& c) { return shell_.quantity(c); });
    dispatcher_.add("dialog", [this](const auto& c) { return entry_.dialog(c); });
    dispatcher_.add("gameover", [this](const auto& c) { return entry_.gameover(c); });
    dispatcher_.add("agreement", [this](const auto& c) { return entry_.agreement(c); });
    dispatcher_.add("pause", [this](const auto& c) { return shell_.pause(c); });
    register_notice("fishresult", Notice::FishResult);
    dispatcher_.add("fishing", [this](const auto& c) {
        auto sample = minigames_.observe(c, options_);
        fishing_tone_ = sample.tone;
        return std::move(sample.focus);
    });
    dispatcher_.add("choice", [this](const auto& c) { return dialogue_.choice(c); });
    register_notice("questwindow", Notice::QuestWindow);
    dispatcher_.add("dialogue", [this](const auto& c) { return dialogue_.read(c); });
    register_notice("telop", Notice::Telop);
    register_notice("questcard", Notice::QuestCard);
    register_notice("infoname", Notice::Intro);
    register_notice("place", Notice::Place);
    register_notice("assault", Notice::Assault);
    dispatcher_.add("tips", [this](const auto& c) { return options_.tips(c); });
    dispatcher_.add("loading", [this](const auto& c) { return shell_.loading(c); }, true);
    dispatcher_.add("tutorial", [this](const auto& c) { return shell_.guide(c, repeat_guide_); });
    dispatcher_.add("options", [this](const auto& c) { return options_.options(c); });
    dispatcher_.add("map", [this](const auto& c) { return map_.read(c); });
    dispatcher_.add("training", [this](const auto& c) { return shops_.training(c); });
    dispatcher_.add("develop", [this](const auto& c) { return shops_.develop(c); });
    dispatcher_.add("trainroom", [this](const auto& c) { return shops_.trainroom(c); });
    dispatcher_.add("shopcmn", [this](const auto& c) { return shops_.common(c); });
    dispatcher_.add("shopinfo", [this](const auto& c) { return shops_.info(c); });
    dispatcher_.add("questretry", [this](const auto& c) { return shops_.quest_retry(c); });
    dispatcher_.add("minigamerewards", [this](const auto& c) { return shops_.minigame_rewards(c); });
    dispatcher_.add("shoplist", [this](const auto& c) { return shops_.list(c); });
    dispatcher_.add("cooking", [this](const auto& c) { return shops_.cooking(c); });
    dispatcher_.add("shop", [this](const auto& c) { return shops_.shop(c); });
    dispatcher_.add("palette", [this](const auto& c) { return inventory_.palette(c, options_); });
    dispatcher_.add("itemuse", [this](const auto& c) { return inventory_.use_item(c); });
    dispatcher_.add("items", [this](const auto& c) { return inventory_.items(c); });
    dispatcher_.add("dragonballs", [this](const auto& c) { return inventory_.dragon_balls(c); });
    dispatcher_.add("skillcustom", [this](const auto& c) { return characters_.skill_custom(c); });
    dispatcher_.add("skilltree", [this](const auto& c) { return characters_.skill_tree(c); });
    dispatcher_.add("status", [this](const auto& c) { return characters_.status(c); });
    dispatcher_.add("characters", [this](const auto& c) { return characters_.roster(c); });
    dispatcher_.add("party", [this](const auto& c) { return characters_.party(c); });
    dispatcher_.add("compz", [this](const auto& c) { return books_.book(c); });
    dispatcher_.add("story", [this](const auto& c) { return shell_.story(c); });
    dispatcher_.add("dlc", [this](const auto& c) { return shell_.dlc(c); });
    dispatcher_.add("saveload", [this](const auto& c) { return entry_.save_load(c); });
    dispatcher_.add("tutorials", [this](const auto& c) { return options_.tutorials(c); });
    dispatcher_.add("community", [this](const auto& c) { return community_.read(c); });
    dispatcher_.add("pause", [this](const auto& c) { return shell_.pause(c, true); });
    dispatcher_.add("field", [this](const auto&) { return field_.focus(); });
    register_notice("battleresult", Notice::BattleResult);
    register_notice("toasts", Notice::Toast);
    dispatcher_.add("title", [this](const auto& c) { return entry_.title(c); });
}

void Runtime::register_notice(std::string_view id, Notice notice)
{
    dispatcher_.add(id, [this, notice](const auto& c) { return notices_.read(c, notice); });
    notice_ids_.emplace_back(std::string(id), notice);
}

bool Runtime::start()
{
    std::ifstream version_file(mod_directory_ / "version.txt");
    std::string version;
    if (std::getline(version_file, version) && !version.empty() && version.size() <= 100)
        log("[KakarotAccess.Reloaded] Native reader package " + version);
    settings_.load(user_data_);
    const auto resources = mod_directory_ / "Resources";
    language_.load(resources / "lang", settings_.language());
    if (!speech_.start(resources / "prism.dll", log_path_)) return false;
    speech_.set_braille(settings_.braille());
    if (!controller_.start()) log("Some native controller bindings are unavailable.");
    if (!audio_.start(resources / "sounds")) log("Native audio cues are unavailable.");
    return true;
}

bool Runtime::ready() const
{
    return speech_.ready();
}

void Runtime::log(std::string_view line)
{
    SYSTEMTIME time{};
    GetLocalTime(&time);
    char stamp[16]{};
    std::snprintf(stamp, sizeof stamp, "%02u:%02u:%02u.%03u ", unsigned{time.wHour}, unsigned{time.wMinute},
                  unsigned{time.wSecond}, unsigned{time.wMilliseconds});
    auto* pending = new LogLine{log_path_, stamp + std::string(line)};
    if (!TrySubmitThreadpoolCallback(&write_log, pending, nullptr)) delete pending;
}

std::uint64_t Runtime::speech_calls() const
{
    return speech_.calls();
}

void Runtime::report_fault(std::string_view part, std::string_view what, bool first)
{
    log("[KakarotAccess.Reloaded] reader fault in " + std::string(part) + ": " + std::string(what));
    if (first && speech_.ready()) speech_.say(language_.text("reader_fault"), false, true);
}

void Runtime::report_frame_fault(std::string_view what, unsigned count)
{
    log("[KakarotAccess.Reloaded] frame fault #" + std::to_string(count) + ": " + std::string(what));
    if (count == 1 && speech_.ready()) speech_.say(language_.text("reader_fault"), false, true);
}

void Runtime::write_census()
{
    SYSTEMTIME time{};
    GetLocalTime(&time);
    char name[48]{};
    std::snprintf(name, sizeof name, "census-%04u%02u%02u-%02u%02u%02u.txt", time.wYear, time.wMonth,
                  time.wDay, time.wHour, time.wMinute, time.wSecond);
    const auto text = screen_census(engine_, ui_, dispatcher_.active(), dispatcher_.focus());
    std::ofstream file(log_path_.parent_path() / name, std::ios::binary);
    file << text;
    const bool saved = static_cast<bool>(file);
    log(std::string("[KakarotAccess.Reloaded] census ") + (saved ? "written: " : "failed: ") + name);
    speech_.say(language_.text(saved ? "census_saved" : "census_failed"), true, true);
}

void Runtime::watch_engine_calls()
{
    const auto code = engine_.call_fault();
    if (!code || engine_fault_reported_) return;
    engine_fault_reported_ = true;
    char hex[16]{};
    std::snprintf(hex, sizeof hex, "0x%08lX", code);
    log(std::string("[KakarotAccess.Reloaded] game function call faulted (") + hex +
        "); further game function calls are disabled for this session.");
    if (speech_.ready()) speech_.say(language_.text("reader_engine_fault"), false, true);
}

void Runtime::suspend()
{
    dispatcher_.reset();
    config_.reset();
    entry_.reset();
    community_.reset();
    field_.reset();
    options_.reset();
    shell_.reset();
    keyhelp_.reset();
    notices_.reset();
    characters_.reset();
    shops_.reset();
    books_.reset();
    minigames_.reset();
    fishing_tone_.reset();
    tone_live_ = false;
    quest_.reset();
    battle_.reset();
    support_.reset();
    descriptions_.reset();
    dialogue_.reset();
    map_.reset();
    navigation_.reset();
    world_probe_ = {};
    world_muted_ = false;
    audio_.stop();
    controller_.release_controls();
    pad_pressed_ = pad_released_ = 0;
    pending_keys_ = 0;
}

unsigned Runtime::read_keys()
{
    constexpr unsigned ctrl = 1, shift = 2, alt = 4;
    const unsigned modifiers = (key_down(VK_CONTROL) ? ctrl : 0) |
        (key_down(VK_SHIFT) ? shift : 0) | (key_down(VK_MENU) ? alt : 0);
    struct Binding {
        int key;
        unsigned plain;
        unsigned control{};
        unsigned shifted{};
    };
    static constexpr Binding bindings[]{
        {VK_F1, Repeat}, {VK_F2, Controls, ToggleControls}, {VK_F8, TestVoice, Silence},
        {'M', 0, ToggleReader}, {VK_ESCAPE, Back}, {VK_F10, Objective},
        {VK_F11, StatNext, 0, StatPrevious}, {VK_F3, Radar, 0, Route},
        {VK_F5, Where, 0, Companion}, {'V', Picker}, {VK_F7, 0, Census},
        {VK_UP, Up}, {VK_DOWN, Down}, {VK_LEFT, Left}, {VK_RIGHT, Right}, {VK_RETURN, Confirm},
    };
    unsigned actions{};
    for (const auto& binding : bindings) {
        const bool down = key_down(binding.key);
        if (down && !key_down_[binding.key]) {
            if (modifiers == 0) actions |= binding.plain;
            else if (modifiers == ctrl) actions |= binding.control;
            else if (modifiers == shift) actions |= binding.shifted;
        }
        key_down_[binding.key] = down;
    }
    return actions;
}

void Runtime::read_action_prompt(const ReadContext& context, std::string_view active, Clock::time_point now)
{
    // The field's "B Talk" / "Examine" prompt appears when something can be
    // used. Say it once when it appears or changes; it flickers while moving,
    // so it must stay gone for a moment before the same prompt is said again.
    std::string text;
    if (active.empty() && context.gameplay && settings_.action_prompts_enabled()) {
        const auto core = ui_.child(ui_.first_on_screen("Xcmn_Action_Canvas_C"), "Ins_Core");
        if (ui_.rendered(core)) text = speak_text(ui_.first_text(core, {"Ins_Txt"}));
    }
    if (text.empty()) {
        if (action_spoken_.empty()) return;
        if (!action_gone_) action_gone_ = now;
        else if (now - *action_gone_ >= std::chrono::milliseconds(1500)) {
            action_spoken_.clear();
            action_gone_.reset();
        }
        return;
    }
    action_gone_.reset();
    if (text == action_spoken_) return;
    action_spoken_ = text;
    log("action prompt: " + text);
    speech_.say(std::move(text), false, true);
}

void Runtime::refresh_language()
{
    const auto table = ui_.at_path(ui_.root(UiRoot::GameInstance), {"MessageManager", "DataTable"});
    auto source = settings_.language() == "auto" ? ui_.path(table) : std::string(settings_.language());
    if (source.empty()) source = "auto";
    if (source == language_source_) return;
    language_source_ = source;
    language_.load(mod_directory_ / "Resources" / "lang", source);
    dispatcher_.reset();
    keyhelp_.reset();
}

void Runtime::read_config(ConfigEvent event)
{
    switch (event) {
    case ConfigEvent::Opened:
        speech_.drop_requeues();
        speech_.say(language_.text("cfg_title"), true, true);
        speech_.say(config_.repeat(settings_, language_), false, true);
        speech_.say(language_.text("cfg_hint"), false, true);
        break;
    case ConfigEvent::Closed:
        speech_.say(language_.text("cfg_closed"), true, true);
        break;
    case ConfigEvent::Changed:
        if (config_.option() == ConfigOption::Language) {
            language_source_.clear();
            refresh_language();
        }
        if (config_.option() == ConfigOption::Braille) speech_.set_braille(settings_.braille());
        if (!settings_.cues_enabled()) audio_.stop();
        else if (config_.option() == ConfigOption::CueVolume)
            audio_.ping(0.f, static_cast<float>(settings_.cue_gain()));
        [[fallthrough]];
    case ConfigEvent::Selection:
        speech_.say(config_.repeat(settings_, language_), true, true);
        break;
    case ConfigEvent::WriteFailed:
        log("[KakarotAccess.Reloaded] Could not save the mod settings.");
        speech_.say(config_.repeat(settings_, language_), true, true);
        break;
    case ConfigEvent::None:
        break;
    }
}

bool Runtime::submit(std::vector<Utterance> lines)
{
    if (lines.empty() || !speech_.ready()) return false;
    for (auto& line : lines) {
        if (line.protected_notice) speech_.say_protected(std::move(line.text));
        else speech_.say(std::move(line.text), line.interrupt, line.no_requeue);
    }
    return true;
}

void Runtime::read_map(const ReadContext& context, const ControllerSnapshot& pad, unsigned keys,
                       bool active)
{
    if (active) {
        if (keys & (Up | Left)) map_.key(MapKey::Previous);
        else if (keys & (Down | Right)) map_.key(MapKey::Next);
        else if (keys & Confirm) map_.key(MapKey::Select);
    }
    auto lines = map_.pad(context, pad, active);
    for (auto& line : lines) line.text = options_.format_markup(context, line.text);
    // Restore the world map's lazy icon wake only after the map reader has
    // observed its opening transition. Always yield to the player's pad.
    const bool map_waiting = reader_enabled_ && !context.transition && !context.gameplay &&
        (active || dispatcher_.active().empty()) && map_.stick_nudge(context.now).has_value();
    controller_.wake_world_map(map_waiting ? 35 : 0);
    if (!(keys & Silence)) submit(std::move(lines));
}

void Runtime::poll(const ControllerSnapshot& pad, const ControllerSnapshot& map_pad,
                   unsigned keys, Clock::time_point now)
{
    if (keys & Silence) speech_.stop();
    if (keys & TestVoice)
        speech_.say("Kakarot accessibility online. Screen reader: " + speech_.backend_name(), true, true);
    if (keys & ToggleReader) {
        reader_enabled_ = !reader_enabled_;
        dispatcher_.reset();
        speech_.say(language_.text(reader_enabled_ ? "reader_on" : "reader_off"), true, true);
    }
    if (keys & ToggleControls) {
        controls_auto_ = !controls_auto_;
        keyhelp_.reset();
        speech_.say(language_.text(controls_auto_ ? "keyhelp_auto_on" : "keyhelp_auto_off"), true, true);
    }

    ui_.begin_poll();
    const bool changing = transition_.active(now);
    if (!changing && now >= language_probe_) {
        language_probe_ = now + 2s;
        refresh_language();
    }
    const bool field_visible = !changing && static_cast<bool>(ui_.first_on_screen("AT_UIMiniMapRadar"));
    const auto last = dispatcher_.active();
    const bool was_field = last == "field";
    const bool competing = !last.empty() || navigation_.picker_open();
    const auto event = config_.step(pad, settings_, now, controller_.pad_hooked() && field_visible,
                                    competing, changing);
    read_config(event);
    if (config_.owns_pad()) {
        controller_.block_pad(125);
        audio_.stop();
        tone_live_ = false;
        ReadContext context{ui_, language_, now, field_visible, true};
        guarded("map", now, [&] { read_map(context, map_pad, 0, false); });
        if ((keys & Repeat) && config_.open()) speech_.say(config_.repeat(settings_, language_), true, true);
        return;
    }
    const bool input = pad.pressed != 0 || keys != 0;
    ReadContext context{ui_, language_, now, field_visible, changing, input};
    if (pad.connected && pad.packet != pad_packet_) {
        pad_packet_ = pad.packet;
        pad_used_ = now;
    }
    context.pad = pad.connected && pad_used_ && now - *pad_used_ < std::chrono::minutes(2);
    if (!reader_enabled_) {
        if (tone_live_) {
            audio_.tone_stop();
            tone_live_ = false;
        }
        minigames_.reset();
        map_.set_foreground({});
        guarded("map", now, [&] { read_map(context, map_pad, 0, false); });
        guarded("navigation", now, [&] { read_world(context, pad, keys, {}); });
        return;
    }
    if (!changing) guarded("field", now, [&] {
        field_.observe(context, was_field, competing && !was_field,
                       (keys & Back) || (pad.pressed & pad_back));
        // The player opened the menu and is already moving in it: an announcement from the field
        // (the objective) must not hold its reading back.
        if (field_.take_opened() && speech_.protected_now()) {
            log("[KakarotAccess.Reloaded] pause menu opened over a protected announcement; reading the menu");
            speech_.release_protection();
        }
    });
    guarded("entry", now, [&] { entry_.begin_poll(context); });
    repeat_guide_ = (keys & Repeat) && last.empty();
    if ((keys & Repeat) && last == "community") community_.request_repeat(now);
    const auto request = !changing && !(keys & Silence) && (keys & Repeat) ? ReadRequest::Repeat
        : !changing && !(keys & Silence) && (keys & Controls) ? ReadRequest::Controls : ReadRequest::Automatic;
    fishing_tone_.reset();
    auto utterances = dispatcher_.poll(context, request, speech_.protected_now() || (keys & Silence));
    const auto active = dispatcher_.active();
    if (active != last && !active.empty() && dispatcher_.focus().interrupt) speech_.drop_requeues();
    if (request == ReadRequest::Controls && utterances.empty())
        utterances.push_back({keyhelp_.read(context, options_), true, true});
    if (active == "dialogue" && request == ReadRequest::Automatic && dialogue_.voiced())
        utterances.clear();
    bool accepted = false;
    if (!(keys & Silence) && !utterances.empty()) {
        accepted = submit(std::move(utterances));
        if (!accepted) dispatcher_.retry();
    }
    const bool announced = accepted && request != ReadRequest::Controls;
    if (announced && active == "tutorial") shell_.guide_announced(dispatcher_.focus());
    if (announced) {
        for (const auto& [id, notice] : notice_ids_) {
            if (id == active) {
                notices_.announced(notice, dispatcher_.focus());
                break;
            }
        }
    }
    entry_.set_foreground(dispatcher_.focus(), announced);
    community_.set_foreground(active == "community" ? dispatcher_.focus() : Focus{}, announced);
    characters_.set_foreground(active == "status" || active == "party" || active == "skillcustom"
                                  ? dispatcher_.focus() : Focus{});
    shops_.set_foreground(active == "cooking" ? dispatcher_.focus() : Focus{}, announced);
    books_.set_foreground(active == "results" ? dispatcher_.focus() : Focus{}, announced);
    map_.set_foreground(active == "map" ? dispatcher_.focus() : Focus{});
    if (!changing && active == "fishing" && fishing_tone_ && settings_.cues_enabled()) {
        tone_live_ = audio_.tone(fishing_tone_->gain * static_cast<float>(settings_.cue_gain()),
                                 fishing_tone_->pitch);
    } else if (tone_live_) {
        audio_.tone_stop();
        tone_live_ = false;
    }
    if (last == "fishing" && active != "fishing") minigames_.reset();
    if (!changing && active == "community") guarded("community", now, [&] {
        auto movement = community_.navigate(context, pad.pressed);
        if (!movement.empty()) speech_.say(std::move(movement), true, true);
    });
    // The status sheet has no cursor of its own, so the d-pad steps the stat
    // blocks there (README); F11 / Shift+F11 do the same from the keyboard.
    constexpr std::uint16_t dpad_up = 0x0001, dpad_down = 0x0002;
    const int pad_step = active == "status" || active == "results" ? ((pad.pressed & dpad_down) ? 1 : (pad.pressed & dpad_up) ? -1 : 0) : 0;
    const int step = pad_step ? pad_step : (keys & StatNext) ? 1 : (keys & StatPrevious) ? -1 : 0;
    if (!changing && !(keys & Silence) && active == "results") guarded("results", now, [&] {
        constexpr std::uint16_t pad_x = 0x4000;
        auto text = books_.results_input(context, step, (pad.pressed & pad_x) != 0);
        if (!text.empty()) speech_.say(options_.format_markup(context, text), true, true);
    });
    if (!changing && !(keys & Silence)) guarded("skilltree", now, [&] {
        auto text = characters_.tree_zoom(context, active == "skilltree");
        if (!text.empty()) speech_.say(std::move(text), true, true);
    });
    if (!changing && !(keys & Silence) && active != "results" && step) guarded("status", now, [&] {
        auto text = characters_.status_step(context, step);
        if (!text.empty()) speech_.say(options_.format_markup(context, text), true, true);
    });
    if (!changing && !(keys & Silence)) {
        guarded("quest", now, [&] {
            const auto advance = quest_.update(context, active.empty() && !speech_.protected_now());
            navigation_.objective_changed(advance.advanced, advance.finished, settings_.autotrack_enabled(), now);
            if (!advance.announcement.empty())
                speech_.say_protected(options_.format_markup(context, advance.announcement));
        });
        guarded("battle", now, [&] {
            for (auto& line : battle_.read(context))
                speech_.say(std::move(line), false);
            if (support_.recovered(context) && settings_.cues_enabled())
                audio_.cue("support", 0.0f, static_cast<float>(settings_.cue_gain()));
        });
        guarded("action", now, [&] { read_action_prompt(context, active, now); });
        guarded("descriptions", now, [&] {
            const bool subtitle = active == "dialogue" || active == "choice";
            const bool combat = !field_visible && static_cast<bool>(ui_.first_on_screen("Battle_Hud_P_Main_C"));
            auto description = descriptions_.read(context, settings_.descriptions_enabled() && active != "loading",
                                                  subtitle, combat);
            if (auto trace = descriptions_.take_trace(); !trace.empty())
                log("[KakarotAccess.Reloaded] description " + trace);
            if (!description.empty()) speech_.say(std::move(description), false, true);
        });
    }
    guarded("navigation", now, [&] { read_world(context, pad, keys, active); });
    if (!changing && active == "map" && !(keys & Silence)) guarded("map", now, [&] {
        auto map_update = map_.update(context, speech_.protected_now());
        for (auto& line : map_update.speech) line.text = options_.format_markup(context, line.text);
        submit(std::move(map_update.speech));
        if (map_update.read_objective && !quest_.map_text().empty())
            speech_.say(options_.format_markup(context, quest_.map_text()), false, true);
        if (!map_update.diagnostic.empty()) log(map_update.diagnostic);
    });
    guarded("map", now, [&] { read_map(context, map_pad, keys, active == "map"); });
    if (!changing && !(keys & Silence) && !navigation_.picker_open() &&
        ((keys & Objective) || ((pad.pressed & 0x8000) && (pad.buttons & 0x0040)))) guarded("quest", now, [&] {
        auto text = race_status();
        if (text.empty()) text = quest_.read(context);
        speech_.say(options_.format_markup(context, text), true, true);
    });
    if (keys & Census) guarded("census", now, [&] { write_census(); });
    if (controls_auto_ && !changing && request != ReadRequest::Controls && !speech_.protected_now()) {
        guarded("keyhelp", now, [&] {
            const auto screen = dispatcher_.focus().interrupt && active != "loading" && active != "tips" &&
                active != "memory" && active != "dialogue" && active != "choice" ? active : std::string_view{};
            auto text = keyhelp_.observe(context, options_, screen);
            if (!text.empty()) speech_.say(std::move(text), false, true);
        });
    }
}

void Runtime::frame(bool foreground)
{
    const auto now = Clock::now();
    if (foreground_ != foreground) {
        foreground_ = foreground;
        speech_.set_foreground(foreground_);
        if (!foreground_) {
            // Reading and speech pause without focus; a controller may still drive the game.
            log("[KakarotAccess.Reloaded] game lost focus to " + foreground_owner() + "; reading paused");
            focus_lost_ = true;
            controller_.sample(false);
            suspend();
        } else {
            if (std::exchange(focus_lost_, false)) log("[KakarotAccess.Reloaded] game has focus again");
            // Start with the current levels so refocusing an already-held key
            // cannot trigger a reader action.
            read_keys();
            next_input_ = next_poll_ = now;
        }
    }
    if (!foreground_) return;
    watch_engine_calls();
    if (transition_.observe(engine_.world_observation(), now)) {
        log("[KakarotAccess.Reloaded] world transition; readers reset");
        speech_.flush_pending();
        suspend();
    }
    if (now < next_input_) return;
    next_input_ = now + 20ms;
    pending_keys_ |= read_keys();
    const auto physical = controller_.sample(true);
    auto pad = physical;
    pad_pressed_ |= pad.pressed;
    pad_released_ |= pad.released;
    if (now < next_poll_ && !config_.owns_pad() && !navigation_.picker_open() && pending_keys_ == 0) {
        const bool changing = transition_.active(now);
        const bool active_map = reader_enabled_ && dispatcher_.active() == "map";
        bool gameplay = false;
        if (map_.wants_pad(now, changing, active_map)) {
            ui_.begin_poll();
            gameplay = !changing && static_cast<bool>(ui_.first_on_screen("AT_UIMiniMapRadar"));
        }
        ReadContext context{ui_, language_, now, gameplay, changing, physical.pressed != 0};
        guarded("map", now, [&] { read_map(context, physical, 0, active_map); });
        return;
    }
    if (now >= next_poll_) next_poll_ = now + 100ms;
    pad.pressed = std::exchange(pad_pressed_, 0);
    pad.released = std::exchange(pad_released_, 0);
    poll(pad, physical, std::exchange(pending_keys_, 0), now);
}

}
