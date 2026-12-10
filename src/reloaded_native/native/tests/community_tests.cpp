#include "../community.h"
#include "../emblem_names.h"

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>

using namespace kakarot;
using namespace kakarot::native;

namespace {

void require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

struct CommunityUi final : Ui {
    struct Node {
        ObjectRef object;
        std::string type;
        std::string label;
        bool shown{true};
        std::map<std::string, ObjectRef, std::less<>> children;
        std::map<std::string, std::vector<ObjectRef>, std::less<>> arrays;
        std::map<std::uint32_t, std::vector<std::byte>> bytes;
    };
    bool hd_version{};
    std::map<std::uint32_t, Node> nodes;

    ObjectRef add(std::string type, std::string label = {})
    {
        const auto id = static_cast<std::uint32_t>(nodes.size() + 1);
        ObjectRef object{id, id * 0x1000u, 1, 1, id};
        nodes.emplace(id, Node{object, std::move(type), std::move(label)});
        return object;
    }
    ObjectRef sub(ObjectRef owner, std::string_view member, std::string label = {})
    {
        const auto child = add("Widget", std::move(label));
        node(owner).children.emplace(member, child);
        return child;
    }
    template<class T> void set(ObjectRef owner, std::uint32_t offset, T value)
    {
        auto& bytes = node(owner).bytes[offset];
        bytes.resize(sizeof(value));
        std::memcpy(bytes.data(), &value, sizeof(value));
    }
    Node& node(ObjectRef object) { return nodes.at(object.index); }
    const Node& node(ObjectRef object) const { return nodes.at(object.index); }
    bool hd() const override { return hd_version; }
    bool live(const ObjectRef& object) const override
    {
        const auto found = nodes.find(object.index);
        return object && found != nodes.end() && found->second.object == object;
    }
    ObjectRef capture(std::uintptr_t) override { return {}; }
    ObjectRef find(std::string_view) override { return {}; }
    std::vector<ObjectRef> instances(std::string_view type) override
    {
        std::vector<ObjectRef> result;
        for (const auto& [id, value] : nodes)
            if (value.type == type) result.push_back(value.object);
        return result;
    }
    ObjectRef child(const ObjectRef& owner, std::string_view name) override
    {
        if (!live(owner)) return {};
        const auto& members = node(owner).children;
        const auto found = members.find(name);
        return found == members.end() ? ObjectRef{} : found->second;
    }
    std::vector<ObjectRef> children(const ObjectRef& owner, std::string_view name) override
    {
        if (!live(owner)) return {};
        const auto& arrays = node(owner).arrays;
        const auto found = arrays.find(name);
        return found == arrays.end() ? std::vector<ObjectRef>{} : found->second;
    }
    std::optional<std::int64_t> integer(const ObjectRef&, std::string_view) override { return {}; }
    std::string property_text(const ObjectRef&, std::string_view) override { return {}; }
    std::string name(const ObjectRef&) override { return {}; }
    std::string kind(const ObjectRef& object) override
    {
        return live(object) ? node(object).type : std::string{};
    }
    std::string path(const ObjectRef&) override { return {}; }
    std::string text(const ObjectRef& object) override
    {
        return live(object) ? node(object).label : std::string{};
    }
    std::optional<std::uint8_t> visibility(const ObjectRef& object) override
    {
        if (!live(object)) return {};
        return node(object).shown ? std::uint8_t{0} : std::uint8_t{1};
    }
    bool on_screen(const ObjectRef& object) override { return live(object) && node(object).shown; }
    bool rendered(const ObjectRef& object) override { return on_screen(object); }
    bool read_bytes(const ObjectRef& owner, std::uint32_t offset,
                    std::span<std::byte> output) const override
    {
        if (!live(owner)) return false;
        const auto& bytes = node(owner).bytes;
        const auto found = bytes.find(offset);
        if (found == bytes.end() || found->second.size() != output.size()) return false;
        std::memcpy(output.data(), found->second.data(), output.size());
        return true;
    }
};

void board_reads_placement_cursor_and_yields_to_grid(const Language& language, bool hd)
{
    CommunityUi ui;
    ui.hd_version = hd;
    Community reader;
    const auto board = ui.add("Start_Commu_Brd_C");
    const auto frame = ui.sub(board, "WL_BrdFrame");
    const auto cursor = ui.sub(frame, "WL_PanelCursor");
    const auto panel_one = ui.add("Brd_Emb_C");
    const auto panel_two = ui.add("Brd_Emb_C");
    const auto detail = ui.sub(board, "WL_CommuBrdDetail");
    ui.sub(detail, "WL_Txt_Titl00", "Z Warrior Community");
    ui.node(frame).arrays["WL_PanelTbl"] = {panel_one, panel_two};

    const auto mode = hd ? 0x538u : 0x500u;
    ui.set(board, mode, 7);
    ui.set(board, hd ? 0x610u : 0x5d8u, 1);
    ui.set(frame, hd ? 0x660u : 0x628u, 2);
    ui.set(frame, hd ? 0x7e0u : 0x7b8u, std::uint64_t{4});
    const auto busy = hd ? 0x540u : 0x508u;
    ui.set(frame, busy, 0);
    ui.set(frame, busy + 4, 0);
    ui.set(frame, busy + 8, 0);
    const auto extent = hd ? 0x458u : 0x420u;
    ui.set(frame, extent, 6.0f);
    ui.set(frame, extent + 4, 6.0f);
    for (unsigned offset = extent + 8; offset <= extent + 20; offset += 4) ui.set(frame, offset, 0.0f);
    for (const auto panel : {panel_one, panel_two}) {
        const auto base = hd ? 0x428u : 0x3f0u;
        const auto layout = hd ? 0x588u : 0x550u;
        ui.set(panel, base, 0.0f);
        ui.set(panel, base + 4, 0.0f);
        ui.set(panel, layout, panel == panel_two ? 65.0f : 0.0f);
        ui.set(panel, layout + 4, 0.0f);
    }
    ui.set(cursor, 0x90, 65.0f);
    ui.set(cursor, 0x94, 0.0f);

    const ReadContext context{ui, language, {}, true};
    auto focus = reader.read(context);
    require(focus.owner == board && focus.item == phrase({language.text("empty_socket"), "panel 2 of 2",
                                                         language.text("board_action_place")}),
            "placing an emblem uses the rendered hit test");
    ui.node(panel_two).shown = false;
    reader.read(context);
    focus = reader.read(context);
    require(focus.item.find("panel 2 of 2") == std::string::npos, "a hidden socket cannot win the hit test");

    const auto grid = ui.add("Start_Commu_Emb_C");
    const auto slots = ui.sub(grid, "EmbList");
    const auto first = ui.add("EmblemSlot");
    const auto second = ui.add("EmblemSlot");
    ui.sub(second, "Icon_New");
    ui.node(slots).arrays["EmbAry"] = {first, second};
    ui.set(slots, hd ? 0x424u : 0x3ecu, hd ? 22 : 1);
    if (hd) {
        ui.set(slots, 0x408, 1);
        ui.set(slots, 0x40c, 0);
        ui.set(slots, 0x410, 7);
    }
    ui.set(board, mode, 10);
    focus = reader.read(context);
    require(focus.owner == grid && focus.item.find(language.text("new_label")) != std::string::npos,
            "mode 10 yields to the owned foreground grid and reads its rendered selection");
    ui.set(board, mode, 2);
    require(reader.read(context).owner == grid, "provisional board mode yields to a populated grid");
    ui.set(board, mode, 12);
    focus = reader.read(context);
    require(focus.owner == board && focus.item == language.text("board_action_tutorial"),
            "tutorial mode owns the board without reading a parked cursor");
    ui.set(board, mode, 0);
    ui.node(grid).shown = false;
    require(!reader.read(context).owner, "a closed board and grid release the reader");
}

}

void emblems_name_their_character()
{
    const auto name = [](std::string_view code) {
        return emblem_name("/Game/Art/UI/Charicon_Ev/Ev_" + std::string(code)).name;
    };
    require(name("Kme00_00_00") == "Turtle" && name("Geg00_00_00") == "Guru" && name("God00_00_00") != "Guru",
            "portrait codes name the character shown");
    require(name("A1800_00_00") == "Android 18" && name("Zzz99_00_00") == "Zzz99", "unknown codes stay visible");
}

int main(int argc, char** argv)
{
    emblems_name_their_character();
    require(argc == 2, "pass the mod language directory");
    Language language;
    require(language.load(argv[1], "en"), "failed to load the English mod strings");
    board_reads_placement_cursor_and_yields_to_grid(language, false);
    board_reads_placement_cursor_and_yields_to_grid(language, true);
    std::cout << "Community fixtures passed\n";
}
