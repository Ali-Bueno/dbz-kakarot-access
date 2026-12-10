#include "hud.h"

#include <algorithm>
#include <charconv>
#include <limits>

namespace kakarot::native {
namespace {

using namespace std::chrono_literals;
constexpr std::array quest_types{QuestKind::Main, QuestKind::Sub};

std::optional<unsigned> number(std::string_view text)
{
    unsigned value{};
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size()) return {};
    return value;
}

std::optional<std::array<unsigned, 2>> fraction(std::string text)
{
    std::erase(text, ' ');
    const auto split = text.find('/');
    if (split == std::string::npos) return {};
    const auto view = std::string_view(text);
    const auto left = number(view.substr(0, split));
    const auto right = number(view.substr(split + 1));
    if (!left || !right) return {};
    return std::array{*left, *right};
}

unsigned health_band(unsigned percent)
{
    constexpr std::array bands{100u, 75u, 50u, 25u, 5u, 1u, 0u};
    for (std::size_t i = 1; i < bands.size(); ++i) {
        if (percent > bands[i]) return bands[i - 1];
    }
    return 0;
}

std::optional<unsigned> health_value(std::string text)
{
    std::erase_if(text, [](unsigned char c) { return c < '0' || c > '9'; });
    return number(text);
}

}

QuestHud::Snapshot QuestHud::sample(Ui& ui)
{
    Snapshot result;
    result.host = ui.first_on_screen("Quest_Navi_C");
    if (!result.host) return result;
    for (std::size_t group = 0; group < quest_types.size(); ++group) {
        const auto heading = group == 0
            ? ui.first_text(result.host, {"Txt_Main00", "Txt_Title", "WL_MainQuestListTitle"})
            : ui.first_text(result.host, {"Txt_Sub00", "WL_SubQuestListTitle"});
        auto line = heading;
        auto signature = speak_text(heading);
        for (unsigned i = 0; i < 3; ++i) {
            const auto row = ui.child(result.host, (group == 0 ? "Quest_Navi_M0" : "Quest_Navi_S0") +
                std::to_string(i));
            if (!ui.rendered(row)) continue;
            const auto first = ui.first_text(row, {"Txt_List_00"});
            const auto second = ui.first_text(row, {"Txt_List_01"});
            if (first.empty()) continue;
            const auto first_count = fraction(speak_text(first));
            const auto second_count = fraction(speak_text(second));
            const auto display = first_count && !second.empty() ? second + ' ' + first : phrase({first, second});
            line = phrase({line, display});
            const auto& name = first_count ? second : first;
            signature = phrase({signature, speak_text(name)});
            const auto& count = first_count ? first_count : second_count;
            if (!name.empty() && count && (*count)[0] < (*count)[1])
                result.requirements.push_back({quest_types[group], name, (*count)[0], (*count)[1]});
        }
        result.signatures[group] = std::move(signature);
        if (!line.empty()) {
            if (!result.text.empty()) result.text += ". ";
            result.text += line;
        }
    }
    return result;
}

QuestHudUpdate QuestHud::update(const ReadContext& context, bool enabled)
{
    if (!enabled || !context.gameplay || context.transition) {
        candidate_.clear();
        since_ = {};
        absent_ = {};
        requirements_.clear();
        return {};
    }
    if (context.now < next_) return {};
    next_ = context.now + 300ms;
    const auto state = sample(context.ui);
    if (!state.host) {
        candidate_.clear();
        since_ = {};
        return {};
    }
    requirements_ = state.requirements;
    QuestHudUpdate update;
    for (std::size_t i = 0; i < quest_types.size(); ++i) {
        if (!state.signatures[i].empty()) {
            absent_[i] = {};
            continue;
        }
        if (!was_present_[i]) continue;
        if (absent_[i] == Clock::time_point{}) absent_[i] = context.now;
        if (context.now - absent_[i] >= 900ms) {
            was_present_[i] = false;
            signatures_[i].clear();
            published_.clear();
            update.finished = quest_types[i];
        }
    }
    const auto combined = state.signatures[0] + '\n' + state.signatures[1];
    if (state.text.empty() || combined != candidate_) {
        candidate_ = combined;
        since_ = context.now;
        return update;
    }
    if (context.now - since_ < 300ms) return update;
    bool changed = false;
    for (std::size_t i = 0; i < quest_types.size(); ++i) {
        const auto& signature = state.signatures[i];
        if (signature.empty()) continue;
        if (signature != signatures_[i]) {
            const bool leftover = signature == previous_[i];
            if (seeded_ && !leftover && !update.advanced) update.advanced = quest_types[i];
            changed |= !leftover;
            signatures_[i] = signature;
        }
        spoken_[i] = signature;
        previous_[i].clear();
        was_present_[i] = true;
    }
    seeded_ = true;
    published_ = state.text;
    if (changed) update.announcement = state.text;
    return update;
}

