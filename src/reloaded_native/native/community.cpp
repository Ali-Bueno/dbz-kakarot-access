#include "community.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace kakarot::native {
namespace {

using namespace std::chrono_literals;

struct BoardOffsets {
    std::uint32_t mode, tutorial, sub_state, hovered;
    std::uint32_t count, range, panel_offset, board_offset;
    std::uint32_t animation, held, category, source, source_category;
};

constexpr BoardOffsets board_original{
    0x500, 0x4f1, 0x4f3, 0x5d8, 0x628, 0x420, 0x3f0, 0x550,
    0x508, 0x7b8, 0x625, 0x7c0, 0x7c8,
};
constexpr BoardOffsets board_hd{
    0x538, 0x529, 0x52b, 0x610, 0x660, 0x458, 0x428, 0x588,
    0x540, 0x7e0, 0x65d, 0x7e8, 0x7f0,
};

const BoardOffsets& offsets(const Ui& ui) { return ui.hd() ? board_hd : board_original; }

constexpr auto cursor_x = 0x90u;
constexpr auto cursor_y = 0x94u;

std::string format(std::string pattern, std::initializer_list<std::string_view> values)
{
    std::size_t next = 0;
    for (const auto value : values) {
        const auto position = pattern.find_first_of('%', next);
        if (position == std::string::npos || position + 1 >= pattern.size() ||
            (pattern[position + 1] != 's' && pattern[position + 1] != 'd')) break;
        pattern.replace(position, 2, value);
        next = position + value.size();
    }
    return pattern;
}

std::string line(Ui& ui, const ObjectRef& owner, std::string_view member)
{
    const auto widget = ui.child(owner, member);
    return ui.rendered(widget) ? ui.active_text(widget) : std::string{};
}

void append(std::string& text, std::string_view next, std::string_view join = ", ")
{
    if (next.empty()) return;
    if (!text.empty()) text += join;
    text += next;
}

bool interactive(Ui& ui, const ObjectRef& widget)
{
    return ui.rendered(widget) && ui.visibility(widget) == std::uint8_t{0};
}

Focus emblem_detail(const ReadContext& context)
{
    auto& ui = context.ui;
    auto candidates = ui.instances("Start_Commu_Detail_C");
    const auto owner = ui.child(ui.root(UiRoot::Field), "CommunityDetail");
    if (owner) candidates.insert(candidates.begin(), owner);
    for (const auto& host : candidates) {
        if (!interactive(ui, host)) continue;
        auto name = line(ui, host, "Txt_Name");
        if (name.empty()) continue;
        Focus focus{host};
        focus.screen = context.language.header(5);
        focus.item = std::move(name);
        // Description, then the bonus combos the emblem belongs to with their
        // level bonus, then the friendship rewards by threshold. The community
        // level bars are icons without names, so their bare numbers are left out.
        append(focus.detail, line(ui, host, "Txt_Char_Detail"));
        std::string bonuses;
        for (unsigned i = 0; i < 8; ++i) {
            const auto row = ui.child(host, "Linkbonus00_0" + std::to_string(i));
            if (ui.rendered(row)) bonuses = phrase({bonuses, line(ui, row, "Txt_Cap"), line(ui, row, "Txt_Lv")});
        }
        if (!bonuses.empty())
            append(focus.detail, phrase({line(ui, host, "Txt_Link"), line(ui, host, "Txt_Link_Detail"), bonuses}));
        std::string rewards;
        for (const auto member : {"Reward_Bar00", "Reward_Bar01", "Reward_Bar02"}) {
            const auto row = ui.child(host, member);
            if (!ui.rendered(row)) continue;
            const auto threshold = line(ui, row, "Txt_Max00");
            auto reward = phrase({line(ui, row, "Txt_Reward"), line(ui, row, "Txt_Num")});
            rewards = phrase({rewards, threshold.empty() ? reward : threshold + ": " + reward});
        }
        if (!rewards.empty()) append(focus.detail, phrase({line(ui, host, "Txt_Popular00"), rewards}));
        return focus;
    }
    return {};
}

std::optional<Field> property(Unreal421& engine, const ObjectRef& owner, std::string_view name)
{
    if (!engine.live(owner)) return std::nullopt;
    const auto field = engine.field(engine.capture(owner.type), name);
    return field && engine.field_live(field->descriptor) && field->dimension == 1
        ? field : std::nullopt;
}

std::optional<Field> struct_member(Unreal421& engine, const Field& struct_field,
                                   std::string_view member)
{
    if (struct_field.kind != "StructProperty" || !engine.field_live(struct_field.descriptor))
        return std::nullopt;
    const auto type = engine.capture(engine.property_type(struct_field));
    const auto field = engine.field(type, member);
    if (!field || !engine.field_live(field->descriptor) || field->dimension != 1 ||
        field->offset > struct_field.size || field->size > struct_field.size - field->offset)
        return std::nullopt;
    return field;
}

bool object_pointer(const Field& field)
{
    return field.kind == "ObjectProperty" && field.size == sizeof(std::uintptr_t);
}

ObjectRef image_resource(Unreal421& engine, const ObjectRef& image)
{
    const auto brush = property(engine, image, "Brush");
    if (!brush) return {};
    const auto resource = struct_member(engine, *brush, "ResourceObject");
    if (!resource || !object_pointer(*resource)) return {};
    return engine.capture(kakarot::read<std::uintptr_t>(image.address + brush->offset +
                                                        resource->offset).value_or(0));
}

std::vector<ObjectRef> texture_parameters(Unreal421& engine, const ObjectRef& material)
{
    const auto field = property(engine, material, "TextureParameterValues");
    if (!field || field->kind != "ArrayProperty" || field->size != sizeof(UnrealArray)) return {};
    const auto array = kakarot::read<UnrealArray>(material.address + field->offset);
    if (!array || !array->data || array->count < 1 || array->count > array->capacity ||
        array->count > 128) return {};
    const auto element = engine.inner_property(*field);
    if (!element || element->dimension != 1 || element->size > 256) return {};
    const auto texture = struct_member(engine, *element, "ParameterValue");
    if (!texture || !object_pointer(*texture)) return {};
    std::vector<ObjectRef> refs;
    for (std::int32_t i = 0; i < array->count; ++i) {
        const auto slot = array->data + std::uintptr_t(i) * element->size + texture->offset;
        if (slot < array->data) break;
        if (const auto object = engine.capture(kakarot::read<std::uintptr_t>(slot).value_or(0)))
            refs.push_back(object);
    }
    return refs;
}

std::string character_name(std::string_view path)
{
    const auto folder = path.find("/Charicon_");
    if (folder == std::string_view::npos) return {};
    const auto slash = path.find('/', folder + 1);
    if (slash == std::string_view::npos) return {};
    const auto start = path.find('_', slash + 1);
    if (start == std::string_view::npos) return {};
    const auto first = path.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ", start + 1);
    const auto token = path.substr(start + 1, first == std::string_view::npos ? first : first - start - 1);
    constexpr std::pair<std::string_view, std::string_view> names[] = {
        // Romaji tokens: Krr = Kuririn (Krillin), Krn = Karin (Korin).
        {"Gok", "Goku"}, {"Ghn", "Gohan"}, {"Gtn", "Goten"}, {"Vgt", "Vegeta"}, {"Trk", "Trunks"},
        {"Pcl", "Piccolo"}, {"Krr", "Krillin"}, {"Ymc", "Yamcha"}, {"Tsh", "Tien"},
        {"Coz", "Chiaotzu"}, {"Chi", "Chi-Chi"}, {"Brm", "Bulma"}, {"Vdl", "Videl"},
        {"Mrs", "Master Roshi"}, {"Mbo", "Majin Buu"}, {"Dbl", "Dabura"}, {"Bbd", "Babidi"},
        {"Spp", "Spopovich"}, {"Ymu", "Yamu"}, {"Ers", "Erasa"}, {"Frz", "Frieza"},
        {"Mfr", "Mecha Frieza"}, {"Kcl", "King Cold"}, {"Cel", "Cell"}, {"Cej", "Cell Jr."},
        {"Rdt", "Raditz"}, {"Npa", "Nappa"}, {"Sbm", "Saibaman"}, {"Gny", "Ginyu"},
        {"Rcm", "Recoome"}, {"Brt", "Burter"}, {"Jes", "Jeice"}, {"Gld", "Guldo"}, {"Cui", "Cui"},
        {"Ddr", "Dodoria"}, {"Zbn", "Zarbon"}, {"Apr", "Appule"}, {"Dnd", "Dende"},
        {"Nil", "Nail"}, {"Kbt", "Kibito"}, {"Kki", "King Kai"}, {"Kym", "King Yemma"},
        {"Mpp", "Mr. Popo"}, {"Mst", "Mr. Satan"}, {"Okg", "Ox-King"}, {"Oln", "Oolong"},
        {"Lnc", "Launch"}, {"Yjr", "Yajirobe"}, {"Krn", "Korin"}, {"Upa", "Upa"}, {"Mrn", "Marron"},
        {"Plf", "Pilaf"}, {"Mai", "Mai"}, {"Shu", "Shu"}, {"Bee", "Bee"}, {"Bbl", "Bubbles"},
        {"Geg", "Gregory"}, {"Srn", "Shenron"}, {"Tpp", "Mercenary Tao"}, {"Pui", "Pui Pui"},
        {"Ykn", "Yakon"}, {"Wis", "Whis"},
    };
    for (const auto& [key, name] : names)
        if (token == key) return std::string(name);
    return std::string(token);
}

bool board_mode(std::int32_t mode)
{
    switch (mode) {
    case 2: case 7: case 9: case 10: case 12: case 13: case 14: case 16: case 17:
        return true;
    default:
        return false;
    }
}

struct BoardView {
    ObjectRef host;
    ObjectRef frame;
    std::int32_t mode{};
};

BoardView board_view(Ui& ui)
{
    auto candidates = ui.instances("Start_Commu_Brd_C");
    const auto from_hud = ui.child(ui.root(UiRoot::Hud), "UICommBoardIns");
    if (from_hud) {
        std::erase(candidates, from_hud);
        candidates.insert(candidates.begin(), from_hud);
    }
    BoardView live;
    BoardView provisional;
    bool competing = false;
    for (const auto& host : candidates) {
        if (!ui.rendered(host)) continue;
        const auto frame = ui.child(host, "WL_BrdFrame");
        if (!ui.rendered(frame)) continue;
        const auto mode = ui.raw<std::int32_t>(host, offsets(ui).mode);
        if (!mode || !board_mode(*mode)) continue;
        if (*mode == 2 || *mode == 10) {
            if (!provisional.host) provisional = {host, frame, *mode};
        } else if (host == from_hud) {
            return {host, frame, *mode};
        } else if (!live.host) {
            live = {host, frame, *mode};
        } else {
            competing = true;
        }
    }
    if (competing) return {};
    return live.host ? live : provisional;
}

std::optional<bool> busy(Ui& ui, const ObjectRef& frame)
{
    const auto start = offsets(ui).animation;
    const auto switching = ui.raw<std::int32_t>(frame, start);
    const auto placing = ui.raw<std::int32_t>(frame, start + 4);
    const auto removing = ui.raw<std::int32_t>(frame, start + 8);
    if (!switching || !placing || !removing) return std::nullopt;
    return *switching != 0 || *placing != 0 || *removing != 0;
}

std::optional<float> coordinate(Ui& ui, const ObjectRef& widget, std::uint32_t offset)
{
    const auto value = ui.raw<float>(widget, offset);
    return value && std::isfinite(*value) ? value : std::nullopt;
}

struct Point {
    std::size_t slot{};
    float x{}, y{}, extent{};
};

struct Geometry {
    ObjectRef cursor;
    float x{}, y{};
    std::vector<Point> points;
    bool complete{};

