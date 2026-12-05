#include <windows.h>

#include <cstdio>
#include <cstring>

#include "entry/nams_abi.h"

using Entry = const nams::PluginTable* (*)(const void*);

#define CHECK(condition)                                  \
    do {                                                  \
        if (!(condition)) {                               \
            std::printf("ECHEC : %s\n", #condition);      \
            return 1;                                     \
        }                                                 \
    } while (0)

int main(int argc, char** argv) {
    CHECK(argc == 2);
    const HMODULE module = LoadLibraryA(argv[1]);
    CHECK(module != nullptr);
    const auto entry = reinterpret_cast<Entry>(GetProcAddress(module, "nams_plugin_entry"));
    CHECK(entry != nullptr);

    struct {
        nams::HostHeader header;
        unsigned char rest[0x50 - sizeof(nams::HostHeader)];
    } host{{0x50, 1, 0x200}, {}};

    const nams::PluginTable* table = entry(&host);
    CHECK(table != nullptr);
    CHECK(table->size == 0x1D8);
    CHECK(table->abi_version == 1);
    CHECK(table->sdk_version == 0x200);
    CHECK(table->status == 0);
    CHECK(table->unknown_address_count == 0);
    CHECK(table->name != nullptr && std::strcmp(table->name, "nier_fsr") == 0);
    CHECK(table->version != nullptr && table->version[0] != 0);
    CHECK(table->requested_threads == 6);

    // Hôtes incompatibles : refus propre.
    CHECK(entry(nullptr) == nullptr);
    host.header.size = 8;
    CHECK(entry(&host) == nullptr);
    host.header = {0x50, 2, 0x200};
    CHECK(entry(&host) == nullptr);
    host.header = {0x50, 1, 0x100};
    CHECK(entry(&host) == nullptr);

    std::puts("OK");
    return 0;
}
