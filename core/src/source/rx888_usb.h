// The USB side of the RX888 MkII driver (source_rx888.cpp), behind two small interfaces so that the driver can be tested against a fake
// radio (tests/source/test_rx888.cpp): rx888Usb() is libusb unless a test put another one in with rx888UseUsb().
//
// The radio is a Cypress FX3 with the SDDC firmware (ik1xpv's ExtIO_sddc, libsddc; the protocol below is that of the MIT-licensed
// renardspark/SDDC_Driver, Core/usb and Core/radio/RX888R2Radio.cpp, Interface.h). The FX3 enumerates as 04b4:00f3 (boot loader) until the
// firmware image is loaded into its RAM, then as 04b4:00f1 ("sdr prototypes" / "RX888mk2").
#pragma once
#include "native_common.h"
#include <functional>

namespace dect2 {
namespace native {

constexpr uint16_t kRx888Vid = 0x04b4, kRx888PidApp = 0x00f1, kRx888PidBoot = 0x00f3;

// the vendor requests of the SDDC firmware (Interface.h: FX3Command)
enum Rx888Cmd : uint8_t {
    kStartFx3 = 0xAA,     // OUT, 1 byte: start the sample stream
    kStopFx3 = 0xAB,      // OUT, 1 byte: stop it
    kTestFx3 = 0xAC,      // IN, 4 bytes: model, firmware major, minor, 0 (wValue = 0)
    kGpioFx3 = 0xAD,      // OUT, 4 bytes: the whole GPIO word
    kStartAdc = 0xB2,     // OUT, 4 bytes: the ADC clock in Hz
    kTunerInit = 0xB4,    // OUT, 4 bytes: the R828D reference clock in Hz
    kTunerTune = 0xB5,    // OUT, 8 bytes: the frequency in Hz
    kSetArg = 0xB6,       // OUT, 1 byte; wValue = the value, wIndex = the argument (Rx888Arg)
    kTunerStandby = 0xB8, // OUT, 1 byte
    kEzUsbRw = 0xA0       // the FX3 boot loader: write / read RAM (wValue, wIndex = address low, high), jump to the entry point
};
enum Rx888Arg : uint16_t { kArgR82xxLna = 1, kArgR82xxVga = 2, kArgDat31 = 10, kArgAd8340 = 11 };
// the GPIO word (Interface.h: GPIOPin)
constexpr uint32_t kGpioDither = 1u << 6, kGpioRand = 1u << 7, kGpioBiasHf = 1u << 8, kGpioBiasVhf = 1u << 9, kGpioVhfEn = 1u << 15, kGpioPgaEn = 1u << 16;
constexpr uint32_t kGpioAttSel0 = 1u << 13, kGpioAttSel1 = 1u << 14;   // the classic RX888: the HF attenuator / antenna select (no VHF_EN, no PGA)
constexpr uint8_t kModelRx888Classic = 3;   // what TESTFX3 answers in byte 0 (RadioModel: RX888, the first edition)
constexpr uint8_t kModelRx888Mk2 = 4;       // (RadioModel: RX888r2)

// The two boards share the FX3, the firmware image and the LTC2208 path; they differ in the front end (ExtIO_sddc, Core/radio: RX888Radio is
// the BBRF103 front end, RX888R2Radio the MkII one):
//   classic: HF antenna and a 3-step attenuator (-20 / -10 / 0 dB) on two GPIO bits (ATT_SEL0, ATT_SEL1; both clear = the VHF antenna),
//            no HF IF amplifier, no PGA, R82xx reference clock 32 MHz
//   MkII:    VHF_EN selects the antenna, DAT-31 attenuator (0 to 31.5 dB, 0.5 dB steps) + AD8340 VGA on the HF path, PGA_EN, reference clock 16 MHz
enum class Rx888Model { Mk2, Classic };
// The model from byte 0 of the TESTFX3 answer; false for another SDDC board (HF103, BBRF103, RX999, ...)
inline bool rx888ModelFromInfo(uint8_t byte0, Rx888Model& m) {
    if (byte0 == kModelRx888Mk2) { m = Rx888Model::Mk2; return true; }
    if (byte0 == kModelRx888Classic) { m = Rx888Model::Classic; return true; }
    return false;
}
inline const char* rx888ModelName(Rx888Model m) { return m == Rx888Model::Classic ? "RX888" : "RX888 MkII"; }
inline double rx888R82xxRefHz(Rx888Model m) { return m == Rx888Model::Classic ? 32e6 : 16e6; }

// The GPIO word for a model (the whole word goes to the radio in one request). attStep: the classic's HF attenuator step (rx888ClassicAttStep),
// ignored by the MkII (its attenuator is a SETARG).
inline uint32_t rx888GpioWord(Rx888Model m, bool vhf, bool dither, bool rand, bool pga, bool biasTee, int attStep) {
    uint32_t w = 0;
    if (dither) w |= kGpioDither;
    if (rand) w |= kGpioRand;
    if (biasTee) w |= vhf ? kGpioBiasVhf : kGpioBiasHf;
    if (m == Rx888Model::Classic) {
        if (!vhf) {   // ExtIO_sddc BBRF103Radio::UpdateattRF: step 0 = 01, 1 = 11, 2 = 10 on (SEL0, SEL1); the HF path always has one of them set
            if (attStep <= 0) w |= kGpioAttSel0;
            else if (attStep == 1) w |= kGpioAttSel0 | kGpioAttSel1;
            else w |= kGpioAttSel1;
        }
    } else {
        if (pga) w |= kGpioPgaEn;
        if (vhf) w |= kGpioVhfEn;
    }
    return w;
}
// The classic's HF attenuator step for a wanted attenuation in dB: 0 = 20 dB, 1 = 10 dB, 2 = 0 dB (the nearest of the three)
inline int rx888ClassicAttStep(double attDb) { return attDb >= 15 ? 0 : attDb >= 5 ? 1 : 2; }
inline double rx888ClassicAttStepDb(int step) { return step <= 0 ? 20.0 : step == 1 ? 10.0 : 0.0; }

// The product string of the application firmware: "RX888mk2" or "RX888" (SDDC's USBdescriptor.c). 04b4:00f1 is also what a LimeSDR-USB shows, so
// this is what says it is an RX888; the other boards of the SDDC family (HF103, BBRF103, RX999) have their own strings and are not driven.
inline bool rx888ProductIsMk2(const std::string& product) { return product.find("RX888mk2") != std::string::npos; }
inline bool rx888ProductIsClassic(const std::string& product) {
    size_t a = product.find_first_not_of(" \t\r\n"), b = product.find_last_not_of(" \t\r\n");
    return a != std::string::npos && product.substr(a, b - a + 1) == "RX888";
}
inline bool rx888ProductIsSupported(const std::string& product) { return rx888ProductIsMk2(product) || rx888ProductIsClassic(product); }

struct Rx888UsbDevice {
    uint16_t vid = 0, pid = 0;
    int bus = 0, address = 0;
    std::string manufacturer, product, serial;   // app mode only (the boot loader has none)
    // 0: the name was read (a boot loader has nothing to read). Otherwise the libusb error from opening the device to read it.
    // An application-mode FX3 that could not be opened is still listed, so a radio that just re-enumerated is not invisible.
    int nameError = 0;
    bool bootloader() const { return pid == kRx888PidBoot; }
};

// an open FX3 (the interface is claimed)
class Rx888Link {
public:
    virtual ~Rx888Link() = default;
    // a vendor request to the device; the bytes moved, or a negative libusb error code
    virtual int control(bool in, uint8_t request, uint16_t value, uint16_t index, uint8_t* data, uint16_t length) = 0;
    // false when the radio is on a USB 2 (or slower) link: it cannot carry the samples
    virtual bool superSpeed() const = 0;
    // Keeps `queued` bulk transfers of `bytes` each in flight and hands every finished one to onData (any thread of libusb's event loop:
    // return quickly). onStarted runs once they are all submitted. Blocks until keepGoing() is false (returns 0) or a transfer fails (the negative
    // libusb error code); every transfer is back before it returns.
    virtual int stream(size_t bytes, int queued, const std::function<void(const uint8_t*, size_t)>& onData, const std::function<bool()>& keepGoing,
                       const std::function<void()>& onStarted) = 0;
    // makes a blocked stream() look at keepGoing again
    virtual void interrupt() = 0;
    // The FX3 has left the bus (the firmware jump). release of the interface then can stall on the dead device; close is enough.
    virtual void noteDisconnected() {}
};

class Rx888Usb {
public:
    virtual ~Rx888Usb() = default;
    // every FX3 (04b4:00f1 and 04b4:00f3) in the order of the system. An app-mode one whose name is not "RX888mk2" is left out.
    // One whose name could not be read is included with nameError set (a LimeSDR-USB shares 04b4:00f1, so a name that was read still decides).
    virtual std::vector<Rx888UsbDevice> list() = 0;
    virtual std::unique_ptr<Rx888Link> open(const Rx888UsbDevice& d, int& libusbError) = 0;
    // After the boot loader drops off the bus: forget cached names and, for libusb, the context, so the next list() sees the new device.
    virtual void rescan() {}
};

Rx888Usb& rx888Usb();
void rx888UseUsb(Rx888Usb* usb);   // tests: nullptr goes back to libusb
// Tests: how long upload waits for the re-enumerated radio, and how often it looks. 0 restores the default.
void rx888SetReenumWaitMs(int ms);
void rx888SetReenumPollMs(int ms);

// The firmware image of the SDDC project (SDDC_FX3.img). Not shipped (the Cypress SDK code inside it has a licence of its own): found in
// this order: ONAIR_RX888_FIRMWARE (a file), SDDC_FX3.img in the OnAir codecs folders (codecFolders()).
std::vector<std::string> rx888FirmwarePaths();
// "" when the image has the format the FX3 boot loader takes (Cypress "CY" header, normal binary image with checksum, sections within the
// file, checksum correct), else what is wrong
std::string rx888FirmwareProblem(const std::vector<uint8_t>& image);
// Writes the image into the RAM of the FX3 in boot loader mode (each 4 KiB read back and compared) and jumps to it; the radio then drops off
// the bus and comes back as 04b4:00f1.
bool rx888LoadFirmware(Rx888Link& link, const std::vector<uint8_t>& image, std::string& err);

// the plain conversions (unit test): the gain slider in dB -> the settings of the radio
struct Rx888Gains {
    int attStep = 2;    // classic RX888: HF attenuator step 0 (20 dB), 1 (10 dB), 2 (0 dB); the classic has no HF IF amplifier
    int dat31 = 0;      // HF attenuator: 0..63 half dB (kArgDat31)
    int ad8340 = 0;     // HF IF gain as sent in kArgAd8340: 0x00 | 1..19 (low range) or 0x80 | 3..111 (high range)
    int ifIndex = 0;    // the position in the HF IF gain table (0..126) that ad8340 stands for
    int lna = 0;        // VHF R828D LNA + mixer step 0..28
    int vga = 0;        // VHF R828D VGA step 0..15
    double hfIfDb = 0, vhfRfDb = 0, vhfIfDb = 0;   // what those steps give
};
constexpr double kRx888GainMaxDb = 90;

// The clock and the rates (4.1). The LTC2208 is rated for 130 Msps; ExtIO_sddc accepts ADC clocks of 50 to 140 MHz (MAX_ADC_FREQ), so the
// driver sets up to 140 MHz when asked (above 130 is overclocking, with a note). The HF input sees 0 to half the clock without aliasing.
constexpr double kRx888AdcRatedHz = 130e6, kRx888AdcMaxHz = 140e6;
constexpr double kRx888MinOutHz = 0.25e6;
constexpr double kRx888MaxOutHz = kRx888AdcRatedHz;   // reported to the UI: decimation 1 at the rated clock (only half of it is unique spectrum)
struct Rx888RatePlan {
    uint32_t adcHz = 0;   // the ADC clock sent with STARTADC
    int decim = 2;        // output rate = adcHz / decim; 1 = no decimation (the real band and its mirror image)
    double outHz = 0;
};
// wantHz: the rate asked for (0: 8 Msps); adcMode: the "adc" setting ("auto", "64", "128", "exact")
Rx888RatePlan rx888RatePlan(double wantHz, const std::string& adcMode);
// The bulk transfers for an ADC clock: SDDC's 128 KiB each; enough in flight for ~32 ms of samples (32 at 64 Msps, 64 at 130), and the
// queue to the conversion thread holds ~250 ms before the oldest blocks are dropped (and counted).
struct Rx888TransferPlan {
    size_t bytes = 131072;
    int queued = 32;
    size_t maxBlocks = 256;
};
Rx888TransferPlan rx888TransferPlan(double adcHz);
Rx888Gains rx888Gains(double sliderDb, double hfAttenuatorDb, Rx888Model model = Rx888Model::Mk2);
double rx888HfIfGainDb(int index);

} // namespace native
} // namespace dect2
