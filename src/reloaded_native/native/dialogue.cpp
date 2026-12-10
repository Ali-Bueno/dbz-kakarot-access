#include "dialogue.h"
#include "notices.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

// Ported from screen_choice.lua, screen_dialogue.lua, dialogue_voice_probe.lua,
// dialogue_voice_match.lua, dialogue_scene_probe.lua and dialogue_voice_ids.lua.
// Nothing here writes game state. Engine calls are reflected read-only getters.

namespace kakarot::native {
namespace {

using namespace std::chrono_literals;
using namespace std::string_view_literals;

// The screen_choice selection signal, verified on 2026-07-04 with Roshi's Yes/No:
// the selected row's HoverImage has ColorAndOpacity.A of 1, the other row 0.
constexpr float highlight_alpha = 0.5f;
// Ui::rendered and Core.pane_live share this floor for a fading widget.
constexpr float faded_opacity = 0.05f;
// How long an unresolved highlight may hold a newly shown choice silent.
constexpr auto choice_settle = 500ms;

constexpr std::uint8_t slate_visible = 0;
constexpr std::uint64_t parameter_flag = 0x80;
constexpr std::uint64_t return_flag = 0x400;
constexpr std::size_t max_parameters = 256;

// ---- text -------------------------------------------------------------------

std::string trim(std::string_view text)
{
    const auto space = [](char c) { return c == ' ' || (c >= '\t' && c <= '\r'); };
    while (!text.empty() && space(text.front())) text.remove_prefix(1);
    while (!text.empty() && space(text.back())) text.remove_suffix(1);
    return std::string(text);
}

// Markup alone is not a line, but an input icon is spoken as its button.
bool readable(std::string_view text)
{
    return !speak_text(text).empty() || text.find("<inputicon") != std::string_view::npos;
}

std::string to_utf8(std::wstring_view text)
{
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        std::uint32_t c = static_cast<std::uint16_t>(text[i]);
        if (c >= 0xd800 && c <= 0xdbff && i + 1 < text.size()) {
            const std::uint32_t low = static_cast<std::uint16_t>(text[i + 1]);
            if (low >= 0xdc00 && low <= 0xdfff) {
                c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00);
                ++i;
            } else {
                c = 0xfffd;
            }
        } else if (c >= 0xd800 && c <= 0xdfff) {
            c = 0xfffd;
        }
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else if (c < 0x800) {
            out += static_cast<char>(0xc0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3f));
        } else if (c < 0x10000) {
            out += static_cast<char>(0xe0 | (c >> 12));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3f));
            out += static_cast<char>(0x80 | (c & 0x3f));
        } else {
            out += static_cast<char>(0xf0 | (c >> 18));
            out += static_cast<char>(0x80 | ((c >> 12) & 0x3f));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3f));
            out += static_cast<char>(0x80 | (c & 0x3f));
        }
    }
    return out;
}

std::wstring to_utf16(std::string_view text)
{
    std::wstring out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        std::uint32_t c = 0xfffd;
        std::size_t length = 1;
        if (lead < 0x80) {
            c = lead;
        } else if ((lead & 0xe0) == 0xc0) {
            length = 2;
        } else if ((lead & 0xf0) == 0xe0) {
            length = 3;
        } else if ((lead & 0xf8) == 0xf0) {
            length = 4;
        }
        if (length > 1) {
            if (i + length > text.size()) {
                length = 1;
            } else {
                std::uint32_t value = lead & (0xff >> (length + 1));
                bool valid = true;
                for (std::size_t k = 1; k < length; ++k) {
                    const auto next = static_cast<unsigned char>(text[i + k]);
                    valid = valid && (next & 0xc0) == 0x80;
                    value = (value << 6) | (next & 0x3f);
                }
                if (valid) c = value;
                else length = 1;
            }
        }
        i += length;
        if (c >= 0x10000 && c <= 0x10ffff) {
            c -= 0x10000;
            out += static_cast<wchar_t>(0xd800 + (c >> 10));
            out += static_cast<wchar_t>(0xdc00 + (c & 0x3ff));
        } else {
            out += static_cast<wchar_t>(c > 0x10ffff ? 0xfffd : c);
        }
    }
    return out;
}

// ---- widgets ----------------------------------------------------------------

bool hidden(std::optional<std::uint8_t> visibility)
{
    // ESlateVisibility Collapsed (1) or Hidden (2).
    return visibility && (*visibility == 1 || *visibility == 2);
}

bool shown(std::optional<std::uint8_t> visibility)
{
    // Visible, HitTestInvisible or SelfHitTestInvisible: UWidget::IsVisible.
    return visibility && (*visibility == 0 || *visibility == 3 || *visibility == 4);
}

// Text of a node only while it is rendered. A pooled window keeps stale text
// in collapsed nodes, e.g. a speaker name for a narrator line.
std::string rendered_text(Ui& ui, const ObjectRef& node)
{
    if (!ui.rendered(node)) return {};
    auto text = ui.active_text(node);
    return readable(text) ? trim(text) : std::string{};
}

std::string first_text(Ui& ui, const ObjectRef& owner, std::initializer_list<std::string_view> names)
{
    for (const auto name : names) {
        auto text = rendered_text(ui, ui.child(owner, name));
        if (!text.empty()) return text;
    }
    return {};
}

void add_unique(Ui& ui, std::vector<ObjectRef>& list, const ObjectRef& object)
{
    if (ui.live(object) && std::ranges::find(list, object) == list.end()) list.push_back(object);
}

// Owner-chain instances first, then every live instance of the native class or
// its Blueprint. The game pools several copies of some of these widgets and
// changes which copy it drives between scenes.
std::vector<ObjectRef> hosts(Ui& ui, std::initializer_list<ObjectRef> owners,
                             std::initializer_list<std::string_view> kinds)
{
    std::vector<ObjectRef> list;
    for (const auto& owner : owners) add_unique(ui, list, owner);
    for (const auto kind : kinds) {
        for (const auto& object : ui.instances(kind)) add_unique(ui, list, object);
    }
    return list;
}

struct LineNames {
    std::string_view speaker;
    std::string_view body;
};

// Blueprint WidgetTree names first, then the native parent's bindings.
// UATUISubtitles: TextName @0x3F8, TextSelif @0x400.
constexpr LineNames subtitle_names[] = {{"Txt_Name", "Txt_Selif"}, {"TextName", "TextSelif"}};
// UAT_UIFieldTalkWin and UAT_UIFieldNaviWin: TextBox_Name, TextBox_Message.
constexpr LineNames window_names[] = {{"Txt_Speaker", "Txt_Msg"}, {"TextBox_Name", "TextBox_Message"}};

// ---- choices ----------------------------------------------------------------

struct ChoiceOption {
    ObjectRef row;
    std::string label;
    bool highlighted{};
};

// The quest Yes/No window hangs off UAT_UIQuestSub.UIChoiceWin (fm.QuestSub);
// other prompts use a pooled UAT_UIChoiceWin (Choice_Win_C).
ObjectRef choice_window(Ui& ui)
{
    const auto quest = ui.at_path(ui.root(UiRoot::Field), {"QuestSub", "UIChoiceWin"});
    if (ui.rendered(quest)) return quest;
    for (const auto kind : {"AT_UIChoiceWin"sv, "Choice_Win_C"sv}) {
        for (const auto& window : ui.instances(kind))
            if (ui.rendered(window)) return window;
    }
    return {};
}

// UAT_UIChoiceCmd: HoverImage (native) or Dmy_Choice_Hover (Blueprint) carries
// the highlight in ColorAndOpacity.A. Both images stay visible on every row,
// so visibility alone is only a fallback for a variant without that colour.
bool highlighted(Ui& ui, DialogueEngine* engine, const ObjectRef& row)
{
    if (engine) {
        for (const auto name : {"HoverImage"sv, "Dmy_Choice_Hover"sv}) {
            const auto image = ui.child(row, name);
            if (!ui.live(image)) continue;
            if (const auto alpha = engine->struct_float(image, "ColorAndOpacity", "A"))
                return std::isfinite(*alpha) && *alpha >= highlight_alpha;
        }
    }
    if (shown(ui.visibility(ui.child(row, "HoverImage"))) ||
        shown(ui.visibility(ui.child(row, "Dmy_Choice_Hover")))) return true;
    if (!engine) return false;
    for (const auto name : {"Anim_Loop"sv, "Loop"sv}) {
        const auto animation = ui.child(row, name);
        if (!ui.live(animation)) continue;
        return engine->animation_playing(row, animation) == true;
    }
    return false;
}

std::string choice_prompt(Ui& ui, const ObjectRef& window)
{
    if (window) {
        auto message = first_text(ui, window, {"TextBox_Message", "Txt_Choice"});
        if (!message.empty()) return message;
    }
    // The sub-story accept window: quest title and description.
    auto quest = ui.child(ui.root(UiRoot::Field), "QuestSub");
    if (!ui.rendered(quest)) {
        quest = {};
        for (const auto& candidate : ui.instances("AT_UIQuestSub")) {
            if (ui.rendered(candidate)) {
                quest = candidate;
                break;
            }
        }
    }
    if (!quest) return {};
    const auto title = first_text(ui, quest, {"TextBox_Title"});
    const auto detail = first_text(ui, quest, {"TextBox_Detail"});
    return phrase({title, detail, quest_rewards(ui, quest)});
}

// ---- guarded native records ---------------------------------------------------

bool pointer(std::uint64_t value)
{
    return value >= 0x10000 && value <= 0x7fff'ffff'ffff && value % 8 == 0;
}

template<class T>
std::optional<T> at(DialogueEngine& engine, std::uintptr_t address)
{
    static_assert(std::is_trivially_copyable_v<T>);
    T value{};
    if (!engine.copy(address, std::as_writable_bytes(std::span<T>(&value, 1)))) return std::nullopt;
    return value;
}

template<class T>
T decode(std::span<const std::byte> bytes, std::size_t offset)
{
    T value{};
    std::memcpy(&value, bytes.data() + offset, sizeof value);
    return value;
}

// An FString member of a live object. Its characters are read through the
// guarded copy, never through the engine.
std::string fstring_at(DialogueEngine& engine, Ui& ui, const ObjectRef& owner, std::uint32_t offset)
{
    const auto header = ui.raw<UnrealArray>(owner, offset);
    if (!header || header->count <= 0 || header->count > 4096 || header->count > header->capacity ||
        header->data < 0x10000 || header->data > 0x7fff'ffff'ffff || header->data % 2 != 0)
        return {};
    std::wstring text(static_cast<std::size_t>(header->count), L'\0');
    if (!engine.copy(header->data, std::as_writable_bytes(std::span(text))) || text.back() != L'\0')
        return {};
    text.pop_back();
    return to_utf8(text);
}

// The code each probe depends on, in the original Steam executable. HD never
// reaches these reads.
// Voice evidence, 2026-09-10: CRI token lookup 14005655C, source copy 140027051,
// and the cue sheet's IsLoaded compare of sheet+0xF0 at 140B68D40.
constexpr CodeSignature voice_signatures[] = {
    {0x5655C, "\x85\xc9\x79\x03\x33\xc0\xc3\xf6\xc1\x01\x74\xf8\x8b\xc1\xc1\xe8\x10\x3b\x05\x9d\x31\xc8\x05\x7d\xeb\x48\x69\xc0\x10\x01\x00\x00\x33\xd2\x0f\xb7\xc9\x48\x03\x05\x90\x31\xc8\x05\x39\x48\x38\x48\x0f\x45\xc2\xc3"sv},
    {0x27051, "\x48\x8b\x80\x98\x00\x00\x00\xbb\x01\x00\x00\x00\x48\x89\x07\x48\x8b\x81\xa0\x00\x00\x00\x48\x89\x47\x08\x48\x8b\x81\xa8\x00\x00\x00\x48\x89\x47\x10"sv},
    {0xB68D40, "\x48\x89\x5c\x24\x08\x57\x48\x83\xec\x20\x48\x8d\x99\x00\x01\x00\x00\x48\x8b\xf9\x48\x8b\xcb\xff\x15\xe3\x39\xd5\x02\x85\xc0\x75\x09\x48\x8b\xcb\xff\x15\xce\x39\xd5\x02\x48\x83\xbf\xf0\x00\x00\x00\x00"sv},
};

// Scene evidence, 2026-09-11: 14103e500 dispatches BEGIN then sets entry+10,
// 14103fb40 keeps the first entry until END, and the getter exec 140da89f0 ->
// 140d271e0 is null-safe and never creates a component.
constexpr CodeSignature scene_signatures[] = {
    {0x1755BE0, "\x40\x53\x48\x83\xec\x20\x48\x8b\x42\x20\x33\xc9\x48\x85\xc0\x49\x8b\xd8\x0f\x95\xc1\x48\x03\xc8\x48\x89\x4a\x20\xe8\xef\x2d\x65\xff\x48\x89\x03\x48\x83\xc4\x20\x5b\xc3"sv},
    {0xD271E0, "\x40\x53\x48\x83\xec\x20\x48\x8b\x1d\xfb\x7e\xc0\x04\x48\x85\xdb\x0f\x84\x85\x00\x00\x00\xe8\x35\x73\xb1\x00\x4c\x8b\xc0\x48\x8d\x54\x24\x30\x48\x8d\x8b\x50\x05\x00\x00\xe8\x31\x34\xfd\xff\x48\x63\x44\x24\x30\x83\xf8\xff\x74\x62\x48\x8b\x93\x50\x05\x00\x00\x48\x8d\x04\x80\x48\x8d\x1c\xc2\x48\x85\xdb\x74\x4e\x48\x83\xc3\x08\x74\x48\x48\x8b\x5b\x08\x48\x85\xdb\x74\x3f\xe8\xef\x72\xb1\x00\x48\x8b\x53\x10\x4c\x8d\x80\x88\x00\x00\x00\x49\x63\x40\x08\x3b\x82\x90\x00\x00\x00\x7f\x14\x48\x8b\xc8\x48\x8b\x82\x88\x00\x00\x00\x4c\x39\x04\xc8\x75\x04\xb0\x01\xeb\x02\x32\xc0\x84\xc0\x74\x09\x48\x8b\xc3\x48\x83\xc4\x20\x5b\xc3\x33\xc0\x48\x83\xc4\x20\x5b\xc3"sv},
    {0xDA89F0, "\x48\x83\xec\x28\xe8\xa7\xf9\xf7\xff\x48\x85\xc0\x74\x09\x48\x83\xc4\x28\xe9\xd9\xe7\xf7\xff\x48\x83\xc4\x28\xc3"sv},
    {0xD283A0, "\x48\x8b\x05\x41\x6d\xc0\x04\xc3"sv},
    {0x103F110, "\x48\x8b\xc4\x55\x57\x48\x83\xec\x68\x33\xed\x48\x8b\xf9\x39\xa9\x88\x01\x00\x00"sv},
    {0x103E5B5, "\x0f\xb6\x56\x08\x48\x8b\xcf\xe8\x2f\x1b\x00\x00\x48\x85\xc0\x74\x10\x48\x8d\x48\x28\x41\xb0\x01\x48\x8b\x01\x48\x8b\xd6\xff\x50\x18\x48\x8b\x5c\x24\x60\x48\x8b\x6c\x24\x68\xc6\x46\x10\x01"sv},
    {0x103FB4F, "\x83\xb9\x78\x01\x00\x00\x00\x48\x8b\xd9\x0f\x8e\x9d\x00\x00\x00\x48\x8b\x81\x70\x01\x00\x00\x0f\x10\x00\xf2\x0f\x10\x48\x10"sv},
    {0x103FC16, "\x48\x8b\x3e\x80\x7f\x10\x00\x0f\x84\xca\x00\x00\x00\x80\xbb\x92\x01\x00\x00\x00\x0f\x84\xcb\x00\x00\x00"sv},
};

// Unreadable code bytes are retried on the next probe. A mismatch is final for
// that image base.
bool build_supported(DialogueEngine& engine, std::uintptr_t base,
                     std::optional<Dialogue::BuildCheck>& cache, std::span<const CodeSignature> signatures)
{
    if (cache && cache->base == base) return cache->supported;
    for (const auto& signature : signatures) {
        std::vector<std::byte> bytes(signature.bytes.size());
        if (!engine.copy(base + signature.rva, bytes)) return false;
        if (std::memcmp(bytes.data(), signature.bytes.data(), bytes.size()) != 0) {
            cache = Dialogue::BuildCheck{base, false};
            return false;
        }
    }
    cache = Dialogue::BuildCheck{base, true};
    return true;
}

// ---- voice playback evidence (dialogue_voice_probe.lua) -------------------------

// CRI voice records, derived from source lookup 140027008, token lookup
// 14005655C and start 14002BB7C in the original executable.
namespace voice_layout {
constexpr std::uintptr_t pool_count_rva = 0x5CD9710;
constexpr std::uintptr_t pool_rva = 0x5CD9718;
constexpr std::uintptr_t record_stride = 0x110;
constexpr std::uintptr_t generation = 0x38;
constexpr std::uintptr_t owner = 0x70;
constexpr std::uintptr_t source = 0x98;
constexpr std::size_t source_bytes = 24;
constexpr std::uint32_t voice_channel = 0x34;
constexpr std::uint32_t voice_token = 0x38;
constexpr std::uint32_t adx_voice_players = 0xC0;
constexpr std::uint32_t sheet_acb = 0xF0;
constexpr std::uint32_t sheet_name = 0xC8;
constexpr std::uint32_t sheet_path = 0x30;
}

struct VoiceSnapshot {
    std::string status;
    std::uintptr_t base{}, pool{}, record{}, player{}, voice{}, adx{};
    std::int32_t count{}, generation{}, token{}, channel{};
    std::array<std::byte, voice_layout::source_bytes> raw{};
};

struct VoiceEvidence {
    std::string status;
    std::int32_t token{}, channel{}, cue{};
    std::uint64_t acb{};
    std::string bank, bank_path, bank_status, bank_asset;
};

VoiceSnapshot voice_unknown(std::string_view status)
{
    VoiceSnapshot snapshot;
    snapshot.status = status;
    return snapshot;
}

// Passive evidence only: no native calls, no writes, no object construction.
// The opaque CRI pointers are read through the guarded copy and never wrapped.
VoiceSnapshot voice_snapshot(DialogueEngine& engine, Ui& ui, std::optional<Dialogue::BuildCheck>& build)
{
    using namespace voice_layout;
    const auto base = engine.image_base();
    if (!pointer(base)) return voice_unknown("module_unavailable");
    if (!build_supported(engine, base, build, voice_signatures)) return voice_unknown("unsupported_build");

    const auto instance = ui.root(UiRoot::GameInstance);
    const auto voice = ui.child(instance, "VoicePlayer");
    const auto adx = ui.child(ui.child(instance, "SndManager"), "m_adx2Mng");
    if (!ui.live(voice) || !ui.live(adx) || !pointer(voice.address) || !pointer(adx.address))
        return voice_unknown("voice_root_unavailable");

    const auto token = ui.raw<std::int32_t>(voice, voice_token);
    const auto channel = ui.raw<std::int32_t>(voice, voice_channel);
    if (!token || *token < 0 || (*token & 1) == 0) return voice_unknown("invalid_token");
    if (!channel || (*channel != 0 && *channel != 1)) return voice_unknown("invalid_channel");

    const auto count = at<std::int32_t>(engine, base + pool_count_rva);
    const auto pool = at<std::uint64_t>(engine, base + pool_rva);
    // A capacity sanity bound from the token's 16-bit index, not a scan budget.
    if (!count || *count <= 0 || *count > 65536 || !pool || !pointer(*pool))
        return voice_unknown("pool_unavailable");
    const auto index = static_cast<std::uint32_t>(*token) >> 16;
    if (index >= static_cast<std::uint32_t>(*count)) return voice_unknown("index_out_of_range");

    const auto record = static_cast<std::uintptr_t>(*pool) + index * record_stride;
    const auto generation_value = at<std::int32_t>(engine, record + generation);
    if (!generation_value || *generation_value != (*token & 0xffff)) return voice_unknown("stale_token");

    const auto player = ui.raw<std::uint64_t>(adx, adx_voice_players + static_cast<std::uint32_t>(*channel) * 8);
    const auto record_owner = at<std::uint64_t>(engine, record + owner);
    if (!player || !pointer(*player) || record_owner != player) return voice_unknown("owner_mismatch");

    VoiceSnapshot snapshot;
    if (!engine.copy(record + source, snapshot.raw)) return voice_unknown("unreadable_record");
    // Bracket each payload copy, including the last one.
    if (at<std::int32_t>(engine, record + generation) != generation_value ||
        ui.raw<std::int32_t>(voice, voice_token) != token ||
        ui.raw<std::int32_t>(voice, voice_channel) != channel ||
        at<std::uint64_t>(engine, base + pool_rva) != pool ||
        at<std::int32_t>(engine, base + pool_count_rva) != count)
        return voice_unknown("changed_during_read");

    const auto source_type = decode<std::uint32_t>(snapshot.raw, 0);
    const auto acb = decode<std::uint64_t>(snapshot.raw, 8);
    const auto cue = decode<std::int32_t>(snapshot.raw, 16);
    if (source_type != 1) return voice_unknown("unsupported_source");
    if (!pointer(acb) || cue < 0) return voice_unknown("invalid_source");

    snapshot.status = "source";
    snapshot.base = base;
    snapshot.pool = static_cast<std::uintptr_t>(*pool);
    snapshot.count = *count;
    snapshot.record = record;
    snapshot.generation = *generation_value;
    snapshot.player = static_cast<std::uintptr_t>(*player);
    snapshot.voice = voice.address;
    snapshot.adx = adx.address;
    snapshot.token = *token;
    snapshot.channel = *channel;
    return snapshot;
}

bool same_snapshot(const VoiceSnapshot& first, const VoiceSnapshot& second)
{
    return first.base == second.base && first.pool == second.pool && first.count == second.count &&
           first.record == second.record && first.generation == second.generation &&
           first.player == second.player && first.voice == second.voice && first.adx == second.adx &&
           first.token == second.token && first.channel == second.channel && first.raw == second.raw;
}

struct BankMatch {
    std::string bank, path, status, asset;
};

// The ACB value is an opaque identity and is never dereferenced: it may have
// been freed since the snapshot. Only the two verified, already loaded cue
// sheet assets are looked up. Nothing is loaded and no cache crosses a poll.
BankMatch bank_for(DialogueEngine& engine, Ui& ui, std::uint64_t acb)
{
    using namespace voice_layout;
    BankMatch match;
    for (const auto& bank : voice_catalog()) {
        const auto sheet = ui.find(bank.asset);
        if (!ui.live(sheet)) continue;
        // Exact class and path BEFORE any private offset is used.
        if (ui.kind(sheet) != "SoundAtomCueSheet" || ui.path(sheet) != bank.asset ||
            ui.raw<std::uint64_t>(sheet, sheet_acb) != acb)
            continue;
        auto name = fstring_at(engine, ui, sheet, sheet_name);
        auto path = fstring_at(engine, ui, sheet, sheet_path);
        if (ui.raw<std::uint64_t>(sheet, sheet_acb) != acb) return {{}, {}, "changed", {}};
        if (name != bank.name) return {{}, {}, "name_mismatch", {}};
        if (!match.bank.empty()) return {{}, {}, "ambiguous", {}};
        match = {std::move(name), std::move(path), {}, bank.asset};
    }
    match.status = match.bank.empty() ? "missing" : "resolved";
    return match;
}

// Evidence snapshots, not synchronization with the audio thread. Every root,
// identity and source field is repeated after the bank lookup, and a record
// retired in between is reported as unknown, never a match.
VoiceEvidence read_voice(DialogueEngine& engine, Ui& ui, std::optional<Dialogue::BuildCheck>& build)
{
    const auto first = voice_snapshot(engine, ui, build);
    if (first.status != "source") return {first.status};
    auto bank = bank_for(engine, ui, decode<std::uint64_t>(first.raw, 8));
    const auto second = voice_snapshot(engine, ui, build);
    if (second.status != "source" || !same_snapshot(first, second)) return {"changed_during_read"};

    VoiceEvidence evidence;
    evidence.status = "source";
    evidence.token = first.token;
    evidence.channel = first.channel;
    evidence.cue = decode<std::int32_t>(first.raw, 16);
    evidence.acb = decode<std::uint64_t>(first.raw, 8);
    evidence.bank = std::move(bank.bank);
    evidence.bank_path = std::move(bank.path);
    evidence.bank_status = std::move(bank.status);
    evidence.bank_asset = std::move(bank.asset);
    return evidence;
}

bool same_voice(const VoiceEvidence& first, const VoiceEvidence& second)
{
    return first.status == second.status && first.bank_status == second.bank_status &&
           first.token == second.token && first.channel == second.channel && first.acb == second.acb &&
           first.cue == second.cue && first.bank == second.bank && first.bank_asset == second.bank_asset;
}

// ---- full-sentence match (dialogue_voice_match.lua) -------------------------------

std::string normalize(std::string_view text)
{
    return speak_text(text);
}

struct VoiceMatch {
    bool matched{};
    std::string reason;
};

// A positive full-sentence match, never a bank, duration or quest heuristic.
// No localized text is cached: a language change must not keep a translation.
VoiceMatch confirm(DialogueEngine& engine, std::string_view body, const VoiceEvidence& source,
                   std::string_view speaker)
{
    if (source.status != "source" || source.bank_status != "resolved") return {false, "voice_unknown"};
    const VoiceBank* bank = nullptr;
    for (const auto& candidate : voice_catalog()) {
        if (candidate.asset == source.bank_asset) bank = &candidate;
    }
    if (!bank || bank->name != source.bank) return {false, "bank_unverified"};
    const auto cue = std::ranges::find_if(bank->cues, [&](const auto& entry) { return entry.cue == source.cue; });
    if (cue == bank->cues.end()) return {false, "cue_unverified"};

    const auto visible = normalize(body);
    if (visible.empty()) return {false, "text_unavailable"};
    const auto canonical = engine.message(cue->message);
    if (!canonical || normalize(*canonical).empty()) return {false, "message_unavailable"};
    if (visible != normalize(*canonical)) return {false, "sentence_mismatch"};

    // Two characters can say the same short words. Do not credit the next
    // character's clip to a prior speaker who is still on screen.
    const auto shown_speaker = normalize(speaker);
    if (shown_speaker.empty() || !cue->speaker || !*cue->speaker) return {false, "speaker_unavailable"};
    const auto canonical_speaker = engine.message(cue->speaker);
    if (!canonical_speaker || normalize(*canonical_speaker).empty()) return {false, "speaker_unavailable"};
    if (shown_speaker != normalize(*canonical_speaker)) return {false, "speaker_mismatch"};
    return {true, "sentence_match"};
}

// ---- in-engine GENERAL demo ownership (dialogue_scene_probe.lua) --------------------

namespace scene_layout {
constexpr std::uint32_t queue = 0x170;
constexpr std::size_t header_bytes = 0x28;
constexpr std::size_t entry_bytes = 0x18;
constexpr std::size_t ending = 0x192 - queue;
constexpr std::size_t entry_type = 0x08;
constexpr std::size_t entry_timing = 0x09;
constexpr std::size_t entry_started = 0x10;
constexpr std::uint8_t general_type = 3;
constexpr std::uint8_t begin_timing = 1;
}

struct DemoSnapshot {
    std::uintptr_t address{};
    std::array<std::byte, scene_layout::header_bytes> header{};
    std::array<std::byte, scene_layout::entry_bytes> entry{};
};

std::optional<DemoSnapshot> demo_snapshot(DialogueEngine& engine, Ui& ui, const ObjectRef& library)
{
    using namespace scene_layout;
    // A verified argument-free UObject getter whose resolver tolerates missing roots.
    const auto manager = engine.object_getter(library, "GetDemoManageComponent");
    if (!ui.live(manager) || !pointer(manager.address)) return std::nullopt;
    DemoSnapshot snapshot{manager.address};
    if (!ui.read_bytes(manager, queue, snapshot.header)) return std::nullopt;
    const auto data = decode<std::uint64_t>(snapshot.header, 0);
    const auto count = decode<std::int32_t>(snapshot.header, 8);
    const auto capacity = decode<std::int32_t>(snapshot.header, 12);
    const auto secondary = decode<std::int32_t>(snapshot.header, 24);
    if (!pointer(data) || count < 1 || count > 32 || capacity < count || capacity > 1024 || secondary != 0 ||
        snapshot.header[ending] != std::byte{0})
        return std::nullopt;
    if (!engine.copy(static_cast<std::uintptr_t>(data), snapshot.entry)) return std::nullopt;
    const auto type = static_cast<std::uint8_t>(snapshot.entry[entry_type]);
    if (type < 1 || type > 4 || static_cast<std::uint8_t>(snapshot.entry[entry_timing]) != begin_timing ||
        static_cast<std::uint8_t>(snapshot.entry[entry_started]) != 1)
        return std::nullopt;
    std::array<std::byte, header_bytes> again{};
    if (!ui.read_bytes(manager, queue, again) || again != snapshot.header) return std::nullopt;
    return snapshot;
}

struct SceneEvidence {
    bool general{};
    std::string reason;
    std::string key;
};

std::string scene_key(const DemoSnapshot& snapshot)
{
    constexpr char digits[] = "0123456789abcdef";
    std::string key;
    for (int shift = 60; shift >= 0; shift -= 4) key += digits[(snapshot.address >> shift) & 0xf];
    key += ':';
    for (std::size_t i = 0; i < 10; ++i) {
        const auto value = static_cast<unsigned>(snapshot.entry[i]);
        key += digits[value >> 4];
        key += digits[value & 0xf];
    }
    return key;
}

// Positive ownership only. An empty movie cache, the minimap or a pending
// request is never proof of a non-movie scene.
SceneEvidence scene_probe(DialogueEngine& engine, Ui& ui, std::optional<Dialogue::BuildCheck>& build)
{
    const auto base = engine.image_base();
    if (!pointer(base) || !build_supported(engine, base, build, scene_signatures))
        return {false, "scene_unsupported_build"};
    // Positive cached movie playback is a veto only.
    for (const auto& actor : ui.instances("PreRenderDemoActor")) {
        if (!ui.live(actor)) continue;
        const auto player = ui.child(actor, "ManaPlayer");
        if (!ui.live(player)) return {false, "movie_state_unknown"};
        const auto playing = engine.predicate(player, "IsPlaying");
        if (!playing) return {false, "movie_state_unknown"};
        if (*playing) return {false, "movie_playing", "movie_playing"};
    }
    const auto library = ui.find("/Script/AT.Default__AT_BlueprintFunctionLibrary");
    if (!ui.live(library)) return {false, "scene_unavailable"};
    const auto first = demo_snapshot(engine, ui, library);
    if (!first) return {false, "scene_not_confirmed"};
    const auto second = demo_snapshot(engine, ui, library);
    if (!second || second->address != first->address || second->header != first->header ||
        second->entry != first->entry)
        return {false, "scene_changed"};
    // Plain-data occurrence identity: manager, the entry's FName, type and timing.
    auto key = scene_key(*first);
    if (static_cast<std::uint8_t>(first->entry[scene_layout::entry_type]) != scene_layout::general_type)
        return {false, "active_other_demo", std::move(key)};
    return {true, "active_general_demo", std::move(key)};
}

// ---- engine-backed evidence -------------------------------------------------------

class EngineEvidence final : public DialogueEngine {
public:
    explicit EngineEvidence(Unreal421& engine) : engine_(engine) {}

    std::optional<float> struct_float(const ObjectRef& owner, std::string_view member,
                                      std::string_view field) override
    {
        const auto value = struct_member(owner, member, field);
        if (!value || value->field.kind != "FloatProperty" || value->field.size != sizeof(float))
            return std::nullopt;
        return load<float>(owner, value->offset);
    }

    std::optional<float> float_property(const ObjectRef& owner, std::string_view member) override
    {
        const auto value = property(owner, member);
        if (!value || value->kind != "FloatProperty" || value->size != sizeof(float)) return std::nullopt;
        return load<float>(owner, value->offset);
    }

    std::optional<std::int64_t> struct_integer(const ObjectRef& owner, std::string_view member,
                                               std::string_view field) override
    {
        const auto value = struct_member(owner, member, field);
        if (!value) return std::nullopt;
        const auto& kind = value->field.kind;
        const auto size = value->field.size;
        if ((kind == "IntProperty" || kind == "UInt32Property") && size == 4) {
            if (kind == "IntProperty") return as_integer(load<std::int32_t>(owner, value->offset));
            return as_integer(load<std::uint32_t>(owner, value->offset));
        }
        if ((kind == "ByteProperty" || kind == "Int8Property") && size == 1) {
            if (kind == "ByteProperty") return as_integer(load<std::uint8_t>(owner, value->offset));
            return as_integer(load<std::int8_t>(owner, value->offset));
        }
        if (kind == "Int16Property" && size == 2) return as_integer(load<std::int16_t>(owner, value->offset));
        if (kind == "UInt16Property" && size == 2) return as_integer(load<std::uint16_t>(owner, value->offset));
        if (kind == "Int64Property" && size == 8) return as_integer(load<std::int64_t>(owner, value->offset));
        return std::nullopt;
    }

    std::optional<bool> predicate(const ObjectRef& owner, std::string_view name) override
    {
        const auto call = function(owner, name);
        if (!call || call->parameters.size() != 1) return std::nullopt;
        const auto& result = call->parameters.front();
        if (!(result.flags & return_flag) || result.kind != "BoolProperty") return std::nullopt;
        alignas(16) std::array<std::byte, max_parameters> parameters{};
        if (!engine_.call(owner, call->object, parameters.data())) return std::nullopt;
        return boolean(result, parameters.data());
    }

    std::optional<bool> animation_playing(const ObjectRef& widget, const ObjectRef& animation) override
    {
        const auto type = engine_.find("/Script/UMG.WidgetAnimation");
        if (!type || !engine_.is_a(animation, type)) return std::nullopt;
        const auto call = function(widget, "IsAnimationPlaying");
        if (!call || call->parameters.size() != 2) return std::nullopt;
        const Field* input = nullptr;
        const Field* result = nullptr;
        for (const auto& parameter : call->parameters) {
            if (parameter.flags & return_flag) result = &parameter;
            else input = &parameter;
        }
        if (!input || !result || input->kind != "ObjectProperty" || input->size != sizeof(std::uintptr_t) ||
            result->kind != "BoolProperty")
            return std::nullopt;
        alignas(16) std::array<std::byte, max_parameters> parameters{};
        std::memcpy(parameters.data() + input->offset, &animation.address, sizeof animation.address);
        if (!engine_.call(widget, call->object, parameters.data())) return std::nullopt;
        return boolean(*result, parameters.data());
    }

    ObjectRef object_getter(const ObjectRef& owner, std::string_view name) override
    {
        const auto call = function(owner, name);
        if (!call || call->parameters.size() != 1) return {};
        const auto& result = call->parameters.front();
        if (!(result.flags & return_flag) || result.kind != "ObjectProperty" ||
            result.size != sizeof(std::uintptr_t))
            return {};
        alignas(16) std::array<std::byte, max_parameters> parameters{};
        if (!engine_.call(owner, call->object, parameters.data())) return {};
        std::uintptr_t address{};
        std::memcpy(&address, parameters.data() + result.offset, sizeof address);
        return engine_.capture(address);
    }

    std::optional<std::string> message(std::string_view id) override
    {
        const auto library = engine_.find("/Script/AT.Default__EventBlueprintFunctionLibrary");
        const auto call = function(library, "GetMessageFromID");
        if (!call || call->parameters.size() != 2 || !engine_.allocator_ready()) return std::nullopt;
        const Field* input = nullptr;
        const Field* result = nullptr;
        for (const auto& parameter : call->parameters) {
            if (parameter.flags & return_flag) result = &parameter;
            else input = &parameter;
        }
        if (!input || !result || input->kind != "StrProperty" || result->kind != "StrProperty" ||
            input->size != sizeof(UnrealArray) || result->size != sizeof(UnrealArray))
            return std::nullopt;
        const auto wide = to_utf16(id);
        if (wide.empty() || wide.size() > 1024) return std::nullopt;
        const auto count = wide.size() + 1;
        // The argument lives in an engine allocation the call copies from, as the
        // Lua host marshals FString arguments. It is released after the call.
        const auto data = engine_.allocate(count * sizeof(wchar_t), alignof(wchar_t));
        if (!data) return std::nullopt;
        std::memcpy(reinterpret_cast<void*>(data), wide.c_str(), count * sizeof(wchar_t));
        alignas(16) std::array<std::byte, max_parameters> parameters{};
        const UnrealArray argument{data, static_cast<std::int32_t>(count), static_cast<std::int32_t>(count)};
        std::memcpy(parameters.data() + input->offset, &argument, sizeof argument);
        std::optional<std::string> text;
        if (engine_.call(library, call->object, parameters.data())) {
            const auto storage = reinterpret_cast<std::uintptr_t>(parameters.data() + result->offset);
            text = engine_.string_at(storage);
            UnrealArray returned{};
            std::memcpy(&returned, parameters.data() + result->offset, sizeof returned);
            if (returned.data) engine_.release(returned.data);
        }
        engine_.release(data);
        if (!text || text->empty()) return std::nullopt;
        return text;
    }

