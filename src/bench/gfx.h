// Dear ImGui on D3D12 for the overlay: one context, its descriptor heap, a ring of command lists and a fence.
// Used by the game overlay and by the offline render test. One thread only.
#pragma once

#include <d3d12.h>

namespace bench::gfx {

// Creates the ImGui context and the D3D12 objects. `font`: TrueType file in memory (kept by the caller for the life
// of the context), null for ImGui's default font. `format`: the render targets given to render().
bool init(ID3D12CommandQueue* queue, DXGI_FORMAT format, const void* font, int font_size);
bool ready();
void shutdown();  // waits for the GPU

// Starts an ImGui frame of this size. The caller fills the IO (input, delta time) first.
void new_frame(float width, float height);
// Ends the frame and draws it on `target`, in state `state` before and after. `clear`: transparent black first (the
// result is then premultiplied alpha, as FidelityFX's UI composition expects).
bool render(ID3D12Resource* target, D3D12_RESOURCE_STATES state, bool clear);
// Ends the frame without drawing.
void discard();

void wait_idle();

}  // namespace bench::gfx
