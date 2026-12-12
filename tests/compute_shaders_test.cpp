// Les deux calculs réécrits (fsr/compute_shaders.h) contre ceux du jeu, sur la carte graphique, avec des données
// tirées au hasard et, si on les donne, de vraies profondeurs relevées en jeu.
// Usage : compute_shaders_test [dossier des .cso du jeu [profondeur_r32f.raw ...]]
// Sans le dossier : vérifie la compilation et que le ratio déplace bien le résultat (une zone réduite doit donner
// le même choix qu'un écran de la taille de la zone).
#include <windows.h>

#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "fsr/compute_shaders.h"

using Microsoft::WRL::ComPtr;

#define CHECK(condition)                                                \
    do {                                                                \
        if (!(condition)) {                                             \
            std::printf("ECHEC ligne %d : %s\n", __LINE__, #condition); \
            std::exit(1);                                               \
        }                                                               \
    } while (false)
#define OK(call) CHECK(SUCCEEDED(call))

namespace {

ComPtr<ID3D11Device> g_device;
ComPtr<ID3D11DeviceContext> g_context;

struct Probe { float world[4]; float rows[4][4]; float half[4]; };
struct Choice { float index[4]; float rate[4]; };
struct Light { float a[4], b[4], c[4]; };

ComPtr<ID3DBlob> compile(const char* source, const char* ratio) {
    const D3D_SHADER_MACRO macros[] = {{"RATIO", ratio}, {nullptr, nullptr}};
    ComPtr<ID3DBlob> code, errors;
    const HRESULT result = D3DCompile(source, std::strlen(source), nullptr, macros, nullptr, "main", "cs_5_0",
                                      D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
    if (errors) std::printf("%s\n", static_cast<const char*>(errors->GetBufferPointer()));
    OK(result);
    return code;
}

ComPtr<ID3D11ComputeShader> shader(const void* code, size_t size) {
    ComPtr<ID3D11ComputeShader> out;
    OK(g_device->CreateComputeShader(code, size, nullptr, &out));
    return out;
}

ComPtr<ID3D11ComputeShader> game_shader(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    const std::string code((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    CHECK(!code.empty());
    return shader(code.data(), code.size());
}

ComPtr<ID3D11Buffer> constants(const void* data, UINT size) {
    const D3D11_BUFFER_DESC desc{size, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    const D3D11_SUBRESOURCE_DATA initial{data, 0, 0};
    ComPtr<ID3D11Buffer> out;
    OK(g_device->CreateBuffer(&desc, &initial, &out));
    return out;
}

ComPtr<ID3D11Buffer> structured(const void* data, UINT stride, UINT count, UINT bind) {
    const D3D11_BUFFER_DESC desc{stride * count, D3D11_USAGE_DEFAULT, bind, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED,
                                 stride};
    const D3D11_SUBRESOURCE_DATA initial{data, 0, 0};
    ComPtr<ID3D11Buffer> out;
    OK(g_device->CreateBuffer(&desc, data ? &initial : nullptr, &out));
    return out;
}

template <class T>
std::vector<T> read(ID3D11Buffer* buffer) {
    D3D11_BUFFER_DESC desc;
    buffer->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    ComPtr<ID3D11Buffer> copy;
    OK(g_device->CreateBuffer(&desc, nullptr, &copy));
    g_context->CopyResource(copy.Get(), buffer);
    D3D11_MAPPED_SUBRESOURCE map;
    OK(g_context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &map));
    std::vector<T> out(desc.ByteWidth / sizeof(T));
    std::memcpy(out.data(), map.pData, out.size() * sizeof(T));
    g_context->Unmap(copy.Get(), 0);
    return out;
}

// Une scène : profondeur linéaire / 9999,9 comme dans le jeu, constantes relevées en jeu.
struct Scene {
    UINT width = 0, height = 0;
    std::vector<float> depth;
    ComPtr<ID3D11ShaderResourceView> view;
    ComPtr<ID3D11Buffer> b0, size, target, params, camera;

    void upload() {
        const D3D11_TEXTURE2D_DESC desc{width, height, 1, 1, DXGI_FORMAT_R32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT,
                                        D3D11_BIND_SHADER_RESOURCE, 0, 0};
        const D3D11_SUBRESOURCE_DATA initial{depth.data(), width * 4, 0};
        ComPtr<ID3D11Texture2D> texture;
        OK(g_device->CreateTexture2D(&desc, &initial, &texture));
        OK(g_device->CreateShaderResourceView(texture.Get(), nullptr, &view));
        float scene[64]{};
        scene[16] = 1.2063f;
        scene[21] = 2.1445f;
        scene[26] = -1;
        scene[27] = -0.1f;
        scene[30] = -1;
        b0 = constants(scene, sizeof(scene));
        const UINT sizes[4] = {width, height, width * height, 0};
        size = constants(sizes, 16);
        const float targets[4] = {0.5f / width, 0.5f / height, static_cast<float>(width), static_cast<float>(height)};
        target = constants(targets, 16);
        float tiles[32]{};
        tiles[12] = static_cast<float>((width + 31) / 32);
        tiles[13] = static_cast<float>((height + 29) / 30);
        params = constants(tiles, sizeof(tiles));
        const float cameras[4] = {0.1f, 9999.900391f, 0.828991f, 0.466308f};
        camera = constants(cameras, 16);
    }
};

Scene random_scene(UINT width, UINT height, std::mt19937& random) {
    // Plans inclinés, marches et ciel, pour des groupes plats comme des groupes à bords.
    Scene scene;
    scene.width = width;
    scene.height = height;
    scene.depth.resize(static_cast<size_t>(width) * height);
    std::uniform_real_distribution<float> unit(0, 1);
    float blocks[12][5];
    for (auto& b : blocks) {
        b[0] = unit(random); b[1] = unit(random); b[2] = b[0] + unit(random) * 0.3f; b[3] = b[1] + unit(random) * 0.4f;
        b[4] = std::exp(unit(random) * 6);
    }
    for (UINT y = 0; y < height; ++y) {
        for (UINT x = 0; x < width; ++x) {
            const float u = static_cast<float>(x) / width, v = static_cast<float>(y) / height;
            float z = v > 0.45f ? 1.6f / (v - 0.449f) : 9000.0f;
            for (const auto& b : blocks) {
                if (u > b[0] && u < b[2] && v > b[1] && v < b[3]) z = (std::min)(z, b[4] * (1 + 0.2f * u));
            }
            scene.depth[static_cast<size_t>(y) * width + x] = z / 9999.9f;
        }
    }
    scene.upload();
    return scene;
}

Scene captured_scene(const std::string& path) {
    Scene scene;
    std::ifstream file(path, std::ios::binary);
    std::string header;
    std::getline(file, header);
    int format = 0;
    UINT pitch = 0;
    CHECK(sscanf_s(header.c_str(), "NFSR %d %u %u %u", &format, &scene.width, &scene.height, &pitch) == 4 && format == 41);
    scene.depth.resize(static_cast<size_t>(scene.width) * scene.height);
    std::vector<char> row(pitch);
    for (UINT y = 0; y < scene.height; ++y) {
        file.read(row.data(), pitch);
        std::memcpy(&scene.depth[static_cast<size_t>(y) * scene.width], row.data(), scene.width * 4ull);
    }
    scene.upload();
    return scene;
}

std::vector<Probe> random_probes(int count, std::mt19937& random) {
    std::vector<Probe> out(count);
    std::uniform_real_distribution<float> unit(-1, 1);
    for (Probe& p : out) {
        const float angle = unit(random) * 3.14159f, tilt = unit(random) * 0.6f;
        const float c = std::cos(angle), s = std::sin(angle), ct = std::cos(tilt), st = std::sin(tilt);
        const float m[3][3] = {{c, st * s, ct * s}, {0, ct, -st}, {-s, st * c, ct * c}};
        const float center[3] = {unit(random) * 90, unit(random) * 20, -60 + unit(random) * 120};
        for (int i = 0; i < 3; ++i) {
            float offset = 0;
            for (int k = 0; k < 3; ++k) {
                p.rows[i][k] = m[i][k];
                offset -= m[i][k] * center[k];
            }
            p.rows[i][3] = offset;
            p.half[i] = 2 + 14 * std::abs(unit(random));
        }
        p.rows[3][3] = 1;
        p.world[3] = unit(random) > -0.9f ? 1.0f : 0.0f;
    }
    if (count > 6) out[5] = out[2];  // deux sondes identiques : l'ordre doit départager comme dans le jeu
    return out;
}

void dispatch(ID3D11ComputeShader* cs, const Scene& scene, ID3D11ShaderResourceView* list, UINT slot,
              ID3D11UnorderedAccessView* output, bool lights, UINT x, UINT y) {
    ID3D11Buffer* buffers[] = {scene.b0.Get(), lights ? scene.params.Get() : scene.size.Get(), scene.target.Get(),
                               scene.camera.Get()};
    const UINT registers[] = {0, 2, 12, 13};
    for (int i = 0; i < 4; ++i) g_context->CSSetConstantBuffers(registers[i], 1, &buffers[i]);
    g_context->CSSetShaderResources(0, 1, scene.view.GetAddressOf());
    g_context->CSSetShaderResources(slot, 1, &list);
    g_context->CSSetUnorderedAccessViews(0, 1, &output, nullptr);
    g_context->CSSetShader(cs, nullptr, 0);
    g_context->Dispatch(x, y, 1);
    ID3D11UnorderedAccessView* none = nullptr;
    g_context->CSSetUnorderedAccessViews(0, 1, &none, nullptr);
}

struct Output {
    ComPtr<ID3D11Buffer> buffer;
    ComPtr<ID3D11UnorderedAccessView> view;
    Output(UINT stride, UINT count) {
        buffer = structured(nullptr, stride, count, D3D11_BIND_UNORDERED_ACCESS);
        OK(g_device->CreateUnorderedAccessView(buffer.Get(), nullptr, &view));
    }
};

double milliseconds(ID3D11ComputeShader* cs, const Scene& scene, ID3D11ShaderResourceView* list, UINT slot,
                    ID3D11UnorderedAccessView* output, bool lights, UINT x, UINT y) {
    std::vector<double> times;
    for (int round = 0; round < 15; ++round) {
        const D3D11_QUERY_DESC stamp{D3D11_QUERY_TIMESTAMP, 0}, disjoint{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
        ComPtr<ID3D11Query> a, b, d;
        OK(g_device->CreateQuery(&stamp, &a));
        OK(g_device->CreateQuery(&stamp, &b));
        OK(g_device->CreateQuery(&disjoint, &d));
        g_context->Begin(d.Get());
        g_context->End(a.Get());
        for (int i = 0; i < 20; ++i) dispatch(cs, scene, list, slot, output, lights, x, y);
        g_context->End(b.Get());
        g_context->End(d.Get());
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT info;
        UINT64 start, end;
        while (g_context->GetData(d.Get(), &info, sizeof(info), 0) != S_OK) {}
        while (g_context->GetData(a.Get(), &start, sizeof(start), 0) != S_OK) {}
        while (g_context->GetData(b.Get(), &end, sizeof(end), 0) != S_OK) {}
        times.push_back(static_cast<double>(end - start) * 1000.0 / static_cast<double>(info.Frequency) / 20);
    }
    std::sort(times.begin(), times.end());
    return times[times.size() / 2];
}

// Différences entre deux choix de sondes : indices différents, et plus grand écart des taux.
void compare(const std::vector<Choice>& a, const std::vector<Choice>& b, size_t& different, float& worst) {
    different = 0;
    worst = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::memcmp(a[i].index, b[i].index, sizeof(a[i].index)) != 0) ++different;
        for (int k = 0; k < 4; ++k) worst = (std::max)(worst, std::abs(a[i].rate[k] - b[i].rate[k]));
    }
}

ComPtr<ID3D11ShaderResourceView> list_view(ID3D11Buffer* buffer) {
    ComPtr<ID3D11ShaderResourceView> view;
    OK(g_device->CreateShaderResourceView(buffer, nullptr, &view));
    return view;
}

// Les listes de la tuile : deux ensembles (avant 0xffff, puis avant 0xfffe) ; l'ordre dépend de la carte.
std::pair<std::set<UINT>, std::set<UINT>> tile(const std::vector<UINT>& data, size_t start) {
    std::pair<std::set<UINT>, std::set<UINT>> out;
    size_t i = start;
    for (; data[i] != 0xffff; ++i) out.first.insert(data[i]);
    for (++i; data[i] != 0xfffe; ++i) out.second.insert(data[i]);
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &g_device,
                                 nullptr, &g_context))) {
        std::printf("ignoré : pas de carte graphique\n");
        return 0;
    }
    std::mt19937 random(7);
    const auto probes_code = compile(compute_shaders::kProbes, "1.0"), lights_code = compile(compute_shaders::kLights, "1.0");
    const auto probes_fast = shader(probes_code->GetBufferPointer(), probes_code->GetBufferSize());
    const auto lights_same = shader(lights_code->GetBufferPointer(), lights_code->GetBufferSize());
    const auto probes_half_code = compile(compute_shaders::kProbes, "2.0"),
               lights_half_code = compile(compute_shaders::kLights, "2.0");
    const auto probes_half = shader(probes_half_code->GetBufferPointer(), probes_half_code->GetBufferSize());
    const auto lights_half = shader(lights_half_code->GetBufferPointer(), lights_half_code->GetBufferSize());

    std::vector<Light> lights(200);
    std::uniform_real_distribution<float> unit(-1, 1);
    for (Light& light : lights) {
        light.a[3] = 1 + 8 * std::abs(unit(random));
        light.b[0] = unit(random) * 40;
        light.b[1] = unit(random) * 15;
        light.b[2] = -50 + unit(random) * 55;
    }
    const auto light_buffer = structured(lights.data(), 48, 200, D3D11_BIND_SHADER_RESOURCE);
    const auto light_list = list_view(light_buffer.Get());

    // Zone réduite : la moitié d'un écran 1280x720 contre un écran 640x360 de même contenu.
    {
        const Scene reduced = random_scene(640, 360, random);
        Scene large;
        large.width = 1280;
        large.height = 720;
        large.depth.assign(1280 * 720, 0.9f);
        for (UINT y = 0; y < 360; ++y) std::memcpy(&large.depth[y * 1280ull], &reduced.depth[y * 640ull], 640 * 4);
        large.upload();
        const auto probes = random_probes(100, random);
        const auto list = list_view(structured(probes.data(), 96, 100, D3D11_BIND_SHADER_RESOURCE).Get());
        Output a(32, 640 * 360), b(32, 1280 * 720);
        dispatch(probes_fast.Get(), reduced, list.Get(), 1, a.view.Get(), false, 20, 20);
        dispatch(probes_half.Get(), large, list.Get(), 1, b.view.Get(), false, 20, 20);
        const auto left = read<Choice>(a.buffer.Get()), all = read<Choice>(b.buffer.Get());
        std::vector<Choice> right(left.size());
        for (UINT y = 0; y < 360; ++y) std::memcpy(&right[y * 640ull], &all[y * 1280ull], 640 * sizeof(Choice));
        size_t different;
        float worst;
        compare(left, right, different, worst);
        std::printf("zone réduite, sondes : %zu pixels différents, écart %g\n", different, worst);
        CHECK(different == 0 && worst < 1e-5f);
        Output c(4, 40 * 24 * 202), d(4, 40 * 24 * 202);
        dispatch(lights_same.Get(), reduced, light_list.Get(), 5, c.view.Get(), true, 20, 12);
        dispatch(lights_half.Get(), large, light_list.Get(), 5, d.view.Get(), true, 20, 12);
        const auto near_lists = read<UINT>(c.buffer.Get()), far_lists = read<UINT>(d.buffer.Get());
        size_t wrong = 0, total = 0;
        for (UINT y = 0; y < 12; ++y) {
            for (UINT x = 0; x < 20; ++x) {
                const auto one = tile(near_lists, (y * 20 + x) * 202), two = tile(far_lists, (y * 40 + x) * 202);
                wrong += one != two;
                total += one.first.size() + one.second.size();
            }
        }
        std::printf("zone réduite, lumières : %zu tuiles différentes, %zu lumières en tout\n", wrong, total);
        CHECK(wrong == 0 && total > 0);
    }
    if (argc < 2) {
        std::printf("comparaison au jeu ignorée : dossier des shaders non donné\n");
        return 0;
    }
    const std::string folder = argv[1];
    const auto game_probes = game_shader(folder + "/11e6397451c64d43.cso");
    const auto game_lights = game_shader(folder + "/3d6ebaa85147b6ef.cso");
    std::vector<std::pair<std::string, Scene>> scenes;
    scenes.emplace_back("hasard 1", random_scene(2560, 1440, random));
    scenes.emplace_back("hasard 2", random_scene(1920, 1080, random));
    for (int i = 2; i < argc; ++i) scenes.emplace_back(argv[i] + (std::max<size_t>)(std::strlen(argv[i]), 34) - 34, captured_scene(argv[i]));
    for (auto& [name, scene] : scenes) {
        const UINT gx = (scene.width + 31) / 32, gy = (scene.height + 17) / 18, ty = (scene.height + 29) / 30;
        for (const int count : {0, 1, 16, 64, 128, 600}) {
            const auto probes = random_probes((std::max)(count, 1), random);
            auto data = probes;
            if (count == 0) data[0].world[3] = 0;
            const auto list = list_view(structured(data.data(), 96, static_cast<UINT>(data.size()), D3D11_BIND_SHADER_RESOURCE).Get());
            Output a(32, scene.width * scene.height), b(32, scene.width * scene.height);
            dispatch(game_probes.Get(), scene, list.Get(), 1, a.view.Get(), false, gx, gy);
            dispatch(probes_fast.Get(), scene, list.Get(), 1, b.view.Get(), false, gx, gy);
            size_t different;
            float worst;
            compare(read<Choice>(a.buffer.Get()), read<Choice>(b.buffer.Get()), different, worst);
            const double before = milliseconds(game_probes.Get(), scene, list.Get(), 1, a.view.Get(), false, gx, gy);
            const double after = milliseconds(probes_fast.Get(), scene, list.Get(), 1, b.view.Get(), false, gx, gy);
            std::printf("%-36s %3d sondes : %zu pixels différents, écart %g, %.3f ms -> %.3f ms\n", name.c_str(), count,
                        different, worst, before, after);
            CHECK(different <= scene.width * scene.height / 100000 && worst < 1e-2f);
        }
        const UINT tiles = gx * ty;
        Output c(4, tiles * 202), d(4, tiles * 202);
        dispatch(game_lights.Get(), scene, light_list.Get(), 5, c.view.Get(), true, gx, ty);
        dispatch(lights_same.Get(), scene, light_list.Get(), 5, d.view.Get(), true, gx, ty);
        const auto one = read<UINT>(c.buffer.Get()), two = read<UINT>(d.buffer.Get());
        size_t wrong = 0;
        for (UINT t = 0; t < tiles; ++t) wrong += tile(one, t * 202ull) != tile(two, t * 202ull);
        const double before = milliseconds(game_lights.Get(), scene, light_list.Get(), 5, c.view.Get(), true, gx, ty);
        const double after = milliseconds(lights_same.Get(), scene, light_list.Get(), 5, d.view.Get(), true, gx, ty);
        std::printf("%-36s lumières : %zu tuiles différentes sur %u, %.3f ms -> %.3f ms\n", name.c_str(), wrong, tiles,
                    before, after);
        CHECK(wrong == 0);
    }
    std::printf("ok\n");
    return 0;
}
