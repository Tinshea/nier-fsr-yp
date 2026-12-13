#include "capture/pass_swap.h"

#include <windows.h>

#include <atomic>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <utility>

#include "capture/pipeline_copy.h"
#include "diag/log.h"
#include "fsr/list_hooks.h"
#include "fsr/shadow_once.h"
#include "hooks/patch.h"
#include "hooks/slots.h"

namespace capture::pass_swap {
namespace {

using PipelineMap = std::unordered_map<ID3D12PipelineState*, ID3D12PipelineState*>;
using CreateFn = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_GRAPHICS_PIPELINE_STATE_DESC*, REFIID, void**);
using SrvFn = void(STDMETHODCALLTYPE*)(ID3D12Device*, ID3D12Resource*, const D3D12_SHADER_RESOURCE_VIEW_DESC*,
                                       D3D12_CPU_DESCRIPTOR_HANDLE);

struct Source {
    ID3D12PipelineState* pipeline;
    std::string print;
    std::shared_ptr<PipelineCopy> copy;
};

bool g_enabled = false;  // fixé à la création du device
ID3D12Device* g_device = nullptr;
std::vector<std::string> g_kept;  // débuts d'empreinte à garder

std::mutex g_mutex;
std::vector<Source> g_sources;
std::map<std::pair<ID3D12PipelineState*, std::string>, ID3D12PipelineState*> g_made;  // fil de préparation seulement
std::vector<PipelineMap> g_sets;  // écrit par la préparation, lu une fois g_ready vrai
std::atomic<bool> g_ready{true};

std::mutex g_views_mutex;
std::map<std::pair<UINT, UINT>, unsigned> g_views;  // (octets par élément, éléments) -> vues créées

bool starts_with(const std::string& text, const std::string& prefix) {
    return !prefix.empty() && text.compare(0, prefix.size(), prefix) == 0;
}

// Longueur des listes de lumières : 48 octets par lumière ponctuelle, 80 par projecteur.
void STDMETHODCALLTYPE srv_hook(ID3D12Device* self, ID3D12Resource* resource,
                                const D3D12_SHADER_RESOURCE_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE handle) {
    if (desc && desc->ViewDimension == D3D12_SRV_DIMENSION_BUFFER &&
        (desc->Buffer.StructureByteStride == 48 || desc->Buffer.StructureByteStride == 80)) {
        const std::lock_guard lock(g_views_mutex);
        const unsigned seen = ++g_views[{desc->Buffer.StructureByteStride, desc->Buffer.NumElements}];
        if (seen == 1 && g_views.size() <= 64) {
            diag::log("listes de lumières : vue de %u éléments de %u octets (premier %llu)", desc->Buffer.NumElements,
                      desc->Buffer.StructureByteStride, static_cast<unsigned long long>(desc->Buffer.FirstElement));
        }
    }
    hooks::original_of<SrvFn>(self, hooks::slot::kDeviceCreateShaderResourceView)(self, resource, desc, handle);
    shadow_once::on_srv(self, resource, desc, handle);
}

std::vector<uint8_t> read_shader(const std::string& name) {
    if (name.empty() || name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-.") !=
                            std::string::npos) {
        return {};
    }
    std::ifstream file(diag::directory() + L"nier_fsr_bench\\" + std::wstring(name.begin(), name.end()),
                       std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

void build(const std::vector<std::vector<Order>>& sets) {
    std::vector<Source> sources;
    {
        const std::lock_guard lock(g_mutex);
        sources = g_sources;
    }
    const auto create = hooks::original_of<CreateFn>(g_device, hooks::slot::kDeviceCreateGraphicsPipelineState);
    std::vector<PipelineMap> out;
    for (size_t i = 0; i < sets.size(); ++i) {
        PipelineMap made;
        unsigned refused = 0;
        for (const Order& order : sets[i]) {
            const std::vector<uint8_t> code = read_shader(order.file);
            if (code.empty()) {
                diag::log("shaders de mesure : %s introuvable ou vide", order.file.c_str());
                continue;
            }
            for (const Source& source : sources) {
                if (!starts_with(source.print, order.prefix)) continue;
                ID3D12PipelineState*& twin = g_made[{source.pipeline, order.file}];
                if (!twin) {
                    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = source.copy->desc;
                    desc.PS = {code.data(), code.size()};
                    const HRESULT result = create(g_device, &desc, IID_PPV_ARGS(&twin));
                    if (FAILED(result)) {
                        twin = nullptr;
                        if (++refused == 1) {
                            diag::log("shaders de mesure : %s refusé pour %s (0x%08x)", order.file.c_str(),
                                      source.print.c_str(), static_cast<unsigned>(result));
                        }
                        continue;
                    }
                }
                made[source.pipeline] = twin;
            }
        }
        diag::log("shaders de mesure : série %zu, %zu pipelines prêts, %u refusés", i, made.size(), refused);
        out.push_back(std::move(made));
    }
    g_sets = std::move(out);
    g_ready.store(true, std::memory_order_release);
}

}  // namespace

void on_device(ID3D12Device* device) {
    std::ifstream file(diag::directory() + L"nier_fsr_passswap.flag");
    if (!file) return;
    std::string word;
    while (file >> word) g_kept.push_back(word);
    g_device = device;
    g_enabled = true;
    hooks::patch_vtable(device, hooks::slot::kDeviceCreateShaderResourceView, reinterpret_cast<void*>(&srv_hook));
    diag::log("shaders de mesure : actif, %zu empreintes gardées", g_kept.size());
}

bool enabled() { return g_enabled; }

void on_pipeline(ID3D12PipelineState* pipeline, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, uint64_t print) {
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(print));
    bool kept = false;
    for (const std::string& prefix : g_kept) kept = kept || starts_with(text, prefix);
    if (!kept) return;
    pipeline->AddRef();  // l'adresse ne doit pas être réutilisée par un autre pipeline
    auto copy = std::make_shared<PipelineCopy>(desc);
    const std::lock_guard lock(g_mutex);
    g_sources.push_back({pipeline, text, std::move(copy)});
}

void prepare(std::vector<std::vector<Order>> sets) {
    if (!g_enabled) {
        g_sets.assign(sets.size(), {});
        diag::log("shaders de mesure : nier_fsr_passswap.flag absent au lancement, aucun remplacement");
        return;
    }
    g_ready = false;
    std::thread([sets = std::move(sets)] { build(sets); }).detach();
}

bool ready() { return g_ready.load(std::memory_order_acquire); }

void use(size_t index) { list_state::set_measured(index < g_sets.size() ? g_sets[index] : PipelineMap{}); }

void none() { list_state::set_measured({}); }

}  // namespace capture::pass_swap
