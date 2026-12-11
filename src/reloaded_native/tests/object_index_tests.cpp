#include "object_index.h"

#include <cstdlib>
#include <iostream>

namespace {
void require(bool condition, const char* failure)
{
    if (!condition) {
        std::cerr << failure << '\n';
        std::exit(1);
    }
}
}

int main()
{
    using kakarot::ObjectIndex;
    ObjectIndex objects;
    const auto first = objects.publish(7, 0x1200, 0x4000, 1);
    const auto sibling = objects.publish(9, 0x1300, 0x4000, 3);
    require(objects.matches(first), "fresh object cannot be resolved");
    require(objects.for_class(0x4000).size() == 2, "class lost a live instance");
    require(objects.publish(7, 0x1200, 0x4000, 1) == first,
            "unchanged slot invalidated a live reference");

    objects.retire(7);
    const auto reused = objects.publish(7, 0x1200, 0x4000, 1);
    require(!objects.matches(first) && objects.matches(reused),
            "reused slot and pointer resurrected a retired reference");
    require(objects.matches(sibling), "retiring one slot invalidated another");

    const auto unnumbered = objects.publish(11, 0x1400, 0x4000, 0);
    const auto numbered = objects.publish(11, 0x1400, 0x4000, 5);
    require(objects.matches(unnumbered) && numbered == unnumbered && objects.late_serials() == 1,
            "a serial assigned to a known object invalidated its references");
    require(objects.for_class(0x4000).size() == 3, "a late serial hid an instance from its class");
    const auto successor = objects.publish(11, 0x1400, 0x4000, 6);
    require(!objects.matches(unnumbered) && objects.matches(successor),
            "a changed serial kept the old reference alive");
    objects.retire(11);

    const auto renewed = objects.publish(7, 0x1200, 0x5000, 2);
    require(!objects.matches(reused) && objects.matches(renewed),
            "serial or class change did not replace the old reference");
    require(objects.for_class(0x4000).size() == 1 && objects.for_class(0x5000).size() == 1,
            "class lookup retained a retired object");

    objects.clear();
    require(!objects.matches(renewed) && !objects.matches(sibling),
            "world retirement left old references accessible");
    require(objects.for_class(0x4000).empty(), "world retirement left cached class entries");
}
