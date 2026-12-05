// ABI des plugins NAMS, reconstituée par désassemblage (NAMS 4.0.1).
// Voir notes/abi_plugin.md. Seuls les champs réellement observés sont nommés.
#pragma once
#include <cstddef>
#include <cstdint>

namespace nams {

constexpr std::uint32_t kAbiVersion = 1;
// NAMS refuse toute version > 0x200 ; yorha_protocol exige un hôte >= 0x200.
constexpr std::uint32_t kSdkVersion = 0x200;
constexpr std::uint32_t kMinHostSize = 0x50;

// Début de la structure passée à nams_plugin_entry.
struct HostHeader {
    std::uint32_t size;
    std::uint32_t abi_version;
    std::uint32_t sdk_version;
};

// Table renvoyée à NAMS. NAMS copie min(size, 0x1D8) octets dans un tampon à zéro.
struct PluginTable {
    std::uint32_t size;
    std::uint32_t abi_version;
    std::uint32_t sdk_version;
    std::uint32_t status;                 // 0 = correct
    std::uint32_t unknown_address_count;  // doit être 0
    std::uint8_t reserved[0x1D8 - 0x14];  // laissé à zéro
};

static_assert(sizeof(PluginTable) == 0x1D8);
static_assert(offsetof(PluginTable, unknown_address_count) == 0x10);

}  // namespace nams
