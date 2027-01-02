// The binary encoding: little-endian, a fixed width per primitive, and a length before each string and list.

#include <algorithm>
#include <bit>

#include "value_codec.hpp"
#include "value_walk.hpp"

namespace engine::networking {

namespace {

void Append(std::vector<std::byte>& out, const std::uint64_t value, const std::size_t width) {
	for (std::size_t i = 0; i < width; ++i) {
		out.push_back(static_cast<std::byte>(value >> (i * 8)));
	}
}

class BinaryWriter final : public IValueWriter {
public:
	explicit BinaryWriter(std::vector<std::byte>& out) : out_(out) {}

	void Bool(const bool value) override { Append(out_, value ? 1 : 0, 1); }
	void Unsigned(const std::uint64_t value, const std::size_t width) override { Append(out_, value, width); }
	void Signed(const std::int64_t value, const std::size_t width) override {
		Append(out_, static_cast<std::uint64_t>(value), width);
	}
	void Float(const float value) override { Append(out_, std::bit_cast<std::uint32_t>(value), 4); }
	void Double(const double value) override { Append(out_, std::bit_cast<std::uint64_t>(value), 8); }
	void String(const std::string_view value) override {
		AppendUint32(out_, static_cast<std::uint32_t>(value.size()));
		const auto bytes = std::as_bytes(std::span{value});
		out_.insert(out_.end(), bytes.begin(), bytes.end());
	}
	void Enum(const EnumConstant& constant, const std::size_t width) override { Append(out_, constant.bits, width); }
	void BeginStruct() override {}
	void Field(std::string_view) override {}
	void EndStruct() override {}
	void BeginList(const std::size_t count) override { AppendUint32(out_, static_cast<std::uint32_t>(count)); }
	void BeginArray() override {}
	void EndList() override {}

private:
	std::vector<std::byte>& out_;
};

class BinaryReader final : public IValueReader {
public:
	explicit BinaryReader(const std::span<const std::byte> bytes) : rest_(bytes) {}

	[[nodiscard]] std::size_t Left() const { return rest_.size(); }

	bool Bool(bool& value) override {
		std::uint64_t read = 0;
		if (!Unsigned(read, 1)) {
			return false;
		}
		value = read != 0;
		return read <= 1 || Fail("is not a bool");
	}

	bool Unsigned(std::uint64_t& value, const std::size_t width) override {
		if (rest_.size() < width) {
			return Fail("is cut short");
		}
		value = 0;
		for (std::size_t i = 0; i < width; ++i) {
			value |= std::to_integer<std::uint64_t>(rest_[i]) << (i * 8);
		}
		rest_ = rest_.subspan(width);
		return true;
	}

	bool Signed(std::int64_t& value, const std::size_t width) override {
		std::uint64_t read = 0;
		if (!Unsigned(read, width)) {
			return false;
		}
		const auto shift = 64 - width * 8;
		value = static_cast<std::int64_t>(read << shift) >> shift;
		return true;
	}

	bool Float(float& value) override {
		std::uint64_t read = 0;
		if (!Unsigned(read, 4)) {
			return false;
		}
		value = std::bit_cast<float>(static_cast<std::uint32_t>(read));
		return true;
	}

	bool Double(double& value) override {
		std::uint64_t read = 0;
		if (!Unsigned(read, 8)) {
			return false;
		}
		value = std::bit_cast<double>(read);
		return true;
	}

	bool String(std::string& value) override {
		std::uint64_t length = 0;
		if (!Unsigned(length, 4)) {
			return false;
		}
		if (length > rest_.size()) {
			return Fail("claims more text than there is");
		}
		value.assign(reinterpret_cast<const char*>(rest_.data()), static_cast<std::size_t>(length));
		rest_ = rest_.subspan(static_cast<std::size_t>(length));
		return value.find('\0') == std::string::npos || Fail("holds a NUL character");
	}

	bool Enum(const EnumConstants& constants, const std::size_t width, std::uint64_t& bits) override {
		if (!Unsigned(bits, width)) {
			return false;
		}
		const auto matches = [&bits](const EnumConstant& constant) { return constant.bits == bits; };
		return constants.Find(matches).has_value() || Fail("is not a value of its enum");
	}

	bool BeginStruct(std::size_t) override { return true; }
	bool Field(std::string_view) override { return true; }
	bool EndStruct() override { return true; }

	bool BeginList(const std::size_t minElementBytes, std::size_t& count) override {
		std::uint64_t claimed = 0;
		if (!Unsigned(claimed, 4)) {
			return false;
		}
		// Checked before anything is allocated for the elements.
		if (claimed > rest_.size() / std::max<std::size_t>(minElementBytes, 1)) {
			return Fail("claims more elements than there are bytes for");
		}
		count = static_cast<std::size_t>(claimed);
		return true;
	}

	bool BeginArray(std::size_t) override { return true; }
	bool EndList() override { return true; }

private:
	std::span<const std::byte> rest_;
};

} // namespace

void AppendUint32(std::vector<std::byte>& out, const std::uint32_t value) { Append(out, value, 4); }

std::optional<std::uint32_t> TakeUint32(std::span<const std::byte>& bytes) {
	BinaryReader reader{bytes};
	std::uint64_t value = 0;
	if (!reader.Unsigned(value, 4)) {
		return std::nullopt;
	}
	bytes = bytes.subspan(4);
	return static_cast<std::uint32_t>(value);
}

std::expected<void, std::string> EncodeBinary(
	const flecs::world& world,
	const flecs::entity_t type,
	const void* value,
	std::vector<std::byte>& out,
	const EntityCodec* entities
) {
	BinaryWriter writer{out};
	return WriteValue(world, type, value, writer, entities);
}

std::expected<void, std::string> DecodeBinary(
	const flecs::world& world,
	const flecs::entity_t type,
	void* value,
	const std::span<const std::byte> bytes,
	const EntityCodec* entities
) {
	BinaryReader reader{bytes};
	if (auto read = ReadValue(world, type, value, reader, entities); !read) {
		return read;
	}
	if (reader.Left() != 0) {
		return std::unexpected("bytes are left over");
	}
	return {};
}

} // namespace engine::networking
