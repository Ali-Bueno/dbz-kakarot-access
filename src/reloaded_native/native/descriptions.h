#pragma once

#include "reader.h"

#include <utility>

namespace kakarot::native {

std::string cinematic_id(std::string_view asset);

class DescriptionClock {
public:
    std::string advance(std::string_view scene, double seconds, bool playing, bool enabled,
                        bool dialogue, const Language& language);
    void reset();
    // The last cue reached (scene, cue time, movie clock), for the log; cleared when taken.
    std::string take_trace() { return std::exchange(trace_, {}); }

private:
    std::string scene_;
    std::string trace_;
    std::size_t next_{};
    std::size_t end_{};
    double previous_{};
};

class Descriptions {
public:
    explicit Descriptions(Unreal421& engine) : engine_(engine) {}
    std::string read(const ReadContext& context, bool enabled, bool dialogue, bool battle);
    void reset();
    std::string take_trace() { return clock_.take_trace(); }

private:
    Unreal421& engine_;
    DescriptionClock clock_;
    std::unordered_map<std::uint64_t, std::string> named_sequences_;
};

}
