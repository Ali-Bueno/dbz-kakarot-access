#include "descriptions.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace kakarot::native {
namespace {

struct Cue {
    std::string_view scene;
    unsigned centiseconds;
    double before;
    std::string_view text;

    double seconds() const { return centiseconds / 100.0; }
};

constexpr Cue catalog[]{
#include "description_catalog.inc"
};

std::string uppercase_ascii(std::string_view input)
{
    std::string upper(input);
    for (auto& c : upper) {
        if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
    }
    return upper;
}

bool digits(std::string_view value)
{
    return std::ranges::all_of(value, [](char c) { return c >= '0' && c <= '9'; });
}

}

std::string cinematic_id(std::string_view asset)
{
    const auto upper = uppercase_ascii(asset);
    const auto name = std::string_view(upper);
    std::string clip;
    std::string demo;
    for (std::size_t i = 0; (i = name.find('C', i)) != std::string_view::npos; ++i) {
        const auto stem = name.substr(i);
        if (stem.size() < 16 || !digits(stem.substr(1, 2)) || stem[3] != '_' ||
            !digits(stem.substr(4, 3)) || stem.substr(7, 2) != "_S" ||
            !digits(stem.substr(9, 3))) continue;
        const auto end = stem.substr(12);
        if (end.size() >= 8 && end[0] == '_' && digits(end.substr(1, 3)) &&
            end.substr(4).starts_with("_MOV")) return std::string(stem.substr(0, 20));
        if (clip.empty() && end.starts_with("_MOV")) clip = stem.substr(0, 16);
        if (demo.empty() && end.starts_with("_GDM")) demo = stem.substr(0, 16);
    }
    return clip.empty() ? demo : clip;
}

void DescriptionClock::reset()
{
    *this = {};
}

std::string DescriptionClock::advance(std::string_view scene, double seconds, bool playing,
                                      bool enabled, bool dialogue, const Language& language)
{
    constexpr double grace = 0.35;
    if (!std::isfinite(seconds) || seconds < 0.0 || scene.empty()) {
        reset();
        return {};
    }
    if (scene != scene_ || seconds < previous_ - 0.50 || seconds > previous_ + 1.00) {
        const auto first = std::ranges::lower_bound(catalog, scene, {}, &Cue::scene);
        const auto last = std::ranges::upper_bound(catalog, scene, {}, &Cue::scene);
        scene_ = scene;
        next_ = first - std::begin(catalog);
        end_ = last - std::begin(catalog);
    }
    previous_ = seconds;
    if (!playing) return {};
    while (next_ < end_ && catalog[next_].seconds() < seconds - grace) ++next_;
    if (!enabled) {
        while (next_ < end_ && catalog[next_].seconds() <= seconds) ++next_;
        return {};
    }
    if (next_ == end_ || catalog[next_].seconds() > seconds) return {};
    const auto& cue = catalog[next_++];
    char trace[96]{};
    std::snprintf(trace, sizeof trace, " cue %.2f at %.2f", cue.seconds(), seconds);
    trace_ = std::string(cue.scene) + trace + (dialogue ? " (subtitle on screen, skipped)" : "");
    if (dialogue) return {};
    const auto key = "ad_" + std::string(cue.scene) + "_" + std::to_string(cue.centiseconds);
    const auto text = language.text(key);
    return text == key ? std::string(cue.text) : text;
}

void Descriptions::reset()
{
    clock_.reset();
    named_sequences_.clear();
}

std::string Descriptions::read(const ReadContext& context, bool enabled, bool dialogue, bool battle)
{
    if (!enabled || context.gameplay || context.transition) {
        if (context.transition) reset();
        else clock_.reset();
        return {};
    }
    auto& ui = context.ui;
    const auto world = engine_.current_world();
    if (!world) return {};
    for (const auto& actor : ui.instances("PreRenderDemoActor")) {
        if (engine_.world_for(actor) != world) continue;
        const auto player = ui.child(actor, "ManaPlayer");
        if (ui.playback_active(player) != true) continue;
        const auto source = ui.movie_source(player);
        const auto clip = cinematic_id(ui.path(source));
        const auto seconds = ui.playback_time(player, true);
        if (!seconds) return {};
        return clock_.advance(clip, *seconds, true, enabled, dialogue, context.language);
    }
    if (battle) return {};
    if (named_sequences_.size() > 256) named_sequences_.clear();
    for (const auto& actor : ui.instances("LevelSequenceActor")) {
        if (engine_.world_for(actor) != world) continue;
        auto [cached, inserted] = named_sequences_.try_emplace(actor.generation);
        if (inserted) cached->second = cinematic_id(ui.path(actor));
        const auto& scene = cached->second;
        if (!scene.ends_with("_GDM")) continue;
        const auto player = ui.child(actor, "SequencePlayer");
        const auto asset = ui.child(player, "Sequence");
        const auto label = uppercase_ascii(ui.name(asset ? asset : actor));
        if (label.find("_GDM_MASTER") == std::string::npos || ui.playback_active(player) != true) continue;
        if (const auto seconds = ui.playback_time(player, false))
            return clock_.advance(scene, *seconds, true, enabled, dialogue, context.language);
    }
    return {};
}

}
