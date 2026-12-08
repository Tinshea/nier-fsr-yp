# Benchmark module (`src/bench/`)

In-game benchmark of `nier_fsr.dll`, specified in `SPEC_BENCH.md`. Built by default (`-DNIER_FSR_BENCH=OFF` to
leave it out). Third-party sources: `python -I tools/fetch_bench_deps.py` (Dear ImGui, Noto Sans).

| Files | Phase | Role |
|---|---|---|
| `stats`, `json`, `results`, `gpu_timer`, `system_info`, `metrics` | B1 | measurements, results files, command file (`notes/bench/b1.md`) |
| `game_state`, `screen`, `toml`, `scene`, `driver`, `run_safety`, `controller` | B2 | game states, scene and preset files, input, safety cycle, runs (`notes/bench/b2.md`) |

Still planned (SPEC_BENCH.md § 4-5): `overlay`, `capture`. New files here are commented in English.

The font (Noto Sans, SIL Open Font License 1.1) is embedded in the DLL from phase B3; its licence
(`third_party/noto-sans/OFL.txt`) is installed next to the plugin with it.
