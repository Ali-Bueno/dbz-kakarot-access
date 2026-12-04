#include "../minigame_prompts.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <array>
#include <bit>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>

namespace {
using namespace kakarot;
using namespace kakarot::native;
using namespace std::chrono_literals;

void require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

class FishingUi final : public Ui {
public:
    struct Node {
        std::string kind;
        bool visible{true};
        std::map<std::string, ObjectRef, std::less<>> children;
        std::map<std::uint32_t, std::uint32_t> bytes;
        std::vector<std::int64_t> ids;
    };

    ObjectRef add(std::string kind = {})
    {
        const auto index = static_cast<std::uint32_t>(nodes.size() + 1);
        nodes.emplace(index, Node{std::move(kind), true, {}, {}, {}});
        return ref(index);
    }

    void expose(ObjectRef object, std::string kind)
    {
        observed_fish = object;
        nodes.emplace(object.index, Node{std::move(kind), true, {}, {}, {}});
    }

    ObjectRef link(const ObjectRef& owner, std::string_view member)
    {
        const auto child = add();
        node(owner).children.emplace(member, child);
        return child;
    }

    template<typename T>
    void put(const ObjectRef& owner, std::uint32_t offset, T value)
    {
        std::uint32_t storage{};
        static_assert(sizeof(T) <= sizeof(storage));
        std::memcpy(&storage, &value, sizeof(value));
        node(owner).bytes[offset] = storage;
    }

    Node& node(const ObjectRef& object) { return nodes.at(object.index); }
    bool hd() const override { return hd_mode; }
    bool live(const ObjectRef& object) const override { return object && nodes.contains(object.index); }
    ObjectRef capture(std::uintptr_t) override { return {}; }
    ObjectRef find(std::string_view) override { return {}; }
    std::vector<ObjectRef> instances(std::string_view kind) override
    {
        std::vector<ObjectRef> result;
        for (const auto& [index, candidate] : nodes)
            if (candidate.kind == kind) result.push_back(ref(index));
        return result;
    }
    ObjectRef child(const ObjectRef& owner, std::string_view member) override
    {
        if (!live(owner)) return {};
        const auto found = node(owner).children.find(member);
        return found == node(owner).children.end() ? ObjectRef{} : found->second;
    }
    std::vector<ObjectRef> children(const ObjectRef&, std::string_view) override { return {}; }
    std::optional<std::int64_t> integer(const ObjectRef&, std::string_view) override { return {}; }
    std::vector<std::int64_t> integers(const ObjectRef& owner, std::string_view key) override
    {
        return live(owner) && key == "CurrentKeyIds" ? node(owner).ids : std::vector<std::int64_t>{};
    }
    std::string property_text(const ObjectRef&, std::string_view) override { return {}; }
    std::string name(const ObjectRef&) override { return {}; }
    std::string kind(const ObjectRef& object) override { return live(object) ? node(object).kind : ""; }
    std::string path(const ObjectRef&) override { return {}; }
    std::string text(const ObjectRef&) override { return {}; }
    std::optional<std::uint8_t> visibility(const ObjectRef& object) override
    {
        return live(object) ? std::optional{static_cast<std::uint8_t>(node(object).visible ? 0 : 1)}
                            : std::nullopt;
    }
    bool on_screen(const ObjectRef& object) override { return live(object) && node(object).visible; }
    bool rendered(const ObjectRef& object) override { return on_screen(object); }
    bool read_bytes(const ObjectRef& owner, std::uint32_t offset, std::span<std::byte> output) const override
    {
        if (!live(owner) || output.size() > sizeof(std::uint32_t)) return false;
        const auto& fields = nodes.at(owner.index).bytes;
        const auto value = fields.find(offset);
        if (value == fields.end()) return false;
        std::memcpy(output.data(), &value->second, output.size());
        return true;
    }

