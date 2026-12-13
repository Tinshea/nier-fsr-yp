# In-game benchmark for nier-fsr-yp: specification

This document specifies a **built-in style benchmark** for NieR:Automata, integrated into the `nier_fsr.dll` plugin
of this repository. It is written so that a coding agent (for example a fast model such as Sonnet) can implement it
phase by phase.

Revision 2 (2026-12-08): the benchmark becomes a cinematic show started from the game's options, with no
preparation by the player (§ 1, § 7, § 8, § 14 from B4). Sections not touched by the revision still apply.

Revision 3 (2026-12-08, user requests after the first full shows): the options rows are **plain buttons** with no
choice and no confirmation (§ 6.2, § 8.1); a separate **Benchmark Results** page with every measurement, curves and
the configuration, as detailed as possible, for diagnosis (§ 10.2); the loading curtain covers **only loading**, never
the game's picture or its cutscenes (§ 10.2); the flight act is **played**, never a still unit (§ 7.2); the 1 % lows
are much lower than the average in several acts, and the benchmark must say **why each stutter happened**
(§ 7.6, § 9.1, § 9.2).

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

**Revision 2 (2026-12-08, user decision).** The benchmark is a **show**, like the built-in benchmarks of recent PC
games: the player picks **Benchmark** in the game's options, and a scripted, cinematic sequence plays by itself
through several places of the game, with live sensors on screen, then ends on a results screen with a score. Nothing
is prepared by hand: no save to make, no menu to navigate, no walking to a spot. The first version (B0 to B3: a save
in a slot, menus driven by injected keys, a closed-loop walk, one place) is kept as **tooling and fallback**, not as
the product. The user's words: "a real benchmark with a wow effect, not something rigged"; "it is also a
demonstration"; "test as many environments and things as possible"; "script the fights if needed".

What the player sees:

1. In the options (NAMS menu), **Benchmark** (one row), then a confirmation ("Unsaved progress will be lost").
2. Fade to black, then about **3 minutes of show** in **5 to 6 acts** (§ 7): flight, ruins, a crowd, solitude,
   water or forest, a scripted battle with a boss. Each act opens on a title card (place, what it stresses), with
   cinematic camera moves, no game HUD, and a discreet sensor panel (§ 9.7).
3. A **results screen**: a score, numbers per act, frame time graphs, sensors over time, comparison with earlier
   runs. Browsed with keyboard, mouse or gamepad; closing it returns to the title screen.
4. Results are also saved as JSON files for the lab tool (§ 11).

