#include "inventory.h"

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>

namespace {

using namespace kakarot;
using namespace kakarot::native;

void require(bool value, std::string_view message)
{
    if (value) return;
    std::cerr << message << '\n';
    std::exit(EXIT_FAILURE);
}

class ItemView final : public Ui {
public:
    explicit ItemView(bool hd) : remaster(hd)
    {
        put(host, hd ? 0x420 : 0x3e8, list.address);
        put(list, records(), UnrealArray{reinterpret_cast<std::uintptr_t>(record.data()), 1, 1});
        put(list, records() + 0x10, std::int32_t{0});
        set_tab(0, 0);
        put_at(record, 0, NameId{7, 0});
        put_at(record, 0x0c, std::uint8_t{1});
        constexpr auto label_units = std::int32_t{10};
        put_at(record, 0x10, UnrealArray{reinterpret_cast<std::uintptr_t>(label), label_units, label_units});
        put_at(record, 0x60, std::int32_t{3});
        put_at(record, 0x65, std::uint8_t{1});
        paint(7);
        connect(list, hd ? 0x3e8 : 0x3b0, 0);
        connect(host, hd ? 0x578 : 0x540, 1);
        connect(host, hd ? 0x588 : 0x550, 2);
    }

    bool hd() const override { return remaster; }
    bool live(const ObjectRef& object) const override { return static_cast<bool>(object); }
    ObjectRef capture(std::uintptr_t address) override
    {
        for (const auto& object : widgets) if (object.address == address) return object;
        return {};
    }
    ObjectRef find(std::string_view) override { return {}; }
    std::vector<ObjectRef> instances(std::string_view name) override
    {
        return name == "Start_Item_C" ? std::vector{host} : std::vector<ObjectRef>{};
    }
    ObjectRef child(const ObjectRef& object, std::string_view member) override
    {
        return object == host && member == "Xmenu_List00" ? list : ObjectRef{};
    }
    std::vector<ObjectRef> children(const ObjectRef&, std::string_view) override { return {}; }
    std::optional<std::int64_t> integer(const ObjectRef&, std::string_view) override { return {}; }
    std::string property_text(const ObjectRef& object, std::string_view member) override
    {
        if (member != "Text") return {};
        if (object == widgets[1]) return tab;
        if (object == widgets[3]) return detail_title;
        if (object == widgets[5]) return "Restores health";
        return {};
    }
    std::string name(const ObjectRef&) override { return {}; }
    std::string kind(const ObjectRef& object) override
    {
        return object == widgets[1] || object == widgets[3] || object == widgets[5]
            ? "CFUIMultiLineTextBox" : "";
    }
    std::string path(const ObjectRef&) override { return {}; }
    std::string text(const ObjectRef&) override { return {}; }
    std::optional<std::uint8_t> visibility(const ObjectRef&) override { return 0; }
    bool on_screen(const ObjectRef& object) override { return live(object); }
    bool rendered(const ObjectRef& object) override
    {
        return live(object) && (detail_visible || object != widgets[5]);
    }
    bool read_bytes(const ObjectRef& object, std::uint32_t offset, std::span<std::byte> output) const override
    {
        if (!object || object.index >= memory.size() ||
            offset > memory[object.index].size() || output.size() > memory[object.index].size() - offset) return false;
        std::memcpy(output.data(), memory[object.index].data() + offset, output.size());
        return true;
    }

    void paint(int index) { put(host, remaster ? 0x650 : 0x618, NameId{index, 0}); }
    void set_tab(int selected, int applied)
    {
        put(host, remaster ? 0x658 : 0x620, selected);
        put(host, remaster ? 0x65c : 0x624, applied);
    }
    void select(int index) { put(list, records() + 0x10, index); }
    void show_quantity(bool on) { put_at(record, 0x65, std::uint8_t{on}); }

    std::string tab = "Recovery";
    std::string detail_title = "Vitadrink";
    bool detail_visible = true;

private:
    std::uint32_t records() const { return remaster ? 0x428 : 0x3f0; }

    template<class T, std::size_t N>
    void put_at(std::array<std::byte, N>& block, std::size_t offset, const T& value)
    {
        require(offset <= block.size() && sizeof(T) <= block.size() - offset, "invalid inventory fixture offset");
        std::memcpy(block.data() + offset, &value, sizeof(T));
    }

    template<class T>
    void put(const ObjectRef& object, std::uint32_t offset, const T& value)
    {
        put_at(memory[object.index], offset, value);
    }

    void connect(const ObjectRef& owner, std::uint32_t offset, unsigned pair)
    {
        const auto& wrapper = widgets[pair * 2];
        const auto& text = widgets[pair * 2 + 1];
        put(owner, offset, wrapper.address);
        put(wrapper, remaster ? 0x530 : 0x4f0, text.address);
    }

