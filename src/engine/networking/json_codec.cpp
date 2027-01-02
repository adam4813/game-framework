// The JSON encoding, for reading by people. nlohmann aborts rather than throws where exceptions are off (web builds),
// so every value's type is checked before it is read.

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

#include "value_codec.hpp"
#include "value_walk.hpp"

namespace engine::networking {

namespace {

using nlohmann::json;

// JSON has no spelling for these, and a float may hold them.
constexpr std::string_view kNaN = "NaN";
constexpr std::string_view kInfinity = "Infinity";
constexpr std::string_view kNegativeInfinity = "-Infinity";

class JsonWriter final : public IValueWriter {
public:
	[[nodiscard]] json Take() { return std::move(root_); }

	void Bool(const bool value) override { Put(value); }
	void Unsigned(const std::uint64_t value, std::size_t) override { Put(value); }
	void Signed(const std::int64_t value, std::size_t) override { Put(value); }
	void Float(const float value) override { Double(value); }
	void Double(const double value) override {
		if (std::isfinite(value)) {
			Put(value);
		}
		else {
			Put(std::isnan(value) ? kNaN : value > 0 ? kInfinity : kNegativeInfinity);
		}
	}
	void String(const std::string_view value) override { Put(value); }
	void Enum(const EnumConstant& constant, std::size_t) override { Put(constant.name); }
	void BeginStruct() override { open_.push_back(&Put(json::object())); }
	void Field(const std::string_view name) override { field_ = name; }
	void EndStruct() override { open_.pop_back(); }
	void BeginList(std::size_t) override { BeginArray(); }
	void BeginArray() override { open_.push_back(&Put(json::array())); }
	void EndList() override { open_.pop_back(); }

private:
	// Only the innermost open container grows, so the pointers in open_ stay valid.
	json& Put(json value) {
		if (open_.empty()) {
			return root_ = std::move(value);
		}
		json& parent = *open_.back();
		if (parent.is_array()) {
			parent.push_back(std::move(value));
			return parent.back();
		}
		return parent[std::string{field_}] = std::move(value);
	}

	json root_;
	std::vector<json*> open_;
	std::string_view field_;
};

class JsonReader final : public IValueReader {
public:
	explicit JsonReader(const json& root) : next_(&root) {}

	bool Bool(bool& value) override {
		const json& read = Next();
		if (!read.is_boolean()) {
			return Fail("is not a bool");
		}
		value = read.get<bool>();
		return true;
	}

	bool Unsigned(std::uint64_t& value, const std::size_t width) override {
		const json& read = Next();
		if (!read.is_number_unsigned()) {
			return Fail("is not a whole number of zero or more");
		}
		value = read.get<std::uint64_t>();
		return width >= 8 || (value >> (width * 8)) == 0 || Fail("is out of range");
	}

	bool Signed(std::int64_t& value, const std::size_t width) override {
		const json& read = Next();
		if (!read.is_number_integer()
			|| (read.is_number_unsigned()
				&& read.get<std::uint64_t>() > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))) {
			return Fail("is not a whole number in range");
		}
		value = read.get<std::int64_t>();
		const auto shift = 64 - width * 8;
		return (static_cast<std::int64_t>(static_cast<std::uint64_t>(value) << shift) >> shift) == value
			   || Fail("is out of range");
	}

	bool Float(float& value) override {
		double read = 0.0;
		if (!Double(read)) {
			return false;
		}
		if (std::isfinite(read) && std::abs(read) > std::numeric_limits<float>::max()) {
			return Fail("is out of range");
		}
		value = static_cast<float>(read);
		return true;
	}

	bool Double(double& value) override {
		const json& read = Next();
		if (read.is_number()) {
			value = read.get<double>();
			return true;
		}
		if (read.is_string()) {
			const auto& text = read.get_ref<const std::string&>();
			if (text == kNaN) {
				value = std::numeric_limits<double>::quiet_NaN();
				return true;
			}
			if (text == kInfinity || text == kNegativeInfinity) {
				value = std::numeric_limits<double>::infinity() * (text == kInfinity ? 1 : -1);
				return true;
			}
		}
		return Fail("is not a number");
	}

