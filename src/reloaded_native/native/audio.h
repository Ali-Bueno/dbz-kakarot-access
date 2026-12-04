#pragma once

#include <filesystem>
#include <memory>
#include <string_view>

namespace kakarot::native {

// Initialize, use and destroy on the owning runtime thread. Each cue keeps a
// dedicated native voice so retriggering one sound leaves other cues alone.
class CueAudio {
public:
    CueAudio();
    ~CueAudio();
    CueAudio(const CueAudio&) = delete;
    CueAudio& operator=(const CueAudio&) = delete;

    bool start(const std::filesystem::path& sounds);
    bool ready() const noexcept;
    bool ping(float pan = 0.0f, float gain = 1.0f, float pitch = 1.0f) noexcept;
    bool cue(std::string_view name, float pan = 0.0f, float gain = 1.0f,
             float pitch = 1.0f) noexcept;
    bool arrival() noexcept;
    bool tone(float gain, float pitch) noexcept;
    void tone_stop() noexcept;
    void stop() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> mixer_;
};

}
