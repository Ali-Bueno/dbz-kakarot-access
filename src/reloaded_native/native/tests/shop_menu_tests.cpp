#include "../shop_menus.h"

#include <cstdlib>
#include <iostream>
#include <map>

namespace {
using namespace kakarot;
using namespace kakarot::native;

void require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

class ShopUi final : public Ui {
public:
    struct Node {
        std::string kind;
        std::string label;
        std::uint8_t visibility{};
        std::map<std::string, ObjectRef, std::less<>> members;
        std::map<std::string, std::vector<ObjectRef>, std::less<>> lists;
        std::map<std::string, std::int32_t, std::less<>> cursors;
    };

    ObjectRef add(std::string kind = {}, std::string text = {})
    {
        const auto index = static_cast<std::uint32_t>(nodes.size() + 1);
        nodes.emplace(index, Node{std::move(kind), std::move(text), 0, {}, {}, {}});
        return reference(index);
    }

    ObjectRef link(const ObjectRef& owner, std::string_view name, std::string text = {})
    {
        const auto ref = add({}, std::move(text));
        node(owner).members.emplace(name, ref);
        return ref;
    }

    Node& node(const ObjectRef& object) { return nodes.at(object.index); }
    bool hd() const override { return hd_edition; }
    bool live(const ObjectRef& object) const override { return object && nodes.contains(object.index); }
    ObjectRef capture(std::uintptr_t) override { return {}; }
    ObjectRef find(std::string_view) override { return {}; }
    std::vector<ObjectRef> instances(std::string_view name) override
    {
        std::vector<ObjectRef> result;
        for (const auto& [index, n] : nodes)
            if (n.kind == name) result.push_back(reference(index));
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
        const auto found = node(owner).lists.find(name);
        return found == node(owner).lists.end() ? std::vector<ObjectRef>{} : found->second;
    }
    std::optional<std::int64_t> integer(const ObjectRef&, std::string_view) override { return {}; }
    std::optional<std::int32_t> cursor(const ObjectRef& owner, std::string_view key) override
    {
        if (!live(owner)) return {};
        const auto found = node(owner).cursors.find(key);
        return found == node(owner).cursors.end() ? std::nullopt : std::optional{found->second};
    }
    std::string property_text(const ObjectRef& object, std::string_view key) override
    {
        return key == "Text" ? text(object) : std::string{};
    }
    std::string name(const ObjectRef&) override { return {}; }
    std::string kind(const ObjectRef& object) override { return live(object) ? node(object).kind : ""; }
    std::string path(const ObjectRef& object) override
    {
        return live(object) ? "/Engine/Transient.Widget_" + std::to_string(object.index) : "";
    }
    std::string text(const ObjectRef& object) override { return live(object) ? node(object).label : ""; }
    std::optional<std::uint8_t> visibility(const ObjectRef& object) override
    {
        return live(object) ? std::optional{node(object).visibility} : std::nullopt;
    }
    bool on_screen(const ObjectRef& object) override
    {
        const auto flag = visibility(object);
        return flag && (*flag == 0 || *flag == 3 || *flag == 4);
    }
    bool rendered(const ObjectRef& object) override { return on_screen(object); }
    bool read_bytes(const ObjectRef&, std::uint32_t, std::span<std::byte>) const override { return false; }

