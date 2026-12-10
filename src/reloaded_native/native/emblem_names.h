#pragma once

#include <string>
#include <string_view>

namespace kakarot::native {

// The character a soul emblem's portrait shows: the game's message id for the name (empty when
// the game has none) and the English name, used when the message cannot be read.
struct EmblemName {
    std::string_view message;
    std::string name;
};

EmblemName emblem_name(std::string_view portrait_path);

}
