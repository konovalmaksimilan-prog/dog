#pragma once
// Minimal Dear ImGui renderer for Direct3D 11, written for drawing from inside a hooked IDXGISwapChain::Present.
// It saves and restores the game's pipeline state around every draw.
#include <d3d11.h>

struct ImDrawData;

namespace dx11 {

bool init(ID3D11Device* device, ID3D11DeviceContext* context);
void shutdown();

// Call when the swap chain buffers are about to be resized / after they were recreated.
void invalidate_device_objects();
bool create_device_objects();

void render(ImDrawData* draw_data, ID3D11RenderTargetView* target);

// After the font atlas was rebuilt (the menu size changed): its texture again. Between frames.
bool recreate_font_texture();

} // namespace dx11
