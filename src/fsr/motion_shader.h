// Code HLSL des mouvements donnés à FSR et à la génération d'images. À part pour être essayé hors jeu.
#pragma once

namespace fsr {

// Recopie la profondeur en flottant et calcule d'où venait chaque pixel (mouvement de la caméra seul).
constexpr char kMotionShader[] = R"(
cbuffer Constants : register(b0) {
    row_major float4x4 reprojection;
    float2 size;
    float2 jitter;
    uint moving;
    float2 vel_extent;  // P4 : taille, en texels, de la zone de la cible de vitesse qui couvre la zone de rendu
    uint use_velocity;
    float vel_scale;    // P4 : durée de l'image / 1/60 s (la vitesse du jeu vaut pour un pas de 60 Hz)
    float2 source;      // zone lue dans la profondeur ; égale à size, sauf préparation réduite (Inputs::coarse)
};
Texture2D<float> depth_in : register(t0);
Texture2D<float4> velocity_in : register(t1);
RWTexture2D<float> depth_out : register(u0);
RWTexture2D<float2> motion_out : register(u1);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= uint2(size))) {
        return;
    }
    const uint2 from = min(uint2((float2(id.xy) + 0.5) * (source / size)), uint2(source) - 1);
    const float2 uv = (float2(from) + 0.5 - jitter) / source;
    const float z = depth_in[from];
    depth_out[id.xy] = z;
    float2 motion = 0;
    if (moving) {
        // Le pixel jittéré montre le point qui, sans jitter, tomberait en (centre - jitter).
        const float4 before = mul(reprojection, float4(uv.x * 2 - 1, 1 - uv.y * 2, z, 1));
        if (before.w > 1e-6) {
            motion = (float2(before.x, -before.y) / before.w * 0.5 + 0.5 - uv) * size;  // en pixels
        }
    }
    if (use_velocity) {
        // Vitesse des objets du jeu (RGBA8, neutre à 128) : position courante moins précédente, en NDC, multipliée
        // par 10 puis codée 0,5 + 2 x. FSR veut l'inverse (précédente moins courante), en pixels, y vers le bas.
        // La vitesse de la caméra n'est pas dans cette cible (shader neutralisé) : un pixel non neutre est un objet.
        const uint2 extent = uint2(vel_extent);
        const uint2 texel = min(uint2(max(uv, 0) * vel_extent), extent - 1);
        const float4 object = velocity_in[texel];
        const float2 delta = object.xy * 255.0 - 128.0;
        const bool moves = any(abs(delta) > 1.0);
        bool ours = moves;
        if (object.z > 0) {
            // Pixel marqué par kObjectVelocityPixel : sa vitesse vaut aussi quand elle est neutre (2B suivie par la
            // caméra ne bouge pas à l'écran). La marque donne la distance de l'objet : le jeu dessine aussi dans cette
            // cible les objets cachés, et le décor devant eux garde le mouvement de la caméra. Marge d'un quart de la
            // distance : les membres d'un même personnage se recouvrent sans ordre.
            const float nearness = exp2((object.z * 255.0 - 1.0) / 254.0 * 20.0 - 20.0);
            ours = nearness > (1 - z) * 0.8;
        }
        if (ours) {
            const float2 ndc = moves ? delta / 255.0 / 20.0 * vel_scale : 0;
            motion = float2(-ndc.x * size.x * 0.5, ndc.y * size.y * 0.5);
        }
    }
    motion_out[id.xy] = motion;
}
)";

// Remplace le pixel shader de la vitesse des objets du jeu (`f69e587412ba4850`, qui recopie la vitesse et met zéro dans
// le bleu). Le bleu, que le jeu ne lit pas, marque ici les pixels d'objets : 1 à 255 selon le logarithme de 1 - z (z :
// profondeur du jeu), qui diminue quand l'objet s'éloigne.
constexpr char kObjectVelocityPixel[] = R"(
float4 main(float4 position : SV_Position, float4 velocity : TEXCOORD1) : SV_Target {
    const float nearness = saturate(log2(max(1 - position.z, 1e-6)) / 20.0 + 1.0);
    return float4(velocity.xy, (1 + round(254 * nearness)) / 255.0, 0);
}
)";

}  // namespace fsr
