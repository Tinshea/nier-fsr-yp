// Benchmark (B0): Dear ImGui builds and links, and the Noto Sans font loads and renders text, accents included.
// No GPU: the font atlas is built on the CPU and one frame of draw data is produced.
#include <cstdio>

#include "imgui.h"

#define CHECK(condition)                                                    \
    do {                                                                    \
        if (!(condition)) {                                                 \
            std::printf("FAILED line %d: %s\n", __LINE__, #condition);      \
            return 1;                                                       \
        }                                                                   \
    } while (false)

int main(int argc, char** argv) {
    CHECK(argc == 2);
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;  // never write imgui.ini next to the game
    io.LogFilename = nullptr;
    io.DisplaySize = ImVec2(2560.0f, 1440.0f);
    io.DeltaTime = 1.0f / 60.0f;
    // Same contract as the DX12 backend: the renderer creates and updates the atlas texture itself.
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;

    ImFont* font = io.Fonts->AddFontFromFileTTF(argv[1], 20.0f);
    CHECK(font != nullptr);

    ImGui::NewFrame();
    // Accented and typographic characters must have real glyphs, not the fallback.
    ImFontBaked* baked = font->GetFontBaked(20.0f);
    CHECK(baked != nullptr);
    const ImWchar wanted[] = {'A', 0x00E9, 0x00E0, 0x2013, 0x00B1};
    for (ImWchar c : wanted)
        CHECK(baked->FindGlyphNoFallback(c) != nullptr);
    // An auto-sized window is hidden on its first frame: draw two.
    for (int frame = 0; frame < 2; ++frame) {
        if (frame > 0)
            ImGui::NewFrame();
        ImGui::Begin("Benchmark");
        ImGui::Text("Results: 93.0 FPS, 1 %% low 77.5 (\xC2\xB1" "0.4)");
        ImGui::End();
        ImGui::Render();
    }

    const ImDrawData* data = ImGui::GetDrawData();
    CHECK(data != nullptr && data->Valid && data->TotalVtxCount > 0);
    const ImTextureData* atlas = io.Fonts->TexData;
    CHECK(atlas != nullptr && atlas->Width > 0 && atlas->Height > 0 && atlas->Pixels != nullptr);
    const int vertices = data->TotalVtxCount, width = atlas->Width, height = atlas->Height;

    ImGui::DestroyContext();
    std::printf("ImGui %s, atlas %dx%d, %d vertices\n", IMGUI_VERSION, width, height, vertices);
    return 0;
}
