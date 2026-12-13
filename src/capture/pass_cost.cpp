#include "capture/pass_cost.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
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

#include "capture/pass_swap.h"
#include "diag/file_watch.h"
#include "diag/log.h"

namespace capture::pass_cost {
namespace {

std::shared_mutex g_mutex;
std::unordered_map<const void*, uint64_t> g_prints;
std::unordered_set<const void*> g_skipped;
// Vrai pendant toute la mesure, fenêtres témoins comprises : la recherche coûte alors pareil partout.
std::atomic<bool> g_running{false};
std::atomic<bool> g_trimming{false}, g_trimming_view{false}, g_lean{false}, g_hidden{false},
    g_once{false};  // demandés par l'élément en cours
std::atomic<bool> g_any_view{false}, g_any_lean{false};                      // par un élément de la mesure

// Condition sur les dessins des ombres ; cascades = 0 : aucun dessin visé.
struct Filter {
    unsigned cascades = 0;  // un bit par cascade
    uint64_t least = 0, below = UINT64_MAX;
    bool point = false;
};
Filter g_filter;  // sous g_mutex

// Dessins des ombres pendant les fenêtres témoins, par cascade et par taille.
constexpr uint64_t kSizes[] = {300, 1500, 6000, 24000, UINT64_MAX};
constexpr size_t kSizeCount = sizeof(kSizes) / sizeof(kSizes[0]);
struct Tally {
    std::atomic<uint64_t> draws{0}, indices{0};
};
Tally g_tally[4][kSizeCount];
std::atomic<bool> g_counting{false};

struct List {
    float size = 0;  // côté de la texture des cascades, 0 : autre cible
    D3D12_VIEWPORT viewport{};
    D3D12_RECT scissor{};
    bool has_scissor = false;
};
thread_local std::unordered_map<const void*, List> t_lists;

struct Item {
    std::string name;
    Filter filter;
    bool trim = false, view = false, lean = false, hidden = false, once = false;
    std::vector<std::string> prefixes;
    std::vector<pass_swap::Order> swaps;
    std::vector<double> costs;  // ms, un par tour
};

struct Run {
    double window = 0.6, settle = 0.3;
    int rounds = 5;
    uint64_t counted_frames = 0;  // images des fenêtres témoins
    std::vector<Item> items;
    bool waiting = false;       // pipelines de remplacement en préparation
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
    if (item && !item->swaps.empty()) {
        pass_swap::use(static_cast<size_t>(item - g_run->items.data()));
    } else {
        pass_swap::none();
    }
    const std::unique_lock lock(g_mutex);
    g_skipped.clear();
    g_filter = item ? item->filter : Filter{};
    g_counting = item == nullptr;
    g_trimming = item && item->trim;
    g_trimming_view = item && item->view;
    g_lean = item && item->lean;
    g_hidden = item && item->hidden;
    g_once = item && item->once;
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
        bool shadows = false;
        while (words >> word) {
            if (word[0] != '@') {
                const size_t equal = word.find('=');
                if (equal == std::string::npos) {
                    item.prefixes.push_back(word);
                } else {
                    item.swaps.push_back({word.substr(0, equal), word.substr(equal + 1)});
                }
                continue;
            }
            if (word == "@trim") {
                item.trim = true;
                continue;
            }
            if (word == "@view") {
                item.view = true;
                continue;
            }
            if (word == "@hidden") {
                item.hidden = true;
                continue;
            }
            if (word == "@once") {
                item.once = true;
                continue;
            }
            if (word == "@lean") {
                item.lean = true;
                continue;
            }
            shadows = true;
            if (word == "@point") {
                item.filter.point = true;
            } else if (word.size() == 3 && word[1] == 'c' && word[2] >= '0' && word[2] <= '3') {
                item.filter.cascades |= 1u << (word[2] - '0');
            } else if (word.compare(0, 3, "@lt") == 0) {
                item.filter.below = std::strtoull(word.c_str() + 3, nullptr, 10);
            } else if (word.compare(0, 3, "@ge") == 0) {
                item.filter.least = std::strtoull(word.c_str() + 3, nullptr, 10);
            }
        }
        if (shadows && item.filter.cascades == 0) item.filter.cascades = 0xF;
        run->items.push_back(std::move(item));
    }
    g_any_view = std::any_of(run->items.begin(), run->items.end(), [](const Item& item) { return item.view; });
    g_any_lean = std::any_of(run->items.begin(), run->items.end(), [](const Item& item) { return item.lean; });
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
    const double frames = static_cast<double>((std::max<uint64_t>)(1, run.counted_frames));
    for (size_t c = 0; c < 4; ++c) {
        out << "cascade " << c << " draws/indices per frame";
        for (size_t s = 0; s < kSizeCount; ++s) {
            out << "  " << static_cast<double>(g_tally[c][s].draws.exchange(0)) / frames << "/"
                << static_cast<double>(g_tally[c][s].indices.exchange(0)) / frames;
        }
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

bool running() { return g_running.load(std::memory_order_relaxed); }
Trims trims() { return {g_trimming, g_trimming_view, g_lean, g_hidden, g_once, g_any_view, g_any_lean}; }

void on_targets(const void* list, ID3D12Resource* color, ID3D12Resource* depth) {
    List& state = t_lists[list];
    state.size = 0;
    if (!color || !depth) return;
    const D3D12_RESOURCE_DESC desc = color->GetDesc();
    if (desc.Format == DXGI_FORMAT_R32_FLOAT && desc.Width == desc.Height && desc.Width >= 2048 &&
        depth->GetDesc().Format == DXGI_FORMAT_R32_TYPELESS) {
        state.size = static_cast<float>(desc.Width);
    }
}

void on_viewport(const void* list, const D3D12_VIEWPORT& viewport) { t_lists[list].viewport = viewport; }

void on_scissor(const void* list, const D3D12_RECT& rect) {
    List& state = t_lists[list];
    state.scissor = rect;
    state.has_scissor = true;
}

void on_list_reset(const void* list) { t_lists.erase(list); }

Shadow shadow_draw(const void* list, uint64_t indices, D3D12_RECT& rect) {
    const auto found = t_lists.find(list);
    if (found == t_lists.end() || found->second.size == 0) return Shadow::Draw;
    const List& state = found->second;
    const float half = state.size / 2;
    if (state.viewport.Width != half || state.viewport.Height != half) return Shadow::Draw;
    const unsigned cascade = (state.viewport.TopLeftX >= half ? 1u : 0u) + (state.viewport.TopLeftY >= half ? 2u : 0u);
    if (g_counting.load(std::memory_order_relaxed)) {
        size_t size = 0;
        while (indices >= kSizes[size] && size + 1 < kSizeCount) ++size;
        g_tally[cascade][size].draws.fetch_add(1, std::memory_order_relaxed);
        g_tally[cascade][size].indices.fetch_add(indices, std::memory_order_relaxed);
    }
    const std::shared_lock lock(g_mutex);
    if (!(g_filter.cascades & (1u << cascade)) || indices < g_filter.least || indices >= g_filter.below) {
        return Shadow::Draw;
    }
    if (!g_filter.point) return Shadow::Skip;
    if (!state.has_scissor) return Shadow::Draw;
    rect = state.scissor;
    return Shadow::Point;
}

void on_present() {
    if (!g_run) {
        static unsigned frames = 0;
        if (++frames % 30 != 0 || !diag::file_watch::exists(folder() + L"passcost.txt")) return;
        g_run = read_request();
        DeleteFileW((folder() + L"passcost.txt").c_str());
        if (!g_run) return;
        diag::log("coût des passes : mesure de %zu éléments, %d tours", g_run->items.size(), g_run->rounds);
        std::vector<std::vector<pass_swap::Order>> sets;
        for (const Item& item : g_run->items) {
            sets.push_back(item.swaps);
            g_run->waiting = g_run->waiting || !item.swaps.empty();
        }
        if (g_run->waiting) pass_swap::prepare(std::move(sets));
        choose(nullptr);
        if (g_run->waiting) return;
        g_running = true;
        g_run->entered = g_run->last = now();
        return;
    }
    Run& run = *g_run;
    const double time = now();
    if (run.waiting) {
        if (!pass_swap::ready()) return;
        run.waiting = false;
        g_running = true;
        run.entered = run.last = time;
        return;
    }
    const double since = time - run.entered;
    if (run.step % 2 == 0) ++run.counted_frames;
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
        g_counting = false;
        finish(run);
        g_run.reset();
        return;
    }
    choose(run.step % 2 ? &run.items[(run.step / 2) % run.items.size()] : nullptr);
}

}  // namespace capture::pass_cost
