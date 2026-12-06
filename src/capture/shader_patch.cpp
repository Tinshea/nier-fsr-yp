#include "capture/shader_patch.h"

#include <cmath>
#include <cstdio>
#include <cstring>

#include "capture/shadow_mask_vs.inc"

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

bool signed_object_velocity(const void* code, size_t size, std::vector<uint8_t>& out) {
    constexpr uint32_t kAdd = 0x00, kMov = 0x36, kNop = 0x3A, kSaturate = 0x2000;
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
    // Vertex shader seulement (type de programme 1).
    if (tokens.size() < 4 || (tokens[0] >> 16) != 1) {
        return false;
    }
    std::vector<Instruction> all;
    if (!decode(tokens, all)) {
        return false;
    }
    uint32_t zero;
    const float stretch = 0.3f;
    uint32_t stretch_bits;
    std::memcpy(&stretch_bits, &stretch, 4);
    const float none = 0.0f;
    std::memcpy(&zero, &none, 4);
    // Le déplacement est la différence des positions à l'image courante et à la précédente, après un `add_sat`
    // (déplacements négatifs et sous le seuil ramenés à zéro) : on le remplace par une recopie. L'étirement des
    // sommets est un `mul` par 0,3 : on met 0,3 à zéro.
    int clamps = 0, stretches = 0;
    for (const Instruction& inst : all) {
        if (inst.opcode == kAdd && (tokens[inst.at] & kSaturate) && inst.length == 9) {
            // add_sat dst, a, -b  ->  mov dst, a  puis quatre nop (la longueur de l'ancienne instruction reste).
            tokens[inst.at] = kMov | (5u << 24);
            for (size_t k = 5; k < inst.length; ++k) {
                tokens[inst.at + k] = kNop | (1u << 24);
            }
            ++clamps;
        } else if (inst.opcode == 0x38 && inst.length == 7 && tokens[inst.at + 5] == (1u | (4u << 12)) &&
                   tokens[inst.at + 6] == stretch_bits) {
            tokens[inst.at + 6] = zero;
            ++stretches;
        }
    }
    if (clamps != 1 || stretches != 1) {
        return false;
    }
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
    return true;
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

bool compile_shadow_mask_vertex(float ratio, std::vector<uint8_t>& out) {
    // Versions DXIL précompilées (tools/dxbc/make_shadow_vs.py) : le pixel shader du jeu est en DXIL, et D3D12
    // refuse de lui associer un vertex shader en modèle 5.
    for (const auto& entry : kShadowVs) {
        if (std::fabs(entry.ratio - ratio) < 0.005f) {
            out.assign(entry.code, entry.code + entry.size);
            return true;
        }
    }
    return false;
}

}  // namespace capture::shader_patch
