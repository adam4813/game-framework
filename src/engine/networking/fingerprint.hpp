#pragma once

// Internal to the networking module: the build fingerprint's hash.

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace engine::networking {

// A 64-bit FNV-1a hash that is the same on every platform and build (std::hash promises neither).
class Fingerprint {
public:
	void Add(const std::uint64_t value) {
		for (int shift = 0; shift < 64; shift += 8) {
			Byte(static_cast<unsigned char>(value >> shift));
		}
	}

	// With its length, so "ab" then "c" differs from "a" then "bc".
	void Add(const std::string_view text) {
		Add(static_cast<std::uint64_t>(text.size()));
		for (const char c : text) {
			Byte(static_cast<unsigned char>(c));
		}
	}

	[[nodiscard]] std::uint64_t Value() const { return value_; }

private:
	void Byte(const unsigned char byte) { value_ = (value_ ^ byte) * 0x100000001b3ULL; }

	std::uint64_t value_{0xcbf29ce484222325ULL};
};

} // namespace engine::networking
