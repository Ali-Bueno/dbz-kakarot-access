#pragma once

#include "localization.h"
#include "ui.h"

#include <chrono>

namespace kakarot::native {

using Clock = std::chrono::steady_clock;

struct Focus {
    // An active surface may be waiting for its rendered selection. Keep the
    // owner in that case so a pooled background panel cannot take its place.
    ObjectRef owner;
    std::string screen;
    std::string item;
    std::string value;
    std::string detail;
    std::string controls;
    std::string selection_key;
    bool interrupt{true};
    bool no_requeue{true};
    bool protected_notice{};
    std::vector<std::string> announcements;
};

struct ReadContext {
    Ui& ui;
    const Language& language;
    Clock::time_point now;
    bool gameplay{};
    bool transition{};
    bool user_input{};
    // The player is on a controller: one is connected and sent input in the last two minutes.
    bool pad{};
};

}
