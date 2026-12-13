// Commands left out of NAMS's queue, without the game: the same random commands, with and without those left out, must give the
// same states at every draw, whatever the batches.
//
// "state_filter_test <NAMS.exe>": by hand, with NAMS's own code, from the file: its push and its reading loop, both jumps in place.
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
#include <vector>

#include "hooks/state_filter.h"

#define CHECK(condition)                                     \
    if (!(condition)) {                                      \
        std::printf("line %d: %s\n", __LINE__, #condition); \
        return 1;                                            \
    }

using namespace hooks::state_filter;

namespace {

constexpr size_t kImage = 0x2100000;
constexpr size_t kBatch = 0x80a770, kLength = 0x80a778, kCapacity = 0x80a768, kLock = 0x80a7a8;

Command command(uint32_t kind, uint64_t set, uint64_t value, uint64_t place = 0) { return {kind, 0xcccccccc, set, value, place, {}}; }

// The reading side, as in NAMS.exe+0x308861: states at the same places.
struct Reader {
    std::vector<unsigned char> memory = std::vector<unsigned char>(0x80e000);
    template <class T> T& at(size_t place) { return *reinterpret_cast<T*>(memory.data() + place); }
    void set(size_t place, const Command& c, bool index) {
        const bool same = (at<uint32_t>(place) & 1 & c.set) ? at<uint64_t>(place + 8) == c.value &&
                                                                    (!index || at<uint32_t>(place + 16) == static_cast<uint32_t>(c.place))
                                                              : !((at<uint32_t>(place) | c.set) & 1);
        if (same) return;
        at<uint64_t>(place) = c.set;
        at<uint64_t>(place + 8) = c.value;
        if (index) at<uint32_t>(place + 16) = static_cast<uint32_t>(c.place);
    }
    void run(const Command& c) {
        if (c.kind == 5) set(0x80d370, c, false);
        if (c.kind == 7) set(0x80d940, c, true);
        if (c.kind == 8) set(0x80d350, c, false);
        if (c.kind == 9) set(0x80d360, c, false);
        if (c.kind >= 2 && c.kind <= 4) at<uint64_t>(0x80d360) = 1, at<uint64_t>(0x80d368) = c.value;  // they set a pixel shader
        if (c.kind == 21) at<uint64_t>(0x80d350) = 1, at<uint64_t>(0x80d358) = c.value;                 // may do anything
    }
    std::vector<uint64_t> states() {
        std::vector<uint64_t> out;
        for (const size_t place : {0x80d350, 0x80d360, 0x80d370, 0x80d940}) {
            const bool is = at<uint32_t>(place) & 1;
            out.push_back(is);
            out.push_back(is ? at<uint64_t>(place + 8) : 0);
            if (place == 0x80d940) out.push_back(is ? at<uint32_t>(place + 16) : 0);
        }
        return out;
    }
};

Command random_command(std::mt19937& random, bool quiet) {
    static constexpr uint32_t kOften[] = {5, 7, 8, 9, 10, 12, 18, 6, 20, 5, 7, 8, 9, 11};
    const uint32_t roll = random() % 100;
    const uint32_t kind = roll < 94 || quiet ? kOften[random() % std::size(kOften)] : random() % 22;
    const uint64_t set = random() % 10 != 0;
    return command(kind, set, set ? 1 + random() % 2 : random() % 3, kind == 7 ? (random() % 3) * 64 : random());
}

int model() {
    Held held;
    CHECK(!held.next(command(8, 1, 40)) && held.next(command(8, 1, 40)) && !held.next(command(8, 1, 41)));
    CHECK(!held.next(command(9, 1, 41)) && !held.next(command(5, 1, 41)) && !held.next(command(7, 1, 41, 12)));
    for (const uint32_t kind : {6, 10, 11, 12, 18, 20}) CHECK(!held.next(command(kind, 1, 99)));
    CHECK(held.next(command(8, 1, 41)) && held.next(command(9, 1, 41)) && held.next(command(5, 1, 41)));
    CHECK(held.next(command(7, 1, 41, 12)) && !held.next(command(7, 1, 41, 13)) && !held.next(command(7, 0, 41, 13)));
    for (const uint32_t kind : {0u, 1u, 2u, 3u, 4u, 13u, 14u, 15u, 16u, 17u, 19u, 21u, 22u, 0xffffffffu}) {
        held.next(command(8, 1, 41));
        CHECK(held.next(command(8, 1, 41)) && held.any());
        CHECK(!held.next(command(kind, 1, 41)) && !held.any() && !held.next(command(8, 1, 41)));
    }

    std::mt19937 random(1);
    Reader whole, filtered;
    Held pushed, read;
    size_t left_out = 0, total = 0, draws = 0;
    size_t length = 0;
    for (int i = 0; i < 400000; ++i) {
        const Command c = random_command(random, false);
        if (length == 512 || random() % 700 == 0) length = 0;  // handed over, full or not
        if (length == 0) pushed.forget(), read.forget();
        whole.run(c);
        ++total;
        if (pushed.next(c)) {
            ++left_out;
        } else {
            filtered.run(c);
            ++length;
            read.next(c);
            CHECK(differences(read, filtered.memory.data()) == 0);
        }
        if (c.kind == 18) {
            ++draws;
            CHECK(whole.states() == filtered.states());
        }
    }
    CHECK(left_out > total / 20 && draws > 10000);
    std::printf("%zu commands, %zu left out, same states at %zu draws\n", total, left_out, draws);

    // A state changed by someone else is seen, each of the four; not what NAMS itself does not look at.
    Reader nams;
    Held sure;
    for (const Command& c : {command(5, 1, 7), command(7, 1, 8, 0x1234500000010), command(8, 1, 9), command(9, 1, 10)}) {
        nams.run(c);
        sure.next(c);
    }
    CHECK(differences(sure, nams.memory.data()) == 0);
    for (const size_t place : {0x80d350, 0x80d358, 0x80d360, 0x80d368, 0x80d370, 0x80d378, 0x80d940, 0x80d948, 0x80d950}) {
        nams.memory[place] ^= 1;
        CHECK(differences(sure, nams.memory.data()) == 1);
        nams.memory[place] ^= 1;
    }
    nams.memory[0x80d954] ^= 1;
    CHECK(differences(sure, nams.memory.data()) == 0);
    sure.forget();
    nams.memory[0x80d350] ^= 1;
    CHECK(differences(sure, nams.memory.data()) == 0);
    return 0;
}

unsigned char* g_image;
template <class T> T& at(size_t place) { return *reinterpret_cast<T*>(g_image + place); }
std::vector<std::vector<Command>> g_batches;
alignas(64) Command g_queue[512];

// In place of NAMS.exe+0x1ed63f.
void hand_over() {
    g_batches.emplace_back(g_queue, g_queue + at<uint64_t>(kLength));
    at<uint64_t>(kLength) = 0;
}

void jump(size_t from, const void* to) {
    unsigned char* const code = g_image + from;
    const unsigned char bytes[] = {0x49, 0xBB, 0, 0, 0, 0, 0, 0, 0, 0, 0x41, 0xFF, 0xE3};
    std::memcpy(code, bytes, sizeof(bytes));
    std::memcpy(code + 2, &to, 8);
}

// Enters NAMS's reading loop with the registers and the stack it has there, and comes back from its end.
using Loop = void (*)(const Command* first, const Command* end);
Loop reading_loop() {
    auto* const page = static_cast<unsigned char*>(VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    const unsigned char in[] = {0x53, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57,  // push all that must be kept
                                0x48, 0x81, 0xEC, 0x48, 0x02, 0x00, 0x00,                                  // sub rsp, 248h
                                0x49, 0x89, 0xCF, 0x49, 0x89, 0xD6,                                        // r15 = first, r14 = end
                                0x48, 0x89, 0x8C, 0x24, 0xA8, 0x00, 0x00, 0x00};                          // [rsp+0A8h] = first
    const unsigned char out[] = {0x48, 0x81, 0xC4, 0x48, 0x02, 0x00, 0x00, 0x41, 0x5F, 0x41, 0x5E, 0x41, 0x5D, 0x41, 0x5C,
                                 0x5F, 0x5E, 0x5D, 0x5B, 0xC3};
    std::memcpy(page, in, sizeof(in));
    const unsigned char go[] = {0x49, 0xBB, 0, 0, 0, 0, 0, 0, 0, 0, 0x41, 0xFF, 0xE3};
    std::memcpy(page + sizeof(in), go, sizeof(go));
    const void* const start = g_image + 0x308a07;
    std::memcpy(page + sizeof(in) + 2, &start, 8);
    std::memcpy(page + 128, out, sizeof(out));
    jump(0x3090de, page + 128);
    return reinterpret_cast<Loop>(page);
}

// Kinds whose code in NAMS needs nothing but memory.
Command real_command(std::mt19937& random) {
    static constexpr uint32_t kKinds[] = {5, 7, 8, 9, 10, 5, 7, 8, 9, 18};
    const uint64_t set = random() % 10 != 0;
    const uint32_t kind = kKinds[random() % std::size(kKinds)];
    Command c = command(kind == 18 ? 10 : kind, set, 1 + random() % 2, kind == 7 ? (random() % 3) * 64 : 0);
    if (c.kind == 10) c.place = random() % 14;  // slot, then stage 0
    return c;
}

std::vector<uint64_t> real_states() {
    std::vector<uint64_t> out;
    for (const size_t place : {0x80d350, 0x80d360, 0x80d370, 0x80d940}) {
        const bool is = at<uint32_t>(place) & 1;
        out.insert(out.end(), {is, is ? at<uint64_t>(place + 8) : 0, is && place == 0x80d940 ? at<uint32_t>(place + 16) : 0u});
    }
    return out;
}

int real(const char* path) {
    std::ifstream in(path, std::ios::binary);
    std::vector<unsigned char> file{std::istreambuf_iterator<char>(in), {}};
    CHECK(file.size() > 0x400);
    auto* const nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(file.data() + reinterpret_cast<IMAGE_DOS_HEADER*>(file.data())->e_lfanew);
    const size_t size = (std::max)(kImage, static_cast<size_t>(nt->OptionalHeader.SizeOfImage));
    g_image = static_cast<unsigned char*>(VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    CHECK(g_image);
    auto* const section = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        std::memcpy(g_image + section[i].VirtualAddress, file.data() + section[i].PointerToRawData,
                    (std::min)(section[i].SizeOfRawData, section[i].Misc.VirtualSize));
    }
    jump(0x1ed63f, reinterpret_cast<const void*>(&hand_over));
    at<uint64_t>(kCapacity) = 512;
    at<Command*>(kBatch) = g_queue;
    at<uint32_t>(0x80a7b0) = 0;  // the queue exists

    for (const size_t place : {size_t{0x2b8d77}, size_t{0x2b8e2d}, size_t{0x3089d8}, size_t{0x3090f9}, size_t{0x7edf18}, size_t{0x30ac89}}) {
        g_image[place] ^= 1;  // one byte of difference
        CHECK(!install(g_image) && g_image[0x2b8daa] == 0x48 && g_image[0x3090d8] == 0x0f);
        g_image[place] ^= 1;
    }
    CHECK(install(g_image) && install(g_image));
    CHECK(g_image[0x2b8daa] == 0xe9 && g_image[0x3090d8] == 0xe9);
    const Loop loop = reading_loop();
    const auto push = reinterpret_cast<void (*)(const Command*)>(g_image + 0x2b8d77);

    std::mt19937 random(2);
    std::vector<Command> sent(60000);
    for (Command& c : sent) c = real_command(random);

    // Off: everything goes through, unchanged.
    for (const Command& c : sent) push(&c);
    std::vector<Command> queued;
    for (const auto& batch : g_batches) queued.insert(queued.end(), batch.begin(), batch.end());
    CHECK(queued.size() == sent.size() / 512 * 512 && std::memcmp(queued.data(), sent.data(), queued.size() * 64) == 0);
    CHECK(counts().pushed == 0 && counts().skipped == 0 && at<unsigned char>(kLock) == 0);
    for (auto& batch : g_batches) loop(batch.data(), batch.data() + batch.size());
    CHECK(counts().compared == 0);

    // Compared only: nothing left out, all equal. Unfinished batches too.
    set_mode(Mode::check);
    for (auto& batch : g_batches) {
        loop(batch.data(), batch.data() + batch.size());
        loop(batch.data(), batch.data() + 1 + random() % 500);
    }
    CHECK(counts().compared > queued.size() && counts().different == 0 && counts().skipped == 0);

    // Left out: NAMS's real states are the same at each end of batch.
    set_mode(Mode::skip);
    g_batches.clear();
    hand_over();
    g_batches.clear();
    std::vector<std::vector<uint64_t>> with;
    size_t kept = 0;
    std::vector<size_t> ends;  // number of commands sent when the batch was handed over
    std::memset(g_image + 0x80d350, 0, 0x30);
    std::memset(g_image + 0x80d940, 0, 0x18);
    for (size_t i = 0; i < sent.size(); ++i) {
        push(&sent[i]);
        if (random() % 900 == 0 && at<uint64_t>(kLength) != 0) hand_over();
        for (; !g_batches.empty(); g_batches.clear()) {
            auto& batch = g_batches.front();
            kept += batch.size();
            loop(batch.data(), batch.data() + batch.size());
            with.push_back(real_states());
            ends.push_back(i + 1);
        }
    }
    const Counts after = counts();
    CHECK(after.different == 0 && after.pushed == sent.size() && after.skipped > sent.size() / 20);
    CHECK(kept + after.skipped + at<uint64_t>(kLength) == sent.size() && at<unsigned char>(kLock) == 0);
    set_mode(Mode::off);
    std::memset(g_image + 0x80d350, 0, 0x30);
    std::memset(g_image + 0x80d940, 0, 0x18);
    for (size_t i = 0, from = 0; i < ends.size(); from = ends[i++]) {
        loop(sent.data() + from, sent.data() + ends[i]);
        CHECK(real_states() == with[i]);
    }
    std::printf("NAMS's own code: %zu commands, %llu left out, same states after %zu batches\n", sent.size(),
                static_cast<unsigned long long>(after.skipped), ends.size());

    // A new batch starts with nothing known, and so does the filter after it was off.
    const Command shader = command(8, 1, 1);
    const auto queues = [&] {
        const uint64_t before = at<uint64_t>(kLength);
        push(&shader);
        return at<uint64_t>(kLength) == before + 1;
    };
    set_mode(Mode::skip);
    hand_over();
    CHECK(queues() && !queues() && !queues());
    hand_over();
    CHECK(queues() && !queues());
    set_mode(Mode::off);
    CHECK(queues() && queues());
    set_mode(Mode::skip);
    CHECK(queues() && !queues());
    g_batches.clear();
    const uint64_t pushed = counts().pushed;

    // Wrong once: off for good.
    set_mode(Mode::check);
    Command two[] = {command(8, 1, 2), command(10, 1, 2)};
    loop(two, two + 2);
    CHECK(counts().different == 0);
    // The texture handler writes at 0x80a870 + its stage's offset + 0x630 + 24 * slot: the table is led onto the vertex shader.
    const size_t stage = 0x7e6d50;
    const uint64_t real_stage = at<uint64_t>(stage);
    at<uint64_t>(stage) = 0x80d350 - 0x80a870 - 0x630;
    two[1].value = 77;
    loop(two, two + 2);
    at<uint64_t>(stage) = real_stage;
    CHECK(counts().different == 1);
    const uint64_t compared = counts().compared;
    set_mode(Mode::skip);
    g_queue[0] = {};
    push(&two[0]);
    push(&two[0]);
    loop(two, two + 2);
    CHECK(counts().compared == compared && counts().pushed == pushed);
    return 0;
}

}  // namespace

int main(int count, char** values) {
    if (const int failed = model()) return failed;
    if (count > 1) {
        if (const int failed = real(values[1])) return failed;
    }
    std::printf("state_filter: ok\n");
    return 0;
}
