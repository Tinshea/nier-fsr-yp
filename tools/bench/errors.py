"""Stop codes of the benchmark (SPEC_BENCH.md, appendix A). Stops are explicit codes, never words found in logs."""

E_SAFETY_MISMATCH = "E_SAFETY_MISMATCH"
E_GAME_RUNNING = "E_GAME_RUNNING"
E_STEAM_NOT_RUNNING = "E_STEAM_NOT_RUNNING"
E_FOCUS_LOST = "E_FOCUS_LOST"
E_USER_INPUT = "E_USER_INPUT"
E_WRONG_SPAWN = "E_WRONG_SPAWN"
E_LOAD_TIMEOUT = "E_LOAD_TIMEOUT"
E_UNEXPECTED_SCREEN = "E_UNEXPECTED_SCREEN"
E_SCENE_SAVE_HASH = "E_SCENE_SAVE_HASH"
E_PRESENTMON = "E_PRESENTMON"
E_CONFIG_KEY = "E_CONFIG_KEY"
E_GAME_EXITED = "E_GAME_EXITED"
E_FROZEN = "E_FROZEN"
# Development command file (B1).
E_ABORTED = "E_ABORTED"  # abort command
E_BUSY = "E_BUSY"  # a segment is already running
E_RESULTS_WRITE = "E_RESULTS_WRITE"  # the results file could not be written
# B2 (controller): stop codes added to SPEC_BENCH.md appendix A.
E_SCENE_FILE = "E_SCENE_FILE"  # a preset or scene file is missing or invalid
E_WALK_TIMEOUT = "E_WALK_TIMEOUT"  # walk_to did not reach its target in time
E_SLOT_CURSOR = "E_SLOT_CURSOR"  # a save was loaded by hand in this game session: restart the game first
# Lab mode only: the environment is not ready (doctor, preflight).
E_PATHS = "E_PATHS"
E_DISK_SPACE = "E_DISK_SPACE"
E_LEFTOVER_FLAG = "E_LEFTOVER_FLAG"
E_PLUGIN_MISMATCH = "E_PLUGIN_MISMATCH"
E_PENDING_RESTORE = "E_PENDING_RESTORE"


class BenchError(Exception):
    """A stop with its code. `details` is a list of plain strings for the report."""

    def __init__(self, code: str, message: str, details=None):
        super().__init__(f"{code}: {message}")
        self.code = code
        self.message = message
        self.details = list(details or [])
