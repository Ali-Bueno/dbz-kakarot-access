#pragma once

#include "reader.h"

#include <functional>

namespace kakarot::native {

enum class QuestKind { Main, Sub };

struct QuestItem {
    QuestKind kind;
    std::string name;
    unsigned have;
    unsigned need;
};

struct QuestHudUpdate {
    std::string announcement;
    std::optional<QuestKind> advanced;
    std::optional<QuestKind> finished;
};

class QuestHud {
public:
    QuestHudUpdate update(const ReadContext& context, bool enabled);
    std::string read(const ReadContext& context) const;
    std::string map_text() const { return published_; }
    const std::vector<QuestItem>& requirements() const { return requirements_; }
    void reset();

private:
    struct Snapshot {
        ObjectRef host;
        std::array<std::string, 2> signatures;
        std::string text;
        std::vector<QuestItem> requirements;
    };
    static Snapshot sample(Ui& ui);
    std::array<std::string, 2> signatures_;
    std::array<Clock::time_point, 2> absent_{};
    std::array<bool, 2> was_present_{};
    std::vector<QuestItem> requirements_;
    std::string candidate_;
    std::string published_;
    Clock::time_point since_{};
    Clock::time_point next_{};
    bool seeded_{};
    // The last objectives announced, and, after a world transition, those announced before it: the
    // HUD keeps showing them in the next world until the quest there sets its own.
    std::array<std::string, 2> spoken_;
    std::array<std::string, 2> previous_;
};

// Tells when a support character's assist becomes available again after a use.
class SupportGauges {
public:
    using Playing = std::function<std::optional<bool>(const ObjectRef& widget, const ObjectRef& animation)>;

    explicit SupportGauges(Playing playing = {}) : playing_(std::move(playing)) {}
    bool recovered(const ReadContext& context);
    void reset();

private:
    struct Slot {
        ObjectRef widget;
        std::optional<bool> full;
    };
    Playing playing_;
    std::array<Slot, 2> slots_;
    Clock::time_point next_{};
    Clock::time_point seen_{};
};

class BattleHealth {
public:
    std::vector<std::string> read(const ReadContext& context);
    void reset();

private:
    struct Side {
        ObjectRef owner;
        std::string name;
        unsigned peak{};
        std::optional<unsigned> band;
    };
    std::array<Side, 2> sides_;
    Clock::time_point next_{};
};

}
