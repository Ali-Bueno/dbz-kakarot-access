#include "guidance.h"
#include "race.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

using namespace kakarot::native;
using namespace std::chrono_literals;

void expect(bool ok, std::string_view description)
{
    if (!ok) throw std::runtime_error(std::string(description));
}

bool near(double a, double b)
{
    return std::abs(a - b) < 0.001;
}

template<typename Notice>
bool heard(std::span<const Notice> notices, Notice value)
{
    return std::find(notices.begin(), notices.end(), value) != notices.end();
}

void beacon_preserves_the_xv2_reference_shape()
{
    const auto east = heading_from_yaw(0);
    const auto north = heading_from_yaw(90);
    const auto right = relative_direction({}, {0, 1000, 0}, east);
    const auto left = relative_direction({}, {0, -1000, 0}, east);
    const auto behind = relative_direction({}, {-1000, 0, 0}, east);
    expect(right.bearing() == Bearing::Right && right.clock_hour() == 3u && near(right.pan, 1),
           "positive Unreal Y is hard right of a yaw-zero heading");
    expect(left.bearing() == Bearing::Left && left.clock_hour() == 9u && near(left.pan, -1),
           "negative Unreal Y is hard left of a yaw-zero heading");
    expect(behind.clock_hour() == 6u && near(behind_pitch(behind.forward), 0.7),
           "a centered rear target is pitched down");
    expect(relative_direction({}, {0, 1000, 0}, north).clock_hour() == 12u,
           "rotating to +Y puts the point ahead");
    const auto unknown = relative_direction({}, {0, 1000, 0}, {});
    expect(unknown.pan == 0 && behind_pitch(unknown.forward) == 1 && !unknown.clock_hour(),
           "missing camera data centers sound and leaves clock bearing unavailable");
    const auto fast = beacon_cadence(0);
    const auto slow = beacon_cadence(2e6);
    expect(near(fast.gain, 1) && fast.milliseconds == 100 && near(slow.gain, 0.4) && slow.milliseconds == 850,
           "beacon keeps the existing near and far gain and timing endpoints");
}

void field_keeps_arrival_on_the_final_visible_marker()
{
    FieldGuidance guide;
    FieldObservation input{.field_open = true, .world_identity = 7, .player = WorldPoint{},
                           .camera = heading_from_yaw(0), .target = FieldTarget{5, {0, 0, 700}},
                           .waypoint = WorldPoint{0, 800, 0}};
    auto frame = guide.update(input);
    expect(frame.cue && frame.cue->sound == GuidanceSound::Beacon && near(frame.cue->pan, 1),
           "steering pans to the validated waypoint");
    expect(frame.position && frame.position->distance_m == 7 && frame.position->height == HeightBand::Above &&
           frame.position->height_m == 7 && !frame.position->direction.known,
           "status measures the final marker's height and distance independently of steering");
    expect(heard(frame.speech(), FieldNotice::NearMarker) && !heard(frame.speech(), FieldNotice::Arrived),
           "a nearby marker on another floor leaves the beacon active");
    input.now += 500ms;
    input.player = WorldPoint{700, 0, 700};
    frame = guide.update(input);
    expect(frame.cue && frame.cue->sound == GuidanceSound::Beacon,
           "the same-floor quest marker seven meters away must keep guiding");
    input.now += 500ms;
    input.player = WorldPoint{0, 0, 640};
    frame = guide.update(input);
    expect(frame.cue && frame.cue->sound == GuidanceSound::Arrival && heard(frame.speech(), FieldNotice::AtMarker),
           "arrival is heard once at the actual same-floor marker");
    input.now += 100ms;
    expect(!guide.update(input).cue, "holding position cannot replay arrival");
    input.player = WorldPoint{1500, 0, 640};
    input.now += 100ms;
    guide.update(input);
    input.player = WorldPoint{0, 0, 640};
    input.now += 100ms;
    frame = guide.update(input);
    expect(frame.cue && frame.cue->sound == GuidanceSound::Arrival, "walking past the rearm radius allows a new arrival");

    input.target.reset();
    frame = guide.update(input);
    expect(frame.silence && !frame.cue && !frame.position && frame.speech().empty(),
           "a lost visible marker immediately clears its audio and speech state");
    input.field_open = false;
    expect(!guide.update(input).cue, "a closed field gate stays quiet");
}