    std::optional<std::size_t> hit() const
    {
        for (auto p = points.rbegin(); p != points.rend(); ++p) {
            if (std::abs(p->x - x) <= p->extent && std::abs(p->y - y) <= p->extent)
                return p->slot;
        }
        return std::nullopt;
    }
};

std::size_t active_count(Ui& ui, const ObjectRef& frame, const std::vector<ObjectRef>& rows)
{
    const auto count = ui.raw<std::int32_t>(frame, offsets(ui).count);
    if (!count || *count < 1 || static_cast<std::size_t>(*count) > rows.size()) return 0;
    return static_cast<std::size_t>(*count);
}

Geometry geometry(Ui& ui, const ObjectRef& frame, std::span<const ObjectRef> panels)
{
    Geometry result;
    if (panels.empty()) return result;
    const auto cursor = ui.child(frame, "WL_PanelCursor");
    if (!ui.rendered(cursor)) return result;
    const auto x = coordinate(ui, cursor, cursor_x);
    const auto y = coordinate(ui, cursor, cursor_y);
    if (!x || !y) return result;
    result.cursor = cursor;
    result.x = *x;
    result.y = *y;
    result.complete = true;

    const auto& off = offsets(ui);
    for (std::size_t i = 0; i < panels.size(); ++i) {
        const auto& panel = panels[i];
        if (!ui.live(panel)) {
            result.complete = false;
            continue;
        }
        if (!ui.rendered(panel)) continue;
        const auto px = coordinate(ui, panel, off.panel_offset);
        const auto py = coordinate(ui, panel, off.panel_offset + 4);
        const auto bx = coordinate(ui, panel, off.board_offset);
        const auto by = coordinate(ui, panel, off.board_offset + 4);
        const auto ox = coordinate(ui, frame, off.range + (i == 0 ? 16u : 8u));
        const auto oy = coordinate(ui, frame, off.range + (i == 0 ? 20u : 12u));
        const auto r = coordinate(ui, frame, off.range + (i == 0 ? 4u : 0u));
        if (!px || !py || !bx || !by || !ox || !oy || !r || *r < 0) {
            result.complete = false;
            continue;
        }
        const auto cx = *px + *bx + *ox;
        const auto cy = *py + *by + *oy;
        if (!std::isfinite(cx) || !std::isfinite(cy)) {
            result.complete = false;
            continue;
        }
        result.points.push_back({i, cx, cy, *r});
    }
    return result;
}

const Point* nearest(const Geometry& locations)
{
    const Point* best = nullptr;
    double distance = std::numeric_limits<double>::infinity();
    for (const auto& point : locations.points) {
        if (point.slot == 0) continue;
        const auto x = static_cast<double>(point.x) - locations.x;
        const auto y = static_cast<double>(point.y) - locations.y;
        const auto square = x * x + y * y;
        if (square < distance) {
            best = &point;
            distance = square;
        }
    }
    return best;
}

std::string direction(const ReadContext& context, const Geometry& locations, const Point& point)
{
    const auto dx = point.x - locations.x;
    const auto dy = point.y - locations.y;
    std::string key;
    if (std::abs(dy) > point.extent) key = dy < 0 ? "up" : "down";
    if (std::abs(dx) > point.extent) {
        if (!key.empty()) key += "_";
        key += dx < 0 ? "left" : "right";
    }
    return key.empty() ? key : context.language.text("board_direction_" + key);
}

std::string board_summary(Ui& ui, const ObjectRef& detail)
{
    if (!ui.rendered(detail)) return {};
    std::string text = phrase({line(ui, detail, "WL_Txt_Level00"), line(ui, detail, "WL_Txt_Level_Num00"),
                              line(ui, detail, "WL_Txt_Level01"), line(ui, detail, "WL_Txt_Level_Num01"),
                              line(ui, detail, "WL_Txt_Rank"), line(ui, detail, "WL_Txt_Rank_Num00_00")});
    for (const auto member : {"WL_Brd_Activ_Skill00", "WL_Brd_Activ_Skill01", "WL_Brd_Activ_Skill02"}) {
        const auto visible = ui.child(detail, member);
        if (ui.rendered(visible)) append(text, line(ui, visible, "WL_Txt_Activ_Skill"));
    }
    return text;
}

std::string_view action_key(bool tutorial, bool known, bool held, bool occupied,
                            std::optional<std::size_t> target, std::optional<std::size_t> source)
{
    if (tutorial) return "board_action_tutorial";
    if (!known) return "board_action_unknown";
    if (target == 0) return held ? "board_action_leader_held" : "board_action_leader";
    if (!held) return occupied ? "board_action_pickup" : "board_action_choose";
    if (!target) return "board_action_between";
    if (source && *source == *target + 1) return "board_action_return";
    return occupied ? "board_action_swap" : "board_action_place";
}

}

