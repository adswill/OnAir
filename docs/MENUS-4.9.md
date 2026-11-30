# Menus in 4.9

The 52-entry Tools menu is split into Receive, Decode, Analyse and Advanced; the feeds moved into Server. The table is `app/ui/menu_groups.h`
(each item has a menu and an optional submenu), the drawing is `toolMenu()` in `app/ui/ui2_shell.cpp`, and `tests/app/test_menu_groups.cpp`
checks that every old item is present exactly once, the counts per menu, and that no menu has more than 16 entries.

| Menu (Alt) | Entries | Submenus |
|---|---|---|
| Receive (T) | 10 | Memory, Scan and hunt, Satellites |
| Decode (D) | 15 | Find and watch, Record and replay |
| Analyse (A) | 14 | Station checks, Plan |
| Server (R) | 5 new | Feeds and network |
| Advanced (N) | 8 | Transmit and generate |

- Images is only in Decode (removed from View). Help has one Guided tours submenu and one Credits and licences entry.
- Memory is a submenu of Receive. Alt+E still works: in this menu bar it opens Receive; the Simple layout keeps its own Memory menu and Alt+E.
- The tools search box is gone (the menus are short; Ctrl+K searches everything).
- The Simple layout is unchanged: it reaches items by `Tool` id. The command palette calls functions directly and does not read the menus.