    std::uintptr_t image_base() const override { return engine_.base(); }

    bool copy(std::uintptr_t address, std::span<std::byte> output) override
    {
        return output.empty() || guarded_copy(output.data(), address, output.size());
    }

private:
    struct Member {
        std::uint32_t offset{};
        Field field;
    };
    struct Call {
        ObjectRef object;
        std::vector<Field> parameters;
    };

    std::optional<Field> property(const ObjectRef& owner, std::string_view name)
    {
        if (!engine_.live(owner)) return std::nullopt;
        auto field = engine_.field(engine_.capture(owner.type), name);
        if (!field || field->kind == "Function" || field->dimension != 1 || !engine_.field_live(field->descriptor))
            return std::nullopt;
        return field;
    }

    std::optional<Member> struct_member(const ObjectRef& owner, std::string_view member, std::string_view name)
    {
        const auto outer = property(owner, member);
        if (!outer || outer->kind != "StructProperty") return std::nullopt;
        const auto type = engine_.capture(engine_.property_type(*outer));
        if (!type) return std::nullopt;
        // Unreal421::field caches each struct's member layout, like a class's.
        auto field = engine_.field(type, name);
        if (!field || field->kind == "Function" || field->dimension != 1 || field->offset > outer->size ||
            field->size > outer->size - field->offset)
            return std::nullopt;
        return Member{outer->offset + field->offset, std::move(*field)};
    }

    template<class T>
    std::optional<T> load(const ObjectRef& owner, std::uint32_t offset) const
    {
        if (!engine_.live(owner)) return std::nullopt;
        return kakarot::read<T>(owner.address + offset);
    }

    template<class T>
    static std::optional<std::int64_t> as_integer(std::optional<T> value)
    {
        if (!value) return std::nullopt;
        return static_cast<std::int64_t>(*value);
    }

    std::optional<Call> function(const ObjectRef& owner, std::string_view name)
    {
        if (!engine_.live(owner)) return std::nullopt;
        const auto descriptor = engine_.field(engine_.capture(owner.type), name);
        if (!descriptor || descriptor->kind != "Function") return std::nullopt;
        const auto object = descriptor->descriptor.object;
        const auto header = engine_.inspect(object);
        const auto size = engine_.parameter_size(object);
        if (!header || !size || *size > max_parameters || !engine_.is_a(owner, engine_.capture(header->outer)))
            return std::nullopt;
        Call call{object, {}};
        for (auto& field : engine_.fields(object)) {
            if (!(field.flags & parameter_flag)) continue;
            if (field.dimension != 1 || field.offset > *size || field.size > *size - field.offset)
                return std::nullopt;
            call.parameters.push_back(std::move(field));
        }
        return call;
    }

    std::optional<bool> boolean(const Field& field, const std::byte* parameters) const
    {
        const auto offset = engine_.bool_byte_offset(field);
        const auto mask = engine_.bool_mask(field);
        if (field.kind != "BoolProperty" || offset >= field.size || !mask) return std::nullopt;
        return (static_cast<std::uint8_t>(parameters[field.offset + offset]) & mask) != 0;
    }

    Unreal421& engine_;
};

}

std::shared_ptr<DialogueEngine> make_dialogue_engine(Unreal421& engine)
{
    return std::make_shared<EngineEvidence>(engine);
}

std::span<const CodeSignature> voice_code_signatures() noexcept
{
    return voice_signatures;
}

std::span<const CodeSignature> scene_code_signatures() noexcept
{
    return scene_signatures;
}

// ---- scene cue hold ---------------------------------------------------------------

void SceneHold::observe(DialogueSurface surface, bool free_roam, Clock::time_point now)
{
    // Arm only while the minimap is down: in free roam the radar runs anyway,
    // and muting it would only cost an audible gap (user report, 2026-08-03).
    const bool scene = surface == DialogueSurface::Subtitles || surface == DialogueSurface::NaviWindow;
    if (scene && !free_roam) until_ = now + hold;
    if (now < until_ && !free_roam) {
        // The minimap stays down for a whole scene. Bridge the gaps between lines.
        roaming_since_.reset();
        until_ = now + hold;
    } else if (now < until_) {
        // Held free roam under a claim is ambient chatter, not a scene opening.
        if (!roaming_since_) roaming_since_ = now;
        if (now - *roaming_since_ >= hold) {
            until_ = {};
            roaming_since_.reset();
        }
    } else {
        roaming_since_.reset();
    }
}

void SceneHold::clear()
{
    until_ = {};
    roaming_since_.reset();
}

// ---- reader -------------------------------------------------------------------------

Dialogue::Dialogue(Unreal421* engine)
    : engine_(engine ? make_dialogue_engine(*engine) : nullptr)
{
}

Dialogue::Dialogue(std::shared_ptr<DialogueEngine> engine) : engine_(std::move(engine)) {}

void Dialogue::clear_line()
{
    line_owner_ = {};
    line_surface_ = DialogueSurface::None;
    line_text_.clear();
    decision_.reset();
    invalidated_ = false;
    voiced_ = false;
}

void Dialogue::clear_choice()
{
    choice_owner_ = {};
    choice_options_.clear();
    choice_prompt_.clear();
    choice_since_ = {};
    choice_index_.reset();
}

void Dialogue::reset()
{
    // A hard unmute here could hand the radar an unmuted tick as a scene starts.
    // The hold expires by itself.
    clear_line();
    clear_choice();
    reason_.clear();
}

Focus Dialogue::choice(const ReadContext& context)
{
    if (context.transition) {
        clear_choice();
        return {};
    }
    auto& ui = context.ui;
    const auto window = choice_window(ui);
    std::vector<ObjectRef> rows;
    if (window) {
        // The window's own pair keeps the on-screen order: Yes, then No.
        for (const auto member : {"UIChoiceCmd_Yes"sv, "UIChoiceCmd_No"sv}) {
            const auto row = ui.child(window, member);
            if (ui.rendered(row)) add_unique(ui, rows, row);
        }
    }
    if (rows.empty()) {
        // Multi-option talk choices reuse the same rows without a window.
        for (const auto kind : {"AT_UIChoiceCmd"sv, "Choice_Cmd_C"sv}) {
            for (const auto& row : ui.instances(kind))
                if (ui.rendered(row)) add_unique(ui, rows, row);
        }
    }

    std::vector<ChoiceOption> options;
    for (const auto& row : rows) {
        auto label = first_text(ui, row, {"TextBox_Choice", "Txt_Choice"});
        if (label.empty()) continue;
        options.push_back({row, std::move(label), highlighted(ui, engine_.get(), row)});
    }
    if (options.empty()) {
        clear_choice();
        return {};
    }

    const auto owner = window ? window : options.front().row;
    std::string signature;
    for (const auto& option : options) {
        signature += option.label;
        signature += '\n';
    }
    if (owner != choice_owner_ || signature != choice_options_) {
        choice_owner_ = owner;
        choice_options_ = std::move(signature);
        choice_prompt_.clear();
        choice_since_ = context.now;
        choice_index_.reset();
    }
    // The prompt is resolved once per choice. It does not change mid-choice.
    if (choice_prompt_.empty()) choice_prompt_ = choice_prompt(ui, window);

    std::optional<std::size_t> lit;
    std::size_t lit_count = 0;
    for (std::size_t i = 0; i < options.size(); ++i) {
        if (!options[i].highlighted) continue;
        lit = i;
        ++lit_count;
    }
    if (lit_count == 1) {
        choice_index_ = lit;
    } else if (!choice_index_ || *choice_index_ >= options.size()) {
        // Wait for the highlight a moment before falling back to the legacy
        // reading: the last highlighted row, else the first row.
        if (context.now - choice_since_ < choice_settle) return Focus{owner};
        choice_index_ = lit_count ? *lit : 0;
    }

    Focus focus{owner};
    focus.screen = choice_prompt_;
    focus.item = options[*choice_index_].label;
    focus.selection_key = std::to_string(*choice_index_);
    return focus;
}

Dialogue::Line Dialogue::first_line(const ReadContext& context, std::span<const ObjectRef> candidates,
                                    DialogueSurface surface)
{
    auto& ui = context.ui;
    const std::span<const LineNames> names = surface == DialogueSurface::Subtitles
        ? std::span<const LineNames>(subtitle_names) : std::span<const LineNames>(window_names);
    for (const auto& host : candidates) {
        // A pooled or faded window keeps its stale line. Only a rendered one speaks.
        if (!ui.rendered(host)) continue;
        for (const auto& pair : names) {
            auto body = rendered_text(ui, ui.child(host, pair.body));
            if (body.empty()) continue;
            // Both nodes are read in this one game-thread poll, so the speaker
            // and the body always belong to the same displayed line.
            auto speaker = rendered_text(ui, ui.child(host, pair.speaker));
            Line line{host, surface, std::move(body), std::move(speaker), {}};
            line.text = line.speaker.empty() ? line.body : line.speaker + ": " + line.body;
            return line;
        }
    }
    return {};
}

// UAT_UIFieldTalkFree (fm.FieldTalkFree) holds TArrays of UAT_UIFieldTalkFreeCore
// whose TextBox is the line. Event speech first, then free talk, which also
// carries the special-framed "phone" bubbles. A bubble names no speaker.
Dialogue::Line Dialogue::bubble_line(const ReadContext& context)
{
    auto& ui = context.ui;
    const auto candidates = hosts(ui, {ui.child(ui.root(UiRoot::Field), "FieldTalkFree")},
                                  {"AT_UIFieldTalkFree"});
    for (const auto& host : candidates) {
        if (hidden(ui.visibility(host))) continue;
        for (const auto array : {"EventSpeechWidgetArray"sv, "FreeTalkWidgetAry"sv}) {
            for (const auto& core : ui.children(host, array)) {
                if (!ui.live(core)) continue;
                // A spent bubble lingers with its text intact. Core.pane_live:
                // Visible(0) only, and not faded out. Unreadable counts as live.
                const auto visibility = ui.visibility(core);
                if (visibility && *visibility != slate_visible) continue;
                if (engine_) {
                    if (const auto opacity = engine_->float_property(core, "RenderOpacity");
                        opacity && *opacity < faded_opacity) continue;
                }
                // IsEnd() is the game's own "this bubble has finished" signal.
                const auto ended = engine_ ? engine_->predicate(core, "IsEnd") : std::nullopt;
                if (ended ? *ended : !ui.on_screen(core)) continue;
                const auto node = ui.child(core, "TextBox");
                if (!ui.live(node) || hidden(ui.visibility(node))) continue;
                auto text = trim(ui.rendered(node) ? ui.active_text(node) : ui.text(node));
                if (!readable(text)) continue;
                return {core, DialogueSurface::Bubble, text, {}, text};
            }
        }
    }
    return {};
}

// The game's own subtitle option: GameInstance.SaveManager (UAT_GameInstance
// 0x1EA0) -> SaveSystem (0x108) -> Option (FATSaveSystemOption 0xB0) ->
// EnableSubtitle (0x1C), all reflected and resolved by name per edition.
// Fail open: a lookup failure never silences the story.
bool Dialogue::subtitles_enabled(const ReadContext& context)
{
    if (!engine_) return true;
    auto& ui = context.ui;
    const auto system = ui.at_path(ui.root(UiRoot::GameInstance), {"SaveManager", "SaveSystem"});
    if (!ui.live(system)) return true;
    const auto option = engine_->struct_integer(system, "Option", "EnableSubtitle");
    return !option || *option != 0;
}

Dialogue::Line Dialogue::read_surface(const ReadContext& context)
{
    auto& ui = context.ui;
    // An open overworld menu owns the screen. Every field menu shows the shared
    // section header, while a paused talk window can stay up underneath it.
    for (const auto& header : ui.instances("Xcmn_Header_C"))
        if (ui.rendered(header)) return {};

    const auto field = ui.root(UiRoot::Field);
    if (subtitles_enabled(context)) {
        // AAT_GameHUD.Subtitles / InMenuSubtitles, then the pooled instances.
        const auto hud = ui.root(UiRoot::Hud);
        const auto candidates = hosts(ui, {ui.child(hud, "Subtitles"), ui.child(hud, "InMenuSubtitles")},
                                      {"ATUISubtitles", "Xcmn_Subtitles_C"});
        if (auto line = first_line(context, candidates, DialogueSurface::Subtitles); line.owner) return line;
    }
    // The overworld NPC talk window: UAT_UIFieldManager.FieldTalkWin.
    {
        const auto candidates = hosts(ui, {ui.child(field, "FieldTalkWin")},
                                      {"AT_UIFieldTalkWin", "Field_Talk_Win_C"});
        if (auto line = first_line(context, candidates, DialogueSurface::TalkWindow); line.owner) return line;
    }
    // The navi call: the portrait pop-up of a character who is not present.
    {
        const auto candidates = hosts(ui, {ui.child(field, "FieldNaviWin")},
                                      {"AT_UIFieldNaviWin", "Field_Navi_Win_C"});
        if (auto line = first_line(context, candidates, DialogueSurface::NaviWindow); line.owner) return line;
    }
    // Speech bubbles last: a formal window or a cutscene line always wins.
    return bubble_line(context);
}

Dialogue::Decision Dialogue::decide(const ReadContext& context, const Line& line)
{
    if (!engine_) return {false, {}, "filter_unavailable"};
    // The probes' fixed records exist in the original executable only.
    if (context.ui.hd()) return {false, {}, "unsupported_build"};
    try {
        auto& ui = context.ui;
        const auto evidence = read_voice(*engine_, ui, voice_build_);
        auto match = confirm(*engine_, line.body, evidence, line.speaker);
        if (!match.matched) return {false, {}, std::move(match.reason)};
        std::string scene;
        // A shared subtitle surface also carries gameplay chatter. Only an
        // in-engine GENERAL demo may hand the line to the game's voice.
        if (line.surface == DialogueSurface::Subtitles) {
            auto probe = scene_probe(*engine_, ui, scene_build_);
            if (!probe.general) return {false, {}, std::move(probe.reason)};
            scene = std::move(probe.key);
        }
        // A clip retired while the texts were resolved must not decide.
        if (!same_voice(evidence, read_voice(*engine_, ui, voice_build_))) return {false, {}, "voice_changed"};
        return {true, std::move(scene), "sentence_match"};
    } catch (...) {
        return {false, {}, "policy_error"};
    }
}

Focus Dialogue::read(const ReadContext& context)
{
    if (context.transition) {
        // A new world's identical sentence is a new occurrence.
        clear_line();
        return {};
    }
    auto& ui = context.ui;
    const bool displaced = last_read_ != Clock::time_point{} &&
                           context.now - last_read_ > std::chrono::milliseconds(300);
    last_read_ = context.now;
    if (displaced && !line_text_.empty()) {
        resumed_at_ = context.now;
        resumed_text_ = line_text_;
    }
    auto line = read_surface(context);
    hold_.observe(line.surface, context.gameplay, context.now);
    if (!line.owner) {
        clear_line();
        resumed_at_.reset();
        return {};
    }
    if (resumed_at_) {
        const bool fresh = context.now - *resumed_at_ < std::chrono::seconds(1);
        if (line.text == resumed_text_ || (fresh && line.surface == DialogueSurface::Subtitles)) {
            resumed_text_ = line.text;
            return {};
        }
        resumed_at_.reset();
    }

    const bool surface_changed = line.surface != line_surface_;
    if (line.text != line_text_ || surface_changed) {
        line_text_ = line.text;
        line_surface_ = line.surface;
        decision_.reset();
    }
    // The owner is held while it lives on the same surface, so a pooled copy
    // taking over the same line does not make the dispatcher announce it again.
    if (surface_changed || !ui.live(line_owner_)) line_owner_ = line.owner;

    // A confirmed new scene can replace an identical pooled subtitle without an
    // empty poll. Clip retirement alone must never cause a belated repeat.
    if (decision_ && decision_->suppress && line.surface == DialogueSurface::Subtitles && engine_ && !ui.hd()) {
        try {
            const auto probe = scene_probe(*engine_, ui, scene_build_);
            if (!probe.key.empty() && probe.key != decision_->scene) decision_.reset();
        } catch (...) {
        }
    }
    if (!decision_) {
        decision_ = decide(context, line);
        reason_ = decision_->reason;
        // Readable A, voiced B, readable A still speaks.
        if (decision_->suppress) invalidated_ = true;
        else if (std::exchange(invalidated_, false)) ++occurrence_;
    }
    voiced_ = decision_->suppress;

    Focus focus{line_owner_};
    focus.item = line.text;
    focus.selection_key = std::to_string(occurrence_);
    return focus;
}

}

// ---- verified voice-cue catalog (dialogue_voice_ids.lua) -----------------------------
// Generated by tools/dialogue-voice/build_catalog.py; IDs only, never dialogue text.
// Verified coverage: English voice assets V_MAIN_C01, V_MAIN_C02 and V_MAIN_SUB.
// Other banks and audio languages stay readable until their cue metadata is verified.
// messageData.rows.jsonl SHA256 79476b30ba0b266d8ffb380aff6749516dba8f25d5fce3a5bdfd11aeb97423e9
// DT_Sound_EN.rows.jsonl SHA256 5ab7ee4839fde7d2aca09d2546ed10e1cfbca404f537f5e72328035984e1a0fb
// V_MAIN_C01.cues.json SHA256 60ddfb0959e815b82b886da576c51e3b4f76ac3d93333163f82e1ad2717fd977
// V_MAIN_C02.cues.json SHA256 85c31ab66bd272941e55ce078c840bfc7c48e41407fd25fd77aa1ab7c9201fb8
// V_MAIN_SUB.cues.json SHA256 2746b86e0068ccd2bab5cea7e0aa9d01d1633101c533936ff5c67dbe5285e39b
// AT_enums.hpp SHA256 76dfe36d18778c70cbcc0a67ec89f7ae6c6b1c0f3a53ad13677eaa8a0bed30e7
// Each entry is {cue id, sentence message ID, speaker-name message ID}.

