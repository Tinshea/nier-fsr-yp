// Memory pool for the game's graphics memory (notes/bench/b4.md, "Graphics memory"). NieR creates every buffer and
// texture as a committed resource, each with its own allocation from Windows (about 0.45 ms each, up to 184 in one
// frame: the long frames of the benchmark). Unless the menu's Memory Pool row is Off (or nier_fsr_nopool.flag
// exists), the plugin keeps large heaps of its own and places those resources inside them instead
// (CreatePlacedResource), which skips the allocation.
//
// Only buffers and plain textures go there: render targets, depth and UAV textures stay committed (a placed one must
// be cleared or discarded before use, which the game does not have to do for a committed one), as do MSAA textures,
// resources over 32 MB, special heap flags and custom heaps. When a placed resource is destroyed (destruction
// callback), its range goes back to the pool. Memory reused this way is not filled with zeros: b4_s35 ran the whole
// show without zero fill and showed no artefact.
#pragma once

#include <d3d12.h>

namespace hooks::memory_pool {

// Called from the CreateCommittedResource hook. True when the resource was placed in the pool (`result` is then the
// result of CreatePlacedResource); false: the caller creates it as usual.
bool try_place(ID3D12Device* device, const D3D12_HEAP_PROPERTIES* heap, D3D12_HEAP_FLAGS heap_flags,
               const D3D12_RESOURCE_DESC* desc, D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear,
               REFIID riid, void** resource, HRESULT& result);

// Present thread: reads the menu value and the flag file; the pool takes new resources only while it is on.
void update_flag();
bool enabled();

// For the periodic log line: resources placed, heaps made, MB reserved and MB in use.
struct Stats {
    unsigned long long placed = 0, heaps = 0;
    double reserved_mb = 0, used_mb = 0;
    unsigned long long skipped_kind = 0, skipped_large = 0;  // left to the game: kind, size
};
Stats stats();

}  // namespace hooks::memory_pool