    bool hd_edition{};
private:
    static ObjectRef reference(std::uint32_t index)
    {
        return {index, 0x1000u + index * 0x1000u, 1, 1, index};
    }
    std::map<std::uint32_t, Node> nodes;
};

void shop_mode_and_balance(bool hd)
{
    ShopUi ui;
    ui.hd_edition = hd;
    Language language;
    ShopMenus menus;
    ReadContext context{ui, language, {}};

    const auto top = ui.add("Shop_Top_C");
    const auto buy = ui.link(top, "Xlist_Bar01_00");
    const auto sell = ui.link(top, "Xlist_Bar01_01");
    ui.link(buy, "Txt_List", "Buy");
    ui.link(sell, "Txt_List", "Sell");
    ui.link(buy, "CursorWidget");
    ui.link(sell, "CursorWidget");
    ui.node(buy).cursors["GetState"] = 0;
    ui.node(sell).cursors["GetState"] = 1;
    require(menus.list(context).item == "Sell",
            "shop focus followed the shared cursor widget instead of the native row state");

    ui.node(sell).cursors["GetState"] = 0;
    require(menus.list(context).item.empty(), "the mode list guessed the first row during an animation");
    context.gameplay = true;
    require(!menus.list(context).owner, "a parked shop mode blocked free roam");
    context.gameplay = false;

    const auto store = ui.add("Shop_Cmn_C");
    const auto rice = ui.add();
    const auto potion = ui.add();
    ui.node(store).lists["WL_Xlist_Bar04"] = {rice, potion};
    ui.link(store, "WL_Txt_Title", "Buy");
    const auto money = ui.link(store, "WL_Txt_Num_Money", "2400");
    const auto rice_cursor = ui.link(rice, "WL_Ins_Cursor_Fad");
    ui.node(rice_cursor).visibility = 1;
    ui.link(rice, "WL_Txt_List", "Rice");
    ui.link(potion, "WL_Ins_Cursor_Fad");
    ui.link(potion, "WL_Txt_List", "Potion");
    ui.link(potion, "WL_Txt_Num_Price", "300");
    const auto quantity = ui.link(potion, "WL_Txt_Num", "2");
    ui.link(potion, "WL_Txt_Num_Have", "5");
    const auto sold = ui.link(potion, "WL_Txt_Sold_Out", "Sold out");
    ui.node(sold).visibility = 1;
    ui.link(store, "WL_Txt_Detail", "Restores health.");
    const auto focus = menus.common(context);
    require(focus.owner == store && focus.item == "Potion" &&
            focus.value == "300, buy: 2, owned: 5, you have 2400 Zeni" &&
            focus.detail == "Restores health.",
            "shop read a hidden stock label or dropped price, quantity, ownership, or wallet");
    ui.node(quantity).label = "3";
    ui.node(money).label = "2100";
    require(menus.common(context).value == "300, buy: 3, owned: 5, you have 2100 Zeni",
            "shop value did not follow a change on the same selected row");
}

void training_and_retry()
{
    ShopUi ui;
    Language language;
    ShopMenus menus;
    ReadContext context{ui, language, {}};
    const auto trainer = ui.add("Shop_Training_C");
    const auto skills = ui.link(trainer, "Xlist_List05_Lay7");
    ui.link(skills, "Txt_Title", "Super Attack List");
    const auto skill = ui.add();
    ui.node(skills).lists["ListPlateCtn"] = {skill};
    ui.node(skills).cursors["GetSelectValue"] = 0;
    ui.link(skill, "Txt_List", "Kamehameha");
    ui.link(trainer, "Txt_Recommend", "Recommended level");
    ui.link(trainer, "Txt_Num_Lv", "20");
    const auto task = ui.link(trainer, "Txt_Task", "Finish the current episode first.");
    const auto focus = menus.training(context);
    require(focus.item == "Kamehameha" && focus.value == "Recommended level, 20" &&
            focus.detail == "Finish the current episode first.",
            "training lost the locked skill, recommended level or rendered condition");
    ui.node(task).visibility = 1;
    require(menus.training(context).detail.empty(), "training read a hidden condition");

    const auto replay = ui.add("AT_UIQuestRetry");
    const auto episodes = ui.link(replay, "Xlist_List07_Lay8");
    const auto episode = ui.add();
    ui.node(episodes).lists["ListPlateCtn"] = {episode};
    ui.node(episodes).cursors["GetSelectValue"] = 8;
    ui.link(episode, "Txt_List00", "Stale replay title");
    ui.link(replay, "Txt_Story_Main", "The Saiyan Saga");
    const auto battle = ui.add({}, "Fight Raditz");
    const auto hidden = ui.add({}, "Hidden battle");
    ui.node(hidden).visibility = 1;
    ui.node(replay).lists["Txt_List_Battle_List"] = {battle, hidden};
    require(menus.quest_retry(context).item.empty() && menus.quest_retry(context).item.empty(),
            "the replay pane spoke before the text finished settling");
    const auto current = menus.quest_retry(context);
    require(current.owner == replay && current.item == "The Saiyan Saga" &&
            current.detail == "Battles, Fight Raditz",
            "replay used an out-of-bounds row or included an unpainted battle");
}

void cooking_result()
{
    ShopUi ui;
    Language language;
    ShopMenus menus;
    ReadContext context{ui, language, {}};
    const auto host = ui.add("Shop_Cook_C");
    ui.node(host).visibility = 1;
    const auto banner = ui.link(host, "WL_CookingComp");
    ui.link(banner, "WL_Text", "Cooking complete");
    auto result = menus.cooking(context);
    require(result.owner == banner && result.item == "Cooking complete",
            "a cooking banner was lost when its menu body closed");
    menus.set_foreground(result, false);
    require(menus.cooking(context).owner == banner, "a blocked cooking notice was retired before speech");
    menus.set_foreground(result, true);
    require(!menus.cooking(context).owner, "a spoken cooking banner continued to own the menu");
}

void recipe_tracks_rendered_title()
{
    ShopUi ui;
    Language language;
    ShopMenus menus;
    ReadContext context{ui, language, {}};
    const auto host = ui.add("Shop_Cook_C");
    const auto panel = ui.link(host, "CookMenuList");
    const auto dish = ui.link(panel, "WL_CookWin_Cap_Title", "Vegetable Stew");
    ui.link(panel, "WL_Txt_GenreTitle", "Meals");
    const auto list = ui.link(panel, "WL_Shop_Cmn_List");
    const auto row = ui.add();
    ui.node(list).lists["ListPlateCtn"] = {row};
    ui.node(list).cursors["GetSelectValue"] = 0;
    ui.link(row, "Txt_List", "Rice");
    ui.link(row, "Txt_Num", "2");
    const auto ingredient = ui.link(host, "Shop_Cmn_Bar_01_00");
    ui.link(ingredient, "Txt_List", "Carrot");
    ui.link(ingredient, "Txt_Num", "3/1");

    for (int i = 0; i < 4; ++i)
        require(menus.cooking(context).item.empty(), "a cooking animation escaped entry settling");
    const auto ready = menus.cooking(context);
    require(ready.item == "Vegetable Stew" && ready.value.empty() && ready.detail == "Carrot, 3/1",
            "the cooking reader paired the live recipe with a different row's count");
    ui.node(dish).label = "Rice";
    require(menus.cooking(context).item == "Rice" && menus.cooking(context).value == "2",
            "the cooking reader lost the count after the active recipe matched its live row");
}

void building_and_training_views()
{
    ShopUi ui;
    Language language;
    ShopMenus menus;
    ReadContext context{ui, language, {}};
    const auto developer = ui.add("Shop_Develop_Dev_C");
    const auto list = ui.link(developer, "UIXlistItem");
    ui.link(list, "TxtTitle", "Machines");
    ui.link(developer, "TextBox_CaptionName", "Hovercar");
    ui.link(developer, "TextBox_CaptionMaterial", "Required materials");
    const auto metal = ui.add();
    ui.link(metal, "Txt_List", "Iron");
    const auto amount = ui.link(metal, "Txt_Num", "3/1");
    const auto hidden = ui.add();
    ui.node(hidden).visibility = 1;
    ui.link(hidden, "Txt_List", "Hidden requirement");
    ui.node(developer).lists["UIDevMaterial_List"] = {metal, hidden};
    const auto built = menus.develop(context);
    require(built.screen == "Machines" && built.item == "Hovercar" &&
            built.detail == "Required materials, Iron, 3/1", "a build read a parked requirement row");
    ui.node(amount).label = "2/1";
    require(menus.develop(context).selection_key != built.selection_key,
            "the build reader ignored a material count change on the same item");

    const auto result = ui.add("Shop_Develop_Result_C");
    ui.node(result).visibility = 4;
    ui.link(result, "TextBox_Message", "Construction complete");
    require(menus.develop(context).owner == result, "the recipe list shadowed its painted result sheet");

    const auto training = ui.add("Shop_Training03_C");
    ui.link(training, "Txt_Cap00", "Ultimate Training");
    ui.link(training, "Txt_Best", "Best score");
    ui.link(training, "Txt_Score", "1000");
    const auto challenges = ui.link(training, "Xlist_Bar06_Lay10");
    ui.link(training, "Txt_Cap01", "Challenges");
    const auto challenge = ui.link(challenges, "Xlist_Bar06_00");
    ui.link(challenge, "Txt_Challenge", "Dodge");
    ui.link(challenge, "Txt_Progress", "0/1");
    require(menus.trainroom(context).item == "Ultimate Training" &&
            menus.trainroom(context).detail == "Best score, 1000, Challenges, Dodge, 0/1",
            "the DLC trainer lost its score or rendered challenge rows");
}

}

int main()
{
    shop_mode_and_balance(false);
    shop_mode_and_balance(true);
    training_and_retry();
    cooking_result();
    recipe_tracks_rendered_title();
    building_and_training_views();
}
