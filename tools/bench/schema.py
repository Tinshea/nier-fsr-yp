"""Results file schema, version 1 (SPEC_BENCH.md § 9.4). Same schema as src/bench/results.cpp.

    python -I tools/bench/schema.py <results.json> [...]   checks files, exit code 1 on any problem
"""
from __future__ import annotations

import json
import pathlib
import sys

SCHEMA_VERSION = 1
NUM = (int, float)
OPT_NUM = (int, float, type(None))

TOP = {"schema_version": int, "run_id": str, "mode": str, "preset": str, "started": str, "system": dict,
       "settings": dict, "scenes": list, "safety": (dict, type(None)), "aborted": (dict, type(None))}
SYSTEM = {k: str for k in ("gpu", "driver", "display", "game_bin_sha256", "nier_fsr_sha256", "nams_version",
                           "plugin_version", "os")}
NIER_FSR = {"fsr": bool, "upscaler": str, "mode": str, "sharpness": int, "frame_generation": bool,
            "reactive_mask": bool, "object_velocity": bool}
NIER_FSR_LATER = ("fast_frame_generation", "lean_meshes", "smooth_loading", "shadow_once", "empty_pads",
                  "jump_control", "even_steps", "skip_repeats", "press_memory")  # absent from older files
DIST = {"mean": NUM, "median": NUM, "stddev": NUM, "p99": NUM, "p999": NUM, "max": NUM, "count": int}
SEGMENT = {"name": str, "variant": str, "seconds": NUM, "warmup_seconds": NUM, "frames_rendered": int,
           "frames_warmup": int, "frames_displayed": int, "fps_rendered": dict, "fps_displayed": dict,
           "frame_ms": dict, "stutters": int, "stutters_per_min": NUM, "pacing": dict, "gpu_ms": (dict, type(None)),
           "fsr_cost_ms": OPT_NUM, "vram_mb": dict, "process_private_peak_mb": OPT_NUM, "cpu_threads": list,
           "uncap": str, "waited_uncap_s": NUM, "flags": list, "frame_times_ms": list, "gpu_times_ms": list}
# Added later: absent from older files, null where the driver reports nothing.
SENSORS = ("gpu_temp_c", "gpu_core_mhz", "gpu_memory_mhz", "gpu_power_percent", "cpu_percent")
FLAGS = {"long_frame", "shader_compilation_suspected", "too_short", "no_gpu_time"}
UNCAP = {"detected", "timeout", "not_waited"}
MODES = {"off", "native", "quality", "balanced", "performance", "ultra"}


def _check(obj, spec: dict, where: str, problems: list[str], exact: bool = True, optional=()) -> None:
    if not isinstance(obj, dict):
        problems.append(f"{where}: not an object")
        return
    for key, types in spec.items():
        if key not in obj:
            problems.append(f"{where}.{key}: missing")
        elif isinstance(obj[key], bool) and bool not in (types if isinstance(types, tuple) else (types,)):
            problems.append(f"{where}.{key}: boolean where {types} expected")
        elif not isinstance(obj[key], types):
            problems.append(f"{where}.{key}: {type(obj[key]).__name__}, expected {types}")
    if exact:
        for key in obj:
            if key not in spec and key not in optional:
                problems.append(f"{where}.{key}: unknown key")


