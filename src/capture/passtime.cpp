#include "capture/passtime.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <map>
#include <mutex>
#include <vector>

#include "diag/log.h"

namespace capture::passtime {

namespace {

constexpr UINT kCapacity = 4096;

std::mutex g_mutex;
ID3D12QueryHeap* g_heap = nullptr;
ID3D12Resource* g_readback = nullptr;
std::vector<std::string> g_labels;  // indice d'horodatage -> étiquette
// Indice d'horodatage -> enregistrement : la command list et son nombre de Reset. Une même liste peut être
// enregistrée et exécutée plusieurs fois dans l'image (b4_s38 : segments de 38 à 91 ms entre deux de ses usages).
std::vector<std::pair<const void*, unsigned>> g_owner;
std::map<const void*, unsigned> g_resets;

template <typename T>
void release(T*& object) {
    if (object) {
        object->Release();
        object = nullptr;
    }
}

bool create(ID3D12Device* device) {
    if (g_heap && g_readback) {
        return true;
    }
    const D3D12_QUERY_HEAP_DESC desc{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, kCapacity, 0};
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC buffer{};
    buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width = kCapacity * sizeof(UINT64);
    buffer.Height = 1;
    buffer.DepthOrArraySize = 1;
    buffer.MipLevels = 1;
    buffer.SampleDesc.Count = 1;
    buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(device->CreateQueryHeap(&desc, IID_PPV_ARGS(&g_heap))) ||
        FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST,
                                               nullptr, IID_PPV_ARGS(&g_readback)))) {
        release(g_heap);
        release(g_readback);
        return false;
    }
    return true;
}

}  // namespace

void on_reset(const void* list) {
    const std::lock_guard lock(g_mutex);
    if (!g_labels.empty() || !g_resets.empty()) {
        ++g_resets[list];
    }
}

void mark(ID3D12GraphicsCommandList* list, const std::string& label) {
    const std::lock_guard lock(g_mutex);
    if (g_labels.size() >= kCapacity) {
        return;
    }
    if (!g_heap) {
        ID3D12Device* device = nullptr;
        if (FAILED(list->GetDevice(IID_PPV_ARGS(&device)))) {
            return;
        }
        const bool ok = create(device);
        device->Release();
        if (!ok) {
            return;
        }
    }
    // L'horodatage et son étiquette sont posés sous le même verrou : l'ordre d'enregistrement est celui des indices.
    list->EndQuery(g_heap, D3D12_QUERY_TYPE_TIMESTAMP, static_cast<UINT>(g_labels.size()));
    g_labels.push_back(label);
    g_owner.emplace_back(list, g_resets[list]);
}

void finish(ID3D12Device* device, ID3D12CommandQueue* queue, const std::wstring& directory, int index) {
    const std::lock_guard lock(g_mutex);
    const UINT count = static_cast<UINT>(g_labels.size());
    std::vector<std::string> labels;
    labels.swap(g_labels);
    std::vector<std::pair<const void*, unsigned>> owners;
    owners.swap(g_owner);
    g_resets.clear();
    if (count == 0 || !g_heap || !g_readback || !device || !queue) {
        return;
    }
    UINT64 frequency = 0;
    ID3D12CommandAllocator* allocator = nullptr;
    ID3D12GraphicsCommandList* list = nullptr;
    ID3D12Fence* fence = nullptr;
    bool ok = SUCCEEDED(queue->GetTimestampFrequency(&frequency)) && frequency > 0 &&
              SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))) &&
              SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, nullptr,
                                                  IID_PPV_ARGS(&list))) &&
              SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
    if (ok) {
        list->ResolveQueryData(g_heap, D3D12_QUERY_TYPE_TIMESTAMP, 0, count, g_readback, 0);
        ok = SUCCEEDED(list->Close());
    }
    if (ok) {
        ID3D12CommandList* lists[] = {list};
        queue->ExecuteCommandLists(1, lists);
        ok = SUCCEEDED(queue->Signal(fence, 1)) && SUCCEEDED(fence->SetEventOnCompletion(1, nullptr));
    }
    std::vector<UINT64> stamps(count);
    if (ok) {
        void* data = nullptr;
        const D3D12_RANGE range{0, count * sizeof(UINT64)};
        if (SUCCEEDED(g_readback->Map(0, &range, &data))) {
            std::copy_n(static_cast<const UINT64*>(data), count, stamps.begin());
            g_readback->Unmap(0, nullptr);
        } else {
            ok = false;
        }
    }
    release(fence);
    release(list);
    release(allocator);
    if (!ok) {
        diag::log("temps par passe : lecture impossible");
        return;
    }
    // Les horodatages sont absolus : on les remet dans l'ordre d'exécution de la carte.
    std::vector<UINT> order(count);
    for (UINT i = 0; i < count; ++i) {
        order[i] = i;
    }
    std::sort(order.begin(), order.end(), [&](UINT a, UINT b) { return stamps[a] < stamps[b]; });
    struct Sum {
        double ms = 0;
        unsigned segments = 0;
    };
    std::map<std::string, Sum> sums;
    double total = 0;
    unsigned dropped = 0;
    for (UINT i = 0; i + 1 < count; ++i) {
        // Un segment qui passe d'une command list à une autre compte aussi l'attente entre les deux envois : écarté.
        if (owners[order[i]] != owners[order[i + 1]]) {
            ++dropped;
            continue;
        }
        const double ms = 1000.0 * static_cast<double>(stamps[order[i + 1]] - stamps[order[i]]) /
                          static_cast<double>(frequency);
        Sum& sum = sums[labels[order[i]]];
        sum.ms += ms;
        ++sum.segments;
        total += ms;
    }
    std::vector<std::pair<std::string, Sum>> sorted(sums.begin(), sums.end());
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.second.ms > b.second.ms; });
    std::wstring path = directory + L"nier_fsr_passtime_" + std::to_wstring(index) + L".txt";
    std::FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"wb") != 0 || !file) {
        return;
    }
    std::fprintf(file, "%u horodatages, %.3f ms de travail dans les listes (%u segments entre deux listes écartés)\n",
                 count, total, dropped);
    for (const auto& [label, sum] : sorted) {
        std::fprintf(file, "%8.3f ms  %4u segments  %s\n", sum.ms, sum.segments, label.c_str());
    }
    std::fclose(file);
    diag::log("temps par passe : %u horodatages, %.2f ms, écrit dans nier_fsr_passtime_%d.txt", count, total, index);
}

}  // namespace capture::passtime
