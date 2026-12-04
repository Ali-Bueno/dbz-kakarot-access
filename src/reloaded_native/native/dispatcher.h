#pragma once

#include "reader.h"

#include <functional>

namespace kakarot::native {

enum class ReadRequest { Automatic, Repeat, Controls };

struct Utterance {
    std::string text;
    bool interrupt{};
    bool no_requeue{};
    bool protected_notice{};
};

class Dispatcher {
public:
    using Reader = std::function<Focus(const ReadContext&)>;
    using Format = std::function<std::string(const ReadContext&, std::string_view)>;

    // Register in foreground-to-background order.
    void add(std::string_view id, Reader read, bool during_transition = false);
    void set_formatter(Format format) { format_ = std::move(format); }
    std::vector<Utterance> poll(const ReadContext& context, ReadRequest request,
                                bool speech_protected);
    void reset();
    void retry() { deferred_ = true; }
    std::string_view active() const;
    const Focus& focus() const { return current_; }

private:
    struct Adapter {
        std::string id;
        Reader read;
        bool during_transition{};
    };
    std::vector<Adapter> adapters_;
    Format format_;
    std::optional<std::size_t> active_;
    std::optional<std::size_t> spoken_adapter_;
    Focus current_;
    Focus spoken_;
    bool deferred_{};
};

class WorldTransition {
public:
    // A disengaged optional means an unreadable sample. An empty ref means the
    // engine reports a null world pointer. Returns true on a confirmed edge.
    bool observe(std::optional<ObjectRef> sample, Clock::time_point now);
    bool active(Clock::time_point now) const;

private:
    ObjectRef world_;
    std::optional<Clock::time_point> missing_since_;
    Clock::time_point until_{};
};

}