Uses, in order of priority (user decision, 2026-12-08: "the show matters a lot, but what matters most is useful
data, testing useful things, for useful diagnostics"):

1. **Useful data for diagnostics**: what limits each frame (GPU or CPU), where GPU time goes, what FSR costs and
   buys, frame pacing with frame generation, stutters and their causes, video memory, thermal throttling (§ 7.6).
2. **Compare settings** of this plugin and of NAMS with reliable numbers: averages, 1 % and 0.1 % lows, stutters,
   GPU time, FSR cost, video memory, sensors; and **detect regressions** between builds.
3. **Demonstration**: a sequence worth watching, built around the measurements, never at their expense.
4. **Image quality** (lab mode) and the questions left open by P2 to P6 (§ 13).

Non-goals: benchmarking other games; distributing save files; touching the player's progress; copying the look of
another game's benchmark (§ 0.7).

### 1.1 Two modes

| | In-game benchmark (player) | Lab mode (developer) |
|---|---|---|
| Started from | **Benchmark** row in the options, or Ctrl+F10 then Run | `tools/bench/nierbench.py` on the command line |
| Settings tested | **the current ones** (as in real games) | a matrix of configurations, with game restarts in between |
| Live switches | FSR version (4 / 3.1), reactive mask, object velocity | everything, including mode, frame generation and render scale |
| Output | the show, then the results screen, plus JSON | the same JSON, aggregated; statistics across runs; optional image quality analysis |
| External tools | none required | PresentMon, Python analysis |

Why the in-game mode only tests the current settings: changing `render_scale` needs a game restart
**[VERIFIED]**. Since 2026-12-10, the FSR mode, frame generation, the reactive mask and object velocity switch
while the game runs **[NOT VERIFIED IN GAME]**, so A/B comparisons of these settings inside one run become possible.
Changing the FSR version takes effect immediately **[VERIFIED, P6]**.

### 1.2 What makes it a show (requirements)

- **Zero preparation**: the player has nothing to set up; every place is reached by the plugin itself (§ 8.2).
- **Data first**: every act answers diagnostic questions (§ 7.6); the agent may build other acts if they serve
  those questions better.
- **Variety**: open spaces and interiors, many characters and a lone character, fights with heavy effects, a boss,
  flight, jumps, water, foliage, strong light (§ 7.2).
- **Cinematic**: fades, camera paths and shots chosen per act, game HUD hidden, letterbox optional. Whenever the
  game shows a picture, the player sees it: no card or curtain over gameplay or cutscenes (revision 3).
- **Live sensors** on screen and recorded (§ 9.7).
- **Repeatable where it can be**: camera paths and choreographies are timed, not reactive; acts that cannot be
  deterministic (fights) are marked **statistical** and shown with their spread.
- **Honest**: the results screen says which acts were skipped, which are statistical, and the margin of each number.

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

- **[USER DECISION, 2026-12-08, revision 3]** The **Benchmark** row is a plain button: pressing it starts the run
  at once (after 1.5 s, the time to release the key), from the title screen or from a game, **with no
  confirmation**. Unsaved progress is lost when started from a game; the README says so.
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

- During a run the player cannot interfere (user request, 2026-12-10): while the game is in front, every physical
  key and mouse event is swallowed by the plugin's low-level hooks (it reaches neither the game nor another window),
  and the game's gamepad reads return the fed state or a pad at rest. The plugin's own injected input carries a
  marker (`dwExtraInfo`) and goes through.
- Only **Esc**, or **Start held** for 0.7 s on a gamepad, stops the run cleanly (`E_USER_INPUT`); the results screen
  shows which scene was interrupted. Ctrl+Alt+Del is never caught, and Windows skips a hook that stops answering.
- In lab mode, `gamectl.py` keeps its foreground check.

---

## 7. The show: acts

### 7.1 Principle

The show is a list of **acts**. An act is: a place reached by the plugin (§ 8.2), a short **staging** (camera path,
2B's moves, enemies if any), and one or more measured **segments**. Between acts, a fade to black hides the load and
a title card names the next act. The game's content is used as it is: no asset is added to the game, the plugin only
chooses where to go, where the camera looks, and what 2B does.

How each element is made, from most to least repeatable:

| Element | First choice | Fallback |
|---|---|---|
| Reaching the place | the game's own load function, called by the plugin (§ 8.2) | a save prepared **once by the developer** in the dedicated slot (§ 6.1), loaded automatically |
| Camera | imposed camera path written into the game's camera (§ 9.5) | game camera driven by injected mouse moves |
| 2B's moves (run, jump, glide with the Pod, dodge, attack) | a timed **choreography** of injected inputs (§ 7.4) | fewer moves, camera only |
| Enemies and boss | the game's own spawn functions, or a place where they already are | a save just before a fight or a boss |
| 2B's survival during fights | health kept full in memory (§ 8.4) | difficulty and auto chips (§ 7.4) |

### 7.2 Proposed acts **[USER DECISION: confirmed in principle 2026-12-08, 5 to 6 acts, about 3 minutes]**

About 25 to 35 s per act. Each act states what it shows and what it stresses.

| # | Act | Place | What happens | What it stresses | Main unknown |
|---|---|---|---|---|---|
| 1 | **Flight** | Flight Unit section (sky over the ruins or the sea) | 2B in the Flight Unit among enemy flyers, missiles, explosions, fast camera; **the unit is played** (revision 3): it weaves, fires, slashes and dodges through the gamepad fed to the game, never stays still | particles, many moving objects, object velocity, fast motion for frame generation | loading a flight phase directly **[VERIFIED, B4]** |
| 2 | **Ruins** | City Ruins, high point then the streets | camera dive from the top, 2B jumps from a building, glides with the Pod, lands and runs | foliage, draw distance, LOD, shadows | imposed camera (§ 9.5) |
| 3 | **Crowd** | Amusement Park | many peaceful machines, parade, fireworks, confetti | transparents, particles, many characters (CPU load) | none beyond the camera |
| 4 | **Alone** | Desert | 2B alone in the wind and sand, strong sun, heat haze, long view | large surfaces, exposure, distant shadows, noise | none beyond the camera |
| 5 | **Water or forest** | Flooded City, or Forest Kingdom | reflections and waves, or dense foliage and thin details | reflections and stability, or alpha-tested foliage | choice of the user after seeing both |
| 6 | **Battle** | an arena: a wave of machines, then a boss | scripted combos, Pod fire, dodges with slow motion, explosions, the boss's big attacks | GPU and CPU peak, effects, object velocity, ghosting | spawning or reaching the fight; scripted events capped at 60 FPS **[ASSUMPTION]** (§ 9.6) |

Rules:

- The order above is a proposal; the **finale is the battle**.
- A **crowd** act and a **solo** act are both kept: they test the CPU side and the GPU side.
- Each act is marked `deterministic` (camera and 2B timed, no enemy) or `statistical` (fights, flying enemies).
- An act that cannot be made to work is **skipped with a reason** on the results screen, never faked.
- Pre-rendered videos are never measured. Real-time cutscenes may be used for staging (boss entrance) but are capped
  at 60 FPS by NAMS's `fps_cap_in_events` **[ASSUMPTION]**: their segments are marked "capped" and excluded from the
  score.
- No post-load 60 FPS cap exists **[VERIFIED, B2]**: an act can start measuring as soon as its staging begins.

### 7.3 Act file (`bench/acts/<id>.toml`)

```toml
id = "ruins"
title = "City Ruins"                         # title card
subtitle = "Foliage, draw distance, shadows" # title card, second line
place = { phase = "TBD", spawn = [0.0, 0.0, 0.0], facing = [1.0, 0.0, 0.0] }  # direct load (§ 8.2), found in B4
fallback_save = "ruins.dat"                  # optional: § 6.1, prepared once by the developer
kind = "deterministic"                       # deterministic | statistical
time_of_day = "TBD"                          # if the game allows it to be fixed (research)

[[steps]]
kind = "segment"
name = "dive"
duration_s = 12
camera = "path:ruins_dive.toml"              # § 9.5
choreography = "ruins_jump.toml"             # § 7.4, optional

[[steps]]
kind = "segment"
name = "streets"
duration_s = 15
camera = "follow:behind_low"                 # camera presets relative to 2B
choreography = "ruins_run.toml"
```

Step kinds: `segment`, `wait`, `title_card`, `fade`, `spawn` (battle act), `toggle` (live switch for A/B), and the
B2 kinds kept for the fallback (`walk_to`, `input`).

**User request (2026-12-08): bosses, 2D phases and particle-heavy moments**, to load the machine hard. Candidates
from the game's phase table (names only, not visited yet; the game's debug flag must keep the player alive in each):

| What | Phases |
|---|---|
| Giant boss of the prologue | `100 05_10_A_RobotM_ProBoss_phase1` to `phase4` |
| Opera boss of the amusement park | `100 76_AB_Amusement_Park_Boss`, `100 77_...`, `100 78_...` |
| Colossus: shooting and missiles | `200 94_60_B_Kaiju_Shooting`, `200 94_70_B_Kaiju_Missile` |
| Flight Unit shooting (top and side views) | `300 40_CD_Bunker_Shooting_2B`, `300 310_00_CD_Shooting_9S` |
| Eve | `200 200_10_AB_Ruined_City_EveBattle` |

Visited in trial `b4_s11` (`notes/bench/b4.md`): all of the above except the park phases `77`/`78`, the missile phase
and `300 310_00`.

Hacking mini-games are left out of the performance acts: their flat rendering is expected to be very light
**[ASSUMPTION]**. In 2D phases the game's own camera is kept (the view is part of the gameplay).

### 7.4 Choreography and scripted fights

**User requirement (2026-12-08): fights are choreographed.** 2B's moves are designed and timed (combos, jumps,
dodges, Pod fire, finishing blow), to look like a fight scene; they are never left to chance or to the game's
auto-attack chips. 2B does not die (the game's own debug flag `DBG_PLAYER_NO_DAMAGE`, see `notes/bench/b4.md`).

- A **choreography** is a list of timed actions for 2B: `run(direction, s)`, `jump`, `double_jump`, `glide(s)`,
  `dodge`, `light_attack`, `heavy_attack`, `combo(name)`, `pod_fire(s)`, `pod_program`, `lock_on`. They are sent as
  marked inputs (§ 6.4) at fixed times from the start of the segment.
- **Fights are scripted from our side only**: 2B's moves are timed; enemies behave as the game decides, so the act
  is statistical. To keep fights watchable and safe:
  - 2B must not die: health kept full in memory (§ 8.4), or the game's own auto chips and easy difficulty applied
    **in memory for the run only** **[ASSUMPTION: research]**;
  - the fight has a time limit; the act ends on time even if enemies remain;
  - enemies are spawned by the game's functions if found (§ 8.4), otherwise the act starts from a place where the
    fight exists.
- **Boss**: a boss the player can face again (an arena, or Chapter Select if unlocked **[ASSUMPTION]**), started by
  direct load or by a fallback save made once by the developer.

### 7.5 Fallback saves (developer only)

When a place cannot be reached by direct load, the developer (the user, once, during development) saves there in
the dedicated slot, and the plugin copies it into `nier_fsr_bench/saves/<id>.dat` (B2 tooling). Saves are **never
committed** and never distributed. The player of the finished benchmark has nothing to do.

### 7.6 Diagnostic design (the first priority)

The show must never cost the data. Every act exists to answer measurable questions; the staging is chosen **around**
those questions, and the agent is free to build other acts, places or stagings than § 7.2 if they serve them better
(user decision, 2026-12-08). Each act file lists the questions it answers (`questions = [...]`).

| Question | How the show answers it |
|---|---|
| What limits this frame: GPU or CPU? | per segment: GPU busy time vs frame time (GPU-bound when GPU time ≥ 90 % of frame time), game thread CPU time; a **crowd** act (CPU heavy) and a **solo** act (GPU heavy) on purpose |
| What does FSR cost, and what does it buy? | FSR dispatch time per frame; the same deterministic camera path replayed with a live switch (FSR 4 vs 3.1) in one run; native vs FSR in lab mode |
| Where does GPU time go? | per-pass GPU times (`passtime.cpp`) in one dedicated deterministic segment per act in the Lab preset: shadows, foliage, transparents, post-processing, FSR |
| Is frame pacing smooth with frame generation? | displayed frame intervals (FidelityFX presents, PresentMon in lab mode), their spread, and fast camera moves (flight, battle) where pacing shows |
| Are there stutters, and why? (revision 3: the 1 % lows fall to 40 to 60 % of the average in the ruins, the park and the flooded city) | each stutter is listed with its time and a **cause read from the frame itself** (§ 9.2): pipelines created by the game during the frame (shader compilation), the game's own work (CPU: loading, logic, a lock), or the wait inside Present (GPU or display); disk reads per second show streaming. A **second pass** over the same act in the same run tells first-time costs (compilation, streaming: gone the second time) from the content itself (still there) |
| Is video memory enough? | video memory used vs budget (`QueryVideoMemoryInfo`) per second, peak per act, warning near the budget |
| Does the image hold up? | still views and bursts at fixed camera positions in deterministic acts (lab mode, § 11.2): ghosting on fast objects (battle, flight), flicker in foliage (ruins, forest), reflections (water) |
| Is it the machine (heat, clocks)? | sensors (§ 9.7): GPU clock and power throttling, CPU clock; a run whose clocks drop is flagged |
| Did a build or setting change anything? | deterministic acts give the reference numbers with their noise; comparisons coloured only above the noise |

Rules that follow:

- **Deterministic first**: most of the measured time is in deterministic segments (timed camera and 2B, no enemy).
  Statistical acts (battle, flight with enemies) are measured too, with their spread, and kept out of the
  comparison numbers unless repeated (Lab preset: 5 repeats).
- **Same content every run**: time of day, weather and camera fixed where the game allows it; whatever cannot be
  fixed is recorded in the results (time of day, number of enemies, effects on screen if measurable).
- **Warm-up excluded**: the first seconds after a load are measured separately (shader compilation and streaming
  show there) and reported as "first seconds", not mixed into the act's numbers.
- **Diagnosis on screen**: the results screen gives, per act, a short plain-language reading built only from the
  measurements (for example "GPU-bound, shadows 31 % of GPU time" or "CPU-bound, game thread 9.8 ms"), with the
  numbers behind it in Details. No reading is shown when the data do not support it.

---

## 8. Running the show inside the game

### 8.1 Starting it

| Entry | Behaviour |
|---|---|
| **Benchmark** row in the NAMS options (Screen > Anti-Aliasing page, next to the FSR rows) **[VERIFIED, B3]** | a plain button (revision 3): Enter or gamepad A on the row starts the show at once, with no list, no Start/Cancel and no confirmation |
| **Benchmark Results** row, just below | a plain button: opens the results page of the last run (§ 10.2), with its history |
| **Ctrl+F10** | opens the benchmark screen: Run, last results, history |

Two rows only (revision 3): presets, A/B and the lab options live in the benchmark screen or in lab mode, not in the
NAMS menu. NAMS rows are lists or toggles **[VERIFIED]**: the rows are lists whose value is never saved, and the
plugin reads the press itself (settings screen state, Enter and A), keeps that key from the game so the list does not
open, and acts. A mouse click opens the list for an instant and counts as the press. Never use F6 (used by other
tools).

### 8.2 Reaching a place (core research, phase B4)

The show stands or falls on this. Ways, **in this order**:

1. **The game's own load function.** Find the function the game calls when it loads a place (new game, chapter,
   fast travel through access points, death and reload) and the identifiers of places. Call it from the plugin,
   with a spawn position and direction.
   - **Find it**: read the game's code around fast travel (access points) and loading screens; log the arguments
     during a normal fast travel; then replay one.
   - **Check**: the loaded position matches the act's spawn; the player's progress and slots are not written (hashes
     before and after, § 6.3).
