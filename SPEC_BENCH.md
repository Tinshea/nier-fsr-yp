# In-game benchmark for nier-fsr-yp: specification

This document specifies a **built-in style benchmark** for NieR:Automata, integrated into the `nier_fsr.dll` plugin
of this repository. It is written so that a coding agent (for example a fast model such as Sonnet) can implement it
phase by phase.

Tags used throughout:

- **[VERIFIED]**: observed on the user's machine during the nier-fsr-yp project (P0 to P6).
- **[ASSUMPTION]**: must be checked before anything depends on it.
- **[USER DECISION]**: ask the user and wait for the answer before going on.

---

## 0. Working rules (read before doing anything)

These rules apply for the whole project. They override the agent's default habits.

1. **Language.**
   - Talk to the user in **simple French**, with correct accents.
   - This spec, new notes (`notes/bench/`), the README, all in-game text and report text: **English**.
   - Code comments: follow the file you are in. Existing files are commented in French; new `src/bench/` files are
     commented in English.
2. **Commits.**
   - Author: Malek Bouzarkouna (local git configuration).
   - **No `Co-Authored-By` line** in commit messages, even if the environment suggests one. This is a standing user
     rule.
   - One commit per coherent step, then `git push origin master`.
3. **The user's game.**
   - Always **ask for permission** (question tool) before each time you take control of the game. Say how many
     launches, how many minutes, what will happen, and remind the user not to touch the keyboard or mouse.
   - Never close the user's game. If it is running, ask them to close it (Alt+F4).
   - When a takeover ends, tell them « tu peux reprendre ».
   - Never save in game. Never write to a save slot except as allowed in § 6.
   - Never change the user's settings (`lodmod.toml`, `nier_fsr.json`, `SystemData.dat`, `Graphic.ini`) outside a
     benchmark run. A run copies them first and puts them back **byte for byte** afterwards, checked by SHA-256.
4. **Honesty.**
   - Never present a feature as working without having seen it work in game.
   - Always say what is not verified.
   - A number without its margin of error is labelled as such.
5. **Stop and ask** (in French, with the options and a recommendation) if:
   - a phase is blocked after two approaches;
   - a measurement differs by more than 5 % between two identical runs;
   - the game crashes or freezes for a reason you do not understand (read the thread stacks first, as in P2 to P5);
   - a step needs to write into the game's memory in a way this spec does not describe.
6. **No personal data in the repository.** No path containing the Windows user name in committed files, and no game
   save files.
7. **No copied content from other games.** "Like the benchmarks of Cyberpunk 2077 or God of War" means the same
   *principle*: a scripted, repeatable sequence that ends with a results screen. No name, logo, visual or text from
   those games. The overlay may use a palette in the spirit of NieR's menus, but **no asset (font, texture, icon) is
   taken from the game**. Use a font with an open licence (for example Noto Sans, SIL OFL) and ship its licence.

---

## 1. Goal

A benchmark that a player starts **from inside the game** and that shows its results **inside the game**, like the
benchmark modes of recent PC games:

1. In the NAMS menu, **Benchmark > Run** starts it.
2. The plugin loads prepared scenes one after the other and plays a scripted sequence in each, with no player input.
3. A **results screen** drawn over the game shows the numbers, the frame time graph and a comparison with earlier
   runs. It can be browsed with keyboard or gamepad and closed to go back to the game.
4. Results are also saved as JSON files, so an external **lab tool** can compare many configurations, including those
   that need a game restart.

Uses, in order of priority:

1. **Compare settings** of this plugin (FSR 4 / 3.1, modes, frame generation, reactive mask, object velocity) and of
   NAMS (render scale and others) with reliable numbers: averages, 1 % and 0.1 % lows, stutters, GPU time, FSR cost,
   estimated latency, video memory.
2. **Detect regressions**: is a new build slower, more stuttery, or does it change the image?
3. **Measure image quality**: sharpness, flicker and ghosting, on images taken at exactly the same place.
4. Answer the questions left open by P2 to P6 (§ 13).

Non-goals: benchmarking other games; distributing save files; touching the player's progress.

### 1.1 Two modes

| | In-game benchmark (player) | Lab mode (developer) |
|---|---|---|
| Started from | NAMS menu row, or a hotkey | `tools/bench/nierbench.py` on the command line |
| Settings tested | **the current ones** (as in real games) | a matrix of configurations, with game restarts in between |
| Live switches | FSR version (4 / 3.1), reactive mask, object velocity (A/B within one run) | everything, including mode, frame generation and render scale |
| Output | results screen in game, plus JSON | the same JSON, aggregated; statistics across runs; optional image quality analysis |
| External tools | none required; PresentMon used if available | PresentMon, Python analysis |

Why the in-game mode only tests the current settings: changing the FSR mode, frame generation or `render_scale`
needs a game restart **[VERIFIED]**, and a benchmark running inside the game cannot restart the game. Changing the
FSR version takes effect immediately **[VERIFIED, P6]**, so it can be compared within one run.

---

## 2. What already exists in this repository

Read these files before writing code. New code reuses them directly; it does not copy them.

