#pragma once

#include <atomic>
#include <cstdint>

namespace kakarot::native {

struct ControllerSnapshot {
    bool connected{};
    std::uint16_t buttons{};
    std::uint16_t pressed{};
    std::uint16_t released{};
    std::uint8_t lt{};
    std::uint8_t rt{};
    float lx{};
    float ly{};
    float rx{};
    float ry{};
    std::uint32_t packet{};
    std::uint64_t observed_at_ms{};
};

// One runtime thread owns lifecycle, leases and the single edge drain. The
// game's input pump can produce samples independently of that thread.
class Controller {
public:
    Controller() = default;
    ~Controller();
    Controller(const Controller&) = delete;
    Controller& operator=(const Controller&) = delete;

    bool start() noexcept;
    void stop() noexcept;
    ControllerSnapshot sample(bool foreground) noexcept;

    bool pad_hooked() const noexcept;
    bool keyboard_hooked() const noexcept;
    // Renew only while the player's modal owns its input. Zero releases the
    // matching lease immediately. Sampling alone never extends a lease.
    bool block_pad(std::uint32_t milliseconds) noexcept;
    bool block_keyboard(std::uint32_t milliseconds) noexcept;
    void wake_world_map(std::uint32_t milliseconds) noexcept;
    void release_controls() noexcept;

private:
    bool started_{};
    bool foreground_{};
};

// Development pipe only (`pad` command): holds these XInput buttons, triggers and stick
// values on the primary slot, on top of the physical controller, for the given time, so the game
// and the mod both see them. 0 ms releases. Returns true on the first use (the slot then stays
// connected at rest for the rest of the session).
bool inject_pad(std::uint16_t buttons, std::uint8_t left_trigger, std::uint8_t right_trigger,
                std::int16_t left_x, std::int16_t left_y, std::uint32_t milliseconds,
                std::int16_t right_x = 0, std::int16_t right_y = 0) noexcept;

// Unattended testing only (KAKAROT_TEST_PAD=1): tells the test driver where the
// race guidance points. Does nothing in a normal session.
void publish_test_aim(std::uint32_t target, float pan, float forward, const float (&position)[3],
                      const float (&point)[3]) noexcept;

namespace input_detail {

struct PadFrame {
    std::uint32_t packet{};
    std::uint16_t buttons{};
    std::uint8_t lt{};
    std::uint8_t rt{};
    std::int16_t lx{};
    std::int16_t ly{};
    std::int16_t rx{};
    std::int16_t ry{};
};

class PadCapture {
public:
    void record(PadFrame frame, std::uint64_t now_ms) noexcept;
    void disconnect() noexcept;
    ControllerSnapshot snapshot() const noexcept;
    void take_edges(ControllerSnapshot& snapshot) noexcept;

private:
    bool begin_write(std::uint32_t& sequence) noexcept;
    std::atomic<std::uint32_t> sequence_{};
    std::atomic<std::uint64_t> levels_{};
    std::atomic<std::uint64_t> sticks_{};
    std::atomic<std::uint64_t> seen_{};
    std::atomic<std::uint32_t> edges_{};
};

// A change in the game-facing state gets its own packet even when the physical
// controller hasn't published a new packet.
class PadPacketSequence {
public:
    std::uint32_t packet(std::uint32_t physical, unsigned mode) noexcept;

private:
    std::atomic<std::uint64_t> state_{};
};

}
}
