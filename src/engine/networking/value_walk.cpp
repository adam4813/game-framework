#include "value_walk.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <format>
#include <vector>

#include "engine/ecs/registration.hpp"
#include "value_codec.hpp"

namespace engine::networking {

namespace {

// Integers and enums are copied to and from the low bytes of a uint64_t.
static_assert(std::endian::native == std::endian::little);

using Result = std::expected<void, std::string>;

enum class Kind {
	Empty, // a type with no data
	Bool,
	Unsigned,
	Signed,
	Float,
	Double,
	Enum,
	String,
	Struct,
	Array,
	List,
	Entity, // a flecs::entity, or an ecs_entity_t reflected as one
};

// What the walk needs to know about one type.
struct Shape {
	Kind kind{Kind::Empty};
	std::size_t width{0};                // numbers and enums: bytes on the wire
	std::size_t memory{0};               // numbers and enums: bytes in the value
	const EcsStruct* structure{nullptr}; // Struct
	const EcsOpaque* opaque{nullptr};    // List, a String that is std::string, and a flecs::entity
	flecs::entity_t element{0};          // Array, List
	std::size_t count{0};                // Array
	EnumConstants constants;             // Enum
};

template<typename T>
const T* Reflection(const flecs::world& world, const flecs::entity_t type, const flecs::entity_t component) {
	return static_cast<const T*>(ecs_get_id(world, type, component));
}

std::size_t SizeOf(const flecs::world& world, const flecs::entity_t type) {
	const ecs_type_info_t* info = ecs_get_type_info(world, type);
	return info == nullptr ? 0 : static_cast<std::size_t>(info->size);
}

std::unexpected<std::string> Error(std::string why) { return std::unexpected(std::move(why)); }

std::expected<Shape, std::string> DescribePrimitive(const ecs_primitive_kind_t kind) {
	const auto number = [](const Kind of, const std::size_t width, const std::size_t memory) {
		return Shape{.kind = of, .width = width, .memory = memory};
	};
	switch (kind) {
	case EcsBool: return number(Kind::Bool, 1, sizeof(bool));
	case EcsChar:
	case EcsByte:
	case EcsU8: return number(Kind::Unsigned, 1, 1);
	case EcsU16: return number(Kind::Unsigned, 2, 2);
	case EcsU32: return number(Kind::Unsigned, 4, 4);
	case EcsU64: return number(Kind::Unsigned, 8, 8);
	// Pointer sized: 64 bits on the wire, so wasm32 and 64-bit builds agree.
	case EcsUPtr: return number(Kind::Unsigned, 8, sizeof(std::uintptr_t));
	case EcsI8: return number(Kind::Signed, 1, 1);
	case EcsI16: return number(Kind::Signed, 2, 2);
	case EcsI32: return number(Kind::Signed, 4, 4);
	case EcsI64: return number(Kind::Signed, 8, 8);
	case EcsIPtr: return number(Kind::Signed, 8, sizeof(std::intptr_t));
	case EcsF32: return number(Kind::Float, 4, 4);
	case EcsF64: return number(Kind::Double, 8, 8);
	case EcsString: return Error("is a char*; use std::string");
	case EcsEntity: return Shape{.kind = Kind::Entity, .width = 4, .memory = sizeof(flecs::entity_t)};
	case EcsId: return Error("is a component id, which can't be sent");
	}
	return Error("is a primitive that can't be sent");
}

std::expected<Shape, std::string> DescribeEnum(const flecs::world& world, const flecs::entity_t type) {
	const auto* declared = Reflection<EcsEnum>(world, type, ecs_id(EcsEnum));
	const auto* constants = Reflection<EcsConstants>(world, type, ecs_id(EcsConstants));
	const std::size_t size = SizeOf(world, type);
	if (declared == nullptr || constants == nullptr || size == 0 || size > sizeof(std::uint64_t)) {
		return Error("is an enum without constants");
	}
	const auto* underlying = Reflection<EcsPrimitive>(world, declared->underlying_type, ecs_id(EcsPrimitive));
	const bool isUnsigned = underlying != nullptr
							&& (underlying->kind == EcsU8
								|| underlying->kind == EcsU16
								|| underlying->kind == EcsU32
								|| underlying->kind == EcsU64
								|| underlying->kind == EcsUPtr);
	const std::uint64_t mask = size == 8 ? ~0ULL : (1ULL << (size * 8)) - 1;

	const std::span listed{
		static_cast<const ecs_enum_constant_t*>(constants->ordered_constants.array),
		static_cast<std::size_t>(constants->ordered_constants.count)
	};
	return Shape{
		.kind = Kind::Enum,
		.width = size,
		.memory = size,
		.constants = {.declared = listed, .isUnsigned = isUnsigned, .mask = mask},
	};
}

// The two opaque types that can be sent: one that reads as a string (std::string), and one that reads as a vector and
// can be resized (ecs::RegisterVector, RegisterDeque, RegisterList).
std::expected<Shape, std::string> DescribeOpaque(const flecs::world& world, const flecs::entity_t type) {
	const auto* opaque = Reflection<EcsOpaque>(world, type, ecs_id(EcsOpaque));
	if (opaque == nullptr) {
		return Error("is an opaque type that can't be sent");
	}
	if (const auto* primitive = Reflection<EcsPrimitive>(world, opaque->as_type, ecs_id(EcsPrimitive))) {
		if (primitive->kind == EcsString && opaque->serialize != nullptr && opaque->assign_string != nullptr) {
			return Shape{.kind = Kind::String, .opaque = opaque};
		}
		if (primitive->kind == EcsEntity && opaque->serialize != nullptr && opaque->assign_entity != nullptr) {
			return Shape{.kind = Kind::Entity, .width = 4, .memory = sizeof(flecs::entity_t), .opaque = opaque};
		}
	}
	else if (const auto* vector = Reflection<EcsVector>(world, opaque->as_type, ecs_id(EcsVector))) {
		if (opaque->serialize == nullptr
			|| opaque->count == nullptr
			|| opaque->resize == nullptr
			|| opaque->ensure_element == nullptr) {
			return Error("is a read-only container");
		}
		return Shape{.kind = Kind::List, .opaque = opaque, .element = vector->type};
	}
	return Error("is an opaque type that can't be sent");
}

std::expected<Shape, std::string> Describe(const flecs::world& world, const flecs::entity_t type) {
	const auto* meta = Reflection<EcsType>(world, type, ecs_id(EcsType));
	if (meta == nullptr) {
		if (SizeOf(world, type) == 0) {
			return Shape{};
		}
		return Error("has no reflection");
	}
	switch (meta->kind) {
	case EcsPrimitiveType:
		if (const auto* primitive = Reflection<EcsPrimitive>(world, type, ecs_id(EcsPrimitive))) {
			return DescribePrimitive(primitive->kind);
		}
		break;
	case EcsEnumType: return DescribeEnum(world, type);
	case EcsStructType:
		if (const auto* structure = Reflection<EcsStruct>(world, type, ecs_id(EcsStruct))) {
			return Shape{.kind = Kind::Struct, .structure = structure};
		}
		break;
	case EcsArrayType:
		if (const auto* array = Reflection<EcsArray>(world, type, ecs_id(EcsArray))) {
			return Shape{.kind = Kind::Array, .element = array->type, .count = static_cast<std::size_t>(array->count)};
		}
		break;
	case EcsOpaqueType: return DescribeOpaque(world, type);
	case EcsVectorType: return Error("is a Flecs vector; use std::vector, registered with ecs::RegisterVector");
	case EcsBitmaskType: return Error("is a bitmask, which can't be sent");
	default: break;
	}
	return Error("is a kind of type that can't be sent");
}

std::span<const ecs_member_t> Members(const EcsStruct& structure) {
	return {
		static_cast<const ecs_member_t*>(structure.members.array),
		static_cast<std::size_t>(structure.members.count)
	};
}

// A member declared as `T name[N]` with N > 1 is a fixed array of N.
std::size_t InlineCount(const ecs_member_t& member) {
	return member.count > 1 ? static_cast<std::size_t>(member.count) : 0;
}

Result InField(const Result& result, const char* name) {
	if (result) {
		return result;
	}
	return Error(std::format("field '{}' {}", name, result.error()));
}

// `seen` holds the types on the way here: a type that holds a list of itself is checked once.
Result
Check(const flecs::world& world, const flecs::entity_t type, std::vector<flecs::entity_t>& seen, bool* hasEntities) {
	if (std::ranges::contains(seen, type)) {
		return {};
	}
	if (seen.size() > static_cast<std::size_t>(kMaxValueDepth)) {
		return Error("nests too deeply");
	}
	const auto shape = Describe(world, type);
	if (!shape) {
		return Error(shape.error());
	}
	if (shape->kind == Kind::Entity) {
		if (hasEntities == nullptr) {
			return Error("is an entity, which only a Replicated Component can hold");
		}
		*hasEntities = true;
	}
	seen.push_back(type);
	Result result{};
	if (shape->kind == Kind::Struct) {
		for (const ecs_member_t& member : Members(*shape->structure)) {
			result = InField(Check(world, member.type, seen, hasEntities), member.name);
			if (!result) {
				break;
			}
		}
	}
	else if (shape->kind == Kind::Array || shape->kind == Kind::List) {
		result = Check(world, shape->element, seen, hasEntities);
	}
	seen.pop_back();
	return result;
}

// `path` holds the types on the way here: a type that holds a list of itself names its place instead of recursing.
void Hash(
	const flecs::world& world,
	const flecs::entity_t type,
	Fingerprint& fingerprint,
	std::vector<flecs::entity_t>& path
) {
	if (const auto found = std::ranges::find(path, type); found != path.end()) {
		fingerprint.Add("back");
		fingerprint.Add(static_cast<std::uint64_t>(found - path.begin()));
		return;
	}
	const auto shape = Describe(world, type);
	if (!shape) {
		return;
	}
	// The wire width, not the size in memory, so a pointer-sized integer is the same on wasm32.
	fingerprint.Add(static_cast<std::uint64_t>(shape->kind));
	fingerprint.Add(static_cast<std::uint64_t>(shape->width));
	path.push_back(type);
	for (const ecs_enum_constant_t& declared : shape->constants.declared) {
		const EnumConstant constant = shape->constants.Read(declared);
		fingerprint.Add(constant.name);
		fingerprint.Add(constant.bits);
	}
	if (shape->kind == Kind::Struct) {
		fingerprint.Add(static_cast<std::uint64_t>(Members(*shape->structure).size()));
		for (const ecs_member_t& member : Members(*shape->structure)) {
			fingerprint.Add(member.name);
			fingerprint.Add(static_cast<std::uint64_t>(InlineCount(member)));
			Hash(world, member.type, fingerprint, path);
		}
	}
	else if (shape->kind == Kind::Array || shape->kind == Kind::List) {
		fingerprint.Add(static_cast<std::uint64_t>(shape->count));
		Hash(world, shape->element, fingerprint, path);
	}
	path.pop_back();
}

// The least bytes a value of `type` takes in the binary encoding. It ends, since a list counts only its length.
std::size_t MinBytes(const flecs::world& world, const flecs::entity_t type) {
	const auto shape = Describe(world, type);
	if (!shape) {
		return 1;
	}
	switch (shape->kind) {
	case Kind::Empty: return 0;
	case Kind::String:
	case Kind::List: return sizeof(std::uint32_t);
	case Kind::Array: return shape->count * MinBytes(world, shape->element);
	case Kind::Struct:
	{
		std::size_t total = 0;
		for (const ecs_member_t& member : Members(*shape->structure)) {
			total += std::max<std::size_t>(InlineCount(member), 1) * MinBytes(world, member.type);
		}
		return total;
	}
	default: return shape->width;
	}
}

std::uint64_t Load(const void* value, const std::size_t size) {
	std::uint64_t bits = 0;
	std::memcpy(&bits, value, size);
	return bits;
}

void Store(void* value, const std::uint64_t bits, const std::size_t size) { std::memcpy(value, &bits, size); }

std::int64_t SignExtend(const std::uint64_t bits, const std::size_t size) {
	const auto shift = 64 - size * 8;
	return static_cast<std::int64_t>(bits << shift) >> shift;
}

const std::byte* At(const void* value, const std::size_t offset) {
	return static_cast<const std::byte*>(value) + offset;
}

std::byte* At(void* value, const std::size_t offset) { return static_cast<std::byte*>(value) + offset; }

struct Writing {
	const flecs::world& world;
	IValueWriter& writer;
	const EntityCodec* entities;

