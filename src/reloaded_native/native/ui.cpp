#include "ui.h"

#include <array>
#include <cmath>
#include <limits>

namespace kakarot::native {
namespace {

bool space(unsigned char c)
{
    return c == ' ' || (c >= '\t' && c <= '\r');
}

bool shown(std::optional<std::uint8_t> visibility)
{
    return visibility && (*visibility == 0 || *visibility == 3 || *visibility == 4);
}

bool object_property(const Field& field)
{
    return field.size == sizeof(std::uintptr_t) &&
        (field.kind == "ObjectProperty" || field.kind == "ClassProperty" ||
         field.kind == "WeakObjectProperty");
}

ObjectRef object_at(Unreal421& engine, const Field& field, std::uintptr_t address)
{
    if (!object_property(field)) return {};
    if (field.kind == "WeakObjectProperty") {
        const auto key = read<NameId>(address);
        return key ? engine.capture_weak(key->index, key->number) : ObjectRef{};
    }
    return engine.capture(read<std::uintptr_t>(address).value_or(0));
}

template<class T>
std::optional<std::int64_t> number_at(const Field& field, std::uintptr_t address)
{
    if (field.size != sizeof(T)) return std::nullopt;
    const auto number = read<T>(address);
    if (!number) return std::nullopt;
    if constexpr (std::is_same_v<T, std::uint64_t>) {
        if (*number > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
            return std::nullopt;
    }
    return static_cast<std::int64_t>(*number);
}

std::optional<std::int64_t> integer_at(Unreal421& engine, Field field, std::uintptr_t address)
{
    if (field.kind == "EnumProperty") {
        const auto inner = engine.inner_property(field);
        if (!inner || inner->size != field.size) return std::nullopt;
        field = *inner;
    }
    if (field.kind == "BoolProperty") {
        const auto offset = engine.bool_byte_offset(field);
        const auto mask = engine.bool_mask(field);
        if (offset >= field.size || !mask) return std::nullopt;
        if (const auto value = read<std::uint8_t>(address + offset)) return (*value & mask) != 0;
    } else if (field.kind == "ByteProperty") {
        return number_at<std::uint8_t>(field, address);
    } else if (field.kind == "Int8Property") {
        return number_at<std::int8_t>(field, address);
    } else if (field.kind == "Int16Property") {
        return number_at<std::int16_t>(field, address);
    } else if (field.kind == "UInt16Property") {
        return number_at<std::uint16_t>(field, address);
    } else if (field.kind == "IntProperty") {
        return number_at<std::int32_t>(field, address);
    } else if (field.kind == "UInt32Property") {
        return number_at<std::uint32_t>(field, address);
    } else if (field.kind == "Int64Property") {
        return number_at<std::int64_t>(field, address);
    } else if (field.kind == "UInt64Property") {
        return number_at<std::uint64_t>(field, address);
    }
    return std::nullopt;
}

struct Getter {
    ObjectRef function;
    Field result;
};

std::optional<Getter> getter(Unreal421& engine, const ObjectRef& owner,
                             std::string_view name, std::uint32_t size)
{
    if (!engine.live(owner)) return std::nullopt;
    const auto descriptor = engine.field(engine.capture(owner.type), name);
    if (!descriptor || descriptor->kind != "Function") return std::nullopt;
    const auto function = descriptor->descriptor.object;
    const auto header = engine.inspect(function);
    if (!header || !engine.is_a(owner, engine.capture(header->outer)) ||
        engine.parameter_size(function) != size) return std::nullopt;

    constexpr std::uint64_t parameter = 0x80;
    constexpr std::uint64_t return_parameter = 0x400;
    std::optional<Field> result;
    for (const auto& field : engine.fields(function)) {
        if (!(field.flags & parameter)) continue;
        if (result || !(field.flags & return_parameter) || field.offset != 0 ||
            field.size != size || field.dimension != 1) return std::nullopt;
        result = field;
    }
    if (!result) return std::nullopt;
    return Getter{function, *result};
}

std::optional<std::string> rendered_text(Unreal421& engine, const ObjectRef& widget)
{
    constexpr std::uint32_t text_size = 0x18;
    const auto call = getter(engine, widget, "GetText", text_size);
    if (!call || call->result.kind != "TextProperty" || !engine.allocator_ready() ||
        !engine.rendered_text_getter(widget, call->function)) return std::nullopt;
    alignas(16) std::array<std::byte, text_size> result{};
    if (!engine.call(widget, call->function, result.data())) return std::nullopt;
    const auto storage = reinterpret_cast<std::uintptr_t>(result.data());
    struct OwnedText {
        Unreal421& engine;
        std::uintptr_t address;
        ~OwnedText() { engine.release_text(address); }
    } cleanup{engine, storage};
    return engine.text_at(storage);
}

}

namespace {

bool closes_clause(char c)
{
    return c == '.' || c == ',' || c == ';' || c == ':' || c == '!' || c == '?' || c == ')';
}

// A line that starts with a capital (ASCII or a Latin-1 capital/opening mark
// in UTF-8) begins a new item, as in "HP +50" over "ATK +1".
bool starts_item(std::string_view rest)
{
    if (rest.empty()) return false;
    const auto c = static_cast<unsigned char>(rest[0]);
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return true;
    if (c == 0xC3 && rest.size() > 1) {
        const auto next = static_cast<unsigned char>(rest[1]);
        return next >= 0x80 && next <= 0x9E;  // À..Þ
    }
    return c == 0xC2 && rest.size() > 1 && (static_cast<unsigned char>(rest[1]) == 0xA1 ||
                                             static_cast<unsigned char>(rest[1]) == 0xBF);  // ¡ ¿
}

void replace_all(std::string& text, std::string_view from, std::string_view to)
{
    for (auto at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size()))
        text.replace(at, from.size(), to);
}

}

std::string speak_text(std::string_view text)
{
    std::string clean;
    clean.reserve(text.size());
    bool separator = false;
    bool line_break = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '<') {
            const auto end = text.find('>', i + 1);
            if (end != std::string_view::npos) {
                i = end;
                separator = true;
                continue;
            }
        }
        if (space(static_cast<unsigned char>(text[i]))) {
            separator = true;
            line_break = line_break || text[i] == '\n' || text[i] == '\r';
            continue;
        }
        if (separator && !clean.empty()) {
            // Two stacked lines with no punctuation between them are two items.
            if (line_break && !closes_clause(clean.back()) && starts_item(text.substr(i))) clean += ',';
            clean += ' ';
        }
        separator = line_break = false;
        clean += text[i];
    }
    // Joins of game fragments that already end in punctuation.
    replace_all(clean, " .", ".");
    replace_all(clean, " ,", ",");
    replace_all(clean, ":,", ":");
    replace_all(clean, "!.", "!");
    replace_all(clean, "?.", "?");
    // Collapse a doubled full stop, but keep a real ellipsis ("Saving...").
    replace_all(clean, "...", "\x1f");
    replace_all(clean, "..", ".");
    replace_all(clean, "\x1f", "...");
    replace_all(clean, ".,", ".");
    return clean;
}