    bool remaster;
    const ObjectRef host{1, 0x11000, 0, 0, 1};
    const ObjectRef list{2, 0x12000, 0, 0, 2};
    const std::array<ObjectRef, 6> widgets{{
        {3, 0x13000, 0, 0, 3}, {4, 0x14000, 0, 0, 4},
        {5, 0x15000, 0, 0, 5}, {6, 0x16000, 0, 0, 6},
        {7, 0x17000, 0, 0, 7}, {8, 0x18000, 0, 0, 8},
    }};
    alignas(8) std::array<std::byte, 0x68> record{};
    alignas(8) wchar_t label[10] = L"Vitadrink";
    std::array<std::array<std::byte, 0x670>, 9> memory{};
};

// The wish screen: seven plates drawn for a longer list, the wish slots and the summon button.
class WishView final : public Ui {
public:
    explicit WishView(bool hd) : remaster(hd)
    {
        for (int i = 0; i < plates; ++i) {
            const auto plate = add();
            member(plate, "TxtName");
            member(plate, "WL_Icon_ClearS", false);
            lists[key(list, "ListPlateCtn")].push_back(plate);
        }
        members[key(host, "UICmn00MenuList")] = list;
        shown[host.index] = shown[list.index] = shown[button.index] = true;
        members[key(host, "Start_Db_Btn_Wish")] = button;
        member(button, "Txt_Btn_Wish", false, "Make your wish");
        member(button, "Pnl_Curs_All", false);
        member(host, "TexDetail", true, "Receive Z Orbs.");
        member(host, "Txt_Msg00", false, "You must collect all of the Dragon Balls.");
    }

    static constexpr int plates = 7;
    const ObjectRef host{1, 0x11000, 0, 0, 1};
    const ObjectRef list{2, 0x12000, 0, 0, 2};
    const ObjectRef button{3, 0x13000, 0, 0, 3};
    std::int32_t select{}, top{};
    std::int64_t state{1}, button_state{2};
    bool layout_known{true};

    void wishes(const std::vector<std::string>& names)
    {
        const auto& rows = lists[key(list, "ListPlateCtn")];
        for (int i = 0; i < plates; ++i) labels[child(rows[i], "TxtName").index] = names[top + i];
    }
    ObjectRef slot(std::string label, bool cursor)
    {
        const auto bar = add();
        member(bar, "TexWish", true, std::move(label));
        member(bar, "Pnl_Curs_All", cursor);
        lists[key(host, "DragonBallMenuBarList")].push_back(bar);
        return bar;
    }
    void show(const ObjectRef& owner, std::string_view name, bool on) { shown[child(owner, name).index] = on; }
    void label(const ObjectRef& owner, std::string_view name, std::string text)
    {
        labels[child(owner, name).index] = std::move(text);
    }

    bool hd() const override { return remaster; }
    bool live(const ObjectRef& object) const override { return static_cast<bool>(object); }
    ObjectRef capture(std::uintptr_t) override { return {}; }
    ObjectRef find(std::string_view) override { return {}; }
    std::vector<ObjectRef> instances(std::string_view name) override
    {
        return name == "AT_UIStartDragonBallMenu" ? std::vector{host} : std::vector<ObjectRef>{};
    }
    ObjectRef child(const ObjectRef& owner, std::string_view name) override
    {
        const auto found = members.find(key(owner, name));
        return found == members.end() ? ObjectRef{} : found->second;
    }
    std::vector<ObjectRef> children(const ObjectRef& owner, std::string_view name) override
    {
        const auto found = lists.find(key(owner, name));
        return found == lists.end() ? std::vector<ObjectRef>{} : found->second;
    }
    std::optional<std::int64_t> integer(const ObjectRef& owner, std::string_view name) override
    {
        if (owner == host && name == "WishSelectState") return state;
        if (owner == button && name == "MyDragonBallBtnWishState") return button_state;
        return {};
    }
    std::optional<std::int32_t> cursor(const ObjectRef& owner, std::string_view name) override
    {
        return owner == list && name == "GetSelectValue" ? std::optional{select} : std::nullopt;
    }
    std::string property_text(const ObjectRef&, std::string_view) override { return {}; }
    std::string name(const ObjectRef&) override { return {}; }
    std::string kind(const ObjectRef&) override { return {}; }
    std::string path(const ObjectRef&) override { return {}; }
    std::string text(const ObjectRef& object) override { return labels[object.index]; }
    std::optional<std::uint8_t> visibility(const ObjectRef&) override { return 0; }
    bool on_screen(const ObjectRef& object) override { return live(object); }
    bool rendered(const ObjectRef& object) override { return live(object) && shown[object.index]; }
    bool read_bytes(const ObjectRef& object, std::uint32_t offset, std::span<std::byte> output) const override
    {
        const std::uint32_t base = remaster ? 0x4c8 : 0x490;
        if (object != list || output.size() != sizeof(std::int32_t) || (offset != base && offset != base + 4))
            return false;
        const auto value = !layout_known ? -1 : offset == base ? select : top;
        std::memcpy(output.data(), &value, sizeof(value));
        return true;
    }

private:
    static std::string key(const ObjectRef& owner, std::string_view name)
    {
        return std::to_string(owner.index) + '/' + std::string(name);
    }
    ObjectRef add()
    {
        const auto index = next++;
        shown[index] = true;
        return {index, 0x10000u + index * 0x100u, 0, 0, index};
    }
    ObjectRef member(const ObjectRef& owner, std::string_view name, bool visible = true, std::string text = {})
    {
        const auto ref = add();
        shown[ref.index] = visible;
        labels[ref.index] = std::move(text);
        members[key(owner, name)] = ref;
        return ref;
    }

