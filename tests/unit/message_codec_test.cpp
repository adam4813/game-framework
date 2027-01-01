#include <algorithm>
#include <array>
#include <cstdint>
#include <list>
#include <random>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <gtest/gtest.h>

#include "engine/networking/component_parts.hpp"  // what the build fingerprint holds of them
#include "engine/networking/message_registry.hpp" // the bytes: nothing public shows them
#include "engine_world.hpp"

using engine::networking::DecodedMessage;
using engine::networking::DecodeMessage;
using engine::networking::EncodeMessage;
using engine::networking::MessageEncoding;
using engine::networking::NetworkId;
using engine::networking::RegisterMessage;

// Named, so that every compiler gives the types the same path.
namespace marked {
struct Health {
	int value{0};
	std::string note;
};
struct Stunned {};
} // namespace marked

namespace {

enum class Mood : int { Calm = 0, Angry = 7, Lost = -3 };
enum class Slot : std::uint8_t { Hand = 1, Back = 200 };

struct Item {
	std::string name;
	Slot slot{Slot::Hand};
	bool operator==(const Item&) const = default;
};

struct Everything {
	bool flag{false};
	std::int8_t i8{0};
	std::uint8_t u8{0};
	std::int16_t i16{0};
	std::uint16_t u16{0};
	std::int32_t i32{0};
	std::uint32_t u32{0};
	std::int64_t i64{0};
	std::uint64_t u64{0};
	std::size_t size{0};
	float f32{0};
	double f64{0};
	Mood mood{Mood::Calm};
	std::string text;
	glm::vec3 position{};
	glm::quat rotation{1, 0, 0, 0};
	Item held;
	std::vector<Item> bag;
	std::list<std::uint16_t> marks{9, 9}; // a default that decoding must replace
	std::int16_t grid[3]{};

