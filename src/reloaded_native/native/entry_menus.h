#pragma once

#include "reader.h"

#include <unordered_set>

namespace kakarot::native {

class EntryMenus {
public:
    void begin_poll(const ReadContext& context);
    void set_foreground(const Focus& focus, bool announced = true);
    void reset();

    Focus choice_list(const ReadContext& context);
    Focus dialog(const ReadContext& context);
    Focus gameover(const ReadContext& context);
    Focus agreement(const ReadContext& context);
    Focus save_load(const ReadContext& context);
    Focus title(const ReadContext& context);

private:
    void clear_title();
    void clear_dialog();

    ObjectRef title_owner_;
    ObjectRef title_first_row_;
    Clock::time_point title_since_{};
    unsigned title_polls_{};
    bool title_settled_{};
    bool boot_done_{};

    ObjectRef agreement_owner_;
    std::optional<std::int32_t> agreement_document_;
    std::string agreement_language_;
    std::string agreement_page_key_;
    std::string agreement_page_text_;

    ObjectRef dialog_owner_;
    // A list window with no highlighted row (a reward sheet) is read as a
    // passive notice once it has stayed that way briefly.
    ObjectRef passive_list_;
    std::string passive_text_;
    Clock::time_point passive_since_{};
    std::optional<Clock::time_point> dialog_absent_;
    std::unordered_set<std::string> notice_lines_;
    std::vector<std::string> pending_notice_lines_;
};

}