Community::Face Community::face(Ui& ui, const ObjectRef& emblem)
{
    if (!engine_ || !ui.rendered(emblem)) return {};
    const auto image = ui.child(emblem, "ImageFace");
    if (!ui.rendered(image)) return {};
    const auto resource = image_resource(*engine_, image);
    if (!resource) return {};
    if (ui.kind(resource) != "MaterialInstanceDynamic") return {false, {}};
    for (const auto& texture : texture_parameters(*engine_, resource)) {
        auto name = character_name(ui.path(texture));
        if (!name.empty()) return {true, std::move(name)};
    }
    return {true, {}};
}

Focus Community::grid(const ReadContext& context, bool choosing)
{
    auto& ui = context.ui;
    for (const auto type : {"AT_UICommunityStart", "Start_Commu_Emb_C"}) {
        for (const auto& host : ui.instances(type)) {
            if (!interactive(ui, host)) continue;
            const auto list = ui.child(host, "EmbList");
            const auto rows = ui.children(list, "EmbAry");
            if (!ui.rendered(list) || rows.empty()) continue;
            const auto count = std::ranges::count_if(rows, [&](const auto& row) { return ui.rendered(row); });
            if (count == 0) continue;
            Focus focus{host};
            focus.screen = phrase({context.language.header(5),
                choosing ? context.language.text("board_choose") : std::string{}});

            const auto native_index = ui.raw<std::int32_t>(list, ui.hd() ? 0x424 : 0x3ec);
            if (!native_index || *native_index < 0) return focus;
            std::int64_t selected = *native_index;
            if (ui.hd()) {
                const auto col = ui.raw<std::int32_t>(list, 0x408);
                const auto row = ui.raw<std::int32_t>(list, 0x40c);
                const auto stride = ui.raw<std::int32_t>(list, 0x410);
                if (!row || !col || !stride || *row < 0 || *col < 0 || *col >= *stride) return focus;
                selected = static_cast<std::int64_t>(*row) * *stride + *col;
            }
            if (static_cast<std::size_t>(selected) >= rows.size()) return focus;
            const auto selected_index = static_cast<std::size_t>(selected);
            const auto slot = rows[selected_index];
            if (!ui.rendered(slot)) return focus;

            const auto emblem = ui.child(slot, "UIXCmnEmb");
            const auto info = face(ui, emblem);
            const auto visible_position = std::ranges::count_if(
                std::span(rows).first(selected_index + 1), [&](const auto& row) { return ui.rendered(row); });
            const bool is_new = ui.rendered(ui.child(emblem, "ImageNew")) ||
                                ui.rendered(ui.child(slot, "Icon_New"));
            const auto value = info.acquired == true ? line(ui, slot, "Txt_Commu") : std::string{};
            const auto position = format(context.language.text("pos"),
                                         {std::to_string(visible_position), std::to_string(count)});
            focus.item = phrase({info.name,
                info.acquired == false ? context.language.text("not_acquired") : std::string{},
                value.empty() ? std::string{} : format(context.language.text("commu_lv"), {value}),
                is_new ? context.language.text("new_label") : std::string{}, position});
            focus.selection_key = std::to_string(*native_index);
            return focus;
        }
    }
    return {};
}