| Topic | File | What to keep in mind |
|---|---|---|
| Machine, game and YP paths | `SPEC.md` § 2-3 | see § 3 below |
| NAMS plugin ABI | `notes/abi_plugin.md`, `src/entry/` | plugin table, `+0x28` must be 6, the name is mandatory |
| NAMS in-game menu | `notes/menu.md`, `src/menu/menu.cpp` | our rows are added in memory; our "write" function replaces NAMS's; On/Off lists: **0 = On, 1 = Off** |
| D3D12 hooks | `src/hooks/` | vtable patches that keep the old pointer |
| Swap chain wrapper, frame generation | `src/present/proxy.cpp`, `src/fsr/framegen.cpp` | with frame generation, the game presents through our wrapper over the FidelityFX swap chain |
| UI-free image (P5) | `src/fsr/hudless.cpp`, `notes/p5_bilan.md` | where the game's UI starts in a frame |
| Camera from constants | `src/camera/camera.cpp`, `notes/rendu.md` | position, axes, FOV, near/far, continuity, per frame |
| Frame time segments | `src/diag/bench.cpp`, `tools/trial/bench_report.py` | average, 1 %, 0.1 %, worst, stutters |
| GPU timestamps | `src/fsr/upscaler.cpp`, `src/capture/passtime.cpp` | read back several frames later |
| Logging, freeze watchdog | `src/diag/log.*` (`diag::watch`) | thread stacks when the game freezes |
| Game window control (lab) | `tools/gamectl.py` | **refuses to act unless NAMS is the foreground window** |
| Launch and save loading (lab) | `tools/trial/trial.ps1` | desktop shortcut, menu navigation, confirmation screen checked by pixels, safety copies |
| Closed-loop walking | `tools/trial/goto_spot.py` | position read from the log, about ±6 m |
| Careful memory writes | `src/fsr/blur_force.cpp` | find by content, re-check before each write |
| Earlier measurements | `notes/p6_mesures.md`, `notes/benchmark.md` | run-to-run noise under 1 FPS on the average |

Lessons from P0 to P6 that must not be forgotten:

- **Post-load 60 FPS cap.** Right after a load, the game is capped at 60 FPS for about 2 minutes **[VERIFIED]**.
  NAMS's `fps_cap_in_events = true` ("drop back to the vanilla cap while a cutscene, event, soft event, movie or
  caption is running; event scripts assume 60 fps and can soft-lock otherwise") is the likely cause
  **[ASSUMPTION]**. Every measurement must wait for the cap to end, by detecting it (§ 8.3). **Real-time cutscenes
  are also capped at 60 FPS**: they are useful for image quality (repeatable camera), not for performance, unless
  the cap is lifted (§ 9.6).
- **Fixed waits break.** "45 s of loading" fails as soon as the machine is slower. Detect states instead (§ 8.3).
- **Focus changes stop the run.** A window that comes to the front (Discord, a notification) must stop the scenario,
  not receive keys.
- **Steam after a reboot.** A PC that just rebooted may not have Steam running yet: check `steam.exe` first.
- **Stop words.** A word in a log ("introuvable") once triggered a false stop. Stop conditions are **explicit codes**
  emitted by our own code, never words searched in third-party logs.
- **Second display.** The game has already opened on the secondary display: place and check the window.
- **PowerShell 5.1.** Read and write files in UTF-8 explicitly. Do not use bash here-docs for code containing `\`.
- **Exiting the game.** On exit, NieR does not release its swap chain **[VERIFIED, P6]**: no clean-up runs at
  process exit. Do not rely on it to flush results; write them as soon as they exist.

---

## 3. Environment **[VERIFIED]**

| Item | Value |
|---|---|
| OS | Windows 11 Pro (build 26300); the agent's terminal has no administrator rights |
| GPU | AMD Radeon RX 7700 XT (RDNA 3, 12 GB) |
| Main display | MSI MAG 274Q X24, 2560x1440, 240 Hz; secondary display XB253Q |
| Game | Steam, `C:\Program Files (x86)\Steam\steamapps\common\NieRAutomata` (Steam app id 524220) |
| NAMS config | `<game>\nams\lodmod.toml`; plugin settings: `<game>\nams\_internal\nier_fsr.json` |
| YP launcher 4.0.1 | `D:\Download\YoRHa Protocol Launcher (Windows) 772 4.0.1 2026-11-23T12-07Z uhO0pkPVW\YoRHa Protocol Launcher\` |
| NAMS plugins | `<launcher>\assets\bins\plugins\`; NAMS log: `<launcher>\assets\bins\logs\nams.log` |
| Launch | desktop shortcut "NieR Automata (YoRHa Protocol)" |
| Saves | `%USERPROFILE%\OneDrive\Documents\My Games\NieR_Automata\` (`SlotData_0.dat`, `SlotData_1.dat`, `SlotData_2.dat`, `GameData.dat`, `SystemData.dat`, `Graphic.ini`) |
| Tools | MSVC 14.51 (Build Tools 2026), CMake, Python 3.12 (**no Pillow installed**; System.Drawing in PowerShell works), `gh` (GitHub account `Tinshea`) |

Machine paths are **never** hard-coded in committed code. The lab tool reads them from `tools/bench/local.toml`
(ignored by git; template `tools/bench/local.example.toml`), with automatic detection where possible (Steam
registry, `%USERPROFILE%`, search for `NAMS.exe`). The plugin finds them at run time (`SHGetKnownFolderPath`, its own
DLL folder).

The saves folder is in **OneDrive**, and Steam Cloud probably syncs NieR's saves **[ASSUMPTION, check in B0]**. Any
write there can be uploaded. Hence the rule in § 6.

---

## 4. Architecture

```
nier_fsr.dll (one plugin, shared hooks)
 ├─ existing modules: FSR, frame generation, P2-P5, menu
 └─ src/bench/
     ├─ controller     state machine of a run: scenes, steps, segments
     ├─ game_state     title / loading / gameplay / capped / cutscene / video / paused (§ 8.3)
     ├─ driver         drives the game: menu navigation, walking, camera moves (§ 8.2, § 9.5)
     ├─ metrics        frame times, GPU time, video memory, CPU per thread, FSR data (direct)
     ├─ overlay        results screen and progress HUD (Dear ImGui, D3D12), frame generation aware (§ 10)
     ├─ input_guard    blocks game input while the overlay has focus; stops a run on player input
     ├─ results        JSON files, history, comparisons
     └─ capture        frame captures for image quality (§ 11.2)