2. **Fast travel replay**: drive the game's own fast travel menu from an access point (marked inputs), when the
   place has an access point.
3. **Fallback save** in the dedicated slot (§ 7.5), loaded with the B2 tooling.

From the title screen, the plugin may need a loaded game first: it loads the dedicated slot (B2 tooling), then
travels from there. The player's slots are never written (§ 6.1).

### 8.3 Game states

As established in B2 **[VERIFIED]**: `boot`, `no_scene`, `title` (camera position of the title backdrop),
`world`. To add in B4 and later: `loading`, `cutscene`, `video`, `paused`, `flight`, `fight` (enemies present),
each with its detection documented in the phase note.

### 8.4 Memory writes and game function calls (agreed in principle by the user, 2026-12-08)

The user agreed that the plugin goes "deep into the game" for the show. This covers, **for the duration of a run
only**:

- calling the game's load and fast travel functions (§ 8.2);
- writing the camera (§ 9.5);
- hiding the game's HUD (a game setting changed in memory, or the UI draws skipped with the P5 method);
- keeping 2B's health full, and applying difficulty or auto chips in memory (§ 7.4);
- calling the game's enemy spawn functions (§ 7.4);
- fixing time of day or weather if the game allows it.

Rules that still apply to every one of them:

- found by content (bytes, structure), re-checked before each write, disabled at the first doubt, logged (as
  `blur_force.cpp`);
