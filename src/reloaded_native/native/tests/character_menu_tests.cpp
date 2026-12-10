#include "../character_menus.h"
#include "../hud.h"

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>

using namespace kakarot;
using namespace kakarot::native;
using namespace std::chrono_literals;

namespace {

void require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

struct FixtureUi final : Ui {
    struct Node {
        ObjectRef ref;
        std::string type;
        std::string label;
        bool shown{true};
        std::map<std::string, ObjectRef, std::less<>> members;
        std::map<std::string, std::vector<ObjectRef>, std::less<>> arrays;
        std::map<std::string, std::int32_t, std::less<>> cursors;
        std::map<std::uint32_t, std::vector<std::byte>> bytes;
    };
    bool hd_edition{};
    std::map<std::uint32_t, Node> state;

    ObjectRef add(std::string type, std::string label = {})
    {
        const auto id = static_cast<std::uint32_t>(1 + state.size());
        const ObjectRef ref{id, id * 0x1000u, 1, 1, id};
        state.emplace(id, Node{ref, std::move(type), std::move(label)});
        return ref;
    }
    ObjectRef attach(ObjectRef host, std::string_view name, std::string label = {})
    {
        const auto ref = add("Widget", std::move(label));
        node(host).members.emplace(name, ref);
        return ref;
    }
    Node& node(ObjectRef ref) { return state.at(ref.index); }
    const Node& node(ObjectRef ref) const { return state.at(ref.index); }
    template<class T>
    void set(ObjectRef owner, std::uint32_t offset, T value)
    {
        auto& bytes = node(owner).bytes[offset];
        bytes.resize(sizeof(value));
        std::memcpy(bytes.data(), &value, sizeof(value));
    }
    bool hd() const override { return hd_edition; }
    bool live(const ObjectRef& ref) const override
    {
        const auto found = state.find(ref.index);
        return ref && found != state.end() && found->second.ref == ref;
    }
    ObjectRef capture(std::uintptr_t) override { return {}; }
    ObjectRef find(std::string_view) override { return {}; }
    std::vector<ObjectRef> instances(std::string_view type) override
    {
        std::vector<ObjectRef> result;
        for (const auto& [id, object] : state)
            if (object.type == type) result.push_back(object.ref);
        return result;
    }
    ObjectRef child(const ObjectRef& owner, std::string_view name) override
    {
        if (!live(owner)) return {};
        const auto found = node(owner).members.find(name);
        return found == node(owner).members.end() ? ObjectRef{} : found->second;
    }
    std::vector<ObjectRef> children(const ObjectRef& owner, std::string_view name) override
    {
        if (!live(owner)) return {};
        const auto found = node(owner).arrays.find(name);
        return found == node(owner).arrays.end() ? std::vector<ObjectRef>{} : found->second;
    }
    std::optional<std::int32_t> cursor(const ObjectRef& owner, std::string_view name) override
    {
        if (!live(owner)) return std::nullopt;
        const auto found = node(owner).cursors.find(name);
        return found == node(owner).cursors.end() ? std::nullopt : std::optional{found->second};
    }
    std::optional<std::int64_t> integer(const ObjectRef&, std::string_view) override { return {}; }
    std::string property_text(const ObjectRef&, std::string_view) override { return {}; }
    std::string name(const ObjectRef&) override { return {}; }
    std::string kind(const ObjectRef& owner) override { return live(owner) ? node(owner).type : ""; }
    std::string path(const ObjectRef&) override { return "/Engine/Transient"; }
    std::string text(const ObjectRef& owner) override { return live(owner) ? node(owner).label : ""; }
    std::optional<std::uint8_t> visibility(const ObjectRef& owner) override
    {
        return on_screen(owner) ? std::uint8_t{0} : std::uint8_t{1};
    }
    bool on_screen(const ObjectRef& ref) override { return live(ref) && node(ref).shown; }
    bool rendered(const ObjectRef& ref) override { return on_screen(ref); }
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

void roster_uses_visual_window(const Language& language)
{
    FixtureUi ui;
    CharacterMenus reader;
    const auto host = ui.add("Start_Char_C");
    const auto row = ui.attach(host, "Start_Char_Bar01");
    ui.attach(row, "Txt_Name", "Gohan");
    ui.attach(row, "Txt_Lv", "Level 28");
    const auto pooled = ui.attach(host, "Start_Char_Bar00");
    ui.attach(pooled, "Txt_Name", "Pooled row");
    ui.attach(pooled, "Img_Curs00");
    const ReadContext context{ui, language, {}};
    ui.node(host).cursors = {{"GetCursorIndex", 11}, {"GetViewIndex", 10}};
    require(reader.roster(context).item == "Gohan, Level 28",
            "roster reads the owned window row at cursor minus view offset");
    ui.node(row).shown = false;
    require(reader.roster(context).item.empty(), "an off-screen row cannot become the active character");
    ui.node(host).cursors["GetCursorIndex"] = -1;
    require(!reader.roster(context).owner, "a parked roster must yield");
}

void party_splits_slots_from_the_choice_roster(const Language& language, bool hd)
{
    FixtureUi ui;
    ui.hd_edition = hd;
    CharacterMenus reader;
    const auto host = ui.add("Start_Party_C");
    const auto left = ui.attach(host, "WL_Start_Party_List");
    const auto slot = ui.attach(left, "Start_Party_Spo00");
    ui.attach(slot, "Txt_Suport", "Support 1");
    ui.attach(slot, "Txt_None", "Not set");
    const auto separate = ui.attach(host, "Start_Char_Bar00");
    ui.attach(separate, "Txt_None", "Remove");
    ui.attach(separate, "Pnl_Curs_All");
    ui.set(host, hd ? 0x458 : 0x420, 1);
    ReadContext context{ui, language, {}};
    require(reader.party(context).item == "Support 1, Not set",
            "party slot uses the edition-specific native index");
    context.now += 50ms;
    reader.party(context);
    context.now += 200ms;
    require(reader.party(context).item == "Support 1, Not set", "a short right cursor blink cannot own the party");
    context.now += 120ms;
    require(reader.party(context).item == "Remove", "a confirmed roster cursor can select Remove");
}

void status_steps_through_visible_blocks(const Language& language)
{
    FixtureUi ui;
    CharacterMenus reader;
    const auto host = ui.add("AT_UIStartStatus");
    ui.attach(host, "WL_Txt_Name", "Piccolo");
    ui.attach(host, "WL_Txt_Power_Num", "3390");
    const auto hp = ui.attach(host, "WL_Start_Char_Hud_Hp");
    const auto gauge = ui.attach(hp, "HpGauge");
    ui.attach(gauge, "TextBox_Number", "340/450");
    const auto stat = ui.add("AT_UIStartStatusList01");
    ui.attach(stat, "WL_Txt_Power", "Physical attack");
    ui.attach(stat, "WL_Txt_Power_Num", "20");
    const auto hidden = ui.add("AT_UIStartStatusList01");
    ui.attach(hidden, "WL_Txt_Power", "A stale attribute");
    ui.node(hidden).shown = false;
    ui.node(host).arrays["WL_Start_Char_List01"] = {stat, hidden};
    const ReadContext context{ui, language, {}};
    const auto focus = reader.status(context);
    require(focus.item.find("Piccolo") != std::string::npos, "status entry reads the character header");
    reader.set_foreground(focus);
    require(reader.status_step(context, 1) == "HP, 340 of 450, 1 of 2", "F11 reads the first visible block");
    require(reader.status_step(context, 1) == "Physical attack, 20, 2 of 2", "F11 reads the next owned block");
    reader.set_foreground(Focus{ui.add("Start_Skilltree_C")});
    require(reader.status_step(context, 1).empty(), "status actions yield to a foreground skill tree");
}

void skill_palette_preserves_empty_slots(const Language& language)
{
    FixtureUi ui;
    CharacterMenus reader;
    const auto host = ui.add("Start_Skillcustom_C");
    const auto plate = ui.add("SkillPlate");
    ui.attach(plate, "SkillNameTxt", "---");
    ui.attach(plate, "SelectActiveBorder");
    ui.attach(host, "SkillNameTxt", "Pooled old skill");
    ui.attach(host, "SkillDetailTxt", "An outdated description");
    ui.node(host).arrays["CategoryPlateCtn"] = {plate};
    const ReadContext context{ui, language, {}};
    require(reader.skill_custom(context).item.empty() && reader.skill_custom(context).item.empty(),
            "the entering palette waits for the highlighted slot to settle");
    const auto focus = reader.skill_custom(context);
    require(focus.item == language.text("skill_empty") && focus.detail.empty(),
            "the rendered empty palette slot never inherits a parked skill's description");
    const auto second = ui.add("SkillPlate");
    ui.attach(second, "SkillNameTxt", "Super Masenko");
    ui.attach(second, "SelectActiveBorder");
    ui.node(host).arrays["CategoryPlateCtn"].push_back(second);
    ui.node(ui.child(plate, "SelectActiveBorder")).shown = false;
    require(reader.skill_custom(context).item == "Super Masenko", "moving a live palette cursor reads immediately");
}

void skill_tree_relays_owned_costs_and_rendered_lock(const Language& language, bool hd)
{
    FixtureUi ui;
    ui.hd_edition = hd;
    CharacterMenus reader;
    const auto host = ui.add("Start_Skilltree_C");
    ui.attach(host, "Txt_Name", "Gohan");
    ui.attach(host, "Txt_Skillname", "Masenko");
    ui.attach(host, "Txt_Lv_Num", "2");
    ui.attach(host, "Txt_Detail", "A focused energy blast.");
    const auto tree = ui.attach(host, "UISkillTree");
    const auto cursor = ui.attach(tree, "Skilltree_Cursor");
    const auto lock = ui.attach(cursor, "WL_ImgIconMicon");
    ui.node(lock).shown = false;
    const auto panel = ui.add("SkillTreePanel");
    ui.node(tree).arrays["WL_PanelTbl"] = {panel};
    const NameId ids[]{{123, 0}};
    const auto offset = hd ? 0x38u : 0u;
    ui.set(tree, 0x15f8 + offset, 0);
    ui.set(tree, 0x15fc + offset, 0);
    ui.set(tree, 0x4cc + offset, 1);
    ui.set(tree, 0x1538 + offset, UnrealArray{reinterpret_cast<std::uintptr_t>(ids), 1, 1});
    ui.set(panel, 0x418 + offset, ids[0]);
    ui.set(panel, 0x460 + offset, std::uint8_t{2});

    const auto cost = ui.add("OrbCounter");
    ui.attach(cost, "Txt_Zorb_Num", "8");
    const auto stock = ui.add("OrbCounter");
    ui.attach(stock, "Txt_Zorb_Num", "210");
    const auto hidden = ui.add("OrbCounter");
    ui.attach(hidden, "Txt_Zorb_Num", "987");
    ui.node(hidden).shown = false;
    ui.node(host).arrays["WL_Skilltree_Zorb00"] = {cost, hidden, {}, {}, {}, {}, stock};
    const ReadContext context{ui, language, {}};
    const auto focus = reader.skill_tree(context);
    require(focus.owner == host && focus.item == "Masenko" &&
            focus.value.find("acquired") != std::string::npos &&
            focus.value.find("needs: red 8") != std::string::npos &&
            focus.value.find("987") == std::string::npos &&
            focus.detail == "A focused energy blast., you have: red 210",
            "read selected skill state, rendered cost and rendered balances in order");
    ui.set(panel, 0x418 + offset, NameId{456, 0});
    ui.node(lock).shown = true;
    const auto changed = reader.skill_tree(context);
    require(changed.value.find("acquired") == std::string::npos &&
            changed.value.find("locked") != std::string::npos,
            "unknown node identity falls back to the displayed padlock");
}

void skill_tree_tells_the_zoom(const Language& language)
{
    FixtureUi ui;
    CharacterMenus reader({}, [](std::string_view id) {
        return std::optional<std::string>{id == "comm_panel_zoomin" ? "Zoom In" : "Zoom Out"};
    });
    const auto bar = ui.add("Xcmn_Keyhelp_C");
    const auto help = ui.attach(bar, "Txt_Keyhelp_02", "Zoom Out");
    const ReadContext context{ui, language, {}};
    require(reader.tree_zoom(context, true).empty(), "opening the skill tree does not announce its zoom");
    ui.node(help).label = "Zoom In";
    require(reader.tree_zoom(context, true) == "zoomed out" && reader.tree_zoom(context, true).empty(),
            "offering to zoom in means the tree is zoomed out");
    ui.node(help).label = "Zoom Out";
    require(reader.tree_zoom(context, true) == "zoomed in", "the zoom is announced both ways");
}

void support_cue_follows_a_recharge(const Language& language)
{
    FixtureUi ui;
    bool full = true;
    SupportGauges gauges([&](const ObjectRef&, const ObjectRef&) { return std::optional{full}; });
    const auto hud = ui.add("Battle_Hud_P_Main_C");
    const auto support = ui.attach(hud, "WL_BattleHudSpo00");
    ui.attach(support, "WA_FullSupport");
    ReadContext context{ui, language, Clock::time_point{1h}};
    const auto recovered = [&] {
        context.now += 250ms;
        return gauges.recovered(context);
    };
    require(!recovered(), "a support ready from the start is not news");
    full = false;
    require(!recovered(), "using the support is silent");
    full = true;
    require(recovered() && !recovered(), "the recharge cues once");
}

}

int main(int argc, char** argv)
{
    require(argc == 2, "pass the mod language directory");
    Language language;
    require(language.load(argv[1], "en"), "failed to load English mod strings");
    roster_uses_visual_window(language);
    party_splits_slots_from_the_choice_roster(language, false);
    party_splits_slots_from_the_choice_roster(language, true);
    status_steps_through_visible_blocks(language);
    skill_palette_preserves_empty_slots(language);
    skill_tree_relays_owned_costs_and_rendered_lock(language, false);
    skill_tree_relays_owned_costs_and_rendered_lock(language, true);
    skill_tree_tells_the_zoom(language);
    support_cue_follows_a_recharge(language);
    std::cout << "Character menu fixtures passed\n";
}