    bool hd_mode{};
private:
    ObjectRef ref(std::uint32_t id) const
    {
        if (observed_fish && id == observed_fish.index) return observed_fish;
        return {id, 0x1000u + id * 0x1000u, 1, 1, id};
    }
    ObjectRef observed_fish;
    std::map<std::uint32_t, Node> nodes;
};

void fishing_timing()
{
    FishingUi ui;
    Language language;
    OptionsMenus options;
    MinigamePrompts prompts;
    ReadContext context{ui, language, Clock::time_point{1s}};
    const auto fish = ui.add("AT_UIMgameFishing");
    const auto action = ui.link(fish, "Xcmn_Btn_Plat_00");
    ui.node(action).ids = {1};
    ui.link(fish, "Pnl_Gage");
    ui.put(fish, 0x50c, std::int32_t{1});
    ui.put(fish, 0x518, 65.0f);
    ui.put(fish, 0x520, 90.0f);
    ui.put(fish, 0x524, 110.0f);

    auto frame = prompts.observe(context, options);
    require(frame.focus.item == "A" && frame.tone && frame.tone->pitch < 1.4f,
            "the approaching hook cursor lost its low tone or swapped the A/B glyph order");
    context.now += 100ms;
    ui.put(fish, 0x518, 80.0f);
    frame = prompts.observe(context, options);
    require(frame.tone && frame.tone->pitch == 2.0f && frame.tone->gain == 0.45f,
            "the hook cue ignored the two-tick reaction lead");
    context.now += 100ms;
    prompts.observe(context, options);
    context.now += 100ms;
    require(!prompts.observe(context, options).tone, "a stalled hook cursor kept its timing tone playing");

    ui.put(fish, 0x50c, std::int32_t{2});
    context.now += 100ms;
    require(prompts.observe(context, options).focus.item == "Hooked!",
            "the reel phase guessed an unrendered button");
    const auto parked = ui.add("AT_UIBattleRushSpeedCore");
    ui.node(parked).visible = false;
    const auto active = ui.add("AT_UIBattleRushSpeedCore");
    const auto reel = ui.link(active, "Xcmn_Btn_Plat");
    ui.node(reel).ids = {3};
    ui.put(active, 0x3e0, 400.0f);
    ui.put(active, 0x3e4, 190.0f);
    context.now += 100ms;
    require(prompts.observe(context, options).focus.item == "Y",
            "the reel did not use the current painted ring's glyph");
    ui.put(active, 0x3e0, 360.0f);
    context.now += 100ms;
    frame = prompts.observe(context, options);
    require(frame.focus.owner == active && frame.tone && frame.tone->pitch == 2.0f,
            "the reel ignored the closing band and reaction lead");
    ui.put(active, 0x3e0, 70.0f);
    context.now += 100ms;
    require(!prompts.observe(context, options).tone, "the reel sounded after passing the accepted band");
}

void result_cooldown_and_hd()
{
    FishingUi ui;
    ui.hd_mode = true;
    Language language;
    OptionsMenus options;
    MinigamePrompts prompts;
    ReadContext context{ui, language, Clock::time_point{10s}};
    const auto fish = ui.add("AT_UIMgameFishing");
    const auto action = ui.link(fish, "Xcmn_Btn_Plat_00");
    ui.node(action).ids = {0};
    ui.put(fish, 0x50c, std::int32_t{1});
    ui.put(fish, 0x518, 91.0f);
    ui.put(fish, 0x520, 90.0f);
    ui.put(fish, 0x524, 110.0f);
    auto frame = prompts.observe(context, options);
    require(frame.focus.item == "B" && !frame.tone, "HD used Original timing data or dropped its live glyph");
    const auto sheet = ui.add("Mgame_Result_C");
    require(!prompts.observe(context, options).focus.owner, "fishing shadowed the result sheet");
    ui.node(sheet).visible = false;
    context.now += 2999ms;
    require(!prompts.observe(context, options).focus.owner,
            "fishing resumed a lingering HUD before the result cooldown elapsed");
    context.now += 1ms;
    require(prompts.observe(context, options).focus.owner == fish,
            "the result cooldown did not release the next fishing prompt");

    ui.put(fish, 0x544, std::int32_t{1});
    ui.put(fish, 0x550, 100.0f);
    ui.put(fish, 0x558, 90.0f);
    ui.put(fish, 0x55c, 110.0f);
    frame = prompts.observe(context, options);
    require(frame.tone && frame.tone->pitch == 2.0f, "HD did not use its committed hook window");

    ui.put(fish, 0x544, std::int32_t{2});
    const auto ring = ui.add("AT_UIBattleRushSpeedCore");
    const auto ring_button = ui.link(ring, "Xcmn_Btn_Plat");
    ui.node(ring_button).ids = {3};
    ui.put(ring, 0x418, 135.0f);
    ui.put(ring, 0x41c, 100.0f);
    ui.put(ring, 0x430, std::uint8_t{1});
    ui.put(ring, 0x431, std::uint8_t{0});
    context.now += 100ms;
    frame = prompts.observe(context, options);
    require(frame.tone && frame.tone->pitch < 2.0f, "HD must not use the earlier Original reel threshold");
    ui.put(ring, 0x418, 95.0f);
    context.now += 100ms;
    frame = prompts.observe(context, options);
    require(frame.tone && frame.tone->pitch == 2.0f, "announce the open HD acceptance window");
    ui.put(ring, 0x430, std::uint8_t{0});
    require(!prompts.observe(context, options).tone, "an expired ring must silence the cue");

    ui.node(fish).visible = false;
    ui.node(ring).visible = false;
    const auto mash = ui.add("AT_UIQteMashAlert");
    const auto button = ui.link(mash, "WL_Btn");
    ui.node(button).ids = {12};
    require(prompts.observe(context, options).focus.item == "mash d-pad up",
            "a QTE lost its native direction or mash instruction");
    context.transition = true;
    require(!prompts.observe(context, options).focus.owner, "a transition kept a pooled QTE alive");
}

template<std::size_t N>
struct Storage {
    alignas(16) std::array<std::byte, N> bytes{};