- every value changed is put back at the end of the run; nothing reaches a save file (hashes, § 6.3);
- the **first** time each kind of write runs in game, it is tested in a launch the user agreed to (§ 0.3);
- agreed on 2026-12-13, outside runs too, off by default: the pointer to `XInputGetState` in the game's import table
  (`hooks/pad_poll`); the player's horizontal speed in the air, the frame step and the countdown of the remembered button presses, with three jumps in the
  code of `game.bin` (`hooks/time_step`); NAMS's command queue, where commands that repeat a state are left out, with two jumps in the code of
  `NAMS.exe` (`hooks/state_filter`);
- anything outside this list still needs the user's agreement (§ 0.5).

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
| Game work per frame (revision 3) | QPC from the return of the previous real `Present` to the next call: the game's own CPU work, its own waits included |
| Wait inside Present (revision 3) | QPC around the real `Present` (frame generation included): waiting for the GPU or the display |
| Pipelines created per frame (revision 3) | count and QPC time of the game's `CreateGraphicsPipelineState` calls, any thread (compute pipelines: only when the pass inventory is on) |
| Disk reads per second (revision 3) | `GetProcessIoCounters`, read bytes since the previous second |

The **GPU time** above is the span from the first to the last work of the frame on the queue: idle gaps while the
GPU waits for the CPU are inside it, so it shows a GPU limit only when it nearly fills the frame **[VERIFIED,
2026-12-08]**. A true busy time needs timestamps around every submission (later, lab mode).

