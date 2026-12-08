# Benchmark presets

One TOML file per preset (`<id>.toml`): `id`, `title` and `scenes`, a list of scene ids from `bench/scenes/`.
`install.ps1` copies this folder to `plugins/nier_fsr_bench/presets/`. A run is started with
`{"command": "run", "run_id": "<id>", "preset": "<preset>"}` in `plugins/nier_fsr_bench/command.json`.
