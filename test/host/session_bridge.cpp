// Runs a TransferSession over stdin and stdout. Every message is a kind byte, a 16-bit length and the body:
// 'C' and 'D' in for the control and data characteristics, 'S' out for status, 'H' in and out for the hash of
// what slot 1 holds.
#include <unistd.h>

#include <cstdio>

#include "fake_store.hpp"

namespace {

void put(char kind, const uint8_t *data, size_t length)
{
    const uint8_t header[3] = {static_cast<uint8_t>(kind), static_cast<uint8_t>(length), static_cast<uint8_t>(length >> 8)};
    std::fwrite(header, 1, sizeof(header), stdout);
    std::fwrite(data, 1, length, stdout);
    std::fflush(stdout);
}

uint32_t fnv1a(const std::vector<uint8_t> &data)
{
    uint32_t hash = 2166136261u;
    for (const uint8_t byte : data) hash = (hash ^ byte) * 16777619u;
    return hash;
}

}  // namespace

int main()
{
    FakeStore store;
    esp_bootloader::TransferSession session(store, 8192, [](const uint8_t *d, size_t n) { put('S', d, n); });
    uint8_t header[3];
    while (std::fread(header, 1, sizeof(header), stdin) == sizeof(header)) {
        std::vector<uint8_t> body(header[1] | header[2] << 8);
        if (std::fread(body.data(), 1, body.size(), stdin) != body.size()) return 1;
        if (header[0] == 'C') session.onControl(body.data(), body.size());
        if (header[0] == 'D') session.onData(body.data(), body.size());
        if (header[0] == 'H') {
            const uint32_t hash = fnv1a(store.slots[1].data);
            put('H', reinterpret_cast<const uint8_t *>(&hash), sizeof(hash));
        }
    }
}
