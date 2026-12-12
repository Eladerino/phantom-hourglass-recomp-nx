# Working on Phantom Tracks

Rules for anyone changing this repo, people and AI assistants alike.

## Every feature on every device

A feature ships on **both PC and Android (the phones) in the same change**, never on one device only.

- A PC control (a menu row, a key, a launcher setting) needs its phone side: the phone's menu
  (`engine/android/.../GameMenu.java`, its rows in `MenuRows.java`) or touch overlay (`DsPad.java`), wired through the pad bridge
  (`engine/frontend/src/pad_input.hpp`, `android_bridge.cpp`).
- A phone control needs its PC side: a row in the in-game menu (both games share it: `engine/frontend/src/menu_model.cpp`),
  a key, or a launcher setting (`engine/launcher/pc_suite_main.cpp`).
- A menu row is listed in `engine/tests/menu_manifest.txt` (`test_menu --write` regenerates it); the phone's
  `MenuRows.java` has the same keys, or says why not (`MenuRowsTest` checks both).
- If one side can't be done, say so in the PR and why.
- When working in an area, check older features there for one-device gaps too. (The Spirit Flute's song drawer
  and Auto Duet were phone-only until #160.)

## Both games alike

A change to one game's shared behaviour (menus, controls, labels, dev tools) is made in both Phantom Hourglass and
Spirit Tracks, with the same labels and controls, unless it is about something only one game has (the train, the
flute, the ship).

## Pull requests

- Branch from `main` and target `main`. Don't stack a PR on another PR's branch, and don't use a long-lived dev branch.
- Branch names start with `feature/`, `fix/`, `update/` or `docs/`.
- New source files go in the game's CMake lists and in `suite/CMakeLists.txt`.
