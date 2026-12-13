// Mémorise ce que le jeu a branché sur une command list (tas de descripteurs, pipeline, signatures et
// paramètres racine) pour le rebrancher après notre passage et celui de FSR, qui les remplacent.
#pragma once

#include <d3d12.h>

#include <functional>

namespace list_state {

// Les fonctions de command list, telles que le jeu les appellerait sans nous.
struct Calls {
    void(STDMETHODCALLTYPE* heaps)(ID3D12GraphicsCommandList*, UINT, ID3D12DescriptorHeap* const*);
    void(STDMETHODCALLTYPE* pipeline)(ID3D12GraphicsCommandList*, ID3D12PipelineState*);
    void(STDMETHODCALLTYPE* signature[2])(ID3D12GraphicsCommandList*, ID3D12RootSignature*);
    void(STDMETHODCALLTYPE* table[2])(ID3D12GraphicsCommandList*, UINT, D3D12_GPU_DESCRIPTOR_HANDLE);
    void(STDMETHODCALLTYPE* constants[2])(ID3D12GraphicsCommandList*, UINT, UINT, const void*, UINT);
    void(STDMETHODCALLTYPE* cbv[2])(ID3D12GraphicsCommandList*, UINT, D3D12_GPU_VIRTUAL_ADDRESS);
    void(STDMETHODCALLTYPE* srv[2])(ID3D12GraphicsCommandList*, UINT, D3D12_GPU_VIRTUAL_ADDRESS);
    void(STDMETHODCALLTYPE* uav[2])(ID3D12GraphicsCommandList*, UINT, D3D12_GPU_VIRTUAL_ADDRESS);
};

// Indice des paires de Calls et des fonctions ci-dessous.
enum Bind : unsigned { kCompute = 0, kGraphics = 1 };

// Tant qu'un objet de ce type existe sur ce thread, les appels observés sont les nôtres : ignorés.
class Ours {
public:
    Ours();
    ~Ours();
    Ours(const Ours&) = delete;
    Ours& operator=(const Ours&) = delete;
};

void on_reset(const void* list, ID3D12PipelineState* pipeline);
void on_heaps(const void* list, UINT count, ID3D12DescriptorHeap* const* heaps);
void on_pipeline(const void* list, ID3D12PipelineState* pipeline);
void on_signature(const void* list, Bind bind, ID3D12RootSignature* signature);
void on_table(const void* list, Bind bind, UINT root, D3D12_GPU_DESCRIPTOR_HANDLE handle);
void on_constants(const void* list, Bind bind, UINT root, UINT count, const void* data, UINT offset);
void on_cbv(const void* list, Bind bind, UINT root, D3D12_GPU_VIRTUAL_ADDRESS address);
void on_srv(const void* list, Bind bind, UINT root, D3D12_GPU_VIRTUAL_ADDRESS address);
void on_uav(const void* list, Bind bind, UINT root, D3D12_GPU_VIRTUAL_ADDRESS address);

// Dernier pipeline branché par le jeu sur cette command list, ou nul.
ID3D12PipelineState* current_pipeline(const void* list);

// Pipeline que le plugin a branché à la place de celui du jeu (fsr/list_hooks), nul si aucun. Suivi même pendant nos
// propres appels ; remis à nul par restore.
ID3D12PipelineState*& replaced_pipeline(const void* list);

// Lecture de ce qui est branché, pour les relevés. Sur le thread qui enregistre la command list.
enum class Kind : unsigned char { None, Table, Constants, Cbv, Srv, Uav };

struct Param {
    UINT root;
    Kind kind;
    UINT64 value;       // table ou adresse
    const UINT* words;  // constantes : `word_count` mots depuis le début du paramètre
    UINT word_count;
};

ID3D12RootSignature* current_signature(const void* list, Bind bind);
void for_each_root(const void* list, Bind bind, const std::function<void(const Param&)>& action);
// Adresse du bloc de constantes branché sur ce paramètre, 0 si aucun. Bien plus rapide que for_each_root.
D3D12_GPU_VIRTUAL_ADDRESS current_cbv(const void* list, Bind bind, UINT root);
// Vrai pendant nos propres appels (voir Ours).
bool ours_active();

// Rebranche sur `list` tout ce qui a été observé depuis son dernier Reset.
void restore(ID3D12GraphicsCommandList* list, const Calls& calls);

}  // namespace list_state