Cost budget: **under 0.1 ms per frame** outside captures and per-pass timing. Measure it in B1: same scene with the
benchmark module idle vs absent (build flag), 3 runs each.

### 9.2 Statistics

Per segment:

- average rendered FPS, plus displayed FPS when frame generation is on;
- 1 % and 0.1 % lows (1000 / 99th and 99.9th percentile of frame time, as in `bench.cpp`);
- median, standard deviation, worst frame;
- **stutters**: frames over 2 × the median and at least 12 ms (definition of `bench.cpp`), per minute;
- **cause of each stutter** (revision 3): *shaders* when the pipelines created during the frame took at least half
  of the extra time over the median frame; otherwise *game work* or *GPU or display*, whichever grew more over its
  own median; *unknown* in files without per-frame timings. The 100 longest stutters are kept with their time and
  timings;
- **pacing**: mean absolute difference between consecutive frames, and the share of frames over 1.5 × the average;
- GPU busy time (average and 99th percentile), and GPU-bound vs CPU-bound share (lab mode, from PresentMon);
- FSR cost, video memory (peak and average), CPU load per thread.

Rules:

- **Warm-up.** Ignore the first 10 seconds of each segment (warm-up, shader compilation). Flag the segment
  `long_frame` if any frame exceeds 100 ms (files before revision 3 call it `shader_compilation_suspected`). This
  flag only says that one frame was very long; the summary names the cause measured for the longest stutter. In
  `b4_s32` these frames were the game's own work while it read data from disk, not shader compilation.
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

