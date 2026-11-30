# UI rules for every feature
1. No always-visible paragraph over 8 words; help goes to (?) or Help.
2. At most one warning line per panel; no permanent banners; no popup that opens by itself.
3. No second helper: anything that diagnoses or tunes the signal is a finding or fix in Signal check.
4. One gain control, one level meter per screen.
5. Manual controls live under Advanced; the default screen is the one-button path.
6. A moved or removed feature leaves a "Moved to X" entry for one release; never silent.
7. Plain words, no jargon, no exclamation marks, no emojis.
8. Max 7 fields in a header line, 3 buttons on the action row.
9. New menu items go under a group or "More tools", never top level, unless used weekly by most listeners.
10. A UI lint test counts unconditional TextWrapped and warning calls per panel (budget: 2 / 1).

Where a rule can be checked, the gate checks it: `tools/lint/ui_text_wrapped.py` counts TextWrapped calls per file against a baseline that only goes down (`tools/lint/ui_text_wrapped_baseline.txt`). Use `helpHint(short label, long text)` from `app/ui/ui_common.h` for help: a short label with a (?) tooltip. New strings go through `tr()`.
