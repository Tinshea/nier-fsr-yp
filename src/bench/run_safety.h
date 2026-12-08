// Safety cycle of an in-game run (SPEC_BENCH.md § 6.3), extended in B2: besides the dedicated slot and nier_fsr.json,
// every file of the saves folder is copied and checked, so a save made by mistake (a menu key landing on "Save")
// would be detected and undone.
//
// begin(): copies the files into the backup folder, writes PENDING_RESTORE.json (paths and SHA-256) last.
// restore(): puts back every file whose hash changed (the dedicated slot is expected to change: it holds the scene
// save during the run), checks the hashes, then deletes the marker. Called at the end of a run and, if the game
// crashed, at the next start (recover()).
// A file created during the run in the saves folder is moved into the backup's extra\ folder, never deleted.
#pragma once

#include <string>
#include <vector>

namespace bench::run_safety {

struct Plan {
    std::wstring saves_dir;      // Documents\My Games\NieR_Automata
    std::wstring dedicated;      // file name of the dedicated slot, e.g. SlotData_2.dat
    std::wstring settings_file;  // nier_fsr.json (may not exist)
    std::wstring backup_dir;     // nier_fsr_bench\run_backup (emptied first)
    std::wstring marker;         // nier_fsr_bench\PENDING_RESTORE.json
};

bool begin(const Plan& plan, std::string& error);

struct Report {
    std::vector<std::string> restored;    // files put back (the dedicated slot, normally)
    std::vector<std::string> unexpected;  // files that should not have changed: E_SAFETY_MISMATCH
    std::vector<std::string> moved;       // files created during the run, moved aside
};

// False: a file could not be restored or still differs (`error` says which); the marker is then kept.
bool restore(const std::wstring& marker, Report& report, std::string& error);

bool pending(const std::wstring& marker);

}  // namespace bench::run_safety
