#include "inventory.h"

#include <cstdlib>
#include <cstring>
#include <iostream>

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

}

int main()
{
    for (bool hd : {false, true}) {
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