tools/bench/ (lab mode, Python)
 ├─ nierbench.py       launches the game per configuration, triggers runs, collects JSON
 ├─ presentmon.py      displayed frames via ETW, merged with the plugin's segments
 ├─ stats.py, iq.py    statistics across runs, image quality metrics
 └─ report.py          optional HTML report for development (the player never needs it)
```

Why one plugin: a second DLL would patch the same D3D12 and DXGI functions, the NAMS menu memory is already modified
by `nier_fsr`, the overlay must cooperate with frame generation, and the FSR metrics are available directly. The
benchmark is still useful without FSR: the **FSR: Off** setting measures the game without upscaling.

---

## 5. Files

```
src/bench/            controller.cpp/.h, game_state.*, driver.*, metrics.*, overlay.*, input_guard.*,
                      results.*, capture.*, scenes.* (scene file parser), fonts/ (embedded open font + licence)
third_party/imgui/    Dear ImGui (MIT), pinned version, with its licence
bench/scenes/         one TOML file per scene (§ 7.3), installed next to the plugin
bench/paths/          camera paths (§ 9.5)
tests/bench_*_test.cpp  unit tests (statistics, scene parser, state detection on recorded data, JSON schema)
tools/bench/          lab mode (Python), with tests in tools/bench/tests/
notes/bench/          one report per phase (b0.md, b1.md, ...), in English
```

At run time, next to `nier_fsr.dll`:

```
plugins/nier_fsr_bench/
  scenes/ paths/        copied by install.ps1
  saves/                the scene saves, made by the user (never committed)
  results/<date>_<preset>.json
  captures/<date>/...   image quality captures (lab mode)
  history.json          index of past runs shown in the results screen
```

`install.ps1` and `uninstall.ps1` handle the new folder; uninstall keeps `saves/` and `results/` unless asked.

---

## 6. Safety of the user's data

This is the most important part: the benchmark touches a real player's saves and settings.

### 6.1 Dedicated save slot **[USER DECISION]**

Scenes are loaded from a save slot. Ask the user in B0:

- **A (recommended): a dedicated slot.** The user reserves one slot (for example the third one, `SlotData_2.dat`)
  for the benchmark. Before each scene, the benchmark copies the scene save into that slot. Other slots are never
  written. Steam Cloud and OneDrive only see that one file change, which is harmless.
- **B: temporary swap.** The benchmark puts the scene save into a slot and restores the original file afterwards.
  Risk: if the game or Steam syncs during the run, the scene save may reach the cloud. Not recommended.

Ask for explicit agreement before the very first write, naming the file that will be written.

`GameData.dat` and `SystemData.dat` are **never** replaced. `SystemData.dat` is left alone: the Blur option is already
forced in memory by the plugin (`blur_force`), so nothing needs to be written to it.

**[ASSUMPTION, check in B0]** The game may cache slot files after the title screen has read them. The plugin writes
the scene save only while the title screen is not displaying the slot list, and the B2 test checks that the loaded
position is the scene's (§ 7.3 `expected_spawn`).

### 6.2 Unsaved progress

Starting the in-game benchmark loads another save, so the player loses anything not saved:

- The menu row is enabled **only on the title screen** by default. In game, it shows a confirmation screen in the
  overlay: "Unsaved progress will be lost. Start the benchmark?" (default answer: No).
- When the run ends, the game returns to the title screen and the results screen opens.

### 6.3 Run safety cycle

**In-game mode** (inside the plugin):

1. At start, the plugin writes `nier_fsr_bench/PENDING_RESTORE.json`. It lists the copy of the dedicated slot and
   of `nier_fsr.json`, with their SHA-256.
2. Only the dedicated slot and the live switches change during the run. Live switches are in memory, plus the
   existing `*_pause.flag` files.
3. At the end, and also at the next game start if the game crashed, the plugin restores, checks the hashes and
   deletes the marker. A mismatch is shown on the results screen in red and written to the log.

**Lab mode** (`tools/bench/safety.py`):

1. **Preflight:**
   - the game is closed (`NAMS.exe` and `game.bin` not running) and Steam is running;
   - more than 2 GB of free disk space;
   - no leftover `nier_fsr_*.flag` file;
   - PresentMon is present;
   - the installed plugin is the build (same hash).
2. **Copies:** a time-stamped backup outside the repository of the whole saves folder, `lodmod.toml`,
   `nier_fsr.json` (or the fact that it does not exist) and `nams.toml`. SHA-256 hashes go in `manifest.json`.
3. Write the configuration being tested, launch, run, measure, inside a `try`.
4. **Always** restore and compare hashes, in `finally`, and again at the next start if the process was killed
   (same `PENDING_RESTORE.json` principle).
5. Write `safety.json` per run. Any unexpected difference stops the series with `E_SAFETY_MISMATCH`.

### 6.4 Player input

- During a run, the plugin watches for real player input on keyboard, mouse and gamepad. Its own injected input
  carries a marker (`dwExtraInfo`), so it is not mistaken for the player's.
- On real input, the run stops cleanly (`E_USER_INPUT`) and the results screen shows which scene was interrupted.
  This is how the player aborts a run, as in real games; **Esc** shows "Abort benchmark? Yes / No".
- In lab mode, `gamectl.py` keeps its foreground check.

---

## 7. Scenes

### 7.1 Principle

A game's built-in benchmark replays a sequence built by its developers, with a scripted camera. We cannot add
content to the game, so a **scene** is a save at a chosen place, a script of actions, and a method to make the
viewpoint repeatable. Three methods, from most to least repeatable:

| Method | Repeatability | Depends on |
|---|---|---|
| **Imposed camera**: the plugin drives the camera along a path (keyframes interpolated over time) | identical image from run to run, except random effects | phase B4 succeeding |
| **Real-time cutscene**: a save just before a cutscene rendered by the engine; trigger it, record, quit without saving | identical camera and scene; **capped at 60 FPS** (§ 2) | such a save; detection of pre-rendered videos |
| **Driven walk**: 2B is moved in closed loop through waypoints (like `goto_spot.py`) | ±1 to 6 m, variable timing | nothing more |

Each scene declares its method. A scenario can mix them: walk to get there, imposed camera to record.

### 7.2 Proposed scenes

Saves are made **by the user** in their own playthrough (§ 7.4). Starting list, to confirm with them depending on
how far they are in the game **[USER DECISION]**:

| Id | Place | What it stresses | Notes |
|---|---|---|---|
| `park_fireworks` | Amusement Park, fireworks viewpoint | transparents, particles, lights | reactive mask, ghosting. **A quick save already exists** [VERIFIED], with a known path (`goto_spot.py`) |
| `resistance_camp` | Resistance Camp | interior, NPCs, small lights | reference scene of P0 to P2 |
| `city_ruins_overlook` | City Ruins, high point | foliage, draw distance, LOD, shadows | geometry cost, grass flicker |
| `desert` | Desert | large surfaces, heat haze, strong light | exposure, noise, distant shadows |
| `forest` | Forest Kingdom | dense alpha-tested foliage | thin details, transparency |
| `flooded_city` | Flooded City | water, reflections | screen-space reflections, stability |
| `combat_arena` | a repeatable fight (respawning enemies, or an arena) | attack effects, many moving objects | object velocity, ghosting, CPU load; **statistical** (not deterministic) |
| `cutscene_realtime` | just before a short real-time cutscene | game camera, characters | perfectly repeatable; image quality only unless the cap is lifted |

### 7.3 Scene file (`bench/scenes/<id>.toml`)

```toml
id = "park_fireworks"
title = "Amusement Park - fireworks"      # shown in game
save = "park_fireworks.dat"               # in nier_fsr_bench/saves/, SHA-256 checked against saves.lock
expected_spawn = { position = [646.7, 14.3, 375.6], tolerance_m = 8.0 }   # otherwise E_WRONG_SPAWN
wait_after_load = "until_uncapped"        # wait for the end of the 60 FPS cap (§ 8.3)
deterministic = true