	// An opaque type hands its contents to a serializer; `take` is what to do with each.
	template<typename Take>
	int Serialize(const EcsOpaque& opaque, const void* value, Take take) const {
		ecs_serializer_t serializer{};
		serializer.world = world.c_ptr();
		serializer.ctx = &take;
		serializer.value_ = [](const ecs_serializer_t* self, ecs_entity_t, const void* item) {
			return (*static_cast<Take*>(self->ctx))(item);
		};
		return opaque.serialize(&serializer, value);
	}

	Result Value(const flecs::entity_t type, const void* value, const int depth) const {
		const auto shape = Describe(world, type);
		if (!shape) {
			return Error(shape.error());
		}
		return Shaped(*shape, type, value, depth);
	}

	// The same, for a type already described, so a list describes its element once rather than for each.
	Result Shaped(const Shape& described, const flecs::entity_t type, const void* value, const int depth) const {
		const Shape* shape = &described;
		if (depth > kMaxValueDepth) {
			return Error("nests too deeply");
		}
		switch (shape->kind) {
		case Kind::Empty:
			writer.BeginStruct();
			writer.EndStruct();
			break;
		case Kind::Bool: writer.Bool(*static_cast<const bool*>(value)); break;
		case Kind::Unsigned: writer.Unsigned(Load(value, shape->memory), shape->width); break;
		case Kind::Signed: writer.Signed(SignExtend(Load(value, shape->memory), shape->memory), shape->width); break;
		case Kind::Float: writer.Float(*static_cast<const float*>(value)); break;
		case Kind::Double: writer.Double(*static_cast<const double*>(value)); break;
		case Kind::Enum:
		{
			const std::uint64_t bits = Load(value, shape->memory);
			const auto found = shape->constants.Find([bits](const EnumConstant& c) { return c.bits == bits; });
			if (!found) {
				return Error("holds an enum value with no constant");
			}
			writer.Enum(*found, shape->width);
			break;
		}
		case Kind::String:
		{
			// The serializer hands over a char*, which ends at the first NUL. Only std::string shows its length.
			if (ecs::IsRegistered<std::string>(world)
				&& type == world.id<std::string>()
				&& static_cast<const std::string*>(value)->find('\0') != std::string::npos) {
				return Error("holds a NUL character");
			}
			Serialize(*shape->opaque, value, [this](const void* item) {
				writer.String(*static_cast<const char* const*>(item));
				return 0;
			});
			break;
		}
		case Kind::Entity:
		{
			flecs::entity_t entity = 0;
			if (shape->opaque == nullptr) {
				entity = Load(value, shape->memory);
			}
			else {
				Serialize(*shape->opaque, value, [&entity](const void* item) {
					entity = *static_cast<const flecs::entity_t*>(item);
					return 0;
				});
			}
			const bool named = entity != 0 && entities != nullptr && entities->id != nullptr;
			writer.Unsigned(named ? entities->id(entity) : 0, shape->width);
			break;
		}
		case Kind::Struct:
			writer.BeginStruct();
			for (const ecs_member_t& member : Members(*shape->structure)) {
				writer.Field(member.name);
				const void* field = At(value, static_cast<std::size_t>(member.offset));
				const std::size_t count = InlineCount(member);
				const Result result =
					count > 0 ? Array(member.type, count, field, depth + 1) : Value(member.type, field, depth + 1);
				if (!result) {
					return InField(result, member.name);
				}
			}
			writer.EndStruct();
			break;
		case Kind::Array: return Array(shape->element, shape->count, value, depth);
		case Kind::List:
		{
			writer.BeginList(shape->opaque->count(value));
			Result result{};
			const auto element = Describe(world, shape->element);
			if (!element) {
				return Error(element.error());
			}
			Serialize(*shape->opaque, value, [&](const void* item) {
				result = Shaped(*element, shape->element, item, depth + 1);
				return result ? 0 : -1;
			});
			if (!result) {
				return result;
			}
			writer.EndList();
			break;
		}
		}
		return {};
	}