Focus Community::read(const ReadContext& context)
{
    if (context.transition) {
        reset();
        return {};
    }
    auto& ui = context.ui;
    if (auto focus = emblem_detail(context); focus.owner) return focus;
    const auto active = board_view(ui);
    if (active.host && active.mode != 2 && active.mode != 10)
        return board(context, active.host, active.frame, active.mode);
    if (auto focus = grid(context, active.mode == 10); focus.owner) return focus;
    if (active.host) return board(context, active.host, active.frame, active.mode);

    if (const auto mode = ui.raw<std::int32_t>(board_owner_, offsets(ui).mode);
        mode && (*mode == 0 || *mode == 5)) clear_board();
    return {};
}

Community::Socket Community::socket(const ReadContext& context, const ObjectRef& panel,
                                    std::size_t index, std::size_t count)
{
    auto& ui = context.ui;
    if (!ui.rendered(panel)) return {};
    const auto emblem = ui.child(panel, "WL_Emblem");
    const bool occupied = ui.rendered(emblem);
    const auto info = occupied ? face(ui, ui.child(emblem, "UIXCmnEmb")) : Face{};
    const bool leader = index == 0 || ui.rendered(ui.child(panel, "WL_Pnl_Pedestal_Leader")) ||
                        ui.rendered(ui.child(panel, "WL_Ins_Icon_Leader"));
    const auto value = info.name.empty() ? std::string{} : line(ui, panel, "WL_Lv");
    const auto where = format(context.language.text("board_socket"),
                             {std::to_string(index + 1), std::to_string(count)});
    const auto label = phrase({
        info.name.empty() ? context.language.text(occupied ? "board_occupied" : "empty_socket") : info.name,
        value.empty() ? std::string{} : format(context.language.text("lvl"), {value}),
        leader ? context.language.text("leader") : std::string{}, where});
    return {label, info.name, occupied};
}