[[steps]]                                  # run in order
kind = "walk_to"                           # driven walk, closed loop on the camera position
target = [646.7, 14.3, 375.6]
final_forward = [0.87, 0.18, -0.46]
timeout_s = 120

[[steps]]
kind = "segment"                           # a measured part
name = "fireworks_static"
duration_s = 30
camera = "hold"                            # hold | path:<file> | game
iq_capture = { every_s = 5, count = 6 }    # captures for image quality, lab mode only (§ 11.2)

[[steps]]
kind = "segment"
name = "camera_pan"
duration_s = 12
camera = "path:park_pan.toml"              # imposed path (B4)
input_fallback = "mouse 3000 0 12000"      # used if imposed paths are unavailable
```

Step kinds:

- `walk_to`, `segment`, `wait`, `screenshot`;
- `input`: a sequence of driver actions, same verbs as `gamectl.py`;
- `trigger_cutscene`: a key, then wait for the cutscene state;
- `toggle`: a live switch for A/B within one run, among FSR version, reactive mask pause and object velocity pause.

### 7.4 Making a scene (procedure for the user, to put in the README)

1. Go to the place in your playthrough, with no enemy nearby (except `combat_arena`), camera facing the intended view.
2. Save in the dedicated slot (§ 6.1).
3. In the NAMS menu, choose **Benchmark > Capture scene**, then pick the scene id from the list. The plugin copies the
   slot into `nier_fsr_bench/saves/<id>.dat`, records the camera position and direction, and writes them into the
   scene file. The game keeps running.

---

## 8. Running a scene inside the game

### 8.1 Menu rows

Add a **Benchmark** page to the NAMS menu, next to the existing rows. See `notes/menu.md`: rows are registered after
NAMS builds its menu, and our "write" function replaces NAMS's.

| Row | Type | Behaviour |
|---|---|---|
| Benchmark: Run | action (an On/Off row whose write starts the run, then reads back Off) | starts the `standard` preset with the current settings |
| Benchmark: Preset | list: Quick, Standard, Full, Image quality | which scenes and segments |
| Benchmark: A/B | list: Off, FSR 4 vs 3.1, Reactive mask, Object velocity | live comparison within the run |
| Benchmark: Results | action | opens the results screen (last run and history) |
| Benchmark: Capture scene | action | § 7.4 |

Fallback if a menu page cannot be added: a hotkey (default **Ctrl+F10**, configurable in `nier_fsr.json`) opens the
benchmark overlay, which has the same choices. Never use F6 (used by other tools).

Mirror these keys in `settings/nier_fsr.config.json` for the YP launcher, and add their tests to `tests/menu_test.cpp`.

### 8.2 Driving the game from inside

- **Menu navigation** (title → Load Game → dedicated slot → confirm) uses **input injected by the plugin into its own
  window** (`SendInput` or messages to the game window, marked with `dwExtraInfo`). Each step is checked against the
  game state (§ 8.3) before the next key, never on time alone.
- **Walking**: port `goto_spot.py` to C++: closed loop on the camera position and direction from `camera.cpp`, and
  short presses of W plus mouse rotation.
- **[ASSUMPTION, research in B4]** Calling the game's own load function directly would remove menu navigation. Only
  with the user's agreement (§ 0.5).
- **Returning to the title screen** between scenes: pause menu → quit to title, checked by state.

### 8.3 Game states

The controller waits for states, not durations:

| State | Detection (to establish in B2, simplest first) |
|---|---|
| `boot` | plugin loaded, no swap chain yet |
| `title` / `menu` | no 3D depth pre-pass in the frame (method of P1/P2: pipelines seen), UI only |
| `loading` | few passes, mostly black image, no camera |
| `gameplay` | continuous camera, depth pre-pass present |
| `gameplay_capped` | `gameplay` with frame times stuck at 16.67 ms for more than 3 s (60 FPS cap) |
| `cutscene` | **[ASSUMPTION]** camera cut into shots, or a flag in memory |
| `video` | pre-rendered video: very few draws, one full-screen texture |
| `paused` | pause menu: full-page UI over the scene |

Record a few minutes of these states in B2 and keep them as test data (`tests/data/bench_states/`).

---

## 9. Measurements inside the plugin

### 9.1 Per frame and per second

| Measurement | Method |
|---|---|
| Frame time (rendered) | QPC at each game `Present` (existing code, `diag::bench`) |
| Displayed frames with frame generation | count FidelityFX presents (real + generated) through the FidelityFX present callback; cross-check with PresentMon in lab mode |
| GPU time per frame | timestamp queries on the graphics queue: first command list after `Present`, then just before the next one; read back 3 frames later (method of `upscaler.cpp`) |
| GPU time per pass (option) | `passtime.cpp`; expensive, only in a dedicated segment |
| FSR cost, version, mode, generated frames, object velocity sent | read directly from the FSR modules (no log parsing) |
| Video memory | `IDXGIAdapter3::QueryVideoMemoryInfo` (local and non-local), once per second; FidelityFX context sizes (already logged since P6) |
| Process memory | `GetProcessMemoryInfo` |
| CPU per game thread | `GetThreadTimes` on `game.bin` threads, once per second |
| Camera | `camera.cpp`: position, direction, FOV, continuity |
| Draws and dispatches per frame (option) | counters in the command list hooks |

Cost budget: **under 0.1 ms per frame** outside captures and per-pass timing. Measure it in B1: same scene with the
benchmark module idle vs absent (build flag), 3 runs each.

### 9.2 Statistics

Per segment:

- average rendered FPS, plus displayed FPS when frame generation is on;
- 1 % and 0.1 % lows (1000 / 99th and 99.9th percentile of frame time, as in `bench.cpp`);
- median, standard deviation, worst frame;
- **stutters**: frames over 2 × the rolling median and at least 12 ms (definition of `bench.cpp`), per minute;
- **pacing**: mean absolute difference between consecutive frames, and the share of frames over 1.5 × the average;
- GPU busy time (average and 99th percentile), and GPU-bound vs CPU-bound share (lab mode, from PresentMon);
- FSR cost, video memory (peak and average), CPU load per thread.

Rules:

- **Warm-up.** Ignore the first 10 seconds of each segment (warm-up, shader compilation). Flag the segment
  "shader compilation suspected" if any frame exceeds 100 ms.
- **Repeats.** In game, each preset runs each segment once by default; **Full** runs it twice.
- **Lab mode.**
  - Each configuration runs **3 times, interleaved** (A B C A B C...) to spread thermal drift.
  - 95 % confidence intervals by **bootstrap** over runs (10,000 resamples).
  - A difference is called "faster" or "slower" only if the interval of the difference excludes zero, with a
    default relevance threshold of 2 %.
- **Outliers.** A run more than 5 % away from the median of its repeats is flagged. Look for the cause before
  excluding it, and never exclude it silently.

### 9.3 PresentMon (lab mode, optional in game)

- **What:** PresentMon 2.x command-line (MIT licence, Intel).
- **Download:** the lab tool downloads it into `tools/bench/presentmon/` from the official GitHub release, checks its
  hash against `tools/bench/presentmon.lock`, and never commits it.
- **Rights:** ETW may require membership of "Performance Log Users" or administrator rights. Check in B0. If needed,
  document a command for the user to run themselves (`! <command>`); never ask for a password.
- **Columns used:** `MsBetweenPresents`, `MsBetweenDisplayChange`, `MsGPUBusy`, `MsGPUWait`, `MsCPUBusy`,
  `MsCPUWait`, the display latency column of the installed version, the frame type (generated or not), and GPU
  telemetry if available for AMD. **[Check exact names and options with `--help` of the downloaded version.]**
- **Alignment:** the plugin time-stamps segment boundaries with QPC; PresentMon gives `CPUStartQPC`; cut the CSV on
  those boundaries.
- **In game:** if `PresentMon` is installed and allowed, the in-game benchmark may start it for the run and show
  displayed FPS from it. Otherwise it uses its own counters, and the results screen says so.

### 9.4 Results file (`results/<date>_<preset>.json`, schema version 1)

```json
{
  "schema_version": 1,
  "run_id": "2026-12-08T14-03-12_standard",
  "mode": "in_game",
  "system": { "gpu": "AMD Radeon RX 7700 XT", "driver": "...", "display": "2560x1440@240",
              "game_bin_sha256": "...", "nier_fsr_sha256": "...", "nams_version": "..." },
  "settings": { "nier_fsr": { "upscaler": "4", "mode": "quality", "frame_generation": true },
                "lodmod": { "render_scale": 1.0 } },
  "scenes": [
    { "id": "park_fireworks", "spawn_error_m": 1.2,
      "segments": [
        { "name": "fireworks_static", "variant": "fsr4", "seconds": 30.0,
          "frames_rendered": 2790, "frames_displayed": 5580,
          "fps_rendered": { "mean": 93.0, "p1_low": 77.5, "p01_low": 63.0 },
          "fps_displayed": { "mean": 186.0, "source": "ffx_present_callback" },
          "frame_ms": { "median": 10.7, "p99": 12.9, "max": 24.2 },
          "stutters_per_min": 2.0, "gpu_ms": { "mean": 9.8, "p99": 11.9 },
          "fsr_cost_ms": 2.6, "vram_mb": { "peak": 7420, "mean": 7300 },
          "flags": [] } ] } ],
  "safety": { "all_identical": true },
  "aborted": null
}
```

The schema lives in `src/bench/results.h` and `tools/bench/schema.py`, and is tested on both sides. `history.json`
keeps a short index (date, preset, settings, headline numbers) for the results screen.

### 9.5 Imposed camera (phase B4, research)

Goal: replay an identical camera path from run to run, like the fly-through of a built-in benchmark. Try two ways,
**in this order**:

1. **Write the camera into the game's memory**, in the CPU structure the matrices come from.
   - **Find it:** compare the position read from the constants with the game's memory, as `blur_force.cpp` did for
     the settings.
   - **Drive it:** write position and target every frame, just before the game updates its camera.
   - **Advantage:** the game itself computes culling, LOD and shadows for that viewpoint.
2. **Replace the matrices in the constants** when they are copied to the GPU.
   - **Known drawback:** the game's culling and LOD still follow the real camera, so objects can be missing.
   - **Use:** keep this way only for small moves around the real camera, and say so in the results.

Safeguards:

- every memory write is checked again first (as `force_at` does), disabled at the first doubt, and logged;
- the player stays still (no input) during a path.

Path file:

```toml
# bench/paths/park_pan.toml: keys (time in s, position, look-at point), Catmull-Rom interpolation
fov_deg = 0         # 0: the game's FOV
[[key]]
t = 0.0
pos = [646.7, 16.0, 375.6]
look = [660.0, 20.0, 370.0]
[[key]]
t = 6.0
pos = [650.0, 17.0, 372.0]
look = [640.0, 22.0, 360.0]
[[key]]
t = 12.0
pos = [655.0, 18.0, 380.0]
look = [646.0, 15.0, 390.0]
```

Success criterion: two runs of the same path give captures whose difference (mean FLIP) is below 1.5 × the
difference between two consecutive captures of the same still scene. If neither way works cleanly, keep driven walks
and cutscenes, and say so in the README.

### 9.6 The 60 FPS event cap (research in B2/B4)

- Find out whether the post-load cap is NAMS's `fps_cap_in_events` (soft event after loading) **[ASSUMPTION]**.
- If it is, study a benchmark-only override that lifts the cap during measured segments of scenes that are not
  cutscenes. It must be enabled only for the run, restored afterwards, and approved by the user, because NAMS warns
  that event scripts can soft-lock above 60 FPS.
- Without an override, the controller waits for the cap to end (about 2 minutes per load). The total duration shown
  before a run must include it.

---

## 10. The overlay (results screen, progress, confirmations)

### 10.1 Rendering

- **Dear ImGui** (MIT) with its D3D12 backend, in `src/bench/overlay.*`, drawn by the plugin.
- **Without frame generation:** draw on the back buffer just before the game's `Present`, with our own command list
  and descriptor heap, after the game's UI.
- **With frame generation:** draw through the FidelityFX **UI composition callback** (`presentCallback` in
  `ffxConfigureDescFrameGeneration`), so the overlay is composited on real and generated frames and is **never
  interpolated** (no warping). Check AMD's notes in `notes/amd/` for the callback's rules (command list, states,
  threads) before writing it.
- Scale with the output resolution (1080p to 4K). Use an open font embedded in the DLL, plus its licence file.
- Cost: nothing when hidden. When shown, the game may be paused or at the title screen, so performance does not matter.

### 10.2 Screens

- **Progress HUD (during a run):** small, top-right, semi-transparent. It shows the scene name, the segment name, a
  progress bar, the live FPS, and "Esc: abort". It must not be visible in image quality captures: hide it during
  `iq_capture` and count its cost in the cost budget.
- **Confirmation dialogs:** start ("Unsaved progress will be lost"), abort, write to the dedicated slot (first time).
- **Results screen**, with tabs:
  - **Summary:** headline numbers per scene (average FPS, 1 % low, stutters/min, displayed FPS with frame
    generation), the settings used, the system, and warnings (safety, failed scenes, suspected shader compilation).
  - **Frame times:** a graph per segment (frame time over time), a histogram, and a percentile table.
  - **A/B:** when the run used a live switch, both variants side by side with the difference and its noise level.
  - **History:** past runs (from `history.json`) with their settings; pick one to compare with the current run.
    Differences are coloured only when they exceed the run-to-run noise.
  - **Details:** GPU time, FSR cost, video memory, CPU per thread, per-pass GPU times when measured.
- **Navigation:** keyboard (arrows, Enter, Esc, Tab), mouse, and gamepad (XInput: D-pad, A, B, shoulder buttons for
  tabs).
- **Style:** dark translucent panels, warm off-white text, thin lines, in the spirit of the game's menus, with no
  game asset (§ 0.7).

### 10.3 Input while the overlay has focus

- **[ASSUMPTION, research in B5]** Find out how the game reads input: window messages, Raw Input, DirectInput,
  XInput.
- While the results screen or a dialog is open, the game must not receive input: subclass the window procedure for
  keyboard and mouse messages, and hook the input APIs the game uses so they return neutral values. Release
  everything when the overlay closes.
- Test that no key "leaks" into the game menu underneath: open the results screen on the title screen, navigate, and
  check that the title menu cursor has not moved.

---

## 11. Lab mode (`tools/bench/`)

### 11.1 Commands

```
python tools/bench/nierbench.py doctor                 checks the environment and explains every problem
python tools/bench/nierbench.py run --matrix tools/bench/matrix.toml --preset standard --repeat 3
python tools/bench/nierbench.py compare <run A> <run B>
python tools/bench/nierbench.py report <run>           optional HTML report for development
python tools/bench/nierbench.py restore                emergency restore (PENDING_RESTORE.json)
```

- Each configuration of the matrix:
  1. writes `lodmod.toml` keys (replacing lines only, as `trial.ps1` does) and `nier_fsr.json`;
  2. launches the game and starts the in-game benchmark (through a command file the plugin watches,
     `nier_fsr_bench/command.json`, so no menu navigation is needed);
  3. waits for the results JSON, closes the game and restores.
- Before a series, show the estimated duration (scenes × configurations × repeats + loads + post-load caps) and get
  the user's confirmation.

Matrix example:

```toml
[base]
lodmod = { render_scale = 1.0 }
nier_fsr = { fsr = true, upscaler = "4", mode = "quality", frame_generation = false, sharpness = "50" }