std::string phrase(std::initializer_list<std::string_view> parts)
{
    std::string spoken;
    for (const auto part : parts) {
        if (part.empty()) continue;
        if (!spoken.empty()) spoken += ", ";
        spoken += part;
    }
    return spoken;
}

std::string format(std::string_view pattern, std::initializer_list<std::string_view> arguments)
{
    std::string output;
    auto next = arguments.begin();
    for (std::size_t i = 0; i < pattern.size(); ++i) {
        if (pattern[i] != '%' || i + 1 == pattern.size()) {
            output += pattern[i];
        } else if (pattern[i + 1] == '%') {
            output += '%';
            ++i;
        } else if (next != arguments.end() && (pattern[i + 1] == 's' || pattern[i + 1] == 'd')) {
            output += *next++;
            ++i;
        } else {
            output += pattern[i];
        }
    }
    return output;
}

ObjectRef Ui::at_path(ObjectRef owner, std::initializer_list<std::string_view> path)
{
    for (const auto member : path) {
        if (!owner) break;
        owner = child(owner, member);
    }
    return owner;
}

std::vector<ObjectRef> Ui::panel_children(const ObjectRef& panel)
{
    std::vector<ObjectRef> widgets;
    for (const auto& slot : children(panel, "Slots")) {
        if (const auto content = child(slot, "Content")) widgets.push_back(content);
    }
    return widgets;
}

ObjectRef Ui::first_on_screen(std::string_view name)
{
    for (const auto& candidate : instances(name)) {
        if (rendered(candidate)) return candidate;
    }
    return {};
}

std::string Ui::visible_text(const ObjectRef& widget)
{
    return rendered(widget) ? text(widget) : std::string{};
}

