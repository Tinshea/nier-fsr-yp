// Mouvements donnés à FSR et à la génération d'images, sur la carte logicielle (WARP) : le pixel shader qui marque les
// objets dessine dans une cible RGBA8, comme dans le jeu, puis le vrai calcul de mouvements la lit.
#include <windows.h>

#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "capture/shader_patch.h"
#include "fsr/motion_shader.h"

using Microsoft::WRL::ComPtr;

#define CHECK(condition)                                        \
    do {                                                        \
        if (!(condition)) {                                     \
            std::printf("ECHEC ligne %d : %s\n", __LINE__, #condition); \
            return 1;                                           \
        }                                                       \
    } while (false)
#define OK(call) CHECK(SUCCEEDED(call))

namespace {

constexpr UINT kSize = 8;

struct Constants {
    float reprojection[16];
    float size[2], jitter[2];
    UINT moving;
    float vel_extent[2];
    UINT use_velocity;
    float vel_scale;
    float source[2];
    float pad;
};

// Profondeur du jeu à `metres` : plan proche à 0,1.
float depth_at(float metres) { return 1.0f - 0.1f / metres; }

ComPtr<ID3D11Device> device;
ComPtr<ID3D11DeviceContext> context;
ComPtr<ID3D11ComputeShader> compute;
ComPtr<ID3D11VertexShader> vertex;
ComPtr<ID3D11PixelShader> marker;

struct Drawn {
    float x, y;    // vitesse écrite par le vertex shader du jeu (0,5 : neutre)
    float metres;  // distance de l'objet ; 0 : pas d'objet dessiné
    bool marked;
};

bool texture(DXGI_FORMAT format, UINT bind, const void* data, UINT pitch, ComPtr<ID3D11Texture2D>& out) {
    D3D11_TEXTURE2D_DESC desc{kSize, kSize, 1, 1, format, {1, 0}, D3D11_USAGE_DEFAULT, bind, 0, 0};
    const D3D11_SUBRESOURCE_DATA start{data, pitch, 0};
    return SUCCEEDED(device->CreateTexture2D(&desc, data ? &start : nullptr, &out));
}

// Mouvement calculé pour un pixel du milieu. Décor à `scene_metres`, caméra qui a tourné de `camera` (NDC).
bool motion(const Drawn& object, float scene_metres, float camera, float result[2], unsigned char texel[4]) {
    ComPtr<ID3D11Texture2D> velocity, depth, depth_out, motion_out;
    if (!texture(DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, nullptr, 0, velocity)) return false;
    ComPtr<ID3D11RenderTargetView> target;
    device->CreateRenderTargetView(velocity.Get(), nullptr, &target);
    const float neutral[4] = {128.0f / 255, 128.0f / 255, 0, 0};
    context->ClearRenderTargetView(target.Get(), neutral);
    if (object.metres > 0) {
        const float values[4] = {object.x, object.y, depth_at(object.metres), 0};
        ComPtr<ID3D11Buffer> buffer;
        const D3D11_BUFFER_DESC desc{16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
        const D3D11_SUBRESOURCE_DATA start{values, 0, 0};
        device->CreateBuffer(&desc, &start, &buffer);
        const D3D11_VIEWPORT view{0, 0, kSize, kSize, 0, 1};
        context->RSSetViewports(1, &view);
        context->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vertex.Get(), nullptr, 0);
        context->VSSetConstantBuffers(0, 1, buffer.GetAddressOf());
        context->PSSetShader(marker.Get(), nullptr, 0);
        // Sans marque (shader du jeu) : le bleu reste à zéro.
        const D3D11_BLEND_DESC masked{FALSE, FALSE, {{FALSE, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE,
                                                     D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, static_cast<UINT8>(object.marked ? 15 : 3)}}};
        ComPtr<ID3D11BlendState> blend;
        device->CreateBlendState(&masked, &blend);
        context->OMSetBlendState(blend.Get(), nullptr, 0xffffffff);
        context->Draw(3, 0);
        context->OMSetRenderTargets(0, nullptr, nullptr);
    }
    const std::vector<float> scene(kSize * kSize, depth_at(scene_metres));
    if (!texture(DXGI_FORMAT_R32_FLOAT, D3D11_BIND_SHADER_RESOURCE, scene.data(), kSize * 4, depth) ||
        !texture(DXGI_FORMAT_R32_FLOAT, D3D11_BIND_UNORDERED_ACCESS, nullptr, 0, depth_out) ||
        !texture(DXGI_FORMAT_R32G32_FLOAT, D3D11_BIND_UNORDERED_ACCESS, nullptr, 0, motion_out)) return false;
    Constants c{};
    for (int i = 0; i < 4; ++i) c.reprojection[i * 5] = 1;
    c.reprojection[3] = camera;  // décalage en x, vecteurs colonnes
    c.size[0] = c.size[1] = c.source[0] = c.source[1] = c.vel_extent[0] = c.vel_extent[1] = kSize;
    c.moving = c.use_velocity = 1;
    c.vel_scale = 1;
    ComPtr<ID3D11Buffer> constants;
    const D3D11_BUFFER_DESC desc{sizeof(Constants), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    const D3D11_SUBRESOURCE_DATA start{&c, 0, 0};
    if (FAILED(device->CreateBuffer(&desc, &start, &constants))) return false;
    ID3D11ShaderResourceView* reads[2]{};
    ID3D11UnorderedAccessView* writes[2]{};
    device->CreateShaderResourceView(depth.Get(), nullptr, &reads[0]);
    device->CreateShaderResourceView(velocity.Get(), nullptr, &reads[1]);
    device->CreateUnorderedAccessView(depth_out.Get(), nullptr, &writes[0]);
    device->CreateUnorderedAccessView(motion_out.Get(), nullptr, &writes[1]);
    context->CSSetShader(compute.Get(), nullptr, 0);
    context->CSSetConstantBuffers(0, 1, constants.GetAddressOf());
    context->CSSetShaderResources(0, 2, reads);
    context->CSSetUnorderedAccessViews(0, 2, writes, nullptr);
    context->Dispatch(1, 1, 1);
    context->ClearState();
    for (auto* v : reads) v->Release();
    for (auto* v : writes) v->Release();

    const auto read = [&](ID3D11Texture2D* from, void* out, size_t size) {
        D3D11_TEXTURE2D_DESC d;
        from->GetDesc(&d);
        d.Usage = D3D11_USAGE_STAGING;
        d.BindFlags = 0;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> copy;
        device->CreateTexture2D(&d, nullptr, &copy);
        context->CopyResource(copy.Get(), from);
        D3D11_MAPPED_SUBRESOURCE map{};
        if (FAILED(context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &map))) return false;
        std::memcpy(out, static_cast<const char*>(map.pData) + 4 * map.RowPitch + 4 * size, size);
        context->Unmap(copy.Get(), 0);
        return true;
    };
    return read(motion_out.Get(), result, 8) && read(velocity.Get(), texel, 4);
}

bool near_to(float a, float b) { return std::fabs(a - b) < 0.02f; }

}  // namespace

int main() {
    OK(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context));
    ComPtr<ID3DBlob> blob, errors;
    OK(D3DCompile(fsr::kMotionShader, sizeof(fsr::kMotionShader) - 1, nullptr, nullptr, nullptr, "main", "cs_5_0", 0, 0, &blob, &errors));
    OK(device->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &compute));
    // Mêmes sorties que le vertex shader du jeu : SV_Position puis TEXCOORD1.
    constexpr char kVertex[] = "cbuffer C : register(b0) { float4 c; } void main(uint i : SV_VertexID, out float4 p : SV_Position,"
                               " out float4 v : TEXCOORD1) { p = float4(i == 2 ? 3 : -1, i == 1 ? 3 : -1, c.z, 1); v = float4(c.xy, 0, 0); }";
    OK(D3DCompile(kVertex, sizeof(kVertex) - 1, nullptr, nullptr, nullptr, "main", "vs_5_0", 0, 0, &blob, &errors));
    OK(device->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &vertex));
    std::vector<uint8_t> code;
    CHECK(capture::shader_patch::marked_object_velocity(nullptr, 0, code));
    OK(device->CreatePixelShader(code.data(), code.size(), nullptr, &marker));

    const float still = 128.0f / 255, moved = 148.0f / 255;  // 20 octets : 20 / 255 / 20 en NDC
    const float turn = 0.5f;                                 // caméra : 0,5 NDC = 2 pixels sur 8
    const float shift = -20.0f / 255 / 20 * kSize / 2;
    float m[2];
    unsigned char t[4];

    // Décor seul : mouvement de la caméra.
    CHECK(motion({still, still, 0, false}, 5, turn, m, t));
    CHECK(near_to(m[0], 2) && near_to(m[1], 0) && t[2] == 0);
    // 2B suivie par la caméra, sans marque : reçoit le mouvement du décor (le défaut). Avec la marque : immobile.
    CHECK(motion({still, still, 5, false}, 5, turn, m, t));
    CHECK(near_to(m[0], 2));
    for (const float metres : {0.2f, 1.0f, 5.0f, 30.0f, 200.0f, 1000.0f}) {
        CHECK(motion({still, still, metres, true}, metres, turn, m, t));
        CHECK(near_to(m[0], 0) && near_to(m[1], 0) && t[2] > 0 && t[3] == 0);
    }
    // Un octet d'écart : arrondi du neutre, toujours immobile.
    CHECK(motion({127.0f / 255, 127.0f / 255, 5, true}, 5, turn, m, t));
    CHECK(std::fabs(m[0]) < 0.0004f && std::fabs(m[1]) < 0.0004f);
    // Objet qui bouge : sa vitesse, marqué ou non, comme avant.
    for (const bool marked : {false, true}) {
        CHECK(motion({moved, still, 5, marked}, 5, turn, m, t));
        CHECK(std::fabs(m[0] - shift) < 0.005f && near_to(m[1], 0));
        CHECK(motion({still, moved, 5, marked}, 5, turn, m, t));
        CHECK(near_to(m[0], 0) && std::fabs(m[1] + shift) < 0.005f);
    }
    // Objet caché derrière un mur, immobile ou non : le mur garde le mouvement de la caméra.
    CHECK(motion({still, still, 10, true}, 5, turn, m, t));
    CHECK(near_to(m[0], 2));
    CHECK(motion({moved, still, 10, true}, 5, turn, m, t));
    CHECK(near_to(m[0], 2));
    // Membre derrière le corps (10 % plus loin) ou devant : toujours l'objet.
    CHECK(motion({still, still, 5.5f, true}, 5, turn, m, t));
    CHECK(near_to(m[0], 0));
    CHECK(motion({still, still, 4, true}, 5, turn, m, t));
    CHECK(near_to(m[0], 0));
    std::printf("mouvements : OK\n");
    return 0;
}