namespace kakarot::native {
namespace {

constexpr VoiceCue v_main_c01_cues[] = {
    {0, "C01_000_0100", "Cpl011A"}, {1, "C01_000_0110", "Cpl001A"}, {2, "C01_000_0120", "Cpl001A"},
    {3, "C01_000_0121", "Cpl001A"}, {4, "C01_000_0122", "Cpl011A"}, {5, "C01_000_0123", "Cpl001A"},
    {6, "C01_000_0124", "Cpl001A"}, {7, "C01_000_0125", "Cpl011A"}, {8, "C01_000_0126", "Cpl001A"},
    {9, "C01_000_0127", "Cpl011A"}, {10, "C01_000_0128", "Cpl001A"}, {11, "C01_010_0000", "Npc_ex229"},
    {12, "C01_010_0020", "Npc_ex230"}, {13, "C01_010_0030", "Cpl012A"}, {14, "C01_010_0040", "Npc_ex231"},
    {15, "C01_010_0050", "Cpl012A"}, {16, "C01_010_0060", "Npc_ex231"}, {17, "C01_010_0070", "Npc_ex230"},
    {18, "C01_010_0080", "Cpl012A"}, {19, "C01_010_0090", "Cpl012A"}, {20, "C01_010_0100", "Npc_ex230"},
    {21, "C01_010_0110", "Cpl012A"}, {22, "C01_010_0120", "Npc_ex230"}, {23, "C01_010_0130", "Cpl012A"},
    {24, "C01_010_0140", "Cpl012A"}, {25, "C01_010_0150", "Cpl012A"}, {26, "C01_010_0160", "Cpl002A"},
    {27, "C01_010_0170", "Cpl002A"}, {28, "C01_010_0190", "Cpl001A"}, {29, "C01_010_0210", "Cpl002A"},
    {30, "C01_010_0220", "Cpl001A"}, {31, "C01_010_0230", "Cpl002A"}, {32, "C01_010_0240", "Cpl001A"},
    {33, "C01_010_0260", "Cpl001A"}, {34, "C01_010_0280", "Cpl001A"}, {35, "C01_010_0290", "Cpl002A"},
    {36, "C01_010_0300", "Cpl001A"}, {37, "C01_010_0310", "Cpl002A"}, {39, "C01_010_0340", "Cpl001A"},
    {40, "C01_010_0350", "Cpl002A"}, {60, "C01_010_0670", "Cpl001A"}, {61, "C01_010_0680", "Cpl001A"},
    {63, "C01_010_0700", "Cpl001A"}, {64, "C01_010_0710", "Npc004A"}, {65, "C01_010_0720", "Cpl006A"},
    {66, "C01_010_0730", "Npc004A"}, {67, "C01_010_0740", "Cpl001A"}, {73, "C01_010_0763", "Npc007A"},
    {74, "C01_010_0770", "Cpl001A"}, {75, "C01_010_0780", "Cpl002A"}, {76, "C01_010_0790", "Npc004A"},
    {77, "C01_010_0800", "Cpl001A"}, {78, "C01_010_0810", "Npc007A"}, {79, "C01_010_0830", "Cpl001A"},
    {83, "C01_010_0860", "Npc004A"}, {84, "C01_010_0870", "Cpl002A"}, {85, "C01_010_0880", "Npc004A"},
    {86, "C01_010_0890", "Cpl001A"}, {87, "C01_010_0891", "Npc004A"}, {88, "C01_010_0900", "Cpl006A"},
    {89, "C01_010_0910", "Cpl001A"}, {90, "C01_010_0911", "Cpl006A"}, {91, "C01_010_0930", "Npc008A"},
    {92, "C01_010_0940", "Cpl001A"}, {93, "C01_010_0941", "Npc008A"}, {94, "C01_010_0950", "Cpl001A"},
    {95, "C01_010_0960", "Cpl002A"}, {96, "C01_010_0970", "Cpl001A"}, {107, "C01_010_1120", "Cpl011A"},
    {108, "C01_010_1121", "Cpl011A"}, {109, "C01_010_1130", "Cpl011A"}, {110, "C01_010_1131", "Cpl011A"},
    {111, "C01_010_1132", "Cpl011A"}, {112, "C01_010_1133", "Cpl011A"}, {113, "C01_010_1134", "Cpl011A"},
    {114, "C01_010_1140", "Cpl011A"}, {115, "C01_010_1160", "Cpl012A"}, {116, "C01_010_1170", "Cpl011A"},
    {117, "C01_010_1180", "Cpl012A"}, {118, "C01_010_1190", "Cpl012A"}, {119, "C01_010_1220", "Cpl011A"},
    {120, "C01_010_1230", "Cpl012A"}, {121, "C01_010_1240", "Cpl012A"}, {122, "C01_010_1250", "Cpl012A"},
    {123, "C01_010_1260", "Cpl011A"}, {124, "C01_010_1261", "Cpl012A"}, {125, "C01_010_1270", "Cpl011A"},
    {126, "C01_010_1271", "Cpl012A"}, {127, "C01_010_1272", "Cpl011A"}, {128, "C01_010_1280", "Cpl012A"},
    {129, "C01_010_1281", "Cpl012A"}, {130, "C01_010_1290", "Cpl011A"}, {131, "C01_010_1291", "Cpl011A"},
    {132, "C01_010_1300", "Cpl012A"}, {133, "C01_010_1310", "Cpl012A"}, {134, "C01_010_1320", "Cpl012A"},
    {135, "C01_010_1330", "Cpl012A"}, {136, "C01_010_1340", "Cpl011A"}, {138, "C01_010_1380", "Cpl011A"},
    {139, "C01_010_1390", "Cpl011A"}, {140, "C01_010_1391", "Cpl011A"}, {141, "C01_010_1392", "Cpl011A"},
    {142, "C01_010_1393", "Cpl011A"}, {143, "C01_010_1400", "Cpl011A"}, {144, "C01_010_1410", "Cpl012A"},
    {145, "C01_010_1430", "Cpl012A"}, {146, "C01_010_1440", "Cpl001A"}, {147, "C01_010_1450", "Cpl012A"},
    {148, "C01_010_1470", "Cpl012A"}, {149, "C01_010_1480", "Cpl001A"}, {150, "C01_010_1490", "Cpl012A"},
    {151, "C01_010_1510", "Cpl012A"}, {152, "C01_010_1520", "Cpl012A"}, {154, "C01_010_1550", "Cpl012A"},
    {155, "C01_010_1560", "Cpl001A"}, {156, "C01_010_1570", "Cpl012A"}, {157, "C01_010_1590", "Cpl012A"},
    {158, "C01_010_1600", "Cpl012A"}, {159, "C01_010_1610", "Cpl012A"}, {160, "C01_010_1630", "Cpl012A"},
    {161, "C01_010_1640", "Cpl006A"}, {162, "C01_010_1660", "Cpl001A"}, {163, "C01_010_1670", "Cpl001A"},
    {164, "C01_010_1680", "Cpl012A"}, {165, "C01_010_1690", "Cpl012A"}, {166, "C01_010_1710", "Npc007A"},
    {167, "C01_010_1720", "Cpl001A"}, {168, "C01_010_1730", "Cpl001A"}, {169, "C01_010_1750", "Cpl001A"},
    {170, "C01_010_1760", "Cpl012A"}, {171, "C01_010_1770", "Cpl012A"}, {172, "C01_010_1790", "Cpl001A"},
    {173, "C01_010_1800", "Cpl012A"}, {174, "C01_010_1810", "Cpl012A"}, {175, "C01_010_1820", "Cpl012A"},
    {176, "C01_010_1830", "Cpl012A"}, {177, "C01_010_1840", "Cpl012A"}, {178, "C01_010_1850", "Cpl012A"},
    {179, "C01_010_1870", "Cpl001A"}, {180, "C01_010_1880", "Cpl012A"}, {181, "C01_010_1890", "Cpl012A"},
    {182, "C01_010_1900", "Cpl002A"}, {183, "C01_010_1910", "Cpl001A"}, {184, "C01_010_1911", "Cpl012A"},
    {185, "C01_010_1912", "Cpl001A"}, {186, "C01_010_1913", "Cpl001A"}, {187, "C01_010_1914", "Cpl012A"},
    {188, "C01_010_1920", "Cpl001A"}, {189, "C01_010_1930", "Cpl006A"}, {190, "C01_010_1940", "Cpl012A"},
    {191, "C01_010_1941", "Cpl012A"}, {192, "C01_010_1942", "Cpl001A"}, {193, "C01_010_1943", "Cpl012A"},
    {194, "C01_010_1944", "Cpl012A"}, {195, "C01_010_1945", "Cpl012A"}, {196, "C01_010_1946", "Cpl001A"},
    {197, "C01_010_1947", "Cpl012A"}, {198, "C01_010_1948", "Cpl001A"}, {199, "C01_010_1950", "Cpl001A"},
    {200, "C01_010_1960", "Cpl002A"}, {201, "C01_010_1970", "Cpl012A"}, {202, "C01_010_1990", "Cpl001A"},
    {203, "C01_010_2000", "Cpl012A"}, {204, "C01_010_2010", "Cpl012A"}, {205, "C01_010_2020", "Cpl001A"},
    {206, "C01_010_2030", "Cpl001A"}, {207, "C01_010_2040", "Npc004A"}, {208, "C01_010_2050", "Cpl001A"},
    {209, "C01_010_2060", "Cpl011A"}, {210, "C01_010_2071", "Cpl001A"}, {211, "C01_010_2072", "Npc004A"},
    {212, "C01_010_2073", "Npc007A"}, {213, "C01_010_2074", "Cpl006A"}, {214, "C01_010_2080", "Cpl011A"},
    {215, "C01_010_2090", "Cpl011A"}, {216, "C01_010_2100", "Cpl001A"}, {217, "C01_010_2110", "Cpl011A"},
    {218, "C01_010_2120", "Cpl011A"}, {219, "C01_010_2130", "Cpl011A"}, {220, "C01_010_2140", "Cpl011A"},
    {221, "C01_010_2150", "Cpl011A"}, {222, "C01_010_2160", "Cpl001A"}, {223, "C01_010_2170", "Cpl001A"},
    {224, "C01_010_2180", "Cpl011A"}, {225, "C01_010_2190", "Cpl001A"}, {226, "C01_010_2200", "Cpl001A"},
    {227, "C01_010_2210", "Cpl001A"}, {228, "C01_010_2220", "Cpl002A"}, {229, "C01_010_2230", "Cpl001A"},
    {230, "C01_010_2240", "Cpl002A"}, {233, "C01_010_2270", "Cpl001A"}, {234, "C01_010_2280", "Cpl001A"},
    {235, "C01_010_2290", "Cpl001A"}, {236, "C01_010_2300", "Cpl002A"}, {237, "C01_010_2310", "Cpl001A"},
    {238, "C01_010_2311", "Cpl001A"}, {239, "C01_010_2312", "Cpl002A"}, {240, "C01_010_2313", "Cpl001A"},
    {241, "C01_010_2314", "Cpl002A"}, {242, "C01_010_2315", "Cpl001A"}, {243, "C01_010_2316", "Cpl001A"},
    {244, "C01_010_2320", "Cpl001A"}, {245, "C01_010_2330", "Cpl001A"}, {246, "C01_010_2340", "Cpl002A"},
    {247, "C01_010_2350", "Cpl001A"}, {248, "C01_010_2360", "Cpl002A"}, {249, "C01_010_2370", "Cpl001A"},
    {250, "C01_010_2380", "Cpl002A"}, {251, "C01_010_2390", "Cpl001A"}, {252, "C01_010_2400", "Cpl002A"},
    {253, "C01_010_2410", "Cpl002A"}, {254, "C01_010_2420", "Cpl002A"}, {255, "C01_010_2430", "Cpl001A"},
    {256, "C01_010_2440", "Cpl001A"}, {257, "C01_010_2450", "Cpl001A"}, {258, "C01_010_2460", "Cpl002A"},
    {259, "C01_010_2461", "Cpl001A"}, {260, "C01_010_2470", "Cpl002A"}, {261, "C01_010_2471", "Cpl001A"},
    {262, "C01_010_2472", "Cpl002A"}, {263, "C01_010_2473", "Cpl001A"}, {264, "C01_010_2474", "Cpl002A"},
    {265, "C01_010_2480", "Cpl002A"}, {266, "C01_010_2481", "Cpl001A"}, {267, "C01_010_2482", "Cpl002A"},
    {268, "C01_010_2483", "Cpl001A"}, {269, "C01_010_2490", "Cpl001A"}, {270, "C01_010_2491", "Cpl002A"},
    {271, "C01_010_2492", "Cpl001A"}, {272, "C01_010_2500", "Cpl001A"}, {273, "C01_010_2510", "Cpl002A"},
    {274, "C01_010_2520", "Cpl001A"}, {275, "C01_010_2530", "Cpl002A"}, {276, "C01_010_2540", "Cpl001A"},
    {277, "C01_010_2550", "Cpl001A"}, {278, "C01_010_2551", "Cpl001A"}, {279, "C01_010_2560", "Cpl002A"},
    {280, "C01_010_2570", "Cpl001A"}, {281, "C01_010_2580", "Cpl002A"}, {282, "C01_010_2590", "Cpl001A"},
    {283, "C01_010_2600", "Cpl001A"}, {284, "C01_010_2610", "Cpl001A"}, {285, "C01_010_2620", "Cpl002A"},
    {286, "C01_010_2630", "Cpl001A"}, {287, "C01_010_2640", "Cpl002A"}, {288, "C01_010_2650", "Cpl001A"},
    {289, "C01_010_2660", "Cpl001A"}, {290, "C01_010_2661", "Cpl002A"}, {291, "C01_010_2670", "Cpl001A"},
    {292, "C01_010_2671", "Cpl002A"}, {293, "C01_010_2672", "Cpl001A"}, {294, "C01_010_2673", "Cpl002A"},
    {295, "C01_010_2680", "Cpl002A"}, {298, "C01_010_2690", "Cpl001A"}, {299, "C01_010_2700", "Cpl002A"},
    {300, "C01_010_2710", "Cpl001A"}, {304, "C01_010_2750", "Cpl002A"}, {305, "C01_010_2751", "Cpl001A"},
    {306, "C01_010_2760", "Cpl001A"}, {307, "C01_010_2761", "Cpl002A"}, {308, "C01_010_2762", "Cpl001A"},
    {309, "C01_010_2763", "Cpl002A"}, {310, "C01_010_2764", "Cpl001A"}, {311, "C01_010_2770", "Cpl002A"},
    {312, "C01_010_2780", "Cpl001A"}, {314, "C01_010_2800", "Cpl002A"}, {315, "C01_010_2810", "Cpl001A"},
    {318, "C01_010_2840", "Cpl001A"}, {319, "C01_010_2850", "Cpl002A"}, {320, "C01_010_2860", "Cpl001A"},
    {323, "C01_010_2890", "Cpl001A"}, {324, "C01_010_2900", "Cpl001A"}, {325, "C01_010_2910", "Cpl001A"},
    {326, "C01_010_2920", "Cpl002A"}, {327, "C01_010_2930", "Cpl006A"}, {328, "C01_010_2940", "Cpl001A"},
    {329, "C01_010_2950", "Cpl006A"}, {330, "C01_010_2960", "Cpl006A"}, {331, "C01_010_2970", "Npc007A"},
    {332, "C01_010_2980", "Cpl006A"}, {333, "C01_010_2990", "Npc007A"}, {334, "C01_010_3000", "Cpl001A"},
    {335, "C01_010_3010", "Npc007A"}, {336, "C01_010_3020", "Npc007A"}, {337, "C01_010_3030", "Cpl006A"},
    {338, "C01_010_3040", "Npc007A"}, {339, "C01_010_3060", "Npc007A"}, {340, "C01_010_3070", "Cpl001A"},
    {341, "C01_010_3080", "Cpl006A"}, {345, "C01_020_0000", "Cpl001A"}, {346, "C01_020_0001", "Npc007A"},
    {347, "C01_020_0002", "Cpl006A"}, {348, "C01_020_0003", "Npc004A"}, {349, "C01_020_0004", "Npc008A"},
    {350, "C01_020_006A0", "Cpl001A"}, {351, "C01_020_006A1", "Cpl011A"}, {352, "C01_020_006A2", "Cpl001A"},
    {353, "C01_020_006A3", "Cpl011A"}, {354, "C01_020_006A4", "Cpl011A"}, {355, "C01_020_006A5", "Cpl011A"},
    {356, "C01_020_006A6", "Cpl001A"}, {357, "C01_020_006A7", "Cpl011A"}, {358, "C01_020_006B0", "Cpl001A"},
    {359, "C01_020_006B1", "Cpl001A"}, {360, "C01_020_006B2", "Cpl011A"}, {361, "C01_020_0050", "Cpl001A"},
    {362, "C01_020_0060", "Cpl011A"}, {364, "C01_020_0062", "Cpl011A"}, {365, "C01_020_0070", "Cpl001A"},
    {366, "C01_020_0080", "Cpl011A"}, {367, "C01_020_0090", "Cpl011A"}, {368, "C01_020_0100", "Cpl001A"},
    {369, "C01_020_0110", "Cpl001A"}, {370, "C01_020_0120", "Cpl011A"}, {371, "C01_020_0130", "Cpl012A"},
    {372, "C01_020_0140", "Cpl012A"}, {373, "C01_020_0150", "Cpl012A"}, {374, "C01_020_0170", "Cpl012A"},
    {375, "C01_020_0180", "Cpl012A"}, {376, "C01_020_0190", "Cpl012A"}, {377, "C01_020_0200", "Cpl012A"},
    {378, "C01_020_0210", "Cpl001A"}, {379, "C01_020_0220", "Cpl001A"}, {380, "C01_020_0230", "Cpl012A"},
    {381, "C01_020_0240", "Cpl012A"}, {382, "C01_020_0260", "Cpl012A"}, {383, "C01_020_0261", "Cpl001A"},
    {384, "C01_020_0262", "Cpl001A"}, {385, "C01_020_0263", "Cpl012A"}, {386, "C01_020_0264", "Cpl012A"},
    {387, "C01_020_0265", "Cpl012A"}, {388, "C01_020_0266", "Cpl001A"}, {389, "C01_020_0280", "Cpl001A"},
    {390, "C01_020_0281", "Cpl011A"}, {391, "C01_020_0290", "Cpl011A"}, {392, "C01_020_0300", "Cpl012A"},
    {393, "C01_020_0301", "Cpl012A"}, {394, "C01_020_0302", "Cpl012A"}, {395, "C01_020_0310", "Cpl012A"},
    {396, "C01_020_0320", "Cpl012A"}, {397, "C01_020_0320A", "Cpl012A"}, {398, "C01_020_0321", "Cpl001A"},
    {400, "C01_020_0330", "Cpl012A"}, {401, "C01_020_0350", "Cpl012A"}, {402, "C01_020_0390", "Cpl012A"},
    {404, "C01_020_0410", "Cpl011A"}, {405, "C01_020_0420", "Cpl011A"}, {406, "C01_020_0440", "Cpl001A"},
    {407, "C01_020_0460", "Cpl011A"}, {408, "C01_020_0480", "Cpl001A"}, {409, "C01_020_0490", "Cpl011A"},
    {410, "C01_020_0510", "Cpl011A"}, {411, "C01_020_0530", "Cpl001A"}, {412, "C01_020_0590", "Cpl012A"},
    {413, "C01_020_0610", "Cpl001A"}, {414, "C01_020_0611", "Cpl001A"}, {415, "C01_020_0620", "Cpl011A"},
    {416, "C01_020_0630", "Cpl011A"}, {417, "C01_020_0631", "Cpl012A"}, {418, "C01_020_0632", "Cpl012A"},
    {419, "C01_020_0633", "Cpl012A"}, {420, "C01_020_0634", "Cpl001A"}, {421, "C01_020_0640", "Cpl001A"},
    {422, "C01_020_0650", "Cpl001A"}, {423, "C01_020_0651", "Cpl012A"}, {424, "C01_020_0652", "Cpl012A"},
    {426, "C01_020_0670", "Cpl012A"}, {427, "C01_020_1060", "Cpl012A"}, {428, "C01_020_1080", "Cpl011A"},
    {429, "C01_020_1090", "Cpl012A"}, {430, "C01_020_1100", "Cpl012A"}, {431, "C01_020_1120", "Cpl011A"},
    {432, "C01_020_1130", "Cpl012A"}, {433, "C01_020_1140", "Cpl011A"}, {434, "C01_020_1160", "Cpl011A"},
    {435, "C01_020_1180", "Cpl012A"}, {436, "C01_020_1190", "Cpl012A"}, {437, "C01_020_1200", "Cpl012A"},
    {438, "C01_020_1210", "Cpl012A"}, {439, "C01_020_1230", "Cpl012A"}, {440, "C01_020_1250", "Cpl001A"},
    {441, "C01_020_1270", "Cpl012A"}, {442, "C01_020_1280", "Cpl011A"}, {443, "C01_020_1290", "Cpl012A"},
    {444, "C01_020_1300", "Cpl012A"}, {445, "C01_020_1320", "Cpl012A"}, {446, "C01_020_1330", "Cpl011A"},
    {447, "C01_020_1340", "Npc007A"}, {448, "C01_020_1350", "Cpl011A"}, {449, "C01_020_1360", "Cpl006A"},
    {450, "C01_020_1380", "Cpl001A"}, {451, "C01_020_1400", "Cpl006A"}, {452, "C01_020_1420", "Cpl001A"},
    {453, "C01_020_1430", "Cpl006A"}, {454, "C01_020_1440", "Cpl006A"}, {455, "C01_020_1450", "Npc007A"},
    {456, "C01_020_1460", "Cpl011A"}, {459, "C01_020_1480", "Npc007A"}, {460, "C01_020_1490", "Cpl011A"},
    {461, "C01_020_1510", "Cpl011A"}, {462, "C01_020_1520", "Npc007A"}, {463, "C01_020_1530", "Cpl006A"},
    {464, "C01_020_1540", "Cpl011A"}, {465, "C01_020_1541", "Cpl011A"}, {466, "C01_020_1560", "Cpl011A"},
    {467, "C01_020_1561", "Cpl011A"}, {468, "C01_020_1580", "Cpl011A"}, {469, "C01_020_1590", "Cpl011A"},
    {483, "C01_030_0000", "Npc009A"}, {484, "C01_030_0010", "Npc009A"}, {485, "C01_030_0020", "Npc043A"},
    {486, "C01_030_0030", "Npc043A"}, {487, "C01_030_0040", "Npc009A"}, {488, "C01_030_0050", "Npc043A"},
    {489, "C01_030_0051", "Npc043A"}, {490, "C01_030_0052", "Cpl001A"}, {491, "C01_030_0053", "Cpl001A"},
    {492, "C01_030_0060", "Cpl011A"}, {493, "C01_030_0070", "Cpl002A"}, {494, "C01_030_0080", "Cpl011A"},
    {495, "C01_030_0090", "Cpl011A"}, {496, "C01_030_0100", "Cpl002A"}, {497, "C01_030_0120", "Cpl011A"},
    {498, "C01_030_0130", "Cpl011A"}, {499, "C01_030_0140", "Cpl011A"}, {500, "C01_030_0150", "Cpl011A"},
    {501, "C01_030_0160", "Cpl011A"}, {502, "C01_030_0180", "Cpl002A"}, {503, "C01_030_0190", "Cpl002A"},
    {504, "C01_030_0200", "Cpl011A"}, {505, "C01_030_0210", "Cpl011A"}, {506, "C01_030_0220", "Cpl002A"},
    {507, "C01_030_0230", "Cpl011A"}, {508, "C01_030_0240", "Cpl011A"}, {509, "C01_030_0250", "Cpl011A"},
    {510, "C01_030_0260", "Cpl002A"}, {511, "C01_030_0270", "Cpl002A"}, {512, "C01_030_0280", "Cpl002A"},
    {513, "C01_030_0290", "Cpl002A"}, {514, "C01_030_0291", "Cpl002A"}, {515, "C01_030_0292", "Cpl002A"},
    {516, "C01_030_0293", "Cpl002A"}, {517, "C01_030_0294", "Cpl002A"}, {518, "C01_030_0300", "Cpl002A"},
    {519, "C01_030_0310", "Cpl002A"}, {520, "C01_030_0320", "Cpl002A"}, {521, "C01_030_0420", "Cpl011A"},
    {522, "C01_030_0430", "Cpl011A"}, {523, "C01_030_0450", "Cpl011A"}, {524, "C01_030_0460", "Cpl002A"},
    {525, "C01_030_0470", "Cpl002A"}, {526, "C01_030_0480", "Cpl002A"}, {527, "C01_030_0490", "Cpl002A"},
    {528, "C01_030_0500", "Cpl002A"}, {529, "C01_030_0501", "Cpl002A"}, {530, "C01_030_0510", "Cpl002A"},
    {531, "C01_030_0520", "Cpl002A"}, {532, "C01_030_0540", "Cpl002A"}, {533, "C01_030_0550", "Cpl002A"},
    {534, "C01_030_0560", "Cpl002A"}, {535, "C01_030_0570", "Cpl002A"}, {536, "C01_030_0580", "Cpl011A"},
    {537, "C01_030_0590", "Cpl002A"}, {539, "C01_030_0600", "Cpl011A"}, {540, "C01_030_0610", "Cpl011A"},
    {541, "C01_030_0620", "Cpl011A"}, {542, "C01_030_0621", "Cpl011A"}, {543, "C01_030_0622", "Cpl011A"},
    {544, "C01_030_0623", "Cpl011A"}, {545, "C01_030_0624", "Cpl011A"}, {546, "C01_030_0625", "Cpl011A"},
    {547, "C01_030_0626", "Cpl011A"}, {548, "C01_030_0627", "Cpl011A"}, {549, "C01_030_0628", "Cpl011A"},
    {550, "C01_030_0850", "Cpl011A"}, {551, "C01_030_0860", "Cpl011A"}, {552, "C01_030_0861", "Cpl011A"},
    {553, "C01_030_0862", "Cpl011A"}, {554, "C01_030_0863", "Cpl011A"}, {555, "C01_030_0864", "Cpl011A"},
    {556, "C01_030_0865", "Cpl011A"}, {557, "C01_030_0866", "Cpl011A"}, {558, "C01_030_0870", "Cpl002A"},
    {559, "C01_030_0880", "Cpl002A"}, {560, "C01_030_0881", "Cpl002A"}, {561, "C01_030_0882", "Cpl002A"},
    {562, "C01_030_0883", "Cpl002A"}, {563, "C01_030_0884", "Cpl002A"}, {564, "C01_030_0885", "Cpl002A"},
    {565, "C01_030_0886", "Cpl002A"}, {566, "C01_030_0900", "Cpl011A"}, {567, "C01_030_0901", "Cpl011A"},
    {568, "C01_030_1000", "Cpl002A"}, {569, "C01_030_1010", "Cpl002A"}, {570, "C01_040_0000", "Nar001"},
    {571, "C01_040_0010", "Nar001"}, {572, "C01_040_0020", "Nar001"}, {573, "C01_040_0021", "Cpl001A"},
    {574, "C01_040_0022", "Cpl001A"}, {575, "C01_040_0023", "Cpl001A"}, {576, "C01_040_0024", "Cpl001A"},
    {577, "C01_040_0025", "Cpl001A"}, {578, "C01_040_0026", "Cpl001A"}, {579, "C01_040_0027", "Cpl001A"},
    {580, "C01_040_0028", "Cpl001A"}, {581, "C01_040_0030", "Cpl001A"}, {582, "C01_040_0040", "Cpl001A"},
    {583, "C01_040_0050", "Cpl001A"}, {584, "C01_040_0070", "Npc014A"}, {585, "C01_040_0080", "Cpl001A"},
    {586, "C01_040_0090", "Npc014A"}, {587, "C01_040_0100", "Npc014A"}, {588, "C01_040_0120", "Cpl001A"},
    {589, "C01_040_0130", "Cpl001A"}, {590, "C01_040_0140", "Npc014A"}, {591, "C01_040_0150", "Npc014A"},
    {592, "C01_040_0160", "Npc014A"}, {593, "C01_040_0170", "Npc014A"}, {594, "C01_040_0190", "Cpl002A"},
    {595, "C01_040_0200", "Cpl002A"}, {596, "C01_040_0210", "Cpl002A"}, {597, "C01_040_0211", "Cpl002A"},
    {598, "C01_040_0212", "Cpl002A"}, {599, "C01_040_0213", "Cpl002A"}, {600, "C01_040_0214", "Cpl002A"},
    {601, "C01_040_0215", "Cpl002A"}, {602, "C01_040_0220", "Cpl002A"}, {603, "C01_040_0230", "Cpl011A"},
    {604, "C01_040_0231", "Cpl002A"}, {605, "C01_040_0232", "Cpl011A"}, {606, "C01_040_0233", "Cpl002A"},
    {607, "C01_040_0234", "Cpl002A"}, {608, "C01_040_0235", "Cpl011A"}, {609, "C01_040_0236", "Cpl002A"},
    {610, "C01_040_0237", "Cpl002A"}, {611, "C01_040_0240", "Cpl011A"}, {612, "C01_040_0241", "Cpl002A"},
    {613, "C01_040_0250", "Cpl002A"}, {614, "C01_040_0260", "Cpl002A"}, {615, "C01_040_0280", "Cpl002A"},
    {616, "C01_040_0290", "Cpl002A"}, {617, "C01_040_0291", "Cpl002A"}, {618, "C01_040_0300", "Cpl011A"},
    {619, "C01_040_0310", "Cpl002A"}, {620, "C01_040_0320", "Cpl011A"}, {621, "C01_040_0321", "Cpl011A"},
    {622, "C01_040_0340", "Cpl011A"}, {623, "C01_040_0350", "Cpl002A"}, {624, "C01_040_0360", "Cpl011A"},
    {625, "C01_040_0370", "Cpl011A"}, {626, "C01_040_0380", "Cpl002A"}, {627, "C01_040_0381", "Cpl011A"},
    {628, "C01_040_0382", "Cpl011A"}, {629, "C01_040_0383", "Cpl011A"}, {630, "C01_040_0390", "Cpl011A"},
    {631, "C01_040_0400", "Cpl002A"}, {661, "C01_040_0751", "Cpl002A"}, {662, "C01_040_0752", "Cpl011A"},
    {663, "C01_040_0753A", "Cpl011A"}, {664, "C01_040_0753B", "Cpl002A"}, {665, "C01_040_0753C", "Cpl011A"},
    {666, "C01_040_0754", "Cpl011A"}, {667, "C01_040_0754A", "Cpl002A"}, {668, "C01_040_0754B", "Cpl011A"},
    {669, "C01_040_0754C", "Cpl002A"}, {670, "C01_040_0754D", "Cpl002A"}, {671, "C01_040_0754E", "Cpl011A"},
    {672, "C01_040_0754F", "Cpl011A"}, {673, "C01_040_0754G", "Cpl002A"}, {674, "C01_040_0755", "Cpl002A"},
    {675, "C01_040_0756", "Cpl002A"}, {676, "C01_040_0757", "Cpl002A"}, {677, "C01_040_0760", "Cpl002A"},
    {678, "C01_040_0770", "Cpl002A"}, {679, "C01_040_0780", "Cpl011A"}, {680, "C01_040_0781", "Cpl002A"},
    {681, "C01_040_0782", "Cpl002A"}, {682, "C01_040_0790", "Cpl002A"}, {683, "C01_040_0800", "Cpl002A"},
    {684, "C01_040_0810", "Cpl002A"}, {685, "C01_040_0820", "Cpl002A"}, {686, "C01_040_0860", "Cpl011A"},
    {687, "C01_040_0861", "Cpl002A"}, {688, "C01_040_0862", "Cpl002A"}, {689, "C01_040_0863", "Cpl002A"},
    {690, "C01_040_0870", "Cpl002A"}, {691, "C01_040_0880", "Cpl002A"}, {692, "C01_040_0881", "Cpl002A"},
    {693, "C01_040_0890", "Cpl002A"}, {694, "C01_040_0900", "Cpl011A"}, {695, "C01_040_0910", "Cpl011A"},
    {696, "C01_040_0920", "Cpl002A"}, {697, "C01_040_0930", "Cpl011A"}, {698, "C01_040_0940", "Cpl002A"},
    {699, "C01_040_0950", "Cpl011A"}, {700, "C01_040_0960", "Cpl002A"}, {701, "C01_040_0961", "Cpl011A"},
    {702, "C01_040_0962", "Cpl002A"}, {703, "C01_040_0963", "Cpl011A"}, {704, "C01_040_0964", "Cpl002A"},
    {705, "C01_040_0965", "Cpl011A"}, {706, "C01_040_0966", "Cpl002A"}, {707, "C01_040_0970", "Cpl011A"},
    {708, "C01_040_0980", "Cpl011A"}, {709, "C01_040_0990", "Cpl002A"}, {710, "C01_040_1000", "Cpl011A"},
    {711, "C01_040_1010", "Cpl002A"}, {712, "C01_040_1020", "Cpl011A"}, {713, "C01_040_1030", "Cpl002A"},
    {714, "C01_040_1040", "Cpl011A"}, {715, "C01_040_1050", "Cpl002A"}, {716, "C01_040_1060", "Cpl011A"},
    {731, "C01_050_0000", "Cpl003A"}, {732, "C01_050_0020", "Cpl003A"}, {733, "C01_050_0030", "Cpl003A"},
    {734, "C01_050_0040", "Cpl003A"}, {735, "C01_050_0050", "Cpl002A"}, {736, "C01_050_0060", "Cpl002A"},
    {737, "C01_050_0070", "Cpl002A"}, {738, "C01_050_0080", "Cpl002A"}, {739, "C01_050_0081", "Cpl002A"},
    {740, "C01_050_0090", "Cpl002A"}, {741, "C01_050_0100", "Cpl011A"}, {742, "C01_050_0110", "Cpl006A"},
    {743, "C01_050_0120", "Cpl002A"}, {744, "C01_050_0130", "Cpl006A"}, {745, "C01_050_0140", "Cpl006A"},
    {746, "C01_050_0160", "Cpl011A"}, {749, "C01_050_0190", "Cpl003A"}, {750, "C01_050_0200", "Cpl011A"},
    {751, "C01_050_0210", "Cpl013A"}, {752, "C01_050_0220", "Cpl011A"}, {753, "C01_050_0230", "Cpl003A"},
    {754, "C01_050_0240", "Cpl003A"}, {755, "C01_050_0260", "Cpl003A"}, {756, "C01_050_0280", "Cpl006A"},
    {757, "C01_050_0290", "Cpl013A"}, {758, "C01_050_0310", "Cpl013A"}, {759, "C01_050_0330", "Cpl011A"},
    {760, "C01_050_0350", "Cpl011A"}, {761, "C01_050_0360", "Cpl003A"}, {762, "C01_050_0370", "Cpl003A"},
    {763, "C01_050_0380", "Cpl013A"}, {764, "C01_050_0390", "Cpl014A"}, {765, "C01_050_0400", "Cpl006A"},
    {766, "C01_050_0410", "Cpl006A"}, {767, "C01_050_0420", "Cpl006A"}, {768, "C01_050_0430", "Cpl007A"},
    {769, "C01_050_0440", "Cpl006A"}, {770, "C01_050_0441", "Cpl002A"}, {771, "C01_050_0443", "Cpl007A"},
    {772, "C01_050_0444", "Cpl008A"}, {773, "C01_050_0445", "Cpl010A"}, {774, "C01_050_0446", "Cpl002A"},
    {775, "C01_050_0450", "Cpl003A"}, {776, "C01_050_0460", "Cpl011A"}, {777, "C01_050_0461", "Cpl011A"},
    {778, "C01_050_0462", "Cpl002A"}, {779, "C01_050_0470", "Cpl007A"}, {780, "C01_050_0490", "Cpl003A"},
    {781, "C01_050_0501", "Cpl002A"}, {782, "C01_050_0510", "Cpl014A"}, {783, "C01_050_0511", "Cpl002A"},
    {784, "C01_050_0512", "Cpl007A"}, {785, "C01_050_0513", "Cpl014A"}, {786, "C01_050_0514", "Cpl007A"},
    {787, "C01_050_0515", "Cpl002A"}, {788, "C01_050_0516", "Cpl014A"}, {789, "C01_050_0517", "Cpl007A"},
    {790, "C01_050_0518", "Cpl002A"}, {791, "C01_050_0520", "Cpl003A"}, {792, "C01_050_0531", "Cpl007A"},
    {793, "C01_050_0540", "Cpl013A"}, {794, "C01_050_0550", "Cpl014A"}, {795, "C01_050_0560", "Cpl007A"},
    {796, "C01_050_0580", "Cpl007A"}, {797, "C01_050_0590", "Cpl007A"}, {798, "C01_050_0600", "Cpl011A"},
    {799, "C01_050_0601", "Cpl006A"}, {800, "C01_050_0610", "Cpl003A"}, {801, "C01_050_0620", "Cpl013A"},
    {802, "C01_050_0630", "Cpl013A"}, {803, "C01_050_0640", "Cpl013A"}, {804, "C01_050_0641", "Cpl013A"},
    {805, "C01_050_0642", "Cpl002A"}, {806, "C01_050_0650", "Cpl008A"}, {807, "C01_050_0660", "Cpl006A"},
    {808, "C01_050_0661", "Cpl006A"}, {809, "C01_050_0662", "Cpl006A"}, {810, "C01_050_0663", "Cpl002A"},
    {811, "C01_050_0664", "Cpl006A"}, {812, "C01_050_0665", "Cpl013A"}, {813, "C01_050_0666", "Cpl008A"},
    {814, "C01_050_0667", "Cpl002A"}, {815, "C01_050_0668", "Cpl006A"}, {816, "C01_050_0670", "Cpl008A"},
    {817, "C01_050_0671", "Cpl013A"}, {818, "C01_050_0680", "Cpl008A"}, {819, "C01_050_0680A", "Cpl010A"},
    {820, "C01_050_0681", "Cpl008A"}, {821, "C01_050_0682", "Cpl013A"}, {822, "C01_050_0690", "Cpl013A"},
    {823, "C01_050_0700", "Cpl006A"}, {824, "C01_050_0710", "Cpl008A"}, {825, "C01_050_0720", "Cpl010A"},
    {826, "C01_050_0730", "Cpl008A"}, {827, "C01_050_0740", "Cpl008A"}, {828, "C01_050_0750", "Cpl013A"},
    {829, "C01_050_0760", "Cpl008A"}, {830, "C01_050_0780", "Cpl008A"}, {831, "C01_050_0790", "Cpl008A"},
    {832, "C01_050_0800", "Cpl008A"}, {833, "C01_050_0810", "Cpl013A"}, {834, "C01_050_0820", "Cpl008A"},
    {835, "C01_050_0830", "Cpl006A"}, {836, "C01_050_0840", "Cpl006A"}, {837, "C01_050_0860", "Cpl003A"},
    {838, "C01_050_0870", "Cpl003A"}, {839, "C01_050_0890", "Cpl006A"}, {840, "C01_050_0900", "Cpl003A"},
    {841, "C01_050_0920", "Cpl003A"}, {842, "C01_050_0940", "Cpl006A"}, {843, "C01_050_0970", "Cpl011A"},
    {844, "C01_050_0980", "Cpl013A"}, {845, "C01_050_0990", "Cpl013A"}, {846, "C01_050_1000", "Cpl002A"},
    {847, "C01_050_1010", "Cpl003A"}, {848, "C01_050_1020", "Cpl003A"}, {849, "C01_050_1030", "Cpl013A"},
    {850, "C01_050_1040", "Cpl013A"}, {851, "C01_050_1041", "Cpl013A"}, {852, "C01_050_1050", "Cpl003A"},
    {853, "C01_050_1070", "Cpl013A"}, {854, "C01_050_1081", "Cpl011A"}, {855, "C01_050_1090", "Cpl011A"},
    {856, "C01_050_1110", "Cpl006A"}, {857, "C01_050_1130", "Cpl006A"}, {858, "C01_050_1131", "Cpl002A"},
    {859, "C01_050_1141", "Cpl002A"}, {860, "C01_050_1142", "Cpl002A"}, {861, "C01_050_1143", "Cpl002A"},
    {862, "C01_050_1144", "Cpl011A"}, {863, "C01_050_1147", "Cpl006A"}, {864, "C01_050_1150", "Cpl006A"},
    {865, "C01_050_1170", "Cpl011A"}, {866, "C01_050_1190", "Cpl002A"}, {867, "C01_050_1191", "Cpl006A"},
    {868, "C01_050_1192", "Cpl011A"}, {869, "C01_050_1193", "Cpl006A"}, {870, "C01_050_1194", "Cpl002A"},
    {871, "C01_050_1195", "Cpl011A"}, {872, "C01_050_1196", "Cpl006A"}, {873, "C01_050_1197", "Cpl002A"},
    {874, "C01_050_1198", "Cpl003A"}, {875, "C01_050_1199", "Cpl013A"}, {876, "C01_050_1200", "Cpl003A"},
    {877, "C01_050_1220", "Cpl013A"}, {878, "C01_050_1230", "Cpl011A"}, {879, "C01_050_1250", "Cpl002A"},
    {880, "C01_050_1260", "Cpl011A"}, {881, "C01_050_1270", "Cpl003A"}, {882, "C01_050_1280", "Cpl003A"},
    {883, "C01_050_1290", "Cpl013A"}, {884, "C01_050_1300", "Cpl003A"}, {885, "C01_050_1310", "Cpl003A"},
    {886, "C01_050_1320", "Cpl013A"}, {887, "C01_050_1330", "Cpl003A"}, {888, "C01_050_1350", "Cpl013A"},
    {889, "C01_050_1360", "Cpl003A"}, {890, "C01_050_1370", "Cpl003A"}, {891, "C01_050_1390", "Cpl003A"},
    {892, "C01_050_1410", "Cpl006A"}, {893, "C01_050_1420", "Cpl002A"}, {894, "C01_050_1440", "Cpl002A"},
    {895, "C01_050_1450", "Cpl011A"}, {896, "C01_050_1460", "Cpl013A"}, {897, "C01_050_1480", "Cpl002A"},
    {898, "C01_050_1490", "Cpl011A"}, {899, "C01_050_1500", "Cpl006A"}, {900, "C01_050_1510", "Cpl013A"},
    {901, "C01_050_1511", "Cpl013A"}, {902, "C01_050_1512", "Cpl013A"}, {903, "C01_050_1513", "Cpl013A"},
    {904, "C01_050_1514", "Cpl013A"}, {905, "C01_050_1515", "Cpl013A"}, {906, "C01_050_1620", "Cpl011A"},
    {907, "C01_050_1630", "Cpl011A"}, {908, "C01_050_1640", "Cpl011A"}, {909, "C01_050_1650", "Cpl011A"},
    {910, "C01_050_1660", "Cpl011A"}, {911, "C01_050_1670", "Cpl011A"}, {912, "C01_050_1680", "Cpl011A"},
    {913, "C01_050_1690", "Cpl011A"}, {914, "C01_060_0000", "Nar001"}, {915, "C01_060_0010", "Cpl001A"},
    {916, "C01_060_0020", "Npc009A"}, {917, "C01_060_0030", "Cpl001A"}, {918, "C01_060_0040", "Npc009A"},
    {919, "C01_060_0050", "Cpl001A"}, {920, "C01_060_0060", "Npc043A"}, {921, "C01_060_0080", "Cpl001A"},
    {922, "C01_060_0081", "Cpl001A"}, {923, "C01_060_0090", "Npc009A"}, {924, "C01_060_0102", "Cpl001A"},
    {925, "C01_060_0110", "Cpl001A"}, {926, "C01_060_0111", "Cpl001A"}, {927, "C01_060_0112", "Cpl001A"},
    {928, "C01_060_0113", "Cpl001A"}, {929, "C01_060_0120", "Cpl001A"}, {930, "C01_060_0121", "Cpl001A"},
    {931, "C01_060_0130", "Npc009A"}, {932, "C01_060_0140", "Npc009A"}, {933, "C01_060_0150", "Npc009A"},
    {934, "C01_060_0160", "Npc012A"}, {935, "C01_060_0170", "Cpl013A"}, {936, "C01_060_0180", "Cpl013A"},
    {937, "C01_060_0181", "Cpl013A"}, {938, "C01_060_0191", "Cpl002A"}, {939, "C01_060_0200", "Cpl013A"},
    {940, "C01_060_0210", "Cpl002A"}, {941, "C01_060_0211", "Cpl001A"}, {942, "C01_060_0212", "Cpl001A"},
    {943, "C01_060_0213", "Cpl001A"}, {944, "C01_060_0220", "Cpl001A"}, {945, "C01_060_0230", "Cpl001A"},
    {946, "C01_060_0240", "Cpl013A"}, {947, "C01_060_0250", "Cpl013A"}, {948, "C01_060_0251", "Cpl013A"},
    {949, "C01_060_0252", "Cpl001A"}, {950, "C01_060_0253", "Cpl013A"}, {951, "C01_060_0260", "Cpl001A"},
    {952, "C01_060_0270", "Cpl001A"}, {953, "C01_060_0280", "Cpl001A"}, {954, "C01_060_0290", "Cpl001A"},
    {955, "C01_060_0300", "Cpl013A"}, {956, "C01_060_0320", "Cpl001A"}, {957, "C01_060_0330", "Cpl013A"},
    {958, "C01_060_0331", "Cpl001A"}, {959, "C01_060_0332", "Cpl013A"}, {960, "C01_060_0340", "Cpl013A"},
    {961, "C01_060_0341", "Cpl003A"}, {962, "C01_060_0343", "Cpl013A"}, {963, "C01_060_0350", "Cpl001A"},
    {964, "C01_060_0360", "Cpl001A"}, {965, "C01_060_0370", "Cpl001A"}, {966, "C01_060_0380", "Cpl013A"},
    {967, "C01_060_0381", "Cpl013A"}, {968, "C01_060_0390", "Cpl003A"}, {969, "C01_060_0400", "Cpl006A"},
    {970, "C01_060_0420", "Cpl001A"}, {971, "C01_060_0430", "Cpl002A"}, {972, "C01_060_0440", "Cpl001A"},
    {973, "C01_060_0450", "Cpl002A"}, {974, "C01_060_0460", "Cpl006A"}, {975, "C01_060_0470", "Cpl001A"},
    {976, "C01_060_0480", "Cpl006A"}, {977, "C01_060_0500", "Cpl001A"}, {978, "C01_060_0510", "Cpl001A"},
    {979, "C01_060_0520", "Cpl001A"}, {980, "C01_060_0530", "Cpl002A"}, {981, "C01_060_0540", "Cpl001A"},
    {982, "C01_060_0550", "Cpl006A"}, {983, "C01_060_0560", "Cpl006A"}, {984, "C01_060_0570", "Cpl001A"},
    {985, "C01_060_0590", "Cpl006A"}, {986, "C01_060_0600", "Cpl006A"}, {987, "C01_060_0610", "Cpl001A"},
    {988, "C01_060_0620", "Cpl001A"}, {989, "C01_060_0630", "Cpl002A"}, {990, "C01_060_0640", "Cpl001A"},
    {991, "C01_060_0641", "Cpl001A"}, {992, "C01_060_0650", "Cpl003A"}, {993, "C01_060_0652", "Cpl001A"},
    {994, "C01_060_0653", "Cpl001A"}, {995, "C01_060_0654", "Cpl001A"}, {996, "C01_060_0655", "Cpl001A"},
    {997, "C01_060_0661", "Cpl003A"}, {998, "C01_060_0662", "Cpl003A"}, {999, "C01_060_0663", "Cpl003A"},
    {1000, "C01_060_0670", "Cpl001A"}, {1001, "C01_060_0733", "Cpl003A"}, {1002, "C01_060_0734", "Cpl003A"},
    {1003, "C01_060_0740", "Cpl003A"}, {1004, "C01_060_0750", "Cpl003A"}, {1005, "C01_060_0751", "Cpl003A"},
    {1006, "C01_060_0760", "Cpl003A"}, {1007, "C01_060_0770", "Cpl001A"}, {1008, "C01_060_0773", "Cpl001A"},
    {1009, "C01_060_0774", "Cpl001A"}, {1010, "C01_060_0775", "Cpl003A"}, {1011, "C01_060_0776", "Cpl003A"},
    {1012, "C01_060_0777", "Cpl001A"}, {1014, "C01_060_1080", "Cpl003A"}, {1015, "C01_060_1090", "Cpl001A"},
    {1016, "C01_060_1091", "Cpl003A"}, {1017, "C01_060_1092", "Cpl003A"}, {1018, "C01_060_1093", "Cpl001A"},
    {1019, "C01_070_0000", "Cpl006A"}, {1020, "C01_070_0001", "Cpl006A"}, {1021, "C01_070_0002", "Cpl002A"},
    {1022, "C01_070_0010", "Cpl002A"}, {1023, "C01_070_0020", "Cpl006A"}, {1024, "C01_070_0030", "Cpl002A"},
    {1025, "C01_070_0040", "Cpl002A"}, {1026, "C01_070_0050", "Cpl006A"}, {1027, "C01_070_0060", "Cpl002A"},
    {1028, "C01_070_0061", "Cpl006A"}, {1029, "C01_070_0062", "Cpl002A"}, {1030, "C01_070_0063", "Cpl006A"},
    {1031, "C01_070_0064", "Cpl002A"}, {1032, "C01_070_0065", "Cpl002A"}, {1033, "C01_070_0066", "Cpl006A"},
    {1034, "C01_070_0070", "Cpl006A"}, {1035, "C01_070_0080", "Cpl002A"}, {1036, "C01_070_0090", "Cpl006A"},
    {1037, "C01_070_0100", "Cpl006A"}, {1038, "C01_070_0110", "Cpl002A"}, {1039, "C01_070_0120", "Cpl006A"},
    {1040, "C01_070_0130", "Cpl009A"}, {1041, "C01_070_0140", "Cpl006A"}, {1042, "C01_070_0150", "Cpl009A"},
    {1043, "C01_070_0160", "Cpl006A"}, {1044, "C01_070_0170", "Cpl006A"}, {1045, "C01_070_0180", "Cpl006A"},
    {1046, "C01_070_0190", "Cpl002A"}, {1047, "C01_070_0200", "Cpl009A"}, {1048, "C01_070_0220", "Cpl009A"},
    {1049, "C01_070_0221", "Cpl002A"}, {1050, "C01_070_0240", "Cpl002A"}, {1069, "C01_070_0431", "Cpl003A"},
    {1070, "C01_070_0432", "Cpl002A"}, {1071, "C01_070_0450", "Cpl003A"}, {1072, "C01_070_0460", "Cpl002A"},
    {1073, "C01_070_0461", "Cpl003A"}, {1074, "C01_070_0462", "Cpl002A"}, {1075, "C01_070_0470", "Cpl003A"},
    {1076, "C01_070_0480", "Cpl002A"}, {1104, "C01_070_1010", "Cpl003A"}, {1105, "C01_070_1020", "Cpl003A"},
    {1106, "C01_070_1030", "Cpl006A"}, {1107, "C01_070_1040", "Cpl006A"}, {1108, "C01_070_1050", "Cpl001A"},
    {1109, "C01_070_1060", "Cpl006A"}, {1110, "C01_070_1070", "Cpl001A"}, {1111, "C01_070_1080", "Cpl006A"},
    {1112, "C01_070_1090", "Cpl006A"}, {1113, "C01_070_1110", "Cpl001A"}, {1114, "C01_070_1120", "Cpl006A"},
    {1115, "C01_070_1130", "Cpl006A"}, {1116, "C01_070_1140", "Cpl001A"}, {1117, "C01_070_1160", "Cpl001A"},
    {1118, "C01_070_1170", "Cpl001A"}, {1119, "C01_070_1180", "Cpl006A"}, {1120, "C01_070_1200", "Cpl006A"},
    {1121, "C01_070_1210", "Cpl006A"}, {1122, "C01_070_1220", "Cpl006A"}, {1123, "C01_070_1230", "Cpl001A"},
    {1124, "C01_070_1240", "Cpl003A"}, {1125, "C01_070_1260", "Cpl003A"}, {1126, "C01_070_1270", "Cpl006A"},
    {1127, "C01_070_1280", "Npc007A"}, {1128, "C01_070_1290", "Cpl006A"}, {1129, "C01_070_1300", "Npc004A"},
    {1130, "C01_070_1310", "Cpl006A"}, {1131, "C01_070_1320", "Cpl006A"}, {1132, "C01_070_1330", "Cpl001A"},
    {1133, "C01_070_1340", "Cpl001A"}, {1134, "C01_070_1350", "Npc004A"}, {1135, "C01_070_1370", "Npc004A"},
    {1136, "C01_070_1380", "Cpl006A"}, {1137, "C01_070_1390", "Cpl006A"}, {1138, "C01_070_1400", "Cpl006A"},
    {1139, "C01_070_1410", "Npc004A"}, {1140, "C01_070_1420", "Cpl006A"}, {1141, "C01_070_1430", "Cpl006A"},
    {1142, "C01_070_1440", "Cpl006A"}, {1143, "C01_070_1460", "Cpl006A"}, {1156, "C01_070_1530", "Npc026A"},
    {1157, "C01_070_1560", "Npc026A"}, {1158, "C01_070_1570", "Cpl002A"}, {1159, "C01_070_1580", "Npc026A"},
    {1160, "C01_070_1590", "Cpl002A"}, {1161, "C01_010_2271", "Cpl001A"}, {1162, "C01_010_2291", "Cpl001A"},
    {1163, "C01_010_2292", "Cpl001A"}, {1164, "C01_010_2451", "Cpl001A"}, {1165, "C01_010_2452", "Cpl001A"},
    {1166, "C01_010_2453", "Cpl001A"}, {1167, "C01_010_2635", "Cpl002A"}, {1168, "C01_010_2662", "Cpl001A"},
    {1169, "C01_010_2663", "Cpl002A"}, {1170, "C01_010_2664", "Cpl001A"}, {1171, "C01_010_3081", "Npc007A"},
    {1172, "C01_030_0867", "Cpl011A"}, {1173, "C01_030_0871", "Cpl002A"}, {1174, "C01_030_0902", "Cpl011A"},
    {1175, "C01_030_0903", "Cpl011A"}, {1176, "C01_070_1481", "Cpl002A"}, {1186, "C01_010_2674", "Cpl002A"},
    {1187, "C01_010_2675", "Cpl001A"}, {1188, "C01_010_2676", "Cpl002A"}, {1189, "C01_010_2678", "Cpl002A"},
    {1190, "C01_010_2679", "Cpl001A"}, {1191, "C01_040_0384", "Cpl002A"}, {1200, "C01_010_0750", "Npc_ex01"},
    {1201, "C01_010_2070", "Npc_ex01"}, {1202, "C01_020_1470", "Npc_ex03"}, {1203, "C01_050_0170", "Npc_ex04"},
    {1205, "C01_020_0351", "Cpl001A"},
};
constexpr VoiceCue v_main_c02_cues[] = {
    {0, "C02_000_0000", "Nar001"}, {1, "C02_000_0010", "Nar001"}, {2, "C02_000_0020", "Nar001"},
    {3, "C02_000_0030", "Nar001"}, {4, "C02_010_0000", "Cpl002A"}, {6, "C02_010_0020", "Cpl002A"},
    {8, "C02_010_0040", "Cpl002A"}, {9, "C02_010_0050", "Cpl002A"}, {10, "C02_010_0060", "Cpl002A"},
    {11, "C02_010_0070", "Cpl002A"}, {12, "C02_010_0071", "Npc004A"}, {13, "C02_010_0080", "Npc004A"},
    {14, "C02_010_0090", "Npc004A"}, {15, "C02_010_0100", "Cpl002A"}, {16, "C02_010_0110", "Npc004A"},
    {17, "C02_010_0120", "Npc004A"}, {18, "C02_010_0130", "Npc004A"}, {19, "C02_010_0140", "Npc004A"},
    {20, "C02_010_0141", "Nar001"}, {21, "C02_010_0150", "Npc007A"}, {22, "C02_010_0160", "Cpl006A"},
    {23, "C02_010_0170", "Cpl002A"}, {24, "C02_010_0180", "Npc026A"}, {26, "C02_010_0191", "Nar001"},
    {27, "C02_010_0200", "Nar001"}, {28, "C02_010_0210", "Nar001"}, {29, "C02_010_0220", "Nar001"},
    {30, "C02_010_0230", "Nar001"}, {31, "C02_010_0240", "Nar001"}, {32, "C02_010_0250", "Cpl003A"},
    {33, "C02_010_0260", "Cpl003A"}, {34, "C02_010_0270", "Nar001"}, {35, "C02_010_0271", "Nar001"},
    {36, "C02_010_0280", "Npc004A"}, {37, "C02_010_0290", "Cpl002A"}, {38, "C02_010_0300", "Npc004A"},
    {39, "C02_010_0430", "Npc004A"}, {40, "C02_010_0440", "Npc004A"}, {41, "C02_010_0450", "Cpl006A"},
    {44, "C02_010_0470", "Cpl002A"}, {45, "C02_010_0480", "Cpl002A"}, {46, "C02_010_0490", "Cpl006A"},
    {48, "C02_010_0510", "Cpl006A"}, {49, "C02_010_0520", "Cpl006A"}, {50, "C02_010_0530", "Npc004A"},
    {51, "C02_010_0550", "Npc004A"}, {52, "C02_010_0560", "Npc004A"}, {53, "C02_010_0570", "Cpl006A"},
    {54, "C02_010_0580", "Cpl006A"}, {55, "C02_010_0590", "Cpl006A"}, {58, "C02_010_0620", "Npc004A"},
    {59, "C02_010_0630", "Cpl006A"}, {60, "C02_010_0640", "Npc004A"}, {61, "C02_010_0650", "Cpl006A"},
    {62, "C02_010_0660", "Cpl002A"}, {63, "C02_010_0670", "Cpl006A"}, {64, "C02_010_0680", "Cpl003A"},
    {65, "C02_010_0690", "Cpl006A"}, {66, "C02_010_0700", "Cpl006A"}, {67, "C02_010_0710", "Cpl006A"},
    {68, "C02_010_0720", "Cpl002A"}, {69, "C02_010_0730", "Npc004A"}, {70, "C02_010_0740", "Npc004A"},
    {71, "C02_010_0750", "Cpl006A"}, {74, "C02_010_0780", "Cpl006A"}, {75, "C02_010_0790", "Cpl002A"},
    {76, "C02_010_0800", "Npc004A"}, {77, "C02_010_0810", "Cpl006A"}, {78, "C02_010_0820", "Npc_ex26"},
    {79, "C02_010_0830", "Cpl005A"}, {80, "C02_010_0840", "Cpl005A"}, {81, "C02_010_0850", "Cpl018A"},
    {82, "C02_010_0860", "Cpl019A"}, {83, "C02_010_0870", "Cpl005A"}, {84, "C02_010_0880", "Cpl019A"},
    {85, "C02_010_0890", "Cpl019A"}, {86, "C02_010_0900", "Cpl005A"}, {87, "C02_010_0910", "Cpl005A"},
    {88, "C02_010_0920", "Cpl019A"}, {89, "C02_010_0930", "Cpl019A"}, {90, "C02_010_0940", "Cpl017A"},
    {91, "C02_010_0950", "Npc004A"}, {92, "C02_010_0960", "Npc004A"}, {93, "C02_010_0970", "Npc004A"},
    {94, "C02_010_0980", "Cpl002A"}, {95, "C02_010_0990", "Cpl002A"}, {96, "C02_010_1000", "Cpl006A"},
    {97, "C02_010_1010", "Npc004A"}, {98, "C02_010_1020", "Cpl006A"}, {99, "C02_010_1030", "Npc_ex40"},
    {100, "C02_010_1040", "Npc_ex40"}, {101, "C02_010_1050", "Cpl006A"}, {102, "C02_010_1060", "Npc004A"},
    {103, "C02_010_1070", "Npc_ex41"}, {104, "C02_010_1080", "Npc_ex41"}, {105, "C02_010_1090", "Npc_ex40"},
    {106, "C02_010_1100", "Npc_ex40"}, {107, "C02_010_1110", "Npc_ex41"}, {108, "C02_010_1120", "Cpl006A"},
    {109, "C02_010_1130", "Cpl002A"}, {110, "C02_010_1140", "Cpl006A"}, {111, "C02_010_1150", "Npc_ex40"},
    {112, "C02_010_1160", "Npc_ex41"}, {113, "C02_010_1170", "Cpl006A"}, {114, "C02_010_1180", "Cpl006A"},
    {115, "C02_010_1190", "Cpl002A"}, {116, "C02_010_1200", "Npc_ex40"}, {117, "C02_010_1210", "Npc_ex40"},
    {118, "C02_010_1220", "Cpl006A"}, {119, "C02_010_1230", "Cpl006A"}, {120, "C02_010_1240", "Cpl002A"},
    {121, "C02_010_1250", "Cpl006A"}, {122, "C02_010_1260", "Npc004A"}, {123, "C02_010_1270", "Cpl019A"},
    {124, "C02_010_1280", "Cpl019A"}, {125, "C02_010_1290", "Cpl005A"}, {126, "C02_010_1300", "Cpl019A"},
    {127, "C02_010_1310", "Cpl005A"}, {128, "C02_010_1320", "Cpl005A"}, {129, "C02_010_1330", "Cpl005A"},
    {130, "C02_010_1331", "Cpl005A"}, {131, "C02_010_1340", "Cpl017A"}, {133, "C02_010_1360", "Cpl003A"},
    {134, "C02_010_1370", "Cpl017A"}, {135, "C02_010_1380", "Cpl017A"}, {136, "C02_010_1390", "Cpl003A"},
    {139, "C02_010_1411", "Cpl003A"}, {140, "C02_010_1412", "Cpl003A"}, {141, "C02_010_1420", "Cpl003A"},
    {142, "C02_010_1430", "Cpl017A"}, {143, "C02_010_1440", "Cpl017A"}, {144, "C02_010_1450", "Cpl017A"},
    {145, "C02_010_1460", "Cpl003A"}, {146, "C02_010_1470", "Cpl003A"}, {147, "C02_010_1480", "Cpl017A"},
    {148, "C02_010_1490", "Cpl003A"}, {149, "C02_010_1500", "Cpl003A"}, {150, "C02_010_1510", "Cpl017A"},
    {151, "C02_010_1520", "Cpl017A"}, {152, "C02_010_1521", "Cpl017A"}, {153, "C02_010_1522", "Cpl019A"},
    {154, "C02_010_1530", "Cpl017A"}, {155, "C02_010_1540", "Cpl003A"}, {156, "C02_010_1550", "Cpl017A"},
    {157, "C02_010_1560", "Cpl003A"}, {158, "C02_010_1570", "Cpl003A"}, {159, "C02_010_1580", "Cpl003A"},
    {160, "C02_010_1590", "Cpl003A"}, {161, "C02_010_1600", "Cpl017A"}, {162, "C02_010_1610", "Cpl017A"},
    {163, "C02_010_1620", "Cpl017A"}, {164, "C02_010_1630", "Cpl017A"}, {165, "C02_010_1640", "Cpl003A"},
    {166, "C02_010_1650", "Cpl003A"}, {167, "C02_010_1651", "Cpl017A"}, {168, "C02_010_1690", "Cpl019A"},
    {169, "C02_010_1700", "Cpl019A"}, {170, "C02_010_1710", "Cpl018A"}, {171, "C02_010_1720", "Cpl018A"},
    {172, "C02_010_1730", "Cpl018A"}, {173, "C02_010_1740", "Cpl018A"}, {174, "C02_010_1750", "Cpl019A"},
    {175, "C02_010_1760", "Cpl018A"}, {176, "C02_010_1770", "Cpl018A"}, {177, "C02_010_1780", "Cpl018A"},
    {178, "C02_010_1790", "Cpl005A"}, {179, "C02_010_1800", "Cpl005A"}, {180, "C02_010_1810", "Npc_ex26"},
    {181, "C02_010_1820", "Cpl005A"}, {182, "C02_010_1830", "Cpl005A"}, {183, "C02_010_1840", "Cpl005A"},
    {184, "C02_010_1850", "Npc004A"}, {185, "C02_010_1860", "Cpl006A"}, {186, "C02_010_1870", "Cpl006A"},
    {187, "C02_010_1880", "Cpl002A"}, {188, "C02_010_1890", "Cpl006A"}, {189, "C02_010_1900", "Cpl002A"},
    {190, "C02_010_1910", "Npc004A"}, {191, "C02_010_1911", "Npc004A"}, {192, "C02_010_1920", "Cpl006A"},
    {193, "C02_010_1930", "Cpl006A"}, {194, "C02_010_1940", "Cpl002A"}, {195, "C02_010_1950", "Cpl002A"},
    {196, "C02_010_1960", "Cpl006A"}, {197, "C02_010_1970", "Cpl006A"}, {198, "C02_010_1980", "Npc004A"},
    {199, "C02_010_1990", "Npc004A"}, {200, "C02_010_2000", "Cpl002A"}, {201, "C02_010_2010", "Cpl002A"},
    {202, "C02_010_2020", "Cpl006A"}, {203, "C02_010_2030", "Cpl006A"}, {204, "C02_010_2040", "Cpl006A"},
    {205, "C02_010_2050", "Cpl006A"}, {206, "C02_010_2060", "Cpl006A"}, {207, "C02_010_2070", "Cpl006A"},
    {208, "C02_010_2080", "Npc004A"}, {209, "C02_010_2090", "Cpl006A"}, {210, "C02_010_2100", "Npc004A"},
    {211, "C02_010_2110", "Cpl002A"}, {212, "C02_010_2120", "Cpl006A"}, {213, "C02_010_2130", "Cpl006A"},
    {214, "C02_010_2140", "Cpl006A"}, {215, "C02_010_2150", "Npc004A"}, {216, "C02_010_2160", "Cpl006A"},
    {217, "C02_010_2170", "Cpl006A"}, {218, "C02_010_2180", "Cpl002A"}, {219, "C02_010_2190", "Cpl006A"},
    {220, "C02_010_2200", "Npc004A"}, {221, "C02_010_2210", "Cpl006A"}, {222, "C02_010_2220", "Cpl006A"},
    {223, "C02_020_0000", "Nar001"}, {224, "C02_020_0010", "Nar001"}, {225, "C02_020_0020", "Nar001"},
    {226, "C02_020_0030", "Nar001"}, {227, "C02_020_0040", "Cpl001A"}, {228, "C02_020_0041", "Cpl001A"},
    {229, "C02_020_0070", "Npc004A"}, {230, "C02_020_0080", "Cpl006A"}, {231, "C02_020_0090", "Cpl002A"},
    {232, "C02_020_0100", "Cpl006A"}, {233, "C02_020_0110", "Cpl002A"}, {234, "C02_020_0120", "Npc004A"},
    {235, "C02_020_0130", "Npc004A"}, {236, "C02_020_0140", "Cpl006A"}, {237, "C02_020_0150", "Npc004A"},
    {238, "C02_020_0160", "Npc004A"}, {239, "C02_020_0170", "Cpl006A"}, {240, "C02_020_0180", "Cpl002A"},
    {241, "C02_020_0190", "Cpl006A"}, {242, "C02_020_0200", "Cpl006A"}, {243, "C02_020_0210", "Cpl002A"},
    {244, "C02_020_0211", "Cpl006A"}, {245, "C02_020_0212", "Cpl002A"}, {246, "C02_020_0213", "Cpl006A"},
    {247, "C02_020_0214", "Cpl002A"}, {248, "C02_020_0215", "Cpl002A"}, {249, "C02_020_0216", "Cpl006A"},
    {250, "C02_020_0220", "Cpl006A"}, {251, "C02_020_0230", "Cpl002A"}, {252, "C02_020_0240", "Cpl002A"},
    {253, "C02_020_0250", "Cpl006A"}, {254, "C02_020_0251", "Cpl006A"}, {255, "C02_020_0260", "Cpl005A"},
    {256, "C02_020_0270", "Cpl005A"}, {257, "C02_020_0280", "Npc071A"}, {258, "C02_020_0281", "Cpl018A"},
    {259, "C02_020_0282", "Npc071A"}, {260, "C02_020_0283", "Npc071A"}, {261, "C02_020_0290", "Cpl005A"},
    {262, "C02_020_0300", "Npc071A"}, {263, "C02_020_0310", "Cpl005A"}, {264, "C02_020_0320", "Cpl005A"},
    {265, "C02_020_0330", "Cpl019A"}, {266, "C02_020_0340", "Npc071A"}, {267, "C02_020_0350", "Cpl005A"},
    {268, "C02_020_0360", "Cpl005A"}, {269, "C02_020_0370", "Cpl006A"}, {270, "C02_020_0380", "Cpl002A"},
    {271, "C02_020_0390", "Npc071A"}, {272, "C02_020_0400", "Cpl005A"}, {273, "C02_020_0410", "Cpl005A"},
    {274, "C02_020_0411", "Npc071A"}, {275, "C02_020_0420", "Npc071A"}, {276, "C02_020_0430", "Npc071A"},
    {277, "C02_020_0440", "Cpl005A"}, {278, "C02_020_0450", "Npc071A"}, {279, "C02_020_0460", "Cpl005A"},
    {280, "C02_020_0461", "Cpl005A"}, {281, "C02_020_0470", "Npc071A"}, {282, "C02_020_0480", "Cpl005A"},
    {283, "C02_020_0490", "Cpl005A"}, {284, "C02_020_0500", "Cpl006A"}, {285, "C02_020_0510", "Cpl002A"},
    {304, "C02_020_0670", "Cpl006A"}, {305, "C02_020_0690", "Cpl006A"}, {306, "C02_020_0691", "Cpl002A"},
    {307, "C02_020_0692", "Cpl018A"}, {308, "C02_020_0693", "Cpl006A"}, {309, "C02_020_0694", "Cpl018A"},
    {310, "C02_020_0695", "Cpl006A"}, {335, "C02_020_0970", "Cpl003A"}, {336, "C02_020_0980", "Cpl003A"},
    {337, "C02_020_0990", "Cpl003A"}, {338, "C02_020_1000", "Cpl003A"}, {339, "C02_020_1010", "Cpl003A"},
    {340, "C02_020_1020", "Cpl003A"}, {341, "C02_020_1030", "Cpl003A"}, {342, "C02_020_1040", "Cpl018A"},
    {343, "C02_020_1050", "Cpl003A"}, {344, "C02_020_1060", "Cpl003A"}, {345, "C02_020_1070", "Cpl003A"},
    {346, "C02_020_1080", "Cpl018A"}, {347, "C02_020_1090", "Cpl018A"}, {348, "C02_020_1100", "Cpl018A"},
    {349, "C02_020_1110", "Cpl003A"}, {350, "C02_020_1120", "Cpl003A"}, {351, "C02_020_1130", "Cpl003A"},
    {352, "C02_020_1140", "Cpl003A"}, {353, "C02_020_1150", "Cpl003A"}, {354, "C02_020_1160", "Cpl018A"},
    {355, "C02_020_1170", "Cpl003A"}, {356, "C02_020_1180", "Cpl018A"}, {357, "C02_020_1190", "Cpl018A"},
    {358, "C02_020_1200", "Cpl003A"}, {359, "C02_020_1210", "Cpl003A"}, {360, "C02_020_1220", "Cpl003A"},
    {361, "C02_020_1230", "Cpl018A"}, {362, "C02_020_1240", "Cpl018A"}, {363, "C02_020_1250", "Cpl003A"},
    {364, "C02_020_1260", "Cpl003A"}, {365, "C02_020_1270", "Cpl003A"}, {366, "C02_020_1280", "Cpl003A"},
    {367, "C02_020_1290", "Cpl003A"}, {368, "C02_020_1300", "Cpl003A"}, {369, "C02_020_1310", "Cpl018A"},
    {370, "C02_020_1311", "Cpl003A"}, {371, "C02_020_1320", "Cpl018A"}, {372, "C02_020_1330", "Cpl003A"},
    {373, "C02_020_1340", "Cpl003A"}, {374, "C02_020_1341", "Cpl018A"}, {375, "C02_020_1342", "Cpl003A"},
    {376, "C02_020_1343", "Cpl003A"}, {377, "C02_020_1350", "Cpl003A"}, {378, "C02_020_1360", "Cpl003A"},
    {379, "C02_020_1370", "Cpl003A"}, {380, "C02_020_1380", "Cpl003A"}, {381, "C02_020_1381", "Cpl018A"},
    {382, "C02_020_1382", "Cpl018A"}, {383, "C02_020_1390", "Cpl018A"}, {384, "C02_020_1400", "Cpl018A"},
    {385, "C02_020_1410", "Cpl018A"}, {386, "C02_020_1420", "Cpl003A"}, {387, "C02_020_1430", "Cpl018A"},
    {388, "C02_020_1440", "Cpl018A"}, {389, "C02_020_1450", "Cpl018A"}, {390, "C02_020_1460", "Cpl018A"},
    {391, "C02_020_1470", "Cpl018A"}, {392, "C02_020_1480", "Cpl018A"}, {393, "C02_020_1490", "Cpl018A"},
    {394, "C02_020_1500", "Cpl003A"}, {395, "C02_020_1510", "Cpl018A"}, {396, "C02_020_1520", "Cpl003A"},
    {397, "C02_020_1530", "Cpl003A"}, {398, "C02_020_1540", "Cpl003A"}, {399, "C02_020_1550", "Cpl003A"},
    {400, "C02_020_1560", "Cpl018A"}, {401, "C02_020_1570", "Cpl018A"}, {402, "C02_020_1571", "Cpl003A"},
    {404, "C02_020_1580", "Cpl003A"}, {405, "C02_020_1590", "Cpl003A"}, {406, "C02_020_1600", "Cpl003A"},
    {407, "C02_020_1610", "Cpl003A"}, {408, "C02_020_1620", "Cpl003A"}, {409, "C02_020_1621", "Cpl006A"},
    {410, "C02_020_1630", "Npc004A"}, {411, "C02_020_1640", "Cpl006A"}, {412, "C02_020_1650", "Npc004A"},
    {413, "C02_020_1660", "Npc004A"}, {414, "C02_020_1670", "Npc016A"}, {415, "C02_020_1680", "Npc004A"},
    {416, "C02_020_1690", "Npc004A"}, {417, "C02_020_1700", "Npc004A"}, {418, "C02_020_1710", "Cpl006A"},
    {419, "C02_020_1720", "Npc004A"}, {420, "C02_020_1730", "Npc004A"}, {421, "C02_020_1740", "Cpl002A"},
    {422, "C02_020_1750", "Cpl002A"}, {423, "C02_020_1760", "Cpl006A"}, {424, "C02_020_1770", "Nar001"},
    {425, "C02_30_0000", "Npc014A"}, {427, "C02_30_0020", "Npc014A"}, {428, "C02_30_0030", "Npc014A"},
    {431, "C02_30_0060", "Npc014A"}, {432, "C02_30_0070", "Npc014A"}, {434, "C02_30_0090", "Npc014A"},
    {435, "C02_30_0100", "Cpl007A"}, {436, "C02_30_0110", "Cpl007A"}, {439, "C02_30_0140", "Cpl011A"},
    {440, "C02_30_0150", "Cpl007A"}, {441, "C02_30_0160", "Cpl007A"}, {442, "C02_30_0170", "Cpl010A"},
    {447, "C02_30_0210", "Npc014A"}, {448, "C02_30_0220", "Npc014A"}, {449, "C02_30_0230", "Cpl007A"},
    {450, "C02_30_0240", "Npc014A"}, {452, "C02_30_0260", "Npc014A"}, {453, "C02_30_0270", "Npc014A"},
    {454, "C02_30_0280", "Npc014A"}, {457, "C02_30_0310", "Npc014A"}, {458, "C02_30_0320", "Cpl003A"},
    {459, "C02_30_0330", "Cpl003A"}, {463, "C02_30_0370", "Cpl002A"}, {464, "C02_30_0380", "Cpl006A"},
    {465, "C02_30_0390", "Npc004A"}, {466, "C02_30_0400", "Cpl002A"}, {467, "C02_30_0410", "Cpl006A"},
    {468, "C02_30_0420", "Cpl006A"}, {469, "C02_30_0440", "Cpl006A"}, {470, "C02_30_0450", "Npc004A"},
    {471, "C02_30_0460", "Cpl002A"}, {472, "C02_30_0470", "Npc016A"}, {473, "C02_30_0480", "Npc016A"},
    {474, "C02_30_0490", "Npc016A"}, {475, "C02_30_0500", "Npc016A"}, {476, "C02_30_0510", "Cpl006A"},
    {477, "C02_30_0520", "Npc016A"}, {478, "C02_30_0530", "Npc016A"}, {479, "C02_30_0540", "Npc004A"},
    {480, "C02_30_0550", "Cpl006A"}, {481, "C02_30_0560", "Npc016A"}, {482, "C02_30_0570", "Npc016A"},
    {483, "C02_30_0580", "Cpl006A"}, {484, "C02_30_0590", "Cpl002A"}, {485, "C02_30_0600", "Npc016A"},
    {486, "C02_30_0610", "Cpl006A"}, {487, "C02_30_0620", "Cpl006A"}, {488, "C02_30_0630", "Npc016A"},
    {489, "C02_30_0640", "Cpl006A"}, {490, "C02_30_0660", "Cpl006A"}, {491, "C02_30_0670", "Npc016A"},
    {492, "C02_30_0680", "Cpl006A"}, {493, "C02_30_0690", "Cpl002A"}, {494, "C02_30_0700", "Cpl003A"},
    {495, "C02_30_0710", "Cpl003A"}, {496, "C02_30_0720", "Cpl003A"}, {497, "C02_30_0730", "Cpl003A"},
    {498, "C02_30_0740", "Cpl003A"}, {499, "C02_30_0750", "Cpl003A"}, {500, "C02_30_0760", "Cpl003A"},
    {501, "C02_30_0770", "Cpl003A"}, {502, "C02_30_0771", "Cpl003A"}, {503, "C02_30_0772", "Cpl003A"},
    {504, "C02_30_0780", "Cpl003A"}, {505, "C02_30_0781", "Cpl019A"}, {506, "C02_30_0790", "Cpl003A"},
    {507, "C02_30_0800", "Cpl003A"}, {508, "C02_30_0810", "Cpl019A"}, {509, "C02_30_0820", "Cpl019A"},
    {510, "C02_30_0830", "Cpl019A"}, {511, "C02_30_0840", "Cpl003A"}, {512, "C02_30_0850", "Cpl003A"},
    {513, "C02_30_0860", "Cpl019A"}, {514, "C02_30_0870", "Cpl003A"}, {515, "C02_30_0871", "Cpl003A"},
    {516, "C02_30_0872", "Cpl019A"}, {517, "C02_30_0880", "Cpl003A"}, {518, "C02_30_0881", "Cpl003A"},
    {519, "C02_30_0890", "Cpl019A"}, {520, "C02_30_0900", "Cpl019A"}, {521, "C02_30_0910", "Cpl003A"},
    {522, "C02_30_0920", "Cpl019A"}, {523, "C02_30_0930", "Cpl019A"}, {524, "C02_30_0940", "Cpl003A"},
    {525, "C02_30_0950", "Cpl003A"}, {526, "C02_30_0960", "Cpl019A"}, {527, "C02_30_0970", "Cpl003A"},
    {528, "C02_30_0980", "Cpl019A"}, {529, "C02_30_0990", "Cpl003A"}, {530, "C02_30_1000", "Cpl019A"},
    {531, "C02_30_1010", "Cpl019A"}, {532, "C02_30_1040", "Cpl003A"}, {533, "C02_30_1050", "Cpl019A"},
    {534, "C02_30_1060", "Cpl019A"}, {535, "C02_30_1110", "Cpl003A"}, {536, "C02_30_1120", "Cpl019A"},
    {537, "C02_30_1130", "Cpl019A"}, {538, "C02_30_1140", "Cpl019A"}, {539, "C02_30_1150", "Cpl003A"},
    {540, "C02_30_1160", "Cpl019A"}, {541, "C02_30_1170", "Cpl019A"}, {542, "C02_30_1180", "Cpl019A"},
    {543, "C02_30_1190", "Cpl019A"}, {544, "C02_30_1200", "Npc016A"}, {545, "C02_30_1210", "Cpl006A"},
    {546, "C02_30_1220", "Npc016A"}, {547, "C02_30_1221", "Npc016A"}, {548, "C02_30_1230", "Cpl020A"},
    {549, "C02_30_1240", "Cpl020A"}, {550, "C02_30_1250", "Cpl006A"}, {551, "C02_30_1260", "Npc017A"},
    {552, "C02_30_1270", "Npc017A"}, {553, "C02_30_1280", "Cpl006A"}, {554, "C02_30_1281", "Npc017A"},
    {555, "C02_30_1282", "Npc017A"}, {556, "C02_30_1290", "Cpl006A"}, {557, "C02_30_1300", "Cpl006A"},
    {558, "C02_30_1310", "Npc016A"}, {559, "C02_30_1320", "Npc016A"}, {560, "C02_30_1330", "Npc017A"},
    {561, "C02_30_1340", "Npc017A"}, {562, "C02_30_1350", "Cpl006A"}, {563, "C02_30_1360", "Cpl006A"},
    {564, "C02_30_1370", "Npc017A"}, {565, "C02_30_1380", "Npc017A"}, {566, "C02_30_1390", "Npc017A"},
    {567, "C02_30_1400", "Cpl006A"}, {568, "C02_30_1410", "Npc017A"}, {569, "C02_30_1420", "Cpl006A"},
    {570, "C02_30_1430", "Npc017A"}, {571, "C02_30_1440", "Npc017A"}, {572, "C02_30_1450", "Npc017A"},
    {573, "C02_30_1460", "Cpl006A"}, {574, "C02_30_1470", "Cpl006A"}, {575, "C02_30_1480", "Npc017A"},
    {576, "C02_30_1490", "Npc017A"}, {577, "C02_30_1500", "Npc017A"}, {578, "C02_30_1510", "Npc017A"},
    {579, "C02_30_1520", "Cpl006A"}, {580, "C02_30_1530", "Npc017A"}, {581, "C02_30_1540", "Npc017A"},
    {582, "C02_30_1550", "Npc017A"}, {583, "C02_30_1560", "Npc017A"}, {584, "C02_30_1570", "Cpl006A"},
    {585, "C02_30_1580", "Cpl006A"}, {586, "C02_30_1590", "Cpl006A"}, {587, "C02_30_1600", "Npc017A"},
    {588, "C02_30_1610", "Npc017A"}, {589, "C02_30_1620", "Npc017A"}, {590, "C02_30_1630", "Npc017A"},
    {591, "C02_30_1640", "Cpl006A"}, {592, "C02_30_1650", "Cpl006A"}, {593, "C02_30_1660", "Cpl006A"},
    {594, "C02_30_1670", "Cpl006A"}, {595, "C02_30_1680", "Cpl006A"}, {596, "C02_30_1690", "Cpl006A"},
    {597, "C02_30_1700", "Cpl006A"}, {598, "C02_30_1710", "Cpl006A"}, {599, "C02_30_1720", "Npc017A"},
    {600, "C02_30_1730", "Cpl006A"}, {601, "C02_30_1740", "Cpl006A"}, {602, "C02_30_1750", "Npc016A"},
    {603, "C02_30_1760", "Npc004A"}, {604, "C02_30_1770", "Npc004A"}, {605, "C02_30_1780", "Cpl002A"},
    {606, "C02_30_1790", "Npc004A"}, {607, "C02_30_1800", "Npc004A"}, {608, "C02_30_1810", "Cpl002A"},
    {609, "C02_30_1820", "Cpl002A"}, {610, "C02_30_1830", "Npc004A"}, {611, "C02_30_1840", "Cpl002A"},
    {612, "C02_30_1850", "Cpl002A"}, {613, "C02_30_1860", "Cpl002A"}, {614, "C02_30_1870", "Cpl002A"},
    {615, "C02_30_1880", "Cpl002A"}, {616, "C02_30_1890", "Cpl002A"}, {617, "C02_30_1900", "Cpl002A"},
    {618, "C02_30_1910", "Cpl002A"}, {619, "C02_30_1920", "Cpl002A"}, {620, "C02_30_1930", "Cpl002A"},
    {621, "C02_30_1940", "Cpl002A"}, {622, "C02_30_1950", "Cpl019A"}, {623, "C02_30_1960", "Cpl005A"},
    {624, "C02_30_1970", "Cpl019A"}, {625, "C02_30_1980", "Cpl005A"}, {626, "C02_30_1990", "Cpl003A"},
    {627, "C02_30_2000", "Cpl003A"}, {628, "C02_30_2010", "Cpl003A"}, {629, "C02_30_2011", "Cpl003A"},
    {630, "C02_30_2020", "Cpl003A"}, {631, "C02_30_2030", "Cpl003A"}, {632, "C02_30_2040", "Cpl005A"},
    {633, "C02_30_2050", "Cpl005A"}, {634, "C02_30_2060", "Cpl019A"}, {635, "C02_30_2061", "Cpl005A"},
    {636, "C02_30_2062", "Cpl005A"}, {637, "C02_30_2063", "Cpl019A"}, {638, "C02_30_2064", "Cpl005A"},
    {639, "C02_30_2065", "Cpl005A"}, {640, "C02_30_2066", "Cpl005A"}, {641, "C02_30_2070", "Cpl005A"},
    {642, "C02_30_2080", "Cpl003A"}, {643, "C02_30_2090", "Cpl003A"}, {644, "C02_30_2100", "Cpl003A"},
    {645, "C02_30_2110", "Cpl003A"}, {646, "C02_30_2120", "Cpl003A"}, {647, "C02_30_2130", "Cpl003A"},
    {648, "C02_30_2140", "Cpl006A"}, {649, "C02_30_2141", "Cpl006A"}, {650, "C02_30_2150", "Cpl006A"},
    {651, "C02_30_2160", "Cpl003A"}, {652, "C02_30_2170", "Cpl003A"}, {653, "C02_30_2180", "Cpl006A"},
    {654, "C02_30_2190", "Cpl003A"}, {655, "C02_30_2200", "Cpl003A"}, {656, "C02_30_2210", "Cpl019A"},
    {657, "C02_30_2220", "Cpl019A"}, {658, "C02_30_2230", "Cpl019A"}, {659, "C02_30_2240", "Cpl003A"},
    {660, "C02_30_2250", "Cpl003A"}, {661, "C02_30_2260", "Cpl003A"}, {662, "C02_30_2270", "Cpl003A"},
    {663, "C02_30_2280", "Cpl003A"}, {664, "C02_30_2281", "Cpl003A"}, {665, "C02_30_2290", "Cpl003A"},
    {666, "C02_30_2300", "Npc004A"}, {667, "C02_30_2310", "Cpl006A"}, {668, "C02_30_2320", "Npc004A"},
    {669, "C02_30_2330", "Cpl006A"}, {670, "C02_30_2340", "Cpl006A"}, {671, "C02_30_2350", "Cpl006A"},
    {672, "C02_30_2360", "Npc004A"}, {673, "C02_30_2370", "Npc004A"}, {674, "C02_30_2380", "Cpl006A"},
    {675, "C02_30_2390", "Cpl006A"}, {676, "C02_30_2400", "Cpl006A"}, {677, "C02_30_2410", "Cpl003A"},
    {678, "C02_30_2420", "Cpl006A"}, {679, "C02_30_2421", "Cpl006A"}, {680, "C02_30_2430", "Cpl003A"},
    {681, "C02_30_2440", "Cpl006A"}, {682, "C02_30_2450", "Cpl003A"}, {683, "C02_30_2460", "Cpl003A"},
    {684, "C02_30_2470", "Cpl006A"}, {685, "C02_30_2480", "Cpl003A"}, {686, "C02_30_2490", "Cpl019A"},
    {687, "C02_30_2500", "Cpl019A"}, {688, "C02_30_2510", "Cpl019A"}, {689, "C02_30_2520", "Cpl003A"},
    {690, "C02_30_2530", "Cpl019A"}, {691, "C02_30_2540", "Cpl019A"}, {692, "C02_30_2550", "Cpl003A"},
    {693, "C02_30_2560", "Cpl019A"}, {694, "C02_30_2561", "Cpl003A"}, {695, "C02_30_2570", "Cpl003A"},
    {696, "C02_30_2580", "Cpl019A"}, {697, "C02_30_2581", "Cpl019A"}, {698, "C02_30_2582", "Cpl019A"},
    {699, "C02_30_2590", "Cpl019A"}, {700, "C02_30_2600", "Cpl003A"}, {701, "C02_30_2610", "Cpl003A"},
    {702, "C02_30_2611", "Cpl003A"}, {703, "C02_30_2612", "Cpl003A"}, {704, "C02_30_2613", "Cpl006A"},
    {705, "C02_30_2620", "Cpl003A"}, {706, "C02_30_2630", "Cpl003A"}, {707, "C02_30_2640", "Cpl006A"},
    {708, "C02_30_2650", "Cpl006A"}, {709, "C02_30_2660", "Cpl003A"}, {710, "C02_30_2670", "Cpl003A"},
    {711, "C02_30_2680", "Cpl003A"}, {712, "C02_30_2690", "Cpl003A"}, {713, "C02_30_2700", "Cpl003A"},
    {714, "C02_30_2710", "Cpl006A"}, {715, "C02_30_2720", "Cpl006A"}, {716, "C02_30_2730", "Cpl006A"},
    {717, "C02_30_2740", "Cpl002A"}, {718, "C02_30_2750", "Cpl002A"}, {719, "C02_30_2760", "Cpl002A"},
    {720, "C02_30_2761", "Cpl002A"}, {721, "C02_30_2762", "Cpl002A"}, {722, "C02_30_2763", "Cpl002A"},
    {723, "C02_30_2764", "Cpl002A"}, {724, "C02_30_2770", "Cpl002A"}, {725, "C02_30_2780", "Cpl002A"},
    {726, "C02_30_2790", "Cpl003A"}, {727, "C02_30_2800", "Cpl003A"}, {728, "C02_30_2810", "Cpl003A"},
    {729, "C02_30_2820", "Cpl003A"}, {730, "C02_30_2830", "Cpl002A"}, {731, "C02_30_2840", "Cpl002A"},
    {732, "C02_30_2850", "Cpl003A"}, {733, "C02_30_2860", "Cpl002A"}, {734, "C02_30_2870", "Cpl003A"},
    {735, "C02_30_2880", "Cpl003A"}, {736, "C02_30_2890", "Cpl002A"}, {737, "C02_30_2900", "Cpl003A"},
    {738, "C02_30_2910", "Cpl002A"}, {739, "C02_30_2920", "Cpl003A"}, {740, "C02_30_2930", "Cpl002A"},
    {741, "C02_30_2940", "Cpl002A"}, {742, "C02_30_2950", "Cpl003A"}, {743, "C02_30_2960", "Cpl002A"},
    {744, "C02_30_2970", "Cpl003A"}, {745, "C02_30_2980", "Cpl003A"}, {746, "C02_30_2990", "Cpl002A"},
    {747, "C02_30_3000", "Cpl003A"}, {748, "C02_30_3010", "Cpl003A"}, {749, "C02_30_3020", "Cpl003A"},
    {750, "C02_30_3030", "Cpl003A"}, {751, "C02_30_3040", "Cpl002A"}, {752, "C02_30_3041", "Cpl002A"},
    {753, "C02_30_3042", "Cpl006A"}, {754, "C02_30_3050", "Cpl002A"}, {755, "C02_30_3060", "Cpl006A"},
    {756, "C02_30_3070", "Npc004A"}, {757, "C02_30_3080", "Cpl006A"}, {758, "C02_30_3091", "Cpl002A"},
    {759, "C02_30_3092", "Cpl006A"}, {760, "C02_30_3093", "Cpl002A"}, {761, "C02_30_3094", "Cpl006A"},
    {762, "C02_30_3095", "Npc004A"}, {763, "C02_30_3100", "Cpl003A"}, {764, "C02_30_3110", "Cpl003A"},
    {765, "C02_30_3111", "Cpl003A"}, {766, "C02_30_3112", "Cpl003A"}, {767, "C02_30_3113", "Cpl003A"},
    {768, "C02_30_3120", "Cpl003A"}, {769, "C02_30_3130", "Cpl003A"}, {770, "C02_30_3140", "Cpl003A"},
    {771, "C02_30_3150", "Cpl003A"}, {772, "C02_30_3160", "Cpl003A"}, {773, "C02_30_3170", "Cpl003A"},
    {774, "C02_40_0000", "Nar001"}, {775, "C02_40_0010", "Nar001"}, {776, "C02_40_0020", "Nar001"},
    {777, "C02_40_0030", "Cpl006A"}, {778, "C02_40_0040", "Cpl002A"}, {781, "C02_40_0070", "Cpl002A"},
    {782, "C02_40_0080", "Cpl006A"}, {783, "C02_40_0090", "Cpl006A"}, {784, "C02_40_0100", "Cpl006A"},
    {785, "C02_40_0110", "Cpl002A"}, {786, "C02_40_0120", "Cpl006A"}, {787, "C02_40_0130", "Cpl002A"},
    {788, "C02_40_0140", "Cpl006A"}, {789, "C02_40_0150", "Cpl006A"}, {790, "C02_40_0160", "Cpl006A"},
    {791, "C02_40_0170", "Cpl002A"}, {792, "C02_40_0180", "Cpl002A"}, {793, "C02_40_0190", "Cpl006A"},
    {794, "C02_40_0200", "Cpl002A"}, {795, "C02_40_0210", "Cpl006A"}, {796, "C02_40_0220", "Cpl003A"},
    {797, "C02_40_0230", "Cpl003A"}, {798, "C02_40_0240", "Cpl006A"}, {799, "C02_40_0250", "Cpl003A"},
    {800, "C02_40_0260", "Cpl003A"}, {801, "C02_40_0270", "Cpl006A"}, {802, "C02_40_0280", "Cpl020A"},
    {803, "C02_40_0290", "Cpl003A"}, {804, "C02_40_0300", "Cpl003A"}, {805, "C02_40_0310", "Cpl003A"},
    {806, "C02_40_0320", "Cpl003A"}, {807, "C02_40_0330", "Cpl003A"}, {808, "C02_40_0331", "Npc017A"},
    {809, "C02_40_0332", "Npc017A"}, {810, "C02_40_0333", "Npc017A"}, {811, "C02_40_0334", "Npc016A"},
    {813, "C02_40_0340", "Npc016A"}, {814, "C02_40_0350", "Cpl006A"}, {815, "C02_40_0360", "Cpl002A"},
    {816, "C02_40_0361", "Cpl003A"}, {817, "C02_40_0362", "Cpl003A"}, {818, "C02_40_0381", "Cpl003A"},
    {819, "C02_40_0382", "Cpl003A"}, {820, "C02_40_0383", "Cpl003A"}, {821, "C02_40_0390", "Cpl003A"},
    {822, "C02_40_0391", "Cpl003A"}, {823, "C02_40_0400", "Cpl003A"}, {824, "C02_40_0401", "Cpl002A"},
    {825, "C02_40_0402", "Cpl006A"}, {826, "C02_40_0410", "Cpl003A"}, {827, "C02_40_0420", "Cpl006A"},
    {828, "C02_40_0430", "Cpl003A"}, {829, "C02_40_0440", "Cpl003A"}, {830, "C02_40_0441", "Cpl003A"},
    {831, "C02_40_0450", "Cpl003A"}, {832, "C02_40_0460", "Cpl020A"}, {833, "C02_40_0470", "Cpl002A"},
    {834, "C02_40_0480", "Cpl006A"}, {835, "C02_40_0490", "Cpl020A"}, {836, "C02_40_0491", "Cpl002A"},
    {837, "C02_40_0500", "Cpl003A"}, {838, "C02_40_0510", "Cpl006A"}, {839, "C02_40_0511", "Cpl006A"},
    {840, "C02_40_0512", "Cpl003A"}, {841, "C02_40_0700", "Cpl005A"}, {842, "C02_40_0710", "Cpl005A"},
    {843, "C02_40_0720", "Cpl025A"}, {844, "C02_40_0730", "Cpl005A"}, {845, "C02_40_0740", "Cpl005A"},
    {846, "C02_40_0750", "Cpl025A"}, {847, "C02_40_0760", "Cpl025A"}, {848, "C02_40_0770", "Cpl023A"},
    {849, "C02_40_0780", "Cpl005A"}, {850, "C02_40_0790", "Cpl025A"}, {851, "C02_40_0800", "Cpl025A"},
    {852, "C02_40_0871", "Cpl006A"}, {853, "C02_40_0873", "Npc004A"}, {854, "C02_40_0874", "Npc004A"},
    {855, "C02_40_0880", "Cpl003A"}, {856, "C02_40_0890", "Cpl002A"}, {857, "C02_40_0920", "Cpl003A"},
    {858, "C02_40_0930", "Cpl003A"}, {859, "C02_40_0931", "Cpl003A"}, {860, "C02_40_0932", "Cpl003A"},
    {861, "C02_40_0933", "Cpl006A"}, {862, "C02_40_0934", "Cpl003A"}, {863, "C02_40_0935", "Cpl006A"},
    {864, "C02_40_0936", "Cpl002A"}, {865, "C02_40_0937", "Cpl003A"}, {866, "C02_40_0940", "Cpl003A"},
    {867, "C02_40_0950", "Cpl003A"}, {870, "C02_40_0980", "Cpl025A"}, {871, "C02_40_0990", "Cpl006A"},
    {872, "C02_40_1000", "Cpl003A"}, {873, "C02_40_1010", "Cpl025A"}, {874, "C02_40_1020", "Cpl025A"},
    {875, "C02_40_1030", "Cpl025A"}, {876, "C02_40_1040", "Cpl003A"}, {877, "C02_40_1050", "Cpl025A"},
    {878, "C02_40_1060", "Cpl025A"}, {879, "C02_40_1070", "Cpl024A"}, {880, "C02_40_1080", "Cpl024A"},
    {881, "C02_40_1090", "Cpl003A"}, {882, "C02_40_1100", "Cpl006A"}, {883, "C02_40_1110", "Cpl003A"},
    {884, "C02_40_1120", "Cpl003A"}, {885, "C02_40_1130", "Cpl025A"}, {886, "C02_40_1140", "Cpl025A"},
    {887, "C02_40_1150", "Cpl021A"}, {888, "C02_40_1160", "Cpl024A"}, {889, "C02_40_1170", "Cpl025A"},
    {890, "C02_40_1180", "Cpl025A"}, {891, "C02_40_1200", "Cpl021A"}, {892, "C02_40_1210", "Cpl022A"},
    {893, "C02_40_1220", "Cpl023A"}, {894, "C02_40_1230", "Cpl024A"}, {895, "C02_40_1240", "Cpl025A"},
    {896, "C02_40_1250", "Cpl025A"}, {897, "C02_40_1260", "Cpl025A"}, {898, "C02_40_1270", "Cpl002A"},
    {899, "C02_40_1330", "Cpl021A"}, {900, "C02_40_1340", "Cpl024A"}, {901, "C02_40_1350", "Cpl006A"},
    {902, "C02_40_1360", "Cpl006A"}, {903, "C02_40_1360A", "Cpl024A"}, {904, "C02_40_1360B", "Cpl006A"},
    {905, "C02_40_1360C", "Cpl002A"}, {906, "C02_40_1360D", "Cpl024A"}, {907, "C02_40_1360E", "Cpl024A"},
    {908, "C02_40_1360F", "Cpl006A"}, {909, "C02_40_1360G", "Cpl002A"}, {910, "C02_40_1360H", "Cpl024A"},
    {911, "C02_40_1360I", "Cpl024A"}, {912, "C02_40_1361", "Cpl024A"}, {913, "C02_40_1362", "Cpl024A"},
    {914, "C02_40_1370", "Cpl023A"}, {915, "C02_40_1380", "Cpl022A"}, {916, "C02_40_1390", "Cpl021A"},
    {917, "C02_40_1391", "Cpl002A"}, {918, "C02_40_1392", "Cpl006A"}, {919, "C02_40_1393", "Cpl003A"},
    {920, "C02_40_1400", "Cpl003A"}, {921, "C02_40_1410", "Cpl021A"}, {922, "C02_40_1420", "Cpl021A"},
    {923, "C02_40_1430", "Cpl003A"}, {924, "C02_40_1431", "Cpl021A"}, {925, "C02_40_1432", "Cpl003A"},
    {926, "C02_40_1433", "Cpl021A"}, {927, "C02_40_1434", "Cpl021A"}, {928, "C02_40_1440", "Cpl021A"},
    {929, "C02_40_1450", "Cpl021A"}, {930, "C02_40_1460", "Cpl003A"}, {931, "C02_40_1470", "Cpl003A"},
    {932, "C02_40_1471", "Cpl021A"}, {933, "C02_40_1472", "Cpl021A"}, {934, "C02_40_1473", "Cpl003A"},
    {935, "C02_40_1560", "Cpl005A"}, {936, "C02_40_1570", "Cpl005A"}, {937, "C02_40_1580", "Cpl025A"},
    {938, "C02_40_1590", "Cpl005A"}, {939, "C02_40_1600", "Cpl005A"}, {940, "C02_40_1610", "Cpl005A"},
    {941, "C02_40_1620", "Cpl005A"}, {942, "C02_40_1630", "Cpl025A"}, {943, "C02_40_1640", "Cpl005A"},
    {944, "C02_40_1650", "Cpl005A"}, {945, "C02_40_1660", "Cpl005A"}, {946, "C02_40_1670", "Cpl005A"},
    {947, "C02_40_1680", "Cpl005A"}, {948, "C02_40_1690", "Cpl005A"}, {949, "C02_40_1700", "Cpl025A"},
    {950, "C02_40_1710", "Cpl005A"}, {951, "C02_40_1720", "Cpl005A"}, {952, "C02_40_1730", "Cpl025A"},
    {953, "C02_40_1740", "Cpl021A"}, {954, "C02_40_1750", "Cpl021A"}, {955, "C02_40_1760", "Cpl021A"},
    {956, "C02_40_1770", "Cpl021A"}, {957, "C02_40_1780", "Cpl006A"}, {958, "C02_40_1790", "Cpl006A"},
    {959, "C02_050_0000", "Npc_ex35"}, {960, "C02_050_0010", "Cpl001A"}, {961, "C02_050_0020", "Cpl001A"},
    {962, "C02_050_0030", "Cpl001A"}, {963, "C02_050_0040", "Cpl001A"}, {964, "C02_050_0050", "Cpl001A"},
    {965, "C02_050_0060", "Cpl001A"}, {966, "C02_050_0070", "Cpl001A"}, {967, "C02_050_0080", "Cpl001A"},
    {968, "C02_050_0081", "Cpl001A"}, {969, "C02_050_0082", "Cpl001A"}, {970, "C02_050_0083", "Cpl001A"},
    {971, "C02_050_0084", "Cpl001A"}, {972, "C02_050_0085", "Cpl001A"}, {974, "C02_050_0221", "Cpl021A"},
    {975, "C02_050_0230", "Cpl021A"}, {976, "C02_050_0240", "Cpl021A"}, {977, "C02_050_0250", "Cpl001A"},
    {978, "C02_050_0251", "Cpl021A"}, {979, "C02_050_0350", "Cpl002A"}, {980, "C02_050_0360", "Cpl003A"},
    {981, "C02_050_0370", "Cpl003A"}, {982, "C02_050_0380", "Cpl003A"}, {983, "C02_050_0390", "Cpl003A"},
    {984, "C02_050_0400", "Cpl003A"}, {985, "C02_050_0401", "Cpl003A"}, {986, "C02_050_0410", "Cpl003A"},
    {987, "C02_050_0420", "Cpl001A"}, {988, "C02_050_0430", "Cpl001A"}, {989, "C02_050_0440", "Cpl001A"},
    {990, "C02_050_0450", "Cpl023A"}, {991, "C02_050_0460", "Cpl022A"}, {992, "C02_050_0470", "Cpl022A"},
    {993, "C02_050_0480", "Cpl023A"}, {994, "C02_050_0490", "Cpl023A"}, {995, "C02_050_0500", "Cpl022A"},
    {996, "C02_050_0510", "Cpl023A"}, {997, "C02_050_0520", "Cpl022A"}, {998, "C02_050_0530", "Cpl001A"},
    {999, "C02_050_0540", "Cpl023A"}, {1000, "C02_050_0550", "Cpl001A"}, {1001, "C02_050_0551", "Cpl023A"},
    {1002, "C02_050_0552", "Cpl023A"}, {1003, "C02_050_0553", "Cpl022A"}, {1004, "C02_050_0554", "Cpl001A"},
    {1007, "C02_050_0571", "Cpl003A"}, {1008, "C02_050_0572", "Cpl003A"}, {1009, "C02_050_0573", "Cpl003A"},
    {1010, "C02_050_0574", "Cpl003A"}, {1011, "C02_050_0575", "Cpl022A"}, {1012, "C02_050_0576", "Cpl023A"},
    {1013, "C02_050_0580", "Cpl001A"}, {1014, "C02_050_0590", "Cpl023A"}, {1015, "C02_050_0600", "Cpl003A"},
    {1016, "C02_050_0610", "Cpl003A"}, {1017, "C02_050_0620", "Cpl001A"}, {1018, "C02_050_0630", "Cpl003A"},
    {1019, "C02_050_0631", "Cpl001A"}, {1020, "C02_050_0632", "Cpl001A"}, {1021, "C02_050_0633", "Cpl003A"},
    {1022, "C02_050_0634", "Cpl006A"}, {1023, "C02_050_0635", "Cpl006A"}, {1024, "C02_050_0636", "Cpl003A"},
    {1025, "C02_050_0640", "Cpl003A"}, {1026, "C02_050_0650", "Cpl006A"}, {1027, "C02_050_0660", "Cpl003A"},
    {1028, "C02_050_0670", "Cpl006A"}, {1029, "C02_050_0680", "Cpl006A"}, {1030, "C02_050_0681", "Cpl003A"},
    {1031, "C02_050_0682", "Cpl003A"}, {1032, "C02_050_0683", "Cpl003A"}, {1033, "C02_050_0690", "Cpl001A"},
    {1034, "C02_050_0700", "Cpl001A"}, {1035, "C02_050_0701", "Cpl002A"}, {1036, "C02_050_0702", "Cpl003A"},
    {1037, "C02_050_0710", "Cpl003A"}, {1038, "C02_050_0720", "Cpl003A"}, {1039, "C02_050_0730", "Cpl003A"},
    {1040, "C02_050_0740", "Cpl001A"}, {1041, "C02_050_0750", "Cpl002A"}, {1042, "C02_050_0760", "Cpl006A"},
    {1043, "C02_050_0770", "Cpl006A"}, {1044, "C02_050_0780", "Cpl002A"}, {1045, "C02_050_0790", "Cpl002A"},
    {1046, "C02_050_0800", "Cpl003A"}, {1047, "C02_050_0830", "Cpl001A"}, {1048, "C02_050_0840", "Cpl006A"},
    {1049, "C02_050_0841", "Cpl002A"}, {1050, "C02_050_0842", "Cpl006A"}, {1051, "C02_050_0850", "Cpl001A"},
    {1052, "C02_050_0860", "Cpl006A"}, {1053, "C02_050_0870", "Cpl001A"}, {1054, "C02_050_0880", "Cpl003A"},
    {1055, "C02_050_0890", "Cpl001A"}, {1056, "C02_050_0900", "Cpl003A"}, {1057, "C02_050_0901", "Cpl003A"},
    {1058, "C02_050_0902", "Cpl001A"}, {1059, "C02_050_0903", "Cpl003A"}, {1060, "C02_050_0920", "Cpl001A"},
    {1061, "C02_050_0930", "Cpl023A"}, {1062, "C02_050_0940", "Cpl025A"}, {1063, "C02_050_0950", "Cpl023A"},
    {1064, "C02_050_0960", "Cpl025A"}, {1065, "C02_050_0970", "Cpl025A"}, {1066, "C02_050_0980", "Cpl025A"},
    {1067, "C02_050_0990", "Cpl023A"}, {1068, "C02_050_1000", "Cpl025A"}, {1069, "C02_050_1010", "Cpl001A"},
    {1071, "C02_050_1021", "Cpl003A"}, {1072, "C02_050_1022", "Cpl003A"}, {1073, "C02_050_1030", "Cpl025A"},
    {1074, "C02_050_1040", "Cpl003A"}, {1075, "C02_050_1050", "Cpl001A"}, {1076, "C02_050_1060", "Cpl025A"},
    {1077, "C02_050_1061", "Cpl025A"}, {1078, "C02_050_1070", "Cpl001A"}, {1079, "C02_050_1071", "Cpl001A"},
    {1081, "C02_050_1073", "Cpl001A"}, {1082, "C02_050_1074", "Cpl025A"}, {1083, "C02_050_1075", "Cpl025A"},
    {1084, "C02_050_1076", "Cpl025A"}, {1085, "C02_050_1077", "Cpl023A"}, {1086, "C02_050_1078", "Cpl025A"},
    {1087, "C02_050_1080", "Cpl001A"}, {1088, "C02_050_1090", "Cpl025A"}, {1089, "C02_050_1100", "Cpl025A"},
    {1090, "C02_050_1110", "Cpl025A"}, {1091, "C02_050_1120", "Cpl001A"}, {1092, "C02_050_1130", "Cpl023A"},
    {1093, "C02_050_1140", "Cpl025A"}, {1094, "C02_050_1150", "Cpl023A"}, {1095, "C02_050_1160", "Cpl001A"},
    {1096, "C02_050_1170", "Cpl001A"}, {1097, "C02_050_1180", "Cpl025A"}, {1098, "C02_050_1190", "Cpl001A"},
    {1099, "C02_050_1200", "Cpl025A"}, {1100, "C02_050_1210", "Cpl025A"}, {1101, "C02_050_1220", "Cpl025A"},
    {1102, "C02_050_1230", "Cpl025A"}, {1103, "C02_050_1240", "Cpl001A"}, {1104, "C02_050_1250", "Cpl025A"},
    {1105, "C02_050_1260", "Cpl025A"}, {1106, "C02_050_1270", "Cpl001A"}, {1107, "C02_050_1280", "Cpl025A"},
    {1108, "C02_050_1290", "Cpl025A"}, {1109, "C02_050_1300", "Cpl001A"}, {1110, "C02_050_1310", "Npc_ex34"},
    {1111, "C02_050_1320", "Npc_ex33"}, {1112, "C02_050_1330", "Npc_ex33"}, {1113, "C02_050_1340", "Npc_ex34"},
    {1114, "C02_050_1350", "Cpl023A"}, {1115, "C02_050_1360", "Cpl025A"}, {1116, "C02_050_1370", "Cpl025A"},
    {1117, "C02_050_1380", "Cpl025A"}, {1118, "C02_050_1400", "Cpl001A"}, {1119, "C02_050_1410", "Cpl001A"},
    {1120, "C02_050_1420", "Cpl001A"}, {1121, "C02_050_1430", "Cpl001A"}, {1122, "C02_050_1431", "Cpl001A"},
    {1123, "C02_050_1450", "Cpl020A"}, {1124, "C02_050_1460", "Npc017A"}, {1125, "C02_050_1470", "Npc016A"},
    {1126, "C02_050_1480", "Cpl005A"}, {1127, "C02_050_1490", "Cpl020A"}, {1128, "C02_050_1500", "Cpl005A"},
    {1129, "C02_050_1510", "Cpl005A"}, {1130, "C02_050_1520", "Cpl005A"}, {1131, "C02_050_1530", "Cpl020A"},
    {1132, "C02_050_1540", "Cpl005A"}, {1133, "C02_050_1550", "Cpl005A"}, {1134, "C02_050_1560", "Cpl020A"},
    {1135, "C02_050_1570", "Cpl020A"}, {1136, "C02_050_1580", "Cpl020A"}, {1137, "C02_050_1590", "Cpl005A"},
    {1138, "C02_050_1600", "Npc017A"}, {1139, "C02_050_1610", "Cpl020A"}, {1140, "C02_050_1620", "Cpl005A"},
    {1141, "C02_050_1630", "Cpl020A"}, {1142, "C02_050_1640", "Cpl020A"}, {1143, "C02_050_1650", "Cpl005A"},
    {1144, "C02_050_1660", "Cpl020A"}, {1145, "C02_050_1670", "Cpl005A"}, {1146, "C02_050_1680", "Cpl005A"},
    {1147, "C02_050_1690", "Cpl005A"}, {1148, "C02_050_1700", "Cpl005A"}, {1149, "C02_050_1710", "Cpl020A"},
    {1150, "C02_060_0000", "Cpl003A"}, {1151, "C02_060_0010", "Cpl003A"}, {1152, "C02_060_0011", "Cpl003A"},
    {1153, "C02_060_0012", "Cpl003A"}, {1154, "C02_060_0020", "Cpl003A"}, {1155, "C02_060_0030", "Cpl002A"},
    {1156, "C02_060_0040", "Cpl006A"}, {1157, "C02_060_0050", "Cpl002A"}, {1158, "C02_060_0060", "Cpl006A"},
    {1159, "C02_060_0061", "Cpl002A"}, {1160, "C02_060_0062", "Cpl006A"}, {1161, "C02_060_0063", "Cpl002A"},
    {1162, "C02_060_0064", "Cpl006A"}, {1163, "C02_060_0065", "Cpl002A"}, {1164, "C02_060_0070", "Cpl002A"},
    {1165, "C02_060_0080", "Cpl006A"}, {1166, "C02_060_0090", "Cpl002A"}, {1167, "C02_060_0100", "Cpl006A"},
    {1168, "C02_060_0110", "Cpl006A"}, {1169, "C02_060_0120", "Cpl002A"}, {1170, "C02_060_0130", "Cpl003A"},
    {1171, "C02_060_0140", "Cpl003A"}, {1172, "C02_060_0150", "Cpl003A"}, {1173, "C02_060_0160", "Cpl006A"},
    {1174, "C02_060_0170", "Cpl002A"}, {1175, "C02_060_0180", "Cpl006A"}, {1176, "C02_060_0190", "Cpl006A"},
    {1177, "C02_060_0200", "Cpl002A"}, {1178, "C02_060_0210", "Cpl003A"}, {1179, "C02_060_0220", "Cpl002A"},
    {1180, "C02_060_0230", "Cpl006A"}, {1181, "C02_060_0240", "Cpl006A"}, {1182, "C02_060_0250", "Cpl002A"},
    {1183, "C02_060_0260", "Cpl006A"}, {1184, "C02_060_0270", "Cpl023A"}, {1185, "C02_060_0280", "Cpl025A"},
    {1186, "C02_060_0290", "Cpl006A"}, {1187, "C02_060_0300", "Cpl025A"}, {1188, "C02_060_0310", "Cpl006A"},
    {1189, "C02_060_0320", "Cpl006A"}, {1190, "C02_060_0330", "Cpl006A"}, {1192, "C02_060_0350", "Cpl002A"},
    {1193, "C02_060_0360", "Cpl006A"}, {1194, "C02_060_0370", "Cpl002A"}, {1195, "C02_060_0380", "Cpl025A"},
    {1196, "C02_060_0390", "Cpl002A"}, {1197, "C02_060_0400", "Cpl006A"}, {1198, "C02_060_0410", "Cpl001A"},
    {1199, "C02_060_0411", "Cpl025A"}, {1200, "C02_060_0412", "Cpl006A"}, {1201, "C02_060_0413", "Cpl006A"},
    {1202, "C02_060_0420", "Cpl001A"}, {1203, "C02_060_0421", "Cpl006A"}, {1204, "C02_060_0430", "Cpl025A"},
    {1205, "C02_060_0440", "Cpl025A"}, {1206, "C02_060_0450", "Cpl006A"}, {1207, "C02_060_0460", "Cpl002A"},
    {1208, "C02_060_0470", "Cpl003A"}, {1209, "C02_060_0480", "Cpl001A"}, {1210, "C02_060_0481", "Cpl001A"},
    {1211, "C02_060_0490", "Cpl002A"}, {1212, "C02_060_0500", "Cpl025A"}, {1213, "C02_060_0510", "Cpl001A"},
    {1214, "C02_060_0520", "Cpl001A"}, {1215, "C02_060_0530", "Cpl025A"}, {1216, "C02_060_0540", "Cpl023A"},
    {1217, "C02_060_0550", "Cpl003A"}, {1218, "C02_060_0560", "Cpl023A"}, {1219, "C02_060_0570", "Cpl025A"},
    {1220, "C02_060_0580", "Cpl025A"}, {1221, "C02_060_0590", "Cpl006A"}, {1222, "C02_060_0591", "Cpl023A"},
    {1223, "C02_060_0592", "Cpl003A"}, {1224, "C02_060_0593", "Cpl003A"}, {1225, "C02_060_0594", "Cpl023A"},
    {1226, "C02_060_0595", "Cpl023A"}, {1227, "C02_060_0596", "Cpl023A"}, {1228, "C02_060_0597", "Cpl023A"},
    {1229, "C02_060_0598", "Cpl003A"}, {1230, "C02_060_0599", "Cpl025A"}, {1231, "C02_060_0600", "Cpl025A"},
    {1232, "C02_060_0610", "Cpl002A"}, {1233, "C02_060_0620", "Cpl023A"}, {1234, "C02_060_0630", "Cpl003A"},
    {1235, "C02_060_0631", "Cpl023A"}, {1236, "C02_060_0640", "Cpl025A"}, {1237, "C02_060_0650", "Cpl003A"},
    {1238, "C02_060_0660", "Cpl003A"}, {1239, "C02_060_0670", "Cpl025A"}, {1240, "C02_060_0680", "Cpl025A"},
    {1241, "C02_060_0690", "Cpl003A"}, {1242, "C02_060_0700", "Cpl001A"}, {1243, "C02_060_0710", "Cpl025A"},
    {1244, "C02_060_0720", "Cpl001A"}, {1245, "C02_060_0730", "Cpl025A"}, {1246, "C02_060_0740", "Cpl001A"},
    {1247, "C02_060_0741", "Cpl003A"}, {1248, "C02_060_0742", "Cpl002A"}, {1249, "C02_060_0743", "Cpl002A"},
    {1250, "C02_060_0750", "Cpl025A"}, {1251, "C02_060_0751", "Cpl001A"}, {1252, "C02_060_0752", "Cpl025A"},
    {1253, "C02_060_0760", "Cpl001A"}, {1254, "C02_060_0770", "Cpl001A"}, {1255, "C02_060_0780", "Cpl025A"},
    {1256, "C02_060_0790", "Cpl001A"}, {1257, "C02_060_0800", "Cpl025A"}, {1258, "C02_060_0810", "Cpl003A"},
    {1259, "C02_060_0820", "Cpl001A"}, {1260, "C02_060_0830", "Cpl020A"}, {1261, "C02_060_0840", "Cpl005A"},
    {1262, "C02_060_0850", "Cpl005A"}, {1263, "C02_060_0860", "Cpl005A"}, {1264, "C02_060_0870", "Cpl020A"},
    {1265, "C02_060_0880", "Cpl020A"}, {1266, "C02_060_0890", "Cpl020A"}, {1267, "C02_060_0900", "Cpl005A"},
    {1268, "C02_060_0910", "Cpl005A"}, {1269, "C02_060_0920", "Cpl005A"}, {1270, "C02_060_0921", "Cpl005A"},
    {1271, "C02_060_0922", "Cpl005A"}, {1272, "C02_060_0923", "Cpl005A"}, {1273, "C02_060_0924", "Cpl005A"},
    {1274, "C02_060_0925", "Cpl005A"}, {1275, "C02_060_0926", "Cpl005A"}, {1276, "C02_060_0927", "Cpl005A"},
    {1277, "C02_060_0930", "Cpl003A"}, {1278, "C02_060_0950", "Cpl003A"}, {1279, "C02_060_0951", "Cpl006A"},
    {1280, "C02_060_0952", "Cpl006A"}, {1281, "C02_060_0953", "Cpl002A"}, {1282, "C02_060_0954", "Cpl006A"},
    {1283, "C02_060_0960", "Cpl006A"}, {1284, "C02_060_0970", "Cpl002A"}, {1285, "C02_060_0980", "Cpl006A"},
    {1286, "C02_060_0990", "Cpl006A"}, {1287, "C02_060_1000", "Cpl002A"}, {1288, "C02_060_1010", "Cpl003A"},
    {1289, "C02_060_1020", "Cpl003A"}, {1290, "C02_060_1030", "Cpl002A"}, {1291, "C02_060_1040", "Cpl002A"},
    {1292, "C02_060_1050", "Cpl002A"}, {1293, "C02_060_1060", "Cpl006A"}, {1294, "C02_060_1070", "Cpl006A"},
    {1295, "C02_060_1080", "Cpl002A"}, {1296, "C02_060_1090", "Cpl006A"}, {1297, "C02_060_1100", "Cpl006A"},
    {1298, "C02_060_1110", "Npc016A"}, {1299, "C02_060_1120", "Cpl006A"}, {1300, "C02_060_1130", "Cpl006A"},
    {1301, "C02_060_1140", "Npc016A"}, {1302, "C02_060_1150", "Npc016A"}, {1303, "C02_060_1160", "Npc016A"},
    {1304, "C02_060_1170", "Cpl002A"}, {1305, "C02_060_1180", "Npc016A"}, {1306, "C02_060_1190", "Cpl006A"},
    {1307, "C02_060_1191", "Cpl006A"}, {1308, "C02_060_1192", "Cpl002A"}, {1309, "C02_060_1193", "Cpl006A"},
    {1310, "C02_060_1194", "Cpl006A"}, {1311, "C02_060_1195", "Cpl006A"}, {1312, "C02_060_1200", "Cpl002A"},
    {1313, "C02_060_1210", "Cpl006A"}, {1314, "C02_060_1211", "Cpl006A"}, {1315, "C02_060_1220", "Cpl006A"},
    {1316, "C02_060_1230", "Cpl006A"}, {1317, "C02_060_1240", "Cpl006A"}, {1318, "C02_060_1250", "Cpl002A"},
    {1319, "C02_060_1251", "Cpl002A"}, {1320, "C02_060_1260", "Cpl002A"}, {1321, "C02_060_1270", "Cpl006A"},
    {1322, "C02_060_1280", "Cpl006A"}, {1323, "C02_060_1290", "Npc016A"}, {1324, "C02_060_1300", "Npc016A"},
    {1325, "C02_060_1310", "Cpl002A"}, {1326, "C02_060_1320", "Cpl002A"}, {1327, "C02_060_1330", "Cpl006A"},
    {1328, "C02_060_1340", "Cpl006A"}, {1329, "C02_060_1350", "Cpl002A"}, {1330, "C02_060_1360", "Npc016A"},
    {1331, "C02_060_1370", "Npc002A"}, {1332, "C02_060_1380", "Npc002A"}, {1333, "C02_060_1390", "Cpl006A"},
    {1334, "C02_060_1400", "Npc016A"}, {1335, "C02_060_1410", "Cpl006A"}, {1336, "C02_060_1420", "Cpl006A"},
    {1337, "C02_060_1430", "Npc016A"}, {1339, "C02_060_1440", "Npc002A"}, {1340, "C02_060_1450", "Npc002A"},
    {1341, "C02_060_1460", "Cpl006A"}, {1342, "C02_060_1470", "Cpl002A"}, {1343, "C02_060_1480", "Npc014A"},
    {1344, "C02_060_1490", "Cpl011A"}, {1345, "C02_060_1500", "Npc014A"}, {1346, "C02_060_1510", "Cpl011A"},
    {1347, "C02_060_1520", "Cpl011A"}, {1348, "C02_060_1530", "Cpl002A"}, {1349, "C02_060_1550", "Cpl011A"},
    {1350, "C02_060_1560", "Cpl011A"}, {1351, "C02_060_1570", "Cpl011A"}, {1352, "C02_060_1580", "Cpl011A"},
    {1353, "C02_060_1590", "Cpl006A"}, {1354, "C02_060_1600", "Cpl011A"}, {1355, "C02_060_1610", "Cpl011A"},
    {1356, "C02_060_1620", "Cpl011A"}, {1357, "C02_060_1630", "Cpl011A"}, {1358, "C02_060_1640", "Cpl011A"},
    {1359, "C02_060_1650", "Cpl002A"}, {1360, "C02_060_1660", "Cpl011A"}, {1361, "C02_060_1670", "Cpl006A"},
    {1362, "C02_060_1680", "Cpl006A"}, {1363, "C02_060_1690", "Npc016A"}, {1364, "C02_060_1700", "Npc016A"},
    {1365, "C02_060_1701", "Npc016A"}, {1366, "C02_060_1710", "Npc002A"}, {1367, "C02_060_1720", "Npc012A"},
    {1368, "C02_060_1730", "Npc009A"}, {1369, "C02_060_1740", "Cpl002A"}, {1370, "C02_060_1750", "Cpl002A"},
    {1371, "C02_060_1760", "Npc016A"}, {1372, "C02_060_1770", "Npc016A"}, {1373, "C02_060_1780", "Npc002A"},
    {1374, "C02_060_1790", "Cpl011A"}, {1375, "C02_060_1800", "Cpl011A"}, {1376, "C02_060_1810", "Cpl011A"},
    {1377, "C02_060_1820", "Cpl011A"}, {1378, "C02_060_1830", "Cpl011A"}, {1379, "C02_060_1840", "Cpl003A"},
    {1380, "C02_060_1850", "Cpl003A"}, {1381, "C02_060_1860", "Cpl003A"}, {1382, "C02_060_1870", "Cpl003A"},
    {1383, "C02_060_1880", "Cpl003A"}, {1384, "C02_060_1890", "Cpl003A"}, {1385, "C02_060_1900", "Npc002A"},
    {1386, "C02_060_1910", "Cpl006A"}, {1387, "C02_060_1920", "Npc016A"}, {1388, "C02_060_1930", "Npc016A"},
    {1389, "C02_060_1940", "Cpl002A"}, {1390, "C02_060_1941", "Cpl006A"}, {1391, "C02_060_1950", "Cpl003A"},
    {1392, "C02_060_1960", "Cpl003A"}, {1393, "C02_060_1970", "Cpl002A"}, {1394, "C02_060_1980", "Cpl006A"},
    {1395, "C02_060_1990", "Cpl003A"}, {1396, "C02_060_2000", "Cpl003A"}, {1397, "C02_060_2010", "Npc002A"},
    {1398, "C02_060_2020", "Cpl006A"}, {1399, "C02_060_2030", "Cpl006A"}, {1400, "C02_060_2040", "Npc016A"},
    {1401, "C02_060_2050", "Cpl003A"}, {1402, "C02_060_2060", "Cpl003A"}, {1403, "C02_060_2070", "Npc016A"},
    {1407, "C02_060_2120", "Cpl003A"}, {1408, "C02_060_2130", "Npc016A"}, {1409, "C02_060_2140", "Cpl003A"},
    {1410, "C02_060_2141", "Npc016A"}, {1411, "C02_060_2150", "Cpl003A"}, {1412, "C02_060_2160", "Cpl006A"},
    {1413, "C02_060_2170", "Cpl006A"}, {1414, "C02_060_2180", "Cpl006A"}, {1415, "C02_060_2190", "Cpl005A"},
    {1416, "C02_060_2200", "Cpl005A"}, {1417, "C02_060_2210", "Cpl005A"}, {1418, "C02_060_2220", "Cpl005A"},
    {1419, "C02_060_2230", "Cpl005A"}, {1420, "C02_060_2240", "Cpl005A"}, {1421, "C02_060_2250", "Cpl005A"},
    {1422, "C02_060_2260", "Cpl005A"}, {1423, "C02_060_2270", "Cpl005A"}, {1424, "C02_060_2280", "Cpl005A"},
    {1425, "C02_060_2290", "Cpl003A"}, {1426, "C02_060_2300", "Cpl002A"}, {1427, "C02_060_2310", "Cpl006A"},
    {1428, "C02_060_2320", "Cpl005A"}, {1429, "C02_060_2330", "Cpl003A"}, {1430, "C02_060_2340", "Cpl003A"},
    {1431, "C02_060_2350", "Cpl003A"}, {1432, "C02_060_2360", "Cpl005A"}, {1433, "C02_060_2361", "Cpl003A"},
    {1434, "C02_060_2362", "Cpl002A"}, {1435, "C02_060_2363", "Cpl006A"}, {1436, "C02_060_2364", "Cpl003A"},
    {1437, "C02_060_2365", "Cpl003A"}, {1438, "C02_060_2366", "Cpl005A"}, {1439, "C02_060_2367", "Cpl005A"},
    {1440, "C02_060_2368", "Cpl006A"}, {1441, "C02_060_2369", "Cpl003A"}, {1442, "C02_060_2371", "Cpl005A"},
    {1443, "C02_060_2372", "Cpl005A"}, {1444, "C02_060_2373", "Cpl005A"}, {1445, "C02_060_2374", "Cpl005A"},
    {1446, "C02_060_2375", "Cpl003A"}, {1447, "C02_060_2376", "Cpl003A"}, {1448, "C02_060_2377", "Cpl006A"},
    {1449, "C02_060_2378", "Cpl003A"}, {1450, "C02_060_2379", "Cpl005A"}, {1451, "C02_060_2390", "Cpl005A"},
    {1452, "C02_060_2400", "Cpl005A"}, {1453, "C02_060_2410", "Cpl005A"}, {1454, "C02_060_2420", "Cpl003A"},
    {1455, "C02_060_2440", "Cpl006A"}, {1456, "C02_060_2450", "Cpl005A"}, {1457, "C02_060_2460", "Cpl005A"},
    {1458, "C02_060_2461", "Cpl003A"}, {1459, "C02_060_2470", "Cpl005A"}, {1460, "C02_060_2490", "Cpl002A"},
    {1461, "C02_060_2500", "Cpl006A"}, {1462, "C02_060_2510", "Cpl003A"}, {1463, "C02_060_2520", "Cpl005A"},
    {1464, "C02_060_2530", "Cpl005A"}, {1465, "C02_060_2540", "Cpl003A"}, {1466, "C02_060_2550", "Cpl005A"},
    {1467, "C02_060_2560", "Cpl005A"}, {1468, "C02_060_2570", "Cpl002A"}, {1469, "C02_060_2580", "Cpl006A"},
    {1470, "C02_060_2581", "Cpl002A"}, {1471, "C02_060_2590", "Cpl002A"}, {1472, "C02_060_2600", "Cpl005A"},
    {1473, "C02_060_2620", "Cpl005A"}, {1474, "C02_060_2630", "Cpl005A"}, {1475, "C02_060_2631", "Cpl002A"},
    {1476, "C02_060_2632", "Cpl003A"}, {1477, "C02_060_2640", "Cpl002A"}, {1478, "C02_060_2650", "Cpl003A"},
    {1479, "C02_060_2660", "Cpl005A"}, {1480, "C02_060_2670", "Cpl005A"}, {1481, "C02_060_2680", "Cpl005A"},
    {1482, "C02_060_2690", "Cpl003A"}, {1483, "C02_060_2700", "Cpl011A"}, {1484, "C02_060_2710", "Cpl011A"},
    {1485, "C02_060_2720", "Cpl011A"}, {1486, "C02_060_2730", "Cpl011A"}, {1489, "C02_060_2760", "Cpl020A"},
    {1490, "C02_060_2770", "Cpl011A"}, {1491, "C02_060_2780", "Cpl020A"}, {1492, "C02_060_2790", "Cpl020A"},
    {1493, "C02_060_2800", "Cpl011A"}, {1494, "C02_060_2810", "Cpl011A"}, {1495, "C02_060_2820", "Cpl011A"},
    {1496, "C02_060_2830", "Cpl020A"}, {1497, "C02_060_2840", "Cpl020A"}, {1498, "C02_060_2850", "Cpl020A"},
    {1499, "C02_060_2860", "Cpl011A"}, {1500, "C02_060_2870", "Cpl011A"}, {1501, "C02_060_2880", "Cpl020A"},
    {1502, "C02_060_2890", "Cpl011A"}, {1503, "C02_060_2900", "Cpl020A"}, {1504, "C02_060_2910", "Cpl020A"},
    {1505, "C02_060_2920", "Cpl011A"}, {1506, "C02_060_2930", "Cpl020A"}, {1507, "C02_060_2940", "Cpl020A"},
    {1508, "C02_060_2950", "Cpl011A"}, {1509, "C02_060_2960", "Cpl011A"}, {1510, "C02_060_2970", "Cpl020A"},
    {1511, "C02_060_2980", "Cpl011A"}, {1512, "C02_060_2990", "Cpl011A"}, {1513, "C02_060_3000", "Cpl011A"},
    {1514, "C02_060_3010", "Cpl011A"}, {1515, "C02_060_3020", "Cpl011A"}, {1516, "C02_060_3030", "Cpl011A"},
    {1517, "C02_060_3040", "Cpl011A"}, {1518, "C02_060_3050", "Cpl011A"}, {1519, "C02_060_3060", "Cpl011A"},
    {1520, "C02_060_3070", "Cpl011A"}, {1521, "C02_060_3080", "Cpl011A"}, {1522, "C02_060_3090", "Cpl011A"},
    {1523, "C02_060_3100", "Cpl011A"}, {1547, "C02_060_3330", "Cpl005A"}, {1548, "C02_060_3340", "Cpl006A"},
    {1549, "C02_060_3350", "Cpl003A"}, {1550, "C02_060_3360", "Cpl002A"}, {1551, "C02_060_3370", "Cpl011A"},
    {1552, "C02_060_3380", "Cpl003A"}, {1553, "C02_060_3390", "Cpl003A"}, {1554, "C02_060_3391", "Cpl011A"},
    {1555, "C02_060_3392", "Cpl011A"}, {1556, "C02_060_3393", "Cpl005A"}, {1557, "C02_060_3400", "Cpl011A"},
    {1558, "C02_060_3410", "Cpl002A"}, {1559, "C02_060_3420", "Cpl006A"}, {1560, "C02_060_3430", "Cpl003A"},
    {1561, "C02_060_3450", "Cpl005A"}, {1562, "C02_060_3460", "Cpl011A"}, {1563, "C02_060_3461", "Cpl005A"},
    {1564, "C02_060_3470", "Cpl011A"}, {1565, "C02_060_3471", "Cpl005A"}, {1566, "C02_060_3472", "Cpl011A"},
    {1567, "C02_060_3473", "Cpl011A"}, {1568, "C02_060_3474", "Cpl005A"}, {1569, "C02_060_3475", "Cpl011A"},
    {1570, "C02_060_3480", "Cpl005A"}, {1571, "C02_060_3490", "Cpl006A"}, {1572, "C02_060_3500", "Cpl003A"},
    {1573, "C02_060_3510", "Cpl002A"}, {1574, "C02_060_3520", "Cpl005A"}, {1575, "C02_060_3530", "Cpl005A"},
    {1576, "C02_060_3540", "Cpl011A"}, {1577, "C02_060_3541", "Cpl005A"}, {1578, "C02_060_3550", "Cpl005A"},
    {1579, "C02_060_3560", "Cpl005A"}, {1580, "C02_060_3570", "Cpl011A"}, {1581, "C02_060_3580", "Cpl005A"},
    {1582, "C02_060_3590", "Cpl005A"}, {1583, "C02_060_3600", "Cpl011A"}, {1584, "C02_060_3610", "Cpl005A"},
    {1585, "C02_060_3620", "Cpl005A"}, {1586, "C02_060_3630", "Cpl005A"}, {1587, "C02_060_3640", "Cpl011A"},
    {1588, "C02_060_3641", "Cpl003A"}, {1589, "C02_060_3642", "Cpl002A"}, {1590, "C02_060_3650", "Cpl005A"},
    {1591, "C02_060_3660", "Cpl005A"}, {1592, "C02_060_3690", "Cpl005A"}, {1593, "C02_060_3710", "Cpl002A"},
    {1594, "C02_060_3720", "Cpl006A"}, {1595, "C02_060_3730", "Cpl003A"}, {1596, "C02_060_3740", "Cpl003A"},
    {1597, "C02_060_3750", "Cpl006A"}, {1598, "C02_060_3760", "Cpl003A"}, {1599, "C02_060_3761", "Cpl003A"},
    {1600, "C02_060_3770", "Cpl003A"}, {1601, "C02_060_3771", "Cpl006A"}, {1602, "C02_060_3772", "Cpl006A"},
    {1603, "C02_060_3773", "Cpl003A"}, {1604, "C02_060_3774", "Cpl005A"}, {1605, "C02_060_3775", "Cpl005A"},
    {1606, "C02_060_3776", "Cpl006A"}, {1607, "C02_060_3780", "Cpl003A"}, {1608, "C02_060_3790", "Cpl006A"},
    {1609, "C02_060_3791", "Cpl002A"}, {1610, "C02_060_3792", "Cpl011A"}, {1611, "C02_060_3800", "Cpl003A"},
    {1612, "C02_060_3820", "Cpl005A"}, {1613, "C02_060_3830", "Cpl005A"}, {1614, "C02_060_3840", "Cpl011A"},
    {1615, "C02_060_3860", "Cpl005A"}, {1616, "C02_060_3861", "Cpl002A"}, {1617, "C02_060_3870", "Cpl011A"},
    {1618, "C02_060_3871", "Cpl002A"}, {1619, "C02_060_3872", "Cpl011A"}, {1620, "C02_060_3873", "Cpl002A"},
    {1621, "C02_060_3880", "Cpl005A"}, {1622, "C02_060_3881", "Cpl002A"}, {1623, "C02_060_3882", "Cpl002A"},
    {1624, "C02_060_3883", "Cpl005A"}, {1625, "C02_060_3884", "Cpl002A"}, {1626, "C02_060_3885", "Cpl005A"},
    {1634, "C02_060_4000", "Cpl011A"}, {1635, "C02_060_4010", "Cpl002A"}, {1636, "C02_060_4020", "Cpl005A"},
    {1637, "C02_060_4030", "Cpl011A"}, {1638, "C02_060_4040", "Cpl002A"}, {1678, "C02_060_4420", "Cpl011A"},
    {1679, "C02_060_4430", "Cpl005A"}, {1680, "C02_060_4440", "Cpl005A"}, {1681, "C02_070_0000", "Cpl011A"},
    {1682, "C02_070_0010", "Cpl003A"}, {1685, "C02_070_0040", "Cpl005A"}, {1686, "C02_070_0050", "Cpl005A"},
    {1687, "C02_070_0060", "Cpl003A"}, {1688, "C02_070_0070", "Cpl003A"}, {1689, "C02_070_0080", "Cpl003A"},
    {1690, "C02_070_0090", "Cpl005A"}, {1691, "C02_070_0100", "Cpl005A"}, {1692, "C02_070_0110", "Cpl003A"},
    {1693, "C02_070_0120", "Cpl003A"}, {1694, "C02_070_0130", "Cpl005A"}, {1695, "C02_070_0150", "Cpl005A"},
    {1696, "C02_070_0151", "Cpl003A"}, {1697, "C02_070_0160", "Cpl005A"}, {1698, "C02_070_0170", "Cpl005A"},
    {1699, "C02_070_0171", "Cpl003A"}, {1700, "C02_070_0180", "Cpl005A"}, {1718, "C02_070_0290", "Cpl001A"},
    {1719, "C02_070_0300", "Cpl001A"}, {1720, "C02_070_0310", "Cpl001A"}, {1721, "C02_070_0320", "Cpl001A"},
    {1722, "C02_070_0330", "Cpl001A"}, {1723, "C02_070_0340", "Cpl001A"}, {1724, "C02_070_0350", "Cpl001A"},
    {1736, "C02_070_0790", "Cpl001A"}, {1737, "C02_070_0791", "Cpl005A"}, {1738, "C02_070_0800", "Cpl005A"},
    {1739, "C02_070_0801", "Cpl005A"}, {1740, "C02_070_0802", "Cpl001A"}, {1741, "C02_070_0810", "Cpl005A"},
    {1742, "C02_070_0820", "Cpl001A"}, {1743, "C02_070_0821", "Cpl001A"}, {1744, "C02_070_0830", "Cpl005A"},
    {1745, "C02_070_0840", "Cpl001A"}, {1746, "C02_070_0850", "Cpl005A"}, {1747, "C02_070_0860", "Cpl005A"},
    {1748, "C02_070_0870", "Cpl001A"}, {1760, "C02_070_0990", "Cpl005A"}, {1822, "C02_080_0510", "Cpl006A"},
    {1823, "C02_080_0520", "Cpl002A"}, {1824, "C02_080_0530", "Cpl006A"}, {1825, "C02_080_0540", "Cpl002A"},
    {1826, "C02_080_0550", "Cpl002A"}, {1827, "C02_080_0560", "Cpl002A"}, {1828, "C02_080_0570", "Cpl002A"},
    {1829, "C02_080_0580", "Cpl006A"}, {1836, "C02_080_1031", "Cpl001A"}, {1837, "C02_080_1032", "Cpl001A"},
    {1838, "C02_080_1033", "Cpl005A"}, {1839, "C02_080_1034", "Cpl005A"}, {1840, "C02_080_1035", "Cpl001A"},
    {1841, "C02_080_1036", "Cpl005A"}, {1842, "C02_080_1037", "Cpl005A"}, {1843, "C02_080_1038", "Cpl001A"},
    {1844, "C02_080_1040", "Cpl005A"}, {1845, "C02_080_1041", "Cpl001A"}, {1846, "C02_080_1042", "Cpl005A"},
    {1847, "C02_080_1043", "Cpl005A"}, {1848, "C02_080_1044", "Cpl005A"}, {1849, "C02_080_1050", "Cpl005A"},
    {1850, "C02_080_1060", "Cpl001A"}, {1851, "C02_080_1061", "Cpl005A"}, {1852, "C02_080_1062", "Cpl001A"},
    {1853, "C02_080_1063", "Cpl005A"}, {1854, "C02_080_1064", "Cpl005A"}, {1855, "C02_080_1080", "Cpl005A"},
    {1915, "C02_080_1690", "Npc014A"}, {1916, "C02_080_1700", "Npc014A"}, {1917, "C02_080_1710", "Npc014A"},
    {1918, "C02_080_1720", "Npc017A"}, {1919, "C02_080_1730", "Npc017A"}, {1920, "C02_080_1740", "Cpl001A"},
    {1921, "C02_080_1750", "Cpl001A"}, {1922, "C02_080_1760", "Npc014A"}, {1923, "C02_080_1770", "Npc014A"},
    {1924, "C02_080_1780", "Cpl001A"}, {1925, "C02_080_1790", "Npc014A"}, {1926, "C02_080_1800", "Npc016A"},
    {1927, "C02_080_1810", "Npc017A"}, {1928, "C02_080_1820", "Npc016A"}, {1929, "C02_080_1830", "Npc017A"},
    {1930, "C02_080_1840", "Npc017A"}, {1931, "C02_080_1850", "Npc016A"}, {1932, "C02_080_1860", "Npc002A"},
    {1933, "C02_080_1870", "Npc016A"}, {1934, "C02_080_1880", "Cpl005A"}, {1935, "C02_080_1890", "Cpl005A"},
    {1936, "C02_080_1900", "Cpl001A"}, {1937, "C02_080_1910", "Npc016A"}, {1938, "C02_080_1920", "Cpl005A"},
    {1939, "C02_080_1930", "Cpl005A"}, {1940, "C02_080_1940", "Cpl001A"}, {1941, "C02_080_1950", "Npc016A"},
    {1942, "C02_080_1960", "Npc002A"}, {1943, "C02_080_1970", "Npc002A"}, {1944, "C02_080_1980", "Cpl005A"},
    {1945, "C02_080_1990", "Cpl001A"}, {1946, "C02_080_2000", "Cpl001A"}, {1947, "C02_080_2010", "Cpl001A"},
    {1948, "C02_080_2020", "Cpl005A"}, {1949, "C02_080_2030", "Cpl005A"}, {1950, "C02_080_2040", "Npc004A"},
    {1951, "C02_080_2050", "Npc017A"}, {1952, "C02_080_2060", "Npc017A"}, {1953, "C02_080_2070", "Npc017A"},
    {1954, "C02_080_2080", "Npc017A"}, {1955, "C02_080_2090", "Cpl005A"}, {1956, "C02_080_2100", "Cpl001A"},
    {1957, "C02_080_2101", "Cpl005A"}, {1958, "C02_080_2102", "Cpl005A"}, {1959, "C02_080_2103", "Cpl001A"},
    {1960, "C02_080_2110", "Cpl005A"}, {1961, "C02_080_2111", "Cpl005A"}, {1962, "C02_080_2112", "Cpl001A"},
    {1963, "C02_080_2113", "Cpl005A"}, {1964, "C02_080_2120", "Cpl001A"}, {1965, "C02_080_2130", "Cpl005A"},
    {1966, "C02_080_2140", "Cpl001A"}, {1967, "C02_080_2150", "Cpl005A"}, {1968, "C02_080_2151", "Cpl001A"},
    {1969, "C02_080_2152", "Cpl005A"}, {1970, "C02_080_2160", "Cpl001A"}, {1971, "C02_080_2170", "Cpl005A"},
    {1972, "C02_080_2180", "Cpl001A"}, {1973, "C02_080_2190", "Cpl001A"}, {1974, "C02_080_2191", "Cpl005A"},
    {1975, "C02_080_2200", "Cpl005A"}, {1990, "C02_080_2590", "Cpl002A"}, {1995, "Scenario_11090", "Cpl023A"},
    {2004, "C02_070_0001", "Cpl003A"}, {2005, "C02_070_0002", "Cpl003A"}, {2006, "C02_080_0601", "Cpl002A"},
    {2007, "C02_080_0602", "Cpl006A"}, {2008, "C02_080_0603", "Cpl002A"}, {2009, "C02_080_2570A01", "Nar001"},
    {2010, "C02_080_2570A02", "Nar001"}, {2011, "C02_080_2570B01", "Npc026A"}, {2012, "C02_080_2570B02", "Cpl002A"},
    {2013, "C02_080_2570B03", "Npc026A"}, {2014, "C02_080_2570B04", "Cpl002A"}, {2015, "C02_080_2570B05", "Npc026A"},
    {2016, "C02_080_2570B06", "Cpl002A"}, {2017, "C02_080_2570B07", "Npc026A"}, {2018, "C02_080_2640", "Npc026A"},
    {2019, "C02_080_2670", "Npc026A"}, {2020, "C02_080_2680", "Cpl002A"}, {2021, "C02_080_2690", "Npc026A"},
    {2022, "C02_080_2700", "Cpl002A"}, {2023, "C02_080_2710", "Cpl002A"}, {2024, "C02_30_2781", "Cpl002A"},
    {2025, "C02_30_2782", "Cpl002A"}, {2026, "C02_30_2783", "Cpl002A"}, {2031, "C02_010_0142", "Cpl006A"},
    {2032, "C02_010_0143", "Cpl002A"}, {2033, "C02_010_0144", "Cpl006A"}, {2034, "C02_010_1910A01", "Cpl006A"},
    {2035, "C02_010_1910A02", "Cpl002A"}, {2036, "C02_010_1910A03", "Cpl002A"}, {2037, "C02_010_1910A04", "Cpl006A"},
    {2038, "C02_010_1910A05", "Cpl002A"}, {2039, "C02_010_1910A06", "Cpl002A"}, {2040, "C02_010_1910A07", "Cpl006A"},
    {2041, "C02_010_1910A08", "Cpl002A"}, {2042, "C02_010_1910A09", "Cpl006A"}, {2043, "C02_020_0181", "Cpl006A"},
    {2044, "C02_020_0182", "Cpl002A"}, {2045, "C02_020_0183", "Cpl006A"}, {2055, "C02_010_0460", "Npc_ex37"},
    {2056, "C02_010_0611", "Npc_ex04"}, {2057, "C02_010_0771", "Npc_ex04"}, {2058, "C02_40_0951", "Npc_ex04"},
    {2061, "C02_30_0361", "Cpl003A"}, {2062, "C02_060_2080", "Npc_ex01"}, {2063, "C02_060_2480", "Npc_ex01"},
    {2064, "C02_40_1190", "Npc_ex32"}, {2065, "C02_060_3990", "Npc_ex36"},
};
constexpr VoiceCue v_main_sub_cues[] = {
    {0, "Sub_Cpl002_01_0000", "Cpl002A"}, {1, "Sub_Cpl002_01_0010", "Cpl011A"}, {2, "Sub_Cpl002_01_0020", "Cpl002A"},
    {3, "Sub_Cpl002_01_0030", "Cpl002A"}, {4, "Sub_Cpl002_01_0040", "Cpl011A"}, {5, "Sub_Cpl002_01_0050", "Cpl002A"},
    {6, "Sub_Cpl002_01_0060", "Cpl002A"}, {7, "Sub_Cpl002_01_0070", "Cpl011A"}, {8, "Sub_Cpl002_01_0080", "Cpl002A"},
    {9, "Sub_Cpl002_01_0090", "Cpl011A"}, {10, "Sub_Cpl002_01_0100", "Cpl011A"}, {11, "Sub_Cpl002_01_0110", "Cpl011A"},
    {12, "Sub_Cpl002_01_0120", "Cpl011A"}, {13, "Sub_Cpl002_01_0130", "Cpl002A"}, {14, "Sub_Cpl002_01_0140", "Cpl011A"},
    {15, "Sub_Cpl002_01_0150", "Cpl011A"}, {16, "Sub_Cpl002_01_0160", "Cpl002A"}, {17, "Sub_Cpl002_01_0170", "Cpl011A"},
    {18, "Sub_Cpl002_01_0180", "Cpl002A"}, {21, "Sub_Cpl002_01_0210", "Cpl011A"}, {22, "Sub_Cpl002_01_0220", "Cpl011A"},
    {23, "Sub_Cpl002_01_0230", "Cpl002A"}, {24, "Sub_Cpl002_01_0240", "Cpl011A"}, {25, "Sub_Cpl002_01_0250", "Cpl002A"},
    {27, "Sub_Cpl002_01_0270", "Cpl011A"}, {28, "Sub_Cpl002_01_0280", "Cpl002A"}, {29, "Sub_Cpl002_01_0290", "Cpl002A"},
    {30, "Sub_Cpl002_01_0300", "Cpl011A"}, {31, "Sub_Cpl002_01_0310", "Cpl003A"}, {61, "Sub_Cpl002_01_0610", "Cpl002A"},
    {62, "Sub_Cpl002_01_0620", "Cpl002A"}, {63, "Sub_Cpl002_01_0630", "Cpl002A"}, {64, "Sub_Cpl006_01_0000", "Cpl006A"},
    {65, "Sub_Cpl006_01_0000A", "Cpl011A"}, {66, "Sub_Cpl006_01_0000B", "Cpl006A"}, {67, "Sub_Cpl006_01_0000C", "Cpl011A"},
    {68, "Sub_Cpl006_01_0000D", "Cpl006A"}, {69, "Sub_Cpl006_01_0010", "Cpl011A"}, {70, "Sub_Cpl006_01_0020", "Cpl006A"},
    {71, "Sub_Cpl006_01_0030", "Cpl006A"}, {72, "Sub_Cpl006_01_0040", "Cpl011A"}, {73, "Sub_Cpl006_01_0050", "Cpl011A"},
    {74, "Sub_Cpl006_01_0060", "Cpl011A"}, {75, "Sub_Cpl006_01_0070", "Cpl006A"}, {76, "Sub_Cpl006_01_0070A01", "Cpl011A"},
    {77, "Sub_Cpl006_01_0070A02", "Cpl006A"}, {78, "Sub_Cpl006_01_0070A03", "Cpl011A"}, {79, "Sub_Cpl006_01_0070A04", "Cpl011A"},
    {80, "Sub_Cpl006_01_0070A05", "Cpl006A"}, {81, "Sub_Cpl006_01_0070A06", "Cpl011A"}, {82, "Sub_Cpl006_01_0070A07", "Cpl006A"},
    {83, "Sub_Cpl006_01_0070A08", "Cpl011A"}, {84, "Sub_Cpl006_01_0070A09", "Cpl006A"}, {85, "Sub_Cpl006_01_0070A10", "Cpl006A"},
    {86, "Sub_Cpl006_01_0070A11", "Cpl011A"}, {87, "Sub_Cpl006_01_0080", "Cpl006A"}, {88, "Sub_Cpl006_01_0090", "Cpl011A"},
    {89, "Sub_Cpl006_01_0100", "Cpl006A"}, {90, "Sub_Cpl006_01_0110", "Cpl011A"}, {91, "Sub_Cpl006_01_0120", "Cpl006A"},
    {92, "Sub_Cpl006_01_0130", "Cpl011A"}, {93, "Sub_Cpl006_01_0140", "Cpl011A"}, {94, "Sub_Cpl006_01_0150", "Cpl006A"},
    {95, "Sub_Cpl006_01_0160", "Cpl006A"}, {96, "Sub_Cpl006_01_0170", "Cpl006A"}, {99, "Sub_Cpl007_01_0000", "Cpl011A"},
    {100, "Sub_Cpl007_01_0001", "Cpl007A"}, {101, "Sub_Cpl007_01_0002", "Cpl007A"}, {102, "Sub_Cpl007_01_0003", "Cpl007A"},
    {103, "Sub_Cpl007_01_0010", "Cpl007A"}, {104, "Sub_Cpl007_01_0020", "Cpl007A"}, {105, "Sub_Cpl007_01_0030", "Cpl011A"},
    {106, "Sub_Cpl007_01_0040", "Cpl007A"}, {107, "Sub_Cpl007_01_0050", "Cpl011A"}, {108, "Sub_Cpl007_01_0060", "Cpl007A"},
    {109, "Sub_Cpl007_01_0070", "Cpl007A"}, {110, "Sub_Cpl007_01_0080", "Cpl007A"}, {111, "Sub_Cpl007_01_0090", "Cpl007A"},
    {112, "Sub_Cpl007_01_0100", "Cpl011A"}, {113, "Sub_Cpl007_01_0101", "Cpl011A"}, {114, "Sub_Cpl007_01_0102", "Cpl007A"},
    {115, "Sub_Cpl007_01_0103", "Cpl011A"}, {116, "Sub_Cpl007_01_0104", "Cpl007A"}, {117, "Sub_Cpl007_01_0105", "Cpl007A"},
    {118, "Sub_Cpl007_01_0106", "Cpl011A"}, {119, "Sub_Cpl007_01_0107", "Cpl011A"}, {120, "Sub_Cpl007_01_0108", "Cpl011A"},
    {121, "Sub_Cpl007_01_0109", "Cpl007A"}, {122, "Sub_Cpl007_01_0110", "Cpl007A"}, {123, "Sub_Cpl007_01_0111", "Cpl011A"},
    {124, "Sub_Cpl007_01_0112", "Cpl007A"}, {125, "Sub_Cpl007_01_0113", "Cpl007A"}, {126, "Sub_Cpl007_01_0114", "Cpl011A"},
    {127, "Sub_Cpl007_01_0120", "Cpl011A"}, {128, "Sub_Cpl007_01_0130", "Cpl011A"}, {129, "Sub_Cpl007_01_0140", "Cpl011A"},
    {130, "Sub_Cpl007_01_0150", "Cpl007A"}, {131, "Sub_Cpl007_01_0160", "Cpl011A"}, {132, "Sub_Cpl007_01_0170", "Cpl011A"},
    {133, "Sub_Cpl007_01_0180", "Cpl007A"}, {134, "Sub_Cpl007_01_0190", "Cpl007A"}, {136, "Sub_Cpl008_01_0000", "Cpl011A"},
    {137, "Sub_Cpl008_01_0000A", "Cpl008A"}, {138, "Sub_Cpl008_01_0010", "Cpl011A"}, {139, "Sub_Cpl008_01_0020", "Cpl008A"},
    {140, "Sub_Cpl008_01_0030", "Cpl008A"}, {141, "Sub_Cpl008_01_0050", "Cpl008A"}, {142, "Sub_Cpl008_01_0060", "Cpl011A"},
    {143, "Sub_Cpl008_01_0070", "Cpl008A"}, {144, "Sub_Cpl008_01_0080", "Cpl011A"}, {145, "Sub_Cpl008_01_0090", "Cpl008A"},
    {146, "Sub_Cpl008_01_0100", "Cpl008A"}, {147, "Sub_Cpl008_01_0110", "Cpl008A"}, {148, "Sub_Cpl008_01_0120", "Cpl011A"},
    {149, "Sub_Cpl008_01_0130", "Cpl011A"}, {150, "Sub_Cpl008_01_0131", "Cpl011A"}, {151, "Sub_Cpl008_01_0132", "Cpl008A"},
    {152, "Sub_Cpl008_01_0133", "Cpl011A"}, {153, "Sub_Cpl008_01_0134", "Cpl011A"}, {154, "Sub_Cpl008_01_0135", "Cpl008A"},
    {155, "Sub_Cpl008_01_0136", "Cpl008A"}, {156, "Sub_Cpl008_01_0137", "Cpl011A"}, {157, "Sub_Cpl008_01_0138", "Cpl008A"},
    {158, "Sub_Cpl008_01_0139", "Cpl008A"}, {159, "Sub_Cpl008_01_0140", "Cpl008A"}, {160, "Sub_Cpl008_01_0141", "Cpl011A"},
    {161, "Sub_Cpl008_01_0150", "Cpl011A"}, {162, "Sub_Cpl008_01_0160", "Cpl011A"}, {163, "Sub_Cpl008_01_0170", "Cpl011A"},
    {164, "Sub_Cpl008_01_0180", "Cpl008A"}, {165, "Sub_Cpl008_01_0190", "Cpl008A"}, {166, "Sub_Cpl008_01_0200", "Cpl008A"},
    {167, "Sub_Cpl008_01_0210", "Cpl011A"}, {172, "Sub_Cpl009_01_0000A", "Cpl002A"}, {173, "Sub_Cpl009_01_0000B", "Cpl002A"},
    {174, "Sub_Cpl009_01_0000C", "Cpl002A"}, {175, "Sub_Cpl009_01_0000D", "Cpl002A"}, {176, "Sub_Cpl009_01_0001", "Cpl009A"},
    {177, "Sub_Cpl009_01_0010", "Cpl002A"}, {178, "Sub_Cpl009_01_0020", "Cpl002A"}, {179, "Sub_Cpl009_01_0030", "Cpl009A"},
    {180, "Sub_Cpl009_01_0040", "Cpl009A"}, {181, "Sub_Cpl009_01_0050", "Cpl002A"}, {182, "Sub_Cpl009_01_0060", "Cpl009A"},
    {183, "Sub_Cpl009_01_0070", "Cpl009A"}, {184, "Sub_Cpl009_01_0080", "Cpl009A"}, {185, "Sub_Cpl009_01_0090", "Cpl009A"},
    {186, "Sub_Cpl009_01_0100", "Cpl009A"}, {187, "Sub_Cpl009_01_0101", "Cpl009A"}, {188, "Sub_Cpl009_01_0110", "Cpl002A"},
    {189, "Sub_Cpl009_01_0120", "Cpl009A"}, {190, "Sub_Cpl009_01_0121", "Cpl002A"}, {191, "Sub_Cpl009_01_0122", "Cpl009A"},
    {192, "Sub_Cpl009_01_0123", "Cpl002A"}, {193, "Sub_Cpl009_01_0130", "Cpl009A"}, {194, "Sub_Cpl009_01_0140", "Cpl002A"},
    {195, "Sub_Cpl009_01_0150", "Cpl009A"}, {196, "Sub_Cpl009_01_0160", "Cpl009A"}, {197, "Sub_Cpl009_01_0170", "Cpl009A"},
    {198, "Sub_Cpl009_01_0180", "Cpl009A"}, {199, "Sub_Cpl009_01_0181", "Cpl009A"}, {200, "Sub_Cpl009_01_0184", "Cpl009A"},
    {201, "Sub_Cpl009_01_0190", "Cpl009A"}, {202, "Sub_Cpl009_01_0201", "Cpl009A"}, {203, "Sub_Cpl009_01_0210", "Cpl009A"},
    {204, "Sub_Cpl009_01_0211", "Cpl002A"}, {205, "Sub_Cpl009_01_0212", "Cpl002A"}, {206, "Sub_Cpl009_01_0213", "Cpl002A"},
    {207, "Sub_Cpl009_01_0214", "Cpl002A"}, {208, "Sub_Cpl009_01_0230", "Cpl002A"}, {209, "Sub_Cpl009_01_0240", "Cpl002A"},
    {210, "Sub_Cpl009_01_0250", "Cpl002A"}, {211, "Sub_Cpl009_01_0260", "Cpl009A"}, {212, "Sub_Cpl009_01_0270", "Cpl009A"},
    {213, "Sub_Cpl009_01_0280", "Cpl002A"}, {214, "Sub_Cpl009_01_0330", "Cpl002A"}, {215, "Sub_Cpl009_01_0340", "Cpl009A"},
    {216, "Sub_Cpl009_01_0350", "Cpl002A"}, {217, "Sub_Cpl009_01_0360", "Cpl009A"}, {218, "Sub_Cpl009_01_0370", "Cpl009A"},
    {219, "Sub_Cpl009_01_0380", "Cpl009A"}, {220, "Sub_Cpl009_01_0390", "Cpl002A"}, {221, "Sub_Cpl009_01_0400", "Cpl009A"},
    {222, "Sub_Cpl009_01_0410", "Cpl002A"}, {223, "Sub_Cpl009_02_0000", "Cpl009A"}, {224, "Sub_Cpl009_02_0020", "Cpl001A"},
    {226, "Sub_Cpl009_02_0040", "Cpl001A"}, {227, "Sub_Cpl009_02_0050", "Cpl009A"}, {228, "Sub_Cpl009_02_0060", "Cpl001A"},
    {229, "Sub_Cpl009_02_0070", "Cpl009A"}, {230, "Sub_Cpl009_02_0080", "Cpl009A"}, {231, "Sub_Cpl009_02_0090", "Cpl009A"},
    {232, "Sub_Cpl009_02_0100", "Cpl009A"}, {233, "Sub_Cpl009_02_0110", "Cpl001A"}, {234, "Sub_Cpl009_02_0120", "Cpl009A"},
    {235, "Sub_Cpl009_02_0130", "Cpl001A"}, {236, "Sub_Cpl009_02_0140", "Cpl009A"}, {237, "Sub_Cpl009_02_0150", "Cpl009A"},
    {238, "Sub_Cpl009_02_0160", "Cpl009A"}, {239, "Sub_Cpl009_02_0170", "Cpl001A"}, {240, "Sub_Cpl009_02_0171", "Cpl009A"},
    {241, "Sub_Cpl009_02_0180", "Cpl009A"}, {242, "Sub_Cpl009_02_0181", "Cpl009A"}, {243, "Sub_Cpl009_02_0182", "Cpl009A"},
    {244, "Sub_Cpl009_02_0190", "Cpl001A"}, {246, "Sub_Cpl009_02_0210", "Cpl001A"}, {247, "Sub_Cpl009_02_0220", "Cpl009A"},
    {248, "Sub_Cpl009_02_0261", "Cpl001A"}, {249, "Sub_Cpl009_02_0262", "Cpl001A"}, {250, "Sub_Cpl009_02_0263", "Cpl001A"},
    {251, "Sub_Cpl009_02_0264", "Cpl001A"}, {252, "Sub_Cpl009_02_0265", "Cpl001A"}, {253, "Sub_Cpl009_02_0270", "Cpl001A"},
    {254, "Sub_Cpl009_02_0280", "Cpl001A"}, {255, "Sub_Cpl009_02_0290", "Cpl001A"}, {256, "Sub_Cpl009_02_0310", "Cpl001A"},
    {257, "Sub_Cpl009_02_0330", "Cpl001A"}, {258, "Sub_Cpl009_02_0340", "Cpl001A"}, {259, "Sub_Cpl009_02_0350", "Cpl001A"},
    {260, "Sub_Cpl009_02_0360", "Cpl009A"}, {261, "Sub_Cpl009_02_0370", "Cpl009A"}, {262, "Sub_Cpl009_02_0380", "Cpl009A"},
    {263, "Sub_Cpl009_02_0390", "Npc010A"}, {264, "Sub_Cpl009_02_0400", "Npc010A"}, {265, "Sub_Cpl009_02_0410", "Npc010A"},
    {266, "Sub_Cpl009_02_0420", "Cpl009A"}, {267, "Sub_Cpl009_02_0430", "Npc010A"}, {268, "Sub_Cpl009_02_0440", "Npc010A"},
    {269, "Sub_Cpl009_02_0450", "Npc010A"}, {270, "Sub_Cpl009_02_0460", "Cpl009A"}, {271, "Sub_Cpl009_02_0470", "Npc010A"},
    {272, "Sub_Cpl009_02_0480", "Npc010A"}, {273, "Sub_Cpl009_02_0490", "Cpl001A"}, {274, "Sub_Cpl011_01_0009", "Cpl011A"},
    {275, "Sub_Cpl011_01_0010", "Cpl011A"}, {276, "Sub_Cpl011_01_0011", "Cpl011A"}, {277, "Sub_Cpl011_01_0012", "Cpl011A"},
    {278, "Sub_Cpl011_01_0013", "Cpl011A"}, {279, "Sub_Cpl011_01_0030", "Cpl011A"}, {280, "Sub_Cpl011_01_0040", "Cpl011A"},
    {281, "Sub_Cpl011_01_0050", "Cpl011A"}, {282, "Sub_Cpl011_01_0060", "Cpl011A"}, {283, "Sub_Cpl011_01_0070", "Cpl011A"},
    {284, "Sub_Cpl011_01_0080", "Cpl011A"}, {285, "Sub_Cpl011_01_0090", "Cpl011A"}, {286, "Sub_Cpl011_01_0100", "Cpl011A"},
    {287, "Sub_Cpl011_01_0110", "Cpl011A"}, {288, "Sub_Cpl011_01_0111", "Cpl002A"}, {289, "Sub_Cpl011_01_0112", "Cpl011A"},
    {290, "Sub_Cpl011_01_0113", "Cpl011A"}, {291, "Sub_Cpl011_01_0114", "Cpl011A"}, {292, "Sub_Cpl011_01_0115", "Cpl011A"},
    {293, "Sub_Cpl011_01_0116", "Cpl011A"}, {294, "Sub_Cpl011_01_0117", "Cpl011A"}, {295, "Sub_Cpl011_01_0120", "Cpl011A"},
    {296, "Sub_Cpl011_01_0121", "Cpl011A"}, {297, "Sub_Cpl011_01_0122", "Cpl011A"}, {298, "Sub_Cpl011_01_0123", "Cpl011A"},
    {299, "Sub_Cpl011_01_0124", "Cpl011A"}, {300, "Sub_Cpl011_01_0125", "Cpl011A"}, {301, "Sub_Cpl033_01_0000", "Cpl002A"},
    {302, "Sub_Cpl033_01_0010", "Cpl002A"}, {304, "Sub_Cpl033_01_0030", "Cpl002A"}, {306, "Sub_Cpl033_01_0050", "Cpl002A"},
    {311, "Sub_Cpl033_01_0100", "Cpl002A"}, {314, "Sub_Cpl033_01_0130", "Cpl002A"}, {316, "Sub_Cpl033_01_0150", "Cpl002A"},
    {317, "Sub_Cpl033_01_0160", "Cpl002A"}, {318, "Sub_Cpl033_01_0161", "Cpl002A"}, {319, "Sub_Cpl033_01_0162", "Cpl002A"},
    {320, "Sub_Cpl033_01_0170", "Cpl002A"}, {321, "Sub_Cpl033_01_0180", "Npc004A"}, {323, "Sub_Cpl033_01_0200", "Npc004A"},
    {324, "Sub_Cpl033_01_0210", "Cpl002A"}, {325, "Sub_Cpl033_01_0211", "Npc004A"}, {328, "Sub_Cpl033_01_0214", "Npc004A"},
    {329, "Sub_Cpl033_01_0215", "Npc004A"}, {330, "Sub_Cpl033_01_0216", "Npc004A"}, {331, "Sub_Cpl033_01_0217", "Cpl002A"},
    {332, "Sub_Cpl033_01_0218", "Npc004A"}, {333, "Sub_Cpl033_01_0219", "Cpl002A"}, {334, "Sub_Cpl033_01_0220", "Npc004A"},
    {335, "Sub_Cpl033_01_0221", "Npc004A"}, {336, "Sub_Cpl033_01_0222", "Cpl002A"}, {337, "Sub_Cpl033_01_0223", "Cpl002A"},
    {338, "Sub_Cpl033_01_0230", "Cpl002A"}, {339, "Sub_Cpl033_01_0231", "Npc011A"}, {340, "Sub_Cpl033_01_0240", "Cpl002A"},
    {341, "Sub_Cpl033_01_0250", "Npc004A"}, {342, "Sub_Cpl033_01_0260", "Npc004A"}, {343, "Sub_Cpl033_01_0270", "Npc004A"},
    {344, "Sub_Cpl033_01_0280", "Npc004A"}, {346, "Sub_Cpl033_01_0300", "Npc004A"}, {348, "Sub_Cpl033_01_0302", "Cpl033A"},
    {349, "Sub_Cpl033_01_0303", "Cpl033A"}, {350, "Sub_Cpl033_01_0310", "Npc004A"}, {351, "Sub_Cpl033_01_0311", "Cpl033A"},
    {352, "Sub_Cpl033_01_0312", "Cpl033A"}, {353, "Sub_Cpl033_01_0313", "Npc004A"}, {354, "Sub_Cpl033_01_0314", "Npc011A"},
    {355, "Sub_Cpl033_01_0315", "Cpl002A"}, {356, "Sub_Cpl033_01_0316", "Cpl033A"}, {357, "Sub_Cpl033_01_0317", "Npc011A"},
    {358, "Sub_Cpl033_01_0318", "Npc011A"}, {359, "Sub_Cpl033_01_0319", "Cpl033A"}, {360, "Sub_Cpl033_01_0320", "Cpl002A"},
    {361, "Sub_Cpl033_01_0321", "Cpl033A"}, {362, "Sub_Cpl033_01_0322", "Npc004A"}, {363, "Sub_Cpl033_01_0323", "Cpl033A"},
    {364, "Sub_Cpl033_01_0324", "Npc004A"}, {365, "Sub_Cpl033_01_0325", "Cpl033A"}, {366, "Sub_Cpl033_01_0330", "Cpl002A"},
    {367, "Sub_Cpl033_01_0340", "Cpl033A"}, {368, "Sub_Cpl033_01_0350", "Npc011A"}, {369, "Sub_Cpl033_01_0351", "Cpl033A"},
    {370, "Sub_Cpl033_01_0352", "Npc011A"}, {371, "Sub_Cpl033_01_0353", "Cpl033A"}, {372, "Sub_Cpl033_01_0354", "Cpl002A"},
    {373, "Sub_Cpl033_01_0355", "Npc004A"}, {374, "Sub_Cpl033_01_0356", "Cpl002A"}, {375, "Sub_Cpl033_01_0360", "Cpl033A"},
    {376, "Sub_Cpl033_01_0361", "Npc004A"}, {377, "Sub_Cpl033_01_0362", "Cpl002A"}, {378, "Sub_Cpl033_01_0370", "Cpl033A"},
    {379, "Sub_Cpl033_01_0380", "Npc004A"}, {380, "Sub_Cpl033_01_0390", "Npc004A"}, {381, "Sub_Cpl033_01_0400", "Npc011A"},
    {382, "Sub_Cpl033_01_0401", "Npc011A"}, {383, "Sub_Cpl033_01_0402", "Npc011A"}, {384, "Sub_Cpl033_01_0410", "Npc011A"},
    {385, "Sub_Cpl033_01_0411", "Npc011A"}, {386, "Sub_Cpl033_01_0420", "Cpl002A"}, {387, "Sub_Cpl033_01_0430", "Cpl033A"},
    {388, "Sub_Cpl033_01_0440", "Cpl033A"}, {389, "Sub_Cpl033_01_0450", "Cpl002A"}, {390, "Sub_Cpl033_01_0460", "Cpl002A"},
    {391, "Sub_Cpl033_01_0470", "Cpl002A"}, {392, "Sub_Cpl033_01_0480", "Cpl002A"}, {393, "Sub_Cpl033_01_0490", "Cpl002A"},
    {394, "Sub_Cpl033_01_0500", "Cpl033A"}, {395, "Sub_Cpl033_01_0510", "Cpl033A"}, {396, "Sub_Cpl033_01_0520", "Cpl002A"},
    {397, "Sub_Cpl033_01_0530", "Cpl033A"}, {399, "Sub_Cpl033_01_0550", "Cpl002A"}, {400, "Sub_Cpl033_01_0560", "Cpl033A"},
    {401, "Sub_Cpl033_01_0570", "Cpl033A"}, {402, "Sub_Cpl033_01_0580", "Cpl002A"}, {403, "Sub_Cpl033_01_0581", "Cpl033A"},
    {404, "Sub_Cpl033_01_0582", "Cpl002A"}, {405, "Sub_Cpl033_01_0583", "Cpl033A"}, {406, "Sub_Cpl033_01_0584", "Cpl033A"},
    {407, "Sub_Cpl033_01_0585", "Cpl033A"}, {408, "Sub_Cpl033_01_0586", "Cpl002A"}, {409, "Sub_Cpl033_01_0587", "Cpl033A"},
    {410, "Sub_Cpl033_01_0588", "Npc_ex93"}, {413, "Sub_Cpl033_01_0600", "Npc_ex93"}, {414, "Sub_Cpl033_01_0610", "Cpl002A"},
    {415, "Sub_Cpl033_01_0620", "Npc_ex93"}, {416, "Sub_Cpl033_01_0621", "Cpl033A"}, {417, "Sub_Cpl033_01_0622", "Npc_ex93"},
    {418, "Sub_Cpl033_01_0623", "Cpl002A"}, {419, "Sub_Cpl033_01_0624", "Cpl033A"}, {420, "Sub_Cpl033_01_0625", "Cpl002A"},
    {421, "Sub_Cpl033_01_0630", "Npc_ex93"}, {422, "Sub_Cpl033_01_0640", "Cpl033A"}, {423, "Sub_Cpl033_01_0650", "Cpl002A"},
    {424, "Sub_Cpl033_01_0660", "Cpl033A"}, {425, "Sub_Cpl033_01_0661", "Cpl033A"}, {426, "Sub_Cpl033_01_0662", "Cpl002A"},
    {427, "Sub_Cpl033_01_0663", "Cpl033A"}, {428, "Sub_Cpl033_01_0664", "Cpl033A"}, {429, "Sub_Cpl033_01_0665", "Cpl033A"},
    {430, "Sub_Cpl033_01_0666", "Cpl033A"}, {432, "Sub_Cpl033_01_0668", "Cpl033A"}, {433, "Sub_Cpl033_01_0669", "Cpl002A"},
    {434, "Sub_Cpl033_01_0670", "Cpl033A"}, {435, "Sub_Cpl033_01_0671", "Cpl033A"}, {436, "Sub_Cpl033_01_0672", "Cpl002A"},
    {437, "Sub_Cpl033_01_0673", "Cpl033A"}, {438, "Sub_Cpl033_01_0674", "Cpl002A"}, {439, "Sub_Cpl033_01_0675", "Cpl002A"},
    {440, "Sub_Cpl033_01_0680", "Npc011A"}, {441, "Sub_Cpl033_01_0681", "Cpl033A"}, {442, "Sub_Cpl033_01_0682", "Npc004A"},
    {443, "Sub_Cpl033_01_0683", "Npc004A"}, {444, "Sub_Cpl033_01_0684", "Cpl002A"}, {445, "Sub_Cpl033_01_0685", "Cpl033A"},
    {446, "Sub_Cpl033_01_0690", "Npc004A"}, {447, "Sub_Cpl033_01_0691", "Cpl002A"}, {448, "Sub_Cpl033_01_0692", "Npc004A"},
    {449, "Sub_Cpl033_01_0693", "Cpl002A"}, {450, "Sub_Cpl033_01_0700", "Cpl001A"}, {451, "Sub_Cpl033_01_0710", "Cpl001A"},
    {452, "Sub_Cpl033_01_0711", "Npc026A"}, {453, "Sub_Cpl033_01_0712", "Npc026A"}, {454, "Sub_Cpl033_01_0713", "Npc026A"},
    {455, "Sub_Cpl033_01_0714", "Cpl001A"}, {456, "Sub_Cpl033_01_0715", "Cpl001A"}, {457, "Sub_Cpl033_01_0716", "Npc026A"},
    {458, "Sub_Cpl033_01_0717", "Npc026A"}, {459, "Sub_Cpl033_01_0720", "Cpl001A"}, {460, "Sub_Cpl033_01_0721", "Npc026A"},
    {461, "Sub_Cpl033_01_0730", "Cpl001A"}, {462, "Sub_Cpl033_01_0731", "Cpl001A"}, {510, "Sub_Npc004_03_0000", "Npc004A"},
    {511, "Sub_Npc004_03_0010", "Cpl002A"}, {512, "Sub_Npc004_03_0020", "Cpl002A"}, {513, "Sub_Npc004_03_0030", "Npc004A"},
    {514, "Sub_Npc004_03_0040", "Npc004A"}, {515, "Sub_Npc004_03_0050", "Npc004A"}, {516, "Sub_Npc004_03_0060", "Cpl002A"},
    {517, "Sub_Npc004_03_0070", "Npc004A"}, {518, "Sub_Npc004_03_0080", "Npc004A"}, {519, "Sub_Npc004_03_0090", "Cpl002A"},
    {520, "Sub_Npc004_03_0130", "Cpl002A"}, {521, "Sub_Npc004_03_0140", "Npc004A"}, {522, "Sub_Npc004_03_0150", "Npc004A"},
    {523, "Sub_Npc004_03_0160", "Npc004A"}, {524, "Sub_Npc004_03_0170", "Cpl002A"}, {525, "Sub_Npc004_03_0180", "Cpl002A"},
    {526, "Sub_Npc004_03_0190", "Cpl002A"}, {527, "Sub_Npc004_03_0200", "Cpl002A"}, {528, "Sub_Npc004_03_0201", "Cpl002A"},
    {529, "Sub_Npc004_03_0210", "Cpl014B"}, {530, "Sub_Npc004_03_0220", "Cpl002A"}, {531, "Sub_Npc004_03_0230", "Cpl002A"},
    {532, "Sub_Npc004_03_0240", "Cpl002A"}, {533, "Sub_Npc004_03_0250", "Cpl002A"}, {534, "Sub_Npc004_03_0260", "Cpl002A"},
    {535, "Sub_Npc004_03_0270", "Npc004A"}, {536, "Sub_Npc004_03_0280", "Cpl002A"}, {537, "Sub_Npc004_03_0290", "Npc004A"},
    {538, "Sub_Npc004_03_0300", "Npc004A"}, {539, "Sub_Npc004_03_0310", "Npc004A"}, {540, "Sub_Npc004_03_0320", "Cpl002A"},
    {596, "Sub_Npc006_01_0000", "Npc006A"}, {597, "Sub_Npc006_01_0010", "Npc006A"}, {598, "Sub_Npc006_01_0011", "Cpl002A"},
    {599, "Sub_Npc006_01_0020", "Cpl002A"}, {600, "Sub_Npc006_01_0030", "Npc006A"}, {601, "Sub_Npc006_01_0050", "Cpl002A"},
    {602, "Sub_Npc006_01_0060", "Npc006A"}, {603, "Sub_Npc006_01_0080", "Cpl002A"}, {604, "Sub_Npc006_01_0090", "Npc006A"},
    {605, "Sub_Npc006_01_0100", "Npc006A"}, {606, "Sub_Npc006_01_0110", "Cpl002A"}, {607, "Sub_Npc006_01_0120", "Npc006A"},
    {608, "Sub_Npc006_01_0130", "Cpl002A"}, {609, "Sub_Npc006_01_0140", "Npc006A"}, {610, "Sub_Npc006_01_0150", "Npc006A"},
    {611, "Sub_Npc006_01_0170", "Npc006A"}, {612, "Sub_Npc006_01_0171", "Cpl002A"}, {613, "Sub_Npc006_01_0172", "Cpl002A"},
    {614, "Sub_Npc006_01_0173", "Cpl002A"}, {615, "Sub_Npc006_01_0290", "Npc006A"}, {616, "Sub_Npc006_01_0300", "Npc006A"},
    {617, "Sub_Npc006_01_0320", "Cpl002A"}, {618, "Sub_Npc006_01_0321", "Cpl002A"}, {619, "Sub_Npc006_01_0322", "Cpl002A"},
    {620, "Sub_Npc006_01_0330", "Npc006A"}, {621, "Sub_Npc006_01_0331", "Npc006A"}, {622, "Sub_Npc006_01_0332", "Cpl002A"},
    {623, "Sub_Npc006_01_0333", "Npc006A"}, {624, "Sub_Npc006_01_0334", "Npc006A"}, {625, "Sub_Npc006_01_0335", "Cpl002A"},
    {626, "Sub_Npc006_01_0336", "Npc006A"}, {627, "Sub_Npc006_01_0337", "Npc006A"}, {628, "Sub_Npc006_01_0338", "Cpl002A"},
    {629, "Sub_Npc006_01_0370", "Npc006A"}, {630, "Sub_Npc006_01_0380", "Npc006A"}, {632, "Sub_Npc006_01_0400", "Npc006A"},
    {633, "Sub_Npc006_01_0410", "Npc006A"}, {634, "Sub_Npc006_01_0420", "Cpl002A"}, {635, "Sub_Npc006_01_0450", "Npc006A"},
    {636, "Sub_Npc006_01_0470", "Npc006A"}, {637, "Sub_Npc006_01_0490", "Cpl002A"}, {638, "Sub_Npc006_01_0491", "Cpl002A"},
    {639, "Sub_Npc006_01_0492", "Cpl002A"}, {692, "Sub_Npc009_01_0000", "Npc009A"}, {693, "Sub_Npc009_01_0010", "Cpl001A"},
    {694, "Sub_Npc009_01_0020", "Npc009A"}, {697, "Sub_Npc009_01_0050", "Cpl001A"}, {698, "Sub_Npc009_01_0060", "Npc009A"},
    {699, "Sub_Npc009_01_0061", "Cpl001A"}, {700, "Sub_Npc009_01_0070", "Npc009A"}, {701, "Sub_Npc009_01_0071", "Cpl001A"},
    {702, "Sub_Npc009_01_0080", "Cpl001A"}, {703, "Sub_Npc009_01_0090", "Npc009A"}, {706, "Sub_Npc009_01_0110", "Cpl001A"},
    {707, "Sub_Npc009_01_0120", "Cpl001A"}, {708, "Sub_Npc009_01_0130", "Cpl001A"}, {709, "Sub_Npc009_01_0140", "Npc009A"},
    {710, "Sub_Npc009_01_0150", "Cpl001A"}, {711, "Sub_Npc009_01_0160", "Cpl001A"}, {712, "Sub_Npc009_01_0170", "Npc009A"},
    {713, "Sub_Npc009_01_0180", "Npc009A"}, {714, "Sub_Npc009_01_0190", "Npc009A"}, {715, "Sub_Npc009_02_0000", "Cpl011A"},
    {716, "Sub_Npc009_02_0010", "Npc009A"}, {717, "Sub_Npc009_02_0011", "Npc009A"}, {718, "Sub_Npc009_02_0012", "Cpl011A"},
    {719, "Sub_Npc009_02_0020", "Npc009A"}, {720, "Sub_Npc009_02_0030", "Cpl011A"}, {721, "Sub_Npc009_02_0040", "Npc009A"},
    {722, "Sub_Npc009_02_0050", "Cpl011A"}, {723, "Sub_Npc009_02_0060", "Npc009A"}, {724, "Sub_Npc009_02_0070", "Npc009A"},
    {725, "Sub_Npc009_02_0080", "Npc009A"}, {726, "Sub_Npc009_02_0090", "Npc009A"}, {727, "Sub_Npc009_02_0100", "Npc009A"},
    {728, "Sub_Npc009_02_0110", "Cpl011A"}, {729, "Sub_Npc009_02_0120", "Cpl011A"}, {730, "Sub_Npc009_02_0130", "Npc009A"},
    {731, "Sub_Npc009_02_0140", "Npc009A"}, {732, "Sub_Npc009_02_0160", "Npc009A"}, {733, "Sub_Npc009_02_0170", "Cpl011A"},
    {734, "Sub_Npc009_02_0171", "Cpl011A"}, {735, "Sub_Npc009_02_0180", "Npc009A"}, {736, "Sub_Npc009_02_0181", "Cpl011A"},
    {737, "Sub_Npc009_02_0190", "Npc009A"}, {738, "Sub_Npc009_02_0200", "Cpl011A"}, {739, "Sub_Npc009_02_0210", "Cpl011A"},
    {740, "Sub_Npc009_02_0220", "Npc009A"}, {741, "Sub_Npc009_02_0230", "Npc009A"}, {742, "Sub_Npc009_02_0240", "Npc009A"},
    {743, "Sub_Npc009_02_0241", "Npc009A"}, {744, "Sub_Npc009_02_0250", "Cpl011A"}, {745, "Sub_Npc009_02_0260", "Npc009A"},
    {746, "Sub_Npc009_02_0270", "Cpl011A"}, {747, "Sub_Npc009_02_0280", "Npc009A"}, {748, "Sub_Npc009_02_0290", "Cpl011A"},
    {749, "Sub_Npc009_02_0300", "Cpl011A"}, {750, "Sub_Npc009_02_0310", "Cpl011A"}, {751, "Sub_Npc009_02_0320", "Cpl011A"},
    {752, "Sub_Npc009_02_0330", "Npc009A"}, {753, "Sub_Npc009_02_0340", "Npc009A"}, {768, "Sub_Npc011_01_0000", "Cpl003A"},
    {769, "Sub_Npc011_01_0010", "Npc011A"}, {770, "Sub_Npc011_01_0020", "Cpl003A"}, {771, "Sub_Npc011_01_0030", "Npc011A"},
    {772, "Sub_Npc011_01_0040", "Cpl003A"}, {773, "Sub_Npc011_01_0050", "Npc011A"}, {774, "Sub_Npc011_01_0060", "Npc011A"},
    {775, "Sub_Npc011_01_0070", "Cpl003A"}, {776, "Sub_Npc011_01_0080", "Cpl003A"}, {777, "Sub_Npc011_01_0090", "Npc011A"},
    {778, "Sub_Npc011_01_0091", "Npc011A"}, {779, "Sub_Npc011_01_0092", "Npc011A"}, {780, "Sub_Npc011_01_0100", "Cpl003A"},
    {783, "Sub_Npc011_01_0112", "Cpl003A"}, {784, "Sub_Npc011_01_0113", "Cpl003A"}, {785, "Sub_Npc011_01_0114", "Cpl003A"},
    {786, "Sub_Npc011_01_0115", "Cpl003A"}, {787, "Sub_Npc011_01_0116", "Cpl003A"}, {788, "Sub_Npc011_01_0150", "Cpl003A"},
    {789, "Sub_Npc011_01_0160", "Cpl003A"}, {790, "Sub_Npc011_01_0161", "Cpl003A"}, {791, "Sub_Npc011_01_0162", "Npc_ex19"},
    {792, "Sub_Npc011_01_0163", "Npc_ex19"}, {793, "Sub_Npc011_01_0164", "Cpl003A"}, {794, "Sub_Npc011_01_0165", "Npc_ex19"},
    {795, "Sub_Npc011_01_0170", "Npc_ex19"}, {796, "Sub_Npc011_01_0180", "Npc_ex19"}, {797, "Sub_Npc011_01_0190", "Npc_ex19"},
    {798, "Sub_Npc011_01_0200", "Cpl003A"}, {799, "Sub_Npc011_01_0210", "Cpl003A"}, {800, "Sub_Npc011_01_0220", "Cpl003A"},
    {801, "Sub_Npc011_01_0230", "Cpl003A"}, {802, "Sub_Npc011_01_0240", "Cpl003A"}, {803, "Sub_Npc011_01_0250", "Npc011A"},
    {804, "Sub_Npc014_01_0000", "Cpl001A"}, {805, "Sub_Npc014_01_0010", "Npc014A"}, {806, "Sub_Npc014_01_0020", "Npc014A"},
    {807, "Sub_Npc014_01_0030", "Cpl001A"}, {808, "Sub_Npc014_01_0040", "Npc014A"}, {809, "Sub_Npc014_01_0050", "Npc014A"},
    {810, "Sub_Npc014_01_0060", "Npc014A"}, {811, "Sub_Npc014_01_0070", "Npc014A"}, {812, "Sub_Npc014_01_0080", "Npc014A"},
    {813, "Sub_Npc014_01_0090", "Npc014A"}, {814, "Sub_Npc014_01_0100", "Npc014A"}, {815, "Sub_Npc014_01_0110", "Cpl001A"},
    {816, "Sub_Npc014_01_0120", "Npc014A"}, {817, "Sub_Npc014_01_0130", "Cpl001A"}, {818, "Sub_Npc014_01_0140", "Npc014A"},
    {819, "Sub_Npc014_01_0150", "Npc014A"}, {820, "Sub_Npc014_01_0160", "Cpl001A"}, {821, "Sub_Npc014_01_0170", "Npc014A"},
    {822, "Sub_Npc014_01_0180", "Npc014A"}, {823, "Sub_Npc014_01_0200", "Cpl001A"}, {824, "Sub_Npc014_01_0210", "Cpl001A"},
    {825, "Sub_Npc014_01_0241", "Cpl001A"}, {826, "Sub_Npc014_01_0242", "Cpl001A"}, {827, "Sub_Npc014_01_0243", "Cpl001A"},
    {828, "Sub_Npc014_01_0250", "Npc014A"}, {829, "Sub_Npc014_01_0260", "Npc014A"}, {830, "Sub_Npc014_01_0270", "Npc014A"},
    {831, "Sub_Npc014_01_0280", "Npc014A"}, {832, "Sub_Npc014_01_0290", "Cpl001A"}, {833, "Sub_Npc014_01_0300", "Npc014A"},
    {834, "Sub_Npc016_01_0000", "Cpl011A"}, {835, "Sub_Npc016_01_0000A", "Cpl001A"}, {836, "Sub_Npc016_01_0010", "Cpl001A"},
    {837, "Sub_Npc016_01_0011", "Cpl011A"}, {838, "Sub_Npc016_01_0012", "Cpl001A"}, {839, "Sub_Npc016_01_0020", "Cpl001A"},
    {840, "Sub_Npc016_01_0030", "Cpl011A"}, {841, "Sub_Npc016_01_0031", "Cpl011A"}, {842, "Sub_Npc016_01_0032", "Cpl001A"},
    {843, "Sub_Npc016_01_0033", "Cpl001A"}, {844, "Sub_Npc016_01_0040", "Cpl001A"}, {845, "Sub_Npc016_01_0050", "Cpl001A"},
    {846, "Sub_Npc016_01_0051", "Cpl001A"}, {847, "Sub_Npc016_01_0060", "Npc012A"}, {848, "Sub_Npc016_01_0070", "Cpl001A"},
    {849, "Sub_Npc016_01_0071", "Nar001"}, {850, "Sub_Npc016_01_0072", "Nar001"}, {851, "Sub_Npc016_01_0073", "Nar001"},
    {852, "Sub_Npc016_01_0074", "Nar001"}, {853, "Sub_Npc016_01_0075", "Nar001"}, {854, "Sub_Npc016_01_0080", "Cpl011A"},
    {855, "Sub_Npc016_01_0090", "Npc016A"}, {856, "Sub_Npc016_01_0091", "Cpl001A"}, {857, "Sub_Npc016_01_0092", "Cpl001A"},
    {859, "Sub_Npc016_01_0094", "Npc016A"}, {860, "Sub_Npc016_01_0095", "Cpl006A"}, {861, "Sub_Npc016_01_0096", "Cpl002A"},
    {862, "Sub_Npc016_01_0097", "Cpl001A"}, {863, "Sub_Npc016_01_0098", "Cpl002A"}, {864, "Sub_Npc016_01_0099", "Cpl006A"},
    {865, "Sub_Npc016_01_0099A", "Cpl006A"}, {866, "Sub_Npc016_01_0099B", "Cpl002A"}, {867, "Sub_Npc016_01_0099C", "Npc016A"},
    {868, "Sub_Npc016_01_0099D", "Cpl011A"}, {869, "Sub_Npc016_01_0099E", "Npc016A"}, {870, "Sub_Npc016_01_0099F", "Npc016A"},
    {871, "Sub_Npc016_01_0099G", "Cpl006A"}, {872, "Sub_Npc016_01_0100", "Cpl011A"}, {873, "Sub_Npc016_01_0101", "Npc016A"},
    {874, "Sub_Npc016_01_0102", "Cpl011A"}, {875, "Sub_Npc016_01_0103", "Npc016A"}, {876, "Sub_Npc016_01_0104", "Npc016A"},
    {877, "Sub_Npc016_01_0105", "Cpl002A"}, {878, "Sub_Npc016_01_0120", "Cpl011A"}, {879, "Sub_Npc016_01_0121", "Npc016A"},
    {880, "Sub_Npc016_01_0130", "Npc016A"}, {881, "Sub_Npc016_01_0140", "Cpl001A"}, {882, "Sub_Npc016_01_0150", "Cpl011A"},
    {883, "Sub_Npc016_01_0160", "Cpl001A"}, {884, "Sub_Npc016_01_0161", "Cpl001A"}, {885, "Sub_Npc016_01_0162", "Cpl002A"},
    {886, "Sub_Npc016_01_0163", "Cpl001A"}, {887, "Sub_Npc016_01_0164", "Cpl001A"}, {888, "Sub_Npc016_01_0165A01", "Cpl001A"},
    {889, "Sub_Npc016_01_0165A02", "Npc016A"}, {890, "Sub_Npc016_01_0165A03", "Cpl002A"}, {891, "Sub_Npc016_01_0165A04", "Cpl006A"},
    {892, "Sub_Npc016_01_0165A05", "Cpl011A"}, {893, "Sub_Npc016_01_0165A06", "Npc012A"}, {894, "Sub_Npc016_01_0165A07", "Cpl001A"},
    {895, "Sub_Npc016_01_0165A08", "Cpl001A"}, {896, "Sub_Npc016_01_0170", "Cpl001A"}, {897, "Sub_Npc016_01_0171", "Cpl001A"},
    {898, "Sub_Npc016_01_0172", "Cpl001A"}, {899, "Sub_Npc016_01_0173", "Cpl001A"}, {900, "Sub_Npc016_01_0174", "Cpl001A"},
    {901, "Sub_Npc016_01_0175", "Cpl001A"}, {902, "Sub_Npc016_01_0176", "Cpl001A"}, {903, "Sub_Npc016_01_0177", "Cpl001A"},
    {904, "Sub_Npc016_01_0178", "Cpl001A"}, {905, "Sub_Npc016_01_0179", "Cpl001A"}, {906, "Sub_Npc016_01_0180", "Cpl001A"},
    {907, "Sub_Npc016_01_0181", "Cpl001A"}, {908, "Sub_Npc016_01_0182", "Cpl001A"}, {909, "Sub_Npc016_01_0190", "Npc016A"},
    {910, "Sub_Npc016_01_0200", "Cpl001A"}, {911, "Sub_Npc016_01_0201", "Cpl001A"}, {912, "Sub_Npc016_01_0210", "Npc016A"},
    {969, "Sub_Npc017_01_0000", "Npc017A"}, {970, "Sub_Npc017_01_0010", "Cpl002A"}, {971, "Sub_Npc017_01_0020", "Npc017A"},
    {972, "Sub_Npc017_01_0030", "Npc017A"}, {973, "Sub_Npc017_01_0040", "Cpl002A"}, {974, "Sub_Npc017_01_0050", "Npc017A"},
    {975, "Sub_Npc017_01_0060", "Npc017A"}, {976, "Sub_Npc017_01_0070", "Npc017A"}, {977, "Sub_Npc017_01_0080", "Cpl002A"},
    {978, "Sub_Npc017_01_0090", "Npc017A"}, {979, "Sub_Npc017_01_0130", "Npc017A"}, {980, "Sub_Npc017_01_0140", "Npc017A"},
    {981, "Sub_Npc017_01_0150", "Npc017A"}, {982, "Sub_Npc017_01_0151", "Npc017A"}, {983, "Sub_Npc017_01_0160", "Npc017A"},
    {984, "Sub_Npc017_01_0170", "Npc017A"}, {985, "Sub_Npc017_01_0210", "Npc017A"}, {986, "Sub_Npc017_01_0220", "Npc017A"},
    {987, "Sub_Npc017_01_0230", "Npc017A"}, {988, "Sub_Npc017_01_0270", "Npc017A"}, {989, "Sub_Npc017_01_0280", "Npc017A"},
    {990, "Sub_Npc017_01_0290", "Cpl002A"}, {991, "Sub_Npc017_01_0310", "Npc017A"}, {992, "Sub_Npc026_01_0001", "Cpl001A"},
    {993, "Sub_Npc026_01_009A0", "Npc026A"}, {994, "Sub_Npc026_01_009A1", "Npc026A"}, {995, "Sub_Npc026_01_009A2", "Cpl001A"},
    {996, "Sub_Npc026_01_009A3", "Npc026A"}, {997, "Sub_Npc026_01_009A4", "Npc026A"}, {998, "Sub_Npc026_01_009A5", "Npc026A"},
    {1001, "Sub_Npc026_01_009B0", "Npc026A"}, {1002, "Sub_Npc026_01_009B1", "Npc026A"}, {1003, "Sub_Npc026_01_009B2", "Npc026A"},
    {1004, "Sub_Npc026_01_009B3", "Npc026A"}, {1005, "Sub_Npc026_01_009B4", "Npc026A"}, {1006, "Sub_Npc026_01_009B5", "Cpl002A"},
    {1007, "Sub_Npc026_01_009B6", "Cpl001A"}, {1008, "Sub_Npc026_01_009B7", "Cpl002A"}, {1009, "Sub_Npc026_01_009B8", "Cpl002A"},
    {1010, "Sub_Npc026_01_009C0", "Cpl001A"}, {1011, "Sub_Npc026_01_009C1", "Cpl001A"}, {1012, "Sub_Npc026_01_009C3", "Npc026A"},
    {1013, "Sub_Npc026_01_009C4", "Npc026A"}, {1014, "Sub_Npc026_01_0010", "Cpl002A"}, {1015, "Sub_Npc026_01_0021", "Npc026A"},
    {1016, "Sub_Npc026_01_0031", "Cpl001A"}, {1017, "Sub_Npc026_01_0040", "Npc026A"}, {1018, "Sub_Npc026_01_0050", "Cpl001A"},
    {1019, "Sub_Npc026_01_0060", "Npc026A"}, {1020, "Sub_Npc026_01_0070", "Cpl001A"}, {1021, "Sub_Npc026_01_0080", "Npc026A"},
    {1022, "Sub_Npc026_01_0250", "Cpl001A"}, {1023, "Sub_Npc026_01_0251", "Cpl001A"}, {1024, "Sub_Npc026_01_0252", "Cpl002A"},
    {1025, "Sub_Npc026_05_0000", "Npc026A"}, {1026, "Sub_Npc026_05_0001", "Cpl001A"}, {1027, "Sub_Npc026_05_0010", "Npc026A"},
    {1028, "Sub_Npc026_05_0020", "Npc026A"}, {1029, "Sub_Npc026_05_0021", "Cpl001A"}, {1030, "Sub_Npc026_05_0022", "Npc026A"},
    {1031, "Sub_Npc026_05_0030", "Cpl001A"}, {1032, "Sub_Npc026_05_0040", "Npc026A"}, {1033, "Sub_Npc026_05_0040A01", "Cpl001A"},
    {1034, "Sub_Npc026_05_0040A02", "Cpl001A"}, {1035, "Sub_Npc026_05_0040A03", "Cpl001A"}, {1036, "Sub_Npc026_05_0040A04", "Cpl002A"},
    {1037, "Sub_Npc026_05_0040A05", "Cpl001A"}, {1038, "Sub_Npc026_05_0040A06", "Cpl001A"}, {1039, "Sub_Npc026_05_0040A07", "Cpl001A"},
    {1040, "Sub_Npc026_05_0040A08", "Cpl001A"}, {1041, "Sub_Npc026_05_0040A09", "Cpl001A"}, {1042, "Sub_Npc026_05_0040A10", "Cpl001A"},
    {1043, "Sub_Npc026_05_0050", "Npc026A"}, {1044, "Sub_Npc026_05_0051", "Npc026A"}, {1045, "Sub_Npc026_05_0052", "Cpl002A"},
    {1046, "Sub_Npc026_05_0055", "Cpl001A"}, {1047, "Sub_Npc026_05_0056", "Cpl002A"}, {1048, "Sub_Npc026_05_0057", "Cpl001A"},
    {1049, "Sub_Npc026_05_0058", "Cpl002A"}, {1050, "Sub_Npc026_05_0060", "Cpl001A"}, {1051, "Sub_Npc026_05_0070", "Npc026A"},
    {1052, "Sub_Npc026_05_0080", "Cpl001A"}, {1053, "Sub_Npc026_05_0090", "Npc026A"}, {1054, "Sub_Npc026_05_0100", "Npc026A"},
    {1055, "Sub_Npc026_05_0110", "Cpl001A"}, {1056, "Sub_Npc026_05_0111", "Npc026A"}, {1057, "Sub_Npc026_05_0120", "Cpl001A"},
    {1058, "Sub_Npc026_05_0130", "Npc026A"}, {1059, "Sub_Npc026_05_0140", "Cpl001A"}, {1060, "Sub_Npc026_05_0150", "Npc026A"},
    {1061, "Sub_Npc026_05_0160", "Npc026A"}, {1062, "Sub_Npc026_05_0170", "Npc026A"}, {1063, "Sub_Npc026_05_0180", "Cpl001A"},
    {1064, "Sub_Npc026_05_0190", "Cpl001A"}, {1065, "Sub_Npc026_05_0200", "Npc026A"}, {1066, "Sub_Npc026_05_0210", "Npc026A"},
    {1067, "Sub_Npc026_05_0220", "Cpl001A"}, {1068, "Sub_Npc026_05_0230", "Npc026A"}, {1069, "Sub_Npc026_05_0240", "Npc026A"},
    {1070, "Sub_Npc026_05_0250", "Npc026A"}, {1071, "Sub_Npc026_05_0270", "Cpl001A"}, {1072, "Sub_Npc026_05_0290", "Npc026A"},
    {1073, "Sub_Npc026_05_0310", "Cpl001A"}, {1074, "Sub_Npc026_05_0320", "Npc026A"}, {1075, "Sub_Npc026_05_0330", "Npc026A"},
    {1076, "Sub_Npc026_05_0350", "Cpl002A"}, {1077, "Sub_Npc026_05_0360", "Cpl002A"}, {1078, "Sub_Npc026_05_0380", "Cpl002A"},
    {1079, "Sub_Npc026_05_0390", "Cpl002A"}, {1080, "Sub_Npc026_05_0400", "Cpl002A"}, {1081, "Sub_Npc026_05_0420", "Cpl002A"},
    {1082, "Sub_Npc026_05_0430", "Npc026A"}, {1083, "Sub_Npc026_05_0440", "Cpl002A"}, {1084, "Sub_Npc026_05_0450", "Cpl002A"},
    {1085, "Sub_Npc026_05_0460", "Cpl002A"}, {1086, "Sub_Npc026_05_0470", "Npc026A"}, {1087, "Sub_Npc026_05_0480", "Npc026A"},
    {1088, "Sub_Npc026_05_0490", "Cpl001A"}, {1089, "Sub_Npc026_05_0500", "Cpl002A"}, {1090, "Sub_Npc031_01_0000", "Nar001"},
    {1091, "Sub_Npc031_01_0010", "Nar001"}, {1092, "Sub_Npc031_01_0021A01", "Npc026A"}, {1093, "Sub_Npc031_01_0021A02", "Cpl002A"},
    {1094, "Sub_Npc031_01_0021A03", "Npc026A"}, {1095, "Sub_Npc031_01_0021A04", "Cpl002A"}, {1096, "Sub_Npc031_01_0021A05", "Npc026A"},
    {1097, "Sub_Npc031_01_0021A06", "Cpl002A"}, {1098, "Sub_Npc031_01_0030", "Cpl002A"}, {1099, "Sub_Npc031_01_0040", "Cpl002A"},
    {1100, "Sub_Npc031_01_0050", "Npc007A"}, {1101, "Sub_Npc031_01_0060", "Cpl002A"}, {1102, "Sub_Npc031_01_0070", "Cpl002A"},
    {1103, "Sub_Npc031_01_0080", "Npc007A"}, {1104, "Sub_Npc031_01_0090", "Cpl002A"}, {1105, "Sub_Npc031_01_0100", "Npc007A"},
    {1106, "Sub_Npc031_01_0110", "Npc007A"}, {1107, "Sub_Npc031_01_0120", "Npc007A"}, {1108, "Sub_Npc031_01_0130", "Cpl002A"},
    {1109, "Sub_Npc031_01_0140", "Npc007A"}, {1110, "Sub_Npc031_01_0150", "Npc007A"}, {1111, "Sub_Npc031_01_0160", "Cpl002A"},
    {1112, "Sub_Npc031_01_0170", "Npc007A"}, {1113, "Sub_Npc031_01_0180", "Npc007A"}, {1114, "Sub_Npc031_01_0190", "Npc007A"},
    {1115, "Sub_Npc031_01_0200", "Npc007A"}, {1116, "Sub_Npc031_01_0210", "Npc007A"}, {1117, "Sub_Npc031_01_0220", "Cpl002A"},
    {1118, "Sub_Npc031_01_0230", "Cpl002A"}, {1119, "Sub_Npc031_01_0240", "Npc007A"}, {1120, "Sub_Npc031_01_0250", "Npc007A"},
    {1121, "Sub_Npc031_01_0260", "Npc_ex70"}, {1122, "Sub_Npc031_01_0270", "Npc_ex71"}, {1123, "Sub_Npc031_01_0280", "Npc_ex72"},
    {1124, "Sub_Npc031_01_0290", "Cpl002A"}, {1125, "Sub_Npc031_01_0300", "Cpl002A"}, {1126, "Sub_Npc031_01_0310", "Npc_ex70"},
    {1127, "Sub_Npc031_01_0320", "Npc_ex71"}, {1128, "Sub_Npc031_01_0330", "Npc_ex72"}, {1129, "Sub_Npc031_01_0340", "Npc_ex70"},
    {1130, "Sub_Npc031_01_0350", "Npc_ex71"}, {1131, "Sub_Npc031_01_0360", "Cpl002A"}, {1132, "Sub_Npc031_01_0370", "Cpl002A"},
    {1133, "Sub_Npc031_01_0380", "Npc_ex70"}, {1134, "Sub_Npc031_01_0390", "Cpl002A"}, {1135, "Sub_Npc031_01_0400", "Npc_ex71"},
    {1136, "Sub_Npc031_01_0410", "Npc_ex70"}, {1137, "Sub_Npc031_01_0420", "Npc_ex70"}, {1138, "Sub_Npc031_01_0430", "Cpl002A"},
    {1139, "Sub_Npc031_01_0440", "Cpl002A"}, {1140, "Sub_Npc031_01_0450", "Npc_ex70"}, {1141, "Sub_Npc031_01_0460", "Npc_ex70"},
    {1142, "Sub_Npc031_01_0470", "Cpl002A"}, {1143, "Sub_Npc031_01_0480", "Cpl002A"}, {1144, "Sub_Npc031_01_0490", "Npc_ex71"},
    {1145, "Sub_Npc031_01_0500", "Npc_ex70"}, {1146, "Sub_Npc031_01_0510", "Npc_ex71"}, {1147, "Sub_Npc031_01_0520", "Npc_ex71"},
    {1148, "Sub_Npc031_01_0530", "Cpl002A"}, {1149, "Sub_Npc031_01_0540", "Npc_ex71"}, {1150, "Sub_Npc031_01_0550", "Npc031A"},
    {1151, "Sub_Npc031_01_0560", "Cpl002A"}, {1152, "Sub_Npc031_01_0570", "Cpl002A"}, {1153, "Sub_Npc031_01_0580", "Npc031A"},
    {1154, "Sub_Npc031_01_0590", "Npc031A"}, {1155, "Sub_Npc031_01_0600", "Npc_ex71"}, {1156, "Sub_Npc031_01_0610", "Npc_ex71"},
    {1157, "Sub_Npc031_01_0620", "Npc031A"}, {1158, "Sub_Npc031_01_0630", "Npc_ex71"}, {1159, "Sub_Npc031_01_0640", "Npc031A"},
    {1160, "Sub_Npc031_01_0650", "Npc031A"}, {1161, "Sub_Npc031_01_0660", "Cpl002A"}, {1162, "Sub_Npc031_01_0670", "Npc031A"},
    {1163, "Sub_Npc031_01_0680", "Npc031A"}, {1164, "Sub_Npc031_01_0690", "Cpl002A"}, {1165, "Sub_Npc031_01_0700", "Npc031A"},
    {1166, "Sub_Npc031_01_0710", "Cpl002A"}, {1167, "Sub_Npc031_01_0720", "Npc031A"}, {1168, "Sub_Npc031_01_0730", "Npc031A"},
    {1169, "Sub_Npc031_01_0740", "Cpl002A"}, {1170, "Sub_Npc031_01_0750", "Cpl002A"}, {1171, "Sub_Npc031_01_0760", "Cpl002A"},
    {1172, "Sub_Npc031_01_0770", "Npc007A"}, {1173, "Sub_Npc031_01_0780", "Cpl002A"}, {1174, "Sub_Npc031_01_0790", "Npc031A"},
    {1175, "Sub_Npc031_01_0800", "Cpl002A"}, {1176, "Sub_Npc031_01_0810", "Npc031A"}, {1177, "Sub_Npc031_01_0820", "Npc031A"},
    {1178, "Sub_Npc031_01_0830", "Cpl002A"}, {1179, "Sub_Npc031_01_0840", "Npc031A"}, {1180, "Sub_Npc031_01_0850", "Npc031A"},
    {1181, "Sub_Npc031_01_0860", "Cpl002A"}, {1182, "Sub_Npc031_01_0870", "Npc031A"}, {1183, "Sub_Npc031_01_0880", "Cpl002A"},
    {1184, "Sub_Npc031_01_0890", "Npc007A"}, {1185, "Sub_Npc031_01_0900", "Npc007A"}, {1186, "Sub_Npc031_01_0910", "Cpl002A"},
    {1187, "Sub_Npc031_01_0920", "Npc031A"}, {1188, "Sub_Npc031_01_0930", "Cpl002A"}, {1189, "Sub_Npc031_01_0940", "Cpl002A"},
    {1190, "Sub_Npc031_01_0950", "Npc031A"}, {1191, "Sub_Npc031_01_0960", "Npc031A"}, {1192, "Sub_Npc031_01_0970", "Npc031A"},
    {1193, "Sub_Npc031_01_0980", "Cpl002A"}, {1194, "Sub_Npc031_01_0990", "Npc031A"}, {1195, "Sub_Npc031_01_1000", "Npc031A"},
    {1196, "Sub_Npc031_01_1010", "Npc031A"}, {1197, "Sub_Npc031_01_1020", "Npc007A"}, {1198, "Sub_Npc031_01_1030", "Cpl002A"},
    {1199, "Sub_Npc031_01_1040", "Npc007A"}, {1201, "Sub_Npc031_01_1050", "Npc031A"}, {1202, "Sub_Npc031_01_1051", "Cpl006A"},
    {1203, "Sub_Npc031_01_1052", "Cpl006A"}, {1204, "Sub_Npc031_01_1053", "Cpl002A"}, {1205, "Sub_Npc031_01_1054", "Cpl002A"},
    {1206, "Sub_Npc031_02_0010", "Npc007A"}, {1207, "Sub_Npc031_02_0020", "Cpl001A"}, {1208, "Sub_Npc031_02_0030", "Npc031A"},
    {1209, "Sub_Npc031_02_0040", "Npc031A"}, {1210, "Sub_Npc031_02_0050", "Cpl001A"}, {1211, "Sub_Npc031_02_0060", "Npc031A"},
    {1212, "Sub_Npc031_02_0070", "Cpl001A"}, {1213, "Sub_Npc031_02_0080", "Npc031A"}, {1214, "Sub_Npc031_02_0090", "Npc031A"},
    {1215, "Sub_Npc031_02_0100", "Npc031A"}, {1216, "Sub_Npc031_02_0110", "Cpl001A"}, {1217, "Sub_Npc031_02_0120", "Npc031A"},
    {1218, "Sub_Npc031_02_0130", "Npc031A"}, {1219, "Sub_Npc031_02_0140", "Cpl001A"}, {1224, "Sub_Npc031_02_0190", "Npc007A"},
    {1225, "Sub_Npc031_02_0200", "Cpl001A"}, {1226, "Sub_Npc031_02_0210", "Cpl001A"}, {1227, "Sub_Npc031_02_0220", "Cpl001A"},
    {1228, "Sub_Npc031_02_0230", "Cpl001A"}, {1231, "Sub_Npc031_02_0260", "Npc031A"}, {1232, "Sub_Npc031_02_0270", "Cpl001A"},
    {1233, "Sub_Npc031_02_0280", "Npc031A"}, {1234, "Sub_Npc031_02_0290", "Npc031A"}, {1235, "Sub_Npc031_02_0300", "Npc031A"},
    {1236, "Sub_Npc031_02_0310", "Cpl001A"}, {1237, "Sub_Npc031_02_0320", "Cpl010A"}, {1238, "Sub_Npc031_02_0330", "Cpl001A"},
    {1239, "Sub_Npc031_02_0340", "Cpl008A"}, {1240, "Sub_Npc031_02_0350", "Cpl001A"}, {1241, "Sub_Npc031_02_0360", "Cpl001A"},
    {1242, "Sub_Npc031_02_0370", "Cpl008A"}, {1243, "Sub_Npc031_02_0380", "Cpl008A"}, {1244, "Sub_Npc031_02_0390", "Cpl001A"},
    {1245, "Sub_Npc031_02_0400", "Cpl008A"}, {1246, "Sub_Npc031_02_0410", "Cpl008A"}, {1247, "Sub_Npc031_02_0420", "Cpl008A"},
    {1248, "Sub_Npc031_02_0430", "Cpl001A"}, {1249, "Sub_Npc031_02_0440", "Cpl001A"}, {1250, "Sub_Npc031_02_0450", "Cpl008A"},
    {1251, "Sub_Npc031_02_0460", "Cpl008A"}, {1252, "Sub_Npc031_02_0470", "Cpl008A"}, {1253, "Sub_Npc031_02_0480", "Cpl001A"},
    {1254, "Sub_Npc031_02_0490", "Cpl008A"}, {1255, "Sub_Npc031_02_0500", "Cpl008A"}, {1256, "Sub_Npc031_02_0510", "Cpl008A"},
    {1257, "Sub_Npc031_02_0520", "Cpl008A"}, {1258, "Sub_Npc031_02_0530", "Cpl010A"}, {1259, "Sub_Npc031_02_0540", "Cpl008A"},
    {1260, "Sub_Npc031_02_0550", "Cpl008A"}, {1261, "Sub_Npc031_02_0560", "Cpl001A"}, {1262, "Sub_Npc031_02_0570", "Cpl001A"},
    {1263, "Sub_Npc031_02_0580", "Cpl008A"}, {1264, "Sub_Npc031_02_0590", "Cpl008A"}, {1265, "Sub_Npc031_02_0600", "Cpl008A"},
    {1266, "Sub_Npc031_02_0610", "Cpl008A"}, {1267, "Sub_Npc031_02_0620", "Cpl001A"}, {1268, "Sub_Npc031_02_0630", "Cpl010A"},
    {1269, "Sub_Npc031_02_0640", "Cpl010A"}, {1270, "Sub_Npc031_02_0650", "Cpl008A"}, {1271, "Sub_Npc031_02_0660", "Npc031A"},
    {1272, "Sub_Npc031_02_0670", "Cpl001A"}, {1273, "Sub_Npc031_02_0680", "Cpl001A"}, {1274, "Sub_Npc031_02_0690", "Npc031A"},
    {1275, "Sub_Npc031_02_0700", "Npc031A"}, {1276, "Sub_Npc031_02_0710", "Npc031A"}, {1277, "Sub_Npc031_02_0720", "Cpl001A"},
    {1278, "Sub_Npc031_02_0730", "Npc031A"}, {1282, "Sub_Npc031_03_0000", "Cpl002A"}, {1283, "Sub_Npc031_03_0010", "Cpl002A"},
    {1284, "Sub_Npc031_03_0020", "Cpl002A"}, {1285, "Sub_Npc031_03_0030", "Npc031A"}, {1286, "Sub_Npc031_03_0040", "Cpl002A"},
    {1287, "Sub_Npc031_03_0050", "Npc031A"}, {1288, "Sub_Npc031_03_0060", "Npc031A"}, {1289, "Sub_Npc031_03_0070", "Cpl002A"},
    {1290, "Sub_Npc031_03_0080", "Npc031A"}, {1291, "Sub_Npc031_03_0090", "Cpl002A"}, {1292, "Sub_Npc031_03_0100", "Npc031A"},
    {1293, "Sub_Npc031_03_0110", "Npc031A"}, {1294, "Sub_Npc031_03_0120", "Npc031A"}, {1295, "Sub_Npc031_03_0130", "Cpl002A"},
    {1296, "Sub_Npc031_03_0140", "Npc031A"}, {1297, "Sub_Npc031_03_0150", "Cpl002A"}, {1298, "Sub_Npc031_03_0160", "Cpl002A"},
    {1299, "Sub_Npc031_03_0170", "Npc031A"}, {1300, "Sub_Npc031_03_0180", "Npc031A"}, {1301, "Sub_Npc031_03_0190", "Cpl002A"},
    {1302, "Sub_Npc031_03_0200", "Npc031A"}, {1303, "Sub_Npc031_03_0210", "Npc031A"}, {1304, "Sub_Npc031_03_0220", "Cpl002A"},
    {1305, "Sub_Npc031_03_0230", "Npc031A"}, {1306, "Sub_Npc031_03_0240", "Cpl002A"}, {1307, "Sub_Npc031_03_0250", "Npc031A"},
    {1308, "Sub_Npc031_03_0260", "Cpl002A"}, {1309, "Sub_Npc031_03_0270", "Npc031A"}, {1310, "Sub_Npc031_03_0280", "Npc031A"},
    {1311, "Sub_Npc031_03_0290", "Cpl002A"}, {1312, "Sub_Npc031_03_0300", "Cpl002A"}, {1313, "Sub_Npc031_03_0310", "Cpl002A"},
    {1314, "Sub_Npc031_03_0320", "Cpl002A"}, {1315, "Sub_Npc031_03_0330", "Cpl002A"}, {1316, "Sub_Npc031_03_0340", "Npc_ex29"},
    {1317, "Sub_Npc031_03_0350", "Npc_ex29"}, {1318, "Sub_Npc031_03_0360", "Cpl002A"}, {1319, "Sub_Npc031_03_0370", "Cpl014A"},
    {1320, "Sub_Npc031_03_0380", "Cpl002A"}, {1321, "Sub_Npc031_03_0390", "Cpl014A"}, {1322, "Sub_Npc031_03_0400", "Cpl002A"},
    {1323, "Sub_Npc031_03_0410", "Cpl014A"}, {1324, "Sub_Npc031_03_0420", "Cpl002A"}, {1325, "Sub_Npc031_03_0430", "Cpl002A"},
    {1326, "Sub_Npc031_03_0440", "Cpl002A"}, {1327, "Sub_Npc031_03_0450", "Cpl014A"}, {1328, "Sub_Npc031_03_0460", "Cpl002A"},
    {1329, "Sub_Npc031_03_0470", "Cpl002A"}, {1330, "Sub_Npc031_03_0480", "Cpl002A"}, {1331, "Sub_Npc031_03_0490", "Cpl002A"},
    {1332, "Sub_Npc031_03_0500", "Cpl002A"}, {1333, "Sub_Npc031_03_0510", "Npc_ex29"}, {1334, "Sub_Npc031_03_0520", "Npc_ex29"},
    {1335, "Sub_Npc031_03_0530", "Cpl002A"}, {1336, "Sub_Npc031_03_0540", "Npc031A"}, {1337, "Sub_Npc031_03_0550", "Cpl002A"},
    {1338, "Sub_Npc031_03_0560", "Npc031A"}, {1339, "Sub_Npc031_03_0570", "Cpl002A"}, {1340, "Sub_Npc031_03_0580", "Cpl007A"},
    {1341, "Sub_Npc031_03_0590", "Npc031A"}, {1342, "Sub_Npc031_03_0600", "Cpl002A"}, {1343, "Sub_Npc031_03_0610", "Npc_ex29"},
    {1344, "Sub_Npc031_03_0620", "Cpl002A"}, {1345, "Sub_Npc031_03_0630", "Npc031A"}, {1346, "Sub_Npc031_03_0640", "Npc031A"},
    {1347, "Sub_Npc031_03_0650", "Npc031A"}, {1348, "Sub_Npc031_03_0660", "Npc031A"}, {1349, "Sub_Npc031_03_0670", "Npc031A"},
    {1350, "Sub_Npc031_03_0680", "Cpl002A"}, {1351, "Sub_Npc031_03_0690", "Npc031A"}, {1352, "Sub_Npc031_03_0700", "Npc031A"},
    {1353, "Sub_Npc031_03_0710", "Npc031A"}, {1354, "Sub_Npc031_03_0720", "Npc_ex29"}, {1355, "Sub_Npc031_03_0730", "Npc031A"},
    {1356, "Sub_Npc031_03_0740", "Cpl002A"}, {1357, "Sub_Npc031_03_0750", "Npc031A"}, {1358, "Sub_Npc031_03_0760", "Npc_ex29"},
    {1359, "Sub_Npc031_03_0770", "Npc_ex29"}, {1360, "Sub_Npc031_03_0780", "Cpl002A"}, {1361, "Sub_Npc031_03_0790", "Npc031A"},
    {1362, "Sub_Npc031_03_0800", "Npc031A"}, {1363, "Sub_Npc031_03_0810", "Cpl002A"}, {1364, "Sub_Npc031_03_0820", "Npc031A"},
    {1365, "Sub_Npc031_03_0830", "Cpl002A"}, {1366, "Sub_Npc031_03_0840", "Cpl002A"}, {1367, "Sub_Npc031_03_0850", "Npc031A"},
    {1368, "Sub_Npc043_01_01_0010", "Cpl001A"}, {1369, "Sub_Npc043_01_01_0020", "Npc043A"}, {1370, "Sub_Npc043_01_01_0040", "Cpl001A"},
    {1371, "Sub_Npc043_01_01_0050", "Npc043A"}, {1372, "Sub_Npc043_01_01_0070", "Cpl001A"}, {1373, "Sub_Npc043_01_01_0080", "Npc043A"},
    {1374, "Sub_Npc043_01_01_0090", "Npc043A"}, {1375, "Sub_Npc043_01_01_0100", "Npc043A"}, {1376, "Sub_Npc043_01_01_0110", "Cpl001A"},
    {1377, "Sub_Npc043_01_01_0120", "Npc043A"}, {1378, "Sub_Npc043_01_01_0130", "Npc043A"}, {1379, "Sub_Npc043_01_01_0150", "Cpl001A"},
    {1380, "Sub_Npc043_01_01_0160", "Npc043A"}, {1381, "Sub_Npc043_01_01_0170", "Npc043A"}, {1382, "Sub_Npc043_01_01_0180", "Cpl001A"},
    {1383, "Sub_Npc043_01_01_0190", "Npc043A"}, {1384, "Sub_Npc043_01_01_0210", "Cpl001A"}, {1385, "Sub_Npc043_01_01_0220", "Cpl001A"},
    {1386, "Sub_Npc043_01_01_0230", "Npc043A"}, {1387, "Sub_Npc043_01_01_0240", "Npc043A"}, {1388, "Sub_Npc043_01_01_0290", "Npc043A"},
    {1389, "Sub_Npc043_01_01_0300", "Npc043A"}, {1390, "Sub_Npc043_01_01_0340", "Npc043A"}, {1391, "Sub_Npc043_01_01_0350", "Npc043A"},
    {1392, "Sub_Npc043_01_01_0360", "Npc043A"}, {1393, "Sub_Npc043_01_01_0370", "Npc009A"}, {1394, "Sub_Npc043_01_01_0380", "Npc043A"},
    {1395, "Sub_Npc043_01_01_0420", "Npc043A"}, {1396, "Sub_Npc043_01_01_0430", "Npc043A"}, {1397, "Sub_Npc043_01_01_0440", "Npc043A"},
    {1398, "Sub_Npc043_01_01_0480", "Npc043A"}, {1399, "Sub_Npc043_01_01_0490", "Npc043A"}, {1400, "Sub_Npc043_01_01_0500", "Npc043A"},
    {1401, "Sub_Npc043_01_01_0510", "Npc043A"}, {1402, "Sub_Npc043_01_01_0520", "Npc009A"}, {1403, "Sub_Npc043_01_01_0530", "Npc043A"},
    {1404, "Sub_Npc043_01_01_0570", "Cpl001A"}, {1405, "Sub_Npc043_01_01_0580", "Npc043A"}, {1406, "Sub_Npc043_01_01_0590", "Cpl001A"},
    {1407, "Sub_Npc043_01_01_0600", "Cpl001A"}, {1408, "Sub_Npc043_01_01_0610", "Npc009A"}, {1409, "Sub_Npc043_01_01_0620", "Npc043A"},
    {1410, "Sub_Npc043_01_01_0630", "Npc009A"}, {1411, "Sub_Npc043_01_01_0640", "Npc043A"}, {1412, "Sub_Npc043_01_01_0650", "Npc043A"},
    {1413, "Sub_Npc043_01_01_0660", "Npc043A"}, {1414, "Sub_Npc043_01_01_0670", "Npc043A"}, {1415, "Sub_Npc043_01_01_0680", "Npc043A"},
    {1416, "Sub_Npc043_01_01_0690", "Npc009A"}, {1417, "Sub_Npc043_01_01_0700", "Npc043A"}, {1418, "Sub_Npc043_01_01_0710", "Npc043A"},
    {1419, "Sub_Npc043_01_01_0720", "Npc009A"}, {1420, "Sub_Npc043_01_01_0730", "Npc009A"}, {1421, "Sub_Npc043_01_01_0740", "Npc043A"},
    {1422, "Sub_Npc043_01_01_0750", "Npc043A"}, {1423, "Sub_Npc043_01_01_0760", "Npc043A"}, {1424, "Sub_Npc043_01_01_0770", "Cpl001A"},
    {1425, "Sub_Npc043_01_01_0780", "Npc043A"}, {1426, "Sub_Npc043_01_01_0790", "Cpl001A"}, {1427, "Sub_Npc043_01_01_0800", "Npc043A"},
    {1428, "Sub_Npc043_01_01_0810", "Npc043A"}, {1429, "Sub_Npc043_01_01_0820", "Npc009A"}, {1430, "Sub_Npc043_01_01_0830", "Cpl001A"},
    {1431, "Sub_Npc043_01_01_0840", "Npc043A"}, {1432, "Sub_Npc043_01_01_0850", "Npc043A"}, {1433, "Sub_Cpl002_01_0251", "Cpl002A"},
    {1434, "Sub_Cpl002_01_0261", "Cpl011A"}, {1435, "Sub_Cpl002_01_0262", "Cpl011A"}, {1436, "Sub_Cpl002_01_0263", "Cpl011A"},
    {1437, "Sub_Cpl002_01_0310A01", "Cpl002A"}, {1438, "Sub_Cpl002_01_0310A02", "Cpl002A"}, {1439, "Sub_Cpl002_01_0310A03", "Cpl002A"},
    {1440, "Sub_Cpl002_01_0310A04", "Cpl003A"}, {1441, "Sub_Cpl002_01_0310A05", "Cpl003A"}, {1442, "Sub_Cpl002_01_0310A06", "Cpl003A"},
    {1443, "Sub_Cpl002_01_0310A07", "Cpl002A"}, {1444, "Sub_Cpl002_01_0310A08", "Cpl003A"}, {1445, "Sub_Cpl002_01_0310A09", "Cpl003A"},
    {1446, "Sub_Cpl002_01_0480A01", "Cpl003A"}, {1447, "Sub_Cpl002_01_0480A02", "Cpl002A"}, {1448, "Sub_Cpl002_01_0480A03", "Cpl003A"},
    {1449, "Sub_Cpl002_01_0480A04", "Cpl002A"}, {1450, "Sub_Cpl002_01_0480A05", "Cpl003A"}, {1451, "Sub_Cpl002_01_0480A06", "Cpl002A"},
    {1452, "Sub_Cpl002_01_0480A07", "Cpl003A"}, {1453, "Sub_Cpl002_01_0480A08", "Cpl002A"}, {1454, "Sub_Cpl002_01_0480A09", "Cpl003A"},
    {1455, "Sub_Cpl002_01_0480A10", "Cpl002A"}, {1456, "Sub_Cpl002_01_0480A11", "Cpl003A"}, {1457, "Sub_Cpl002_01_0480A12", "Cpl003A"},
    {1458, "Sub_Cpl002_01_0480A13", "Cpl002A"}, {1459, "Sub_Cpl002_01_0480A14", "Cpl003A"}, {1460, "Sub_Cpl002_01_0480A15", "Cpl002A"},
    {1461, "Sub_Cpl002_01_0490A01", "Cpl003A"}, {1462, "Sub_Cpl002_01_0490A02", "Cpl002A"}, {1463, "Sub_Cpl002_01_0490A03", "Cpl003A"},
    {1464, "Sub_Cpl002_01_0490A04", "Cpl003A"}, {1465, "Sub_Cpl002_01_0611", "Cpl002A"}, {1466, "Sub_Cpl002_01_0612", "Cpl002A"},
    {1467, "Sub_Cpl002_01_0631", "Cpl002A"}, {1468, "Sub_Cpl007_01_0191", "Cpl011A"}, {1469, "Sub_Cpl007_01_0192", "Cpl011A"},
    {1470, "Sub_Npc026_01_009A8", "Cpl002A"}, {1471, "Sub_Npc031_01_1055", "Cpl006A"}, {1472, "Sub_Npc031_01_1056", "Cpl002A"},
    {1474, "Sub_Npc_ex262_01_0010", "Cpl002A"}, {1476, "Sub_Npc_ex262_01_0030", "Cpl002A"}, {1479, "Sub_Npc_ex262_01_0060", "Cpl002A"},
    {1480, "Sub_Npc_ex262_01_0070", "Cpl002A"}, {1481, "Sub_Npc_ex262_01_0080", "Cpl002A"}, {1482, "Sub_Npc_ex262_01_0090", "Cpl002A"},
    {1483, "Sub_Npc_ex262_01_0100", "Cpl002A"}, {1484, "Sub_Npc_ex262_01_0120", "Npc_ex47"}, {1485, "Sub_Npc_ex262_01_0130", "Npc_ex48"},
    {1486, "Sub_Npc_ex262_01_0140", "Npc_ex49"}, {1487, "Sub_Npc_ex262_01_0150", "Npc_ex47"}, {1488, "Sub_Npc_ex262_01_0160", "Cpl002A"},
    {1489, "Sub_Npc_ex262_01_0170", "Cpl014A"}, {1490, "Sub_Npc_ex262_01_0180", "Npc_ex47"}, {1491, "Sub_Npc_ex262_01_0190", "Cpl002A"},
    {1492, "Sub_Npc_ex262_01_0200", "Cpl002A"}, {1493, "Sub_Npc_ex262_01_0210", "Cpl002A"}, {1496, "Sub_Npc_ex262_01_0240", "Cpl002A"},
    {1500, "Sub_Npc_ex262_02_0030", "Npc_ex263"}, {1501, "Sub_Npc_ex262_02_0040", "Npc_ex263"}, {1502, "Sub_Npc_ex262_02_0050", "Npc_ex262"},
    {1505, "Sub_Npc_ex262_03_0020", "Npc_ex263"}, {1506, "Sub_Npc_ex262_03_0040", "Npc_ex262"}, {1507, "Sub_Npc_ex262_03_0050", "Npc_ex263"},
    {1508, "Sub_Npc_ex262_03_0060", "Npc_ex263"}, {1509, "Sub_Npc_ex262_03_0070", "Npc_ex262"}, {1510, "Sub_Npc_ex262_03_0080", "Npc_ex263"},
    {1511, "Sub_Npc_ex262_03_0090", "Npc_ex263"}, {1512, "Sub_Npc_ex262_03_0100", "Npc_ex263"}, {1513, "Sub_Npc_ex262_03_0110", "Npc_ex263"},
    {1514, "Sub_Npc_ex262_03_0120", "Npc_ex263"}, {1515, "Sub_Npc_ex262_03_0130", "Npc_ex263"}, {1516, "Sub_Npc_ex262_03_0150", "Npc_ex263"},
    {1517, "Sub_Npc_ex262_03_0160", "Npc_ex262"}, {1518, "Sub_Npc_ex262_04_0000", "Npc_ex262"}, {1519, "Sub_Npc_ex262_04_0020", "Npc_ex263"},
    {1520, "Sub_Npc_ex262_04_0030", "Npc_ex263"}, {1521, "Sub_Npc_ex262_04_0040", "Npc_ex263"}, {1522, "Sub_Npc_ex262_04_0050", "Npc_ex263"},
    {1523, "Sub_Npc_ex262_04_0060", "Npc_ex262"}, {1524, "Sub_Npc_ex262_04_0070", "Npc_ex263"}, {1525, "Sub_Npc_ex262_04_0080", "Npc_ex262"},
    {1526, "Sub_Npc_ex262_04_0090", "Npc_ex263"}, {1527, "Sub_Npc_ex262_04_0100", "Npc_ex262"}, {1528, "Sub_Npc_ex262_04_0110", "Npc_ex262"},
    {1529, "Sub_Npc_ex262_04_0120", "Npc_ex263"}, {1530, "Sub_Npc_ex262_04_0130", "Npc_ex262"}, {1531, "Sub_Npc_ex262_04_0140", "Npc_ex262"},
    {1532, "Sub_Npc_ex262_04_0150", "Npc_ex262"}, {1533, "Sub_Npc_ex262_04_0160", "Npc_ex263"}, {1534, "Sub_Npc_ex262_04_0170", "Npc_ex263"},
    {1535, "Sub_Npc_ex262_04_0180", "Npc_ex262"}, {1536, "Sub_Npc_ex262_04_0190", "Npc_ex263"}, {1537, "Sub_Npc_ex262_04_0200", "Npc_ex263"},
    {1538, "Sub_Npc_ex262_04_0210", "Npc_ex263"}, {1539, "Sub_Npc_ex262_04_0220", "Npc_ex263"}, {1540, "Sub_Npc_ex262_04_0230", "Npc_ex263"},
    {1543, "Sub_Npc009_01_0041", "Cpl001A"}, {1544, "Sub_Npc009_01_0102", "Cpl001A"}, {1545, "Sub_Npc009_01_0121", "Cpl001A"},
    {1546, "Sub_Cpl009_01_0002", "Cpl009A"}, {1547, "Sub_Cpl009_01_0003", "Cpl009A"}, {1548, "Sub_Cpl009_01_0004", "Cpl009A"},
    {1549, "Sub_Cpl009_02_0183", "Cpl009A"}, {1550, "Sub_Cpl009_02_0184", "Cpl009A"}, {1551, "Sub_Cpl009_02_0185", "Cpl009A"},
    {1554, "Sub_Npc043_01_01_0591", "Npc043A"},
};
constexpr VoiceBank voice_banks[] = {
    {"/Game/Sound/Voice/en/V_MAIN_C01.V_MAIN_C01", "V_MAIN_C01", v_main_c01_cues},
    {"/Game/Sound/Voice/en/V_MAIN_C02.V_MAIN_C02", "V_MAIN_C02", v_main_c02_cues},
    {"/Game/Sound/Voice/en/V_MAIN_SUB.V_MAIN_SUB", "V_MAIN_SUB", v_main_sub_cues},
};

}

std::span<const VoiceBank> voice_catalog() noexcept
{
    return voice_banks;
}

const VoiceCue* find_voice_cue(std::string_view asset, std::string_view bank, std::int32_t cue) noexcept
{
    for (const auto& entry : voice_banks) {
        if (entry.asset != asset) continue;
        if (entry.name != bank) return nullptr;
        for (const auto& candidate : entry.cues)
            if (candidate.cue == cue) return &candidate;
        return nullptr;
    }
    return nullptr;
}

}
