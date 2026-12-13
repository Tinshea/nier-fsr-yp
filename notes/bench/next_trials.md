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
9. **Small hitches.** Keep AMD's metrics overlay off in every trial (`b4_s72`). The others are a useless clearing of memory when a
   file of the map is loaded (`b4_s73`). Next: skip it for the large blocks of the file loader, checking mode first. Writes one
   pointer in the memory of `NAMS.exe`: needs the user's agreement (spec 8.4).
10. **Asynchronous frame generation: done, stays off** (`b4_s68`: no gain, more slow frames).

## Open questions

- 2B shakes with FSR on. Cause not found.
- The blue screen of `b4_s62` and the two freezes in the park (`b4_s51`, `b4_s54`): nothing to run on purpose, read the
  dump if one comes back. After a blue screen, turn "Skip Unseen Shadow Objects" off first.
- README figures against the game without FSR.
