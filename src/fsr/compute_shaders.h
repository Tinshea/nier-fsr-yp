// Deux calculs du jeu réécrits (notes/bench/b4.md, « Reflection probes and local lights »). Mêmes ressources, mêmes
// constantes, mêmes sorties. RATIO est le ratio d'agrandissement : 1 redonne le résultat du jeu ; au-dessus, la
// position de chaque pixel est calculée pour la zone de rendu (P2), alors que le jeu la croit plein écran.
#pragma once

namespace compute_shaders {

// cs 11e6397451c64d43 : les deux sondes de reflet les plus proches de chaque pixel. Le jeu teste toutes les sondes
// pour chaque pixel. Ici, chaque groupe de 32x18 pixels écarte d'abord celles qui ne peuvent être parmi les deux
// premières pour aucun de ses pixels : la boîte englobante du groupe donne à chaque sonde une distance minimale et
// une maximale, et une sonde dont le minimum dépasse la deuxième plus petite distance maximale est exclue.
// Le calcul par pixel est celui du jeu, dans le même ordre : le résultat est le même.
inline constexpr char kProbes[] = R"(
cbuffer Scene : register(b0) { float4x4 view; float4 proj[4]; };
cbuffer Size : register(b2) { uint4 size; };
cbuffer Camera : register(b13) { float4 camera; };
struct Probe { float4 world; float4 to_volume[4]; float4 half_extents; };
struct Choice { float4 index; float4 rate; };
Texture2D<float4> depth : register(t0);
StructuredBuffer<Probe> probes : register(t1);
RWStructuredBuffer<Choice> choices : register(u0);

#define MAX_PROBES 512
groupshared uint gs_near, gs_far, gs_first, gs_first_count, gs_second;
groupshared uint gs_low[MAX_PROBES];
groupshared uint gs_high[MAX_PROBES];
groupshared uint gs_mask[MAX_PROBES / 32];

float2 render_size() { return RATIO > 1.0 ? ceil(float2(size.xy) / RATIO - 0.001) : float2(size.xy); }

void keep(float value, uint i, inout float2 best, inout int2 index) {
    if (value < best.y) {
        if (value < best.x) {
            best = float2(value, best.x);
            index = int2(i, index.x);
        } else {
            best.y = value;
            index.y = i;
        }
    }
}

float distance_to(Probe p, float4 position) {
    float3 local = float3(dot(position, p.to_volume[0]), dot(position, p.to_volume[1]), dot(position, p.to_volume[2]));
    float3 inside = min(p.half_extents.xyz, max(local, -p.half_extents.xyz));
    float3 away = inside - local;
    return dot(away, away) + 1.0;
}

[numthreads(32, 18, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint local : SV_GroupIndex) {
    const uint cell = id.y * size.x + id.x;
    const bool valid = cell < size.z;
    uint count, stride;
    probes.GetDimensions(count, stride);
    const bool cull = count <= MAX_PROBES;

    if (local == 0) {
        gs_near = 0xffffffff; gs_far = 0; gs_first = 0xffffffff; gs_first_count = 0; gs_second = 0xffffffff;
    }
    if (local < MAX_PROBES / 32) gs_mask[local] = 0;
    GroupMemoryBarrierWithGroupSync();

    float z = 10000.0;
    if (valid) {
        z = depth.Load(int3(id.xy, 0)).x * camera.y + camera.x;
        if (z < 2000.0) {
            InterlockedMin(gs_near, asuint(max(z, 0.0)));
            InterlockedMax(gs_far, asuint(max(z, 0.0)));
        }
    }
    GroupMemoryBarrierWithGroupSync();

    const float2 extent = render_size() * 0.5;
    const float2 inverse_projection = float2(1.0 / proj[0].x, 1.0 / proj[1].y);
    const bool any_pixel = gs_near <= gs_far;
    if (cull && any_pixel) {
        // Boîte du groupe dans l'espace de la vue.
        const float near = asfloat(gs_near), far = asfloat(gs_far);
        const float2 a = (float2(group.xy * uint2(32, 18)) / extent - 1.0) * float2(1, -1) * inverse_projection;
        const float2 b = (float2(group.xy * uint2(32, 18) + uint2(31, 17)) / extent - 1.0) * float2(1, -1)
                         * inverse_projection;
        const float2 low = min(min(a * near, a * far), min(b * near, b * far));
        const float2 high = max(max(a * near, a * far), max(b * near, b * far));
        const float4 center = float4((low + high) * 0.5, -(near + far) * 0.5, 1.0);
        const float3 reach = float3((high - low) * 0.5, (far - near) * 0.5);
        for (uint i = local; i < count; i += 576) {
            const Probe p = probes[i];
            float lower = 1e9, upper = 1e9;
            if (p.world.w != 0.0) {
                const float3 c = float3(dot(center, p.to_volume[0]), dot(center, p.to_volume[1]),
                                        dot(center, p.to_volume[2]));
                const float3 r = float3(dot(reach, abs(p.to_volume[0].xyz)), dot(reach, abs(p.to_volume[1].xyz)),
                                        dot(reach, abs(p.to_volume[2].xyz))) + 0.01 + 1e-5 * far;
                const float3 l = max(abs(c) - r - p.half_extents.xyz, 0.0);
                const float3 h = max(abs(c) + r - p.half_extents.xyz, 0.0);
                lower = dot(l, l);
                upper = dot(h, h) + 0.01;
                // Demi-taille négative : le jeu fait un autre calcul, la sonde est gardée.
                if (any(p.half_extents.xyz < 0.0)) { lower = 0.0; upper = 1e9; }
            }
            gs_low[i] = asuint(lower);
            gs_high[i] = asuint(upper);
            InterlockedMin(gs_first, asuint(upper));
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (cull && any_pixel) {
        for (uint i = local; i < count; i += 576) {
            if (gs_high[i] == gs_first) InterlockedAdd(gs_first_count, 1);
            else InterlockedMin(gs_second, gs_high[i]);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (cull && any_pixel) {
        const uint limit = gs_first_count >= 2 ? gs_first : gs_second;
        for (uint i = local; i < count; i += 576) {
            // 1e9 : sonde éteinte. Les distances sont positives : leurs bits se comparent comme des entiers.
            if (gs_low[i] <= limit && gs_low[i] < asuint(1e9)) InterlockedOr(gs_mask[i / 32], 1u << (i % 32));
        }
    }
    GroupMemoryBarrierWithGroupSync();

    if (!valid) return;
    float2 best = 10000.0;
    int2 index = -1;
    if (z < 2000.0) {
        const float2 screen = float2(float(id.x) * (1.0 / extent.x) + -1.0, float(id.y) * (-1.0 / extent.y) + 1.0);
        const float4 position = float4(inverse_projection * (z * screen), -z, 1.0);
        if (cull) {
            for (uint word = 0; word < (count + 31) / 32; ++word) {
                uint bits = gs_mask[word];
                [loop] while (bits != 0) {
                    const uint i = word * 32 + firstbitlow(bits);
                    bits &= bits - 1;
                    keep(distance_to(probes[i], position), i, best, index);
                }
            }
        } else {
            [loop] for (uint i = 0; i < count; ++i) {
                if (probes[i].world.w != 0.0) keep(distance_to(probes[i], position), i, best, index);
            }
        }
    }
    Choice choice;
    choice.index = 0;
    choice.rate = float4(1, 0, 0, 0);
    if (index.x >= 0) choice.index.x = float(index.x);
    if (index.y >= 0) {
        const float total = max((index.x >= 0 ? best.x : 0.0) + best.y, 0.01);
        choice.rate.x = 1.0 - best.x / total;
        choice.index.y = float(index.y);
        choice.rate.y = 1.0 - best.y / total;
    }
    choices[cell] = choice;
}
)";

// cs 3d6ebaa85147b6ef : lumières locales de chaque tuile de 32x30 pixels. Même calcul que le jeu ; seule la taille
// de l'écran devient celle de la zone de rendu.
inline constexpr char kLights[] = R"(
cbuffer Scene : register(b0) { float4x4 view; float4 proj[4]; };
cbuffer Params : register(b2) { float4 unused[3]; float4 tiles; };
cbuffer Target : register(b12) { float4 target; };
cbuffer Camera : register(b13) { float4 camera; };
struct Light { float4 a; float4 b; float4 c; };
Texture2D<float4> depth : register(t0);
StructuredBuffer<Light> lights : register(t5);
RWStructuredBuffer<uint> lists : register(u0);
groupshared uint gs_near, gs_far, gs_count, gs_count_other;
groupshared uint gs_list[512];
groupshared uint gs_other[512];

[numthreads(32, 30, 1)]
void main(uint3 group : SV_GroupID, uint3 inside : SV_GroupThreadID, uint3 id : SV_DispatchThreadID) {
    const float2 extent = RATIO > 1.0 ? ceil(target.zw / RATIO - 0.001) : target.zw;
    const uint2 pixels = uint2(extent);
    const uint columns = uint(tiles.x);
    const uint local = inside.y * 32 + inside.x;
    uint count, stride;
    lights.GetDimensions(count, stride);
    if (local == 0) { gs_near = 0x7f7fffff; gs_far = 0; gs_count = 0; gs_count_other = 0; }
    GroupMemoryBarrierWithGroupSync();
    if (id.x < pixels.x && id.y < pixels.y) {
        const float z = depth.Load(int3(id.xy, 0)).x * camera.y + camera.x;
        InterlockedMin(gs_near, asuint(z));
        InterlockedMax(gs_far, asuint(z));
    }
    GroupMemoryBarrierWithGroupSync();
    const float near = asfloat(gs_near), far = asfloat(gs_far);
    const float2 scale = extent * float2(1.0 / 64.0, 1.0 / 60.0);
    const float2 middle = scale - float2(group.xy);
    const float2 slope = scale * float2(proj[0].x, proj[1].y);
    // Les quatre plans de la tuile, dans la vue (x ou y, puis z).
    const float2 right = normalize(float2(-slope.x, middle.x - 1.0));
    const float2 left = normalize(float2(slope.x, -middle.x));
    const float2 top = normalize(float2(slope.y, middle.y - 1.0));
    const float2 bottom = normalize(float2(-slope.y, -middle.y));
    for (uint i = local; i < count; i += 960) {
        // Octets 12 à 27 de la lumière : rayon, puis position dans la vue.
        const float4 sphere = float4(lights[i].a.w, lights[i].b.xyz);
        const float radius = -sphere.x;
        if (dot(right, sphere.yw) >= radius && dot(left, sphere.yw) >= radius && dot(top, sphere.zw) >= radius &&
            dot(bottom, sphere.zw) >= radius && far + sphere.w >= radius) {
            uint at;
            if (-sphere.w - near >= radius) {
                InterlockedAdd(gs_count, 1, at);
                gs_list[at] = i;
            } else {
                InterlockedAdd(gs_count_other, 1, at);
                gs_other[at] = i;
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();
    const uint start = (group.y * columns + group.x) * (count + 2);
    for (uint j = local; j < gs_count; j += 960) lists[start + j] = gs_list[j];
    lists[start + gs_count] = 0xffff;
    for (uint k = local; k < gs_count_other; k += 960) lists[start + gs_count + 1 + k] = gs_other[k];
    lists[start + gs_count + gs_count_other + 1] = 0xfffe;
}
)";

}  // namespace compute_shaders
