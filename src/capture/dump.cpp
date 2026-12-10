#include "capture/dump.h"

#include <cstdio>
#include <mutex>
#include <string>

#include "diag/log.h"

namespace capture::dump {
namespace {

struct Slot {
    ID3D12Resource* buffer = nullptr;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT rows = 0;
    UINT64 size = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;  // format de la texture d'origine
    bool filled = false;
};

std::mutex g_mutex;
ID3D12Device* g_device = nullptr;
Slot g_slots[kFrames][static_cast<int>(Role::Count)];

bool prepare(Slot& slot, const D3D12_RESOURCE_DESC& desc) {
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT rows = 0;
    UINT64 size = 0;
    g_device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, &rows, nullptr, &size);
    if (size == 0 || size == UINT64_MAX) {
        return false;
    }
    // Tampon déjà rempli par cette série : seule une texture de même forme peut le réécrire.
    if (slot.filled) {
        return slot.size == size && slot.format == desc.Format;
    }
    if (slot.buffer == nullptr || slot.size < size) {
        if (slot.buffer) {
            slot.buffer->Release();
            slot.buffer = nullptr;
        }
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC buffer{};
        buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        buffer.Width = size;
        buffer.Height = 1;
        buffer.DepthOrArraySize = 1;
        buffer.MipLevels = 1;
        buffer.SampleDesc.Count = 1;
        buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(g_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
                                                     D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                     __uuidof(ID3D12Resource),
                                                     reinterpret_cast<void**>(&slot.buffer)))) {
            return false;
        }
    }
    slot.footprint = footprint;
    slot.rows = rows;
    slot.size = size;
    slot.format = desc.Format;
    return true;
}

}  // namespace

const char* role_name(Role role) {
    switch (role) {
        case Role::Scene: return "scene";
        case Role::LinearDepth: return "depth_r32f";
        case Role::Depth: return "depth";
        case Role::Velocity: return "velocity";
        case Role::ReactiveMask: return "reactive";  // P3 : masque généré pour FSR
        case Role::OpaqueScene: return "opaque";     // P3 : scène copiée au début des transparents
        case Role::Upscaled: return "upscaled";      // image agrandie par FSR, recopiée dans la scène
        default: return "aucun";
    }
}

void begin(ID3D12Device* device) {
    const std::lock_guard lock(g_mutex);
    g_device = device;
    for (auto& frame : g_slots) {
        for (Slot& slot : frame) {
            slot.filled = false;
        }
    }
}

void copy_texture(ID3D12GraphicsCommandList* list, const Calls& calls, Role role, ID3D12Resource* resource,
                  D3D12_RESOURCE_STATES state, int frame) {
    const std::lock_guard lock(g_mutex);
    const int index = frame - kFirstFrame;
    if (g_device == nullptr || role == Role::None || index < 0 || index >= kFrames) {
        return;
    }
    const D3D12_RESOURCE_DESC desc = resource->GetDesc();
    Slot& slot = g_slots[index][static_cast<int>(role)];
    if (desc.SampleDesc.Count != 1 || !prepare(slot, desc)) {
        return;
    }

    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = state;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    const bool transition = (state & D3D12_RESOURCE_STATE_COPY_SOURCE) == 0;
    if (transition) {
        calls.barrier(list, 1, &barrier);
    }

    D3D12_TEXTURE_COPY_LOCATION target{};
    target.pResource = slot.buffer;
    target.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    target.PlacedFootprint = slot.footprint;
    D3D12_TEXTURE_COPY_LOCATION source{};
    source.pResource = resource;
    source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    calls.copy(list, &target, 0, 0, 0, &source, nullptr);
    slot.filled = true;

    if (transition) {
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
        barrier.Transition.StateAfter = state;
        calls.barrier(list, 1, &barrier);
    }
}

void write(int capture_index) {
    const std::lock_guard lock(g_mutex);
    for (int i = 0; i < kFrames * static_cast<int>(Role::Count); ++i) {
        const int frame = kFirstFrame + i / static_cast<int>(Role::Count);
        const int role = i % static_cast<int>(Role::Count);
        Slot& slot = g_slots[frame - kFirstFrame][role];
        if (!slot.filled) {
            continue;
        }
        const char* name = role_name(static_cast<Role>(role));
        void* data = nullptr;
        const D3D12_RANGE read{0, static_cast<SIZE_T>(slot.size)};
        if (FAILED(slot.buffer->Map(0, &read, &data))) {
            diag::log("copie %s : lecture impossible", name);
            continue;
        }
        const std::wstring path = diag::directory() + L"nier_fsr_dump_" + std::to_wstring(capture_index) + L"_f" +
                                  std::to_wstring(frame) + L"_" + std::wstring(name, name + strlen(name)) + L".raw";
        FILE* file = nullptr;
        if (_wfopen_s(&file, path.c_str(), L"wb") == 0 && file != nullptr) {
            const D3D12_SUBRESOURCE_FOOTPRINT& f = slot.footprint.Footprint;
            // En-tête texte, puis les lignes avec leur alignement d'origine.
            std::fprintf(file, "NFSR %d %u %u %u\n", static_cast<int>(slot.format), f.Width, f.Height, f.RowPitch);
            for (UINT row = 0; row < slot.rows; ++row) {
                const size_t length = row + 1 < slot.rows
                                          ? f.RowPitch
                                          : static_cast<size_t>(slot.size - static_cast<UINT64>(row) * f.RowPitch);
                std::fwrite(static_cast<const char*>(data) + static_cast<size_t>(row) * f.RowPitch, 1, length, file);
            }
            std::fclose(file);
            diag::log("copie %s écrite : %ux%u format %d", name, f.Width, f.Height, static_cast<int>(slot.format));
        }
        const D3D12_RANGE nothing{0, 0};
        slot.buffer->Unmap(0, &nothing);
        slot.filled = false;
    }
}

}  // namespace capture::dump
