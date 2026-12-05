#include "census.h"

#include "descriptions.h"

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
            // Parent chain: name(class) visibility/rendered, then whether the top is in the viewport.
            out << "    chain:";
            auto link = widget;
            for (int depth = 0; link && depth < 24; ++depth) {
                const auto visibility = ui.visibility(link);
                out << ' ' << ui.name(link) << '(' << ui.kind(link) << ")v"
                    << (visibility ? std::to_string(*visibility) : std::string("?"))
                    << (ui.rendered(link) ? "r" : "-");
                const auto up = ui.visual_parent(link);
                if (!up) {
                    const auto viewport = ui.in_viewport(link);
                    out << " [top, viewport " << (viewport ? (*viewport ? "yes" : "no") : "?") << ']';
                }
                link = up;
            }
            out << '\n';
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

    // What the audio-description reader looks at: pre-rendered movies and level sequences.
    const auto world = engine.current_world();
    const auto yes_no = [](std::optional<bool> value) {
        return value ? (*value ? "yes" : "no") : "?";
    };
    const auto seconds = [](std::optional<double> value) {
        return value ? std::to_string(*value) : std::string("?");
    };
    out << "\n# cinematics (description id, playing, seconds)\n";
    bool described_player = false;
    for (const auto& actor : ui.instances("PreRenderDemoActor")) {
        const auto player = ui.child(actor, "ManaPlayer");
        const auto source = player ? ui.movie_source(player) : ObjectRef{};
        const auto movie = source ? ui.path(source) : std::string("?");
        out << "movie " << ui.path(actor) << " | this world " << (engine.world_for(actor) == world ? "yes" : "no")
            << " | player " << (player ? ui.kind(player) : std::string("none")) << " | source " << movie
            << " | id " << cinematic_id(movie) << " | playing " << yes_no(player ? ui.playback_active(player) : std::nullopt)
            << " | t " << seconds(player ? ui.playback_time(player, true) : std::nullopt) << '\n';
        if (!player || described_player) continue;
        described_player = true;
        // The player's own functions and their parameters: why its clock does not read.
        for (const auto& member : engine.fields(engine.capture(player.type))) {
            if (member.kind != "Function") continue;
            const auto id = engine.field_name(member.descriptor);
            const auto function = member.descriptor.object;
            out << "  fn " << (id ? engine.name(*id) : std::string("?")) << " size "
                << engine.parameter_size(function).value_or(0) << ':';
            for (const auto& parameter : engine.fields(function)) {
                const auto pid = engine.field_name(parameter.descriptor);
                out << ' ' << (pid ? engine.name(*pid) : std::string("?")) << '=' << parameter.kind << '/'
                    << parameter.size << ((parameter.flags & 0x400) ? "(ret)" : "");
            }
            out << '\n';
        }
    }
    for (const auto& actor : ui.instances("LevelSequenceActor")) {
        if (engine.world_for(actor) != world) continue;
        const auto player = ui.child(actor, "SequencePlayer");
        const auto asset = player ? ui.child(player, "Sequence") : ObjectRef{};
        out << "sequence " << ui.path(actor) << " | asset " << (asset ? ui.name(asset) : std::string("none"))
            << " | id " << cinematic_id(ui.path(actor)) << " | playing "
            << yes_no(player ? ui.playback_active(player) : std::nullopt) << " | t "
            << seconds(player ? ui.playback_time(player, false) : std::nullopt) << '\n';
    }
    return out.str();
}

}
