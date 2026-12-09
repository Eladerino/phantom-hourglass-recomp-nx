# Phantom Tracks — Launcher Rework & Platform Parity Handoff

## Current State
- **Repo / Branch:** `h:\phantom tracks\phantom-tracks` on `fix/ph-mic-widescreen` (PR `#133`, commit `0f9fa50`).
- **Pre-release:** Tag `suite-v0.1.0-pre1` pushed on `0f9fa50`, triggering `.github/workflows/build-suite.yml` (`PhantomTracks-windows.zip`, `PhantomTracks-x86_64.AppImage`, `PhantomTracks.apk`, `SHA256SUMS.txt`).
- **Next major milestone (`suite-v1.0.0`):** Full PC launcher rewrite + complete feature parity between PC (Windows/Linux) and Android (**0 drift** between the two app experiences).
- **Note for next session:** The user will provide the visual design, layout, and UX specification for the new launcher.

---

## Core Objectives

1. **Rewrite the PC Launcher**
   - Redesign and rewrite the PC `PhantomTracks` launcher UI/UX according to the user's upcoming design spec.
   - Keep `suite/scripts/build.py` and lean runtime separation (`PhantomTracks` + `PhantomHourglass` / `SpiritTracks`) clean.

2. **Native Android Dev Menu Parity**
   - Currently on Android, `LauncherLook.java` has the `"Dev menu (test state library and warp menu)"` toggle (`dev`) and `NtrGameActivity.java` passes `--dev` to `main()`, where `games/ph/frontend/src/main.cpp` populates `shared.dev_menu` and `test_states`.
   - However, Android uses the Java `GameMenu.java` instead of the C++ SDL `menu.cpp`, and `GameMenu.java` currently only exposes **Unpaced** under `Developer (testing only)`.
   - Add JNI bridges (`engine/frontend/src/android_bridge.cpp` + `NativeInput.java`) and native Android UI in `GameMenu.java` for:
     - **PH Warp menu** (`ph::warp`: course selector, map, entrance, Arm / Cancel).
     - **Test state library** (`kJump` / `list_test_states`).
     - **Debug overlay, debug speed, and debug actions** (`kDebugView`, `kDebugSpeed`, `kDebugActions`).
     - **Performance log (`perf_log`)** and any ST dev options so PC and Android match.

3. **Port Android Features to PC (Windows & Linux)**
   - **GitHub Updater:** Port the behavior of `engine/android/src/main/java/com/ntrrecomp/engine/UpdateCheck.java` to PC:
     - Check `dguillot-gh/phantom-tracks` GitHub Releases API for `suite-v*` tags.
     - Match `prerelease` handling (builds with `-` in version accept pre-releases; stable `1.0.0` builds only take non-prerelease releases).
     - Expose the `"Check GitHub for app updates"` toggle in PC settings and provide an in-app update download/prompt flow for Windows (`PhantomTracks-windows.zip`) and Linux (`PhantomTracks-x86_64.AppImage`).
   - **Migration & Bug Reporting:** Audit Android's `.zip` bundle export/import and `BugReport.java` vs PC's legacy import and bug report flow so both platforms offer equivalent capabilities.

4. **Port PC Features to Android (Zero-Drift Audit)**
   - **Keyboard Remapping & WASD Preset:** Ensure physical keyboard remapping, WASD preset, and `Blow` / `Lid` key bindings from PC (`Controls` tab + `menu.cpp`) work and are configurable on Android too.
   - **Display / Video / Audio / Controls Parity:** Audit every setting row in `games/ph/frontend/src/menu.cpp`, `games/st/frontend/src/menu.cpp`, `LauncherLook.java`, and `GameMenu.java`:
     - Renderer (`Software` / `OpenGL` / `Compute`), resolution scale, 3D fixes (`Seams`, `Warp`, `Both`), 60 fps interpolation, texture smoothing, layout (`Top`, `Bottom`, `Both`, `Side by side`, etc.), widescreen (`16:9`, `21:9`, `16:10`) including stacked `Layout::Both` dual-screen widescreen, FPS corner, and per-game / shared settings persistence.
   - **Game Files / ROM Management & Migration:** Ensure installing, uninstalling (keeping saves), and migrating standalone saves/ROMs feel consistent across PC and Android.

---

## Key Files
- **Suite & Build:**
  - `suite/CMakeLists.txt`
  - `suite/scripts/build.py`
  - `suite/scripts/suite.json`
  - `.github/workflows/build-suite.yml`
- **Android Suite & Engine:**
  - `suite/android/app/build.gradle`
  - `suite/android/app/src/main/java/com/phantomtracks/app/SuiteApplication.java`
  - `engine/android/src/main/java/com/ntrrecomp/engine/LauncherLook.java`
  - `engine/android/src/main/java/com/ntrrecomp/engine/NtrLauncherActivity.java`
  - `engine/android/src/main/java/com/ntrrecomp/engine/NtrGameActivity.java`
  - `engine/android/src/main/java/com/ntrrecomp/engine/GameMenu.java`
  - `engine/android/src/main/java/com/ntrrecomp/engine/NativeInput.java`
  - `engine/android/src/main/java/com/ntrrecomp/engine/UpdateCheck.java`
  - `engine/frontend/src/android_bridge.cpp`
- **Game Frontends (PH & ST):**
  - `games/ph/frontend/src/main.cpp`
  - `games/ph/frontend/src/menu.cpp`
  - `games/ph/frontend/src/ph_warp.hpp`
  - `games/ph/frontend/src/ph_warp.cpp`
  - `games/st/frontend/src/main.cpp`
  - `games/st/frontend/src/menu.cpp`

---

## Build & Test Commands
- **PC (from VS x64 Developer Command Prompt):**
  ```powershell
  py -3.15 suite/scripts/build.py pc --tests --with-runtimes
  ctest --test-dir suite/build/pc --output-on-failure
  ```
- **Android:**
  ```powershell
  py -3.15 suite/scripts/build.py android --task assembleDebug --test-suffix
  ```