void field_distinguishes_manual_pickups_and_marker_bounds()
{
    FieldGuidance guide;
    FieldObservation input{.field_open = true, .world_identity = 1, .player = WorldPoint{},
                           .camera = heading_from_yaw(0), .target = FieldTarget{1, {400, 0, 0}, FieldTargetKind::Pickup}};
    auto frame = guide.update(input);
    expect(frame.cue && frame.cue->sound == GuidanceSound::Beacon, "a pickup four meters away keeps pinging");
    input.now += 500ms;
    input.player = WorldPoint{280, 0, 0};
    expect(!heard(guide.update(input).speech(), FieldNotice::ArrivedPickup),
           "a pickup still over a meter away must keep guiding toward contact");
    input.player = WorldPoint{350, 0, 0};
    frame = guide.update(input);
    expect(heard(frame.speech(), FieldNotice::ArrivedPickup), "a tight pickup arrival offers the interaction prompt");

    input.target = FieldTarget{2, {500, 0, 400}, FieldTargetKind::GatheringArea};
    frame = guide.update(input);
    expect(heard(frame.speech(), FieldNotice::ArrivedArea), "a gathering patch uses its wider approach policy");

    input.target = FieldTarget{3, {1000, 0, 0}, FieldTargetKind::QuestMarker,
                              MarkerBounds{{1000, 0, 0}, {1100, 400, 150}}};
    input.player = WorldPoint{};
    expect(heard(guide.update(input).speech(), FieldNotice::Arrived),
           "known active trigger bounds can reach beyond the marker origin radius");
}

void checked_flight_uses_the_leg_altitude()
{
    FieldGuidance guide;
    FieldObservation input{.field_open = true, .world_identity = 1, .player = WorldPoint{},
                           .camera = heading_from_yaw(0),
                           .target = FieldTarget{1, {1000, 0, -500}},
                           .waypoint = WorldPoint{0, 100, 120}, .flight_waypoint = true};
    auto frame = guide.update(input);
    expect(frame.leg && frame.leg->height == HeightBand::Above && frame.position &&
           frame.position->height == HeightBand::Below && heard(frame.speech(), FieldNotice::FlightHeight) &&
           !heard(frame.speech(), FieldNotice::Height),
           "the flight cue climbs toward the checked bypass while the destination status stays below");
    input.now += 1500ms;
    input.player = WorldPoint{0, 100, 120};
    input.waypoint = WorldPoint{0, 100, -80};
    frame = guide.update(input);
    expect(frame.leg && frame.leg->height == HeightBand::Below && !frame.leg->direction.known &&
           heard(frame.speech(), FieldNotice::FlightHeight),
           "a checked vertical leg supplies a descent instruction without a fabricated horizontal turn");
}

void unverified_nearby_target_does_not_arrive()
{
    FieldGuidance guide;
    FieldObservation input{.field_open = true, .world_identity = 1, .player = WorldPoint{},
                           .camera = heading_from_yaw(0),
                           .target = FieldTarget{1, {65, 0, 0}, FieldTargetKind::Pickup},
                           .pause_steering = true, .allow_proximity_arrival = false};
    auto frame = guide.update(input);
    expect(frame.position && !frame.cue && !heard(frame.speech(), FieldNotice::ArrivedPickup),
           "closeness across an unverified leg neither sounds arrival nor points through the obstacle");
    input.allow_proximity_arrival = true;
    expect(heard(guide.update(input).speech(), FieldNotice::ArrivedPickup),
           "the audible arrival fires once the short approach is collision checked");
    input.target = FieldTarget{2, {65, 0, 0}, FieldTargetKind::Hunt};
    input.pause_steering = false;
    input.reticle_on_target = true;
    const auto hunt = guide.update(input);
    expect(hunt.cue && hunt.cue->sound == GuidanceSound::Beacon && heard(hunt.speech(), FieldNotice::OnTarget),
           "standing by a living animal retains aim guidance without declaring arrival");
}

