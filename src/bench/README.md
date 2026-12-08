# Benchmark module (`src/bench/`)

In-game benchmark of `nier_fsr.dll`, specified in `SPEC_BENCH.md`. Built only with `-DNIER_FSR_BENCH=ON` until
phase B1 is accepted. Third-party sources: `python -I tools/fetch_bench_deps.py` (Dear ImGui, Noto Sans).

Planned files (SPEC_BENCH.md § 4-5): `controller`, `game_state`, `driver`, `metrics`, `overlay`, `input_guard`,
`results`, `capture`, `scenes`. New files here are commented in English.

The font (Noto Sans, SIL Open Font License 1.1) is embedded in the DLL from phase B3; its licence
(`third_party/noto-sans/OFL.txt`) is installed next to the plugin with it.
