#include "capture/shader_patch.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>

#include <d3dcompiler.h>
#include <wrl/client.h>

#include "capture/shadow_mask_vs.inc"
#include "fsr/motion_shader.h"

namespace capture::shader_patch {
namespace {

constexpr uint32_t kCustomData = 0x35, kTemps = 0x68, kMul = 0x38, kMad = 0x32, kGe = 0x1D, kFirstDeclaration = 0x58;
constexpr uint32_t kInput = 1, kTemp = 0;

uint32_t rotl(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }

void transform(uint32_t state[4], const uint8_t* block) {
    static const int shifts[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                                   5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                                   4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                                   6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
    uint32_t m[16];
    std::memcpy(m, block, 64);
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    for (int i = 0; i < 64; ++i) {
        uint32_t f;
        int g;
        if (i < 16) {
            f = (b & c) | (~b & d);
            g = i;
        } else if (i < 32) {
            f = (d & b) | (~d & c);
            g = (5 * i + 1) % 16;
        } else if (i < 48) {
            f = b ^ c ^ d;
            g = (3 * i + 5) % 16;
        } else {
            f = c ^ (b | ~d);
            g = (7 * i) % 16;
        }
        const uint32_t k = static_cast<uint32_t>(std::floor(std::fabs(std::sin(static_cast<double>(i + 1))) * 4294967296.0));
        f = f + a + k + m[g];
        a = d;
        d = c;
        c = b;
        b = b + rotl(f, shifts[i]);
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
}

struct Instruction {
    size_t at, length;
    uint32_t opcode;
};

bool decode(const std::vector<uint32_t>& tokens, std::vector<Instruction>& out) {
    for (size_t i = 2; i < tokens.size();) {
        const uint32_t op = tokens[i] & 0x7FF;
        const size_t length = op == kCustomData ? (i + 1 < tokens.size() ? tokens[i + 1] : 0) : (tokens[i] >> 24) & 0x7F;
        if (length == 0 || i + length > tokens.size()) {
            return false;
        }
        out.push_back({i, length, op});
        i += length;
    }
    return true;
}

}  // namespace

uint64_t fingerprint(const void* code, size_t size) {
    const auto* bytes = static_cast<const uint8_t*>(code);
    uint64_t hash = 1469598103934665603ull;
    for (size_t i = 0; i < size; ++i) {
        hash = (hash ^ bytes[i]) * 1099511628211ull;
    }
    return hash;
}

void container_checksum(const uint8_t* data, size_t size, uint8_t out[16]) {
    const uint8_t* body = data + 20;
    const size_t length = size - 20;
    const uint32_t bits = static_cast<uint32_t>(length * 8);
    const uint32_t bits2 = (bits >> 2) | 1;
    uint32_t state[4] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476};
    const size_t full = length - (length & 63);
    for (size_t i = 0; i < full; i += 64) {
        transform(state, body + i);
    }
    const size_t left = length - full;
    uint8_t block[64] = {};
    if (left >= 56) {
        std::memcpy(block, body + full, left);
        block[left] = 0x80;
        transform(state, block);
        std::memset(block, 0, 64);
        std::memcpy(block, &bits, 4);
        std::memcpy(block + 60, &bits2, 4);
    } else {
        std::memcpy(block, &bits, 4);
        std::memcpy(block + 4, body + full, left);
        block[4 + left] = 0x80;
        std::memcpy(block + 60, &bits2, 4);
    }
    transform(state, block);
    std::memcpy(out, state, 16);
}

namespace {

constexpr uint32_t kMovOp = 0x36, kNopOp = 0x3A, kSaturateBit = 0x2000;

// Remplace l'instruction `inst` par un `mov` d'une destination et d'un immédiat à quatre composantes, suivi de
// `nop` pour garder la même longueur. `dst` : jeton de destination puis son indice (2 mots).
bool replace_with_mov_imm(std::vector<uint32_t>& tokens, const Instruction& inst, const uint32_t dst[2],
                          const float value[4]) {
    if (inst.length < 8) {
        return false;
    }
    tokens[inst.at] = kMovOp | (8u << 24);
    tokens[inst.at + 1] = dst[0];
    tokens[inst.at + 2] = dst[1];
    tokens[inst.at + 3] = 2u | (4u << 12);
    for (size_t k = 0; k < 4; ++k) {
        std::memcpy(&tokens[inst.at + 4 + k], &value[k], 4);
    }
    for (size_t k = 8; k < inst.length; ++k) {
        tokens[inst.at + k] = kNopOp | (1u << 24);
    }
    return true;
}

// Lit un shader DXBC du type de programme voulu (0 pixel, 1 vertex), laisse `edit` en retoucher le code, puis
// reconstruit le conteneur avec sa somme de contrôle.
bool rewrite_code(const void* code, size_t size, uint32_t program,
                  const std::function<bool(std::vector<uint32_t>&, const std::vector<Instruction>&)>& edit,
                  std::vector<uint8_t>& out) {
    const auto* data = static_cast<const uint8_t*>(code);
    if (size < 36 || std::memcmp(data, "DXBC", 4) != 0) {
        return false;
    }
    uint32_t chunk_count = 0;
    std::memcpy(&chunk_count, data + 28, 4);
    if (chunk_count == 0 || chunk_count > 32 || 32 + 4 * static_cast<size_t>(chunk_count) > size) {
        return false;
    }
    const size_t header = 32 + 4 * static_cast<size_t>(chunk_count);
    struct Chunk {
        char tag[4];
        std::vector<uint8_t> payload;
    };
    std::vector<Chunk> chunks;
    int code_chunk = -1;
    for (uint32_t i = 0; i < chunk_count; ++i) {
        uint32_t offset = 0, length = 0;
        std::memcpy(&offset, data + 32 + 4 * i, 4);
        if (offset + 8ull > size) {
            return false;
        }
        std::memcpy(&length, data + offset + 4, 4);
        if (offset + 8ull + length > size) {
            return false;
        }
        Chunk chunk;
        std::memcpy(chunk.tag, data + offset, 4);
        chunk.payload.assign(data + offset + 8, data + offset + 8 + length);
        if (!std::memcmp(chunk.tag, "SHDR", 4) || !std::memcmp(chunk.tag, "SHEX", 4)) {
            code_chunk = static_cast<int>(i);
        }
        chunks.push_back(std::move(chunk));
    }
    if (code_chunk < 0 || chunks[code_chunk].payload.size() % 4) {
        return false;
    }
    std::vector<uint32_t> tokens(chunks[code_chunk].payload.size() / 4);
    std::memcpy(tokens.data(), chunks[code_chunk].payload.data(), chunks[code_chunk].payload.size());
    if (tokens.size() < 4 || (tokens[0] >> 16) != program) {
        return false;
    }
    std::vector<Instruction> all;
    if (!decode(tokens, all) || !edit(tokens, all)) {
        return false;
    }
    chunks[code_chunk].payload.resize(tokens.size() * 4);
    std::memcpy(chunks[code_chunk].payload.data(), tokens.data(), tokens.size() * 4);

    std::vector<uint8_t> result(header, 0);
    std::memcpy(result.data(), data, header);
    std::vector<uint32_t> offsets;
    for (const Chunk& chunk : chunks) {
        offsets.push_back(static_cast<uint32_t>(result.size()));
        const uint32_t length = static_cast<uint32_t>(chunk.payload.size());
        result.insert(result.end(), chunk.tag, chunk.tag + 4);
        result.insert(result.end(), reinterpret_cast<const uint8_t*>(&length),
                      reinterpret_cast<const uint8_t*>(&length) + 4);
        result.insert(result.end(), chunk.payload.begin(), chunk.payload.end());
    }
    const uint32_t total = static_cast<uint32_t>(result.size());
    std::memcpy(result.data() + 24, &total, 4);
    std::memcpy(result.data() + 32, offsets.data(), offsets.size() * 4);
    container_checksum(result.data(), result.size(), result.data() + 4);
    out = std::move(result);
    return true;
}

// Vitesse des objets : le `add_sat` du seuil devient une recopie, l'étirement des sommets (`mul` par 0,3) est annulé.
bool edit_object_velocity(std::vector<uint32_t>& tokens, const std::vector<Instruction>& all) {
    const float stretch = 0.3f;
    uint32_t stretch_bits, zero;
    std::memcpy(&stretch_bits, &stretch, 4);
    const float none = 0.0f;
    std::memcpy(&zero, &none, 4);
    int clamps = 0, stretches = 0;
    for (const Instruction& inst : all) {
        if (inst.opcode == 0x00 && (tokens[inst.at] & kSaturateBit) && inst.length == 9) {
            // add_sat dst, a, -b  ->  mov dst, a  puis quatre nop.
            tokens[inst.at] = kMovOp | (5u << 24);
            for (size_t k = 5; k < inst.length; ++k) {
                tokens[inst.at + k] = kNopOp | (1u << 24);
            }
            ++clamps;
        } else if (inst.opcode == 0x38 && inst.length == 7 && tokens[inst.at + 5] == (1u | (4u << 12)) &&
                   tokens[inst.at + 6] == stretch_bits) {
            tokens[inst.at + 6] = zero;
            ++stretches;
        }
    }
    return clamps == 1 && stretches == 1;
}

// Vitesse de la caméra : le `mad o0.xy, ..., l(0.5, 0.5, 0, 0)` devient l'écriture du neutre (0,5 ; 0,5).
bool edit_camera_velocity(std::vector<uint32_t>& tokens, const std::vector<Instruction>& all) {
    int found = 0;
    for (const Instruction& inst : all) {
        // mad o0.xy, r0.xyxx, cb1[0].xxxx, l(0.5, 0.5, 0, 0)
        if (inst.opcode == kMad && inst.length == 13 && tokens[inst.at + 1] == 0x102032 &&
            tokens[inst.at + 8] == 0x4002 && tokens[inst.at + 9] == 0x3f000000) {
            const uint32_t dst[2] = {tokens[inst.at + 1], tokens[inst.at + 2]};
            const float half[4] = {0.5f, 0.5f, 0.0f, 0.0f};
            if (!replace_with_mov_imm(tokens, inst, dst, half)) {
                return false;
            }
            ++found;
        }
    }
    return found == 1;
}

// Flou de mouvement : le décalage lu dans la vitesse (`mul r1.xy, r1.xyxx, cb12[0].xyxx`) devient zéro : les 32
// lectures tombent toutes sur le même pixel et la moyenne rend la scène telle quelle. La dernière ligne utile (« mul
// o0.xyz, r0.xyzx, 1/32 », somme des 32 lectures) prend à la place r1, somme des deux dernières, fois 1/2 : même
// résultat, et le pilote retire les 30 autres lectures, qui ne servent plus à rien.
bool edit_motion_blur(std::vector<uint32_t>& tokens, const std::vector<Instruction>& all) {
    int found = 0;
    int averaged = 0;
    for (const Instruction& inst : all) {
        const float share = 1.0f / 32, half = 0.5f;
        if (inst.opcode == 0x38 && inst.length == 10 && tokens[inst.at + 1] == 0x102072 && tokens[inst.at + 2] == 0 &&
            tokens[inst.at + 3] == 0x100246 && tokens[inst.at + 4] == 0 && tokens[inst.at + 5] == 0x4002 &&
            std::memcmp(&tokens[inst.at + 6], &share, 4) == 0) {
            tokens[inst.at + 4] = 1;
            for (size_t k = 0; k < 3; ++k) std::memcpy(&tokens[inst.at + 6 + k], &half, 4);
            ++averaged;
        }
        if (inst.opcode == 0x38 && inst.length == 8 && tokens[inst.at + 1] == 0x100032 && tokens[inst.at + 5] == 0x208046 &&
            tokens[inst.at + 6] == 12) {
            const uint32_t dst[2] = {tokens[inst.at + 1], tokens[inst.at + 2]};
            const float zero[4] = {0, 0, 0, 0};
            if (!replace_with_mov_imm(tokens, inst, dst, zero)) {
                return false;
            }
            ++found;
        }
    }
    return found == 1 && averaged == 1;
}

}  // namespace

bool signed_object_velocity(const void* code, size_t size, std::vector<uint8_t>& out) {
    return rewrite_code(code, size, 1, &edit_object_velocity, out);
}

bool marked_object_velocity(const void*, size_t, std::vector<uint8_t>& out) {
    Microsoft::WRL::ComPtr<ID3DBlob> made, errors;
    if (FAILED(D3DCompile(fsr::kObjectVelocityPixel, sizeof(fsr::kObjectVelocityPixel) - 1, nullptr, nullptr, nullptr, "main",
                          "ps_5_0", 0, 0, &made, &errors))) {
        return false;
    }
    const auto* bytes = static_cast<const uint8_t*>(made->GetBufferPointer());
    out.assign(bytes, bytes + made->GetBufferSize());
    return true;
}

bool neutral_camera_velocity(const void* code, size_t size, std::vector<uint8_t>& out) {
    return rewrite_code(code, size, 0, &edit_camera_velocity, out);
}

bool disable_motion_blur(const void* code, size_t size, std::vector<uint8_t>& out) {
    return rewrite_code(code, size, 0, &edit_motion_blur, out);
}

bool scale_input_uv(const void* code, size_t size, float scale, const std::set<unsigned>& keep,
                    std::vector<uint8_t>& out, unsigned* changed, bool fit_screen) {
    const auto* data = static_cast<const uint8_t*>(code);
    if (size < 36 || std::memcmp(data, "DXBC", 4) != 0) {
        return false;
    }
    uint32_t chunk_count = 0;
    std::memcpy(&chunk_count, data + 28, 4);
    if (chunk_count == 0 || chunk_count > 32 || 32 + 4 * static_cast<size_t>(chunk_count) > size) {
        return false;
    }
    const size_t header = 32 + 4 * static_cast<size_t>(chunk_count);
    struct Chunk {
        char tag[4];
        std::vector<uint8_t> payload;
    };
    std::vector<Chunk> chunks;
    int code_chunk = -1;
    for (uint32_t i = 0; i < chunk_count; ++i) {
        uint32_t offset = 0, length = 0;
        std::memcpy(&offset, data + 32 + 4 * i, 4);
        if (offset + 8ull > size) {
            return false;
        }
        std::memcpy(&length, data + offset + 4, 4);
        if (offset + 8ull + length > size) {
            return false;
        }
        Chunk chunk;
        std::memcpy(chunk.tag, data + offset, 4);
        chunk.payload.assign(data + offset + 8, data + offset + 8 + length);
        if (!std::memcmp(chunk.tag, "SHDR", 4) || !std::memcmp(chunk.tag, "SHEX", 4)) {
            code_chunk = static_cast<int>(i);
        }
        chunks.push_back(std::move(chunk));
    }
    if (code_chunk < 0 || chunks[code_chunk].payload.size() % 4) {
        return false;
    }
    std::vector<uint32_t> tokens(chunks[code_chunk].payload.size() / 4);
    std::memcpy(tokens.data(), chunks[code_chunk].payload.data(), chunks[code_chunk].payload.size());
    // Pixel shader seulement (type de programme dans les 16 bits de poids fort du premier mot).
    if (tokens.size() < 4 || (tokens[0] >> 16) != 0) {
        return false;
    }
    std::vector<Instruction> all;
    if (!decode(tokens, all)) {
        return false;
    }
    size_t start = 0;
    while (start < all.size() && (all[start].opcode >= kFirstDeclaration || all[start].opcode == kCustomData)) {
        ++start;
    }
    if (start == all.size()) {
        return false;
    }
    size_t temps_at = 0;
    bool found_temps = false;
    for (size_t i = 0; i < start; ++i) {
        if (all[i].opcode == kTemps && all[i].length == 2) {
            temps_at = all[i].at;
            found_temps = true;
        }
    }
    if (!found_temps) {
        return false;
    }
    const uint32_t temp = tokens[temps_at + 1];
    tokens[temps_at + 1] = temp + 1;
    unsigned count = 0;
    for (size_t n = start; n < all.size(); ++n) {
        if (keep.count(static_cast<unsigned>(n - start))) {
            continue;
        }
        const Instruction& inst = all[n];
        for (size_t i = inst.at + 1; i + 1 < inst.at + inst.length;) {
            const uint32_t t = tokens[i];
            if (((t >> 12) & 0xFF) == kInput && ((t >> 20) & 3) == 1 && tokens[i + 1] == 1) {
                tokens[i] = (t & ~(0xFFu << 12)) | (kTemp << 12);
                tokens[i + 1] = temp;
                ++count;
                i += 2;
            } else {
                ++i;
            }
        }
    }
    if (count == 0) {
        return false;
    }
    if (fit_screen) {
        // Immédiats à 4 composantes : jeton 0x4002 puis quatre flottants.
        for (size_t n = start; n < all.size(); ++n) {
            const Instruction& inst = all[n];
            const bool is_mad = inst.opcode == kMad, is_ge = inst.opcode == kGe;
            if (!is_mad && !is_ge) {
                continue;
            }
            for (size_t i = inst.at + 1; i + 1 < inst.at + inst.length; ++i) {
                if (is_mad && tokens[i] == (1u | (4u << 12))) {
                    // Immédiat scalaire.
                    float value;
                    std::memcpy(&value, &tokens[i + 1], 4);
                    if (std::fabs(value) == 2.0f) {
                        value /= scale;
                        std::memcpy(&tokens[i + 1], &value, 4);
                    }
                    ++i;
                    continue;
                }
                if (tokens[i] != (2u | (4u << 12)) || i + 4 >= inst.at + inst.length) {
                    continue;
                }
                for (size_t k = 1; k <= 4; ++k) {
                    float value;
                    std::memcpy(&value, &tokens[i + k], 4);
                    if (is_mad && std::fabs(value) == 2.0f) {
                        value /= scale;
                    } else if (is_ge && value == 1.0f) {
                        value = scale;
                    } else {
                        continue;
                    }
                    std::memcpy(&tokens[i + k], &value, 4);
                }
                i += 4;
            }
        }
    }
    uint32_t scale_bits;
    std::memcpy(&scale_bits, &scale, 4);
    const uint32_t added[10] = {kMul | (10u << 24),
                                2u | (0x3u << 4) | (kTemp << 12) | (1u << 20),
                                temp,
                                2u | (1u << 2) | (0x04u << 4) | (kInput << 12) | (1u << 20),
                                1,
                                2u | (4u << 12),
                                scale_bits,
                                scale_bits,
                                0,
                                0};
    tokens.insert(tokens.begin() + static_cast<std::ptrdiff_t>(all[start].at), added, added + 10);
    tokens[1] += 10;
    chunks[code_chunk].payload.resize(tokens.size() * 4);
    std::memcpy(chunks[code_chunk].payload.data(), tokens.data(), tokens.size() * 4);

    out.assign(header, 0);
    std::memcpy(out.data(), data, header);
    std::vector<uint32_t> offsets;
    for (const Chunk& chunk : chunks) {
        offsets.push_back(static_cast<uint32_t>(out.size()));
        const uint32_t length = static_cast<uint32_t>(chunk.payload.size());
        out.insert(out.end(), chunk.tag, chunk.tag + 4);
        out.insert(out.end(), reinterpret_cast<const uint8_t*>(&length), reinterpret_cast<const uint8_t*>(&length) + 4);
        out.insert(out.end(), chunk.payload.begin(), chunk.payload.end());
    }
    const uint32_t total = static_cast<uint32_t>(out.size());
    std::memcpy(out.data() + 24, &total, 4);
    std::memcpy(out.data() + 32, offsets.data(), offsets.size() * 4);
    container_checksum(out.data(), out.size(), out.data() + 4);
    if (changed) {
        *changed = count;
    }
    return true;
}

bool compile_shadow_mask_vertex(float ratio, bool dxil, std::vector<uint8_t>& out) {
    // Versions précompilées (tools/dxbc/make_shadow_vs.py) dans le format du shader du jeu : D3D12 refuse de mélanger
    // un vertex shader en modèle 5 et un pixel shader en DXIL.
    for (const auto& entry : kShadowVs) {
        if (entry.dxil == dxil && std::fabs(entry.ratio - ratio) < 0.005f) {
            out.assign(entry.code, entry.code + entry.size);
            return true;
        }
    }
    return false;
}

bool scale_mul_result(const void* code, size_t size, unsigned instruction, float scale, std::vector<uint8_t>& out) {
    uint32_t bits;
    std::memcpy(&bits, &scale, 4);
    return rewrite_code(code, size, 0, [bits, instruction](std::vector<uint32_t>& tokens,
                                                           const std::vector<Instruction>& all) {
        unsigned index = 0;
        for (const Instruction& inst : all) {
            const bool declaration = inst.opcode == kCustomData || (inst.opcode >= kFirstDeclaration && inst.opcode <= 0x6A);
            if (declaration || index++ != instruction) {
                continue;
            }
            const size_t destination = inst.at + 1;
            if (inst.opcode != kMul || (tokens[inst.at] & 0x80000000u) || ((tokens[destination] >> 12) & 0xFF) != kTemp) {
                return false;
            }
            const uint32_t mask = (tokens[destination] >> 4) & 0xF, reg = tokens[destination + 1];
            // mul rN.mask, rN.xyzw, l(scale, scale, scale, scale)
            const uint32_t added[10] = {kMul | (10u << 24),
                                        2u | (mask << 4) | (kTemp << 12) | (1u << 20),
                                        reg,
                                        2u | (1u << 2) | (0xE4u << 4) | (kTemp << 12) | (1u << 20),
                                        reg,
                                        2u | (4u << 12),
                                        bits,
                                        bits,
                                        bits,
                                        bits};
            tokens.insert(tokens.begin() + static_cast<std::ptrdiff_t>(inst.at + inst.length), added, added + 10);
            tokens[1] += 10;
            return true;
        }
        return false;
    }, out);
}

bool bias_shadow_compare(const void* code, size_t size, float bias, std::vector<uint8_t>& out) {
    uint32_t bits;
    std::memcpy(&bits, &bias, 4);
    return rewrite_code(code, size, 0, [bits](std::vector<uint32_t>& tokens, const std::vector<Instruction>& all) {
        constexpr uint32_t kDiv = 0x0E, kAdd = 0x00, kInputIndex = 7;
        // div rN.xyz, v7.xyzx, v7.wwww : la position vue de la lumière. Une seule dans le shader.
        const Instruction* found = nullptr;
        for (const Instruction& inst : all) {
            if (inst.opcode != kDiv || inst.length != 7 || (tokens[inst.at] & 0x80000000u)) continue;
            const uint32_t to = tokens[inst.at + 1], from = tokens[inst.at + 3];
            if (((to >> 12) & 0xFF) != kTemp || ((to >> 4) & 0xF) != 7 || ((from >> 12) & 0xFF) != kInput ||
                tokens[inst.at + 4] != kInputIndex || tokens[inst.at + 6] != kInputIndex) {
                continue;
            }
            if (found) return false;
            found = &inst;
        }
        if (!found) return false;
        const uint32_t reg = tokens[found->at + 2];
        // Quatre comparaisons « copie >= rN.z », sinon ce n'est pas lui.
        unsigned compared = 0;
        for (const Instruction& inst : all) {
            if (inst.opcode != kGe || inst.length != 7 || inst.at < found->at) continue;
            const uint32_t with = tokens[inst.at + 5], mode = (with >> 2) & 3;  // 1 : zzzz, 2 : z seul
            const bool z = (mode == 1 && ((with >> 4) & 0xFF) == 0xAA) || (mode == 2 && ((with >> 4) & 3) == 2);
            if (z && ((with >> 12) & 0xFF) == kTemp && tokens[inst.at + 6] == reg) ++compared;
        }
        if (compared != 3) return false;  // la première en fait deux d'un coup
        // add rN.z, rN.z, l(bias)
        const uint32_t added[10] = {kAdd | (10u << 24),
                                    2u | (4u << 4) | (kTemp << 12) | (1u << 20),
                                    reg,
                                    2u | (1u << 2) | (0xAAu << 4) | (kTemp << 12) | (1u << 20),
                                    reg,
                                    2u | (4u << 12),
                                    bits,
                                    bits,
                                    bits,
                                    bits};
        tokens.insert(tokens.begin() + static_cast<std::ptrdiff_t>(found->at + found->length), added, added + 10);
        tokens[1] += 10;
        return true;
    }, out);
}

bool scale_size_query(const void* code, size_t size, float scale, std::vector<uint8_t>& out) {
    uint32_t bits;
    std::memcpy(&bits, &scale, 4);
    return rewrite_code(code, size, 0, [bits](std::vector<uint32_t>& tokens, const std::vector<Instruction>& all) {
        constexpr uint32_t kResInfo = 0x3D;
        size_t after = 0;
        uint32_t reg = 0;
        unsigned found = 0;
        for (const Instruction& inst : all) {
            if (inst.opcode != kResInfo) {
                continue;
            }
            size_t i = inst.at;
            while (tokens[i] & 0x80000000u) {
                ++i;  // extended opcode tokens
            }
            ++i;
            // Destination: a temporary register, mask .xy.
            if (i + 1 >= inst.at + inst.length || ((tokens[i] >> 12) & 0xFF) != kTemp || ((tokens[i] >> 4) & 0xF) != 3) {
                return false;
            }
            reg = tokens[i + 1];
            after = inst.at + inst.length;
            ++found;
        }
        if (found != 1) {
            return false;
        }
        const uint32_t added[10] = {kMul | (10u << 24),
                                    2u | (0x3u << 4) | (kTemp << 12) | (1u << 20),
                                    reg,
                                    2u | (1u << 2) | (0x04u << 4) | (kTemp << 12) | (1u << 20),
                                    reg,
                                    2u | (4u << 12),
                                    bits,
                                    bits,
                                    0,
                                    0};
        tokens.insert(tokens.begin() + static_cast<std::ptrdiff_t>(after), added, added + 10);
        tokens[1] += 10;
        return true;
    }, out);
}

}  // namespace capture::shader_patch
