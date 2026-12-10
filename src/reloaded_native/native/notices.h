#pragma once

#include "reader.h"

namespace kakarot::native {

enum class Notice { Reward, QuestWindow, Telop, QuestCard, Intro, Place, Assault, BattleResult, Toast, FishResult, Count };

// The rewards listed on a side quest window (UAT_UIQuestSub), under their heading.
std::string quest_rewards(Ui& ui, const ObjectRef& window);

class Notices {
public:
    Focus read(const ReadContext& context, Notice notice);
    void announced(Notice notice, const Focus& focus);
    void reset();

private:
    struct Seen {
        Clock::time_point first;
        Clock::time_point last;
        unsigned samples{};
        bool spoken{};
    };
    struct State {
        ObjectRef owner;
        std::unordered_map<std::string, Seen> lines;
    };
    std::array<State, static_cast<std::size_t>(Notice::Count)> notices_;
};

}
