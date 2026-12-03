// Browser build (Emscripten): adds USB radios through WebUSB. The browser shows its own chooser (navigator.usb.requestDevice) and
// libusb then sees the granted radio through navigator.usb.getDevices(), so the drivers need no change. Desktop builds: nothing.
#pragma once

struct App;

namespace webusb {

// The picker's WebUSB row, drawn under the radio list: the "Add USB radio..." button, one line on the browsers that have it, or
// the line that says this browser has none. A grant triggers the same radio re-scan as "Find radios".
void picker(App& a);

// Just the button (toolbar, first-run wizard): the same chooser; the tooltip says what it does or why it is off. label: nullptr
// for "Add USB radio...". Returns true on the click.
bool button(App& a, const char* label = nullptr);

// The same chooser from a menu item (the Radio list): lists the radio once granted. Off (false) where the browser has no WebUSB.
bool available(App& a);
void request();

}  // namespace webusb
