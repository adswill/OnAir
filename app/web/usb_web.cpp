// WebUSB for the browser build (see usb_web.h). Everything is under __EMSCRIPTEN__: the desktop build compiles this file to nothing.
#include "usb_web.h"

namespace webusb {}

#ifdef __EMSCRIPTEN__

#include <emscripten.h>

#include "usb_ids.h"
#include "../app.h"
#include "../ui/ui_common.h"
#include "imgui.h"

namespace webusb {
namespace {

// Module.onairUsb: the filters for requestDevice, a count of grants (the picker re-scans when it changes) and the state
// (0 idle, 1 armed: the next click on the page asks, 2 the chooser is open).
EM_JS(void, js_init, (), {
    if (!Module.onairUsb) Module.onairUsb = { filters: [], granted: 0, state: 0 };
});

EM_JS(void, js_add_filter, (int vid, int pid), {
    Module.onairUsb.filters.push({ vendorId: vid, productId: pid });
});

EM_JS(int, js_has_webusb, (), {
    return (typeof navigator !== 'undefined' && navigator.usb) ? 1 : 0;
});

EM_JS(int, js_granted, (), { return Module.onairUsb.granted; });

EM_JS(int, js_state, (), { return Module.onairUsb.state; });

// Opens the browser's chooser. requestDevice works only inside a user activation (a click, and Chrome keeps it for a few seconds).
// The button is handled in the frame after its click, so it is usually still inside that window: then the chooser opens now.
// Otherwise the next pointerup on the canvas opens it, which is a click of its own.
EM_JS(void, js_request, (), {
    const u = Module.onairUsb;
    const ask = () => {
        u.state = 2;
        navigator.usb.requestDevice({ filters: u.filters }).then(
            () => { u.granted++; u.state = 0; },
            () => { u.state = 0; });   // cancelled, or no radio: nothing to re-scan
    };
    if (navigator.userActivation && navigator.userActivation.isActive) { ask(); return; }
    if (u.state === 1) return;
    u.state = 1;
    const canvas = Module.canvas || document.querySelector('canvas');
    canvas.addEventListener('pointerup', () => { if (u.state === 1) ask(); }, { capture: true, once: true });
});

}  // namespace

// Lists a newly granted radio (as "Find radios" does). Called by every place that draws the button.
static bool poll(App& a) {
    static bool ready = false;
    static int seen = 0;
    if (!ready) {
        ready = true;
        js_init();
        for (const UsbId& id : kUsbIds) js_add_filter(id.vid, id.pid);
        seen = js_granted();
    }
    if (js_granted() != seen) {
        seen = js_granted();
        refreshDevices(a);
    }
    return js_has_webusb() != 0;
}

void picker(App& a) {
    if (!poll(a)) {
        ImGui::TextDisabled("%s", tr("This browser has no WebUSB. Use Chrome or Edge, or the OnAir SDR helper."));
        return;
    }
    if (ImGui::Button(tr("Add USB radio..."))) js_request();
    ImGui::TextDisabled("%s", tr("Works in Chrome and Edge"));
    if (js_state() == 1) ImGui::TextUnformatted(tr("Click on OnAir SDR once more to choose the radio."));
}

bool available(App& a) { return poll(a); }
void request() { js_request(); }

bool button(App& a, const char* label) {
    const bool has = poll(a);
    ImGui::BeginDisabled(!has);
    const bool clicked = ImGui::Button(label ? label : tr("Add USB radio..."));
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", has ? (js_state() == 1 ? tr("Click on OnAir SDR once more to choose the radio.")
                                                       : tr("A HackRF, RTL-SDR, Airspy or other USB radio plugged into this computer: the browser asks which one OnAir SDR may use"))
                                    : tr("This browser has no WebUSB. Use Chrome or Edge, or the OnAir SDR helper."));
    if (clicked) js_request();
    return clicked;
}

}  // namespace webusb

// libusb on the main thread: its WebUSB back end would await a promise there, which needs ASYNCIFY (not linked, CMakeLists.txt). The link
// wraps these entry points (-Wl,--wrap=...): on the main thread they answer "not supported", which every caller already treats as
// "no radio"; worker threads get the real libusb.
#include <emscripten/threading.h>
struct libusb_context;
struct libusb_device;
struct libusb_device_handle;
extern "C" {
int __real_libusb_init(libusb_context** ctx);
long __real_libusb_get_device_list(libusb_context* ctx, libusb_device*** list);
int __real_libusb_open(libusb_device* dev, libusb_device_handle** h);
int __wrap_libusb_init(libusb_context** ctx) {
    if (emscripten_is_main_runtime_thread()) { if (ctx) *ctx = nullptr; return -12; }   // LIBUSB_ERROR_NOT_SUPPORTED
    return __real_libusb_init(ctx);
}
long __wrap_libusb_get_device_list(libusb_context* ctx, libusb_device*** list) {
    if (emscripten_is_main_runtime_thread()) { if (list) *list = nullptr; return -12; }
    return __real_libusb_get_device_list(ctx, list);
}
int __wrap_libusb_open(libusb_device* dev, libusb_device_handle** h) {
    if (emscripten_is_main_runtime_thread()) { if (h) *h = nullptr; return -12; }
    return __real_libusb_open(dev, h);
}
}
#endif  // __EMSCRIPTEN__
