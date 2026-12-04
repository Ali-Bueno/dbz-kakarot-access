#pragma once

#include "reader.h"

namespace kakarot::native {

enum class CommunityPage { Board, Emblems };

class FieldMenu {
public:
    void reset();
    std::optional<CommunityPage> observe(const ReadContext& context,
                                         bool was_active, bool another_reader, bool back);
    const Focus& focus() const { return focus_; }

private:
    Focus focus_;
    std::optional<CommunityPage> community_page_;
    Clock::time_point community_at_{};
    Clock::time_point back_at_{};
    unsigned settling_{};
    bool opened_{};
    bool was_submenu_{};
};

}
