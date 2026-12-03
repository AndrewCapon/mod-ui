/**
 * SHA1 Helper - standalone implementation
 */

#ifndef SHA1_H
#define SHA1_H

#include <string>
#include <vector>
#include <cstdint>
#include <cstdio>

class SHA1 {
public:
    static std::string hex(const std::string& input);

    void update(const std::string& input);
    void update(const uint8_t* data, size_t len);
    std::string final_hex();

private:
    static constexpr uint32_t K0 = 0x5a827999;
    static constexpr uint32_t K1 = 0x6ed9eba1;
    static constexpr uint32_t K2 = 0x8f1bbcdc;
    static constexpr uint32_t K3 = 0xca62c1d6;

    static uint32_t rotl(uint32_t x, int n) {
        return (x << n) | (x >> (32 - n));
    }

    void transform(const uint8_t block[64]);
    void process_buffer();

    uint32_t state[5] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0};
    std::vector<uint8_t> buffer;
    uint32_t w[80];
    size_t total_len = 0;
};

#endif // SHA1_H