def validate(run: dict) -> list[str]:
    """Problems found (empty list: valid)."""
    problems: list[str] = []
    _check(run, TOP, "run", problems)
    if problems:
        return problems
    if run["schema_version"] != SCHEMA_VERSION:
        problems.append(f"run.schema_version: {run['schema_version']}, expected {SCHEMA_VERSION}")
    if run["mode"] not in ("in_game", "lab"):
        problems.append(f"run.mode: {run['mode']!r}")
    _check(run["system"], SYSTEM, "system", problems, optional=("cpu", "cpu_threads", "ram_gb", "vram_total_mb"))
    settings = run["settings"]
    _check(settings, {"nier_fsr": dict, "lodmod": dict, "nier_fsr_file": (dict, type(None))}, "settings", problems)
    if isinstance(settings.get("nier_fsr"), dict):
        _check(settings["nier_fsr"], NIER_FSR, "settings.nier_fsr", problems, optional=NIER_FSR_LATER)
        if settings["nier_fsr"].get("upscaler") not in ("4", "3.1"):
            problems.append("settings.nier_fsr.upscaler: must be \"4\" or \"3.1\"")
        if settings["nier_fsr"].get("mode") not in MODES:
            problems.append("settings.nier_fsr.mode: unknown mode")
    if isinstance(settings.get("lodmod"), dict):
        _check(settings["lodmod"], {"render_scale": OPT_NUM}, "settings.lodmod", problems)
    if run["aborted"] is not None:
        _check(run["aborted"], {"code": str, "message": str}, "aborted", problems)
        if not str(run["aborted"].get("code", "")).startswith("E_"):
            problems.append("aborted.code: must be a stop code E_...")

    for i, scene in enumerate(run["scenes"]):
        where = f"scenes[{i}]"
        _check(scene, {"id": str, "spawn_error_m": OPT_NUM, "segments": list}, where, problems, optional=("load_s",))
        for j, seg in enumerate(scene.get("segments", []) if isinstance(scene, dict) else []):
            w = f"{where}.segments[{j}]"
            _check(seg, SEGMENT, w, problems, optional=("sensors", "gpu_busy_share", "sensor_series", "stutter_causes", "stutter_list",
                                                       "frame_split", "game_times_ms", "present_times_ms",
                                                       "pipeline_times_ms", "pipelines_per_frame"))
            if isinstance(seg, dict) and "sensors" in seg:
                _check(seg["sensors"], {k: OPT_NUM for k in SENSORS}, w + ".sensors", problems)
            if not isinstance(seg, dict) or any(p.startswith(w + ".") and "missing" in p for p in problems):
                continue
            _check(seg["fps_rendered"], {"mean": NUM, "p1_low": NUM, "p01_low": NUM}, w + ".fps_rendered", problems)
            _check(seg["fps_displayed"], {"mean": NUM, "source": str}, w + ".fps_displayed", problems)
            _check(seg["frame_ms"], DIST, w + ".frame_ms", problems)
            if seg["gpu_ms"] is not None:
                _check(seg["gpu_ms"], DIST, w + ".gpu_ms", problems)
            _check(seg["pacing"], {"mean_abs_diff_ms": NUM, "share_over_1_5x": NUM}, w + ".pacing", problems)
            _check(seg["vram_mb"], {"peak": OPT_NUM, "mean": OPT_NUM, "nonlocal_peak": OPT_NUM}, w + ".vram_mb",
                   problems)
            for k, t in enumerate(seg["cpu_threads"]):
                _check(t, {"id": int, "name": str, "cpu_percent": NUM}, f"{w}.cpu_threads[{k}]", problems)
            if seg["uncap"] not in UNCAP:
                problems.append(f"{w}.uncap: {seg['uncap']!r}")
            for flag in seg["flags"]:
                if flag not in FLAGS:
                    problems.append(f"{w}.flags: unknown flag {flag!r}")
            total = seg["frames_rendered"] + seg["frames_warmup"]
            if len(seg["frame_times_ms"]) != total:
                problems.append(f"{w}.frame_times_ms: {len(seg['frame_times_ms'])} values, {total} frames")
            for key in ("gpu_times_ms", "game_times_ms", "present_times_ms", "pipeline_times_ms", "pipelines_per_frame"):
                if key in seg and len(seg[key]) not in (0, total):
                    problems.append(f"{w}.{key}: {len(seg[key])} values, {total} frames")
            if not all(isinstance(x, NUM) and not isinstance(x, bool) for x in seg["frame_times_ms"]):
                problems.append(f"{w}.frame_times_ms: non-number value")
            if seg["frames_displayed"] < seg["frames_rendered"]:
                problems.append(f"{w}.frames_displayed < frames_rendered")
    return problems


def main(argv: list[str]) -> int:
    if not argv:
        print(__doc__)
        return 2
    bad = 0
    for name in argv:
        try:
            problems = validate(json.loads(pathlib.Path(name).read_text(encoding="utf-8")))
        except (OSError, ValueError) as e:
            problems = [str(e)]
        print(f"{name}: {'valid' if not problems else f'{len(problems)} problem(s)'}")
        for p in problems:
            print(f"  {p}")
        bad += bool(problems)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