Focus Community::board(const ReadContext& context, const ObjectRef& host,
                       const ObjectRef& frame, std::int32_t mode)
{
    auto& ui = context.ui;
    const auto& language = context.language;
    const auto& off = offsets(ui);
    const auto detail = ui.child(host, "WL_CommuBrdDetail");
    const auto title = ui.rendered(detail) ? line(ui, detail, "WL_Txt_Titl00") : std::string{};
    if (board_owner_ != host || board_frame_ != frame || (!title.empty() && title != board_title_)) {
        clear_board();
        board_owner_ = host;
        board_frame_ = frame;
        board_title_ = title;
    }
    const auto rows = ui.children(frame, "WL_PanelTbl");
    const auto count = active_count(ui, frame, rows);
    const auto panels = std::span(rows).first(count);
    const auto held = ui.raw<std::uint64_t>(frame, off.held);
    const auto animation = busy(ui, frame);
    const bool hold = held.has_value() && *held != 0;
    const bool changed_hand = held != hand_key_;
    if (changed_hand || animation != last_busy_) {
        next_snapshot_ = context.now;
        layout_until_ = context.now + 2s;
        last_busy_ = animation;
    }
    if (changed_hand) {
        hand_key_ = held;
        hand_name_.clear();
        next_hand_read_ = context.now;
        held_samples_ = 0;
    }
    if (hold && context.now >= next_hand_read_) {
        next_hand_read_ = context.now + 1s;
        const auto carrier = ui.child(frame, "WL_EmbCursorFrame");
        if (ui.rendered(carrier))
            hand_name_ = face(ui, ui.child(carrier, "UIXCmnEmb")).name;
    }
    if (mode == 7 && hold && changed_hand && hand_name_.empty()) queue(language.text("board_holding"));

    Focus focus{host};
    focus.screen = phrase({language.header(1), title});
    if (mode == 7) {
        const auto locations = geometry(ui, frame, panels);
        auto hovered = locations.hit();
        if (held == 0 && !locations.complete) {
            const auto native = ui.raw<std::int32_t>(host, off.hovered);
            if (native && *native > 0 && static_cast<std::size_t>(*native) <= count) {
                const auto slot = static_cast<std::size_t>(*native - 1);
                if (ui.rendered(rows[slot])) hovered = slot;
            }
        }
        if (hold) {
            if (changed_hand || (held_hover_ && (*held_hover_ >= count || !ui.rendered(rows[*held_hover_]))))
                held_hover_ = hovered;
            if (held_hover_ == hovered) {
                held_samples_ = 0;
            } else if (held_candidate_ != hovered) {
                held_candidate_ = hovered;
                held_samples_ = 1;
            } else if (++held_samples_ >= 2) {
                held_hover_ = hovered;
                held_samples_ = 0;
            }
            hovered = held_hover_;
        }
        const bool location_known = hovered || locations.complete;
        const auto selection = hovered ? socket(context, rows[*hovered], *hovered, count) : Socket{};
        auto item = hovered ? selection.label :
            (location_known ? language.text("board_free") : std::string{});
        if (hovered) {
            nearest_candidate_.clear();
            nearest_text_.clear();
            nearest_panel_.reset();
        } else if (location_known) {
            if (nearest_panel_ && (*nearest_panel_ >= count || !ui.rendered(rows[*nearest_panel_]))) {
                nearest_text_.clear();
                nearest_panel_.reset();
            }
            if (const auto* point = nearest(locations)) {
                const auto bearing = direction(context, locations, *point);
                if (!bearing.empty()) {
                    const auto next = format(language.text("board_nearest"),
                                             {socket(context, rows[point->slot], point->slot, count).label,
                                              bearing});
                    if (next != nearest_candidate_) {
                        nearest_candidate_ = next;
                        nearest_since_ = context.now;
                    }
                    if (nearest_text_.empty() || context.now - nearest_since_ >= 250ms) {
                        nearest_text_ = nearest_candidate_;
                        nearest_panel_ = point->slot;
                    }
                    append(item, nearest_text_);
                }
            } else {
                nearest_candidate_.clear();
                nearest_text_.clear();
                nearest_panel_.reset();
            }
        }

        const auto category = ui.raw<std::uint8_t>(frame, off.category);
        const auto source_category = ui.raw<std::uint8_t>(frame, off.source_category);
        const auto source_index = ui.raw<std::int32_t>(frame, off.source);
        std::optional<std::size_t> source;
        if (category && source_category && source_index && *source_index >= 0) {
            if (*source_category != *category) source = 0;
            else if (static_cast<std::size_t>(*source_index) <= count)
                source = static_cast<std::size_t>(*source_index);
        }
        const bool tutorial = ui.raw<std::uint8_t>(host, off.tutorial) == 1 &&
            (ui.raw<std::uint8_t>(host, off.sub_state) == 6 || ui.raw<std::uint8_t>(host, off.sub_state) == 7);
        if (animation == false) {
            focus.controls = language.text(action_key(tutorial, held.has_value() && location_known,
                                                      hold, selection.occupied, hovered, source));
        }
        const auto carrying = hold && !hand_name_.empty()
            ? format(language.text("board_holding_named"), {hand_name_}) : std::string{};
        // Repeating the same hint on every panel is noise; Controls still reads it on demand.
        if (focus.controls != hint_spoken_) {
            hint_spoken_ = focus.controls;
            hint_panel_ = hovered;
        }
        const bool with_hint = hint_panel_ == hovered;
        focus.item = phrase({carrying, item, with_hint ? focus.controls : std::string{}});
        if (hovered) focus.selection_key = std::to_string(*hovered);
        if (!focus.item.empty()) last_board_item_ = focus.item;

        if (!title.empty() && context.now >= next_snapshot_) {
            next_snapshot_ = context.now + (context.now < layout_until_ ? 250ms : 1s);
            std::vector<std::string> names;
            names.reserve(count);
            bool complete = count > 0;
            for (std::size_t i = 0; i < count; ++i) {
                auto observed = socket(context, rows[i], i, count);
                if (observed.label.empty() || (observed.occupied && observed.name.empty())) complete = false;
                names.push_back(std::move(observed.name));
            }
            observe_placement(context, std::move(names), held, hand_name_, source,
                              complete && animation == false);
            if (context.now <= stats_until_ && animation == false) {
                auto stats = board_summary(ui, detail);
                if (!stats.empty() && stats != board_stats_ && stats == stats_candidate_) {
                    queue(stats);
                    board_stats_ = stats;
                }
                stats_candidate_ = std::move(stats);
            }
        }
    } else if (mode == 12 || mode == 13 || mode == 14) {
        focus.item = focus.controls = language.text("board_action_tutorial");
    } else {
        focus.item = last_board_item_;
    }

    const auto subtitle = ui.child(host, "LinkBonusSubtitles");
    const auto spoken = ui.rendered(subtitle) ? line(ui, subtitle, "TextSelif") : std::string{};
    const auto subtitle_text = spoken.empty() ? spoken : phrase({line(ui, subtitle, "TextName"), spoken});
    if (subtitle_text != last_subtitle_) {
        last_subtitle_ = subtitle_text;
        queue(subtitle_text);
    }

    if (!title.empty() && count > 0 && mode != 2 && mode != 10 &&
        title != spoken_summary_ && title != pending_summary_) {
        if (full_repeat_) {
            std::string roster;
            for (std::size_t i = 0; i < count; ++i)
                append(roster, socket(context, rows[i], i, count).label, ". ");
            if (!roster.empty()) queue(phrase({board_summary(ui, detail), language.text("board_roster"), roster}));
        } else {
            queue(format(language.text("board_hint"), {std::to_string(count)}));
        }
        pending_summary_ = title;
        full_repeat_ = false;
        board_stats_ = board_summary(ui, detail);
    }
    for (const auto& text : pending_details_) append(focus.detail, text, ". ");
    return focus;
}

