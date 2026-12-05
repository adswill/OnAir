# Accessibility

OnAir SDR can be used without a mouse and with a screen reader or large, high-contrast text. All options are in **Settings > Accessibility**.

## Screen readers

| System | Screen reader | What works |
|---|---|---|
| Windows | NVDA, Narrator, JAWS | OnAir SDR turns on "Speak the interface" when it finds a running screen reader (you can switch it off). The screen reader tree (new in 5.1) lets the reader see every control; where it does not, the built-in speech reads the control you reach. |
| macOS | VoiceOver | Same: "Speak the interface" switches on with VoiceOver; the screen reader tree is new in 5.1. |
| Linux | Orca | Speech goes through speech-dispatcher (install it if you hear nothing); the screen reader tree is new in 5.1. |

The screen reader tree is new in 5.1, so some controls may still be unnamed. Please report them (see below).

## Keyboard

| Keys | What it does |
|---|---|
| Tab / Shift+Tab | Next / previous control |
| Arrow keys | Move between controls, change a slider or a list |
| Space / Enter | Press a button or switch a checkbox |
| Esc | Close a pop-up or a window |
| Ctrl+, | Open Settings |
| Ctrl+Plus / Ctrl+Minus | Bigger / smaller text |
| Ctrl+Alt+F | Say the frequency |
| Ctrl+Alt+M | Say the mode |
| Ctrl+Alt+R | Say the last decoded message |

On macOS the Ctrl+Alt keys are Ctrl+Option. The same list is in Settings > Accessibility > Keyboard shortcuts.

## Settings

- **Speak the interface**: reads the control you reach, the mode, the frequency and new decoded messages with the system voice.
- **Keyboard control**: Automatic (on while Speak the interface is on), Always on, or Off.
- **Focus ring**: Standard, or Thick and bright (4 pixels, easy to see).
- **Say each control as I reach it** and **Say new decoded messages**: switch each kind of speech on or off.
- **Speech speed** (0.5 to 2) and **Speech volume**.
- **Light or high contrast**: the High contrast theme is black, white and yellow with thick outlines; its text is at least 7:1 against the panes.
- **Text size**: scales all text and controls (80% to 200%).
- **Reduce motion**: pulsing indicators stay steady.

## Report a problem

Open an issue at https://github.com/adswill/OnAir/issues (see #667) and say your system, your screen reader and its version, and which control was silent or wrong.