    bool remaster;
    decltype(ObjectRef::index) next{10};
    std::map<std::string, ObjectRef> members;
    std::map<std::string, std::vector<ObjectRef>> lists;
    std::map<std::uint32_t, bool> shown;
    std::map<std::uint32_t, std::string> labels;
};

void wish_screen(bool hd)
{
    WishView view(hd);
    Unreal421 game(0, hd ? Edition::Hd : Edition::Original);
    Inventory inventory(game);
    Language language;
    ReadContext context{view, language, Clock::now()};
    const std::vector<std::string> names{"Raditz", "Nappa", "Dodoria", "Zarbon", "Ginyu Force",
                                         "Z Orbs", "Zeni", "Rare items"};

    view.state = 2;
    view.select = 4;
    view.wishes(names);
    auto focus = inventory.dragon_balls(context);
    require(focus.item == "Ginyu Force" && focus.detail == "Receive Z Orbs.", "read the wish under the cursor");
    // Scrolled by one the fifth plate shows Z Orbs, but the game still selects the Ginyu Force.
    view.top = 1;
    view.wishes(names);
    require(inventory.dragon_balls(context).item == "Ginyu Force", "a scrolled list read the wish next to the cursor");
    view.select = 7;
    require(inventory.dragon_balls(context).item == "Rare items", "the last wish of a scrolled list was not read");
    view.show(view.children(view.list, "ListPlateCtn")[6], "WL_Icon_ClearS", true);
    require(inventory.dragon_balls(context).value == language.text("wish_granted"), "a granted wish was not marked");
    view.layout_known = false;
    view.select = 2;
    require(!inventory.dragon_balls(context).item.empty(), "an unknown scroll position silenced the list");
    view.layout_known = true;

    view.state = 1;
    require(inventory.dragon_balls(context).item.empty(), "the list behind the wish slots was read");
    view.show(view.host, "Txt_Msg00", true);
    require(inventory.dragon_balls(context).item == "You must collect all of the Dragon Balls.",
            "the status message was lost");
    view.show(view.host, "Txt_Msg00", false);

    const auto first = view.slot("First Wish", true);
    focus = inventory.dragon_balls(context);
    require(focus.item == "First Wish" && focus.value.empty(), "the single wish slot was not read");
    const auto list_key = focus.selection_key;
    const auto second = view.slot("Second Wish", false);
    require(inventory.dragon_balls(context).value == "1 of 2", "the slot position was not read");
    view.label(first, "TexWish", "Z Orbs");
    view.label(second, "TexWish", "Zeni");
    view.show(view.button, "Txt_Btn_Wish", true);
    view.button_state = 3;
    focus = inventory.dragon_balls(context);
    require(focus.item == "Z Orbs" && focus.selection_key == list_key &&
            focus.detail.find("Make your wish") != std::string::npos, "the available summon button was not announced");
    view.button_state = 1;
    view.show(first, "Pnl_Curs_All", false);
    view.show(view.button, "Pnl_Curs_All", true);
    focus = inventory.dragon_balls(context);
    require(focus.item == "Make your wish" && focus.detail == "Z Orbs, Zeni",
            "the summon button did not repeat the chosen wishes");
}

}

int main()
{
    for (bool hd : {false, true}) {
        wish_screen(hd);
        ItemView view(hd);
        Unreal421 game(0, hd ? Edition::Hd : Edition::Original);
        Inventory inventory(game);
        Language language;
        ReadContext context{view, language, Clock::now()};
        auto focus = inventory.items(context);
        require(focus.owner && focus.item == "Vitadrink" && focus.value == "3",
                "read the selected displayed inventory record and its visible quantity");
        require(focus.detail == "Restores health", "read detail only for the matching display record");
        view.set_tab(1, 0);
        focus = inventory.items(context);
        require(focus.owner && focus.item.empty(), "hold the owner without exposing the prior tab during repaint");
        view.set_tab(1, 1);
        view.tab = "Other";
        view.paint(8);
        focus = inventory.items(context);
        require(focus.screen.find("Other") != std::string::npos && focus.detail.empty(),
                "read the committed tab without exposing the prior selection's detail");
        view.paint(7);
        view.detail_title = "Stale food";
        require(inventory.items(context).detail.empty(), "paint ID alone cannot validate stale detail text");
        view.detail_title = "Vitadrink";
        view.detail_visible = false;
        require(inventory.items(context).detail.empty(), "a hidden detail widget cannot supply speech");
        view.show_quantity(false);
        require(inventory.items(context).value.empty(), "do not expose raw quantities when the row hides them");
        view.select(1);
        require(inventory.items(context).item.empty(), "bound the selected index by the logical display count");
    }
}
