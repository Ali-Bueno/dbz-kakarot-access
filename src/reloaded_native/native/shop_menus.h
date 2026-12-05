#pragma once

#include "reader.h"

namespace kakarot::native {

class ShopMenus {
public:
    Focus training(const ReadContext& context);
    Focus develop(const ReadContext& context);
    Focus trainroom(const ReadContext& context);
    Focus common(const ReadContext& context);
    Focus info(const ReadContext& context);
    Focus quest_retry(const ReadContext& context);
    Focus list(const ReadContext& context);
    Focus minigame_rewards(const ReadContext& context);
    Focus cooking(const ReadContext& context);
    Focus shop(const ReadContext& context);
    void set_foreground(const Focus& focus, bool announced);
    void reset();

private:
    struct Settle {
        bool observe(const ObjectRef& owner, std::string_view key, unsigned required);
        ObjectRef owner;
        std::string key;
        unsigned polls{};
    };

    Settle empty_training_;
    Settle cooking_entry_;
    Settle retry_;
    ObjectRef notice_owner_;
    std::string notice_text_;
    bool notice_spoken_{};
};

}