[[config]]
name = "fsr4_quality"

[[config]]
name = "fsr4_quality_fg"
nier_fsr = { frame_generation = true }

[[config]]
name = "no_fsr"
nier_fsr = { fsr = false }
```

Known `nier_fsr.json` keys **[VERIFIED]**:

| Key | Values |
|---|---|
| `fsr` | `true`, `false` |
| `upscaler` | `"4"`, `"3.1"` |
| `mode` | `"native"`, `"quality"`, `"balanced"`, `"performance"`, `"ultra_performance"` |
| `sharpness` | `"0"` to `"100"` in steps of 25 |
| `frame_generation` | `true`, `false` |
| `reactive_mask` | the menu's choice |
| `object_velocity` | `true`, `false` |

Plus the new benchmark keys (§ 8.1). An unknown key stops with `E_CONFIG_KEY`.

### 11.2 Image quality (lab mode)

Only on `deterministic = true` segments (imposed camera, cutscene) or still views.

- **Captures:** the plugin copies the back buffer to a readback texture and writes PNG (16-bit) or EXR
  **[choose in B6]** from a separate thread. Capture frames are excluded from timing statistics, and the overlay is
  hidden.
- **Bursts:** N consecutive frames, for flicker and ghosting.
- **Reference:** the same view at the best available quality: FSR Native AA, or NAMS `render_scale` above 1 if
  supersampling works **[ASSUMPTION, check in B6]**.
- **Metrics:**
  - **FLIP** (NVIDIA, BSD-3) as the main metric, with its error map; **SSIM** and **PSNR** alongside.
  - **Temporal flicker:** mean absolute luminance difference between consecutive frames of a still burst, per region.
  - **Ghosting:** area of pixels behind a moving object (2B running, still camera) that differ from the reference
    above a threshold. Start from `tools/trial/trails.py`.
  - **Sharpness:** Laplacian energy in fixed regions, compared with the reference.
- **Dependencies:** pinned in `tools/bench/requirements.txt`: numpy, scipy, Pillow (to install, the user agrees
  first), and FLIP. No online service.
- **In-game summary:** the results screen of a lab run can show the image quality scores. Side-by-side crops stay
  in the lab HTML report.

### 11.3 System information

The plugin records:

- GPU name and driver (DXGI adapter description plus the driver version from the registry);
- display mode;
- hashes of `game.bin` and `nier_fsr.dll`;
- the NAMS version;
- the settings used.

The lab tool adds:

- CPU, RAM and Windows version;
- VRR and HDR state;
- the git commit of the plugin build.

---

## 12. Presets

| Preset | Content | Target duration (excluding post-load caps) |
|---|---|---|
| Quick | `park_fireworks`: one static and one moving segment | about 3 min |
| Standard | 4 deterministic scenes, 2 segments each | about 12 min |
| Full | all scenes, combat included, each segment twice, per-pass GPU times in one extra segment | long: warn the player |
| Image quality | deterministic scenes, still views and bursts (lab mode) | depends on scenes |

The start dialog shows the estimated duration, including waits for the post-load cap.

---

## 13. Open questions from P2 to P6 that the benchmark must be able to answer

1. **1.1 ms unexplained in Quality mode (P2):**
   - **measure:** per-pass GPU times, FSR off vs FSR Quality;
   - **method:** same camera path, lab mode.
2. **Object velocity calibration (P4):**
   - **measure:** the displacement measured in the image, compared with the velocity sent to FSR;
   - **method:** frame-by-frame bursts with a still camera and 2B running.
3. **Reactive mask and object velocity in combat (P3, P4):**
   - **scene:** `combat_arena`;
   - **method:** A/B switches within one run.
4. **Perceived latency with frame generation (P6):** PresentMon latency, frame generation on vs off (lab mode).

---

## 14. Phases and acceptance criteria

Every phase ends with code, tests, an in-game trial if it touches the game (with permission, § 0.3), a note in
`notes/bench/bN.md` (done / not done / not verified), a commit, a push, and a report to the user in French. Do not
move on without meeting the criteria, or without the user's agreement for a deviation.

### B0. Foundations (no game)

- Directory layout (§ 5), `third_party/imgui` pinned, an open font with its licence, CMake wiring (module off by
  default until B1 passes).
- `tools/bench/local.example.toml`, path detection, `doctor`, `safety.py` with tests on a fake saves folder (copy,
  change, restore, `PENDING_RESTORE.json` after a simulated crash).
- Download PresentMon with its hash; check whether it runs without administrator rights (5 s capture of any process).
- Check whether Steam Cloud is on for NieR (`Steam\userdata\<id>\524220\remotecache.vdf`) and note it.
- Ask the user about the dedicated slot (§ 6.1) and the available scenes (§ 7.2).
- ✅ `doctor` passes or explains each problem; safety tests pass; the user's decisions are written in
  `notes/bench/b0.md`.

### B1. Metrics module

- `src/bench/metrics.*`, `results.*`: per-frame and per-second measurements (§ 9.1), segments, statistics (§ 9.2),
  JSON output (§ 9.4), unit tests on synthetic and recorded frame times.
- A hidden trigger for development (the command file of § 11.1) to start a single segment.
- ✅ In-game trial (permission): one segment on `park_fireworks` writes a valid JSON; frame counts match the existing
  `Present :` log lines; FSR 3.1 + frame generation + AMD's checker shows no warning; module cost under 0.1 ms
  (3 runs with, 3 without).

### B2. Controller, game states, one scene end to end

- `game_state`, `driver` (menu navigation by state, walking ported from `goto_spot.py`, return to title),
  `controller`, the scene file parser, the dedicated slot copy (§ 6.1, after the user's agreement), and the safety
  cycle in game (§ 6.3).
- Record state test data (§ 8.3). Investigate the 60 FPS cap (§ 9.6).
- ✅ The Quick preset, started from the command file, completes 3 times in a row without intervention; the three
  averages are within 2 % of each other; saves and settings are identical afterwards.

### B3. Menu rows and the overlay

- Benchmark rows in the NAMS menu (§ 8.1) or the hotkey fallback, plus launcher keys and menu tests.
- Overlay (§ 10): progress HUD, dialogs, results screen (Summary, Frame times, History, Details), keyboard, mouse
  and gamepad, input blocking (§ 10.3), and the frame generation UI callback.
- ✅ In game (permission):
  - the player starts Quick from the menu, sees the progress HUD, then the results screen;
  - with frame generation, the overlay is not warped (captures of generated frames only, `nier_fsr_fgonly.flag`);
  - no input leaks into the game;
  - Esc aborts cleanly;
  - the user confirms it looks right.

### B4. Repeatable viewpoint (research)

- Imposed camera (§ 9.5), way 1 then way 2; triggering a real-time cutscene; direct save loading (§ 8.2) only with
  agreement.
- ✅ The § 9.5 criterion is met for at least one way, **or** the attempt stops with the evidence documented and the
  user agrees to fall back on the other methods.

### B5. Lab mode

- `nierbench.py run / compare / report`, PresentMon alignment, interleaved repeats, bootstrap, optional HTML report.
- ✅ A series of 2 configurations × 3 runs completes. `compare` gives "no measurable difference" for two series of
  the same configuration (A/A test), and detects a known difference (FSR off vs FSR Quality).

### B6. Image quality

- Captures in the plugin, bursts, reference, FLIP / SSIM / PSNR, flicker, ghosting, sharpness; summary on the
  results screen and details in the lab report.
- ✅ Consistency checks:
  - Native AA vs Ultra Performance gives a clearly higher FLIP for Ultra Performance;
  - two captures of the same configuration at the same camera give a FLIP close to 0.

### B7. All scenes, presets and polish

- All scenes provided by the user, `combat_arena` statistically (at least 5 repeats, spread shown), all presets, A/B
  modes; README section with screenshots of the results screen; clear errors; reinstall after a YP launcher update
  (it replaces `bins\`).
- ✅ The user runs **Standard** from the game menu on their own, following the README, and reads the results in game.

---

## 15. Risks

| Risk | Mitigation |
|---|---|
| Writing to a synced save (OneDrive, Steam Cloud) | dedicated slot (§ 6.1), explicit agreement, hashes |
| Unsaved progress lost | title screen by default, confirmation dialog (§ 6.2) |
| Overlay warped by frame generation | FidelityFX UI composition callback (§ 10.1), checked on generated frames |
| Input leaking into the game | input blocking (§ 10.3), leak test in B3 |
| NAMS menu changes after an update | existing byte checks in `menu.cpp`; hotkey fallback |
| Imposed camera impossible or unstable | driven walks and cutscenes; state the margin in the results |
| Run-to-run variability (AI, weather, particles) | repeats, confidence intervals, still scenes for image quality |
| 60 FPS cap after loads and in cutscenes | `gameplay_capped` state, detected waits, optional override with agreement (§ 9.6) |
| Game or YP update | hashes in every result; memory addresses re-checked by content, never used alone |
| Window on the wrong display, focus lost | window placement, focus guard, `E_FOCUS_LOST` |
| ETW denied without administrator rights | user-run command, or plugin counters only |

---

## Appendix A. Stop codes (to complete)

| Code | Meaning |
|---|---|
| `E_SAFETY_MISMATCH` | a file differs after restore |
| `E_GAME_RUNNING` | the game is already running (lab mode) |
| `E_STEAM_NOT_RUNNING` | Steam is not running (lab mode) |
| `E_FOCUS_LOST` | another window took the foreground |
| `E_USER_INPUT` | real player input during a run |
| `E_WRONG_SPAWN` | the loaded position is not the scene's |
| `E_LOAD_TIMEOUT` | loading took too long |
| `E_UNEXPECTED_SCREEN` | the game showed a screen the controller does not expect |
| `E_SCENE_SAVE_HASH` | the scene save does not match `saves.lock` |
| `E_PRESENTMON` | PresentMon failed |
| `E_CONFIG_KEY` | unknown configuration key |
| `E_GAME_EXITED` | the game closed during a run |
| `E_FROZEN` | no frame for 10 s; thread stacks recorded, as in P2 to P5 |

## Appendix B. Glossary

| Term | Meaning |
|---|---|
| NAMS | NieR:Automata Modding System, the host that runs the game for YoRHa Protocol (YP) and loads plugins |
| Segment | a named, measured part of a scene |
| Live switch | a setting that can change during a run without restarting (FSR version, reactive mask pause, object velocity pause) |
| Rendered vs displayed FPS | frames produced by the game vs frames shown on screen; they differ with frame generation (about 2×, [VERIFIED] P6) |
| 1 % low | 1000 / 99th percentile of frame time, in FPS |