	bool operator==(const Everything& o) const {
		return flag == o.flag
			   && i8 == o.i8
			   && u8 == o.u8
			   && i16 == o.i16
			   && u16 == o.u16
			   && i32 == o.i32
			   && u32 == o.u32
			   && i64 == o.i64
			   && u64 == o.u64
			   && size == o.size
			   && f32 == o.f32
			   && f64 == o.f64
			   && mood == o.mood
			   && text == o.text
			   && position == o.position
			   && rotation == o.rotation
			   && held == o.held
			   && bag == o.bag
			   && marks == o.marks
			   && std::ranges::equal(grid, o.grid);
	}
};

// Padded in memory, packed on the wire.
struct Small {
	std::uint8_t a{0};
	std::int32_t b{0};
	std::string c;
};

struct Nothing {};

const Everything kSample{
	.flag = true,
	.i8 = -8,
	.u8 = 250,
	.i16 = -30000,
	.u16 = 60000,
	.i32 = -2000000000,
	.u32 = 4000000000U,
	.i64 = -9000000000000000000LL,
	.u64 = 18000000000000000000ULL,
	.size = 123456,
	.f32 = 0.1F,
	.f64 = 1.0 / 3.0,
	.mood = Mood::Lost,
	.text = "h\xc3\xa9llo \"quoted\" {[",
	.position = {1.5F, -2.0F, 3.25F},
	.rotation = {0.5F, 0.5F, -0.5F, 0.5F},
	.held = {.name = "torch", .slot = Slot::Back},
	.bag = {{.name = "rope"}, {.name = "", .slot = Slot::Back}},
	.marks = {1, 2, 3},
	.grid = {-1, 0, 1},
};

void Reflect(flecs::world& world) {
	world.component<Mood>().constant("Calm", Mood::Calm).constant("Angry", Mood::Angry).constant("Lost", Mood::Lost);
	world.component<Slot>().constant("Hand", Slot::Hand).constant("Back", Slot::Back);
	world.component<Item>().member(&Item::name, "name").member(&Item::slot, "slot");
	engine::ecs::RegisterVector<Item>(world);
	engine::ecs::RegisterList<std::uint16_t>(world);
	world.component<Everything>()
		.member(&Everything::flag, "flag")
		.member(&Everything::i8, "i8")
		.member(&Everything::u8, "u8")
		.member(&Everything::i16, "i16")
		.member(&Everything::u16, "u16")
		.member(&Everything::i32, "i32")
		.member(&Everything::u32, "u32")
		.member(&Everything::i64, "i64")
		.member(&Everything::u64, "u64")
		.member(&Everything::size, "size")
		.member(&Everything::f32, "f32")
		.member(&Everything::f64, "f64")
		.member(&Everything::mood, "mood")
		.member(&Everything::text, "text")
		.member(&Everything::position, "position")
		.member(&Everything::rotation, "rotation")
		.member(&Everything::held, "held")
		.member(&Everything::bag, "bag")
		.member(&Everything::marks, "marks")
		.member(&Everything::grid, "grid");
	world.component<Small>().member(&Small::a, "a").member(&Small::b, "b").member(&Small::c, "c");
	world.component<Nothing>();
}

// A world with the three types, registered in either order.
test_support::EngineWorld CodecWorld(const bool reversed = false) {
	return test_support::EngineWorld{".", [reversed](engine::EngineContext& ctx) {
										 flecs::world& world = *ctx.GetWorld();
										 ctx.GetModuleRegistry().Import(world, "networking");
										 Reflect(world);
										 if (reversed) {
											 EXPECT_TRUE(RegisterMessage<Small>(world));
											 EXPECT_TRUE(RegisterMessage<Nothing>(world));
											 EXPECT_TRUE(RegisterMessage<Everything>(world));
										 }
										 else {
											 EXPECT_TRUE(RegisterMessage<Everything>(world));
											 EXPECT_TRUE(RegisterMessage<Nothing>(world));
											 EXPECT_TRUE(RegisterMessage<Small>(world));
										 }
									 }};
}

template<typename T>
std::vector<std::byte> Encode(const flecs::world& world, const MessageEncoding encoding, const T& value) {
	const auto bytes = EncodeMessage(world, encoding, world.id<T>(), NetworkId{42}, &value);
	EXPECT_TRUE(bytes) << bytes.error();
	return bytes.value_or(std::vector<std::byte>{});
}

std::span<const std::byte> AsBytes(const std::string_view text) { return std::as_bytes(std::span{text}); }

constexpr std::array kBoth{MessageEncoding::Binary, MessageEncoding::Json};

TEST(MessageCodec, EveryKindOfFieldSurvivesARoundTripBetweenWorldsThatRegisteredInAnotherOrder) {
	auto sender = CodecWorld();
	auto receiver = CodecWorld(true);
	for (const MessageEncoding encoding : kBoth) {
		const auto decoded = DecodeMessage(receiver.World(), encoding, Encode(sender.World(), encoding, kSample));
		ASSERT_TRUE(decoded) << decoded.error();
		EXPECT_EQ(decoded->message->type.type, receiver.World().id<Everything>().raw_id());
		EXPECT_EQ(decoded->target, NetworkId{42});
		EXPECT_EQ(*static_cast<const Everything*>(decoded->value.get()), kSample);

		EXPECT_TRUE(DecodeMessage(receiver.World(), encoding, Encode(sender.World(), encoding, Nothing{})));
	}
}

TEST(MessageCodec, TheBinaryBytesDoNotDependOnTheStructsLayout) {
	auto w = CodecWorld();
	const Small small{.a = 1, .b = -2, .c = "Hi"};
	// Message id (Everything, Nothing, Small sorted by name), target, a, b, c's length and text.
	constexpr std::array<int, 19> kExpected{2, 0, 0, 0, 42, 0, 0, 0, 1, 0xFE, 0xFF, 0xFF, 0xFF, 2, 0, 0, 0, 'H', 'i'};
	std::vector<std::byte> expected;
	for (const int byte : kExpected) {
		expected.push_back(static_cast<std::byte>(byte));
	}
	EXPECT_EQ(Encode(w.World(), MessageEncoding::Binary, small), expected);
}

// A web Client joins desktop Servers, so what a type adds to the build fingerprint must not differ between compilers.
TEST(MessageCodec, ATypesFingerprintIsTheSameOnEveryPlatform) {
	auto w = CodecWorld();
	engine::networking::Fingerprint fingerprint;
	engine::networking::HashType(w.World(), w.World().id<Everything>(), fingerprint);
	EXPECT_EQ(fingerprint.Value(), 4941512713472407988ULL);
}

TEST(MessageCodec, TheReplicatedTypesFingerprintIsTheSameOnEveryPlatform) {
	test_support::EngineWorld w{".", [](engine::EngineContext& context) {
									context.GetModuleRegistry().Import(*context.GetWorld(), "networking");
								}};
	flecs::world& world = w.World();
	world.component<marked::Health>().member(&marked::Health::value, "value").member(&marked::Health::note, "note");
	world.component<marked::Stunned>();
	ASSERT_TRUE(engine::networking::RegisterReplicated<marked::Stunned>(world));
	ASSERT_TRUE(engine::networking::RegisterReplicated<marked::Health>(world));
	engine::networking::Fingerprint fingerprint;
	engine::networking::HashReplicatedTypes(world, fingerprint);
	EXPECT_EQ(fingerprint.Value(), 99838245744400109ULL);
}

TEST(MessageCodec, ACutShortMessageIsAnError) {
	auto w = CodecWorld();
	for (const MessageEncoding encoding : kBoth) {
		const std::vector<std::byte> whole = Encode(w.World(), encoding, kSample);
		for (std::size_t length = 0; length < whole.size(); ++length) {
			EXPECT_FALSE(DecodeMessage(w.World(), encoding, std::span{whole}.first(length))) << length;
		}
		std::vector<std::byte> longer = whole;
		longer.push_back(std::byte{'1'});
		EXPECT_FALSE(DecodeMessage(w.World(), encoding, longer));
	}
}

// Each result is an error or a value; the point is that none crashes, throws or allocates wildly.
TEST(MessageCodec, RandomlyDamagedMessagesNeverCrashEitherDecoder) {
	auto w = CodecWorld();
	std::mt19937 random{1234};
	for (const MessageEncoding encoding : kBoth) {
		const std::vector<std::byte> whole = Encode(w.World(), encoding, kSample);
		int refused = 0;
		for (int round = 0; round < 4000; ++round) {
			std::vector<std::byte> damaged = whole;
			const auto changes = 1 + random() % 8;
			for (std::uint32_t i = 0; i < changes; ++i) {
				const auto at = random() % damaged.size();
				switch (random() % 4) {
				case 0: damaged[at] = static_cast<std::byte>(random()); break;
				case 1: damaged[at] = std::byte{0xFF}; break;
				case 2:
					damaged.insert(
						damaged.begin() + static_cast<std::ptrdiff_t>(at),
						damaged[random() % damaged.size()]
					);
					break;
				default: damaged.erase(damaged.begin() + static_cast<std::ptrdiff_t>(at)); break;
				}
			}
			refused += DecodeMessage(w.World(), encoding, damaged) ? 0 : 1;
		}
		EXPECT_GT(refused, 0);
	}
}

TEST(MessageCodec, HostileInputIsRefused) {
	auto w = CodecWorld();
	const flecs::world& world = w.World();

	// A list that claims four billion elements, in a few bytes.
	std::vector<std::byte> huge = Encode(world, MessageEncoding::Binary, Small{.a = 1, .b = 2, .c = ""});
	std::fill(huge.end() - 4, huge.end(), std::byte{0xFF});
	EXPECT_FALSE(DecodeMessage(world, MessageEncoding::Binary, huge));

	const auto json = [&world](const std::string_view text) {
		return DecodeMessage(world, MessageEncoding::Json, AsBytes(text)).has_value();
	};
	EXPECT_FALSE(json(std::string(100000, '[')));
	EXPECT_FALSE(json("not json"));
}

TEST(MessageCodec, AStringHoldingANulIsRefusedRatherThanCutShort) {
	auto w = CodecWorld();
	const flecs::world& world = w.World();
	const Small value{.c = std::string{"a\0b", 3}};
	for (const auto encoding : {MessageEncoding::Binary, MessageEncoding::Json}) {
		const auto encoded = EncodeMessage(world, encoding, world.id<Small>(), NetworkId{}, &value);
		ASSERT_FALSE(encoded);
		EXPECT_NE(encoded.error().find("field 'c' holds a NUL character"), std::string::npos) << encoded.error();
	}
}

TEST(MessageCodec, JsonRefusesUnknownAndMissingFieldsAndWrongTypes) {
	auto w = CodecWorld();
	const flecs::world& world = w.World();
	const std::vector<std::byte> bytes = Encode(world, MessageEncoding::Json, Small{.a = 1, .b = 2, .c = "x"});
	const std::string whole{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
	ASSERT_TRUE(DecodeMessage(world, MessageEncoding::Json, AsBytes(whole)));

	const auto refuses = [&](const std::string_view from, const std::string_view to) {
		std::string changed = whole;
		const auto at = changed.find(from);
		EXPECT_NE(at, std::string::npos) << from << " in " << whole;
		changed.replace(at, from.size(), to);
		return !DecodeMessage(world, MessageEncoding::Json, AsBytes(changed));
	};
	EXPECT_TRUE(refuses(R"("a":1)", R"("a":1,"d":0)"));
	EXPECT_TRUE(refuses(R"("a":1,)", ""));
	EXPECT_TRUE(refuses(R"("a":1)", R"("d":1)"));
	EXPECT_TRUE(refuses(R"("a":1)", R"("a":256)"));
	EXPECT_TRUE(refuses(R"("a":1)", R"("a":-1)"));
	EXPECT_TRUE(refuses(R"("b":2)", R"("b":"2")"));
	EXPECT_TRUE(refuses(R"("b":2)", R"("b":2.5)"));
	EXPECT_TRUE(refuses(R"("c":"x")", R"("c":null)"));
}

} // namespace