	Result Array(const flecs::entity_t element, const std::size_t count, const void* value, const int depth) const {
		const std::size_t stride = SizeOf(world, element);
		writer.BeginArray();
		for (std::size_t i = 0; i < count; ++i) {
			if (Result result = Value(element, At(value, i * stride), depth + 1); !result) {
				return result;
			}
		}
		writer.EndList();
		return {};
	}
};

struct Reading {
	const flecs::world& world;
	IValueReader& reader;
	const EntityCodec* entities;

	[[nodiscard]] Result Ok(const bool read) const {
		if (read) {
			return {};
		}
		return Error(reader.error);
	}

	Result Value(const flecs::entity_t type, void* value, const int depth) const {
		const auto shape = Describe(world, type);
		if (!shape) {
			return Error(shape.error());
		}
		if (depth > kMaxValueDepth) {
			return Error("nests too deeply");
		}
		switch (shape->kind) {
		case Kind::Empty: return Ok(reader.BeginStruct(0) && reader.EndStruct());
		case Kind::Bool:
		{
			bool read = false;
			if (!reader.Bool(read)) {
				return Error(reader.error);
			}
			*static_cast<bool*>(value) = read;
			break;
		}
		case Kind::Unsigned:
		{
			std::uint64_t read = 0;
			if (!reader.Unsigned(read, shape->width)) {
				return Error(reader.error);
			}
			if (shape->memory < 8 && (read >> (shape->memory * 8)) != 0) {
				return Error("is out of range on this platform");
			}
			Store(value, read, shape->memory);
			break;
		}
		case Kind::Signed:
		{
			std::int64_t read = 0;
			if (!reader.Signed(read, shape->width)) {
				return Error(reader.error);
			}
			if (SignExtend(static_cast<std::uint64_t>(read), shape->memory) != read) {
				return Error("is out of range on this platform");
			}
			Store(value, static_cast<std::uint64_t>(read), shape->memory);
			break;
		}
		case Kind::Float: return Ok(reader.Float(*static_cast<float*>(value)));
		case Kind::Double: return Ok(reader.Double(*static_cast<double*>(value)));
		case Kind::Enum:
		{
			std::uint64_t bits = 0;
			if (!reader.Enum(shape->constants, shape->width, bits)) {
				return Error(reader.error);
			}
			Store(value, bits, shape->memory);
			break;
		}
		case Kind::String:
		{
			std::string read;
			if (!reader.String(read)) {
				return Error(reader.error);
			}
			shape->opaque->assign_string(value, read.c_str());
			break;
		}
		case Kind::Entity:
		{
			std::uint64_t id = 0;
			if (!reader.Unsigned(id, shape->width)) {
				return Error(reader.error);
			}
			const bool named = id != 0 && entities != nullptr && entities->entity != nullptr;
			const flecs::entity_t entity = named ? entities->entity(static_cast<std::uint32_t>(id)) : 0;
			if (shape->opaque == nullptr) {
				Store(value, entity, shape->memory);
			}
			else {
				shape->opaque->assign_entity(value, world.get_world().c_ptr(), entity);
			}
			break;
		}
		case Kind::Struct:
		{
			const auto members = Members(*shape->structure);
			if (!reader.BeginStruct(members.size())) {
				return Error(reader.error);
			}
			for (const ecs_member_t& member : members) {
				if (!reader.Field(member.name)) {
					return Error(reader.error);
				}
				void* field = At(value, static_cast<std::size_t>(member.offset));
				const std::size_t count = InlineCount(member);
				const Result result =
					count > 0 ? Array(member.type, count, field, depth + 1) : Value(member.type, field, depth + 1);
				if (!result) {
					return InField(result, member.name);
				}
			}
			return Ok(reader.EndStruct());
		}
		case Kind::Array: return Array(shape->element, shape->count, value, depth);
		case Kind::List:
		{
			std::size_t count = 0;
			if (!reader.BeginList(MinBytes(world, shape->element), count)) {
				return Error(reader.error);
			}
			shape->opaque->resize(value, 0); // drop what the default value held
			shape->opaque->resize(value, count);
			for (std::size_t i = 0; i < count; ++i) {
				if (Result result = Value(shape->element, shape->opaque->ensure_element(value, i), depth + 1);
					!result) {
					return result;
				}
			}
			return Ok(reader.EndList());
		}
		}
		return {};
	}