std::string Ui::first_text(const ObjectRef& owner, std::initializer_list<std::string_view> names)
{
    for (const auto name : names) {
        auto line = visible_text(child(owner, name));
        if (!line.empty()) return line;
    }
    return {};
}

ObjectRef Ui::list_plate(const ObjectRef& list, std::int32_t index)
{
    // GetSelectValue returns this member (Original thunk 0x14179bb50); the next one is the first
    // row in view, and the list paints select - top (0x1415d0f60).
    const std::uint32_t select_offset = hd() ? 0x4c8 : 0x490;
    const std::uint32_t top_offset = select_offset + sizeof(std::int32_t);
    std::int32_t top = 0;
    if (raw<std::int32_t>(list, select_offset) == index)
        if (const auto first = raw<std::int32_t>(list, top_offset); first && *first > 0 && *first <= index)
            top = *first;
    const auto rows = children(list, "ListPlateCtn");
    const auto row = std::int64_t{index} - top;
    if (row < 0 || row >= static_cast<std::int64_t>(rows.size()) || !rendered(rows[row])) return {};
    return rows[row];
}

bool UnrealUi::hd() const { return engine_.hd(); }
bool UnrealUi::live(const ObjectRef& object) const { return engine_.live(object); }
ObjectRef UnrealUi::capture(std::uintptr_t address) { return engine_.capture(address); }
ObjectRef UnrealUi::find(std::string_view path) { return engine_.find(path); }
std::string UnrealUi::name(const ObjectRef& object) { return engine_.name_of(object); }
std::string UnrealUi::kind(const ObjectRef& object) { return engine_.kind_of(object); }
std::string UnrealUi::path(const ObjectRef& object) { return engine_.path_of(object); }

std::optional<Field> UnrealUi::property(const ObjectRef& owner, std::string_view name)
{
    if (!live(owner)) return std::nullopt;
    const auto field = engine_.field(engine_.capture(owner.type), name);
    if (!field || field->kind == "Function" || !engine_.field_live(field->descriptor))
        return std::nullopt;
    return field;
}

ObjectRef UnrealUi::child(const ObjectRef& owner, std::string_view name)
{
    const auto field = property(owner, name);
    return field ? object_at(engine_, *field, owner.address + field->offset) : ObjectRef{};
}

std::vector<ObjectRef> UnrealUi::children(const ObjectRef& owner, std::string_view name)
{
    const auto field = property(owner, name);
    if (!field) return {};
    const auto address = owner.address + field->offset;
    constexpr std::int32_t max_elements = 16'384;
    UnrealArray array{};
    Field row = *field;
    if (field->kind == "ArrayProperty" && field->size == sizeof(UnrealArray) &&
        field->dimension == 1) {
        const auto header = read<UnrealArray>(address);
        const auto inner = engine_.inner_property(*field);
        if (!header || !inner || !object_property(*inner) || inner->dimension != 1) return {};
        row = *inner;
        array = *header;
    } else if (object_property(*field) && field->dimension > 1 && field->dimension <= max_elements) {
        const auto size = static_cast<std::int32_t>(field->dimension);
        array = {address, size, size};
    } else {
        return {};
    }
    if (!array.data || array.count < 1 || array.count > array.capacity || array.count > max_elements)
        return {};
    std::vector<ObjectRef> rows;
    rows.reserve(static_cast<std::size_t>(array.count));
    for (std::int32_t i = 0; i < array.count; ++i) {
        rows.push_back(object_at(engine_, row, array.data + std::uintptr_t(i) * row.size));
    }
    return rows;
}

std::optional<std::int64_t> UnrealUi::integer(const ObjectRef& owner, std::string_view name)
{
    const auto field = property(owner, name);
    if (!field || field->dimension != 1) return std::nullopt;
    return integer_at(engine_, *field, owner.address + field->offset);
}

std::optional<std::int32_t> UnrealUi::cursor(const ObjectRef& owner, std::string_view name)
{
    if (name == "GetState" || name == "GetSelectItem") {
        const auto call = getter(engine_, owner, name, sizeof(std::uint8_t));
        if (!call || (call->result.kind != "EnumProperty" && call->result.kind != "ByteProperty"))
            return {};
        alignas(16) std::uint8_t result{};
        if (engine_.call(owner, call->function, &result)) return result;
        return {};
    }
    if (name != "GetSelectValue" && name != "GetCursorIndex" && name != "GetViewIndex") return {};
    const auto call = getter(engine_, owner, name, sizeof(std::int32_t));
    if (!call || call->result.kind != "IntProperty") return {};
    alignas(16) std::int32_t result{};
    if (!engine_.call(owner, call->function, &result)) return {};
    return result;
}

