#include "runtime.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <Xinput.h>

#include <charconv>
#include <cstdio>
#include <sstream>

// Development-pipe commands (reference/dev-tools.md). They run on the game viewport thread through
// the development host, read the game through the same guarded reflection the readers use, and
// never call game functions or write game memory. `pad` presses buttons like a player.
namespace kakarot::native {
namespace {

std::vector<std::string> split(std::string_view line)
{
    std::vector<std::string> words;
    std::istringstream stream{std::string(line)};
    for (std::string word; stream >> word;) words.push_back(std::move(word));
    return words;
}

std::string hex(std::uintptr_t value)
{
    char text[24]{};
    std::snprintf(text, sizeof text, "0x%llx", static_cast<unsigned long long>(value));
    return text;
}

std::optional<std::uint64_t> number(std::string_view text)
{
    int base = 10;
    if (text.starts_with("0x") || text.starts_with("0X")) {
        text.remove_prefix(2);
        base = 16;
    }
    std::uint64_t value{};
    const auto end = text.data() + text.size();
    const auto [stop, error] = std::from_chars(text.data(), end, value, base);
    if (error != std::errc{} || stop != end) return std::nullopt;
    return value;
}

bool contains_folded(std::string_view text, std::string_view needle)
{
    if (needle.empty()) return true;
    const auto fold = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
    for (std::size_t at = 0; at + needle.size() <= text.size(); ++at) {
        std::size_t n = 0;
        while (n < needle.size() && fold(text[at + n]) == fold(needle[n])) ++n;
        if (n == needle.size()) return true;
    }
    return false;
}

constexpr const char* help_text =
    "commands (one per connection):\n"
    "  status                 build, edition, reader state, active screen adapter\n"
    "  screen                 active adapter, its focus fields and the last spoken lines\n"
    "  speech [n]             last n spoken lines (max 12)\n"
    "  census                 the Ctrl+F7 census text, without speaking or writing a file\n"
    "  find <Class> [limit]   live instances of a class (short name): address and path\n"
    "  props <path|0xaddr> [filter]  reflected properties of one object, with values\n"
    "  pad <buttons..> [ms]   hold buttons on the controller (a b x y up down left right start\n"
    "                         back lb rb lt rt l3 r3 lsup lsdown lsleft lsright), default 120 ms\n"
    "  reload / host          (development host) swap the core / show the host state\n";

struct PadPress {
    std::uint16_t buttons{};
    std::uint8_t left_trigger{};
    std::uint8_t right_trigger{};
    std::int16_t left_x{};
    std::int16_t left_y{};
};

bool press(PadPress& pad, std::string_view name)
{
    static constexpr std::pair<std::string_view, std::uint16_t> buttons[] = {
        {"a", XINPUT_GAMEPAD_A}, {"b", XINPUT_GAMEPAD_B}, {"x", XINPUT_GAMEPAD_X},
        {"y", XINPUT_GAMEPAD_Y}, {"up", XINPUT_GAMEPAD_DPAD_UP},
        {"down", XINPUT_GAMEPAD_DPAD_DOWN}, {"left", XINPUT_GAMEPAD_DPAD_LEFT},
        {"right", XINPUT_GAMEPAD_DPAD_RIGHT}, {"start", XINPUT_GAMEPAD_START},
        {"back", XINPUT_GAMEPAD_BACK}, {"lb", XINPUT_GAMEPAD_LEFT_SHOULDER},
        {"rb", XINPUT_GAMEPAD_RIGHT_SHOULDER}, {"l3", XINPUT_GAMEPAD_LEFT_THUMB},
        {"r3", XINPUT_GAMEPAD_RIGHT_THUMB},
    };
    for (const auto& [label, bit] : buttons) {
        if (name == label) {
            pad.buttons |= bit;
            return true;
        }
    }
    if (name == "lt") pad.left_trigger = 255;
    else if (name == "rt") pad.right_trigger = 255;
    else if (name == "lsup") pad.left_y = 32767;
    else if (name == "lsdown") pad.left_y = -32767;
    else if (name == "lsleft") pad.left_x = -32767;
    else if (name == "lsright") pad.left_x = 32767;
    else return false;
    return true;
}

}

void Runtime::stop()
{
    speech_.shutdown();
    controller_.stop();
}

std::string Runtime::dev_command(std::string_view line)
{
    const auto words = split(line);
    if (words.empty() || words[0] == "help") return help_text;
    const auto& verb = words[0];
    std::ostringstream out;

    if (verb == "status") {
        std::ifstream version_file(mod_directory_ / "version.txt");
        std::string version;
        std::getline(version_file, version);
        out << "version " << version << "\nedition " << (engine_.hd() ? "HD (UE4.27)" : "Original (UE4.21)")
            << "\nforeground " << foreground_ << "\nreader " << (reader_enabled_ ? "on" : "off")
            << "\nspeech " << speech_.backend_name() << "\nadapter "
            << (dispatcher_.active().empty() ? "(none)" : std::string(dispatcher_.active())) << '\n';
        return out.str();
    }
    if (verb == "screen") {
        const auto& focus = dispatcher_.focus();
        out << "adapter " << (dispatcher_.active().empty() ? "(none)" : std::string(dispatcher_.active()))
            << "\nscreen " << focus.screen << "\nitem " << focus.item << "\nvalue " << focus.value
            << "\ndetail " << focus.detail << "\ncontrols " << focus.controls << "\nowner "
            << (focus.owner ? engine_.path_of(focus.owner) : std::string("-")) << "\nspoken:\n";
        for (const auto& spoken : speech_.recent(5)) out << "  " << spoken << '\n';
        return out.str();
    }
    if (verb == "speech") {
        std::size_t count = Speech::recent_max;
        if (words.size() > 1)
            if (const auto value = number(words[1])) count = static_cast<std::size_t>(*value);
        for (const auto& spoken : speech_.recent(count)) out << spoken << '\n';
        return out.str();
    }
    if (verb == "census") {
        ui_.begin_poll();
        return screen_census(engine_, ui_, dispatcher_.active(), dispatcher_.focus());
    }
    if (verb == "find") {
        if (words.size() < 2) return "usage: find <ClassName> [limit]";
        std::size_t limit = 40;
        if (words.size() > 2)
            if (const auto value = number(words[2])) limit = static_cast<std::size_t>(*value);
        const auto found = engine_.instances(words[1]);
        out << found.size() << " live instance(s) of " << words[1] << '\n';
        for (std::size_t n = 0; n < found.size() && n < limit; ++n)
            out << hex(found[n].address) << ' ' << engine_.path_of(found[n]) << '\n';
        return out.str();
    }
    if (verb == "props") {
        if (words.size() < 2) return "usage: props <object path|0xaddress> [name filter]";
        ObjectRef object;
        if (const auto address = number(words[1]); address && words[1].starts_with("0x"))
            object = engine_.capture(static_cast<std::uintptr_t>(*address));
        else
            object = engine_.find(words[1]);
        if (!object || !engine_.live(object)) return "error: no live object " + words[1];
        const std::string filter = words.size() > 2 ? words[2] : std::string{};
        out << engine_.path_of(object) << " (" << engine_.kind_of(object) << ") at " << hex(object.address)
            << '\n';
        auto type = engine_.capture(object.type);
        for (unsigned depth = 0; type && depth < 32; ++depth, type = engine_.super(type)) {
            bool header = false;
            for (const auto& field : engine_.fields(type)) {
                if (field.kind == "Function" || field.kind.ends_with("Function")) continue;
                const auto id = engine_.field_name(field.descriptor);
                const auto name = id ? engine_.name(*id) : std::string("?");
                if (!contains_folded(name, filter)) continue;
                if (!header) {
                    out << "[" << engine_.name_of(type) << "]\n";
                    header = true;
                }
                const auto at = object.address + field.offset;
                out << "  +" << hex(field.offset) << ' ' << name << " : " << field.kind << " = ";
                const auto& kind = field.kind;
                if (kind == "BoolProperty") {
                    const auto mask = engine_.bool_mask(field);
                    const auto byte = read<std::uint8_t>(at + engine_.bool_byte_offset(field));
                    out << (byte ? ((*byte & mask) ? "true" : "false") : "?");
                } else if (kind == "IntProperty") {
                    out << read<std::int32_t>(at).value_or(0);
                } else if (kind == "UInt32Property") {
                    out << read<std::uint32_t>(at).value_or(0);
                } else if (kind == "Int64Property") {
                    out << read<std::int64_t>(at).value_or(0);
                } else if (kind == "UInt64Property") {
                    out << read<std::uint64_t>(at).value_or(0);
                } else if (kind == "Int16Property") {
                    out << read<std::int16_t>(at).value_or(0);
                } else if (kind == "UInt16Property") {
                    out << read<std::uint16_t>(at).value_or(0);
                } else if (kind == "Int8Property") {
                    out << static_cast<int>(read<std::int8_t>(at).value_or(0));
                } else if (kind == "ByteProperty" || (kind == "EnumProperty" && field.size == 1)) {
                    out << static_cast<unsigned>(read<std::uint8_t>(at).value_or(0));
                } else if (kind == "EnumProperty") {
                    out << read<std::int32_t>(at).value_or(0);
                } else if (kind == "FloatProperty") {
                    out << read<float>(at).value_or(0.0f);
                } else if (kind == "DoubleProperty") {
                    out << read<double>(at).value_or(0.0);
                } else if (kind == "NameProperty") {
                    if (const auto value = read<NameId>(at)) out << '"' << engine_.name(*value) << '"';
                } else if (kind == "StrProperty") {
                    out << '"' << engine_.string_at(at) << '"';
                } else if (kind == "TextProperty") {
                    out << '"' << engine_.text_at(at) << '"';
                } else if (kind == "ObjectProperty" || kind == "ClassProperty") {
                    const auto pointer = read<std::uintptr_t>(at).value_or(0);
                    const auto target = pointer ? engine_.capture(pointer) : ObjectRef{};
                    out << (target ? hex(pointer) + ' ' + engine_.path_of(target) : std::string("null"));
                } else if (kind == "ArrayProperty") {
                    const auto array = read<UnrealArray>(at);
                    out << "[" << (array ? array->count : 0) << " items at "
                        << hex(array ? array->data : 0) << "]";
                } else {
                    out << "(" << field.size << " bytes)";
                }
                out << '\n';
            }
        }
        return out.str();
    }
    if (verb == "pad") {
        PadPress pad;
        std::uint32_t milliseconds = 120;
        for (std::size_t n = 1; n < words.size(); ++n) {
            if (const auto value = number(words[n])) milliseconds = static_cast<std::uint32_t>(*value);
            else if (!press(pad, words[n])) return "error: unknown button " + words[n];
        }
        inject_pad(pad.buttons, pad.left_trigger, pad.right_trigger, pad.left_x, pad.left_y,
                   std::min<std::uint32_t>(milliseconds, 10'000));
        return "pressed for " + std::to_string(milliseconds) + " ms" +
               (foreground_ ? "" : " (the game window is not focused: it ignores the pad)");
    }
    return "error: unknown command " + verb + " (try help)";
}

}