    std::uintptr_t address() const { return reinterpret_cast<std::uintptr_t>(bytes.data()); }

    template<typename T>
    void put(std::size_t offset, const T& value)
    {
        require(offset + sizeof(value) <= N, "fixture buffer overflow");
        std::memcpy(bytes.data() + offset, &value, sizeof(value));
    }
};

void hd_pacing()
{
    auto* image = static_cast<std::byte*>(VirtualAlloc(nullptr, 0x6ebd000, MEM_RESERVE, PAGE_NOACCESS));
    require(image && VirtualAlloc(image + 0x6e7f000, 0x2000, MEM_COMMIT, PAGE_READWRITE) &&
            VirtualAlloc(image + 0x6ebc000, 0x1000, MEM_COMMIT, PAGE_READWRITE),
            "could not allocate the HD reflection fixture");

    constexpr auto names = std::to_array<std::string_view>({
        "None", "Class", "Package", "/Script/AT", "AT_UIMgameFishing", "FishWidget",
        "FloatProperty", "IntProperty", "CursorSpeed", "CursorLapLimit",
    });
    constexpr std::size_t class_name = 4;
    Storage<256> name_block;
    std::array<NameId, names.size()> ids{};
    std::uint32_t cursor{};
    for (std::size_t i = 0; i < names.size(); ++i) {
        ids[i].index = static_cast<std::int32_t>(cursor / 2);
        name_block.put(cursor, static_cast<std::uint16_t>(names[i].size() << 6));
        std::memcpy(name_block.bytes.data() + cursor + 2, names[i].data(), names[i].size());
        cursor += (3 + static_cast<std::uint32_t>(names[i].size())) & ~1u;
    }
    auto* pool = image + 0x6e7fd40;
    const auto block_address = name_block.address();
    std::memcpy(pool + 0xc, &cursor, sizeof(cursor));
    std::memcpy(pool + 0x10, &block_address, sizeof(block_address));

    struct Slot {
        std::uintptr_t address{};
        std::uint32_t flags{}, cluster{}, serial{1}, padding{};
    };
    std::array<Storage<0x560>, 5> objects;
    std::array<Slot, objects.size()> slots;
    for (std::size_t i = 0; i < objects.size(); ++i) {
        const auto type = i == 4 ? objects[3].address() : i == 2 ? objects[1].address() : objects[0].address();
        const auto outer = i == 3 ? objects[2].address() : 0;
        objects[i].put(0, ObjectHeader{0, 0, static_cast<std::int32_t>(i), type, ids[i + 1], outer});
        slots[i].address = objects[i].address();
    }
    const auto slot_address = reinterpret_cast<std::uintptr_t>(slots.data());
    struct ObjectArray {
        std::uintptr_t chunks{}, storage{};
        std::int32_t capacity{}, count{}, max_chunks{}, num_chunks{};
    };
    const ObjectArray array{reinterpret_cast<std::uintptr_t>(&slot_address), 0, 65536,
                            static_cast<std::int32_t>(slots.size()), 1, 1};
    std::memcpy(image + 0x6ebc090, &array, sizeof(array));

    std::array<Storage<128>, 2> fields;
    const std::array<NameId, 2> field_types{ids[6], ids[7]};
    for (std::size_t i = 0; i < fields.size(); ++i) {
        auto& field = fields[i];
        field.put(8, reinterpret_cast<std::uintptr_t>(&field_types[i]));
        field.put(0x10, objects[3].address());
        field.put(0x18, std::uint8_t{1});
        field.put(0x28, ids[8 + i]);
        field.put(0x38, std::uint32_t{1});
        field.put(0x3c, std::uint32_t{4});
        field.put(0x4c, 0x3e4u + static_cast<std::uint32_t>(4 * i));
    }
    fields[0].put(0x20, fields[1].address());
    objects[3].put(0x50, fields[0].address());

    Unreal421 engine(reinterpret_cast<std::uintptr_t>(image), Edition::Hd);
    engine.index_slice();
    require(engine.name_of(engine.find("/Script/AT.AT_UIMgameFishing")) == names[class_name],
            "the HD fishing class failed lookup in the reflection fixture");
    auto& storage = objects[4];
    storage.put(0x3e4, 100.0f);
    storage.put(0x3e8, std::int32_t{3});
    storage.put(0x1e4, std::uint8_t{8});
    FishingUi ui;
    ui.hd_mode = true;
    ui.expose(engine.capture(storage.address()), std::string(names[class_name]));
    Language language;
    OptionsMenus options;
    MinigamePrompts prompts(&engine);
    ReadContext context{ui, language, Clock::time_point{1s}};
    const auto pacing = [&](float speed, std::int32_t laps) {
        return read<float>(storage.address() + 0x3e4) == speed &&
               read<std::int32_t>(storage.address() + 0x3e8) == laps;
    };

    prompts.observe(context, options);
    require(pacing(100.0f, 3), "HD pacing changed outside the native hook phase");
    storage.put(0x544, std::int32_t{1});
    fields[1].put(0x4c, std::uint32_t{0x3f0});
    prompts.observe(context, options);
    require(pacing(100.0f, 3), "HD pacing admitted an unverified lap field");
    fields[1].put(0x4c, std::uint32_t{0x3e8});
    storage.put(0x1e4, std::uint8_t{0});
    prompts.observe(context, options);
    require(pacing(100.0f, 3), "HD pacing changed after the hook tick was disarmed");
    storage.put(0x1e4, std::uint8_t{8});
    prompts.observe(context, options);
    prompts.observe(context, options);
    require(pacing(50.0f, 6), "HD hook pacing did not apply once to the verified fields");
    storage.put(0x554, std::int32_t{4});
    prompts.reset();
    require(pacing(100.0f, 6), "HD reset lowered the lap limit after it had been crossed");
    storage.put(0x1e4, std::uint8_t{0});
    prompts.observe(context, options);
    require(pacing(100.0f, 3), "HD pacing did not restore after the hook tick was disarmed");
    VirtualFree(image, 0, MEM_RELEASE);
}

}

int main()
{
    fishing_timing();
    result_cooldown_and_hd();
    hd_pacing();
}