### 9.5 Imposed camera (core of the show, phase B4)

**Established in B4** (`notes/bench/b4.md`): the first way works. The game's camera setter is replaced in memory (one
16-byte write in the game's code, agreed with the user on 2026-12-08, § 8.4) and fed our values while a path plays.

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

### 9.7 Live sensors

Shown in a discreet panel during the show (three levels: full, minimal, off; default minimal) and recorded once per
second in the results.

| Sensor | Source |
|---|---|
| FPS (rendered and displayed), frame time | the plugin (§ 9.1) |
| GPU load, clock, temperature, power, fan, video memory used | AMD ADLX (part of the driver) **[ASSUMPTION: SDK licence and API to check in B4]**; video memory also from DXGI |
| CPU load (total and per core), clock | Windows (`GetSystemTimes`, per-core counters, `CallNtPowerInformation`) |
| Disk reads by the game (revision 3) | Windows (`GetProcessIoCounters`) |
| System memory used by the game | Windows (`GetProcessMemoryInfo`) |
| FSR cost, GPU time | the plugin (§ 9.1) |

Not available: **CPU temperature** (it needs a kernel driver, which this plugin will not install). Shown as "n/a".
Sensors that fail are hidden and listed in the results, never invented. Reading them must cost less than 0.1 ms per
frame (read on a separate thread, once per 250 ms).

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
- **Show elements (revision 2):** fades to and from black, an optional letterbox, the sensor panel (§ 9.7), all
  drawn by the overlay so they are never interpolated by frame generation. They replace the progress HUD during the
  show; the HUD stays for lab runs.
