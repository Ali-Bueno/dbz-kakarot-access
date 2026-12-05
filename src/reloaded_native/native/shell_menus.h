#pragma once

#include "reader.h"

#include <set>

namespace kakarot::native {

class ShellMenus {
public:
    // behind: the low-priority HD entry that also accepts a pause left SelfHitTestInvisible.
    Focus pause(const ReadContext& context, bool behind = false);
    Focus memory(const ReadContext& context);
    Focus loading(const ReadContext& context);
    Focus dlc(const ReadContext& context);
    Focus story(const ReadContext& context);
    Focus quantity(const ReadContext& context);
    Focus guide(const ReadContext& context, bool repeat);
    void guide_announced(const Focus& focus);
    void reset();

private:
    struct Settled {
        bool ready(const ObjectRef& owner, const std::string& key);
        ObjectRef owner;
        std::string key;
        unsigned samples{};
    };

    Settled dlc_;
    Settled story_;
    ObjectRef loading_;
    Clock::time_point loading_at_{};
    std::string loading_text_;
    ObjectRef guide_;
    Clock::time_point guide_at_{};
    std::string guide_candidate_;
    // Every controls list already read this session. The game re-shows the
    // panel after each load, landing or take-off; the repeat key re-reads it.
    std::set<std::string> guide_spoken_;
    std::vector<ObjectRef> guide_headers_;
};

}
