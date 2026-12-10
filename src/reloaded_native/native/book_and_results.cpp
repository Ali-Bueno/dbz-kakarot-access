#include "book_and_results.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>

namespace kakarot::native {
namespace {

using namespace std::chrono_literals;

std::optional<Field> field_of(Unreal421& engine, const ObjectRef& object, std::string_view member)
{
    if (!engine.live(object)) return {};
    const auto field = engine.field(engine.capture(object.type), member);
    if (!field || field->dimension != 1 || !engine.field_live(field->descriptor)) return {};
    return field;
}

std::optional<Field> nested_field(Unreal421& engine, const Field& outer, std::string_view member)
{
    if (outer.kind != "StructProperty" || !engine.field_live(outer.descriptor)) return {};
    const auto structure = engine.capture(engine.property_type(outer));
    auto field = engine.field(structure, member);
    if (!field || field->dimension != 1 || !engine.field_live(field->descriptor) ||
        field->offset > outer.size || field->size > outer.size - field->offset) return {};
    return field;
}

ObjectRef resource(Unreal421& engine, const ObjectRef& image)
{
    const auto brush = field_of(engine, image, "Brush");
    if (!brush || engine.name_of(engine.capture(engine.property_type(*brush))) != "SlateBrush") return {};
    const auto property = nested_field(engine, *brush, "ResourceObject");
    if (!property || property->kind != "ObjectProperty" || property->size != sizeof(std::uintptr_t))
        return {};
    return engine.capture(kakarot::read<std::uintptr_t>(
        image.address + brush->offset + property->offset).value_or(0));
}

void scalar_parameters(Unreal421& engine, const ObjectRef& material, BookAndResults::Atlas& atlas)
{
    const auto field = field_of(engine, material, "ScalarParameterValues");
    if (!field || field->kind != "ArrayProperty" || field->size != sizeof(UnrealArray)) return;
    const auto array = kakarot::read<UnrealArray>(material.address + field->offset);
    const auto element = engine.inner_property(*field);
    if (!array || !element || !array->data || array->count < 1 || array->count > array->capacity ||
        array->count > 512 || element->size > 256 || element->dimension != 1) return;
    const auto info = nested_field(engine, *element, "ParameterInfo");
    const auto number = nested_field(engine, *element, "ParameterValue");
    if (!info || !number || number->kind != "FloatProperty" || number->size != sizeof(float)) return;
    const auto name = nested_field(engine, *info, "Name");
    if (!name || name->kind != "NameProperty" || name->size != sizeof(NameId)) return;
    const auto total = static_cast<std::uintptr_t>(array->count) * element->size;
    if (array->data > std::numeric_limits<std::uintptr_t>::max() - total) return;
    for (std::int32_t i = 0; i < array->count; ++i) {
        const auto address = array->data + static_cast<std::uintptr_t>(i) * element->size;
        const auto id = kakarot::read<NameId>(address + info->offset + name->offset);
        if (!id) continue;
        auto key = engine.name(*id);
        std::ranges::transform(key, key.begin(), [](unsigned char c) {
            return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : static_cast<char>(c);
        });
        std::optional<float>* slot = nullptr;
        if (key == "num") slot = &atlas.index;
        else if (key == "columns") slot = &atlas.columns;
        else if (key == "rows") slot = &atlas.rows;
        if (!slot || *slot) continue;
        const auto value = kakarot::read<float>(address + number->offset);
        if (value && std::isfinite(*value)) *slot = value;
    }
}

std::optional<unsigned> atlas_slot(const BookAndResults::Atlas& atlas, unsigned expected, bool fallback)
{
    // The atlas "Alpha" parameter is not opacity: every glyph inherits the template's 0
    // (Ins_Rate_S/M, Ins_Num_Result02). Only the per-widget MID carries a real value.
    if (!atlas.dynamic || !atlas.index || !std::isfinite(*atlas.index) || *atlas.index < 0) return {};
    if (atlas.columns && atlas.rows) {
        if (*atlas.columns < 1 || *atlas.rows < 1 ||
            std::abs(*atlas.columns * *atlas.rows - static_cast<float>(expected)) >= 0.01f) return {};
    } else if (!fallback) {
        return {};
    }
    const auto position = *atlas.index * static_cast<float>(expected);
    const auto index = std::round(position);
    if (!std::isfinite(position) || index < 0 || index >= static_cast<float>(expected) ||
        std::abs(position - index) >= 0.1f) return {};
    return static_cast<unsigned>(index);
}

constexpr std::array<std::string_view, 6> detail_rows{
    "Quest_Main_Clear_Detail00", "Quest_Main_Clear_Detail01", "Quest_Main_Clear_Detail02",
    "Quest_Main_Clear_Detail03", "Quest_Main_Clear_Detail04", "Quest_Main_Clear_Detail05",
};
// Long enough for the breakdown to open after the button.
constexpr auto details_open_time = 700ms;

std::string detail_key(std::size_t bar, std::size_t row)
{
    return "detail/" + std::to_string(bar) + "/" + std::to_string(row);
}

bool roam(Ui& ui)
{
    const auto minimap = ui.at_path(ui.root(UiRoot::Field), {"MapMng", "MinimapIns"});
    if (ui.rendered(minimap)) return true;
    return static_cast<bool>(ui.first_on_screen("AT_UIMiniMapRadar"));
}

bool page_painted(Ui& ui, Unreal421* engine, const ObjectRef& page)
{
    const auto visible = ui.visibility(page);
    if (!visible || (*visible != 0 && *visible != 3 && *visible != 4)) return false;
    if (!engine) return true;
    const auto opacity = field_of(*engine, page, "RenderOpacity");
    if (!opacity || opacity->kind != "FloatProperty" || opacity->size != sizeof(float)) return true;
    const auto value = ui.raw<float>(page, opacity->offset);
    return !value || (std::isfinite(*value) && *value >= 0.05f);
}

std::string page_text(Ui& ui, Unreal421* engine, const ObjectRef& page,
                      std::initializer_list<std::string_view> fields)
{
    for (const auto field : fields) {
        const auto node = ui.child(page, field);
        if (!page_painted(ui, engine, node)) continue;
        auto text = ui.rendered(node) ? ui.active_text(node) : ui.text(node);
        if (!text.empty()) return text;
    }
    return {};
}

ObjectRef page_child(Ui& ui, const ObjectRef& host, std::initializer_list<std::string_view> fields)
{
    for (const auto field : fields)
        if (auto object = ui.child(host, field)) return object;
    return {};
}

struct BookPages {
    ObjectRef actor;
    std::array<ObjectRef, 2> spread;
    std::array<ObjectRef, 2> memo;
};

BookPages book_pages(Ui& ui)
{
    const auto actor = ui.at_path(ui.root(UiRoot::MenuManager), {"m_xCompZMenu", "BookActor"});
    return {actor, {ui.child(actor, "m_LeftTex"), ui.child(actor, "m_RightTex")},
                   {ui.child(actor, "m_MemoLeftTex"), ui.child(actor, "m_MemoRightTex")}};
}

bool is_page(Ui& ui, Unreal421* engine, const ObjectRef& page, const BookPages& active, bool memo)
{
    if (!page_painted(ui, engine, page)) return false;
    // A page may be rendered to a texture even when the menu remembers a different spread.
    // Where available, bind the page to the texture currently on the book actor itself.
    const auto target = ui.child(page, "RenderTarget");
    const auto& targets = memo ? active.memo : active.spread;
    if (targets[0] || targets[1]) return target && (target == targets[0] || target == targets[1]);
    if (memo && (active.spread[0] || active.spread[1])) return false;
    return true;
}

Focus memo_view(Ui& ui, Unreal421* engine, const BookPages& active)
{
    for (const auto& page : ui.instances("CompZ_Memo_C")) {
        if (!is_page(ui, engine, page, active, true)) continue;
        auto body = page_text(ui, engine, page, {"TextBox_Memo", "Txt_Detail", "Txt_Memo"});
        if (!body.empty()) return {page, page_text(ui, engine, page, {"TextBox_Title", "Txt_Title"}),
                                   std::move(body)};
    }
    return {};
}

Focus detail_view(Ui& ui, Unreal421* engine, const BookPages& active)
{
    std::string name;
    std::string category;
    std::string body;
    std::string detail_heading;
    ObjectRef owner;
    for (const auto type : {"CompZ_Page_Detail_R_C", "CompZ_Page_Img_C"}) {
        for (const auto& page : ui.instances(type)) {
            if (!is_page(ui, engine, page, active, false)) continue;
            if (name.empty())
                name = page_text(ui, engine, page_child(ui, page, {"m_Name", "CompZ_Name"}),
                                 {"m_Name", "Txt_Name"});
            if (category.empty())
                category = page_text(ui, engine, page_child(ui, page, {"m_Category", "CompZ_Temp_L"}),
                                     {"m_Text", "Txt_Category"});
            if (body.empty()) {
                auto detail = page_child(ui, page, {"CompZ_Detail00", "m_Detail"});
                if (!detail) {
                    const auto parts = ui.children(page, "m_Detail");
                    if (!parts.empty()) detail = parts.front();
                }
                body = page_text(ui, engine, detail, {"m_Text", "Txt_Text", "m_TextCond", "Txt_Cond"});
                if (!body.empty())
                    detail_heading = page_text(ui, engine, detail, {"m_Title", "Txt_Title_Detail"});
            }
            if (!owner && (!name.empty() || !body.empty())) owner = page;
        }
    }
    return {owner, std::move(category), std::move(name), phrase({detail_heading, body})};
}

Focus list_view(Ui& ui, Unreal421* engine, const BookPages& active)
{
    Focus focus;
    for (const auto type : {"CompZ_Page_Items_L_C", "CompZ_Page_Items_R_C", "CompZ_Page_Contents00_C"}) {
        for (const auto& host : ui.instances(type)) {
            if (!is_page(ui, engine, host, active, false)) continue;
            auto owner = page_child(ui, host, {"UICompZItems", "CompZ_Items"});
            if (!owner) owner = host;
            const auto ctrl = ui.child(owner, "ListController");
            for (const auto& row : ui.children(ctrl, "Item_List")) {
                if (!page_painted(ui, engine, row) ||
                    !page_painted(ui, engine, ui.child(row, "Canvas_Cursor"))) continue;
                const auto label = page_text(ui, engine, row, {"TextBox_Label", "Txt_List", "TextBox_Label_DAIMA"});
                if (label.empty()) continue;
                if (focus.owner) return {};
                focus.owner = host;
                focus.screen = phrase({page_text(ui, engine, owner,
                    {"TextBox_Title", "Txt_Title", "TextBox_Title_DAIMA", "TextBox_Contents", "Txt_Caterory00"}),
                    page_text(ui, engine, owner, {"TextBox_Items", "Txt_Category01"})});
                focus.item = phrase({label,
                    page_text(ui, engine, row, {"TextBox_Num", "Txt_Num", "TextBox_Num_DAIMA"})});
                focus.selection_key = std::to_string(row.generation);
            }
        }
    }
    return focus;
}

}

Focus BookAndResults::book(const ReadContext& context)
{
    auto& ui = context.ui;
    const auto active = book_pages(ui);
    Focus focus;
    if (!context.transition && !roam(ui) && ui.integer(active.actor, "bHidden") != 1) {
        focus = memo_view(ui, engine_, active);
        if (!focus.owner) focus = detail_view(ui, engine_, active);
        if (!focus.owner) focus = list_view(ui, engine_, active);
    }
    if (focus.owner != book_page_) {
        book_page_ = focus.owner;
        book_heading_ = focus.screen;
        pending_heading_.clear();
        heading_polls_ = 0;
    }
    if (!focus.owner) return focus;
    if (!focus.screen.empty() && focus.screen != book_heading_) {
        if (focus.screen != pending_heading_) {
            pending_heading_ = focus.screen;
            heading_polls_ = 1;
            return Focus{focus.owner};
        }
        if (++heading_polls_ < 2) return Focus{focus.owner};
        book_heading_ = focus.screen;
    }
    pending_heading_.clear();
    heading_polls_ = 0;
    focus.screen = phrase({context.language.text("compz_title"), book_heading_});
    return focus;
}

BookAndResults::Atlas BookAndResults::atlas(Ui& ui, const ObjectRef& image)
{
    if (!ui.rendered(image)) return {};
    if (atlas_reader_) return atlas_reader_(ui, image);
    if (!engine_) return {};
    auto material = resource(*engine_, image);
    Atlas sample;
    sample.dynamic = ui.kind(material) == "MaterialInstanceDynamic";
    for (unsigned i = 0; material && i < 3; ++i) {
        scalar_parameters(*engine_, material, sample);
        material = ui.child(material, "Parent");
    }
    return sample;
}

std::string BookAndResults::rank(Ui& ui, const ObjectRef& owner)
{
    constexpr std::string_view ranks[] = {"S", "A", "B"};
    const auto value = atlas_slot(atlas(ui, ui.child(owner, "Image_Rank")), 3, true);
    return value ? std::string(ranks[*value]) : std::string{};
}

std::string BookAndResults::digits(Ui& ui, const ObjectRef& owner)
{
    std::vector<std::pair<unsigned, char>> digits;
    for (const auto& image : ui.children(owner, "Image_PercentageList")) {
        if (!ui.rendered(image)) continue;
        // An image still on the shared template material is an undriven, transparent placeholder.
        const auto sample = atlas(ui, image);
        if (!sample.dynamic) continue;
        const auto digit = atlas_slot(sample, 10, false);
        if (!digit) return {};
        const auto name = ui.name(image);
        const auto suffix = name.rfind('_');
        if (suffix == std::string::npos || suffix + 1 == name.size()) return {};
        unsigned position = 0;
        const auto parsed = std::from_chars(name.data() + suffix + 1, name.data() + name.size(), position);
        if (parsed.ec != std::errc{} || parsed.ptr != name.data() + name.size()) return {};
        if (std::ranges::find(digits, position, &std::pair<unsigned, char>::first) != digits.end()) return {};
        digits.emplace_back(position, static_cast<char>('0' + *digit));
    }
    std::ranges::sort(digits);
    std::string value;
    for (const auto& [position, digit] : digits) value += digit;
    return value;
}

std::string BookAndResults::detail_line(Ui& ui, const ObjectRef& row)
{
    return phrase({ui.first_text(row, {"TextBox_Detail", "Txt_List"}), digits(ui, row), rank(ui, row)});
}

std::vector<std::string> BookAndResults::result_lines(const ReadContext& context, bool details_only)
{
    auto& ui = context.ui;
    std::vector<std::string> lines;
    const auto append = [&](std::string text) {
        if (!text.empty()) lines.push_back(std::move(text));
    };
    for (const auto& bar : ui.children(results_owner_, "UIClearBar_List")) {
        if (!ui.rendered(bar)) continue;
        if (!details_only) append(phrase({ui.first_text(bar, {"TextBox_Item", "Txt_List"}), rank(ui, bar)}));
        for (const auto member : detail_rows) {
            const auto row = ui.child(bar, member);
            if (ui.rendered(row)) append(detail_line(ui, row));
        }
    }
    const auto total = ui.child(results_owner_, "UIQuestMainClearRank");
    if (!details_only && ui.rendered(total)) {
        if (const auto letter = rank(ui, total); !letter.empty())
            append(phrase({context.language.text("results_total"), letter}));
    }
    return lines;
}

std::string BookAndResults::results_input(const ReadContext& context, int step, bool details)
{
    if (!context.ui.rendered(results_owner_)) return {};
    if (details) {
        details_due_ = context.now + details_open_time;
        const auto bars = context.ui.children(results_owner_, "UIClearBar_List").size();
        for (std::size_t i = 0; i < bars; ++i)
            for (std::size_t j = 0; j < std::size(detail_rows); ++j) reported_.insert(detail_key(i, j));
    }
    if (step) {
        details_due_.reset();
        const auto lines = result_lines(context, false);
        if (lines.empty()) return {};
        if (step > 0) result_line_ = result_line_ >= lines.size() ? 1 : result_line_ + 1;
        else result_line_ = result_line_ < 2 || result_line_ > lines.size() ? lines.size() : result_line_ - 1;
        return phrase({lines[result_line_ - 1], format(context.language.text("status_pos"),
                      {std::to_string(result_line_), std::to_string(lines.size())})});
    }
    if (!details_due_ || context.now < *details_due_) return {};
    details_due_.reset();
    std::string text;
    for (const auto& line : result_lines(context, true)) text = phrase({text, line});
    return text;
}

Focus BookAndResults::results(const ReadContext& context)
{
    auto& ui = context.ui;
    pending_lines_.clear();
    if (context.transition || roam(ui)) {
        clear_results();
        return {};
    }
    auto host = ui.child(ui.root(UiRoot::Field), "QuestMainClear");
    if (!ui.rendered(host)) host = ui.first_on_screen("Quest_Main_Clear_C");
    if (host != results_owner_) {
        clear_results();
        results_owner_ = host;
    }
    if (!host) return {};

    Focus focus{host};
    focus.interrupt = false;
    focus.no_requeue = false;
    if (!results_start_) results_start_ = quiet_since_ = context.now;
    const bool expired = context.now - *results_start_ >= 5s;
    // The breakdown is drawn complete; it has no reveal to wait for.
    const bool details_expired = context.now - *results_start_ >= 1500ms;
    const auto append = [&](std::string key, std::string text) {
        if (text.empty() || reported_.contains(key)) return;
        pending_lines_.push_back(std::move(key));
        focus.announcements.push_back(std::move(text));
    };
    append("screen", context.language.header(6));
    const auto bars = ui.children(host, "UIClearBar_List");
    for (std::size_t i = 0; i < bars.size(); ++i) {
        const auto& bar = bars[i];
        if (!ui.rendered(bar)) continue;
        const auto name = ui.first_text(bar, {"TextBox_Item", "Txt_List"});
        auto key = "bar/" + std::to_string(i);
        if (!name.empty() && !reported_.contains(key)) {
            const auto letter = rank(ui, bar);
            if (!letter.empty() || expired) append(std::move(key), phrase({name, letter}));
        }
        for (std::size_t j = 0; j < std::size(detail_rows); ++j) {
            key = detail_key(i, j);
            if (reported_.contains(key)) continue;
            const auto row = ui.child(bar, detail_rows[j]);
            if (!ui.rendered(row)) continue;
            const auto label = ui.first_text(row, {"TextBox_Detail", "Txt_List"});
            if (label.empty()) continue;
            const auto letter = rank(ui, row);
            if (letter.empty() && !details_expired) continue;
            append(std::move(key), phrase({j == 0 ? name : std::string{}, label, digits(ui, row), letter}));
        }
    }
    const auto total = ui.child(host, "UIQuestMainClearRank");
    if (ui.rendered(total) && !reported_.contains("total")) {
        if (const auto letter = rank(ui, total); !letter.empty())
            append("total", phrase({context.language.text("results_total"), letter}));
    }
    if (focus.announcements.empty()) {
        visible_lines_.clear();
        return focus;
    }
    if (focus.announcements != visible_lines_) {
        visible_lines_ = focus.announcements;
        quiet_since_ = context.now;
    }
    if (!expired && context.now - quiet_since_ < 600ms) {
        focus.announcements.clear();
        pending_lines_.clear();
    }
    return focus;
}

void BookAndResults::set_foreground(const Focus& focus, bool announced)
{
    if (!announced || focus.owner != results_owner_ || pending_lines_.empty()) return;
    reported_.insert(pending_lines_.begin(), pending_lines_.end());
    pending_lines_.clear();
    visible_lines_.clear();
    results_start_.reset();
}

void BookAndResults::clear_results()
{
    results_owner_ = {};
    results_start_.reset();
    visible_lines_.clear();
    reported_.clear();
    pending_lines_.clear();
    details_due_.reset();
    result_line_ = 0;
}

void BookAndResults::reset()
{
    book_page_ = {};
    book_heading_.clear();
    pending_heading_.clear();
    heading_polls_ = 0;
    clear_results();
}

}
