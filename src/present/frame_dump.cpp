#include "present/frame_dump.h"

#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

#include "diag/log.h"

namespace frame_dump {
namespace {

struct Image {
    ID3D12Resource* buffer = nullptr;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    std::wstring file;
};

std::vector<Image> g_images;
unsigned g_frame = 0;
bool g_running = false;
unsigned g_polls = 0;

// BMP 24 bits, lignes de haut en bas.
bool write_bmp(const Image& image) {
    void* data = nullptr;
    if (FAILED(image.buffer->Map(0, nullptr, &data))) {
        return false;
    }
    const UINT width = image.footprint.Footprint.Width;
    const UINT height = image.footprint.Footprint.Height;
    const UINT row = (width * 3 + 3) & ~3u;
    BITMAPFILEHEADER file{};
    file.bfType = 0x4D42;
    file.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    file.bfSize = file.bfOffBits + row * height;
    BITMAPINFOHEADER info{};
    info.biSize = sizeof(info);
    info.biWidth = static_cast<LONG>(width);
    info.biHeight = -static_cast<LONG>(height);
    info.biPlanes = 1;
    info.biBitCount = 24;
    FILE* out = nullptr;
    bool ok = _wfopen_s(&out, image.file.c_str(), L"wb") == 0 && out;
    if (ok) {
        std::fwrite(&file, sizeof(file), 1, out);
        std::fwrite(&info, sizeof(info), 1, out);
        std::vector<unsigned char> line(row);
        for (UINT y = 0; y < height; ++y) {
            const auto* pixels = static_cast<const unsigned char*>(data) + y * image.footprint.Footprint.RowPitch;
            for (UINT x = 0; x < width; ++x) {
                line[x * 3] = pixels[x * 4 + 2];
                line[x * 3 + 1] = pixels[x * 4 + 1];
                line[x * 3 + 2] = pixels[x * 4];
            }
            ok = ok && std::fwrite(line.data(), 1, row, out) == row;
        }
        std::fclose(out);
    }
    image.buffer->Unmap(0, nullptr);
    return ok;
}

}  // namespace

bool begin_frame() {
    // Le fichier n'est cherché qu'une image sur 30.
    if (!g_running && ++g_polls % 30 == 0) {
        const std::wstring flag = diag::directory() + L"nier_fsr_dump.flag";
        if (DeleteFileW(flag.c_str())) {
            g_running = true;
            g_frame = 0;
            diag::log("relevé d'images : %u images", kFrames);
        }
    }
    return g_running;
}

void record(ID3D12Device* device, ID3D12GraphicsCommandList* list, ID3D12Resource* texture, const char* name) {
    const D3D12_RESOURCE_DESC desc = texture->GetDesc();
    Image image;
    UINT64 size = 0;
    device->GetCopyableFootprints(&desc, 0, 1, 0, &image.footprint, nullptr, nullptr, &size);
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
    if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST,
                                               nullptr, IID_PPV_ARGS(&image.buffer)))) {
        return;
    }
    wchar_t file[64];
    swprintf_s(file, L"nier_fsr_dump_%02u_%hs.bmp", g_frame, name);
    image.file = diag::directory() + file;
    D3D12_TEXTURE_COPY_LOCATION target{};
    target.pResource = image.buffer;
    target.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    target.PlacedFootprint = image.footprint;
    D3D12_TEXTURE_COPY_LOCATION source{};
    source.pResource = texture;
    source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    list->CopyTextureRegion(&target, 0, 0, 0, &source, nullptr);
    g_images.push_back(image);
}

bool end_frame() { return g_running && ++g_frame >= kFrames; }

void write() {
    unsigned written = 0;
    for (Image& image : g_images) {
        written += write_bmp(image) ? 1 : 0;
        image.buffer->Release();
    }
    diag::log("relevé d'images : %u fichiers écrits sur %zu", written, g_images.size());
    g_images.clear();
    g_running = false;
}

}  // namespace frame_dump
