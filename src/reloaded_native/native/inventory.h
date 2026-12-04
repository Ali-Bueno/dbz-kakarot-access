#pragma once

#include "reader.h"

namespace kakarot::native {

class OptionsMenus;

class Inventory {
public:
    explicit Inventory(Unreal421& engine) : engine_(engine) {}
    Focus items(const ReadContext& context);
    Focus use_item(const ReadContext& context);
    Focus dragon_balls(const ReadContext& context);
    Focus palette(const ReadContext& context, OptionsMenus& options);

private:
    Unreal421& engine_;
};

}
