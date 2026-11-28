/**
 * @file util.hpp
 * @brief Base64 encoder and a minimal PNG encoder.
 */

#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace util {

inline std::string base64_encode(const uint8_t* data, size_t size)
{
    static const char* table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((size + 2) / 3 * 4);

    size_t i = 0;
    while (i + 3 <= size) {
        uint32_t n = (static_cast<uint32_t>(data[i]) << 16) | (static_cast<uint32_t>(data[i + 1]) << 8)
            | static_cast<uint32_t>(data[i + 2]);
        out.push_back(table[(n >> 18) & 0x3F]);
        out.push_back(table[(n >> 12) & 0x3F]);
        out.push_back(table[(n >> 6) & 0x3F]);
        out.push_back(table[n & 0x3F]);
        i += 3;
    }
    if (i + 1 == size) {
        uint32_t n = static_cast<uint32_t>(data[i]) << 16;
        out.push_back(table[(n >> 18) & 0x3F]);
        out.push_back(table[(n >> 12) & 0x3F]);
        out.push_back('=');
        out.push_back('=');
    }
    else if (i + 2 == size) {
        uint32_t n = (static_cast<uint32_t>(data[i]) << 16) | (static_cast<uint32_t>(data[i + 1]) << 8);
        out.push_back(table[(n >> 18) & 0x3F]);
        out.push_back(table[(n >> 12) & 0x3F]);
        out.push_back(table[(n >> 6) & 0x3F]);
        out.push_back('=');
    }
    return out;
}

inline uint32_t crc32(const uint8_t* data, size_t size, uint32_t crc = 0xFFFFFFFFu)
{
    static uint32_t table[256];
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) {
                c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            table[i] = c;
        }
        init = true;
    }
    for (size_t i = 0; i < size; i++) {
        crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    }
    return crc;
}

inline uint32_t adler32(const uint8_t* data, size_t size)
{
    uint32_t a = 1;
    uint32_t b = 0;
    for (size_t i = 0; i < size; i++) {
        a = (a + data[i]) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

inline void put_u32_be(std::vector<uint8_t>& out, uint32_t v)
{
    out.push_back(static_cast<uint8_t>(v >> 24));
    out.push_back(static_cast<uint8_t>(v >> 16));
    out.push_back(static_cast<uint8_t>(v >> 8));
    out.push_back(static_cast<uint8_t>(v));
}

inline void put_chunk(std::vector<uint8_t>& out, const char* type, const std::vector<uint8_t>& data)
{
    put_u32_be(out, static_cast<uint32_t>(data.size()));
    size_t crc_begin = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    uint32_t crc = crc32(out.data() + crc_begin, out.size() - crc_begin) ^ 0xFFFFFFFFu;
    put_u32_be(out, crc);
}

/**
 * @brief Encode a raw BGR/BGRA image into a PNG file (uncompressed deflate blocks).
 *
 * Used only as a fallback when the framework does not provide encoded image data.
 */
inline std::vector<uint8_t> encode_png(const uint8_t* raw, int32_t width, int32_t height, int32_t channels)
{
    std::vector<uint8_t> out;
    if (!raw || width <= 0 || height <= 0 || (channels != 3 && channels != 4)) {
        return out;
    }

    static const uint8_t png_sig[8] = { 0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A };
    out.insert(out.end(), png_sig, png_sig + 8);

    std::vector<uint8_t> ihdr;
    put_u32_be(ihdr, static_cast<uint32_t>(width));
    put_u32_be(ihdr, static_cast<uint32_t>(height));
    ihdr.push_back(8); // bit depth
    ihdr.push_back(channels == 4 ? 6 : 2); // color type
    ihdr.push_back(0); // compression
    ihdr.push_back(0); // filter
    ihdr.push_back(0); // interlace
    put_chunk(out, "IHDR", ihdr);

    std::vector<uint8_t> scanlines;
    scanlines.reserve(static_cast<size_t>(height) * (1 + static_cast<size_t>(width) * channels));
    const size_t stride = static_cast<size_t>(width) * channels;
    for (int32_t y = 0; y < height; y++) {
        scanlines.push_back(0); // filter type: none
        const uint8_t* row = raw + static_cast<size_t>(y) * stride;
        for (int32_t x = 0; x < width; x++) {
            const uint8_t* pixel = row + static_cast<size_t>(x) * channels;
            scanlines.push_back(pixel[2]);
            scanlines.push_back(pixel[1]);
            scanlines.push_back(pixel[0]);
            for (int32_t c = 3; c < channels; c++) {
                scanlines.push_back(pixel[c]);
            }
        }
    }

    std::vector<uint8_t> zlib;
    zlib.push_back(0x78);
    zlib.push_back(0x01);
    size_t offset = 0;
    while (offset < scanlines.size()) {
        size_t block = scanlines.size() - offset;
        if (block > 65535) {
            block = 65535;
        }
        zlib.push_back(static_cast<uint8_t>(block > 65535 ? 0 : (block == scanlines.size() - offset ? 1 : 0)));
        zlib.push_back(static_cast<uint8_t>(block & 0xFF));
        zlib.push_back(static_cast<uint8_t>((block >> 8) & 0xFF));
        zlib.push_back(static_cast<uint8_t>((~block) & 0xFF));
        zlib.push_back(static_cast<uint8_t>(((~block) >> 8) & 0xFF));
        zlib.insert(zlib.end(), scanlines.begin() + offset, scanlines.begin() + offset + block);
        offset += block;
    }
    put_u32_be(zlib, adler32(scanlines.data(), scanlines.size()));
    put_chunk(out, "IDAT", zlib);
    put_chunk(out, "IEND", {});

    return out;
}

} // namespace util