std::string QuestHud::read(const ReadContext& context) const
{
    const auto live = sample(context.ui);
    if (!live.text.empty()) return live.text;
    if (!live.host && !context.gameplay && !published_.empty()) return published_;
    return context.language.text("objective_none");
}

void QuestHud::reset()
{
    // Already spoken where the player comes from: not news, and possibly no longer the objective.
    auto spoken = std::move(spoken_);
    *this = {};
    previous_ = spoken;
    spoken_ = std::move(spoken);
}

// The game loops WA_FullSupport on a support portrait while its recast gauge is full
// (Ghidra 0x1414b6a10) and stops it when the assist is used.
bool SupportGauges::recovered(const ReadContext& context)
{
    if (context.transition) {
        reset();
        return false;
    }
    if (!playing_ || context.now < next_) return false;
    next_ = context.now + 250ms;
    const auto hud = context.ui.first_on_screen("Battle_Hud_P_Main_C");
    if (!hud) {
        // A super attack hides the HUD for a few seconds; a longer absence is another battle.
        if (context.now - seen_ >= 10s) slots_ = {};
        return false;
    }
    seen_ = context.now;
    bool any = false;
    constexpr std::string_view members[] = {"WL_BattleHudSpo00", "WL_BattleHudSpo01"};
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        auto& slot = slots_[i];
        const auto widget = context.ui.child(hud, members[i]);
        if (widget != slot.widget) slot = {widget};
        if (!context.ui.rendered(widget)) continue;
        const auto full = playing_(widget, context.ui.child(widget, "WA_FullSupport"));
        if (!full) continue;
        any = any || (slot.full == false && *full);
        slot.full = full;
    }
    return any;
}

void SupportGauges::reset()
{
    slots_ = {};
    next_ = seen_ = {};
}

std::vector<std::string> BattleHealth::read(const ReadContext& context)
{
    if (context.transition) {
        reset();
        return {};
    }
    if (context.now < next_) return {};
    next_ = context.now + 250ms;
    const auto player = context.ui.first_on_screen("Battle_Hud_P_Main_C");
    if (!player) {
        sides_ = {};
        return {};
    }
    const std::array active{player, context.ui.first_on_screen("Battle_Hud_E_Main_C")};
    std::vector<std::string> output;
    for (std::size_t i = 0; i < active.size(); ++i) {
        const auto& owner = active[i];
        const auto hp = health_value(context.ui.first_text(owner, {"Txt_Num_Hp"}));
        auto& side = sides_[i];
        if (!hp) {
            side = {};
            continue;
        }
        auto name = context.ui.first_text(owner, {"Txt_Name_Char"});
        if (owner != side.owner || (!name.empty() && !side.name.empty() && side.name != name)) {
            side = {};
            side.owner = owner;
        }
        if (!name.empty()) side.name = name;
        side.peak = std::max(side.peak, *hp);
        if (!side.peak) continue;
        const auto percent = static_cast<unsigned>((std::uint64_t(*hp) * 100 + side.peak / 2) / side.peak);
        const auto band = health_band(percent);
        if (side.band && *side.band != band) {
            const auto amount = std::to_string(band < *side.band ? band : percent);
            if (i == 0) output.push_back(format(context.language.text("hp_self_fmt"), {amount}));
            else {
                if (name.empty()) name = context.language.text("cat_enemy");
                output.push_back(format(context.language.text("hp_enemy_fmt"), {name, amount}));
            }
        }
        side.band = band;
    }
    return output;
}

void BattleHealth::reset()
{
    *this = {};
}

}
