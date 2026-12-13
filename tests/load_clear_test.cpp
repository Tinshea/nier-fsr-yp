// The load clearing on a copy of the game's loader (the same instructions, calling functions of the test): what is left out,
// what is not, and what the checking mode sees.
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

#include "diag/log.h"
#include "hooks/load_clear.h"

#define CHECK(condition)                                     \
    if (!(condition)) {                                      \
        std::printf("line %d: %s\n", __LINE__, #condition); \
        return 1;                                            \
    }

using namespace hooks;

namespace {

constexpr size_t kBig = (4 << 20) + 100;
alignas(16) unsigned char g_record[0xC0];
std::vector<unsigned char> g_memory(kBig + 4096);
size_t g_size = kBig;
size_t g_asked_extra = 0;

uint32_t& state() { return *reinterpret_cast<uint32_t*>(g_record + 0x28); }
unsigned char* block() { return *reinterpret_cast<unsigned char**>(g_record + 0x80); }

size_t file_size() { return g_size; }
// NAMS's allocator: clears the block it gives.
void* allocate(void*, size_t size) { return load_clear::clear(g_memory.data(), 0, size + g_asked_extra); }

struct Code {
    unsigned char* at;
    void bytes(std::initializer_list<int> list) {
        for (const int b : list) *at++ = static_cast<unsigned char>(b);
    }
    void relative(const unsigned char* to) {
        const auto offset = static_cast<int32_t>(to - (at + 4));
        std::memcpy(at, &offset, 4);
        at += 4;
    }
    void absolute_call(void* function) {  // mov rax, function ; call rax
        bytes({0x48, 0xB8});
        std::memcpy(at, &function, 8);
        at += 8;
        bytes({0xFF, 0xD0});
    }
};

using Loader = void (*)(void*);

// `out`: the two functions called, then the loader.
Loader make_loader(unsigned char* out) {
    Code code{out};
    const unsigned char* const size_stub = code.at;
    code.bytes({0x48, 0x83, 0xEC, 0x28});
    code.absolute_call(reinterpret_cast<void*>(&file_size));
    code.bytes({0x48, 0x83, 0xC4, 0x28, 0xC3});
    const unsigned char* const allocate_stub = code.at;  // saves rbx, as NAMS's allocator does
    code.bytes({0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x31, 0xDB});
    code.absolute_call(reinterpret_cast<void*>(&allocate));
    code.bytes({0x48, 0x83, 0xC4, 0x20, 0x5B, 0xC3});
    auto* const entry = code.at;
    code.bytes({0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0xD9, 0xE8});  // push rbx ; sub rsp, 20h ; mov rbx, rcx
    code.relative(size_stub);
    code.bytes({0x48, 0x89, 0x83, 0x88, 0, 0, 0, 0x48, 0x85, 0xC0, 0x0F, 0x84, 0, 0, 0, 0, 0x44, 0x8B, 0x8B, 0x98, 0, 0, 0,
                0x45, 0x33, 0xC0, 0x48, 0x8B, 0x8B, 0x90, 0, 0, 0, 0x48, 0x8B, 0xD0, 0x41, 0xC1, 0xE9, 0x05, 0x41, 0x83,
                0xE1, 0x01, 0xE8});
    code.relative(allocate_stub);
    code.bytes({0x48, 0x89, 0x83, 0x80, 0, 0, 0, 0x48, 0x85, 0xC0, 0x0F, 0x84, 0, 0, 0, 0, 0x83, 0xA3, 0x98, 0, 0, 0, 0xFB,
                0xC7, 0x43, 0x28, 2, 0, 0, 0});
    code.bytes({0x48, 0x83, 0xC4, 0x20, 0x5B, 0xC3});
    return reinterpret_cast<Loader>(entry);
}

bool all(unsigned char value, size_t size) {
    return std::all_of(g_memory.begin(), g_memory.begin() + static_cast<ptrdiff_t>(size),
                       [&](unsigned char b) { return b == value; });
}
void dirty() { std::fill(g_memory.begin(), g_memory.end(), static_cast<unsigned char>(0xAA)); }

}  // namespace

int main() {
    diag::open_log();
    using load_clear::Mode;
    auto* const page = static_cast<unsigned char*>(VirtualAlloc(nullptr, 8192, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    CHECK(page);
    const auto load = [&](Loader loader) {
        dirty();
        std::memset(g_record, 0, sizeof(g_record));
        state() = 1;
        loader(g_record);
        return state() == 2 && block() == g_memory.data();
    };

    // The setting is on but the game is not loaded yet: nothing is touched.
    for (int i = 0; i < 100; ++i) load_clear::update(true);
    CHECK(load_clear::mode() == Mode::Off);
    load_clear::update(false);
    // Not found: nothing can be turned on.
    CHECK(!load_clear::find_loader(page, 8192));
    load_clear::set_mode(Mode::On);
    CHECK(load_clear::mode() == Mode::Off);
    const Loader loader = make_loader(page);
    const Loader twin = make_loader(page + 4096);
    CHECK(!load_clear::find_loader(page, 8192));  // two places: refused
    CHECK(load_clear::find_loader(page, 4096));

    load_clear::set_mode(Mode::Off);
    CHECK(load(loader) && all(0, kBig) && g_memory[kBig] == 0xAA);

    load_clear::set_mode(Mode::On);
    CHECK(load(loader) && all(0xAA, kBig));  // left out
    load_clear::Counts counts = load_clear::take();
    CHECK(counts.seen == 1 && counts.bytes == kBig && counts.others == 0);
    // The slightest doubt: cleared.
    CHECK(load(twin) && all(0, kBig));  // another caller
    g_asked_extra = 8;
    CHECK(load(loader) && all(0, kBig + 8));  // not the size of the file
    g_asked_extra = 0;
    dirty();
    load_clear::clear(g_memory.data(), 0, kBig);  // no loader at all
    CHECK(all(0, kBig));
    dirty();
    std::memset(g_record, 0, sizeof(g_record));
    state() = 3;  // not allocating
    loader(g_record);
    CHECK(all(0, kBig));
    g_size = 4096;
    CHECK(load(loader) && all(0, 4096));  // small
    g_size = kBig;
    load_clear::clear(g_memory.data(), 7, kBig);
    CHECK(all(7, kBig));
    counts = load_clear::take();
    CHECK(counts.seen == 0 && counts.others == 4);

    // Checking: cleared, marked, and looked at once the file is read.
    load_clear::set_mode(Mode::Check);
    const auto marks = [] {
        size_t n = 0;
        for (size_t at = 0; at < kBig; at += 4096) {
            const size_t end = (std::min)(at + 4096, kBig);
            n += std::any_of(g_memory.begin() + static_cast<ptrdiff_t>(at), g_memory.begin() + static_cast<ptrdiff_t>(end),
                             [](unsigned char b) { return b != 0; });
        }
        return n;
    };
    CHECK(load(loader) && marks() == kBig / 4096 + 1);
    load_clear::verify();
    state() = 3;
    load_clear::verify();
    counts = load_clear::take();
    CHECK(counts.seen == 1 && counts.verified + counts.lost + counts.wrong == 0);  // not read yet
    std::fill_n(g_memory.begin(), kBig, static_cast<unsigned char>(0));            // a file full of zeros
    state() = 8;
    load_clear::verify();
    load_clear::verify();
    counts = load_clear::take();
    CHECK(counts.verified == 1 && counts.lost == 0 && counts.wrong == 0);
    CHECK(load(loader));
    std::fill_n(g_memory.begin(), kBig - 1, static_cast<unsigned char>(0x33));
    state() = 8;
    load_clear::verify();
    CHECK(load_clear::take().verified == 1);
    CHECK(load(loader));
    std::fill_n(g_memory.begin(), kBig - 8, static_cast<unsigned char>(0x33));  // the last 8 bytes are missing
    state() = 8;
    load_clear::verify();
    counts = load_clear::take();
    CHECK(counts.verified == 0 && counts.wrong == 1);
    CHECK(load(loader));
    *reinterpret_cast<unsigned char**>(g_record + 0x80) = nullptr;  // given back before we could look
    state() = 8;
    load_clear::verify();
    counts = load_clear::take();
    CHECK(counts.lost == 1 && counts.verified == 0 && counts.wrong == 0);
    load_clear::set_mode(Mode::Off);
    CHECK(load(loader) && all(0, kBig));
    std::printf("ok\n");
    return 0;
}
