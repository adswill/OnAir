// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Radio pool for scanning: the fastest sweeper scans, the other radios listen or decode what the scanner catches.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace dect2::sweep { class SweepSource; }

namespace dect2::scan {

enum class RadioRole { Scan, Listen, Decode, Off };

struct RadioCaps {
    double bandwidthHz = 0;     // usable instantaneous bandwidth
    double hopLatencyMs = 0;    // time to retune to a new frequency
    double loHz = 0, hiHz = 0;  // tunable range
};

// what the scanner found and wants somebody to listen to
struct Catch {
    double freqHz = 0;
    std::string mode;
    double bandwidthHz = 0;
    double prerollMs = 0;       // how much of the signal before the catch the listener should still get
    bool dataMode = false;      // data modes prefer a decoder radio
    int priority = 0;           // higher goes first when several catches wait
    int64_t atMs = 0;           // time of the catch, earlier goes first within one priority
};

struct Radio {
    int id = 0;
    RadioCaps caps;
    RadioRole role = RadioRole::Listen;
    bool enabled = true;        // false: the user switched it off (role Off)
    bool busy = false;
    bool hasTask = false;
    Catch task;
    sweep::SweepSource* source = nullptr;  // the radio's real sweep source, not owned; null = model only
    bool lastRetuneOk = false;             // result of the last retune to a catch
};

struct Dispatch {
    enum class Kind { Assigned, Parked, Queued, Skipped } kind = Kind::Skipped;
    int radioId = -1;           // the radio that took the catch (Assigned, Parked)
};

class RadioPool {
public:
    // Add a radio (any number, 1..N). Roles are recomputed and waiting catches are handed out.
    void addRadio(int id, const RadioCaps& caps);
    // A radio was lost or unplugged: its task is released and reassigned, roles are recomputed.
    // Returns true if the radio was known.
    bool removeRadio(int id);
    void setEnabled(int id, bool enabled);
    // Auto roles (default on): the fastest sweeper scans, the rest listen or decode. Off: the roles are the ones setRole() gave.
    void setAutoRoles(bool on);
    bool autoRoles() const { return autoRoles_; }
    // The user picks a role for one radio (Off disables it). Turns auto roles off. Scan demotes the other scanner to Listen.
    void setRole(int id, RadioRole role);
    // Attach the radio's real source (not owned, must outlive the pool). Each catch given to this radio retunes it.
    void setSource(int id, sweep::SweepSource* src);
    // A new catch from the scanner. The scanner keeps sweeping unless nothing else can take it (Parked).
    Dispatch onCatch(const Catch& c);
    // The listener or decoder finished (or the parked scanner may sweep again); queued catches move on.
    void release(int radioId);

    const std::vector<Radio>& radios() const { return radios_; }
    const Radio* find(int id) const;
    int scannerId() const;          // -1 when no radio is enabled
    bool scannerParked() const;
    size_t queued() const { return queue_.size(); }

private:
    void recomputeRoles();
    bool covers(const Radio& r, const Catch& c) const;
    Radio* pickFree(const Catch& c);
    void drainQueue();
    void start(Radio& r, const Catch& c);
    void enqueue(const Catch& c);
    std::vector<Radio> radios_;
    bool autoRoles_ = true;
    std::vector<Catch> queue_;      // kept sorted: priority descending, then time ascending
};

}  // namespace dect2::scan
