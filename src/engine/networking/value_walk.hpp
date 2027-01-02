#pragma once

// Internal to value_codec: one walk over a type's Flecs reflection in each direction, with the formats behind it.

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include <flecs.h>

namespace engine::networking {

struct EntityCodec;

// A named value of a reflected enum, as the bit pattern it has in memory.
struct EnumConstant {
	std::string_view name;
	std::uint64_t bits;
};

// A reflected enum's constants, read in place from its reflection.
struct EnumConstants {
	std::span<const ecs_enum_constant_t> declared;
	bool isUnsigned{false};
	std::uint64_t mask{0}; // the bits the enum's size holds

	[[nodiscard]] EnumConstant Read(const ecs_enum_constant_t& constant) const {
		const std::uint64_t value = isUnsigned ? constant.value_unsigned : static_cast<std::uint64_t>(constant.value);
		return {.name = constant.name, .bits = value & mask};
	}

	// The first constant `match` accepts.
	template<typename Match>
	[[nodiscard]] std::optional<EnumConstant> Find(const Match& match) const {
		for (const ecs_enum_constant_t& constant : declared) {
			if (const EnumConstant found = Read(constant); match(found)) {
				return found;
			}
		}
		return std::nullopt;
	}
};

// A format being written. The walk calls it in the order of the value's fields.
class IValueWriter {
public:
	virtual ~IValueWriter() = default;

	virtual void Bool(bool value) = 0;
	// `width` is the value's size in bytes on the wire.
	virtual void Unsigned(std::uint64_t value, std::size_t width) = 0;
	virtual void Signed(std::int64_t value, std::size_t width) = 0;
	virtual void Float(float value) = 0;
	virtual void Double(double value) = 0;
	virtual void String(std::string_view value) = 0;
	virtual void Enum(const EnumConstant& constant, std::size_t width) = 0;
	virtual void BeginStruct() = 0;
	virtual void Field(std::string_view name) = 0; // names the value that follows
	virtual void EndStruct() = 0;
	virtual void BeginList(std::size_t count) = 0;
	virtual void BeginArray() = 0; // a list whose length is the type's
	virtual void EndList() = 0;    // ends a list or an array
};

// A format being read. Each call returns false, with `error` saying why, when the input doesn't hold what was asked.
class IValueReader {
public:
	virtual ~IValueReader() = default;

	virtual bool Bool(bool& value) = 0;
	// A value that doesn't fit `width` bytes is an error.
	virtual bool Unsigned(std::uint64_t& value, std::size_t width) = 0;
	virtual bool Signed(std::int64_t& value, std::size_t width) = 0;
	virtual bool Float(float& value) = 0;
	virtual bool Double(double& value) = 0;
	virtual bool String(std::string& value) = 0;
	// Reads one of `constants`.
	virtual bool Enum(const EnumConstants& constants, std::size_t width, std::uint64_t& bits) = 0;
	virtual bool BeginStruct(std::size_t fields) = 0;
	virtual bool Field(std::string_view name) = 0;
	virtual bool EndStruct() = 0;
	// `minElementBytes` is the least one element takes in the binary encoding, to bound the count it claims.
	virtual bool BeginList(std::size_t minElementBytes, std::size_t& count) = 0;
	virtual bool BeginArray(std::size_t count) = 0;
	virtual bool EndList() = 0;

	std::string error;

protected:
	bool Fail(std::string why) {
		error = std::move(why);
		return false;
	}
};

std::expected<void, std::string> WriteValue(
	const flecs::world& world,
	flecs::entity_t type,
	const void* value,
	IValueWriter& writer,
	const EntityCodec* entities
);

std::expected<void, std::string> ReadValue(
	const flecs::world& world,
	flecs::entity_t type,
	void* value,
	IValueReader& reader,
	const EntityCodec* entities
);

} // namespace engine::networking
