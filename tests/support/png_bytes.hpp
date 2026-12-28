#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace test_support {

namespace detail {

inline uint32_t Crc32(const std::string& bytes) {
	uint32_t crc = 0xFFFFFFFFU;
	for (const char c : bytes) {
		crc ^= static_cast<uint8_t>(c);
		for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
	}
	return ~crc;
}

inline void AppendBigEndian(std::string& out, const uint32_t value) {
	for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<char>((value >> shift) & 0xFFU));
}

inline void AppendChunk(std::string& out, const std::string& type, const std::string& data) {
	AppendBigEndian(out, static_cast<uint32_t>(data.size()));
	const std::string body = type + data;
	out += body;
	AppendBigEndian(out, Crc32(body));
}

} // namespace detail

// An RGBA8 PNG file of `width` x `height` pixels (`rgba` row by row from the top), with its image data stored
// uncompressed, so a test can embed an image without committing one. Small images only (one deflate block).
inline std::string PngBytes(const int width, const int height, const std::vector<uint8_t>& rgba) {
	std::string raw; // each row: filter byte 0, then its pixels
	for (int y = 0; y < height; ++y) {
		raw.push_back('\0');
		raw.append(
			reinterpret_cast<const char*>(&rgba[static_cast<size_t>(y * width * 4)]),
			static_cast<size_t>(width * 4)
		);
	}
	std::string zlib{"\x78\x01", 2};
	zlib.push_back('\x01'); // final stored block
	const auto length = static_cast<uint16_t>(raw.size());
	zlib.push_back(static_cast<char>(length & 0xFF));
	zlib.push_back(static_cast<char>(length >> 8));
	zlib.push_back(static_cast<char>(~length & 0xFF));
	zlib.push_back(static_cast<char>((~length >> 8) & 0xFF));
	zlib += raw;
	uint32_t a = 1;
	uint32_t b = 0;
	for (const char c : raw) {
		a = (a + static_cast<uint8_t>(c)) % 65521U;
		b = (b + a) % 65521U;
	}
	detail::AppendBigEndian(zlib, (b << 16) | a);

	std::string header;
	detail::AppendBigEndian(header, static_cast<uint32_t>(width));
	detail::AppendBigEndian(header, static_cast<uint32_t>(height));
	header += std::string{"\x08\x06\x00\x00\x00", 5}; // 8 bits, RGBA, deflate, no filter, no interlace

	std::string png{"\x89PNG\r\n\x1a\n", 8};
	detail::AppendChunk(png, "IHDR", header);
	detail::AppendChunk(png, "IDAT", zlib);
	detail::AppendChunk(png, "IEND", {});
	return png;
}

} // namespace test_support
