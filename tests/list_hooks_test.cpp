// Versions des pipelines branchées à la place de celles du jeu (fsr/list_hooks), sur une fausse command list : sa vtable
// note les pipelines reçus. Les réponses gardées par fil doivent suivre chaque changement des tableaux.
#include <windows.h>

#include <d3d12.h>

#include <cstdio>
#include <vector>

#include "diag/log.h"
#include "fsr/list_hooks.h"
#include "fsr/list_state.h"
#include "fsr/region.h"
#include "hooks/slots.h"

#define CHECK(condition)                                                  \
    do {                                                                  \
        if (!(condition)) {                                               \
            std::printf("ECHEC ligne %d : %s\n", __LINE__, #condition);   \
            return 1;                                                     \
        }                                                                 \
    } while (0)

namespace {

using Pipeline = ID3D12PipelineState*;
std::vector<Pipeline> g_bound;

void STDMETHODCALLTYPE set_pipeline(ID3D12GraphicsCommandList*, Pipeline pipeline) { g_bound.push_back(pipeline); }
void STDMETHODCALLTYPE nothing() {}

Pipeline fake(uintptr_t value) { return reinterpret_cast<Pipeline>(value << 8); }

}  // namespace

int main() {
    diag::open_log();
    void* table[80];
    for (void*& cell : table) cell = reinterpret_cast<void*>(&nothing);
    table[hooks::slot::kListSetPipelineState] = reinterpret_cast<void*>(&set_pipeline);
    struct {
        void** table;
    } object{table};
    auto* list = reinterpret_cast<ID3D12GraphicsCommandList*>(&object);
    list_state::patch_list(list);
    CHECK(table[hooks::slot::kListSetPipelineState] != reinterpret_cast<void*>(&set_pipeline));

    const auto game = [&](Pipeline p) {
        reinterpret_cast<void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, Pipeline)>(
            table[hooks::slot::kListSetPipelineState])(list, p);
    };
    const auto draw = [&] { list_state::choose_pipeline(list); };
    using Bound = std::vector<Pipeline>;

    // Aucune version : le pipeline du jeu, une seule fois.
    game(fake(1));
    draw();
    draw();
    CHECK(g_bound == Bound{fake(1)});

    // Une version arrive alors que le pipeline est déjà branché et connu : prise au dessin suivant, une seule fois.
    list_state::set_always_variant(fake(1), fake(101));
    draw();
    draw();
    CHECK((g_bound == Bound{fake(1), fake(101)}));

    // Le jeu rebranche le sien : notre version revient au dessin. Un pipeline sans version n'en reçoit pas.
    g_bound.clear();
    game(fake(1));
    draw();
    game(fake(2));
    draw();
    CHECK((g_bound == Bound{fake(1), fake(101), fake(2)}));

    // La version de la zone réduite passe avant, mais seulement dans cette zone.
    g_bound.clear();
    list_state::set_region_variant(fake(1), fake(201));
    game(fake(1));
    draw();
    CHECK((g_bound == Bound{fake(1), fake(101)}));
    region::configure(1.5f);
    region::begin(list, 2560, 1440);
    region::on_targets(list, 2560, 1440);
    draw();
    draw();
    CHECK((g_bound == Bound{fake(1), fake(101), fake(201)}));
    region::end(list);
    region::configure(1.0f);

    // Une mesure passe avant tout, puis tout est retiré : le pipeline du jeu revient.
    g_bound.clear();
    list_state::set_measured({{fake(1), fake(301)}});
    draw();
    CHECK(g_bound == Bound{fake(301)});
    list_state::set_measured({});
    list_state::replace_variants({}, {}, {});
    draw();
    draw();
    CHECK((g_bound == Bound{fake(301), fake(1)}));

    // Nos propres dessins ne sont pas concernés ; une liste remise à zéro repart sans version branchée.
    g_bound.clear();
    list_state::set_always_variant(fake(1), fake(101));
    {
        const list_state::Ours ours;
        draw();
    }
    CHECK(g_bound.empty());
    draw();
    list_state::on_list_reset(list);
    list_state::on_reset(list, fake(1));
    draw();
    CHECK((g_bound == Bound{fake(101), fake(101)}));
    std::puts("OK");
    return 0;
}