void race_hud_owns_audio_and_announces_only_rendered_changes()
{
    RaceGuidance guide;
    RaceObservation input{.rendered_hud = true, .visible_checkpoint = "03/08",
                          .visible_limit_seconds = 9, .checkpoint = WorldPoint{1000, 11000, 0},
                          .player = WorldPoint{1000, 1000, 0}, .camera = heading_from_yaw(0)};
    const auto count = race_checkpoint_count(input.visible_checkpoint);
    expect(count && count->current == 3 && count->total == 8 &&
           race_timer_seconds("0'42.803") == 42u && !race_timer_seconds("unknown"),
           "numeric race HUD reads preserve the rendered count and timer");
    auto frame = guide.update(input);
    expect(frame.owns_audio && frame.checkpoint_distance_m == 100u && frame.cue &&
           frame.cue->sound == GuidanceSound::Beacon && near(frame.cue->pan, 1) && frame.cue->gain > 1,
           "race takes the beacon, panning at the checkpoint and lifting it over the engine audio");
    expect(heard(frame.speech(), RaceNotice::Checkpoint) && heard(frame.speech(), RaceNotice::LowTime),
           "opening counter and low timer are both conveyed");

    input.muted = true;
    input.now += 300ms;
    input.visible_checkpoint = "4/8";
    frame = guide.update(input);
    expect(frame.owns_audio && frame.silence && !frame.cue && frame.speech().empty(),
           "a pausing menu silences the race without handing its beacon to the quest radar");
    input.muted = false;
    input.now += 100ms;
    frame = guide.update(input);
    expect(heard(frame.speech(), RaceNotice::CheckpointChanged), "resuming reads the visible counter now shown");
    input.checkpoint = WorldPoint{};
    input.now += 100ms;
    frame = guide.update(input);
    expect(frame.owns_audio && !frame.cue && !frame.checkpoint_distance_m,
           "an all-zero checkpoint getter is still waiting for the course to load");
    input.now += 100ms;
    input.rendered_hud = false;
    frame = guide.update(input);
    expect(frame.owns_audio && !frame.cue && !frame.checkpoint_distance_m && frame.speech().empty(),
           "short HUD flickers preserve ownership without reporting hidden content");
    input.now += 1500ms;
    expect(!guide.update(input).owns_audio, "the field can resume after the HUD disappears for the grace period");
    input.rendered_hud = true;
    input.transition = true;
    expect(!guide.update(input).owns_audio, "map transition releases race ownership at once");
}

void secondary_cues_fit_between_beacons()
{
    RaceGuidance guide;
    const std::array rings{RaceRing{1, {3500, 1000, 0}}};
    RaceObservation input{.rendered_hud = true, .checkpoint = WorldPoint{1000, 16000, 0},
                          .player = WorldPoint{1000, 1000, 0}, .camera = heading_from_yaw(0),
                          .visible_rings = rings, .obstacle = RaceObstacle{-0.4f, 3000}};
    GuidanceTime primary{}, last_secondary{};
    unsigned beacons{}, obstacles{}, boosters{};
    for (int tick = 0; tick < 61; ++tick, input.now += 100ms) {
        const auto frame = guide.update(input);
        if (!frame.cue) continue;
        if (frame.cue->sound == GuidanceSound::Beacon) {
            primary = input.now;
            ++beacons;
        } else {
            expect(input.now - primary >= 200ms && input.now - primary <= 600ms &&
                   input.now - last_secondary >= 200ms, "secondary cues leave room for the checkpoint beacon");
            last_secondary = input.now;
            if (frame.cue->sound == GuidanceSound::Enemy) ++obstacles;
            else if (frame.cue->sound == GuidanceSound::Item) ++boosters;
        }
    }
    expect(beacons >= 8 && obstacles >= 3 && boosters >= 3,
           "nearby obstacles and visible boosts take turns while keeping the beacon's full cadence");
}

void fallen_robot_is_put_back_at_once()
{
    // The route runs along a deck 30 m up; the robot walks below it.
    constexpr std::array points{RacePathPoint{{0, 0, 3000}}, RacePathPoint{{10000, 0, 3000}},
                                RacePathPoint{{20000, 0, 3000}}};
    const std::array legs{RaceLeg{{20000, 0, 3000}, points}};
    RaceGuidance guide;
    RaceObservation input{.rendered_hud = true, .checkpoint = legs[0].checkpoint, .camera = heading_from_yaw(0),
                          .stick_pushed = true, .surveyed_course = legs};
    std::optional<RaceRecovery> recovered;
    GuidanceTime at{};
    for (int tick = 0; tick < 60 && !recovered; ++tick, input.now += 100ms) {
        // Still walking, so neither the stuck nor the no-progress rule applies yet.
        const WorldPoint player{1000.0 + 300.0 * tick, 0, 0};
        input.player = player;
        input.robot = RaceBody{player, heading_from_yaw(0)};
        recovered = guide.update(input).recover;
        at = input.now;
    }
    expect(recovered && near(recovered->position.z, 3000) && at <= GuidanceTime{} + 2s,
           "a robot that fell well below the route is put back on it within two seconds");

    // At the very end of a leg the route gives way to the checkpoint; a robot
    // stuck under it is still put back, onto the checkpoint.
    RaceGuidance end;
    input = {.rendered_hud = true, .checkpoint = legs[0].checkpoint,
             .player = WorldPoint{19500, 1000, 0}, .robot = RaceBody{{19500, 1000, 0}, heading_from_yaw(0)},
             .camera = heading_from_yaw(0), .stick_pushed = true, .surveyed_course = legs};
    recovered.reset();
    for (int tick = 0; tick < 120 && !recovered; ++tick, input.now += 100ms) recovered = end.update(input).recover;
    expect(recovered && near(recovered->position.x, 20000), "a robot stuck under the last checkpoint is moved onto it");

    // A robot race with no survey for this leg is never moved.
    RaceGuidance unknown;
    input.checkpoint = WorldPoint{90000, 0, 0};
    recovered.reset();
    for (int tick = 0; tick < 120 && !recovered; ++tick, input.now += 100ms) recovered = unknown.update(input).recover;
    expect(!recovered, "an unsurveyed leg never moves the robot");
}

