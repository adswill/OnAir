// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// OnAir as a CAT-controlled radio on a serial port, speaking the Kenwood TS-2000 ASCII protocol. A program that reads the radio through OmniRig
// (CSVUserlist, RRUK Scanner Linker, loggers) sees OnAir as a TS-2000 on one end of a virtual COM pair (com0com, VSPE). Off by default.
// The protocol part is pure (a command in, a reply out) and uses the same RigctlRadio the rigctl server uses; the serial part is CatSerialServer.
#pragma once
#include "dect2/net/api_policy.h"
#include <memory>
#include <string>

namespace dect2 {
namespace apipol {

// Per-connection state: the second VFO is only remembered (OnAir has one receiver frequency), and the stream buffer of a partial command.
struct Ts2000Session { double vfoB = 0; std::string pending; };

// One command without its ';' ("FA", "FA00014074000", "IF", "MD2", "ID" ...). Returns the reply, already ending in ';' (empty: nothing to say, as for every
// setter of a TS-2000). Anything unknown or not possible: "?;".
std::string ts2000Handle(const std::string& cmd, RigctlRadio& radio, Ts2000Session& sess);
// Bytes from the port in, all replies out: splits at ';' (a CR / LF between commands is skipped), keeps a partial command for the next call.
std::string ts2000Feed(const std::string& bytes, RigctlRadio& radio, Ts2000Session& sess);

int ts2000ModeOf(const std::string& rigctlMode);   // "USB" -> 2, "FM" / "WFM" / "NFM" -> 4 ...; 0 when it has no TS-2000 number
std::string ts2000IF(double hz, int mode, bool tx);   // the full answer "IF...;" (38 characters)

} // namespace apipol

struct CatSerialConfig { bool on = false; std::string port; int baud = 57600; };

class CatSerialServer {
public:
    explicit CatSerialServer(apipol::RigctlRadio& radio);
    ~CatSerialServer();
    void configure(const CatSerialConfig& c);   // opens the port (retries every 2 s while it is not there yet); off closes it
    std::string error() const;                   // empty while the port is open
    bool open() const;
private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

} // namespace dect2
