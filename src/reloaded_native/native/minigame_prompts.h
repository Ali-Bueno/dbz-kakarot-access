#pragma once

#include "options_menus.h"

namespace kakarot::native {

struct TimingTone {
    float gain{};
    float pitch{};
};

struct MinigameFrame {
    Focus focus;
    std::optional<TimingTone> tone;
};

class MinigamePrompts {
public:
    explicit MinigamePrompts(Unreal421* engine = nullptr) : engine_(engine) {}

    MinigameFrame observe(const ReadContext& context, OptionsMenus& options);
    void reset();

private:
    struct Motion {
        std::optional<float> predict(const ObjectRef& object, float value, Clock::time_point now);
        ObjectRef object;
        float value{};
        Clock::time_point sampled{};
        std::optional<Clock::time_point> still_since;
    };

    struct Assist {
        ObjectRef owner;
        std::optional<float> speed;
        std::optional<std::int32_t> laps;
    };

    void apply_assist(const ObjectRef& fish);
    void restore_assist();
    std::string configured_hook_button(const ObjectRef& fish);
    void clear_attempt();

    Unreal421* engine_{};
    Assist assist_;
    Motion cursor_;
    Motion ring_;
    ObjectRef fish_;
    std::optional<float> zone_;
    std::optional<Clock::time_point> last_surface_;
    std::optional<Clock::time_point> result_seen_;
    std::uint64_t attempt_{};
    unsigned phase_{};
};

}