	bool String(std::string& value) override {
		const json& read = Next();
		if (!read.is_string()) {
			return Fail("is not a string");
		}
		value = read.get<std::string>();
		return value.find('\0') == std::string::npos || Fail("holds a NUL character");
	}

	bool Enum(const EnumConstants& constants, std::size_t, std::uint64_t& bits) override {
		const json& read = Next();
		if (read.is_string()) {
			const auto& name = read.get_ref<const std::string&>();
			const auto found = constants.Find([&name](const EnumConstant& constant) { return constant.name == name; });
			if (found) {
				bits = found->bits;
				return true;
			}
		}
		return Fail("is not a name in its enum");
	}

	bool BeginStruct(const std::size_t fields) override {
		const json& read = Next();
		// With Field() finding each name, an equal count means no field is unknown.
		if (!read.is_object() || read.size() != fields) {
			return Fail("is not an object with exactly its fields");
		}
		open_.push_back({.node = &read});
		return true;
	}

	bool Field(const std::string_view name) override {
		const json& object = *open_.back().node;
		const auto found = object.find(name);
		if (found == object.end()) {
			return Fail("lacks the field '" + std::string{name} + "'");
		}
		next_ = &*found;
		return true;
	}

	bool EndStruct() override {
		open_.pop_back();
		return true;
	}

	bool BeginList(std::size_t, std::size_t& count) override {
		const json& read = Next();
		if (!read.is_array()) {
			return Fail("is not a list");
		}
		count = read.size();
		open_.push_back({.node = &read});
		return true;
	}

	bool BeginArray(const std::size_t count) override {
		std::size_t read = 0;
		return BeginList(0, read) && (read == count || Fail("has the wrong number of elements"));
	}

	bool EndList() override {
		open_.pop_back();
		return true;
	}

private:
	struct Open {
		const json* node;
		std::size_t element{0};
	};

	// The value being read: the root, the field just named, or the open array's next element. The walk reads an array
	// no further than the size BeginList gave it.
	const json& Next() {
		if (next_ != nullptr) {
			return *std::exchange(next_, nullptr);
		}
		Open& array = open_.back();
		return (*array.node)[array.element++];
	}

	const json* next_;
	std::vector<Open> open_;
};

} // namespace

std::expected<json, std::string>
EncodeJson(const flecs::world& world, const flecs::entity_t type, const void* value, const EntityCodec* entities) {
	JsonWriter writer;
	if (const auto written = WriteValue(world, type, value, writer, entities); !written) {
		return std::unexpected(written.error());
	}
	return writer.Take();
}

std::expected<void, std::string> DecodeJson(
	const flecs::world& world,
	const flecs::entity_t type,
	void* value,
	const json& source,
	const EntityCodec* entities
) {
	JsonReader reader{source};
	return ReadValue(world, type, value, reader, entities);
}

std::vector<std::byte> DumpJson(const json& source) {
	// Replacing what isn't UTF-8, which would otherwise abort without exceptions.
	const std::string text = source.dump(-1, ' ', false, json::error_handler_t::replace);
	const auto bytes = std::as_bytes(std::span{text});
	return {bytes.begin(), bytes.end()};
}

std::expected<json, std::string> ParseJson(const std::span<const std::byte> bytes) {
	const std::string_view text{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
	// One object around a Message's body, on top of the body's own nesting.
	constexpr int kMaxBrackets = kMaxValueDepth + 2;
	int depth = 0;
	bool inString = false;
	for (std::size_t i = 0; i < text.size(); ++i) {
		const char c = text[i];
		if (inString) {
			if (c == '\\') {
				++i;
			}
			else if (c == '"') {
				inString = false;
			}
		}
		else if (c == '"') {
			inString = true;
		}
		else if (c == '{' || c == '[') {
			if (++depth > kMaxBrackets) {
				return std::unexpected("JSON nests too deeply");
			}
		}
		else if (c == '}' || c == ']') {
			--depth;
		}
	}
	json parsed = json::parse(text.begin(), text.end(), nullptr, false);
	if (parsed.is_discarded()) {
		return std::unexpected("not valid JSON");
	}
	return parsed;
}

} // namespace engine::networking
