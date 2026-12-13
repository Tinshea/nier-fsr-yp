// Ce qui est observé sur une command list est rebranché tel quel, sans carte graphique.
#include <cstdio>
#include <string>

#include "fsr/list_state.h"

#define CHECK(condition)                                        \
    do {                                                        \
        if (!(condition)) {                                     \
            std::printf("ECHEC ligne %d : %s\n", __LINE__, #condition); \
            return 1;                                           \
        }                                                       \
    } while (false)

namespace {

using List = ID3D12GraphicsCommandList;
std::string g_log;

void add(const char* what, unsigned long long a = 0, unsigned long long b = 0) {
    g_log += std::string(what) + " " + std::to_string(a) + " " + std::to_string(b) + ";";
}

template <typename T>
unsigned long long number(T* pointer) {
    return reinterpret_cast<unsigned long long>(pointer);
}

void STDMETHODCALLTYPE heaps(List*, UINT count, ID3D12DescriptorHeap* const* h) { add("tas", count, number(h[0])); }
void STDMETHODCALLTYPE pipeline(List*, ID3D12PipelineState* p) { add("pipeline", number(p)); }
template <int bind>
void STDMETHODCALLTYPE signature(List*, ID3D12RootSignature* s) {
    add(bind ? "G.signature" : "C.signature", number(s));
}
template <int bind>
void STDMETHODCALLTYPE table(List*, UINT root, D3D12_GPU_DESCRIPTOR_HANDLE h) {
    add(bind ? "G.table" : "C.table", root, h.ptr);
}
template <int bind>
void STDMETHODCALLTYPE constants(List*, UINT root, UINT count, const void* data, UINT offset) {
    add(bind ? "G.const" : "C.const", root, offset);
    for (UINT i = 0; i < count; ++i) {
        add("mot", static_cast<const UINT*>(data)[i]);
    }
}
template <int bind>
void STDMETHODCALLTYPE cbv(List*, UINT root, D3D12_GPU_VIRTUAL_ADDRESS a) {
    add(bind ? "G.cbv" : "C.cbv", root, a);
}
template <int bind>
void STDMETHODCALLTYPE srv(List*, UINT root, D3D12_GPU_VIRTUAL_ADDRESS a) {
    add(bind ? "G.srv" : "C.srv", root, a);
}
template <int bind>
void STDMETHODCALLTYPE uav(List*, UINT root, D3D12_GPU_VIRTUAL_ADDRESS a) {
    add(bind ? "G.uav" : "C.uav", root, a);
}

template <typename T>
T* fake(unsigned long long value) {
    return reinterpret_cast<T*>(value);
}

}  // namespace

int main() {
    using namespace list_state;
    const Calls calls{&heaps,
                      &pipeline,
                      {&signature<0>, &signature<1>},
                      {&table<0>, &table<1>},
                      {&constants<0>, &constants<1>},
                      {&cbv<0>, &cbv<1>},
                      {&srv<0>, &srv<1>},
                      {&uav<0>, &uav<1>}};
    List* list = fake<List>(0x1000);

    // Rien observé : rien à rebrancher.
    restore(list, calls);
    CHECK(g_log.empty());

    ID3D12DescriptorHeap* heap = fake<ID3D12DescriptorHeap>(7);
    on_reset(list, fake<ID3D12PipelineState>(1));
    on_heaps(list, 1, &heap);
    on_signature(list, kGraphics, fake<ID3D12RootSignature>(2));
    on_table(list, kGraphics, 1, {30});
    on_cbv(list, kGraphics, 0, 40);
    const UINT words[2] = {5, 6};
    on_constants(list, kGraphics, 2, 2, words, 0);
    const UINT last = 9;
    on_constants(list, kGraphics, 2, 1, &last, 4);
    on_signature(list, kCompute, fake<ID3D12RootSignature>(3));
    on_srv(list, kCompute, 0, 50);
    on_uav(list, kCompute, 1, 60);
    on_signature(list, kCompute, fake<ID3D12RootSignature>(3));  // même signature : paramètres gardés
    on_pipeline(list, fake<ID3D12PipelineState>(4));
    {
        // Nos propres appels ne doivent pas remplacer ceux du jeu.
        const Ours ours;
        on_pipeline(list, fake<ID3D12PipelineState>(99));
        on_signature(list, kCompute, fake<ID3D12RootSignature>(98));
    }
    restore(list, calls);
    CHECK(g_log ==
          "tas 1 7;pipeline 4 0;C.signature 3 0;C.srv 0 50;C.uav 1 60;G.signature 2 0;G.cbv 0 40;G.table 1 30;"
          "G.const 2 0;mot 5 0;mot 6 0;G.const 2 4;mot 9 0;");

    // Une autre signature efface les paramètres ; Reset efface tout.
    g_log.clear();
    on_signature(list, kGraphics, fake<ID3D12RootSignature>(8));
    restore(list, calls);
    CHECK(g_log.find("G.signature 8 0;") != std::string::npos && g_log.find("G.cbv") == std::string::npos);
    g_log.clear();
    on_reset(list, nullptr);
    restore(list, calls);
    CHECK(g_log.empty());

    // Après un Reset, les constantes d'avant ne ressortent pas : seuls les mots écrits depuis.
    on_signature(list, kGraphics, fake<ID3D12RootSignature>(2));
    on_constants(list, kGraphics, 2, 1, &last, 1);
    restore(list, calls);
    CHECK(g_log == "G.signature 2 0;G.const 2 1;mot 9 0;");

    // Pipeline branché par nous : gardé par command list, oublié quand celui du jeu est rebranché.
    List* other = fake<List>(0x2000);
    replaced_pipeline(list) = fake<ID3D12PipelineState>(70);
    CHECK(replaced_pipeline(other) == nullptr && current_pipeline(other) == nullptr);
    CHECK(replaced_pipeline(list) == fake<ID3D12PipelineState>(70));
    restore(list, calls);
    CHECK(replaced_pipeline(list) == nullptr);
    return 0;
}
