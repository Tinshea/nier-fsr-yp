# To run in the game

Everything written but never run in the game, and the questions only the game can answer. One line leaves this list when
its result is in `b4.md`. Each launch, and each install, needs its own OK. Request files go in `nier_fsr_bench\`.
Setting to use: FSR off, frame generation on, 2560x1440. Always compare with the same build, option off.

## Ready (code written, tested on the software adapter only)

1. **Idle time of the card.** First, because the answer decides where to look next. At each of the three usual places
   (city ruins, park, desert camp), standing still: `gaps.txt` holding `600`, wait for `gaps_result.csv`, copy it, then
   `python -I tools/bench/gpu_gaps.py gaps_result.csv`. Same thing with frame generation off. Check in the log that few
   submissions are "not measured", and that the frame rate does not fall while it measures.
2. **Lean meshes, picture.** `shadowtrim.txt` holding `lean`, then `nolean`, standing still: no difference to see in the
   shadows nor on the scenery. **Look for small holes or flicker on the scenery**: the scene only accepts the exact depth of
   the pre-pass. Walk, load another area, come back. Log: number ready, refused, video memory, and never
   "tri coupé".
3. **Lean meshes, gain.** `passcost.txt` with a `@lean` line, at the three places, two runs each. Expected 0.1 to 0.3 ms.
   If the runs disagree or the gain is under 0.05 ms: leave it off and write it down.
4. **Lean meshes, processor.** Cost of the hooks with `lean` and `nolean`, and one whole benchmark show of each.
5. **Hidden objects, safety and picture.** `hiddenskip.txt` holding `on`, then `off`: nothing may disappear or flicker,
   standing still, in a fast flight, at a camera cut, in a fight. Log, every 1500 frames: about 140 conditional draws a
   frame expected; "sans réponse" and "en double" must stay small. Also once with FSR Quality on.
6. **Hidden objects, gain.** `passcost.txt` with a `@hidden` line, three places, two runs. Expected 0.1 to 0.2 ms. Then one
   line with `@trim @lean @hidden` against `@trim` alone, to see whether the gains add up.
7. **Frame generation prepared smaller: picture only.** Gain measured in `b4_s68`: +9 to +15 %. `nier_fsr_fgcoarse.flag`
   put and removed live, FSR off; `nier_fsr_fgonly.flag` shows the generated frames alone. Look at thin edges and at 2B
   while turning. The user judges.
8. **Motion blur and transparent draws.** One `passcost.txt` line for `4b724da8` (blur, should now be about 0) and one for
   `c9f0260b d86b4a2a 721e4f4a b2144b07` (effects), FSR off, in a place with smoke or fire.
9. **Small hitches.** `nier_fsr_bench/hitches.flag` before the launch, one show, then read `stalls.txt` at the spots listed
   in b4.md (12.7, 19.4, 23.4, 46.1 s in the ruins; 12.1 s in the park). Not a frame rate reference. The same run checks
   the log line "warm-up ... longer" in the ruins.
10. **Asynchronous frame generation: done, stays off** (`b4_s68`: no gain, more slow frames).

## Open questions

- 2B shakes with FSR on. Cause not found.
- The blue screen of `b4_s62` and the two freezes in the park (`b4_s51`, `b4_s54`): nothing to run on purpose, read the
  dump if one comes back. After a blue screen, turn "Skip Unseen Shadow Objects" off first.
- README figures against the game without FSR.