	Result Array(const flecs::entity_t element, const std::size_t count, void* value, const int depth) const {
		if (!reader.BeginArray(count)) {
			return Error(reader.error);
		}
		const std::size_t stride = SizeOf(world, element);
		for (std::size_t i = 0; i < count; ++i) {
			if (Result result = Value(element, At(value, i * stride), depth + 1); !result) {
				return result;
			}
		}
		return Ok(reader.EndList());
	}
};

} // namespace

std::expected<void, std::string>
CheckEncodable(const flecs::world& world, const flecs::entity_t type, bool* hasEntities) {
	std::vector<flecs::entity_t> seen;
	return Check(world, type, seen, hasEntities);
}

void HashType(const flecs::world& world, const flecs::entity_t type, Fingerprint& fingerprint) {
	std::vector<flecs::entity_t> path;
	Hash(world, type, fingerprint, path);
}

std::expected<void, std::string> WriteValue(
	const flecs::world& world,
	const flecs::entity_t type,
	const void* value,
	IValueWriter& writer,
	const EntityCodec* entities
) {
	return Writing{world, writer, entities}.Value(type, value, 0);
}

std::expected<void, std::string> ReadValue(
	const flecs::world& world,
	const flecs::entity_t type,
	void* value,
	IValueReader& reader,
	const EntityCodec* entities
) {
	return Reading{world, reader, entities}.Value(type, value, 0);
}

} // namespace engine::networking
