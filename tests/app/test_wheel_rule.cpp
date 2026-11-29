// Mouse wheel over a slider: scroll the panel when it can scroll, change the value only in a fixed panel (third_party/imgui/onair_wheel.h).
#include "onair_wheel.h"
#include <cstdio>
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
int main() {
    using onair_wheel::changesValue;
    CHECK(!changesValue(true, 10.0, -1.0));    // scrollable parent: scroll
    CHECK(changesValue(false, 10.0, -1.0));    // fixed panel, no scroll before: value change
    CHECK(!changesValue(false, 10.1, 10.0));   // mid-scroll, the pointer slid over a widget: keep scrolling
    CHECK(changesValue(false, 10.5, 10.0));    // scroll long over: the wheel is the widget's again
    CHECK(!changesValue(true, 10.5, 10.0));
    if (!fails) std::printf("wheel rule ok\n");
    return fails ? 1 : 0;
}
