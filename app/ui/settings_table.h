// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Every row of the Settings window: category, label, help, default, limits. No ImGui, no App (settings_logic.h), so the test can check it.
// The key is the stored name: for a field of App it is the key of app/state/prefs.cpp, so Settings and the old menus read and write the same value.
#pragma once
#include "settings_logic.h"
#ifndef N_
#define N_(s) s   // marks a text for the translation catalogs (app/i18n); tr() runs when it is shown
#endif

namespace settings {

// category names (the window translates them)
inline const char* const kGeneral = N_("General");
inline const char* const kAppearance = N_("Appearance");
inline const char* const kAccess = N_("Accessibility");        // 5.1
inline const char* const kDisplay = N_("Spectrum and waterfall");
inline const char* const kRadio = N_("Radio");
inline const char* const kAudioC = N_("Audio");
inline const char* const kFiles = N_("Recording and files");
inline const char* const kDecoding = N_("Decoding");
inline const char* const kLocation = N_("Location");
inline const char* const kNetwork = N_("Network and updates");
inline const char* const kPrivacy = N_("Privacy");
inline const char* const kStreamer = N_("Streamer");
inline const char* const kPlugins = N_("Plug-ins and scripts");
inline const char* const kAdvanced = N_("Advanced");
inline const char* const kUnits = N_("Units");                 // 4.0
inline const char* const kKeys = N_("Keyboard and mouse");     // 4.0
inline const char* const kNotify = N_("Notifications");        // 4.0
inline const char* const kPerf = N_("Performance");            // 4.0
inline const char* const kProfiles = N_("Profiles");           // 4.0

inline const std::vector<Info>& table() {
    using K = Kind;
    static const std::vector<Info> t = {
        // ---- General
        {"uiLang", kGeneral, N_("Language"), N_("The interface language. Same as the system follows the computer."), "translate locale", K::Custom},
        {"easyMode", kGeneral, N_("Easy mode"), N_("Every mode opens its Simple view: the spectrum and one screen with a Start button and the key controls. Off: the detailed tabs."), "simple advanced beginner one button start easy", K::Custom},
        {"regionPreset", kGeneral, N_("Region preset"), N_("One click sets the band plan, TV channels, FM band and step, default frequencies and units for a region (Lithuania, EU, ...)."), "region country lithuania eu europe units metric imperial band plan fm", K::Custom},
        {"setupRun", kGeneral, N_("First-run setup"), N_("Open the setup again: radio, region, antenna, interests, voice codecs."), "wizard first run setup codecs antenna", K::Link},
        {"modeVisLink", kGeneral, N_("Modes shown"), N_("Choose which modes the mode lists, picker and keys 1-9 show."), "hide favourites groups", K::Link},
        {"startMode", kGeneral, N_("Start-up mode"), N_("The mode OnAir SDR opens with: the one you had last (default) or always the same one."), "startup launch begin mode open with", K::Custom},
        {"openIn", kGeneral, N_("Open in"), N_("The screen OnAir SDR opens with: the mode of the last run (default), Listen (General), or the decoder (the mode of the last run, never General). A new profile opens in Listen (General) on the FM band."), "start open launch listen general decoder last mode", K::Choice, 0, 0, 0, N_("The mode of the last run|Listen (General)|The decoder")},
        {"startFreqMode", kGeneral, N_("Start-up frequency"), N_("The frequency OnAir SDR starts on: the last one (default) or a fixed frequency below."), "startup launch begin tune", K::Choice, 0, 0, 0, N_("The last frequency|A fixed frequency")},
        {"startFreqMhz", kGeneral, N_("Fixed start-up frequency (MHz)"), N_("Used when Start-up frequency is A fixed frequency."), "startup launch mhz", K::Float, 100, 0.001, 100000, nullptr, nullptr, "", false, false, "!%.6f"},
        {"autoStartRx", kGeneral, N_("Start the receiver when OnAir SDR starts"), N_("Opens the radio you used last and starts receiving at once. Off (default): press Start."), "auto start launch radio open receive", K::Bool, 0},
        {"starPromptOn", kGeneral, N_("Star reminder"), N_("Now and then a small card asks if you would star OnAir SDR on GitHub. Off: it never shows. Nothing is sent anywhere."), "star github rate popup", K::Bool, 1},
        {"sessionRestore", kGeneral, N_("After a crash, restore the last session"), N_("When OnAir SDR did not end normally: ask (default), restore it at once, or never offer it."), "crash restore session recover workspace", K::Choice, 0, 0, 0, N_("Ask|Always restore|Never offer")},
        {"modeKeepFreq", kGeneral, N_("Keep the frequency when changing mode"), N_("Changing mode keeps the frequency the radio is on instead of jumping to the new mode's default (the Mode Browser has the same checkbox; Shift-click does it once)."), "keep frequency mode change switch default jump", K::Bool, 0},
        {"confirmExit", kGeneral, N_("Confirm before quitting"), N_("Ask before the window closes: never (default), only while the radio receives or records, or always."), "quit exit close window ask", K::Choice, 0, 0, 0, N_("Never|While receiving or recording|Always")},
        {"discordOn", kGeneral, N_("Show in Discord"), N_("Rich Presence: tell Discord which mode you listen to. Off until you turn it on."), "presence", K::Bool, 0, 0, 0, nullptr, nullptr, "", true},
        {"discordFreq", kGeneral, N_("Show the frequency in Discord"), N_("Include the tuned frequency in the Discord status."), "presence", K::Bool, 1, 0, 0, nullptr, nullptr, "", true},
        // ---- Appearance
        {"uiTheme", kAppearance, N_("Colour palette"), N_("Terminal, Instrument, Mono, Dev A (graphite) or Dev B (terminal green)."), "theme look colours", K::Choice, 3, 0, 0, "Terminal|Instrument|Mono|Dev A (graphite)|Dev B (terminal green)"},
        {"uiSimpleMenus", kAppearance, N_("Simple layout"), N_("Fewer menus: Listen, Decode, Record, Settings and Help, larger buttons, everything else under More. Off by default; nothing else changes."), "simple easy menus fewer menu bar large", K::Bool, 0},
        {"accent", kAppearance, N_("Own accent colour"), N_("Replace the accent colour of the interface."), "colour color theme", K::Custom},
        {"uiVariant", kAppearance, N_("Layout of the interface"), N_("Sidebar (default), Scope, Tiles, Faceplate and the Scope variants, Panel."), "layout variant", K::Choice, 0, 0, 0, "Sidebar|Scope|Tiles|Faceplate|Scope: Cinema|Scope: Meters|Scope: Dock|Panel"},
        {"meterStyle", kAppearance, N_("Meters"), N_("Level, gain and S-meter bars: Bars (default) or Analogue dials, small moving-coil meters with a needle, a peak marker and coloured zones."), "meter dial needle analogue gain level bar s-meter", K::Choice, 0, 0, 0, N_("Bars|Analogue dials")},
        {"layoutUnified", kAppearance, N_("Unified layout"), N_("Spectrum and waterfall stay above the decoded views instead of separate tabs."), "classic tabs", K::Bool, 0},
        {"viewSwitchScale", kAppearance, N_("RX / TX / Ham / Scan buttons size"), N_("Size of the big RX, TX, Ham and Scan buttons at the top. 1 is the default; smaller leaves more room."), "rx tx ham scan view switch buttons size small large mode bar", K::Float, 1, 0.5, 1.5, nullptr, nullptr, "", false, false, "%.2f"},
        {"uiTypography", kAppearance, N_("Font look"), N_("Clean (default), Current or Compact."), "typography fonts cjk", K::Custom, 0, 0, 0, nullptr, nullptr, "", false, true},
        {"modeRowText", kAppearance, N_("Mode list: title and subtitle"), N_("Each row of the mode list shows the mode name and a short description. Both (default), only the title, or only the subtitle. Long text is cut with an ellipsis; hover a row to read all of it."), "title subtitle description mode list names compact narrow window width truncate", K::Choice, 0, 0, 0, N_("Title and subtitle|Title only|Subtitle only")},
        {"restoreView", kAppearance, N_("Restore the default view"), N_("Back to the new interface, Sidebar layout, no touch mode, no docking. Also Ctrl+Shift+M and View > Restore the default view."), "reset layout menu bar hidden compact classic", K::Custom},
        {"touchUi", kAppearance, N_("Touch interface"), N_("Big buttons, an on-screen keypad and a full-screen mode picker for tablets."), "tablet android large rows", K::Bool, 0},
        {"touchSize", kAppearance, N_("Touch control size"), N_("Height and padding of the touch interface's buttons, top bar and dock. Smaller leaves more room for the panels on small screens."), "touch button size small compact large bar dock 640x480", K::Choice, 2, 0, 0, N_("Small|Compact|Default|Large|Extra large")},
        {"touchScale", kAppearance, N_("Touch text size"), N_("Extra text scale of the touch interface."), "touch large", K::Float, 1.35, 1, 2, nullptr, nullptr, "", true},
        // ---- Accessibility (5.1, #667)
        {"screenReader", kAccess, N_("Speak the interface (screen reader)"), N_("OnAir SDR says the item you reach with the Tab and arrow keys, the mode and the frequency out loud through the system voice (Windows speech, VoiceOver voice on macOS, speech-dispatcher on Linux). Works together with the keyboard: Tab, the arrow keys, Space and Enter. Ctrl+Alt+F says the frequency, Ctrl+Alt+M the mode, Ctrl+Alt+R the last decoded message. Off by default."), "accessibility blind nvda jaws orca voiceover speech speak narrator keyboard", K::Bool, 0},
        {"screenReaderTree", kAccess, N_("Let screen readers read the window"), N_("VoiceOver, NVDA, Narrator and Orca can read every button, slider, list and text of the window, move to it and press it, and hear new decoded messages. It only works while a screen reader is running. On by default."), "accessibility blind nvda jaws orca voiceover narrator screen reader tree accesskit", K::Bool, 1},
        {"reduceMotion", kAccess, N_("Reduce motion"), N_("Indicators that pulse (the transmit lamp, the direction finder, the guided tour) stay steady instead."), "motion animation pulse blink accessibility", K::Bool, 0},
        {"themeMode", kAccess, N_("Light or high contrast"), N_("Dark (default), light, or black/white/yellow high contrast."), "theme light dark contrast accessibility", K::Custom},
        {"uiTextScale", kAccess, N_("Text size"), N_("Scale of all text and controls (also Ctrl+ and Ctrl-)."), "ui scale zoom font size", K::Float, 1, 0.8, 2, nullptr, nullptr, "", false, false, "%.2f"},
        {"a11yKeyboard", kAccess, N_("Keyboard control"), N_("Move through every control with Tab, Shift+Tab, the arrow keys, Space and Enter; Esc closes a pop-up. Automatic: on while Speak the interface is on. Always on, or off."), "keyboard navigation tab focus arrows accessibility blind", K::Choice, 0, 0, 0, N_("Automatic|Always on|Off")},
        {"a11yFocusRing", kAccess, N_("Focus ring"), N_("The frame around the control the keyboard is on. Thick and bright is 4 pixels wide and easy to see."), "focus ring cursor outline visible low vision accessibility", K::Choice, 0, 0, 0, N_("Standard|Thick and bright")},
        {"a11ySpeakFocus", kAccess, N_("Say each control as I reach it"), N_("With Speak the interface on, the name and state of the control the keyboard moves to is read out. Off: only the frequency, the mode and decoded messages."), "speak focus read label accessibility", K::Bool, 1},
        {"a11ySpeakDecodes", kAccess, N_("Say new decoded messages"), N_("With Speak the interface on, a new decoded message is read out, at most one every 3 seconds. Ctrl+Alt+R always reads the last one."), "speak decode message read accessibility", K::Bool, 1},
        {"a11ySpeechSpeed", kAccess, N_("Speech speed"), N_("How fast OnAir SDR speaks. 1 is the voice's normal speed."), "speech rate speed voice tts accessibility", K::Float, 1, 0.5, 2, nullptr, nullptr, "", false, false, "%.2f"},
        {"a11ySpeechVolume", kAccess, N_("Speech volume (%)"), N_("How loud OnAir SDR speaks, as a share of the system voice volume."), "speech volume voice tts accessibility", K::Float, 100, 0, 100, nullptr, nullptr, "", false, false, "%.0f"},
        {"a11yShortcuts", kAccess, N_("Keyboard shortcuts"), N_("The read-out keys and the main keys for use without a mouse."), "keys shortcuts hotkeys read out accessibility", K::Custom},
        {"a11yHelp", kAccess, N_("Help for screen reader and keyboard users"), N_("What works with VoiceOver, NVDA, Narrator and Orca, and how to report a problem."), "accessibility help guide nvda voiceover orca narrator blind", K::Custom},
        // ---- Units
        {"timeDisplay", kUnits, N_("Time display"), N_("Show times in UTC or in this computer's local time, with or without the zone label."), "utc local clock 24h 12h date time zone", K::Custom},
        {"adsbUnits", kUnits, N_("Aircraft units"), N_("ADS-B, Mode A/C and HFDL: aviation units (knots, feet, nautical miles) or metric (km/h or m/s, metres, km). Only what is shown and exported changes; the feeds stay in aviation units."), "distance altitude speed km mi nm nautical miles feet metres knots aviation metric", K::Choice, 0, 0, 0, N_("Aviation (kt, ft, nm)|Metric")},
        {"adsbSpeedUnit", kUnits, N_("Metric speed"), N_("km/h or m/s, when the aircraft units are metric."), "speed kmh ms", K::Choice, 0, 0, 0, "km/h|m/s"},
        {"uiPreviews", kAppearance, N_("Previews of the looks"), N_("Hover a colour palette, layout, font look, text size or waterfall colour map (in Settings and the View menu) to see a small picture of the interface with it. Nothing changes until you pick one."), "preview hover thumbnail tooltip picture", K::Bool, 1},
        // ---- Spectrum and waterfall
        {"specWheelAction", kDisplay, N_("Mouse wheel action"), N_("Without modifiers, choose whether the wheel tunes by the step on the VFO band and zooms elsewhere, always tunes, or always zooms. Ctrl and Shift retain their usual zoom actions."), "mouse wheel vfo tune zoom scroll", K::Choice, 0, 0, 0, N_("tune on VFO band else zoom|tune only|zoom only")},
        {"wfMap3", kDisplay, N_("Waterfall colours"), N_("The colour map of the waterfall."), "palette colormap heat viridis", K::Choice, 15, 0, 0,
         "Classic|Viridis|Inferno|Grey|Turbo|Cividis|Magma|Deep heat|Ice|Fire|Night (red)|High contrast|Custom|Smooth heat|Deep blue|Navy heat|Blue green", "0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16"},
        {"wfAutoFloor", kDisplay, N_("Waterfall range follows the noise floor"), N_("The intensity range tracks the noise so weak signals show."), "auto level", K::Bool, 1},
        {"wfGamma", kDisplay, N_("Waterfall contrast curve"), N_("Below 1 lifts weak signals."), "gamma", K::Float, 1, 0.4, 2.5, nullptr, nullptr, "", true},
        {"wfSat", kDisplay, N_("Waterfall colour intensity"), N_("How vivid the waterfall colours are, apart from the level range: 0 is grey, 1 the map as it is, 2 twice as saturated."), "saturation colour vivid intensity", K::Float, 1, 0, 2, nullptr, nullptr, "", true},
        {"wfBright", kDisplay, N_("Waterfall brightness"), N_("Shifts every level."), "", K::Float, 0, -0.5, 0.5, nullptr, nullptr, "", true},
        {"wfContrast", kDisplay, N_("Waterfall contrast"), N_("Stretches the levels."), "", K::Float, 1, 0.25, 4, nullptr, nullptr, "", true},
        {"wfClock", kDisplay, N_("Clock time on the waterfall"), N_("Label rows with the clock time instead of seconds ago."), "time scale", K::Bool, 0},
        {"wfAvg", kDisplay, N_("Average slow rows"), N_("A slow waterfall shows the average of the frames in between, not the highest level."), "", K::Bool, 0, 0, 0, nullptr, nullptr, "", true},
        {"wfRowTau", kDisplay, N_("Waterfall time smoothing (seconds)"), N_("Averages each waterfall row with the rows before it. 0 (default) shows every spectrum frame as it is, with no smoothing in time; higher values smooth the noise but smear short bursts over several rows."), "smoothing smooth blur average persistence time", K::Float, 0, 0, 2, nullptr, nullptr, "", true, false, "%.2f"},
        {"wfLowPass", kDisplay, N_("Waterfall noise reduction"), N_("A 2D smoothing of the waterfall."), "smooth", K::Bool, 0, 0, 0, nullptr, nullptr, "", true},
        {"specAutoDb", kDisplay, N_("Spectrum range follows the noise floor"), N_("The dB range of the spectrum follows the view."), "auto db", K::Bool, 1},
        {"specPerHz", kDisplay, N_("Levels in dB per Hz"), N_("The noise floor stays put when the FFT size changes. Off: dB per bin."), "psd", K::Bool, 1, 0, 0, nullptr, nullptr, "", true},
        {"specDbm", kDisplay, N_("Show dBm instead of dBFS"), N_("Levels as dBm where the radio is calibrated."), "level units", K::Bool, 0},
        {"specFill", kDisplay, N_("Fill under the spectrum line"), N_("Colour the area under the spectrum line."), "", K::Bool, 1},
        {"specGrid", kDisplay, N_("Grid"), N_("Show the grid lines behind the spectrum."), "", K::Bool, 1},
        {"specPeaks", kDisplay, N_("Peak markers"), N_("Mark the strongest peaks on the spectrum."), "", K::Bool, 0},
        {"specReadout", kDisplay, N_("Level readout at the cursor"), N_("Show the level and frequency under the mouse pointer."), "", K::Bool, 1},
        {"specLine", kDisplay, N_("Spectrum line thickness"), N_("How thick the spectrum line is drawn."), "", K::Float, 1.2, 0.6, 3, nullptr, nullptr, "", true},
        {"specAvgSec", kDisplay, N_("Spectrum averaging (seconds)"), N_("Time constant of the averaged trace. 0 shows the raw frames."), "smoothing", K::Float, 0.08, 0, 5, nullptr, nullptr, "", true, false, "%.2f"},
        {"holdDecay", kDisplay, N_("Max-hold fall (dB per second)"), N_("How fast the max-hold line falls. 0 keeps it until reset."), "peak hold", K::Float, 4.5, 0, 60, nullptr, nullptr, "", true, false, "%.1f"},
        {"specFft", kDisplay, N_("FFT size"), N_("Bins of the spectrum. Automatic picks 8192 to 32768 from the sample rate; more bins show finer detail and cost more CPU."), "fft bins resolution rbw", K::Choice, 0, 0, 0, N_("Automatic|4096|8192|16384|32768|65536|131072|262144"), "0,4096,8192,16384,32768,65536,131072,262144"},
        {"wfRate", kDisplay, N_("Waterfall speed"), N_("Rows per second. Every frame (default) is about 30; slower rows each keep the highest level of the frames in between."), "waterfall speed rows scroll slow fast time", K::Choice, 0, 0, 0, N_("Every frame|60 rows/s|10 rows/s|5 rows/s|2 rows/s|1 row/s|1 row per 10 s|1 row per minute"), "0,60,10,5,2,1,0.1,0.0166667"},
        {"specHold", kDisplay, N_("Max-hold line"), N_("A second line that keeps the highest level, falling at the rate above."), "peak hold max", K::Bool, 0},
        {"minHold", kDisplay, N_("Min-hold line"), N_("A line under the signals at the lowest level (the noise floor)."), "min hold floor", K::Bool, 0, 0, 0, nullptr, nullptr, "", true},
        {"specNfMarker", kDisplay, N_("Noise floor line"), N_("A line at the noise floor with its level."), "noise floor marker", K::Bool, 0},
        {"specLabels", kDisplay, N_("Station names on the spectrum"), N_("Names from the band plan, the frequency database, FM, DAB, DVB and the memories on the spectrum and the waterfall."), "labels names band plan", K::Bool, 1},
        {"wfLabels", kDisplay, N_("Station names on the waterfall"), N_("Draw the station names over the waterfall too. Turn it off to keep the waterfall clear and the names on the spectrum."), "labels names waterfall", K::Bool, 1},
        {"traceColor", kDisplay, N_("Spectrum line colour"), N_("The colour of the spectrum line. The colour-blind safe ones read for everybody."), "trace colour color line cb colour-blind", K::Choice, 0, 0, 0, N_("Soft white|Amber|Green|Cyan|Yellow|Orange (CB safe)|Sky blue (CB safe)|Pink|Light blue|Pale cyan|Pale steel")},
        {"holdColor", kDisplay, N_("Max-hold line colour"), N_("The usual grey, or one of the line colours."), "hold colour color", K::Choice, -1, 0, 0, N_("Grey (default)|Soft white|Amber|Green|Cyan|Yellow|Orange (CB safe)|Sky blue (CB safe)|Pink|Light blue|Pale cyan|Pale steel"), "-1,0,1,2,3,4,5,6,7,8,9,10", "", true},
        {"specSmoothTrace", kDisplay, N_("Smooth the spectrum line"), N_("Mild smoothing passes over the line; As the look keeps the look's own choice."), "smooth trace line", K::Choice, -1, 0, 0, N_("As the look|Off|1|2|3|4"), "-1,0,1,2,3,4", "", true},
        {"specAxisLabels", kDisplay, N_("Frequency scale"), N_("Frequencies, or offsets from the tuned frequency."), "axis scale offset labels", K::Choice, -1, 0, 0, N_("As the look|Frequencies|Offsets from the tuned frequency"), "-1,0,1", "", true},
        {"specLabelSize", kDisplay, N_("Scale text size"), N_("Size of the scale numbers, times the look's own."), "axis font labels size", K::Float, 1, 0.7, 1.6, nullptr, nullptr, "", true},
        {"specSmoothZoom", kDisplay, N_("Smooth zoom"), N_("The wheel zoom eases in over a few frames. Off: it jumps."), "zoom animation ease", K::Bool, 1, 0, 0, nullptr, nullptr, "", true},
        {"wfFloorBelow", kDisplay, N_("Waterfall floor below the noise (dB)"), N_("With the range following the noise floor: how far under the noise the darkest colour sits."), "auto floor level", K::Float, 4, 0, 40, nullptr, nullptr, "", true, false, "%.1f"},
        {"wfFloorSpan", kDisplay, N_("Waterfall range (dB)"), N_("With the range following the noise floor: from the darkest to the brightest colour."), "auto range span", K::Float, 55, 20, 120, nullptr, nullptr, "", true, false, "%.0f"},
        {"specDefLo", kDisplay, N_("Default range: bottom (dB)"), N_("Where the spectrum's scale starts after Reset and the range key (Ctrl+Home by default)."), "default db range min bottom reset", K::Float, -110, -160, 0, nullptr, nullptr, "", true, false, "%.0f"},
        {"specDefHi", kDisplay, N_("Default range: top (dB)"), N_("Where the spectrum's scale ends after Reset and the range key."), "default db range max top reset", K::Float, -30, -150, 20, nullptr, nullptr, "", true, false, "%.0f"},
        {"dbKeyStep", kDisplay, N_("Range keys step (dB)"), N_("How far the range keys (Ctrl+Up and Ctrl+Down by default) move the scale."), "db step keys range", K::Float, 5, 1, 20, nullptr, nullptr, "", true, false, "%.0f"},
        // ---- Radio
        {"tuningMode", kRadio, N_("Spectrum click"), N_("Retune the radio or only move the decode offset (sticky LO)."), "tune lo", K::Choice, 0, 0, 0, "Retune the radio|Move the decode offset only"},
        {"centreTuning", kRadio, N_("Click centres the radio"), N_("A click on the spectrum puts the radio centre there."), "", K::Bool, 0, 0, 0, nullptr, nullptr, "", true},
        {"specDrag", kRadio, N_("Drag on spectrum"), N_("Tune: press on the spectrum or waterfall to tune there and drag to keep tuning, Shift or Ctrl for fine steps; drag the frequency scale, right- or middle-drag, or the wheel over the scale to pan. Pan: a drag moves the view and a click tunes (the old OnAir SDR)."), "drag tune pan sdr++ vfo mouse", K::Choice, 0, 0, 0, "Tune (like SDR++)|Pan (old OnAir SDR)"},
        {"dragMovesTuned", kRadio, N_("Dragging the band moves the tuned frequency"), N_("When you drag the view past the edge of the band, the tuned frequency moves with the radio. Off: only the radio centre moves."), "pan", K::Bool, 0, 0, 0, nullptr, nullptr, "", true},
        {"specSnapHz", kRadio, N_("Click snaps to a multiple of (Hz)"), N_("0 uses the mode's own step."), "step snap", K::Int, 0, 0, 1000000, nullptr, nullptr, "", true},
        {"bwAuto", kRadio, N_("Measure the channel width by itself"), N_("The engine measures the width and switches (DVB)."), "bandwidth auto", K::Bool, 1},
        {"agcOn", kRadio, N_("Automatic gain"), N_("The radio's gain is set by itself (Auto in the gain control); off: the gains you set."), "agc auto gain lna vga", K::Bool, 0},
        {"dcRemove", kRadio, N_("Remove the DC spike"), N_("Takes the centre spike of the radio out of the samples."), "dc offset spike centre", K::Bool, 0},
        {"iqCorrect", kRadio, N_("Correct IQ imbalance"), N_("Removes the mirror image a radio's IQ imbalance makes."), "iq imbalance image mirror", K::Bool, 0},
        {"offsetTune", kRadio, N_("Tune off-centre by itself"), N_("Keeps the wanted signal away from the radio's centre spike."), "offset tuning dc lo", K::Bool, 0, 0, 0, nullptr, nullptr, "", true},
        {"spurNotch", kRadio, N_("Notch fixed spurs"), N_("Finds carriers that never move (the radio's own) and removes them."), "spur birdie notch", K::Bool, 0, 0, 0, nullptr, nullptr, "", true},
        {"nbOn", kRadio, N_("Noise blanker"), N_("Cuts short pulses (ignition, power lines)."), "noise blanker impulse nb", K::Bool, 0},
        {"nbThr", kRadio, N_("Noise blanker threshold"), N_("Times the mean level that counts as a pulse. Lower cuts more."), "noise blanker", K::Float, 8, 2, 40, nullptr, nullptr, "", true, false, "%.1f"},
        {"nbWidthUs", kRadio, N_("Noise blanker width (us)"), N_("How long each cut is."), "noise blanker", K::Float, 20, 2, 2000, nullptr, nullptr, "", true, false, "%.0f"},
        // ---- Audio
        {"popTop", kAudioC, N_("Video pop-out stays on top"), N_("The pop-out video window stays above other windows."), "window", K::Bool, 1},
        {"subsOn", kAudioC, N_("Show subtitles"), N_("Subtitles of the video modes, when the station sends them."), "teletext captions", K::Bool, 1},
        {"surroundLayout", kAudioC, N_("TV sound speakers"), N_("Automatic plays 5.1 or 7.1 TV sound (Dolby Digital, Dolby Digital Plus, the bed of Dolby Atmos) on as many speakers as the output device has, and mixes it to stereo otherwise. Or always stereo, stereo with Dolby Surround (Lt/Rt) matrix for a surround decoder, 5.1 or 7.1."), "dolby atmos surround 5.1 7.1 downmix ac-3 e-ac-3 eac3 channels speakers", K::Choice, 0, 0, 0, N_("Automatic (the device's speakers)|Stereo|Stereo, Dolby Surround (Lt/Rt)|5.1|7.1")},
        {"dolbyPassthrough", kAudioC, N_("Pass Dolby audio through to my receiver (bitstream, experimental)"), N_("Sends Dolby Digital and Dolby Digital Plus (with its Dolby Atmos) untouched over HDMI or optical to an AV receiver or soundbar, which decodes it: OnAir SDR decodes nothing. Works only with devices that accept a bitstream; a laptop's own speakers cannot take it. Not tested on real hardware yet. The volume is then set on the receiver."), "dolby atmos passthrough bitstream hdmi spdif optical receiver soundbar iec 61937 e-ac-3 ac-3", K::Bool, 0},
        {"audioMirrorOn", kAudioC, N_("Also send to a second device"), N_("Sends the sound of every mode to the output below as well as to the speaker: for a virtual audio cable that another program (fldigi, WSJT-X, DSD) reads."), "virtual audio cable mirror second output copy", K::Bool, 0},
        {"audioMirrorDev", kAudioC, N_("Second output device"), N_("The device for the copy of the sound. Empty: the system's default output."), "virtual audio cable device output", K::Text, 0, 0, 0, nullptr, nullptr, "", true},
        {"audioMirrorVol", kAudioC, N_("Second output volume (%)"), N_("The level of the copy. The speaker is not changed."), "virtual audio cable volume level", K::Float, 100, 0, 100, nullptr, nullptr, "", true, false, "%.0f"},
        {"audioMirrorMuteSpk", kAudioC, N_("Mute the speaker"), N_("Silences the speaker while the sound goes to the second device."), "virtual audio cable silent speaker", K::Bool, 0},
        {"audioDevDefault", kAudioC, N_("Output device"), N_("The sound output for every mode that has not picked its own in its Audio pop-up. Default: the system's."), "sound card speakers headphones output device", K::Custom},
        {"aclDefAgc", kAudioC, N_("Audio AGC for new modes"), N_("The audio level control a mode starts with the first time you use it. Each mode keeps its own after that."), "agc level loudness default", K::Choice, 0, 0, 0, N_("Off|Fast|Slow")},
        {"aclDefSq", kAudioC, N_("Squelch for new modes"), N_("The squelch a mode starts with the first time you use it: off, by level, or by speech-to-noise."), "squelch default mute noise", K::Choice, 0, 0, 0, N_("Off|Level|Speech to noise")},
        {"aclDefSqDb", kAudioC, N_("Squelch opens at (dB)"), N_("Level squelch: dBFS. Speech to noise: dB."), "squelch threshold", K::Float, -50, -120, 40, nullptr, nullptr, "", true, false, "%.0f"},
        {"fmBass", kAudioC, N_("FM bass (dB)"), N_("Tone control of FM broadcast."), "tone eq bass", K::Int, 0, -6, 6},
        {"fmTreble", kAudioC, N_("FM treble (dB)"), N_("Tone control of FM broadcast."), "tone eq treble", K::Int, 0, -6, 6},
        {"fmWarm", kAudioC, N_("FM warm sound"), N_("A gentle -3 dB above 6 kHz."), "tone warm", K::Bool, 0},
        {"fmAudioBw", kAudioC, N_("FM audio bandwidth"), N_("Full is 15 kHz; narrower is quieter on a weak station."), "audio bandwidth filter", K::Choice, 0, 0, 0, N_("Full (15 kHz)|12 kHz|8 kHz|5 kHz"), "0,12000,8000,5000"},
        {"smoothGaps", kAudioC, N_("Hide short drop-outs"), N_("Fills short gaps in TV and DAB sound instead of a click."), "conceal gaps drop click", K::Bool, 0, 0, 0, nullptr, nullptr, "", true},
        {"audioBoostDb", kAudioC, N_("Loudness boost (dB)"), N_("Extra gain after the volume slider, with a soft limiter against clipping. Raise it when the sound is too quiet even at full volume; 0 is the old level."), "loud louder quiet quieter volume gain boost level low", K::Float, 9, 0, 24, nullptr, nullptr, "", true, false, "%.0f"},
        {"audioRate", kAudioC, N_("Sound card rate (Hz)"), N_("The sample rate of the sound card input and output."), "sample rate sound card", K::Choice, 48000, 0, 0, "8000|16000|22050|24000|32000|44100|48000|96000|192000", "8000,16000,22050,24000,32000,44100,48000,96000,192000", "", true, true},
        {"iecDevice", kAudioC, N_("Passthrough output"), N_("The output that goes to the receiver. Empty: the TV sound's output. Linux: an ALSA device such as hdmi:CARD=0,DEV=0 (the receiver's HDMI port)."), "passthrough bitstream device alsa hdmi", K::Text, 0, 0, 0, nullptr, nullptr, "", true},
        // ---- Recording and files
        {"recFormat", kFiles, N_("IQ recording format"), N_("8-bit (small), float (exact) or X-Midas BLUE .tmp with float samples."), "iq record file", K::Choice, 0, 0, 0, "8-bit|Float|X-Midas BLUE (.tmp)|16-bit"},
        {"recordingsFolder", kFiles, N_("Recordings folder"), N_("Where recordings (IQ, audio, images, logs) are saved. Choose your own folder; default is inside the data folder."), "folder directory path open recordings", K::Custom},
        {"dataFolder", kFiles, N_("Data folder"), N_("Where recordings, layouts and settings live."), "folder directory path open", K::Custom},
        {"recNamePattern", kFiles, N_("IQ file name"), N_("Tokens: {mode} {freq} (MHz) {khz} {rate} (Msps) {date} {time} {utcdate} {utctime}. Empty: onair_{mode}_{freq}MHz_{rate}Msps_{date}-{time}. Keep {freq}MHz and {rate}Msps so OnAir SDR can read the file back."), "file name pattern tokens naming", K::Text, 0, 0, 0, nullptr, nullptr, ""},
        {"recSplitMb", kFiles, N_("Split IQ recordings every (MB)"), N_("Starts a new file when one reaches this size. 0: one file."), "split size chunk", K::Int, 0, 0, 1000000},
        {"recMinFreeMb", kFiles, N_("Stop recording below free space (MB)"), N_("An IQ recording stops when the disk has less than this left. 0: only when it is full."), "disk space guard free full", K::Int, 200, 0, 1000000},
        {"recSigmf", kFiles, N_("SigMF metadata beside IQ files"), N_("A .sigmf-meta file with the frequency, rate and mode next to each recording."), "sigmf meta", K::Bool, 1},
        {"audioRecFmt", kFiles, N_("Audio recording format"), N_("WAV, FLAC or MP3 (MP3 needs the LAME library)."), "audio record wav flac mp3", K::Choice, 0, 0, 0, "WAV|FLAC|MP3"},
        {"audioRecGate", kFiles, N_("Record audio only while there is sound"), N_("Leaves the silence out."), "gate vox silence", K::Bool, 0},
        {"audioRecSplit", kFiles, N_("One audio file per transmission"), N_("A new file each time the sound starts again."), "split vox", K::Bool, 0},
        {"audioRecKeep", kFiles, N_("Keep recording audio across retunes"), N_("Off: a retune ends the file."), "retune", K::Bool, 0, 0, 0, nullptr, nullptr, "", true},
        // ---- Decoding
        {"fmMono", kDecoding, N_("FM: force mono"), N_("A weak station is quieter in mono."), "stereo", K::Bool, 0},
        {"fmStereo", kDecoding, N_("FM stereo"), N_("Auto, mono, or stereo whenever a pilot is there."), "", K::Choice, 0, 0, 0, "Auto|Mono|Stereo"},
        {"fmDeemph", kDecoding, N_("FM de-emphasis"), N_("50 us (Europe, most of the world) or 75 us (Americas); Off for a flat response."), "tone", K::Choice, 50, 0, 0, "Off|50 us|75 us", "0,50,75"},
        {"fmRegion", kDecoding, N_("RDS meanings"), N_("Auto picks RBDS for odd tenths of a MHz; or force RDS (Europe) or RBDS (US)."), "rbds", K::Choice, 0, 0, 0, "Auto|RDS (Europe)|RBDS (US)"},
        {"fmSquelch", kDecoding, N_("FM squelch (dB SNR)"), N_("0 is off."), "", K::Int, 0, 0, 40},
        {"staleVdl2", kDecoding, N_("Remove after: VDL2"), N_("How long after it was last heard an entry stays in the list and on the map. Default is the rule of the mode; Never keeps everything."), "age expire stale drop forget remove aircraft vessel station", K::Choice, -1, 0, 0, N_("Default|1 min|5 min|30 min|1 h|6 h|24 h|Never|Custom"), "-1,1,5,30,60,360,1440,0,-2"},
        {"staleAcars", kDecoding, N_("Remove after: ACARS"), N_("How long after it was last heard an entry stays in the list and on the map. Default is the rule of the mode; Never keeps everything."), "age expire stale drop forget remove aircraft vessel station", K::Choice, -1, 0, 0, N_("Default|1 min|5 min|30 min|1 h|6 h|24 h|Never|Custom"), "-1,1,5,30,60,360,1440,0,-2"},
        {"staleHfdl", kDecoding, N_("Remove after: HFDL"), N_("How long after it was last heard an entry stays in the list and on the map. Default is the rule of the mode; Never keeps everything."), "age expire stale drop forget remove aircraft vessel station", K::Choice, -1, 0, 0, N_("Default|1 min|5 min|30 min|1 h|6 h|24 h|Never|Custom"), "-1,1,5,30,60,360,1440,0,-2"},
        {"staleAdsb", kDecoding, N_("Remove after: ADS-B"), N_("How long after it was last heard an entry stays in the list and on the map. Default is the rule of the mode; Never keeps everything."), "age expire stale drop forget remove aircraft vessel station", K::Choice, -1, 0, 0, N_("Default|1 min|5 min|30 min|1 h|6 h|24 h|Never|Custom"), "-1,1,5,30,60,360,1440,0,-2"},
        {"staleAis", kDecoding, N_("Remove after: AIS"), N_("How long after it was last heard an entry stays in the list and on the map. Default is the rule of the mode; Never keeps everything."), "age expire stale drop forget remove aircraft vessel station", K::Choice, -1, 0, 0, N_("Default|1 min|5 min|30 min|1 h|6 h|24 h|Never|Custom"), "-1,1,5,30,60,360,1440,0,-2"},
        {"staleUat", kDecoding, N_("Remove after: UAT"), N_("How long after it was last heard an entry stays in the list and on the map. Default is the rule of the mode; Never keeps everything."), "age expire stale drop forget remove aircraft vessel station", K::Choice, -1, 0, 0, N_("Default|1 min|5 min|30 min|1 h|6 h|24 h|Never|Custom"), "-1,1,5,30,60,360,1440,0,-2"},
        {"staleInmsat", kDecoding, N_("Remove after: Inmarsat"), N_("How long after it was last heard an entry stays in the list and on the map. Default is the rule of the mode; Never keeps everything."), "age expire stale drop forget remove aircraft vessel station", K::Choice, -1, 0, 0, N_("Default|1 min|5 min|30 min|1 h|6 h|24 h|Never|Custom"), "-1,1,5,30,60,360,1440,0,-2"},
        {"staleCustomMin", kDecoding, N_("Custom remove-after time (minutes)"), N_("Used by every Remove after row set to Custom."), "age expire stale custom", K::Int, 120, 1, 100000},
        {"ttxPage", kDecoding, N_("Teletext start page"), N_("The page the teletext view opens on."), "ttx", K::Int, 100, 100, 899, nullptr, nullptr, "", true},
        {"tvLang", kDecoding, N_("Preferred TV language"), N_("Language code for audio and subtitle choice, e.g. eng."), "subtitle audio", K::Text, 0, 0, 0, nullptr, nullptr, "", true},
        {"tvBufMb", kDecoding, N_("TV pause buffer (MB)"), N_("How much of the TV service is kept so Pause can go on later."), "timeshift pause buffer live tv", K::Int, 256, 16, 4096, nullptr, nullptr, "", true},
        // ---- Location
        {"adsbLat", kLocation, N_("Station latitude"), N_("Degrees, north positive. Used by the maps, passes, ADS-B and distances."), "latitude position home", K::Float, 0, -90, 90, nullptr, nullptr, "", false, false, "!%.5f"},
        {"adsbLon", kLocation, N_("Station longitude"), N_("Degrees, east positive."), "longitude position home", K::Float, 0, -180, 180, nullptr, nullptr, "", false, false, "!%.5f"},
        {"stationLocator", kLocation, N_("Station locator"), N_("The Maidenhead locator of the position above. Type a locator or coordinates here and the latitude and longitude follow. The FT8, WSPR, PSK Reporter and Winlink locators use it unless you choose another there."), "locator maidenhead grid qth home", K::Text, 0, 0, 0, nullptr, nullptr, ""},
        {"rxAltM", kLocation, N_("Station height (m)"), N_("Height of the antenna above sea level in metres. Used by the pass planner's look angles and Doppler."), "height altitude elevation antenna asl", K::Float, 0, -500, 9000, nullptr, nullptr, "", false, false, "%.0f"},
        {"stationName", kLocation, N_("Station name"), N_("A name for this place (e.g. Home, Field day). Shown in exports; every screen uses the same one."), "name place qth home label", K::Text, 0, 0, 0, nullptr, nullptr, ""},
        {"mapMyLoc", kLocation, N_("Show my location on maps"), N_("A marker at the station position on every map, and the distance and bearing from it to the pointer and to the selected object. Nothing is drawn until a position is set."), "map marker home distance bearing", K::Bool, 1},
        {"mapMyLocRings", kLocation, N_("Range rings around my location"), N_("Circles around the marker at the distances below."), "map range rings distance circles", K::Bool, 0},
        {"mapMyLocRingList", kLocation, N_("Range ring distances"), N_("Comma separated, in the distance unit of Settings > Units (nm or km), up to 8, e.g. 50,100,200."), "map range rings distance circles", K::Text, 0, 0, 0, nullptr, nullptr, "50,100,200", true},
        // ---- Keyboard and mouse
        {"keysEditor", kKeys, N_("Keys, mouse buttons and wheel"), N_("Every action with its keys: Set records a key, Clear removes it, Default puts it back. Conflicts are marked; import and export the whole set."), "shortcut shortcuts hotkey hotkeys keybinding keybindings keyboard mouse wheel bind rebind", K::Custom},
        {"sliderWheel", kKeys, N_("Mouse wheel changes sliders"), N_("On (default): the wheel over a slider changes its value. Off: the wheel scrolls the panel instead, and sliders change only by dragging, clicking or the keyboard."), "slider wheel scroll gain volume accident", K::Bool, 1},
        // ---- Notifications
        {"notifySystem", kNotify, N_("System notifications"), N_("Alerts (watch lists, automations, pass reminders) also go to the system's notification centre."), "notification alert desktop toast", K::Bool, 1},
        {"notifyBanner", kNotify, N_("Banner in OnAir SDR"), N_("Alerts show a banner at the top of the OnAir SDR window."), "notification banner", K::Bool, 1},
        {"notifyBannerSec", kNotify, N_("Banner time (seconds)"), N_("How long the banner stays."), "notification banner time", K::Int, 10, 2, 120, nullptr, nullptr, "", true},
        {"notifySound", kNotify, N_("Alert sounds"), N_("Alerts that play a sound play it. Off: silent."), "sound beep alert", K::Bool, 1},
        {"cueLock", kNotify, N_("Sound cue: locked"), N_("A short rising tone when a decoder locks. Off by default. Follows Mute and quiet hours."), "sound cue beep lock tone blind", K::Bool, 0},
        {"cueLost", kNotify, N_("Sound cue: lost lock"), N_("A short falling tone when a decoder that was locked loses lock. Off by default."), "sound cue beep lost lock tone blind", K::Bool, 0},
        {"cueFound", kNotify, N_("Sound cue: signal found"), N_("Two short high beeps when the scanner finds a signal. Off by default."), "sound cue beep found scanner tone blind", K::Bool, 0},
        {"cuePass", kNotify, N_("Sound cue: pass ended"), N_("Three falling tones when a tracked satellite pass ends. Off by default."), "sound cue beep satellite pass tone blind", K::Bool, 0},
        {"cueVol", kNotify, N_("Sound cue volume (%)"), N_("How loud the cue tones are, as a share of the program volume."), "sound cue volume tone", K::Int, 50, 5, 100, nullptr, nullptr, "", true},
        {"notifyQuiet", kNotify, N_("Quiet hours"), N_("No system notifications and no alert sounds between the two times below (the banner still shows)."), "quiet night do not disturb dnd", K::Bool, 0},
        {"notifyQuietFrom", kNotify, N_("Quiet from (minutes after midnight)"), N_("e.g. 1320 is 22:00. Local time."), "quiet night start", K::Int, 1320, 0, 1439, nullptr, nullptr, "", true},
        {"notifyQuietTo", kNotify, N_("Quiet until (minutes after midnight)"), N_("e.g. 420 is 07:00. Local time."), "quiet night end", K::Int, 420, 0, 1439, nullptr, nullptr, "", true},
        // ---- Network and updates
        {"updCheck", kNetwork, N_("Check for updates"), N_("Look for a new official version when the app starts."), "update version", K::Bool, 1},
        {"updBeta", kNetwork, N_("Include beta versions"), N_("Offer test versions too. Off: stable only."), "channel stable beta prerelease", K::Bool, 0},
        {"updAuto", kNetwork, N_("Download updates by itself"), N_("Download and install when a new version is found."), "automatic install", K::Bool, 0},
        {"updSrc", kNetwork, N_("Update source"), N_("Automatic uses GitHub; or GitHub only; or a mirror only."), "mirror github", K::Choice, 0, 0, 0, "Automatic|GitHub only|Mirror only", nullptr, "", true},
        {"updMirrorOn", kNetwork, N_("Use the mirror when GitHub cannot be reached"), N_("If GitHub cannot be reached, try the mirror address below for the update check."), "", K::Bool, 0, 0, 0, nullptr, nullptr, "", true},
        {"updMirror", kNetwork, N_("Mirror address"), N_("https://host/{url} or a base address. The mirror sees that you check for updates."), "", K::Text, 0, 0, 0, nullptr, nullptr, "", true},
        {"udpHost", kNetwork, N_("UDP output host"), N_("Where the transport stream output sends its packets."), "stream output rtp", K::Text, 0, 0, 0, nullptr, nullptr, "255.255.255.255", true},
        {"udpPort", kNetwork, N_("UDP output port"), N_("The UDP port that the transport stream is sent to."), "", K::Int, 0, 0, 65535, nullptr, nullptr, "", true},
        {"udpRtp", kNetwork, N_("UDP output as RTP"), N_("Wrap the transport stream in RTP packets. Off: plain UDP."), "", K::Bool, 0, 0, 0, nullptr, nullptr, "", true},
        {"mapTileUrl", kNetwork, N_("Map tile server"), N_("Address of the map tiles with {z} {x} {y}. Empty: OpenStreetMap (https://tile.openstreetmap.org/{z}/{x}/{y}.png). Tiles of another server are cached apart. The server sees which map area you look at."), "map tiles osm openstreetmap server url cache", K::Text, 0, 0, 0, nullptr, nullptr, "", true, true},
        {"mapColours", kNetwork, N_("Map colours"), N_("The background (sea) colour, grid, outline, text and tile tint of every map, with presets and a reset. The default look is unchanged until you pick a colour."), "map background colour color sea grid tint dark light", K::Custom},
        {"mapCapMb", kNetwork, N_("Map tile cache size (MB)"), N_("When the tiles take more room, the ones used longest ago are deleted."), "map cache disk tiles", K::Int, 500, 20, 100000},
        {"badgesLink", kNetwork, N_("Map badges"), N_("Sign in with GitHub and earn badges for what you share to the live map (Server > Badges). Off until you sign in and turn on Earn badges; your profile and the leaderboard are on map.on-air.dev."), "badges github sign in profile leaderboard map share stats achievements", K::Link},
        {"mapKeepTiles", kNetwork, N_("Keep map tiles between runs"), N_("Off: the tiles of a session are deleted when OnAir SDR ends."), "map cache keep", K::Bool, 1, 0, 0, nullptr, nullptr, "", true, true},
        // ---- Privacy
        // ---- Streamer
        {"streamerMode", kStreamer, N_("Streamer mode"), N_("Keeps private details off the screen while you stream or share it. The switches below say which. Also File > Streamer mode; a notice stays in the status line while it is on."), "streaming stream obs screen share privacy hide", K::Bool, 0},
        {"streamerHideLocation", kStreamer, N_("Hide my location"), N_("The station position, locator, name and height are not shown; maps, markers, range rings, distance and bearing from home and the region guess treat the position as not set. The stored position is not changed."), "location position home qth latitude longitude locator maidenhead map", K::Bool, 1},
        {"streamerHideCallsign", kStreamer, N_("Hide callsigns and serial numbers"), N_("The callsigns you entered for the ham uploads and services (PSKReporter, WSPRnet, SondeHub, Winlink, EchoLink, APRS, packet) and the rotator serial read as empty while Streamer mode is on, so nothing that needs them uploads or sends. Off by default. Typing in those fields while it is on does nothing; your saved values return when you turn it off."), "callsign call sign serial number operator identity", K::Bool, 0},
        {"streamerHideNetwork", kStreamer, N_("Hide network addresses"), N_("The UDP output host, the update mirror and the map tile server are not shown in Settings."), "ip address host server url network", K::Bool, 1},
        {"streamerHidePaths", kStreamer, N_("Hide file paths"), N_("The data folder path is not shown in Settings."), "path folder directory username home", K::Bool, 1},
        {"privacyInfo", kPrivacy, N_("What leaves this computer"), N_("The update check (when on) sends one HTTPS request to api.github.com, or to your mirror, with the header User-Agent: OnAir/<version>. GitHub therefore sees your IP address and the app version, nothing else. The plug-in Store (View > Plugins > Store) contacts its registry only when you press Refresh, open a plug-in's page or install one: HTTPS requests to the registry address with the header User-Agent: OnAir-Store/<version>; that server sees your IP address and the app version, nothing else. Sending your station to the map server and the Discord status are opt-in and off until you turn them on. The HFDL live ground-station list (below) is off until you turn it on."), "telemetry network data sent", K::Custom},
        {"castInfo", kPrivacy, N_("Casting to a TV or speaker"), N_("OnAir SDR looks for TVs, speakers and Chromecasts on your network only when you press Find devices in the Cast list: one search packet (SSDP or mDNS) goes to your local network, never to the Internet. Casting sends the playing service from this computer to that device on your own network, using an address with a secret key; nothing is uploaded."), "cast chromecast dlna tv speaker network privacy", K::Custom},
        {"adsbMap", kPrivacy, N_("Fetch online map tiles"), N_("The map screens load OpenStreetMap tiles (or your tile server's). Only tile numbers are sent; the server sees your IP address and the area. Off: offline maps only."), "map tiles online osm openstreetmap network sent", K::Bool, 1, 0, 0, nullptr, nullptr, "", false, true},
        {"hfdlLiveOn", kPrivacy, N_("HFDL: live ground-station list (hfdl.observer)"), N_("The HFDL Nearby view and the automatic band choice ask hfdl.observer which frequencies the ground stations use now: one HTTPS request to hfdl.observer/active.json at most every few minutes, only while the view is open or a band choice is automatic, with the header User-Agent: OnAir/<version>. The site sees your IP address and the app version; your position is never sent. Off: the squitters this receiver hears only. Never in Offline mode."), "hfdl ground station frequencies active online network airframes squitter", K::Bool, 0},
        {"hfdlLiveMin", kPrivacy, N_("HFDL live list: minutes between requests"), N_("How often the live ground-station list is asked for while it is used (2 minutes at the least)."), "hfdl refresh interval", K::Int, 5, 2, 60, nullptr, nullptr, "", true},
        // ---- Performance
        {"powerLowMode", kPerf, N_("Low power mode"), N_("Slower redraws and background work to save battery."), "battery energy laptop", K::Choice, 1, 0, 0, "Off|Automatic (on battery or hot)|Always"},
        {"powerHidden", kPerf, N_("Save power when hidden"), N_("Slower spectrum updates while the window is hidden or minimised."), "battery minimised", K::Choice, 1, 0, 0, "Off|On battery|Always"},
        {"reduceCpuHidden", kPerf, N_("Reduce CPU when hidden"), N_("No drawing while the window is minimised or hidden. Decoding goes on."), "minimised background", K::Bool, 1},
        {"gpuGlobal", kPerf, N_("Use GPU where available"), N_("Error correction (LDPC, Viterbi) runs on the graphics card for the modes that have a GPU stage. Off: the CPU does it all. The decoded result is the same."), "gpu graphics metal vulkan direct3d compute", K::Bool, 1},
        {"gpuModes", kPerf, N_("GPU per mode"), N_("Override the tick above for one mode. Modes without a GPU stage show a disabled tick and the reason."), "gpu graphics per mode override", K::Custom},
        {"compute", kPerf, N_("DVB error correction on"), N_("CPU, GPU or Automatic (default) for the DVB-T2 LDPC decoder."), "cpu gpu ldpc compute", K::Choice, 2, 0, 0, "CPU|GPU|Automatic", nullptr, "", true},
        {"perfOverlay", kPerf, N_("Performance overlay"), N_("Frame rate, CPU per thread and wake-ups in a corner."), "fps cpu debug", K::Bool, 0, 0, 0, nullptr, nullptr, "", true},
        // ---- Advanced
        // ---- Plug-ins and scripts
        {"pluginsLink", kPlugins, N_("Plug-ins"), N_("Add your own decoders as plug-ins (a native library plus a manifest). Plug-ins are listed in the mode list under PLUGINS. They run native code with this program's rights: install only ones you trust. The Store tab installs signed plug-ins from a registry when you ask (nothing is fetched by itself)."), "plugin sdk decoder extension safe mode", K::Link},
        {"automationLink", kPlugins, N_("Scripts and rules"), N_("Run a program or script when something is decoded, with the decoded fields in its arguments. Off until you tick Allow running programs in Automations."), "automation script hook run command webhook rules", K::Link},
        // ---- Profiles
        {"profiles", kProfiles, N_("Settings profiles"), N_("Save every setting of this window and the keys under a name, switch between them (e.g. Home, Portable, Night), and export or import a profile as a file."), "profile profiles preset save load switch export import backup", K::Custom},
        // ---- Advanced
        {"verboseLog", kAdvanced, N_("Verbose logging"), N_("USB transfer counts, data rates, stall restarts and frame times in the log. For bug reports."), "debug log verbose diagnostics", K::Bool, 0},
        {"ffmpegLibs", kAdvanced, N_("FFmpeg libraries"), N_("Bundled (default): the FFmpeg inside OnAir SDR. External folder: your own FFmpeg build (shared libavcodec, libavutil, e.g. an official build with software codecs) is used by the optional add-ons that load FFmpeg at run time (AC-4, AVS+). OnAir SDR ships and downloads no extra codecs; the TV, DAB and DRM decoders keep using the bundled FFmpeg."), "ffmpeg libavcodec external h264 h265 x264 hevc codec folder", K::Custom},
        {"optLibs", kAdvanced, N_("Optional libraries and codecs"), N_("Every library OnAir SDR loads at run time and does not ship (MP3, AAC, voice codecs, radio drivers), with found or missing, the folder to put it in and the official source."), "dll codec library lame faad fdk fobos rtlsdr missing found codecs folder", K::Custom},
        {"sdrconnectLog", kAdvanced, N_("Log SDRconnect websocket traffic"), N_("Write every message OnAir SDR sends to and receives from SDRconnect (nRSP-ST) with a time stamp to sdrconnect-ws.log in the data folder. For bug reports. IQ data is not logged."), "sdrplay nrsp websocket debug headless", K::Custom},
        {"rxThread", kAdvanced, N_("Receiver on its own thread"), N_("At high sample rates the receiver runs on a second CPU core, behind the front end, so a fast computer keeps up with more. Automatic: from 4 Msps on a computer with 4 or more cores, not in Low power mode. The results are the same; takes effect at the next Start."), "cores threads cpu multicore performance slow ring overflow", K::Choice, 0, 0, 0, "Automatic|On|Off"},
        {"threads", kAdvanced, N_("Decoding threads (-1 = automatic)"), N_("How many worker threads the decoders use, 0 to 64. -1 lets OnAir SDR choose from the number of CPU cores. A lower number leaves cores free for other programs; takes effect at the next start. The DECT2_THREADS environment variable still wins."), "cpu cores threads performance limit", K::Int, -1, -1, 64, nullptr, nullptr, "", true, true},
        {"midiOn", kRadio, N_("MIDI controller"), N_("A MIDI knob moves the radio gain: the HackRF LNA and VGA, or the overall gain of a radio that has one. Set the controller numbers below. Buttons with a light (antenna power) get the light switched on and off from the app."), "midi knob potentiometer hackrf lna vga gain", K::Bool, 0, 0, 0, nullptr, nullptr, "", true},
        {"midiPort", kRadio, N_("MIDI port"), N_("Part of the port's name. Empty uses the first MIDI input."), "midi device controller", K::Text, 0, 0, 0, nullptr, nullptr, "", true},
        {"midiChannel", kRadio, N_("MIDI channel (0 = any)"), N_("The one channel listened to, 1 to 16; 0 listens to all."), "midi channel", K::Int, 0, 0, 16, nullptr, nullptr, "", true},
        {"midiCcLna", kRadio, N_("MIDI knob: LNA (controller number, -1 = none)"), N_("The controller number that sets the HackRF LNA (0 to 40 dB in 8 dB steps)."), "midi cc lna", K::Int, -1, -1, 127, nullptr, nullptr, "", true},
        {"midiCcVga", kRadio, N_("MIDI knob: VGA (controller number, -1 = none)"), N_("The controller number that sets the HackRF VGA (0 to 62 dB in 2 dB steps)."), "midi cc vga", K::Int, -1, -1, 127, nullptr, nullptr, "", true},
        {"midiCcGain", kRadio, N_("MIDI knob: overall gain (controller number, -1 = none)"), N_("The controller number that sets the overall gain of a radio that has one (SoapySDR and native drivers)."), "midi cc gain", K::Int, -1, -1, 127, nullptr, nullptr, "", true},
        {"midiCcBias", kRadio, N_("MIDI button: antenna power (number, -1 = none)"), N_("The controller or note number that switches the bias-tee (antenna power) of a radio that has it. A controller number turns it on at 64 or more and off below; a note toggles it on each press. The button's light follows the setting."), "midi cc bias tee antenna power led", K::Int, -1, -1, 127, nullptr, nullptr, "", true},
        {"midiBiasNote", kRadio, N_("MIDI antenna power button is a note"), N_("On: the number above is a note (a pad or key) and its light is a note too. Off: it is a controller number."), "midi note pad led bias", K::Bool, 0, 0, 0, nullptr, nullptr, "", true},
        {"saveLog", kAdvanced, N_("Save the log"), N_("Write the log lines of this run to a text file in the data folder."), "verbose debug crash report", K::Custom},
        {"exportImport", kAdvanced, N_("Export or import settings"), N_("Write all these settings to a file, or read them back."), "backup config", K::Custom},
        {"resetAll", kAdvanced, N_("Reset every setting"), N_("Put every setting of this window back to its default."), "factory", K::Custom},
    };
    return t;
}

}   // namespace settings
