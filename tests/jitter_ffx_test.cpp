// P6 : la suite de jitter du plugin doit être celle de FidelityFX, pour chaque mode et la taille d'affichage du jeu.
// Argument : chemin de amd_fidelityfx_dx12.dll. Aucune carte graphique.
#include <windows.h>

#include <ffx_api_loader.h>
#include <ffx_upscale.h>

#include <cmath>
#include <cstdio>

#include "fsr/jitter.h"

#define CHECK(condition)                                        \
    do {                                                        \
        if (!(condition)) {                                     \
            std::printf("ECHEC ligne %d : %s\n", __LINE__, #condition); \
            return 1;                                           \
        }                                                       \
    } while (false)

int main(int argc, char** argv) {
    CHECK(argc == 2);
    const HMODULE module = LoadLibraryA(argv[1]);
    CHECK(module != nullptr);
    ffxFunctions ffx{};
    ffxLoadFunctions(&ffx, module);
    CHECK(ffx.Query != nullptr);

    constexpr uint32_t kDisplayWidth = 2560, kDisplayHeight = 1440;
    const struct {
        uint32_t mode;
        const char* name;
    } modes[] = {{FFX_UPSCALE_QUALITY_MODE_NATIVEAA, "Native AA"}, {FFX_UPSCALE_QUALITY_MODE_QUALITY, "Quality"},
                 {FFX_UPSCALE_QUALITY_MODE_BALANCED, "Balanced"}, {FFX_UPSCALE_QUALITY_MODE_PERFORMANCE, "Performance"},
                 {FFX_UPSCALE_QUALITY_MODE_ULTRA_PERFORMANCE, "Ultra Performance"}};
    for (const auto& mode : modes) {
        float ratio = 0;
        ffxQueryDescUpscaleGetUpscaleRatioFromQualityMode ratio_query{};
        ratio_query.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GETUPSCALERATIOFROMQUALITYMODE;
        ratio_query.qualityMode = mode.mode;
        ratio_query.pOutUpscaleRatio = &ratio;
        CHECK(ffx.Query(nullptr, &ratio_query.header) == FFX_API_RETURN_OK);
        uint32_t render_width = 0, render_height = 0;
        ffxQueryDescUpscaleGetRenderResolutionFromQualityMode size_query{};
        size_query.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GETRENDERRESOLUTIONFROMQUALITYMODE;
        size_query.displayWidth = kDisplayWidth;
        size_query.displayHeight = kDisplayHeight;
        size_query.qualityMode = mode.mode;
        size_query.pOutRenderWidth = &render_width;
        size_query.pOutRenderHeight = &render_height;
        CHECK(ffx.Query(nullptr, &size_query.header) == FFX_API_RETURN_OK);
        int32_t phases = 0;
        ffxQueryDescUpscaleGetJitterPhaseCount count_query{};
        count_query.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GETJITTERPHASECOUNT;
        count_query.renderWidth = render_width;
        count_query.displayWidth = kDisplayWidth;
        count_query.pOutPhaseCount = &phases;
        CHECK(ffx.Query(nullptr, &count_query.header) == FFX_API_RETURN_OK);
        // Ce que le plugin calcule : 8 x ratio^2 (control.cpp).
        const unsigned ours = static_cast<unsigned>(jitter::kPhases * ratio * ratio);
        std::printf("%-17s ratio %.2f, rendu %ux%u : phases FidelityFX %d, plugin %u", mode.name, ratio, render_width,
                    render_height, phases, ours);
        jitter::set_phases(static_cast<unsigned>(phases));
        float worst = 0;
        for (int32_t index = 0; index < phases; ++index) {
            float x = 0, y = 0;
            ffxQueryDescUpscaleGetJitterOffset offset{};
            offset.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GETJITTEROFFSET;
            offset.index = index;
            offset.phaseCount = phases;
            offset.pOutX = &x;
            offset.pOutY = &y;
            CHECK(ffx.Query(nullptr, &offset.header) == FFX_API_RETURN_OK);
            worst = std::fmax(worst, std::fmax(std::fabs(x - jitter::sequence(static_cast<unsigned>(index)).x),
                                               std::fabs(y - jitter::sequence(static_cast<unsigned>(index)).y)));
        }
        std::printf(", écart maximal des décalages %.6f px\n", worst);
        CHECK(worst < 1e-4f);
        CHECK(static_cast<int32_t>(ours) == phases);
    }
    return 0;
}