void Community::observe_placement(const ReadContext& context, std::vector<std::string> names,
                                  std::optional<std::uint64_t> held, std::string_view name,
                                  std::optional<std::size_t> source, bool ready)
{
    auto& state = placement_;
    if (!held) {
        state.candidate.clear();
        return;
    }
    if (*held != 0) {
        if (state.held != held || !state.hand) state.hand.emplace();
        if (!name.empty()) state.hand->name = name;
        state.hand->source = source;
        state.released.reset();
    } else if (state.held && *state.held != 0) {
        state.released = std::move(state.hand);
        state.hand.reset();
    }
    state.held = held;
    if (!ready || names.empty() || (state.hand && !state.hand->source)) {
        state.candidate.clear();
        return;
    }
    if (state.hand && *state.hand->source > 0 && *state.hand->source <= names.size()) {
        if (state.hand->name.empty()) {
            state.candidate.clear();
            return;
        }
        auto& source_name = names[*state.hand->source - 1];
        if (source_name.empty()) source_name = state.hand->name;
    }
    if (state.baseline.size() != names.size()) {
        state.baseline = std::move(names);
        state.candidate.clear();
        state.released.reset();
        return;
    }
    if (state.baseline == names && !state.released) {
        state.candidate.clear();
        return;
    }
    if (state.candidate != names) {
        state.candidate = std::move(names);
        state.candidate_since = context.now;
        return;
    }
    if (context.now - state.candidate_since < 200ms) return;

    const auto announce = [&](std::string_view kind, std::initializer_list<std::string_view> values) {
        auto key = "board_result_" + std::string(kind);
        queue(format(context.language.text(key), values));
    };
    std::vector<std::size_t> changed;
    for (std::size_t i = 0; i < names.size(); ++i)
        if (state.baseline[i] != names[i]) changed.push_back(i);

    if (changed.size() == 2 && state.baseline[changed[0]] == names[changed[1]] &&
                              state.baseline[changed[1]] == names[changed[0]]) {
        const auto first = changed[0];
        const auto second = changed[1];
        if (!names[first].empty() && !names[second].empty()) {
            announce("swapped", {names[first], names[second], std::to_string(first + 1)});
        } else {
            const auto target = names[first].empty() ? second : first;
            const auto previous = target == first ? second : first;
            announce("moved", {names[target], std::to_string(previous + 1), std::to_string(target + 1)});
        }
    } else {
        for (const auto target : changed) {
            const auto panel = std::to_string(target + 1);
            const auto& before = state.baseline[target];
            const auto& after = names[target];
            if (before.empty()) announce("placed", {after, panel});
            else if (after.empty()) announce("removed", {before, panel});
            else announce("replaced", {after, before, panel});
        }
        if (changed.empty() && state.released && state.released->source) {
            const auto from = *state.released->source;
            if (from > 0 && from <= names.size() && names[from - 1] == state.released->name &&
                !state.released->name.empty()) {
                announce("returned", {state.released->name, std::to_string(from)});
            } else if (from == 0) {
                announce("cancelled", {});
            }
        }
    }
    if (!changed.empty() || (state.released && state.released->source)) {
        stats_until_ = context.now + 2s;
        stats_candidate_.clear();
        layout_until_ = std::max(layout_until_, stats_until_);
    }
    state.baseline = std::move(names);
    state.candidate.clear();
    state.released.reset();
}

