// A check on a PC of the translator as the console will run it: every shader of a shaders-unknown.bin (or a shaders-lone.bin)
// is translated by nx2_translate and compared with the text tools/shaders.py (or tools/compute.py) made of the same shader.
//   fit_test shaders-unknown.bin shaders.bin          fit_test --compute shaders-lone.bin shaders-compute.bin
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

extern "C" int nx2_translate(const unsigned char *data, unsigned size, unsigned constants, const unsigned *compute, char **text, char *stage_out);

static std::vector<unsigned char> slurp(const char *path) {
    std::ifstream in(path, std::ios::binary);
    return std::vector<unsigned char>(std::istreambuf_iterator<char>(in), {});
}
template <class T>
static T rd(const std::vector<unsigned char> &b, size_t at) {
    T v;
    std::memcpy(&v, b.data() + at, sizeof v);
    return v;
}

int main(int argc, char **argv) {
    const bool compute = argc > 1 && !std::strcmp(argv[1], "--compute");
    if (argc != (compute ? 4 : 3)) return 2;
    const auto raw = slurp(argv[compute ? 2 : 1]), pack = slurp(argv[compute ? 3 : 2]);
    std::map<uint64_t, std::string> want[2];  // (vertex or compute; fragment)
    const uint32_t count = rd<uint32_t>(pack, 8);
    for (uint32_t k = 0; k < count; k++) {
        if (compute) {
            const size_t row = 16 + 24 * k;
            want[0][rd<uint64_t>(pack, row)] = std::string((const char *)pack.data() + rd<uint64_t>(pack, row + 8), rd<uint32_t>(pack, row + 16));
        } else {
            const size_t row = 16 + 32 * k;
            const uint64_t vs = rd<uint64_t>(pack, row), fs = rd<uint64_t>(pack, row + 8), at = rd<uint64_t>(pack, row + 16);
            const uint32_t vlen = rd<uint32_t>(pack, row + 24), flen = rd<uint32_t>(pack, row + 28);
            if (vs && !fs) want[0][vs] = std::string((const char *)pack.data() + at, vlen);
            if (fs && !vs) want[1][fs] = std::string((const char *)pack.data() + at + vlen + 1, flen);
        }
    }
    unsigned same = 0, differ = 0, failed = 0, absent = 0, shown = 0;
    for (size_t at = 0; at + 24 <= raw.size();) {
        const uint32_t magic = rd<uint32_t>(raw, at), size = rd<uint32_t>(raw, at + 4);
        const uint64_t key = rd<uint64_t>(raw, at + 8);
        const uint32_t tail = rd<uint32_t>(raw, at + 16);
        if (magic != (compute ? 0x4C32584Eu : 0x5632584Eu)) break;
        const unsigned char *data = raw.data() + at + 24;
        unsigned five[5] = {1, 1, 1, 0, 0}, constants = tail;
        if (compute) {
            const unsigned char *ctl = data + size;
            std::memcpy(five, ctl + 0x748, 12), std::memcpy(five + 3, ctl + 0x710, 4), std::memcpy(five + 4, ctl + 0x760, 4), std::memcpy(&constants, ctl + 0x700, 4);
            if (constants >= size) constants = 0;
        }
        at += 24 + size + (compute ? tail : 0);
        char *text = nullptr, stage = 0;
        const int rc = nx2_translate(data, size, constants, compute ? five : nullptr, &text, &stage);
        if (rc) {
            failed++;
            if (shown++ < 6) std::printf("%016llx: not translated: %s\n", (unsigned long long)key, text ? text : "?");
        } else {
            const auto &table = want[stage == 'f'];
            const auto it = table.find(key);
            if (it == table.end()) absent++;
            else if (it->second == text) same++;
            else {
                differ++;
                if (shown++ < 6) {
                    const std::string &a = it->second, b = text;
                    size_t i = 0;
                    while (i < a.size() && i < b.size() && a[i] == b[i]) i++;
                    const size_t from = i > 60 ? i - 60 : 0;
                    std::printf("%016llx (%c) differs at %zu of %zu/%zu:\n  python: %s\n  here:   %s\n", (unsigned long long)key, stage, i, a.size(), b.size(),
                                a.substr(from, 140).c_str(), b.substr(from, 140).c_str());
                }
            }
        }
        std::free(text);
    }
    std::printf("%u the same as the Python's, %u differ, %u not translated, %u the pack hasn't\n", same, differ, failed, absent);
    return differ || failed ? 1 : 0;
}
