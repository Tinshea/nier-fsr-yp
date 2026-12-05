#include "capture/shaders.h"

#include <cstdio>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "diag/log.h"

namespace capture::shaders {
namespace {

struct Stages {
    std::vector<unsigned char> vertex;
    std::vector<unsigned char> pixel;
    bool written = false;
};

std::mutex g_mutex;
std::unordered_map<const void*, Stages> g_pipelines;
int g_written = 0;

std::vector<unsigned char> copy(const D3D12_SHADER_BYTECODE& code) {
    const auto* bytes = static_cast<const unsigned char*>(code.pShaderBytecode);
    return bytes ? std::vector<unsigned char>(bytes, bytes + code.BytecodeLength) : std::vector<unsigned char>{};
}

void save(const std::wstring& name, const std::vector<unsigned char>& bytes) {
    FILE* file = nullptr;
    if (!bytes.empty() && _wfopen_s(&file, (diag::directory() + name).c_str(), L"wb") == 0 && file != nullptr) {
        std::fwrite(bytes.data(), 1, bytes.size(), file);
        std::fclose(file);
    }
}

}  // namespace

void on_pipeline_created(const ID3D12PipelineState* pipeline, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc) {
    const std::lock_guard lock(g_mutex);
    if (desc.NumRenderTargets != 1 || desc.RTVFormats[0] != DXGI_FORMAT_R8G8B8A8_UNORM ||
        desc.DSVFormat == DXGI_FORMAT_UNKNOWN) {
        // L'adresse a pu servir à un pipeline détruit depuis.
        g_pipelines.erase(pipeline);
        return;
    }
    g_pipelines[pipeline] = Stages{copy(desc.VS), copy(desc.PS)};
}

void write(const ID3D12PipelineState* pipeline) {
    const std::lock_guard lock(g_mutex);
    const auto found = g_pipelines.find(pipeline);
    if (found == g_pipelines.end() || found->second.written) {
        return;
    }
    found->second.written = true;
    const std::wstring stem = L"nier_fsr_shader_" + std::to_wstring(++g_written);
    save(stem + L"_vs.cso", found->second.vertex);
    save(stem + L"_ps.cso", found->second.pixel);
    diag::log("shader des mouvements %d écrit (vertex %zu, pixel %zu octets)", g_written, found->second.vertex.size(),
              found->second.pixel.size());
}

}  // namespace capture::shaders