void car_does_not_turn_back_for_a_missed_booster()
{
    // Driving north at 80 m/s; the booster is on the way to a checkpoint to
    // the west, but the car passes it 25 meters to its side.
    RaceGuidance guide;
    const std::array rings{RaceRing{7, {-2500, 0, 0}}};
    RaceObservation input{.rendered_hud = true, .checkpoint = WorldPoint{-20000, 5000, 0},
                          .visible_rings = rings};
    std::optional<RaceAim> early, late;
    for (int tick = 0; tick <= 6; ++tick, input.now += 100ms) {
        input.player = WorldPoint{0, -4800.0 + 800.0 * tick, 0};
        const auto frame = guide.update(input);
        if (tick == 2) early = frame.aim;
        late = frame.aim;
    }
    expect(early && early->target == RaceTarget::Booster && early->ring == 7, "the booster ahead is guided to");
    expect(late && late->target == RaceTarget::Checkpoint, "a booster passed at the side is dropped for the checkpoint");
    for (int tick = 0; tick < 5; ++tick, input.now += 100ms) late = guide.update(input).aim;
    expect(late && late->target == RaceTarget::Checkpoint, "the missed booster does not come back when the car slows");
}

void fast_car_is_told_to_brake_for_a_close_turn()
{
    RaceGuidance guide;
    RaceObservation input{.rendered_hud = true, .checkpoint = WorldPoint{-5000, 0, 0}};
    unsigned brakes{};
    for (int tick = 0; tick <= 20; ++tick, input.now += 100ms) {
        input.player = WorldPoint{0, -1000.0 + 600.0 * (tick % 4), 0};
        const auto frame = guide.update(input);
        for (const auto notice : frame.speech()) brakes += notice == RaceNotice::Brake;
    }
    expect(brakes == 1, "a checkpoint 50 meters to the side at speed asks for the brake once");

    RaceGuidance straight;
    input = {.rendered_hud = true, .checkpoint = WorldPoint{0, 7000, 0}};
    for (int tick = 0; tick <= 8; ++tick, input.now += 100ms) {
        input.player = WorldPoint{0, -2000.0 + 600.0 * tick, 0};
        for (const auto notice : straight.update(input).speech())
            expect(notice != RaceNotice::Brake, "a checkpoint straight ahead needs no brake");
    }
}

void surveyed_path_stops_at_a_launch()
{
    constexpr std::array points{RacePathPoint{{0, 0, 0}}, RacePathPoint{{2500, 0, 0}},
                                RacePathPoint{{5000, 0, 0}, RacePointFlag::Launch},
                                RacePathPoint{{6000, 0, 4000}}};
    const std::array legs{RaceLeg{{6000, 0, 4000}, points}};
    RacePath path;
    auto aim = path.aim({0, 0, 0}, legs[0].checkpoint, legs);
    expect(aim && near(aim->point.x, 1500) && !aim->launch_ahead, "walk 15 meters ahead along the surveyed route");
    aim = path.aim({4800, 0, 0}, legs[0].checkpoint, legs);
    expect(aim && near(aim->point.x, 5000) && near(aim->point.z, 0) && aim->launch_here && aim->launch_ahead,
           "unlaunched guidance stops at the foot of the booster");
    expect(!path.aim({5400, 0, 1200}, legs[0].checkpoint, legs),
           "verified height above the launch moves steering on to the checkpoint");
    expect(walking_robot_course().size() == 5 && walking_robot_course().front().points.size() > 1,
           "native Area03 contains all five surveyed legs");
}