std::vector<std::int64_t> UnrealUi::integers(const ObjectRef& owner, std::string_view name)
{
    const auto field = property(owner, name);
    if (!field || field->kind != "ArrayProperty" || field->dimension != 1 ||
        field->size != sizeof(UnrealArray)) return {};
    const auto inner = engine_.inner_property(*field);
    const auto array = raw<UnrealArray>(owner, field->offset);
    if (!inner || !inner->size || inner->size > 8 || inner->dimension != 1 ||
        !array || !array->data || array->count < 1 || array->count > 64 ||
        array->capacity < array->count) return {};
    std::vector<std::int64_t> values;
    values.reserve(array->count);
    for (std::int32_t i = 0; i < array->count; ++i) {
        const auto value = integer_at(engine_, *inner, array->data + std::uintptr_t(i) * inner->size);
        if (!value) return {};
        values.push_back(*value);
    }
    return values;
}

std::vector<std::string> UnrealUi::names(const ObjectRef& owner, std::string_view name)
{
    const auto field = property(owner, name);
    if (!field || field->kind != "ArrayProperty" || field->dimension != 1 ||
        field->size != sizeof(UnrealArray)) return {};
    const auto inner = engine_.inner_property(*field);
    const auto array = raw<UnrealArray>(owner, field->offset);
    if (!inner || inner->kind != "NameProperty" || inner->size != sizeof(NameId) || inner->dimension != 1 ||
        !array || !array->data || array->count < 1 || array->count > 64 ||
        array->capacity < array->count) return {};
    std::vector<std::string> values;
    values.reserve(array->count);
    for (std::int32_t i = 0; i < array->count; ++i) {
        const auto id = read<NameId>(array->data + std::uintptr_t(i) * sizeof(NameId));
        if (!id) return {};
        values.push_back(engine_.name(*id));
    }
    return values;
}

std::string UnrealUi::texture(const ObjectRef& image)
{
    if (!rendered(image)) return {};
    const auto brush = property(image, "Brush");
    if (!brush || brush->kind != "StructProperty" || brush->dimension != 1) return {};
    const auto type = engine_.capture(engine_.property_type(*brush));
    if (engine_.name_of(type) != "SlateBrush") return {};
    for (const auto& field : engine_.struct_fields(type)) {
        const auto name = engine_.field_name(field.descriptor);
        if (!name || engine_.name(*name) != "ResourceObject") continue;
        if (!object_property(field) || field.dimension != 1 ||
            field.size > brush->size || field.offset > brush->size - field.size) return {};
        const auto resource = object_at(engine_, field, image.address + brush->offset + field.offset);
        if (kind(resource) != "Texture2D") return {};
        return this->name(resource);
    }
    return {};
}

std::optional<std::array<float, 2>> UnrealUi::canvas_position(const ObjectRef& widget)
{
    using Point = std::array<float, 2>;
    const auto type = engine_.find("/Script/UMG.CanvasPanelSlot");
    if (!type) return {};
    auto current = widget;
    for (unsigned depth = 0; live(current) && depth < 6; ++depth) {
        const auto slot = child(current, "Slot");
        if (engine_.is_a(slot, type)) {
            const auto call = getter(engine_, slot, "GetPosition", sizeof(Point));
            if (!call || call->result.kind != "StructProperty" ||
                engine_.name_of(engine_.capture(engine_.property_type(call->result))) != "Vector2D")
                return {};
            alignas(16) Point point{};
            if (!engine_.call(slot, call->function, point.data()) ||
                !std::isfinite(point[0]) || !std::isfinite(point[1])) return {};
            return point;
        }
        current = parent(current);
    }
    return {};
}

std::optional<bool> UnrealUi::playback_active(const ObjectRef& player)
{
    const auto call = getter(engine_, player, "IsPlaying", sizeof(std::uint8_t));
    if (!call || call->result.kind != "BoolProperty") return {};
    alignas(16) std::uint8_t result{};
    if (!engine_.call(player, call->function, &result)) return {};
    const auto mask = engine_.bool_mask(call->result);
    if (!mask || engine_.bool_byte_offset(call->result) != 0) return {};
    return (result & mask) != 0;
}