namespace {

bool translate(Unreal421& engine, const ObjectRef& cursor, float x, float y)
{
    const auto widget = engine.find("/Script/UMG.Widget");
    const auto function = engine.find("/Script/UMG.Widget:SetRenderTranslation");
    const auto header = engine.inspect(function);
    constexpr std::uint64_t parm = 0x80;
    constexpr std::uint64_t out = 0x100;
    constexpr std::uint64_t result = 0x400;
    constexpr std::uint32_t native = 0x400;
    if (!engine.live(cursor) || !widget || !engine.is_a(cursor, widget) || !header ||
        header->outer != widget.address || engine.parameter_size(function) != 2 * sizeof(float) ||
        !(engine.function_flags(function).value_or(0) & native)) return false;

    const auto parameters = engine.fields(function);
    const Field* input = nullptr;
    for (const auto& field : parameters) {
        if (!(field.flags & parm)) continue;
        if (input || field.kind != "StructProperty" || field.dimension != 1 ||
            field.offset != 0 || field.size != 2 * sizeof(float) || (field.flags & (out | result)))
            return false;
        input = &field;
    }
    if (!input) return false;
    const auto px = struct_member(engine, *input, "X");
    const auto py = struct_member(engine, *input, "Y");
    if (!px || !py || px->kind != "FloatProperty" || py->kind != "FloatProperty" || px->offset != 0 ||
        py->offset != sizeof(float) || px->size != sizeof(float) || py->size != sizeof(float)) return false;
    alignas(16) std::array parameters_value{x, y};
    return engine.call(cursor, function, parameters_value.data());
}

}

