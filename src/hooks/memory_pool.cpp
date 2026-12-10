#include "hooks/memory_pool.h"

#include <windows.h>
#include <d3dcommon.h>

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

#include "diag/log.h"
#include "menu/menu.h"

namespace hooks::memory_pool {
namespace {

constexpr UINT64 kMB = 1024ull * 1024ull;
constexpr UINT64 kLargest = 32 * kMB;  // bigger resources stay committed

struct Chunk {
    ID3D12Heap* heap = nullptr;
    UINT64 size = 0;
    std::map<UINT64, UINT64> free;  // offset -> length, no two adjacent
};

// One pool per heap type (default, upload, readback) and per kind (buffers, plain textures).
struct Pool {
    D3D12_HEAP_TYPE type = D3D12_HEAP_TYPE_DEFAULT;
    bool buffers = true;
    UINT64 chunk_size = 0, cap = 0, reserved = 0;
    std::vector<std::unique_ptr<Chunk>> chunks;
};

struct Allocation {
    Chunk* chunk;
    UINT64 offset, size;
};

std::mutex g_mutex;
Pool g_pools[3][2];
bool g_pools_ready = false;
bool g_broken = false;  // a call we rely on failed: the pool stops taking resources
std::atomic<bool> g_enabled{false};
std::atomic<unsigned long long> g_placed{0}, g_heaps{0};
std::atomic<UINT64> g_used{0};

void prepare_pools() {
    const D3D12_HEAP_TYPE types[3] = {D3D12_HEAP_TYPE_DEFAULT, D3D12_HEAP_TYPE_UPLOAD, D3D12_HEAP_TYPE_READBACK};
    const UINT64 chunk[3] = {256 * kMB, 64 * kMB, 32 * kMB};
    const UINT64 cap[3] = {2048 * kMB, 512 * kMB, 128 * kMB};
    for (int t = 0; t < 3; ++t) {
        for (int k = 0; k < 2; ++k) {
            Pool& p = g_pools[t][k];
            p.type = types[t];
            p.buffers = k == 0;
            p.chunk_size = chunk[t];
            p.cap = cap[t];
        }
    }
    g_pools_ready = true;
}

UINT64 align_up(UINT64 value, UINT64 alignment) { return (value + alignment - 1) / alignment * alignment; }

bool take(Chunk& c, UINT64 size, UINT64 alignment, UINT64& offset) {
    for (auto it = c.free.begin(); it != c.free.end(); ++it) {
        const UINT64 start = align_up(it->first, alignment);
        const UINT64 end = it->first + it->second;
        if (start + size > end) continue;
        const UINT64 before = start - it->first;
        const UINT64 after = end - (start + size);
        const UINT64 range_start = it->first;
        c.free.erase(it);
        if (before) c.free[range_start] = before;
        if (after) c.free[start + size] = after;
        offset = start;
        return true;
    }
    return false;
}

void give_back(Chunk& c, UINT64 offset, UINT64 size) {
    auto next = c.free.lower_bound(offset);
    if (next != c.free.begin()) {
        auto prev = std::prev(next);
        if (prev->first + prev->second == offset) {
            offset = prev->first;
            size += prev->second;
            c.free.erase(prev);
        }
    }
    next = c.free.lower_bound(offset);
    if (next != c.free.end() && offset + size == next->first) {
        size += next->second;
        c.free.erase(next);
    }
    c.free[offset] = size;
}

// Caller holds g_mutex. Creating a heap is the slow allocation we avoid elsewhere: it happens once per chunk.
Chunk* new_chunk(ID3D12Device* device, Pool& p, const D3D12_HEAP_PROPERTIES& props) {
    if (p.reserved + p.chunk_size > p.cap) return nullptr;
    D3D12_HEAP_DESC desc{};
    desc.SizeInBytes = p.chunk_size;
    desc.Properties = props;
    desc.Properties.CreationNodeMask = 0;
    desc.Properties.VisibleNodeMask = 0;
    desc.Alignment = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
    desc.Flags = p.buffers ? D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS : D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES;
    ID3D12Heap* heap = nullptr;
    const HRESULT made = device->CreateHeap(&desc, IID_PPV_ARGS(&heap));
    if (FAILED(made)) {
        diag::log("réserve de mémoire : bloc de %llu Mo refusé (0x%08X)", p.chunk_size / kMB,
                  static_cast<unsigned>(made));
        return nullptr;
    }
    auto chunk = std::make_unique<Chunk>();
    chunk->heap = heap;
    chunk->size = p.chunk_size;
    chunk->free[0] = p.chunk_size;
    p.reserved += p.chunk_size;
    p.chunks.push_back(std::move(chunk));
    ++g_heaps;
    diag::log("réserve de mémoire : bloc %s %s de %llu Mo (%llu Mo réservés pour ce type)",
              p.type == D3D12_HEAP_TYPE_DEFAULT ? "carte" : p.type == D3D12_HEAP_TYPE_UPLOAD ? "envoi" : "lecture",
              p.buffers ? "tampons" : "textures", p.chunk_size / kMB, p.reserved / kMB);
    return p.chunks.back().get();
}

void WINAPI on_destroyed(void* data) {
    std::unique_ptr<Allocation> a(static_cast<Allocation*>(data));
    const std::lock_guard lock(g_mutex);
    give_back(*a->chunk, a->offset, a->size);
    g_used -= a->size;
}

bool eligible(const D3D12_HEAP_PROPERTIES* heap, D3D12_HEAP_FLAGS flags, const D3D12_RESOURCE_DESC* desc,
              void** resource, int& type, int& kind) {
    if (!heap || !desc || !resource) return false;
    switch (heap->Type) {
        case D3D12_HEAP_TYPE_DEFAULT: type = 0; break;
        case D3D12_HEAP_TYPE_UPLOAD: type = 1; break;
        case D3D12_HEAP_TYPE_READBACK: type = 2; break;
        default: return false;
    }
    if (heap->CreationNodeMask > 1 || heap->VisibleNodeMask > 1) return false;
    // Only flags that change nothing here (the trial flag of the zero fill included).
    if ((flags & ~(D3D12_HEAP_FLAG_CREATE_NOT_ZEROED)) != D3D12_HEAP_FLAG_NONE) return false;
    if (desc->SampleDesc.Count != 1) return false;
    constexpr auto kWritable = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL |
                               D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS |
                               D3D12_RESOURCE_FLAG_ALLOW_CROSS_ADAPTER | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
    if (desc->Dimension == D3D12_RESOURCE_DIMENSION_BUFFER) {
        // Buffers: UAV buffers too (no compression data to initialise), not cross adapter.
        if (desc->Flags & D3D12_RESOURCE_FLAG_ALLOW_CROSS_ADAPTER) return false;
        kind = 0;
    } else {
        if (desc->Flags & kWritable) return false;
        if (type != 0) return false;  // textures in upload or readback heaps: leave them alone
        kind = 1;
    }
    return true;
}

}  // namespace

// On par défaut (ligne « Memory Pool » du menu) ; nier_fsr_nopool.flag la coupe pour comparer.
void update_flag() {
    static diag::Flag off{L"nier_fsr_nopool.flag"};
    g_enabled.store(menu::memory_pool_enabled() && !off.read(), std::memory_order_relaxed);
}

bool enabled() { return g_enabled.load(std::memory_order_relaxed); }

// What the pool lets through while on, for the log: created as usual by the game.
std::atomic<unsigned long long> g_skipped_kind{0}, g_skipped_large{0};

void note_skipped(const D3D12_RESOURCE_DESC* desc, UINT64 size, const char* reason) {
    static std::atomic<unsigned> logged{0};
    if (!desc || logged.fetch_add(1) >= 40) return;
    diag::log("réserve de mémoire : laissée au jeu (%s) : dim %d, %llux%u, format %d, drapeaux 0x%X, %.1f Mo", reason,
              static_cast<int>(desc->Dimension), desc->Width, desc->Height, static_cast<int>(desc->Format),
              static_cast<unsigned>(desc->Flags), static_cast<double>(size) / kMB);
}

bool try_place(ID3D12Device* device, const D3D12_HEAP_PROPERTIES* heap, D3D12_HEAP_FLAGS heap_flags,
               const D3D12_RESOURCE_DESC* desc, D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear,
               REFIID riid, void** resource, HRESULT& result) {
    int type = 0, kind = 0;
    if (!enabled()) return false;
    if (!eligible(heap, heap_flags, desc, resource, type, kind)) {
        ++g_skipped_kind;
        note_skipped(desc, 0, "genre");
        return false;
    }
    const D3D12_RESOURCE_ALLOCATION_INFO info = device->GetResourceAllocationInfo(0, 1, desc);
    if (info.SizeInBytes == UINT64_MAX || info.SizeInBytes == 0 || info.SizeInBytes > kLargest) {
        ++g_skipped_large;
        note_skipped(desc, info.SizeInBytes, "taille");
        return false;
    }

    auto allocation = std::make_unique<Allocation>();
    {
        const std::lock_guard lock(g_mutex);
        if (g_broken) return false;
        if (!g_pools_ready) prepare_pools();
        Pool& p = g_pools[type][kind];
        Chunk* chosen = nullptr;
        UINT64 offset = 0;
        for (auto& c : p.chunks) {
            if (take(*c, info.SizeInBytes, info.Alignment, offset)) {
                chosen = c.get();
                break;
            }
        }
        if (!chosen) {
            Chunk* fresh = new_chunk(device, p, *heap);
            if (!fresh || !take(*fresh, info.SizeInBytes, info.Alignment, offset)) return false;
            chosen = fresh;
        }
        *allocation = {chosen, offset, info.SizeInBytes};
        g_used += info.SizeInBytes;
    }

    ID3D12Resource* placed = nullptr;
    const HRESULT made = device->CreatePlacedResource(allocation->chunk->heap, allocation->offset, desc, state, clear,
                                                      IID_PPV_ARGS(&placed));
    ID3DDestructionNotifier* notifier = nullptr;
    UINT callback = 0;
    const bool watched = SUCCEEDED(made) && SUCCEEDED(placed->QueryInterface(IID_PPV_ARGS(&notifier))) &&
                         SUCCEEDED(notifier->RegisterDestructionCallback(&on_destroyed, allocation.get(), &callback));
    if (notifier) notifier->Release();
    if (!watched) {
        if (placed) placed->Release();
        const std::lock_guard lock(g_mutex);
        give_back(*allocation->chunk, allocation->offset, allocation->size);
        g_used -= allocation->size;
        if (SUCCEEDED(made)) {
            // No destruction callback: the range could never come back. Stop using the pool.
            g_broken = true;
            diag::log("réserve de mémoire : pas de rappel de destruction, réserve arrêtée");
        }
        return false;
    }
    allocation.release();  // freed by on_destroyed
    result = placed->QueryInterface(riid, resource);
    placed->Release();  // the game's reference (from QueryInterface) keeps it alive
    if (SUCCEEDED(result)) ++g_placed;
    return true;
}

Stats stats() {
    Stats s;
    s.placed = g_placed.load();
    s.heaps = g_heaps.load();
    s.used_mb = static_cast<double>(g_used.load()) / kMB;
    s.skipped_kind = g_skipped_kind.load();
    s.skipped_large = g_skipped_large.load();
    const std::lock_guard lock(g_mutex);
    for (auto& row : g_pools) {
        for (Pool& p : row) s.reserved_mb += static_cast<double>(p.reserved) / kMB;
    }
    return s;
}

}  // namespace hooks::memory_pool