void stuck_robot_is_put_back_on_the_route()
{
    constexpr std::array points{RacePathPoint{{0, 0, 0}}, RacePathPoint{{10000, 0, 0}},
                                RacePathPoint{{20000, 0, 0}}};
    const std::array legs{RaceLeg{{20000, 0, 0}, points}};
    RacePath path;
    const auto aim = path.aim({1000, 0, 0}, legs[0].checkpoint, legs);
    expect(aim && near(aim->ahead.x, 4500) && near(aim->ahead_yaw_degrees, 0),
           "the recovery point is 35 meters further along the route");

    for (const bool pushing : {false, true}) {
        RaceGuidance guide;
        RaceObservation input{.rendered_hud = true, .checkpoint = legs[0].checkpoint,
                              .player = WorldPoint{1000, 0, 0},
                              .robot = RaceBody{{1000, 0, 0}, heading_from_yaw(0)},
                              .camera = heading_from_yaw(0), .stick_pushed = pushing, .surveyed_course = legs};
        std::optional<RaceRecovery> recovered;
        GuidanceTime at{};
        for (int tick = 0; tick < 120 && !recovered; ++tick, input.now += 100ms) {
            recovered = guide.update(input).recover;
            at = input.now;
        }
        if (!pushing) {
            expect(!recovered, "a racer who has let go of the stick is never moved");
        } else {
            expect(recovered && near(recovered->position.x, 4500) && at >= GuidanceTime{} + 2s && at <= GuidanceTime{} + 9s,
                   "a robot that makes no progress while pushing is put back on the route further on");
        }
    }
}

}

void compass_names_the_settled_camera_point()
{
    expect(compass_point(*compass_degrees(*heading_from_yaw(-90))) == CompassPoint::North, "yaw -90 is north");
    expect(compass_point(*compass_degrees(*heading_from_yaw(0))) == CompassPoint::East, "yaw 0 is east");
    expect(compass_point(*compass_degrees(*heading_from_yaw(90))) == CompassPoint::South, "yaw 90 is south");
    expect(compass_point(*compass_degrees(*heading_from_yaw(180))) == CompassPoint::West, "yaw 180 is west");
    expect(compass_point(*compass_degrees(*heading_from_yaw(-135))) == CompassPoint::NorthWest, "yaw -135 is north-west");
    expect(compass_point(359.0) == CompassPoint::North && compass_point(337.0) == CompassPoint::NorthWest,
           "sectors wrap around north");

    CameraCompass compass;
    const GuidanceTime start{};
    expect(!compass.update(heading_from_yaw(-90), start), "entering the field is silent");
    expect(!compass.update(heading_from_yaw(-60), start + 100ms), "a camera still turning is not named");
    expect(!compass.update(heading_from_yaw(0), start + 200ms), "a camera still turning is not named");
    expect(!compass.update(heading_from_yaw(0), start + 400ms), "the settle wait has not passed");
    expect(compass.update(heading_from_yaw(1), start + 520ms) == CompassPoint::East, "a settled turn is named");
    expect(!compass.update(heading_from_yaw(1), start + 900ms), "the same point is named once");
    // Resting just past a boundary does not flip the name.
    expect(!compass.update(heading_from_yaw(25), start + 1000ms), "a small drift is not a new point");
    expect(!compass.update(heading_from_yaw(25), start + 1500ms), "hysteresis keeps the east name");
    expect(!compass.update(std::nullopt, start + 1600ms), "leaving the field resets");
    expect(!compass.update(heading_from_yaw(90), start + 1700ms), "re-entering is silent");
    expect(!compass.update(heading_from_yaw(90), start + 2500ms), "and stays silent while unchanged");
}

int main()
{
    try {
        beacon_preserves_the_xv2_reference_shape();
        field_keeps_arrival_on_the_final_visible_marker();
        field_distinguishes_manual_pickups_and_marker_bounds();
        checked_flight_uses_the_leg_altitude();
        unverified_nearby_target_does_not_arrive();
        race_hud_owns_audio_and_announces_only_rendered_changes();
        secondary_cues_fit_between_beacons();
        surveyed_path_stops_at_a_launch();
        stuck_robot_is_put_back_on_the_route();
        car_does_not_turn_back_for_a_missed_booster();
        fallen_robot_is_put_back_at_once();
        fast_car_is_told_to_brake_for_a_close_turn();
        compass_names_the_settled_camera_point();
        std::cout << "Field and race guidance fixtures passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
