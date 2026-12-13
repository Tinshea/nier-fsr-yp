# To run in the game

Everything written but never run in the game, and the questions only the game can answer. One line leaves this list when
its result is in `b4.md`. Each launch, and each install, needs its own OK. Request files go in `nier_fsr_bench\`.
Setting to use: FSR off, frame generation on, 2560x1440. Always compare with the same build, option off.

## Ready (code written, tested on the software adapter only)

1. **Idle time of the card.** First, because the answer decides where to look next. At each of the three usual places
   (city ruins, park, desert camp), standing still: `gaps.txt` holding `600`, wait for `gaps_result.csv`, copy it, then
   `python -I tools/bench/gpu_gaps.py gaps_result.csv`. Same thing with frame generation off. Check in the log that few
   submissions are "not measured", and that the frame rate does not fall while it measures.
2. **Lean meshes: done** (`b4_s70`, +2.2 % over the show). On by default since
   2026-12-13, at the user's request. Left: a normal play session, ruins and desert, looking for holes or flicker.
3. (done, see 2)
4. **Lean meshes, processor.** Cost of the hooks with `lean` and `nolean`, in the park and above the sea.
5. **Hidden objects: done, stays off** (`b4_s71`): no visible object skipped in 3.6 million, but -1.4 % over the show, -5 % at
   the park and with Eve.
6. (done, see 5)
7. **Frame generation prepared smaller: done** (`b4_s68`, +9 to +15 %; the user accepted the picture on 2026-12-13, no
   play session logged). Now the
   setting "Fast Frame Generation", on by default; the flag is gone.
8. **Motion blur and transparent draws.** One `passcost.txt` line for `4b724da8` (blur, should now be about 0) and one for
   `c9f0260b d86b4a2a 721e4f4a b2144b07` (effects), FSR off, in a place with smoke or fire.
9. **Small hitches.** Keep AMD's metrics overlay off in every trial (`b4_s72`). Useless clearing of memory left out: 15 hitches per
   show become 1 (`b4_s75`). "Smoother Map Loading", on by default (user's decision). Next: a play session seen in the log.
10. **Asynchronous frame generation: done, stays off** (`b4_s68`: no gain, more slow frames).
11. **Two settings of `lodmod.toml`, cost only.** `disable_manual_culling` false, and `lod_multiplier` 1.0 then 2.0, against the user's file.
    They need a restart: one launch each, two shows per launch, the file put back byte for byte. With screenshots, since the
    picture changes. The user decides afterwards.
12. **Empty controller slots asked once a second.** Written (`hooks/pad_poll`), installed, off by default. Trial ready: `b4_s81`, two launches, six
    shows.
13. **Shadows written once.** Done: `b4_s77`, +2.9 % over the show, never cut. Left: transparent surfaces looked at in play, and the log of
    real sessions read for "ouverte à une lecture de plus" and "COUPÉ".
14. **Our hooks' processor cost.** Done (`b4_s79`): a quarter less in game, +1.2 % in the park, nothing sure elsewhere. The limit
    is elsewhere (`b4_s80`): main thread, then scene thread. Leads, simplest first: empty controller slots asked once a second, NAMS's
    resource table, NAMS's command queue (count the calls in game first), the file NAMS opens.

## Jumps and motion steps (`hooks/time_step`, written, agreed on 2026-12-13, never run in the game)

- **Air speed at high frame rate** ("60 FPS Jump Control", `air on` in `nier_fsr_bench\timestep.txt`). First check the log ("air controls corrected"). Then the same
  recorded jump at 60 FPS and uncapped, with and without the fix; the three distances are compared. See `b4.md`, "What the engine does with time".
- **Even motion step** ("Even Motion Steps", `step on`). Check: "written over by another" must be 0 in the log, cutscenes with sound stay in step, then the user's eye on a slow camera turn.

- **Remembered button presses** ("60 FPS Button Memory", `press on`; agreed on 2026-12-13, never run in the game). Kept 20 frames instead of a fixed time (`b4.md`, "Other code that
  counts frames"). First measure, read only and option off, with the user pressing buttons: how long a press is really kept. Then option on: the log must show about one countdown per
  frame and player, and 60 ticks a second. Watch for an action that comes twice after one press.

## Skip repeated commands: first run (needs a launch approval)

Written, Off by default (`b4.md`, "Repeated commands left out of NAMS's queue"). First "check" in `nier_fsr_bench\statefilter.txt` through all acts: "different" must stay
0 in the log. Then "on" against "off", alternated, park and Eve. Expected at most 2 %: with runs that differ by more than that, several pairs are needed.

## Open questions

- Roller coaster of the park: 2B and the car blurred by frame generation (fix written, not seen in the game; unknown for the car), rail shadows flickering (cause
  open; first test: "Half-Rate Distant Shadows" off).
- 2B shakes with FSR on. Likely cause found by reading: the skin light pass did not get FSR's shift (end of `b4.md`). Fix
  written, not seen in the game.
- The blue screen of `b4_s62` and the two freezes in the park (`b4_s51`, `b4_s54`): nothing to run on purpose, read the
  dump if one comes back. After a blue screen, turn "Skip Unseen Shadow Objects" off first.
- README figures against the game without FSR.