std::string Community::navigate(const ReadContext& context, std::uint16_t pressed)
{
    auto& ui = context.ui;
    if (context.transition || !engine_ || !board_owner_ || foreground_ != board_owner_) return {};
    int x = 0;
    int y = 0;
    // XInput D-pad press edges are local player input for the board cursor.
    switch (pressed & 0x000f) {
    case 0x0001: y = -1; break;
    case 0x0002: y = 1; break;
    case 0x0004: x = -1; break;
    case 0x0008: x = 1; break;
    default: return {};
    }

    const auto active = board_view(ui);
    if (active.host != board_owner_ || active.frame != board_frame_ || active.mode != 7 ||
        busy(ui, active.frame) != false) return {};
    const auto rows = ui.children(active.frame, "WL_PanelTbl");
    const auto count = active_count(ui, active.frame, rows);
    auto locations = geometry(ui, active.frame, std::span(rows).first(count));
    if (!locations.complete || locations.points.empty()) return {};

    const auto from = locations.hit();
    float ox = locations.x;
    float oy = locations.y;
    if (from) {
        const auto point = std::ranges::find(locations.points, *from, &Point::slot);
        ox = point->x;
        oy = point->y;
    }
    const Point* target = nullptr;
    float best = std::numeric_limits<float>::infinity();
    for (const auto& point : locations.points) {
        if (from == point.slot) continue;
        const auto dx = point.x - ox;
        const auto dy = point.y - oy;
        const auto along = dx * static_cast<float>(x) + dy * static_cast<float>(y);
        const auto sideways = std::abs(dx * static_cast<float>(y) - dy * static_cast<float>(x));
        const auto score = along + 2.0f * sideways;
        if (along > 0 && sideways <= 2.5f * along && score < best) {
            target = &point;
            best = score;
        }
    }
    if (!target) return context.language.text("board_edge");
    locations.x = target->x;
    locations.y = target->y;
    if (locations.hit() != target->slot || !translate(*engine_, locations.cursor, target->x, target->y))
        return {};
    const auto nx = coordinate(ui, locations.cursor, cursor_x);
    const auto ny = coordinate(ui, locations.cursor, cursor_y);
    if (nx && ny && std::abs(*nx - target->x) < 0.5f && std::abs(*ny - target->y) < 0.5f) {
        held_hover_ = target->slot;
        held_samples_ = 0;
    }
    return {};
}

void Community::request_repeat(Clock::time_point now)
{
    if (!board_owner_ || foreground_ != board_owner_) return;
    full_repeat_ = repeat_at_ && now - *repeat_at_ <= 4s;
    repeat_at_ = now;
    spoken_summary_.clear();
    pending_summary_.clear();
}

void Community::queue(std::string text)
{
    if (!text.empty() && std::ranges::find(pending_details_, text) == pending_details_.end())
        pending_details_.push_back(std::move(text));
}

void Community::set_foreground(const Focus& focus, bool announced)
{
    foreground_ = focus.owner;
    if (announced && foreground_ == board_owner_) {
        if (!pending_summary_.empty()) spoken_summary_ = std::move(pending_summary_);
        pending_summary_.clear();
        pending_details_.clear();
    }
}

void Community::clear_board()
{
    const auto foreground = foreground_;
    reset();
    foreground_ = foreground;
}

void Community::reset()
{
    *this = Community(engine_);
}

}
