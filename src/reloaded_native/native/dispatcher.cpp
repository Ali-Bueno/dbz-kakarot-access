#include "dispatcher.h"

namespace kakarot::native {

void Dispatcher::add(std::string_view id, Reader read, bool during_transition)
{
    adapters_.push_back({std::string(id), std::move(read), during_transition});
}

std::vector<Utterance> Dispatcher::poll(const ReadContext& context, ReadRequest request,
                                        bool speech_protected)
{
    active_.reset();
    current_ = {};
    for (std::size_t i = 0; i < adapters_.size(); ++i) {
        const auto& adapter = adapters_[i];
        if (context.transition && !adapter.during_transition) continue;
        auto focus = adapter.read(context);
        if (!focus.owner || !context.ui.live(focus.owner)) continue;
        active_ = i;
        current_ = std::move(focus);
        break;
    }
    if (!active_) {
        spoken_adapter_.reset();
        spoken_ = {};
        deferred_ = false;
        return {};
    }

    std::vector<Utterance> speech;
    const auto emit = [&](std::string_view text, bool interrupt) {
        auto line = format_ ? format_(context, text) : speak_text(text);
        if (!line.empty()) speech.push_back({std::move(line), interrupt,
            current_.no_requeue || request != ReadRequest::Automatic,
            current_.protected_notice && !interrupt});
    };
    if (request == ReadRequest::Controls) {
        emit(current_.controls, true);
        return speech;
    }
    if (current_.screen.empty() && current_.item.empty() && current_.value.empty() &&
        current_.detail.empty() && current_.announcements.empty()) return speech;
    if (speech_protected && request == ReadRequest::Automatic) {
        deferred_ = true;
        return {};
    }
    if (!current_.announcements.empty()) {
        const bool interrupt = request != ReadRequest::Automatic || current_.interrupt;
        for (const auto& line : current_.announcements) emit(line, speech.empty() && interrupt);
        return speech;
    }

    const bool entry = request == ReadRequest::Repeat || deferred_ ||
        spoken_adapter_ != active_ || spoken_.owner != current_.owner || spoken_.screen != current_.screen;
    const bool changed = entry || spoken_.selection_key != current_.selection_key ||
        spoken_.item != current_.item || spoken_.value != current_.value;
    const bool interrupt = request != ReadRequest::Automatic || current_.interrupt;
    if (changed) {
        const auto heading = entry && current_.screen != current_.item
            ? std::string_view(current_.screen) : std::string_view{};
        emit(phrase({heading, current_.item, current_.value}), interrupt);
    }
    if (changed || spoken_.detail != current_.detail) emit(current_.detail, speech.empty() && interrupt);
    spoken_ = current_;
    spoken_adapter_ = active_;
    deferred_ = false;
    return speech;
}

void Dispatcher::reset()
{
    current_ = {};
    spoken_ = {};
    active_.reset();
    spoken_adapter_.reset();
    deferred_ = false;
}

std::string_view Dispatcher::active() const
{
    return active_ ? std::string_view(adapters_[*active_].id) : std::string_view{};
}

bool WorldTransition::observe(std::optional<ObjectRef> sample, Clock::time_point now)
{
    using namespace std::chrono_literals;
    if (!sample) return false;
    if (!*sample) {
        if (!missing_since_) missing_since_ = now;
        const auto missing = now - *missing_since_;
        if (missing < 300ms) return false;
        if (missing < 60s) until_ = now + 2s;
        const bool retired = static_cast<bool>(world_);
        world_ = {};
        return retired;
    }
    missing_since_.reset();
    if (*sample == world_) return false;
    world_ = *sample;
    until_ = now + 2s;
    return true;
}

bool WorldTransition::active(Clock::time_point now) const
{
    return now < until_;
}

}
