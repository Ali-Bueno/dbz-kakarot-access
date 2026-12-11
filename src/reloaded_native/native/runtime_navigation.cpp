#include "runtime.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <cmath>
#include <cstdio>

namespace kakarot::native {
namespace {

std::string_view compass_key(CompassPoint point)
{
    constexpr std::array<std::string_view, 8> keys{"compass_n", "compass_ne", "compass_e", "compass_se",
                                                   "compass_s", "compass_sw", "compass_w", "compass_nw"};
    return keys[static_cast<std::size_t>(point)];
}

std::string meters(const Language& language, unsigned distance)
{
    return format(language.text("nav_meters"), {std::to_string(distance)});
}

std::string bearing(const Language& language, const RelativeDirection& direction)
{
    const auto side = direction.bearing();
    if (!side) return {};
    switch (*side) {
    case Bearing::Ahead: return language.text("nav_ahead");
    case Bearing::Right: return language.text("nav_right");
    case Bearing::Behind: return language.text("nav_behind");
    case Bearing::Left: return language.text("nav_left");
    }
    return {};
}

std::string height(const Language& language, const FieldPositionReport& position)
{
    if (position.height == HeightBand::Level) return language.text("nav_height_level");
    return format(language.text(position.height == HeightBand::Above ? "nav_height_above" : "nav_height_below"),
                  {std::to_string(position.height_m)});
}

std::string direction(const Language& language, const FieldPositionReport& position)
{
    const auto hour = position.direction.clock_hour();
    if (!hour) return {};
    // Languages whose article agrees with the hour ("a la 1" vs "a las 3") override hour 1.
    constexpr std::string_view one = "nav_clock_1";
    if (*hour == 1) {
        if (auto text = language.text(one); text != one) return text;
    }
    return format(language.text("nav_clock"), {std::to_string(*hour)});
}

std::string target_label(const Language& language, const RadarFocus& focus)
{
    auto label = !focus.resolved_label.empty() ? focus.resolved_label :
        language.text(focus.label_key.empty() ? "nav_other" : focus.label_key);
    // A fish school is named by its catch; say what it is first so it is not taken for a rod spot.
    if (focus.label_key == "cat_fish_school" && !focus.resolved_label.empty())
        label = phrase({language.text(focus.label_key), label});
    if (focus.rare) label = format(language.text("animal_rare_fmt"), {label});
    if (focus.level) label = phrase({label, format(language.text("nav_level"), {std::to_string(*focus.level)})});
    return label;
}

std::string radar_focus(const Language& language, const RadarFocus& focus, bool category, bool index)
{
    std::string category_text;
    if (category && !focus.category_key.empty()) category_text = language.text(focus.category_key);
    const auto label = target_label(language, focus);
    std::string count;
    if (index && focus.count) count = format(language.text("pos"),
        {std::to_string(focus.index), std::to_string(focus.count)});
    return phrase({category_text, label, count, meters(language, focus.position.distance_m),
                   direction(language, focus.position), height(language, focus.position)});
}

std::string tracking(const Language& language, const RadarFocus& focus)
{
    const auto label = target_label(language, focus);
    return format(language.text("nav_tracking"), {label, std::to_string(focus.position.distance_m)});
}

std::string field_line(const Language& language, FieldNotice notice, const FieldResponse& field)
{
    switch (notice) {
    case FieldNotice::Direction:
        if (field.leg) return bearing(language, field.steering);
        return field.position ? phrase({bearing(language, field.steering),
                                       meters(language, field.position->distance_m)}) : std::string{};
    case FieldNotice::Height: return field.position ? height(language, *field.position) : std::string{};
    case FieldNotice::Distance:
        return field.position ? meters(language, field.position->distance_m) : std::string{};
    case FieldNotice::NearMarker:
        return field.position ? format(language.text("nav_near_marker"),
            {height(language, *field.position)}) : std::string{};
    case FieldNotice::Arrived: return language.text("nav_arrived");
    case FieldNotice::AtMarker: return language.text("nav_at_marker");
    case FieldNotice::ArrivedPickup: return language.text("nav_at_pickup");
    case FieldNotice::InteractionReady: return language.text("nav_arrived_pickup");
    case FieldNotice::FaceInteraction:
        return phrase({language.text("nav_face_interaction"), bearing(language, field.steering)});
    case FieldNotice::ArrivedArea: return language.text("nav_arrived_area");
    case FieldNotice::OnTarget: return language.text("nav_on_target");
    case FieldNotice::FlightHeight:
        if (!field.leg) return {};
        if (field.leg->height == HeightBand::Level) return language.text("nav_flight_hold");
        return format(language.text(field.leg->height == HeightBand::Above ? "nav_flight_climb" : "nav_flight_descend"),
                      {std::to_string(field.leg->height_m)});
    }
    return {};
}

std::string race_time(const Language& language, const RaceTimerReading& reading)
{
    if (!reading.seconds) return reading.text;
    const auto seconds = *reading.seconds;
    if (seconds < 60) return format(language.text("race_time_s"), {std::to_string(seconds)});
    return format(language.text("race_time_ms"), {std::to_string(seconds / 60), std::to_string(seconds % 60)});
}

std::string checkpoint_text(const Language& language, const RaceStatusReading& race)
{
    const auto count = race_checkpoint_count(race.checkpoint);
    const auto text = count ? format(language.text("race_count"),
        {std::to_string(count->current), std::to_string(count->total)}) : race.checkpoint;
    return text.empty() ? text : format(language.text("race_checkpoint"), {text});
}

}

// Route failures and replans, with their cause, independent of speech (which is muted, protected
// or rate-limited much of the time). The same transition is logged at most every 10 s.
void Runtime::log_route(const std::optional<TerrainResult>& terrain, Clock::time_point now)
{
    using namespace std::chrono_literals;
    const bool planning = terrain && terrain->status == TerrainStatus::Planning;
    if (planning && !route_planning_since_) route_planning_since_ = now;
    if (!planning && route_planning_since_) {
        const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(now - *route_planning_since_);
        route_planning_since_.reset();
        if (took >= 800ms) log("[KakarotAccess.Reloaded] route planning took " + std::to_string(took.count()) + " ms");
    }
    if (!terrain) return;
    const bool fallback = terrain->status == TerrainStatus::Fallback;
    if (!fallback && (terrain->status != TerrainStatus::Planning || terrain->reason.empty())) return;
    auto line = std::string(fallback ? "route fallback: " : "route replan: ") + std::string(terrain->reason);
    // A held state repeats every poll: log it once, and again only after 10 s without it.
    const bool repeat = line == route_logged_ && route_logged_at_ && now - *route_logged_at_ < 10s;
    route_logged_ = line;
    route_logged_at_ = now;
    if (repeat) return;
    log("[KakarotAccess.Reloaded] " + line +
        (terrain->movement == TerrainMovement::Flying ? " (flying)" : " (on foot)") +
        (fallback ? player_state() : std::string{}));
}

// What the route reader sees of the player, for a fallback whose cause is the player's own state.
std::string Runtime::player_state()
{
    const auto shown = ui_.at_path(ui_.root(UiRoot::Field), {"MapMng", "MinimapIns", "PlayerIns"});
    const auto controlled = ui_.at_path(ui_.root(UiRoot::Hud), {"PlayerOwner", "Pawn"});
    const auto number = [&](const ObjectRef& owner, std::string_view member) {
        const auto value = ui_.integer(owner, member);
        return value ? std::to_string(*value) : std::string("?");
    };
    return "; minimap player " + ui_.name(shown) + ", controlled " + ui_.name(controlled) + ", movement " +
        number(ui_.child(shown, "CharacterMovement"), "MovementMode") + ", collision " +
        number(shown, "bActorEnableCollision") + ", riding " + number(shown, "RidingState");
}

void Runtime::play_cue(const GuidanceCue& cue)
{
    if (!settings_.cues_enabled()) return;
    const auto gain = static_cast<float>(settings_.cue_gain()) * cue.gain;
    switch (cue.sound) {
    case GuidanceSound::Beacon: audio_.ping(cue.pan, gain, cue.pitch); break;
    case GuidanceSound::Item: audio_.cue("item", cue.pan, gain, cue.pitch); break;
    case GuidanceSound::Enemy: audio_.cue("enemy", cue.pan, gain, cue.pitch); break;
    case GuidanceSound::Arrival: audio_.arrival(); break;
    }
}

std::string Runtime::race_status() const
{
    const auto& race = navigation_.race_status();
    if (!race) return {};
    auto result = checkpoint_text(language_, *race);
    for (const auto& row : race->timers) {
        const auto time = race_time(language_, row);
        if (!time.empty()) result = phrase({result, row.title, time});
    }
    if (race->distance_m) result = phrase({result, meters(language_, *race->distance_m)});
    return result;
}

void Runtime::read_world(const ReadContext& context, const ControllerSnapshot& pad,
                         unsigned keys, std::string_view active)
{
    using namespace std::chrono_literals;
    const bool muted = (!active.empty() && active != "dialogue" && dispatcher_.focus().interrupt) ||
        dialogue_.cue_mute(context.now);
    const bool speaking = !(keys & Silence);
    if (context.transition) {
        controller_.release_controls();
        return;
    }
    if ((keys & Radar) && speaking) {
        const bool enabled = navigation_.toggle_radar();
        speech_.say(language_.text(enabled ? "nav_on" : "nav_off"), true, true);
    }
    if ((keys & Route) && speaking) {
        const bool enabled = navigation_.toggle_route();
        speech_.say(language_.text(enabled ? "nav_checked_route_orbs" : "nav_checked_route_direct"), true, true);
    }
    if (context.now >= world_probe_ || world_muted_ != muted ||
        (keys & (Radar | Route | Where | Companion))) {
        world_probe_ = context.now + 100ms;
        world_muted_ = muted;
        const bool stick = std::abs(pad.lx) >= 0.35f || std::abs(pad.ly) >= 0.35f;
        const auto guidance = navigation_.observe(context.ui,
            {context.now, context.gameplay, context.transition, muted, settings_.autotrack_enabled(), stick,
             quest_.requirements()});
        if (guidance.field.silence || guidance.race.silence) audio_.stop();
        if (const auto& aim = guidance.race.aim) {
            const float from[3]{float(aim->from.x), float(aim->from.y), float(aim->from.z)};
            const float point[3]{float(aim->point.x), float(aim->point.y), float(aim->point.z)};
            publish_test_aim(static_cast<std::uint32_t>(aim->target) + 1, aim->pan, aim->forward, from, point);
            const bool moved = !race_aim_ || ground_distance(race_aim_->point, aim->point) > 3000.0;
            if (!race_aim_ || race_aim_->target != aim->target || race_aim_->ring != aim->ring ||
                (aim->target != RaceTarget::Route && moved)) {
                constexpr const char* names[]{"checkpoint", "booster", "arrow", "route"};
                char line[200];
                std::snprintf(line, sizeof line, "[KakarotAccess.Reloaded] race aim -> %s at %.0f,%.0f,%.0f (%.0f m)",
                              names[static_cast<int>(aim->target)], aim->point.x, aim->point.y, aim->point.z,
                              distance(aim->from, aim->point) / 100.0);
                log(line);
            }
            race_aim_ = aim;
        } else {
            race_aim_.reset();
        }
        log_route(guidance.terrain, context.now);
        if (guidance.tracking_started)
            log("[KakarotAccess.Reloaded] radar target -> " + std::string(guidance.tracking_started->label_key) + " at " +
                std::to_string(guidance.tracking_started->position.distance_m) + " m (" + guidance.tracking_reason + ")");
        if (!guidance.hunt_report.empty())
            log("[KakarotAccess.Reloaded] hunting area reached: " + guidance.hunt_report);
        // Pushing without moving: tell the player once per episode how to get over it.
        if (guidance.terrain && guidance.terrain->stuck) {
            if (!route_stuck_spoken_) {
                route_stuck_spoken_ = true;
                log("[KakarotAccess.Reloaded] route stuck: pushing without moving");
                if (speaking && !muted && !navigation_.picker_open())
                    speech_.say(language_.text("nav_stuck"), false, true);
            }
        } else {
            route_stuck_spoken_ = false;
        }
        const auto turned = settings_.compass_enabled() ? compass_.update(guidance.camera, context.now) : std::nullopt;
        if (!settings_.compass_enabled()) compass_.reset();
        route_snapshot_ = RouteSnapshot{context.now, guidance.field, guidance.terrain,
            guidance.terrain ? std::string(guidance.terrain->reason) : std::string{}, navigation_.tracking()};
        if (!muted && !navigation_.picker_open()) {
            if (guidance.field.cue) play_cue(*guidance.field.cue);
            if (guidance.race.cue) play_cue(*guidance.race.cue);
            for (unsigned i = 0; i < guidance.explore_cue_count; ++i) play_cue(guidance.explore_cues[i]);
            if (speaking && !speech_.protected_now()) {
                if (guidance.announce_terrain && guidance.terrain) {
                    const auto& terrain = *guidance.terrain;
                    std::string_view key;
                    if (terrain.orb_event == OrbRouteEvent::Detour) key = "nav_guidance_detour";
                    else if (terrain.orb_event == OrbRouteEvent::Rejoin) key = "nav_guidance_rejoin";
                    else if (terrain.status == TerrainStatus::Planning) key = "nav_checked_route_planning";
                    else if (terrain.status == TerrainStatus::Fallback) {
                        key = terrain.movement == TerrainMovement::Ground ? "nav_checked_walk_unavailable" :
                            "nav_checked_route_unavailable";
                    }
                    else if (terrain.leaving) key = "nav_leaving_building";
                    else if (terrain.around) key = "nav_guidance_around";
                    else if (!terrain.orb_unavailable.empty()) key = "nav_guidance_orbs_unavailable";
                    if (!key.empty()) speech_.say(language_.text(key), false, true);
                }
                if (turned) speech_.say(language_.text(compass_key(*turned)), false, true);
                if (guidance.tracking_started)
                    speech_.say(tracking(language_, *guidance.tracking_started), false);
                if (guidance.side_objective_unavailable)
                    speech_.say(language_.text("nav_side_marker_unavailable"), false, true);
                if (guidance.sweep_done)
                    speech_.say(language_.text("radar_chain_done"), false, true);
                if (guidance.enemy_near)
                    speech_.say(radar_focus(language_, *guidance.enemy_near, false, false), false, true);
                if (!guidance.stealth_key.empty())
                    speech_.say(language_.text(guidance.stealth_key), false, true);
                if (guidance.aiming_at) {
                    const auto target = radar_focus(language_, *guidance.aiming_at, false, false);
                    speech_.say(phrase({language_.text("nav_aiming"), target}), false, true);
                }
                for (const auto notice : guidance.field.speech()) {
                    auto text = field_line(language_, notice, guidance.field);
                    if (!text.empty()) speech_.say(std::move(text), false, true);
                }
                if (const auto& status = navigation_.race_status(); status && status->recovered)
                    log(std::string("[KakarotAccess.Reloaded] race recover ") +
                        (status->recovered > 0 ? "placed the robot further along the route" : "FAILED"));
                for (const auto notice : guidance.race.speech()) {
                    std::string text;
                    switch (notice) {
                    case RaceNotice::Checkpoint:
                    case RaceNotice::CheckpointChanged:
                        if (navigation_.race_status()) text = checkpoint_text(language_, *navigation_.race_status());
                        break;
                    case RaceNotice::LowTime:
                        if (navigation_.race_status()) {
                            const auto& row = navigation_.race_status()->timers[1];
                            text = phrase({row.title, race_time(language_, row)});
                        }
                        break;
                    case RaceNotice::Booster: text = language_.text("race_booster"); break;
                    case RaceNotice::Brake: text = language_.text("race_brake"); break;
                    case RaceNotice::Stop: text = language_.text("race_stop"); break;
                    case RaceNotice::Jump: text = language_.text("race_jump"); break;
                    case RaceNotice::Recovered: text = language_.text("race_recover"); break;
                    }
                    if (!text.empty()) speech_.say(std::move(text), notice == RaceNotice::Jump ||
                                                    notice == RaceNotice::Stop || notice == RaceNotice::Recovered, true);
                }
                if (guidance.explore_focus) {
                    auto text = radar_focus(language_, *guidance.explore_focus, false, false);
                    if (!text.empty()) speech_.say(std::move(text), false, true);
                }
            }
        }
    }

    RadarCommand command = RadarCommand::None;
    if (keys & Picker) command = RadarCommand::Toggle;
    else if (keys & Back) command = RadarCommand::Stop;
    else if (keys & Confirm) command = RadarCommand::Select;
    else if (keys & Up) command = RadarCommand::PreviousItem;
    else if (keys & Down) command = RadarCommand::NextItem;
    else if (keys & Left) command = RadarCommand::PreviousCategory;
    else if (keys & Right) command = RadarCommand::NextCategory;
    const auto picker = navigation_.picker(context.ui, {context.now, pad, command, muted,
        controller_.pad_hooked(), controller_.keyboard_hooked()});
    if (!picker.summary.empty() || picker.notice == RadarNotice::Empty)
        log("[KakarotAccess.Reloaded] radar picker opened: " +
            (picker.summary.empty() ? std::string("nothing listed") : picker.summary));
    if (picker.notice == RadarNotice::Selected && picker.focus)
        log("[KakarotAccess.Reloaded] radar target -> " + std::string(picker.focus->label_key) + " at " +
            std::to_string(picker.focus->position.distance_m) + " m (chosen in the picker)");
    controller_.block_pad(picker.lease_pad ? 125 : 0);
    // The poll sees a closing key (Enter, Escape, V) before the game pumps its
    // WM_KEYDOWN, so keep filtering until that key is released; otherwise the
    // press that locks a target also talks to the nearest NPC.
    if (picker.lease_keyboard) picker_keyboard_drain_ = true;
    else if (!key_down_[VK_RETURN] && !key_down_[VK_ESCAPE] && !key_down_['V']) picker_keyboard_drain_ = false;
    controller_.block_keyboard(picker.lease_keyboard || picker_keyboard_drain_ ? 125 : 0);
    if (!speaking) return;
    std::string text;
    switch (picker.notice) {
    case RadarNotice::None:
        if ((keys & Repeat) && picker.focus) {
            text = radar_focus(language_, *picker.focus, true, true);
        }
        break;
    case RadarNotice::Waiting: text = language_.text("radar_loading"); break;
    case RadarNotice::LoadingTimeout: text = language_.text("radar_loading_timeout"); break;
    case RadarNotice::Opened:
    case RadarNotice::Category:
    case RadarNotice::Item:
        if (picker.focus) text = radar_focus(language_, *picker.focus, picker.notice != RadarNotice::Item, true);
        break;
    case RadarNotice::Empty: text = language_.text("radar_nothing"); break;
    case RadarNotice::Selected:
        if (picker.focus) text = tracking(language_, *picker.focus);
        break;
    case RadarNotice::Stopped: text = language_.text("nav_stopped"); break;
    case RadarNotice::Closed: break;
    case RadarNotice::Unavailable: text = language_.text("radar_menu_off"); break;
    case RadarNotice::ExploreOn: text = language_.text("explore_on"); break;
    case RadarNotice::ExploreOff: text = language_.text("explore_off"); break;
    }
    if (!text.empty()) speech_.say(std::move(text), true, true);
    if (keys & Where) {
        const auto current = navigation_.tracking();
        if (!current) {
            speech_.say(language_.text(navigation_.side_objective_missing() ? "nav_side_marker_unavailable" : "nav_no_target"),
                        true, true);
        } else {
            const auto status = navigation_.route_status();
            auto position = radar_focus(language_, *current, false, false);
            if (status == TerrainStatus::Fallback)
                position = phrase({position, language_.text("nav_checked_route_unavailable")});
            else if (status == TerrainStatus::Planning)
                position = phrase({position, language_.text("nav_checked_route_planning")});
            speech_.say(std::move(position), true, true);
        }
    }
    if ((keys & Companion) && !navigation_.picker_open() && !muted) {
        const auto companion = navigation_.cycle_companion(context.ui);
        std::string line;
        switch (companion.notice) {
        case CompanionNotice::Unavailable: line = language_.text("nav_no_companion"); break;
        case CompanionNotice::Tracking:
            if (companion.focus) {
                const auto& f = *companion.focus;
                line = phrase({format(language_.text("nav_companion"),
                                     {std::to_string(f.index), std::to_string(f.count)}),
                               radar_focus(language_, f, false, false)});
            }
            break;
        case CompanionNotice::Quest: line = language_.text("nav_quest_mode"); break;
        }
        if (!line.empty()) speech_.say(std::move(line), true, true);
    }
}

}