std::optional<double> UnrealUi::playback_time(const ObjectRef& player, bool movie)
{
    const auto name = movie ? "GetTime" : "GetPlaybackPosition";
    if (const auto call = getter(engine_, player, name, sizeof(float)); call && call->result.kind == "FloatProperty") {
        alignas(16) float result{};
        if (engine_.call(player, call->function, &result) && std::isfinite(result) && result >= 0.f) return result;
    } else if (const auto wide = getter(engine_, player, name, sizeof(std::int64_t));
               wide && wide->result.kind == "StructProperty" &&
               engine_.path_of(engine_.capture(engine_.property_type(wide->result))) == "/Script/CoreUObject.Timespan") {
        // The HD Mana plugin reports the movie clock as an FTimespan: 100 ns ticks.
        alignas(16) std::int64_t ticks{};
        if (engine_.call(player, wide->function, &ticks) && ticks >= 0) return static_cast<double>(ticks) / 1.0e7;
    }
    if (movie || !hd()) return {};

    struct QualifiedTime {
        std::int32_t frame;
        float subframe;
        std::int32_t numerator;
        std::int32_t denominator;
    };
    const auto seconds = [&](std::string_view name) -> std::optional<double> {
        const auto frame = getter(engine_, player, name, sizeof(QualifiedTime));
        if (!frame || frame->result.kind != "StructProperty" ||
            engine_.path_of(engine_.capture(engine_.property_type(frame->result))) !=
                "/Script/CoreUObject.QualifiedFrameTime") return {};
        alignas(16) QualifiedTime value{};
        if (!engine_.call(player, frame->function, &value) ||
            value.numerator <= 0 || value.denominator <= 0 || !std::isfinite(value.subframe) ||
            value.subframe < 0.f || value.subframe >= 1.f) return {};
        return (double(value.frame) + value.subframe) * value.denominator / value.numerator;
    };
    const auto current = seconds("GetCurrentTime");
    const auto start = seconds("GetStartTime");
    if (!current || !start || *current < *start) return {};
    return *current - *start;
}

ObjectRef UnrealUi::movie_source(const ObjectRef& player)
{
    const auto call = getter(engine_, player, "GetSource", sizeof(std::uintptr_t));
    if (!call || call->result.kind != "ObjectProperty") return {};
    alignas(16) std::uintptr_t address{};
    if (!engine_.call(player, call->function, &address)) return {};
    return engine_.capture(address);
}

std::string UnrealUi::property_text(const ObjectRef& owner, std::string_view name)
{
    const auto field = property(owner, name);
    if (!field || field->dimension != 1) return {};
    const auto address = owner.address + field->offset;
    if (field->kind == "TextProperty" && field->size == 0x18) return engine_.text_at(address);
    if (field->kind == "StrProperty" && field->size == sizeof(UnrealArray)) return engine_.string_at(address);
    if (field->kind == "NameProperty" && field->size == sizeof(NameId)) {
        if (const auto id = read<NameId>(address)) return engine_.name(*id);
    }
    return {};
}

std::string UnrealUi::text(const ObjectRef& widget)
{
    if (!live(widget)) return {};
    auto line = property_text(child(widget, "mainTxt"), "Text");
    if (!line.empty()) return line;
    line = property_text(widget, "Text");
    if (!line.empty()) return line;
    return rendered_text(engine_, widget).value_or(std::string{});
}

std::string UnrealUi::active_text(const ObjectRef& widget)
{
    if (!rendered(widget)) return {};
    if (auto line = rendered_text(engine_, widget)) return std::move(*line);
    const auto plain = child(widget, "mainTxt");
    if (rendered(plain)) {
        auto line = property_text(plain, "Text");
        if (!line.empty()) return line;
    }
    return property_text(widget, "Text");
}

std::optional<std::uint8_t> UnrealUi::visibility(const ObjectRef& widget)
{
    if (const auto value = integer(widget, "Visibility"); value && *value >= 0 && *value <= 4)
        return static_cast<std::uint8_t>(*value);
    const auto get = getter(engine_, widget, "GetVisibility", sizeof(std::uint8_t));
    if (!get || (get->result.kind != "EnumProperty" && get->result.kind != "ByteProperty"))
        return std::nullopt;
    alignas(16) std::uint8_t result = 255;
    if (!engine_.call(widget, get->function, &result) || result > 4) return std::nullopt;
    return result;
}

