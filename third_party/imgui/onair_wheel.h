// OnAir: when may the mouse wheel change a hovered slider / drag instead of scrolling the panel it sits in. Plain code, no ImGui calls
// (tested in tests/app/test_wheel_rule.cpp).
#pragma once
namespace onair_wheel {
constexpr double kScrollGraceSec = 0.3;   // a wheel gesture that began as a scroll keeps scrolling this long after the last notch

// scrollableParent: this window or an enclosing one can scroll vertically with the wheel.
// lastScrollSec / nowSec: when the wheel last scrolled a panel instead of changing a value (negative: never).
inline bool changesValue(bool scrollableParent, double nowSec, double lastScrollSec) {
    if (scrollableParent) return false;
    return !(lastScrollSec >= 0 && nowSec - lastScrollSec < kScrollGraceSec);
}
}
