#pragma once

#include "reader.h"

#include <functional>
#include <unordered_map>

namespace kakarot::native {

class Community {
public:
    using Message = std::function<std::optional<std::string>(std::string_view id)>;

    explicit Community(Unreal421* engine = nullptr, Message message = {})
        : engine_(engine), message_(std::move(message)) {}

    Focus read(const ReadContext& context);
    std::string navigate(const ReadContext& context, std::uint16_t pressed);
    void request_repeat(Clock::time_point now);
    void set_foreground(const Focus& focus, bool announced = true);
    void reset();

private:
    struct Face {
        std::optional<bool> acquired;
        std::string name;
    };
    struct Socket {
        std::string label;
        std::string name;
        bool occupied{};
    };
    struct Carry {
        std::string name;
        std::optional<std::size_t> source;
    };
    struct Placement {
        std::optional<std::uint64_t> held;
        std::optional<Carry> hand;
        std::optional<Carry> released;
        std::vector<std::string> baseline;
        std::vector<std::string> candidate;
        Clock::time_point candidate_since{};
    };

    Face face(Ui& ui, const ObjectRef& emblem);
    std::string game_name(std::string_view id, std::string fallback);
    Socket socket(const ReadContext& context, const ObjectRef& panel,
                  std::size_t index, std::size_t count);
    Focus grid(const ReadContext& context, bool choosing);
    Focus board(const ReadContext& context, const ObjectRef& host,
                const ObjectRef& frame, std::int32_t mode);
    void observe_placement(const ReadContext& context, std::vector<std::string> names,
                           std::optional<std::uint64_t> held, std::string_view hand_name,
                           std::optional<std::size_t> source, bool ready);
    void clear_board();
    void queue(std::string text);

    Unreal421* engine_;
    Message message_;
    std::unordered_map<std::string, std::string> names_;
    ObjectRef foreground_;
    ObjectRef board_owner_;
    ObjectRef board_frame_;
    std::string board_title_;
    std::string spoken_summary_;
    std::string pending_summary_;
    std::string last_board_item_;
    // The board's action hint is spoken only when it changes, on the panel where it changed.
    std::string hint_spoken_;
    std::optional<std::size_t> hint_panel_;
    std::string last_subtitle_;
    std::vector<std::string> pending_details_;
    std::optional<Clock::time_point> repeat_at_;
    bool full_repeat_{};

    std::optional<std::uint64_t> hand_key_;
    std::string hand_name_;
    Clock::time_point next_hand_read_{};
    std::optional<std::size_t> held_hover_;
    std::optional<std::size_t> held_candidate_;
    unsigned held_samples_{};
    std::string nearest_candidate_;
    std::string nearest_text_;
    std::optional<std::size_t> nearest_panel_;
    Clock::time_point nearest_since_{};

    Placement placement_;
    Clock::time_point next_snapshot_{};
    Clock::time_point layout_until_{};
    std::string board_stats_;
    std::string stats_candidate_;
    Clock::time_point stats_until_{};
    std::optional<bool> last_busy_;
};

}
