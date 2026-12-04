#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "audio.h"
#include "input.h"

#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {

using kakarot::native::Controller;
using kakarot::native::CueAudio;
using kakarot::native::input_detail::PadCapture;
using kakarot::native::input_detail::PadFrame;
using kakarot::native::input_detail::PadPacketSequence;

void expect(bool ok, std::string_view description)
{
    if (!ok) throw std::runtime_error(std::string(description));
}

void short_taps_survive_between_snapshots()
{
    PadCapture capture;
    constexpr std::uint16_t right = 0x0008;
    constexpr std::uint16_t confirm = 0x1000;
    capture.record({.packet = 8}, 100);
    capture.record({.packet = 9, .buttons = right}, 112);
    capture.record({.packet = 10}, 130);
    capture.record({.packet = 11, .buttons = confirm}, 156);

    auto frame = capture.snapshot();
    capture.take_edges(frame);
    expect(frame.connected && frame.packet == 11 && frame.observed_at_ms == 156,
           "snapshot carries the current connection, packet and observation time");
    expect(frame.buttons == confirm && frame.pressed == (right | confirm) && frame.released == right,
           "the up/down tap survives even though its button is no longer held");
    capture.take_edges(frame);
    expect(frame.pressed == 0 && frame.released == 0, "button edges drain exactly once");
}

void reconnect_baselines_held_buttons()
{
    PadCapture capture;
    constexpr PadFrame held{.packet = 4, .buttons = 0x2000, .lt = 45, .rt = 255,
                            .lx = -32768, .ly = 32767, .rx = 16384, .ry = 0};
    capture.record({}, 94);
    capture.record(held, 95);
    capture.disconnect();

    auto frame = capture.snapshot();
    capture.take_edges(frame);
    expect(!frame.connected && frame.pressed == 0 && frame.released == 0,
           "disconnect clears stale levels and edges");

    capture.record(held, 102);
    frame = capture.snapshot();
    capture.take_edges(frame);
    expect(frame.connected && frame.buttons == 0x2000 && frame.pressed == 0,
           "a reconnect carries held buttons without replaying them as presses");
    expect(frame.lt == 45 && frame.rt == 255 && frame.lx == -1.0f && frame.ly == 1.0f &&
           std::abs(frame.rx - 0.5f) < 0.001f && frame.ry == 0.0f,
           "all four axes and trigger byte levels survive the snapshot");

    capture.record({}, 109);
    frame = capture.snapshot();
    capture.take_edges(frame);
    expect(frame.released == 0x2000, "releasing the held button is still a physical edge");
}

void neutralization_has_distinct_game_packets()
{
    PadPacketSequence delivery;
    expect(delivery.packet(50, false) == 50, "untouched pads initially pass through");
    expect(delivery.packet(50, true) == 51, "starting the block changes the delivered packet");
    expect(delivery.packet(50, true) == 51, "repeated reads of a blocked packet are stable");
    expect(delivery.packet(51, true) == 52, "new physical packets remain distinct while blocked");
    expect(delivery.packet(51, false) == 53, "releasing the block changes the delivered packet");
    expect(delivery.packet(52, false) == 54, "the first physical press after release cannot alias the neutral packet");
    expect(delivery.packet(52, 2) == 55, "a map cursor wake publishes its own packet");
    expect(delivery.packet(52, 2) == 55, "the wake keeps a stable packet while there is no physical input");
    expect(delivery.packet(52, false) == 56, "ending the wake publishes the physical state again");
}

void inactive_runtime_passes_control_back()
{
    Controller controller;
    Controller other;
    // This executable imports the same pump API so hook install/restore can be
    // checked with a private, empty thread message queue.
    MSG message{};
    PeekMessageW(&message, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
    expect(controller.start() && controller.keyboard_hooked(), "initialization hooks the native message pump");
    expect(!other.start(), "a second controller cannot claim the same hooks");
    const auto frame = controller.sample(false);
    expect(!frame.connected && frame.buttons == 0 && frame.pressed == 0 && frame.released == 0,
           "a background runtime yields a neutral accessibility snapshot");
    expect(!controller.block_pad(1000) && !controller.block_keyboard(300),
           "a background runtime cannot acquire input leases");
    controller.stop();
    expect(!controller.keyboard_hooked() && other.start() && other.keyboard_hooked(),
           "stop lets a new runtime attach and own the message pump");
}

void unready_audio_is_silent()
{
    CueAudio audio;
    expect(!audio.start({}) && !audio.ready(), "missing cue files leave audio unready");
    expect(!audio.ping() && !audio.cue("enemy") && !audio.arrival() && !audio.tone(0.5f, 1.0f),
           "calls on an unready mixer are silent and safe");
    audio.tone_stop();
    audio.stop();
}

void output_device_probe(const std::filesystem::path& sounds)
{
    CueAudio audio;
    expect(audio.start(sounds) && audio.ready(), "XAudio2 accepted all required cue assets");
    expect(audio.ping(-1.0f, 0.0f, 0.5f) && audio.ping(1.0f, 0.0f, 2.0f),
           "XAudio2 accepted silent left and right beacon submissions");
    expect(audio.cue("item", 0.0f, 0.0f, 1.0f) && audio.cue("enemy", 0.0f, 0.0f, 1.0f) &&
           !audio.cue("missing"), "the shipped category buffers submit and unknown names stay silent");
    expect(audio.tone(0.0f, 1.0f) && audio.tone(0.0f, 2.0f),
           "XAudio2 accepted the loop and its in-place retune at zero volume");
    audio.tone_stop();
    audio.stop();
    expect(audio.ready(), "stopping playback keeps the mixer available for the next cue");
}

}

int wmain(int argc, wchar_t* argv[])
{
    try {
        short_taps_survive_between_snapshots();
        reconnect_baselines_held_buttons();
        neutralization_has_distinct_game_packets();
        inactive_runtime_passes_control_back();
        unready_audio_is_silent();
        if (argc == 2) output_device_probe(argv[1]);
        std::cout << "Controller capture, hook lifetime, packet and cue checks passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
