#include "fsr/list_state.h"

#include <cstring>
#include <unordered_map>

namespace list_state {
namespace {

// Une signature racine fait au plus 64 mots : au plus 64 paramètres et 64 constantes au total.
constexpr UINT kRoots = 64;

struct Root {
    Kind kind = Kind::None;
    UINT64 value = 0;  // table ou adresse
    UINT64 set = 0;    // constantes : un bit par mot écrit
    UINT first = 0;    // constantes : emplacement dans Bindings::words
};

struct Bindings {
    ID3D12RootSignature* signature = nullptr;
    Root roots[kRoots];
    UINT used = 0;            // paramètres : indices < used
    UINT words[kRoots * 2]{};  // constantes, par tranches de 64 mots attribuées à la demande
    UINT word_blocks = 0;

    // Les mots ne sont lus que là où Root::set le dit : pas besoin de les effacer.
    void clear() {
        for (UINT i = 0; i < used; ++i) {
            roots[i] = Root{};
        }
        signature = nullptr;
        used = word_blocks = 0;
    }
};

struct State {
    ID3D12DescriptorHeap* heaps[2]{};
    UINT heap_count = 0;
    ID3D12PipelineState* pipeline = nullptr;
    ID3D12PipelineState* replaced = nullptr;
    Bindings bindings[2];
};

// Une command list est enregistrée par un seul thread à la fois.
thread_local std::unordered_map<const void*, State> t_states;
thread_local const void* t_last_list = nullptr;
thread_local State* t_last_state = nullptr;
thread_local int t_ours = 0;

// Appelé des milliers de fois par image : la dernière command list est gardée sous la main (rien n'est jamais retiré de
// t_states, et ses éléments ne bougent pas).
State* any_state_of(const void* list) {
    if (list != t_last_list) {
        t_last_state = &t_states[list];
        t_last_list = list;
    }
    return t_last_state;
}

State* state_of(const void* list) { return t_ours ? nullptr : any_state_of(list); }

const State* find_state(const void* list) {
    if (list == t_last_list) {
        return t_last_state;
    }
    const auto found = t_states.find(list);
    return found == t_states.end() ? nullptr : &found->second;
}

Root* root_of(const void* list, Bind bind, UINT root) {
    State* state = state_of(list);
    if (state == nullptr || root >= kRoots) {
        return nullptr;
    }
    Bindings& bindings = state->bindings[bind];
    if (root >= bindings.used) {
        bindings.used = root + 1;
    }
    return &bindings.roots[root];
}

void set_value(const void* list, Bind bind, UINT root, Kind kind, UINT64 value) {
    if (Root* entry = root_of(list, bind, root)) {
        entry->kind = kind;
        entry->value = value;
    }
}

}  // namespace

Ours::Ours() { ++t_ours; }

Ours::~Ours() { --t_ours; }

void on_reset(const void* list, ID3D12PipelineState* pipeline) {
    if (State* state = state_of(list)) {
        state->heaps[0] = state->heaps[1] = nullptr;
        state->heap_count = 0;
        state->pipeline = pipeline;
        for (Bindings& bindings : state->bindings) {
            bindings.clear();
        }
    }
}

void on_heaps(const void* list, UINT count, ID3D12DescriptorHeap* const* heaps) {
    if (State* state = state_of(list)) {
        state->heap_count = count < 2 ? count : 2;
        for (UINT i = 0; heaps && i < state->heap_count; ++i) {
            state->heaps[i] = heaps[i];
        }
    }
}

void on_pipeline(const void* list, ID3D12PipelineState* pipeline) {
    if (State* state = state_of(list)) {
        state->pipeline = pipeline;
    }
}

void on_signature(const void* list, Bind bind, ID3D12RootSignature* signature) {
    State* state = state_of(list);
    if (state == nullptr) {
        return;
    }
    Bindings& bindings = state->bindings[bind];
    // Redéfinir la même signature conserve les paramètres ; une autre les efface.
    if (bindings.signature != signature) {
        bindings.clear();
        bindings.signature = signature;
    }
}

void on_table(const void* list, Bind bind, UINT root, D3D12_GPU_DESCRIPTOR_HANDLE handle) {
    set_value(list, bind, root, Kind::Table, handle.ptr);
}

void on_cbv(const void* list, Bind bind, UINT root, D3D12_GPU_VIRTUAL_ADDRESS address) {
    set_value(list, bind, root, Kind::Cbv, address);
}

void on_srv(const void* list, Bind bind, UINT root, D3D12_GPU_VIRTUAL_ADDRESS address) {
    set_value(list, bind, root, Kind::Srv, address);
}

void on_uav(const void* list, Bind bind, UINT root, D3D12_GPU_VIRTUAL_ADDRESS address) {
    set_value(list, bind, root, Kind::Uav, address);
}

void on_constants(const void* list, Bind bind, UINT root, UINT count, const void* data, UINT offset) {
    Root* entry = root_of(list, bind, root);
    if (entry == nullptr || data == nullptr || offset >= kRoots || count > kRoots - offset) {
        return;
    }
    Bindings& bindings = t_last_state->bindings[bind];
    if (entry->kind != Kind::Constants) {
        // Deux paramètres de constantes au plus dans le tampon : au-delà, le paramètre n'est pas suivi.
        if (bindings.word_blocks == 2) {
            return;
        }
        entry->kind = Kind::Constants;
        entry->first = bindings.word_blocks++ * kRoots;
        entry->set = 0;
    }
    std::memcpy(&bindings.words[entry->first + offset], data, count * sizeof(UINT));
    for (UINT i = 0; i < count; ++i) {
        entry->set |= 1ull << (offset + i);
    }
}

ID3D12PipelineState* current_pipeline(const void* list) {
    const State* state = find_state(list);
    return state ? state->pipeline : nullptr;
}

ID3D12PipelineState*& replaced_pipeline(const void* list) { return any_state_of(list)->replaced; }

ID3D12RootSignature* current_signature(const void* list, Bind bind) {
    const State* state = find_state(list);
    return state ? state->bindings[bind].signature : nullptr;
}

void for_each_root(const void* list, Bind bind, const std::function<void(const Param&)>& action) {
    const auto found = t_states.find(list);
    if (found == t_states.end()) {
        return;
    }
    const Bindings& bindings = found->second.bindings[bind];
    for (UINT root = 0; root < bindings.used; ++root) {
        const Root& entry = bindings.roots[root];
        if (entry.kind == Kind::None) {
            continue;
        }
        Param param{root, entry.kind, entry.value, nullptr, 0};
        if (entry.kind == Kind::Constants) {
            param.words = &bindings.words[entry.first];
            for (UINT i = 0; i < kRoots; ++i) {
                if (entry.set >> i & 1) {
                    param.word_count = i + 1;
                }
            }
        }
        action(param);
    }
}

D3D12_GPU_VIRTUAL_ADDRESS current_cbv(const void* list, Bind bind, UINT root) {
    const State* state = state_of(list);
    if (state == nullptr || root >= state->bindings[bind].used) {
        return 0;
    }
    const Root& entry = state->bindings[bind].roots[root];
    return entry.kind == Kind::Cbv ? entry.value : 0;
}

bool ours_active() { return t_ours != 0; }

void restore(ID3D12GraphicsCommandList* list, const Calls& calls) {
    const auto found = t_states.find(list);
    if (found == t_states.end()) {
        return;
    }
    const State& state = found->second;
    found->second.replaced = nullptr;  // le pipeline du jeu est rebranché ci-dessous
    const Ours ours;
    // Les tas d'abord : en changer invalide toutes les tables.
    if (state.heap_count) {
        calls.heaps(list, state.heap_count, state.heaps);
    }
    if (state.pipeline) {
        calls.pipeline(list, state.pipeline);
    }
    for (unsigned bind = 0; bind < 2; ++bind) {
        const Bindings& bindings = state.bindings[bind];
        if (bindings.signature == nullptr) {
            continue;
        }
        calls.signature[bind](list, bindings.signature);
        for (UINT root = 0; root < bindings.used; ++root) {
            const Root& entry = bindings.roots[root];
            switch (entry.kind) {
                case Kind::None:
                    break;
                case Kind::Table:
                    calls.table[bind](list, root, D3D12_GPU_DESCRIPTOR_HANDLE{entry.value});
                    break;
                case Kind::Cbv:
                    calls.cbv[bind](list, root, entry.value);
                    break;
                case Kind::Srv:
                    calls.srv[bind](list, root, entry.value);
                    break;
                case Kind::Uav:
                    calls.uav[bind](list, root, entry.value);
                    break;
                case Kind::Constants:
                    // Par suites de mots réellement écrits.
                    for (UINT i = 0; i < kRoots;) {
                        if (!(entry.set >> i & 1)) {
                            ++i;
                            continue;
                        }
                        UINT end = i + 1;
                        while (end < kRoots && (entry.set >> end & 1)) {
                            ++end;
                        }
                        calls.constants[bind](list, root, end - i, &bindings.words[entry.first + i], i);
                        i = end;
                    }
                    break;
            }
        }
    }
}

}  // namespace list_state
