#include "sha1.h"

static constexpr uint32_t K0 = 0x5a827999;
static constexpr uint32_t K1 = 0x6ed9eba1;
static constexpr uint32_t K2 = 0x8f1bbcdc;
static constexpr uint32_t K3 = 0xca62c1d6;

static uint32_t rotl(uint32_t x, int n) {
    return (x << n) | (x >> (32 - n));
}

void SHA1::transform(const uint8_t block[64]) {
    uint32_t w[80];
    for (int i = 0; i < 16; ++i) {
        w[i] = (block[i*4] << 24) | (block[i*4+1] << 16) | (block[i*4+2] << 8) | block[i*4+3];
    }
    for (int i = 16; i < 80; ++i) {
        w[i] = rotl(w[i-3] ^ w[i-8] ^ w[i-14] ^ w[i-16], 1);
    }

    uint32_t a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
    static constexpr uint32_t K[4] = {0x5a827999, 0x6ed9eba1, 0x8f1bbcdc, 0xca62c1d6};

    for (int i = 0; i < 80; ++i) {
        uint32_t f, k;
        if (i < 20) { f = (b & c) | (~b & d); k = 0x5a827999; }
        else if (i < 40) { f = b ^ c ^ d; k = 0x6ed9eba1; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8f1bbcdc; }
        else { f = b ^ c ^ d; k = 0xca62c1d6; }

        uint32_t temp = rotl(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = rotl(b, 30);
        b = a;
        a = temp;
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
}

void SHA1::process_buffer() {
    while (buffer.size() >= 64) {
        transform(buffer.data());
        buffer.erase(buffer.begin(), buffer.begin() + 64);
    }
}

void SHA1::update(const std::string& input) {
    update(reinterpret_cast<const uint8_t*>(input.data()), input.size());
}

void SHA1::update(const uint8_t* data, size_t len) {
    total_len += len;
    buffer.insert(buffer.end(), data, data + len);
    process_buffer();
}

std::string SHA1::final_hex() {
    // Add padding
    buffer.push_back(0x80);

    // Pad with zeros until 56 bytes mod 64
    while ((buffer.size() % 64) != 56) {
        buffer.push_back(0);
    }

    // Append length in bits as big-endian 64-bit
    uint64_t bit_len = (uint64_t)total_len * 8;
    for (int i = 7; i >= 0; --i) {
        buffer.push_back((total_len * 8 >> (i * 8)) & 0xFF);
    }

    // Process remaining blocks
    process_buffer();

    // Output as hex
    char output[41];
    for (int i = 0; i < 5; ++i) {
        sprintf(output + i * 8, "%08x", state[i]);
    }
    output[40] = '\0';
    return std::string(output);
}