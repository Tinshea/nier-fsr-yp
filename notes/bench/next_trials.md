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
   shadows nor on the scenery. Walk, load another area, come back. Log: number ready, refused, video memory, and never
   "tri coupé".
3. **Lean meshes, gain.** `passcost.txt` with a `@lean` line, at the three places, two runs each. Expected 0.1 to 0.3 ms.
   If the runs disagree or the gain is under 0.05 ms: leave it off and write it down.
4. **Lean meshes, processor.** Cost of the hooks with `lean` and `nolean`, and one whole benchmark show of each.

## Open questions

- 2B shakes with FSR on. Cause not found.
- The blue screen of `b4_s62` and the two freezes in the park (`b4_s51`, `b4_s54`): nothing to run on purpose, read the
  dump if one comes back. After a blue screen, turn "Skip Unseen Shadow Objects" off first.
- README figures against the game without FSR.