- **Loading curtain (revision 3):** it covers the screen only while a place loads **and** the game draws no 3D scene;
  as soon as the game shows a picture (gameplay or a real-time cutscene) it fades out in 0.5 s. No title card over
  the picture: the act's name stays in the small corner panel.
- **Confirmation dialogs:** abort, write to the dedicated slot (first time). No start confirmation (revision 3).
- **Results page** (revision 3: a separate page, reached from the **Benchmark Results** row, from Ctrl+F10 and at
  the end of a run; as detailed as possible, for diagnosis), with tabs:
  - **Summary:** headline numbers per scene (average FPS, 1 % low, stutters/min, displayed FPS with frame
    generation), the settings used, the system, and warnings (safety, failed scenes, very long frames).
  - **Frame times:** per scene, curves over time of frame time, GPU time, game work, wait inside Present, pipeline
    creation and FPS per second; a histogram and a percentile table.
  - **Sensors:** one reading a second over each scene: GPU temperature, clock, power, video memory, CPU load, disk
    reads, with lowest, mean and highest.
  - **Diagnosis:** per scene, plain sentences built only from the measurements (limit, stutter causes, pipelines
    created, video memory, heat, a full CPU thread), then the tables behind them: stutter causes, the longest
    stutters with their timings, GPU and FSR times, video memory, pacing, busiest threads.
  - **System:** the whole configuration: graphics card and driver, video memory, processor and threads, memory,
    display, Windows, NAMS and plugin versions, file hashes, upscaler, mode, sharpness, frame generation, render
    scale.
  - **History:** past runs (from `history.json`) with their settings; pick one to compare with the current run.
    Differences are coloured only when they exceed the run-to-run noise.
  - **A/B** (later): when the run used a live switch, both variants side by side with the difference and its noise
    level.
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
| `fast_frame_generation` | `true`, `false` (acts with FSR off only) |
| `lean_meshes` | `true`, `false` |
| `smooth_loading` | `true`, `false` |
| `shadow_once` | `true`, `false` (acts with FSR or frame generation on) |
| `empty_pads` | `true`, `false` |
| `jump_control` | `true`, `false` (acts above 60 FPS only) |
| `even_steps` | `true`, `false` |
| `skip_repeats` | `true`, `false` |
| `press_memory` | `true`, `false` (acts above 60 FPS only) |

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

## 12. Presets and score

| Preset | Content | Duration |
|---|---|---|
| **Show** (default) | all acts (§ 7.2), one pass | about 3 min plus loads |
| Quick | acts 2 and 3 | about 1 min plus loads |
| Lab | all acts, each deterministic segment twice, per-pass GPU times in one extra segment | long: warned |
| Image quality | deterministic acts, still views and bursts (lab mode) | depends on acts |

