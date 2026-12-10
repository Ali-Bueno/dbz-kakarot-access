#pragma once

#include "reader.h"

#include <utility>

namespace kakarot::native {

enum class CommunityPage { Board, Emblems };

class FieldMenu {
public:
    void reset();
    std::optional<CommunityPage> observe(const ReadContext& context,
                                         bool was_active, bool another_reader, bool back);
    const Focus& focus() const { return focus_; }
    // True once each time the ring appears.
    bool take_opened() { return std::exchange(just_opened_, false); }

private:
    Focus focus_;
    std::optional<CommunityPage> community_page_;
    Clock::time_point community_at_{};
    Clock::time_point back_at_{};
    unsigned settling_{};
    bool opened_{};
    bool just_opened_{};
    bool was_submenu_{};
};

}
