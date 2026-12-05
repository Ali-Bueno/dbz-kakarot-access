#include "census.h"

#include <set>
#include <sstream>

namespace kakarot::native {
namespace {

// The game's plain text class plus the UMG bases; the index files subclasses under their ancestors.
constexpr std::string_view text_classes[]{"CFUIMultiLineTextBox", "TextBlock", "RichTextBlock", "CFExtendRichTextBlock"};
// ESlateVisibility values that draw the widget: Visible, HitTestInvisible, SelfHitTestInvisible.
bool draws(std::optional<std::uint8_t> visibility)
{
    return visibility && (*visibility == 0 || *visibility == 3 || *visibility == 4);
}

}

std::string screen_census(Unreal421& engine, UnrealUi& ui, std::string_view adapter, const Focus& focus)
{
    std::ostringstream out;
    out << "adapter: " << (adapter.empty() ? "none" : adapter) << '\n'
        << "focus: screen=\"" << focus.screen << "\" item=\"" << focus.item << "\" value=\""
        << focus.value << "\" detail=\"" << focus.detail << "\"\n"
        << "owner: " << (focus.owner ? ui.path(focus.owner) : std::string("none")) << "\n\n"
        << "S = on screen through the viewport tree; v = visible on its own only (render target or parked)\n";
    unsigned listed{};
    std::set<std::string> roots;
    for (const auto name : text_classes) {
        unsigned total{}, drawn{};
        for (const auto& widget : engine.instances(name)) {
            ++total;
            const bool shown = ui.on_screen(widget);
            if (!shown && !draws(ui.visibility(widget))) continue;
            ++drawn;
            const auto text = ui.text(widget);
            if (text.empty()) continue;
            const auto path = ui.path(widget);
            out << (shown ? "S " : "v ") << path << " | " << text << '\n';
            // The user widget that owns this text: the path before its first WidgetTree.
            if (const auto tree = path.find(".WidgetTree"); tree != std::string::npos)
                roots.insert(path.substr(0, tree));
            ++listed;
        }
        out << "# " << name << ": " << total << " instances, " << drawn << " drawn\n";
    }
    out << '\n' << listed << " text widgets listed\n\n"
        << "# owning widgets: visibility (0 Visible, 1 Collapsed, 2 Hidden, 3 HitTestInvisible, "
           "4 SelfHitTestInvisible), in viewport\n";
    for (const auto& root : roots) {
        const auto object = engine.find(root);
        const auto visibility = object ? ui.visibility(object) : std::nullopt;
        const auto viewport = object ? ui.in_viewport(object) : std::nullopt;
        out << root << " | vis " << (visibility ? std::to_string(*visibility) : std::string("?"))
            << " | viewport " << (viewport ? (*viewport ? "yes" : "no") : "?")
            << " | rendered " << (object && ui.rendered(object) ? "yes" : "no") << " | class "
            << (object ? ui.kind(object) : std::string("?")) << '\n';
    }
    return out.str();
}

}
