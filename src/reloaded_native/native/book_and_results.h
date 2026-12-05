#pragma once

#include "reader.h"

#include <functional>
#include <unordered_set>

namespace kakarot::native {

class BookAndResults {
public:
    struct Atlas {
        bool dynamic{};
        std::optional<float> index;
        std::optional<float> columns;
        std::optional<float> rows;
        std::optional<float> alpha;
    };
    using AtlasReader = std::function<Atlas(Ui&, const ObjectRef&)>;

    explicit BookAndResults(Unreal421* engine = nullptr, AtlasReader atlas_reader = {})
        : engine_(engine), atlas_reader_(std::move(atlas_reader)) {}

    Focus book(const ReadContext& context);
    Focus results(const ReadContext& context);
    void set_foreground(const Focus& focus, bool announced = true);
    void reset();

private:
    Atlas atlas(Ui& ui, const ObjectRef& image);
    std::string rank(Ui& ui, const ObjectRef& owner);
    std::string digits(Ui& ui, const ObjectRef& owner);
    void clear_results();

    Unreal421* engine_;
    AtlasReader atlas_reader_;
    ObjectRef book_page_;
    std::string book_heading_;
    std::string pending_heading_;
    unsigned heading_polls_{};

    ObjectRef results_owner_;
    std::optional<Clock::time_point> results_start_;
    Clock::time_point quiet_since_{};
    std::vector<std::string> visible_lines_;
    std::unordered_set<std::string> reported_;
    std::vector<std::string> pending_lines_;
};

}