**Score** (proposal, to confirm in B7; the per-act diagnosis of § 7.6 matters more than the score): 100 × the geometric mean of the average rendered FPS of the measured,
uncapped segments, rounded. It is always shown with the settings and the system it was obtained with, and with its
run-to-run noise. Skipped and capped segments do not count, and the screen says so.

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

### B3. Menu row and the overlay (done with deviations, 2026-12-08)

- Done and seen in game: the **Benchmark** row in the NAMS options; Ctrl+F10; the overlay drawn through the
  FidelityFX UI surface (not warped on generated frames); progress HUD; start confirmation; results screen (Summary,
  Frame times, History, Details) with keyboard; no input leak on the title screen; a Quick run started from the
  overlay, from the title screen and from the player's game, completed with its results.
- Not verified: Esc aborting a run, mouse and gamepad in the results screen.
- Deviations: one menu row instead of five; FidelityFX UI resource instead of `presentCallback`; only the start
  confirmation exists.

### B4. Prototype: one act, end to end, with no preparation (research)

- Direct load of one place (§ 8.2), from the title screen and from gameplay.
- Imposed camera on that place (§ 9.5), game HUD hidden (§ 8.4).
- Sensors (§ 9.7), title card, fades.
- Per-act diagnostics of § 7.6 on that act: GPU or CPU bound, FSR cost, stutters with cause hints, video memory.
- ✅ In game (permission): from the options row, the act loads by itself, plays a camera path, shows the sensors and
  ends on the results screen; 3 runs within 2 %; saves and settings identical afterwards; **the user says it has
  the effect they want**. If direct load fails after two approaches: stop and ask (§ 0.5), with the fallback save
  as the proposed option.

- Revision 3 (2026-12-08), to see in game: the two plain buttons; the results page with real data; the curtain gone
  as soon as the game shows a picture; the flight act played; the rectangle of the flooded city gone (cause found
  offline: lit mist particles `9de3139f2f3c4f15` read the fog at full-screen positions); the cause of each stutter in
  the results, and a second pass over the city ruins in the same run (§ 7.6).

### B5. All acts without fights

- Acts 1 to 5 (§ 7.2): flight, ruins, crowd, alone, water or forest; choreographies (jumps, glide, run).
- Transitions, total duration about 3 minutes plus loads; skipped acts reported.
- ✅ The show runs 3 times in a row; deterministic acts within 2 %; the user approves the sequence.

### B6. Scripted battle and boss

- Act 6: enemy wave and boss, 2B's choreography, survival and time limit (§ 7.4).
- ✅ The battle runs 5 times without 2B dying or the act blocking; its spread is shown; the user approves it.

### B7. Score, results and A/B

- Score (§ 12), sensors over time in the results, comparison with earlier runs, live A/B (FSR 4 vs 3.1).
- ✅ The user starts the show from the options on their own and reads the results in game.

### B8. Lab mode

- `nierbench.py run / compare / report`, PresentMon alignment, interleaved repeats, bootstrap.
- ✅ 2 configurations × 3 runs complete; an A/A test gives "no measurable difference"; FSR off vs FSR Quality is
  detected.

### B9. Image quality and polish

- Captures, FLIP / SSIM / PSNR, flicker, ghosting, sharpness (former B6); README section with screenshots;
  reinstall after a YP launcher update.
- ✅ The consistency checks of the former B6; the user follows the README alone.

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
| No direct load function found | fast travel replay, then fallback saves made once by the developer (§ 8.2, § 7.5) |
| A memory write or game call destabilises the game | found by content, re-checked, disabled at the first doubt, first use tested with permission (§ 8.4) |
| 2B dies or a fight blocks | health kept full, time limit, act skipped with a reason (§ 7.4) |
| Scripted events capped at 60 FPS | capped segments marked and excluded from the score (§ 7.2) |
| Sensors missing on a machine | hidden and listed, never invented (§ 9.7) |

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