std::optional<bool> UnrealUi::in_viewport(const ObjectRef& widget)
{
    const auto type = engine_.find("/Script/UMG.UserWidget");
    if (!type || !engine_.is_a(widget, type)) return std::nullopt;
    const auto call = getter(engine_, widget, "IsInViewport", sizeof(std::uint8_t));
    if (!call || call->result.kind != "BoolProperty") return std::nullopt;
    alignas(16) std::uint8_t value{};
    if (!engine_.call(widget, call->function, &value)) return std::nullopt;
    const auto result = integer_at(engine_, call->result, reinterpret_cast<std::uintptr_t>(&value));
    if (!result) return std::nullopt;
    return *result != 0;
}

ObjectRef UnrealUi::parent(const ObjectRef& widget)
{
    if (auto parent = child(child(widget, "Slot"), "Parent")) return parent;
    const auto get = getter(engine_, widget, "GetParent", sizeof(std::uintptr_t));
    if (!get || get->result.kind != "ObjectProperty") return {};
    alignas(16) std::uintptr_t result{};
    if (!engine_.call(widget, get->function, &result)) return {};
    return engine_.capture(result);
}

ObjectRef UnrealUi::visual_parent(const ObjectRef& widget)
{
    if (auto up = parent(widget); up) return up;
    // Both editions (the Original shares the HD symptoms, play session 2026-12-05): the root of a nested widget's tree has no panel parent, so continue from the user widget
    // that owns that tree (root -> WidgetTree -> UserWidget). Without this a walk never sees the
    // window around a text, and a closed HD window reads as on screen.
    const auto header = engine_.inspect(widget);
    const auto tree = header ? engine_.capture(header->outer) : ObjectRef{};
    if (!tree || kind(tree) != "WidgetTree") return {};
    const auto tree_header = engine_.inspect(tree);
    return tree_header ? engine_.capture(tree_header->outer) : ObjectRef{};
}

bool UnrealUi::visible_chain(const ObjectRef& widget)
{
    auto current = widget;
    std::array<std::uint64_t, 48> trail{};
    std::size_t length{};
    bool visible = false;
    bool decided = false;
    while (length < trail.size()) {
        if (const auto cached = shown_.find(current.generation); cached != shown_.end()) {
            visible = cached->second;
            decided = true;
            break;
        }
        trail[length++] = current.generation;
        if (!shown(visibility(current))) {
            decided = true;
            break;
        }
        const auto up = visual_parent(current);
        if (!up) {
            const auto header = engine_.inspect(current);
            if (in_viewport(current) == false && header &&
                kind(engine_.capture(header->outer)).find("GameInstance") != std::string::npos) {
                // The game's pooled windows belong to the GameInstance; one that is out of the
                // viewport is parked, not shown (census 2026-12-05: closed Yes/No rows, "viewport no").
                decided = true;
                break;
            }
        }
        current = up;
        if (!current) {
            visible = true;
            decided = true;
            break;
        }
    }
    for (std::size_t i = 0; i < (decided ? length : 1); ++i)
        shown_.try_emplace(trail[i], visible);
    return visible;
}

bool UnrealUi::on_screen(const ObjectRef& widget)
{
    if (!live(widget)) return false;
    if (const auto found = shown_.find(widget.generation); found != shown_.end()) return found->second;
    return visible_chain(widget);
}

bool UnrealUi::rendered(const ObjectRef& widget)
{
    if (!on_screen(widget)) return false;
    if (const auto found = rendered_.find(widget.generation); found != rendered_.end()) return found->second;

    std::optional<float> opacity;
    const auto field = property(widget, "RenderOpacity");
    if (field && field->kind == "FloatProperty" && field->size == sizeof(float))
        opacity = raw<float>(widget, field->offset);
    if (!opacity) {
        const auto get = getter(engine_, widget, "GetRenderOpacity", sizeof(float));
        alignas(16) float value{};
        if (get && get->result.kind == "FloatProperty" && engine_.call(widget, get->function, &value))
            opacity = value;
    }
    const bool visible = !opacity || (std::isfinite(*opacity) && *opacity >= 0.05f);
    rendered_.emplace(widget.generation, visible);
    return visible;
}

bool UnrealUi::read_bytes(const ObjectRef& owner, std::uint32_t offset,
                          std::span<std::byte> output) const
{
    if (!live(owner) || owner.address > std::numeric_limits<std::uintptr_t>::max() - offset)
        return false;
    return output.empty() || guarded_copy(output.data(), owner.address + offset, output.size_bytes());
}

void UnrealUi::begin_poll()
{
    shown_.clear();
    rendered_.clear();
    for (auto& root : roots_) root.known = false;
}

}
