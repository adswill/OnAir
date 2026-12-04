// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Turns the MP4 fragments that ROUTE delivers (one stream of init + media segments per component, e.g. HEVC video and audio) into one MPEG-2
// transport stream, the input of the HLS pipeline. Timestamps of the components keep their common timeline.
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace dect2 {

class Atsc3Remux {
public:
    Atsc3Remux();
    ~Atsc3Remux();

    // Declares a component before its data arrives (so the output waits for it); `id` is chosen by the caller.
    void addComponent(int id);
    void addComponent(int id, int service);   // the same, dropped when `service` is not the number the last newService() returned (0 before the first)
    // `data` is an init segment (ftyp + moov) or a media segment (moof + mdat) in arrival order; init segments may be repeated.
    void push(int id, const std::vector<uint8_t>& data);
    void push(int id, const std::vector<uint8_t>& data, int service);   // as above, dropped when `service` is out of date (nothing is created for it)
    // Blocks until transport stream bytes are available; returns the count (>= 1), or <= 0 when stopped and everything has been read.
    int read(uint8_t* buf, int size);
    // The same with a time limit: returns 0 when nothing came within timeoutMs, and -1 when the stream has ended.
    int readTimed(uint8_t* buf, int size, int timeoutMs);
    void stop();
    // Another service: every component so far leaves the output (its demuxer ends, what it had queued is dropped), and the output starts
    // again (new PSI tables, the timestamps go on) with the components declared and pushed from now on, once a picture and a sound track
    // are there (as at the start). Component ids may be used again. Without this, a new service's init segment under an id of the old
    // one would be read with the old track's settings (its picture size and parameter sets), and the picture would break.
    // Returns the number of the new service: data given with an older number (a late object of the service that was left) is dropped.
    int newService();

    std::string error() const;
    int streamCount() const;           // streams in the output, 0 until the header is written
    bool started() const;
    size_t componentCount() const;     // the components of the service now (those of an earlier service are gone)
    // Codecs that could not be put into the output (for example AC-4 audio), by name; those components are dropped.
    std::vector<std::string> droppedCodecs() const;

    // Waits (up to the given time) for components that have not shown an init segment before writing the header, until a picture and a sound
    // track are there. A component whose init segment comes later is still taken in: the output starts again with it (new PSI tables, the
    // timestamps go on, the picture of a component new to the output from its next key frame).
    void setStartupWaitMs(int ms);
    // Paces the output to the timestamps: segments arrive in bursts (a second of picture at once), a player needs the pictures at their rate. The
    // first packet leaves `latencyMs` after it was ready and the others by their timestamps; a stream that falls behind is anchored again.
    void setRealtime(bool on, int latencyMs = 1200);

private:
    void pushTo(int id, const std::vector<uint8_t>& data, int service);
    struct Impl;
    std::unique_ptr<Impl> p_;
};

} // namespace dect2
