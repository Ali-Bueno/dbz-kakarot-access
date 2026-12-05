#pragma once

#include "reader.h"

#include <string>
#include <string_view>

namespace kakarot::native {

// Lists every text widget that is on screen, or visible on its own (render-target
// pages), with its full object path: the native counterpart of the Lua F7 census.
std::string screen_census(Unreal421& engine, UnrealUi& ui, std::string_view adapter, const Focus& focus);

}
