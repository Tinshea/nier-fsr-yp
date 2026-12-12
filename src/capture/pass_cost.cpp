#include "capture/pass_cost.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <fstream>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "diag/file_watch.h"
#include "diag/log.h"

namespace capture::pass_cost {
namespace {

std::shared_mutex g_mutex;
std::unordered_map<const void*, uint64_t> g_prints;
std::unordered_set<const void*> g_skipped;
// Vrai pendant toute la mesure, fenêtres témoins comprises : la recherche coûte alors pareil partout.
std::atomic<bool> g_running{false};

struct Item {
    std::string name;
    std::vector<std::string> prefixes;
    std::vector<double> costs;  // ms, un par tour
};

struct Run {
    double window = 0.6, settle = 0.3;
    int rounds = 5;
    std::vector<Item> items;
    size_t step = 0;            // pair : témoin, impair : élément step / 2
    double entered = 0;         // début de la fenêtre courante (s)
    double last = 0;            // image précédente
    std::vector<double> times;  // durées des images comptées (ms)
    std::vector<double> means;  // une par fenêtre finie
};
std::unique_ptr<Run> g_run;  // fil d'affichage seulement

double now() {
    LARGE_INTEGER ticks, frequency;
    QueryPerformanceCounter(&ticks);
    QueryPerformanceFrequency(&frequency);
    return static_cast<double>(ticks.QuadPart) / static_cast<double>(frequency.QuadPart);
}

std::wstring folder() { return diag::directory() + L"nier_fsr_bench\\"; }

// Moyenne sans les 5 % les plus lentes : une image isolée ne doit pas peser sur une fenêtre courte.
double trimmed_mean(std::vector<double>& times) {
    if (times.empty()) return 0;
    std::sort(times.begin(), times.end());
    const size_t count = (std::max<size_t>)(1, times.size() * 95 / 100);
    double sum = 0;
    for (size_t i = 0; i < count; ++i) sum += times[i];
    return sum / static_cast<double>(count);
}

void choose(const Item* item) {
    char text[17];
    const std::unique_lock lock(g_mutex);
    g_skipped.clear();
    if (!item) return;
    for (const auto& [pipeline, print] : g_prints) {
        std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(print));
        for (const std::string& prefix : item->prefixes) {
            if (std::string(text).compare(0, prefix.size(), prefix) == 0) g_skipped.insert(pipeline);
        }
    }
}

std::unique_ptr<Run> read_request() {
    std::ifstream file(folder() + L"passcost.txt");
    auto run = std::make_unique<Run>();
    std::string line;
    if (!std::getline(file, line)) return nullptr;
    std::istringstream head(line);
    if (!(head >> run->window >> run->settle >> run->rounds) || run->window <= 0 || run->rounds <= 0) return nullptr;
    while (std::getline(file, line)) {
        std::istringstream words(line);
        Item item;
        std::string word;
        if (!(words >> item.name)) continue;
        while (words >> word) item.prefixes.push_back(word);
        run->items.push_back(std::move(item));
    }
    return run->items.empty() ? nullptr : std::move(run);
}

double median(std::vector<double> values) {
    std::sort(values.begin(), values.end());
    const size_t n = values.size();
    return n == 0 ? 0 : n % 2 ? values[n / 2] : (values[n / 2 - 1] + values[n / 2]) / 2;
}

void finish(Run& run) {
    std::vector<double> baselines;
    for (size_t i = 0; i < run.means.size(); i += 2) baselines.push_back(run.means[i]);
    for (size_t i = 1; i + 1 < run.means.size(); i += 2) {
        run.items[(i / 2) % run.items.size()].costs.push_back((run.means[i - 1] + run.means[i + 1]) / 2 - run.means[i]);
    }
    std::ostringstream out;
    out << "run frame_ms " << median(baselines) << " min " << *std::min_element(baselines.begin(), baselines.end())
        << " max " << *std::max_element(baselines.begin(), baselines.end()) << " rounds " << run.rounds << "\n";
    for (const Item& item : run.items) {
        out << item.name << " " << median(item.costs);
        for (const double cost : item.costs) out << " " << cost;
        out << "\n";
    }
    // Écrit par un fil à part : le fil d'affichage ne touche pas au disque.
    std::thread([text = out.str(), path = folder() + L"passcost_result.txt"] {
        std::ofstream(path, std::ios::app) << text << "end\n";
    }).detach();
    diag::log("coût des passes : mesure finie, %zu éléments", run.items.size());
}

}  // namespace

void on_pipeline(const void* pipeline, uint64_t print) {
    if (!pipeline) return;
    const std::unique_lock lock(g_mutex);
    g_skipped.erase(pipeline);
    if (print) {
        g_prints[pipeline] = print;
    } else {
        g_prints.erase(pipeline);
    }
}

bool skip(const void* pipeline) {
    if (!g_running.load(std::memory_order_relaxed) || !pipeline) return false;
    const std::shared_lock lock(g_mutex);
    return g_skipped.count(pipeline) != 0;
}

void on_present() {
    if (!g_run) {
        static unsigned frames = 0;
        if (++frames % 30 != 0 || !diag::file_watch::exists(folder() + L"passcost.txt")) return;
        g_run = read_request();
        DeleteFileW((folder() + L"passcost.txt").c_str());
        if (!g_run) return;
        diag::log("coût des passes : mesure de %zu éléments, %d tours", g_run->items.size(), g_run->rounds);
        choose(nullptr);
        g_running = true;
        g_run->entered = g_run->last = now();
        return;
    }
    Run& run = *g_run;
    const double time = now();
    const double since = time - run.entered;
    if (since > run.settle) run.times.push_back((time - run.last) * 1000);
    run.last = time;
    if (since < run.settle + run.window) return;
    run.means.push_back(trimmed_mean(run.times));
    run.times.clear();
    ++run.step;
    run.entered = time;
    // Témoin, élément, témoin, ..., et un témoin à la fin.
    if (run.step > 2 * run.items.size() * static_cast<size_t>(run.rounds)) {
        g_running = false;
        choose(nullptr);
        finish(run);
        g_run.reset();
        return;
    }
    choose(run.step % 2 ? &run.items[(run.step / 2) % run.items.size()] : nullptr);
}

}  // namespace capture::pass_cost
