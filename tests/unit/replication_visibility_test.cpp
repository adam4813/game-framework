// What each Client may see, in whole worlds: hidden entities never reach it, and owner-only components reach only their
// owner. It uses the public test library, and records every byte the Server sends a Client.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <gtest/gtest.h>

#include "engine/ecs/opaque_containers.hpp"
#include "engine_testing/networking/network_test_worlds.hpp"
#include "scoped_default_logger.hpp"

using engine_testing::NetworkTestWorlds;
namespace networking = engine::networking;
namespace spatial = engine::spatial;
using networking::MessageEncoding;
using networking::NetworkId;
using networking::NetworkIdentity;
using networking::Replicated;

namespace {

using namespace std::chrono_literals;

struct Label {
	std::string text;
};
struct Log {
	std::string text;
	bool operator==(const Log&) const = default;
};
struct Ammo {
	int rounds{0};
};
struct Hand {
	std::vector<int> cards;
	bool operator==(const Hand&) const = default;
};
struct Aim {
	flecs::entity target;
};
struct Watch {
	flecs::entity target;
	bool operator==(const Watch&) const = default;
};
struct Use {
	int times{0};
};
// On the Server: which entities are secret, and which Clients they are kept from.
struct Secret {};
struct Blind {};

struct Used {
	int count{0};
};

void Game(engine::EngineContext& context) {
	flecs::world& world = *context.GetWorld();
	world.component<Label>().member(&Label::text, "text");
	world.component<Log>().member(&Log::text, "text");
	world.component<Ammo>().member(&Ammo::rounds, "rounds");
	engine::ecs::RegisterVector<int>(world);
	world.component<Hand>().member(&Hand::cards, "cards");
	world.component<Aim>().member(&Aim::target, "target");
	world.component<Watch>().member(&Watch::target, "target");
	world.component<Use>().member(&Use::times, "times");
	world.component<Used>();
	world.component<Secret>();
	world.component<Blind>();
	world.set<Used>({});
	constexpr networking::ReplicationOptions kOrdered{.delivery = networking::Delivery::Ordered};
	EXPECT_TRUE(networking::RegisterReplicated<Label>(world));
	EXPECT_TRUE(networking::RegisterReplicated<Log>(world, kOrdered));
	EXPECT_TRUE(networking::RegisterReplicated<Ammo>(world, {.ownerOnly = true}));
	EXPECT_TRUE(
		networking::RegisterReplicated<Hand>(world, {.delivery = networking::Delivery::Ordered, .ownerOnly = true})
	);
	EXPECT_TRUE(networking::RegisterReplicated<Aim>(world));
	EXPECT_TRUE(networking::RegisterReplicated<Watch>(world, kOrdered));
	EXPECT_TRUE(
		networking::RegisterMessage<Use>(
			world,
			{.onServer =
				 [](const flecs::world& w, flecs::entity, const Use&, const networking::MessageTarget&) {
					 w.get_mut<Used>().count++;
				 },
			 .onClient =
				 [](const flecs::world& w, const Use&, const networking::MessageTarget&) { w.get_mut<Used>().count++; }}
		)
	);
	world.prefab("Crate").set<spatial::Transform>({}).add<Replicated>();
	const flecs::entity wagon = world.prefab("Wagon").set<spatial::Transform>({}).add<Replicated>();
	world.prefab("Hatch").child_of(wagon).set<spatial::Transform>({}).add<Replicated>();
}

// Everything the Server sends one Client, whether or not the network then loses it.
class Recorder final : public networking::ITransport {
public:
	Recorder(std::unique_ptr<networking::ITransport> inner, std::shared_ptr<std::string> log) :
			inner_(std::move(inner)), log_(std::move(log)) {}

	std::expected<networking::ConnectionId, std::string> Connect(const std::string_view address) override {
		return inner_->Connect(address);
	}
	void
	Send(const networking::ConnectionId c, const networking::Lane lane, std::span<const std::byte> bytes) override {
		inner_->Send(c, lane, bytes);
	}
	void Disconnect(const networking::ConnectionId c, const std::string_view reason) override {
		inner_->Disconnect(c, reason);
	}
	std::size_t LargestMessage(const networking::ConnectionId c, const networking::Lane lane) const override {
		return inner_->LargestMessage(c, lane);
	}
	std::size_t Unacknowledged(const networking::ConnectionId c) const override { return inner_->Unacknowledged(c); }
	std::optional<std::string> RemoteAddress(const networking::ConnectionId c) const override {
		return inner_->RemoteAddress(c);
	}
	std::vector<networking::TransportEvent> Poll() override {
		auto events = inner_->Poll();
		for (const auto& event : events) {
			if (const auto* received = std::get_if<networking::Received>(&event)) {
				log_->append(reinterpret_cast<const char*>(received->payload.data()), received->payload.size());
			}
		}
		return events;
	}

private:
	std::unique_ptr<networking::ITransport> inner_;
	std::shared_ptr<std::string> log_;
};

struct Joined {
	flecs::world* world{nullptr};
	flecs::entity client; // in the Server's world
	std::shared_ptr<std::string> sent{std::make_shared<std::string>()};
};

// A Server whose filter keeps Secret entities from Blind Clients, over a poor network.
class Session {
public:
	explicit Session(const MessageEncoding encoding, const networking::ConditionerSettings& network = kPoor) :
			network_(network) {
		flecs::world& server = worlds.Server();
		networking::SetReplicationFilter(
			server,
			[](const flecs::world&, const flecs::entity client, const flecs::entity candidate) {
				return !(client.has<Blind>() && candidate.has<Secret>());
			}
		);
		worlds.Host({.transports = {listener_}, .encoding = encoding});
		worlds.Step();
	}

	static constexpr networking::ConditionerSettings kPoor{.lag = 40ms, .jitter = 35ms, .lossPercent = 20};

	Joined Join(const bool blind) {
		Joined joined;
		joined.world = &worlds.AddWorld();
		networking::Join(
			*joined.world,
			{std::make_shared<networking::NetworkConditioner>(
				std::make_unique<Recorder>(listener_->MakeConnectingEnd(), joined.sent),
				network_,
				[this] { return worlds.Server().get<networking::NetworkClock>().now(); },
				++seed_
			)}
		);
		const auto newest = [this] {
			flecs::entity found;
			worlds.Server().each([&](const flecs::entity e, networking::Client) {
				if (!e.has<networking::LocalClient>() && !std::ranges::contains(known_, e.id())) {
					found = e;
				}
			});
			return found;
		};
		EXPECT_TRUE(worlds.StepUntil([&] { return static_cast<bool>(newest()); }));
		joined.client = newest();
		known_.push_back(joined.client);
		if (blind) {
			joined.client.add<Blind>();
		}
		EXPECT_TRUE(worlds.StepUntil([&] {
			return joined.world->get<networking::NetworkStatus>().progress == networking::JoinProgress::Joined;
		}));
		networking::ReportLevelReady(*joined.world, joined.world->get<networking::NetworkStatus>().levelNumber);
		return joined;
	}

	NetworkTestWorlds worlds{Game};

private:
	std::shared_ptr<networking::InMemoryTransport> listener_{std::make_shared<networking::InMemoryTransport>()};
	networking::ConditionerSettings network_;
	std::vector<flecs::entity_t> known_;
	std::uint64_t seed_{0};
};

flecs::entity Spawn(const flecs::world& world, const float x) {
	return world.entity()
		.is_a(world.lookup("Crate"))
		.set<spatial::Transform>({.position = {x, 0.0F, 0.0F}, .scale = glm::vec3{1.0F}});
}

NetworkId IdOf(const flecs::entity entity) {
	const auto* identity = entity.try_get<NetworkIdentity>();
	return identity == nullptr ? NetworkId::None : identity->id;
}

// The entity a Client has for the Server's, or a null one.
flecs::entity On(const flecs::world& client, const flecs::entity theirs) {
	flecs::entity found;
	const NetworkId id = IdOf(theirs);
	client.each([&](const flecs::entity e, const NetworkIdentity& ours) {
		if (ours.id == id) {
			found = e;
		}
	});
	return found;
}

template<typename T>
std::optional<T> Get(const flecs::entity entity) {
	return entity && entity.has<T>() ? std::optional{entity.get<T>()} : std::nullopt;
}

// Enough entities come and go that the next Network Id takes several bytes, which then mean something when found.
void UseUpIds(Session& session) {
	std::vector<flecs::entity> many;
	for (int i = 0; i < 20'000; ++i) {
		many.push_back(Spawn(session.worlds.Server(), 0.0F));
	}
	session.worlds.Step();
	for (const flecs::entity e : many) {
		e.destruct();
	}
	session.worlds.Step();
}

// A Network Id as any frame or value would write it: four bytes, the variable-length form, and in text.
std::vector<std::string> Spellings(const NetworkId id) {
	const auto value = static_cast<std::uint32_t>(id);
	std::string fixed;
	for (int i = 0; i < 4; ++i) {
		fixed.push_back(static_cast<char>(value >> (8 * i)));
	}
	std::string variable;
	for (std::uint32_t rest = value;; rest >>= 7) {
		variable.push_back(static_cast<char>(rest >= 0x80 ? (rest & 0x7F) | 0x80 : rest));
		if (rest < 0x80) {
			break;
		}
	}
	return {fixed, variable, std::to_string(value)};
}

class ReplicationVisibility : public testing::TestWithParam<MessageEncoding> {};

INSTANTIATE_TEST_SUITE_P(
	Encodings,
	ReplicationVisibility,
	testing::Values(MessageEncoding::Binary, MessageEncoding::Json),
	[](const auto& info) { return info.param == MessageEncoding::Binary ? "Binary" : "Json"; }
);

TEST_P(ReplicationVisibility, NothingOfAHiddenEntityIsEverSent) {
	const std::string marker = "XYZZY-PLUGH";
	Session session{GetParam()};
	flecs::world& server = session.worlds.Server();
	// Before any Client joins, which saves sending them all.
	UseUpIds(session);
	const Joined blind = session.Join(true);
	const Joined seeing = session.Join(false);

	const flecs::entity shown = Spawn(server, 1.0F);
	const flecs::entity secret =
		Spawn(server, 2.0F).add<Secret>().set<Label>({marker}).set<Log>({marker}).set<Ammo>({7});
	const flecs::entity inside = Spawn(server, 0.5F).set<Label>({marker + "-child"}).child_of(secret);
	const flecs::entity chest =
		server.entity("Chest").add<engine::ecs::LevelEntity>().add<Secret>().add<Replicated>().set<spatial::Transform>(
			{}
		);
	session.worlds.Step();
	shown.set<Aim>({secret}).set<Watch>({inside});
	session.worlds.Step(60);

	// Changes, Messages about it, and survivors that move into and out of it.
	for (int i = 0; i < 20; ++i) {
		secret.set<spatial::Transform>({.position = {2.0F, float(i), 0.0F}, .scale = glm::vec3{1.0F}});
		secret.set<Log>({marker + std::to_string(i)});
		chest.set<Label>({marker + "-chest"});
		networking::SendToAll(server, Use{i}, secret);
		networking::SendToClient(blind.client, Use{i}, IdOf(inside));
		session.worlds.Step(3);
	}
	const flecs::entity carried = Spawn(server, 3.0F).child_of(shown);
	session.worlds.Step(30);
	carried.child_of(secret);
	session.worlds.Step(30);
	carried.remove(flecs::ChildOf, flecs::Wildcard);
	session.worlds.Step(60);
	const std::vector<NetworkId> hidden{IdOf(secret), IdOf(inside), IdOf(chest)};

	ASSERT_TRUE(session.worlds.StepUntil([&] {
		const flecs::entity theirs = On(*seeing.world, shown);
		return theirs
			   && Get<Aim>(theirs)
			   && Get<Aim>(theirs)->target == On(*seeing.world, secret)
			   && Get<Label>(On(*seeing.world, inside));
	}));
	EXPECT_FALSE(On(*blind.world, secret));
	EXPECT_FALSE(On(*blind.world, inside));
	EXPECT_TRUE(On(*blind.world, carried));
	ASSERT_TRUE(Get<Aim>(On(*blind.world, shown)));
	EXPECT_FALSE(Get<Aim>(On(*blind.world, shown))->target);
	EXPECT_FALSE(Get<Watch>(On(*blind.world, shown))->target);
	EXPECT_EQ(blind.world->get<Used>().count, 0);
	EXPECT_GT(seeing.world->get<Used>().count, 0);

	const auto nothingOf = [&](const std::string& sent, const NetworkId id) {
		for (const std::string& spelled : Spellings(id)) {
			EXPECT_EQ(sent.find(spelled), std::string::npos) << static_cast<std::uint32_t>(id);
		}
	};
	// While the chest stands, not even its name or id.
	EXPECT_EQ(blind.sent->find("Chest"), std::string::npos);
	nothingOf(*blind.sent, hidden.back());

	// That an entity of the Level is gone is told to every Client, and a late joiner is no better off otherwise.
	chest.destruct();
	session.worlds.Step(10);
	const Joined late = session.Join(true);
	session.worlds.Step(90);
	EXPECT_TRUE(On(*late.world, shown));

	for (const Joined* joined : {&blind, &late}) {
		EXPECT_EQ(joined->sent->find(marker), std::string::npos);
		EXPECT_NE(joined->sent->find("Chest"), std::string::npos);
		nothingOf(*joined->sent, hidden[0]);
		nothingOf(*joined->sent, hidden[1]);
	}
	EXPECT_NE(seeing.sent->find(marker), std::string::npos);
}

// Such as a pickup another Client collects.
TEST_P(ReplicationVisibility, ALevelEntityDestroyedOutOfSightIsGoneForEveryClient) {
	Session session{GetParam()};
	flecs::world& server = session.worlds.Server();
	const auto level = [](flecs::world& world) {
		return world.entity("Coin").add<engine::ecs::LevelEntity>().add<Replicated>().set<spatial::Transform>({});
	};
	const flecs::entity coin = level(server);
	const Joined client = session.Join(true);
	const flecs::entity coinThere = level(*client.world);
	ASSERT_TRUE(session.worlds.StepUntil([&] { return coinThere.has<NetworkIdentity>(); }));

	coin.add<Secret>();
	ASSERT_TRUE(session.worlds.StepUntil([&] { return !coinThere.has<NetworkIdentity>(); }));
	coin.destruct();
	EXPECT_TRUE(session.worlds.StepUntil([&] { return !coinThere.is_alive(); }));

	const Joined late = session.Join(true);
	const flecs::entity coinLate = level(*late.world);
	EXPECT_TRUE(session.worlds.StepUntil([&] { return !coinLate.is_alive(); }));
}

// A Client destroys a Level entity with what it still has under it, so what has left it must be set down there first.
TEST_P(ReplicationVisibility, AHiddenChildSurvivesTheLevelEntityItWasTakenFrom) {
	const std::string marker = "XYZZY-PLUGH";
	Session session{GetParam()};
	flecs::world& server = session.worlds.Server();
	// A chest with a shelf, on it a torch and a box brought by a prefab.
	const auto level = [](flecs::world& world) {
		const auto part = [](const flecs::entity e) {
			return e.add<engine::ecs::LevelEntity>().add<Replicated>().set<spatial::Transform>({});
		};
		const flecs::entity chest = part(world.entity("Chest"));
		const flecs::entity shelf = part(world.entity("Shelf").child_of(chest));
		part(world.entity("Torch").child_of(shelf));
		part(world.entity().is_a(world.lookup("Wagon")).set_name("Cart").child_of(shelf));
		return chest;
	};
	const flecs::entity chest = level(server);
	const flecs::entity torch = chest.lookup("Shelf::Torch");
	const flecs::entity hatch = chest.lookup("Shelf::Cart::Hatch");
	const Joined client = session.Join(true);
	const flecs::entity chestThere = level(*client.world);
	const flecs::entity torchThere = chestThere.lookup("Shelf::Torch");
	const flecs::entity hatchThere = chestThere.lookup("Shelf::Cart::Hatch");
	const flecs::entity crate = Spawn(server, 5.0F);
	ASSERT_TRUE(session.worlds.StepUntil([&] { return torchThere.has<NetworkIdentity>(); }));
	torch.child_of(crate);
	hatch.child_of(crate);
	const auto under = [&](const Joined& joined, const flecs::entity theirs) {
		const flecs::entity ours = On(*joined.world, theirs);
		return ours && ours.parent() == On(*joined.world, crate);
	};
	ASSERT_TRUE(session.worlds.StepUntil([&] { return under(client, torch) && under(client, hatch); }));

	crate.add<Secret>();
	session.worlds.Step(30);
	torch.set<Label>({marker}).set<Log>({marker});
	torch.set<spatial::Transform>({.position = {0.0F, 9.0F, 0.0F}, .scale = glm::vec3{1.0F}});
	hatch.set<Label>({marker});
	chest.destruct();
	session.worlds.Step(60);
	EXPECT_FALSE(chestThere.is_alive());
	EXPECT_TRUE(torchThere.is_alive());
	EXPECT_TRUE(hatchThere.is_alive());

	const Joined late = session.Join(true);
	const flecs::entity chestLate = level(*late.world);
	const flecs::entity torchLate = chestLate.lookup("Shelf::Torch");
	const flecs::entity hatchLate = chestLate.lookup("Shelf::Cart::Hatch");
	session.worlds.Step(90);
	EXPECT_FALSE(chestLate.is_alive());
	EXPECT_TRUE(torchLate.is_alive());
	EXPECT_TRUE(hatchLate.is_alive());
	EXPECT_EQ(client.sent->find(marker), std::string::npos);
	EXPECT_EQ(late.sent->find(marker), std::string::npos);
	if (torchThere.is_alive()) {
		EXPECT_FALSE(torchThere.has<Label>());
		EXPECT_LT(torchThere.get<spatial::Transform>().position.y, 1.0F);
	}

	crate.remove<Secret>();
	EXPECT_TRUE(session.worlds.StepUntil([&] {
		return under(client, torch) && under(client, hatch) && under(late, torch) && under(late, hatch);
	}));
	EXPECT_EQ(On(*client.world, torch), torchThere);
	EXPECT_EQ(On(*late.world, torch), torchLate);
}

TEST_P(ReplicationVisibility, HidingAndShowingQuicklyEndsInTheNewestState) {
	Session session{GetParam()};
	flecs::world& server = session.worlds.Server();
	// The Level each world loads for itself.
	const auto level = [](flecs::world& world) {
		return world.entity("Door").add<engine::ecs::LevelEntity>().add<Replicated>().set<spatial::Transform>({});
	};
	const flecs::entity door = level(server);
	const Joined client = session.Join(true);
	const flecs::entity doorThere = level(*client.world);
	const flecs::entity crate = Spawn(server, 1.0F);
	const flecs::entity watcher = Spawn(server, 2.0F);
	session.worlds.Step();
	watcher.set<Aim>({crate}).set<Watch>({crate});
	session.worlds.Step(60);

	int turn = 0;
	for (int frame = 0; frame < 600; ++frame) {
		// Every few Frames, from one Frame to longer than a round trip.
		if (frame % (1 + (frame / 50) % 9) == 0) {
			const bool hide = ++turn % 2 == 1;
			for (const flecs::entity e : {crate, door}) {
				hide ? e.add<Secret>() : e.remove<Secret>();
			}
		}
		crate.set<spatial::Transform>({.position = {float(frame % 17), 1.0F, 0.0F}, .scale = glm::vec3{1.0F}});
		crate.set<Label>({std::to_string(frame / 7)}).set<Log>({std::to_string(frame / 11)});
		door.set<Label>({std::to_string(frame / 13)}).set<Log>({std::to_string(frame / 5)});
		session.worlds.Step();
	}
	crate.remove<Secret>();
	door.remove<Secret>();
	const auto same = [&](const flecs::entity theirs) {
		const flecs::entity ours = On(*client.world, theirs);
		return ours
			   && Get<Label>(ours)
			   && Get<Log>(ours)
			   && Get<Label>(ours)->text == theirs.get<Label>().text
			   && Get<Log>(ours)->text == theirs.get<Log>().text
			   && glm::distance(ours.get<spatial::Transform>().position, theirs.get<spatial::Transform>().position)
					  < 0.01F;
	};
	const auto named = [&] {
		const flecs::entity ours = On(*client.world, watcher);
		return ours
			   && Get<Aim>(ours)
			   && Get<Aim>(ours)->target == On(*client.world, crate)
			   && Get<Watch>(ours)->target == On(*client.world, crate);
	};
	EXPECT_TRUE(session.worlds.StepUntil([&] { return same(crate) && same(door) && named(); }));
	EXPECT_EQ(On(*client.world, door), doorThere);

	// A Level entity that is hidden stays as it was.
	door.add<Secret>();
	session.worlds.Step(30);
	const std::string kept = doorThere.get<Label>().text;
	door.set<Label>({"newer"});
	session.worlds.Step(60);
	EXPECT_TRUE(doorThere.is_alive());
	EXPECT_FALSE(doorThere.has<NetworkIdentity>());
	EXPECT_EQ(doorThere.get<Label>().text, kept);
}

// What a prefab brought is destroyed on a Client as it is hidden, and has to be made again.
TEST_P(ReplicationVisibility, AChildMovedFromItsInstanceComesBackAsItsOwn) {
	Session session{GetParam()};
	flecs::world& server = session.worlds.Server();
	const Joined client = session.Join(true);
	const auto wagon = [&server] { return server.entity().is_a(server.lookup("Wagon")); };
	const flecs::entity first = wagon();
	const flecs::entity second = wagon();
	const flecs::entity theirs = second.lookup("Hatch");
	const flecs::entity other = first.lookup("Hatch");
	const flecs::entity secret = Spawn(server, 1.0F);
	session.worlds.Step();
	theirs.child_of(secret).set<Label>({"second"});
	const auto under = [&](const flecs::entity child, const flecs::entity parent) {
		const flecs::entity ours = On(*client.world, child);
		return ours && ours.parent() == On(*client.world, parent);
	};
	ASSERT_TRUE(session.worlds.StepUntil([&] { return under(theirs, secret); }));

	// Hidden, and another of the same name takes the place it left.
	secret.add<Secret>();
	session.worlds.Step(10);
	other.child_of(second).set<Label>({"first"});
	ASSERT_TRUE(session.worlds.StepUntil([&] { return under(other, second); }));
	secret.remove<Secret>();
	EXPECT_TRUE(session.worlds.StepUntil([&] {
		return under(theirs, secret)
			   && under(other, second)
			   && Get<Label>(On(*client.world, theirs))
			   && Get<Label>(On(*client.world, theirs))->text == "second"
			   && Get<Label>(On(*client.world, other))->text == "first";
	}));

	// What brought it is gone by the time it is shown again.
	second.destruct();
	secret.add<Secret>();
	session.worlds.Step(30);
	EXPECT_FALSE(On(*client.world, theirs));
	secret.remove<Secret>();
	EXPECT_TRUE(session.worlds.StepUntil([&] { return under(theirs, secret); }));
}

TEST_P(ReplicationVisibility, CarryingIntoHidingHidesBothAndTheControlledEntityIsAlwaysSent) {
	Session session{GetParam()};
	flecs::world& server = session.worlds.Server();
	const Joined other = session.Join(true);
	const Joined driver = session.Join(true);
	const flecs::entity vehicle = Spawn(server, 0.0F);
	const flecs::entity player = Spawn(server, 1.0F);
	const flecs::entity prop = Spawn(server, 2.0F);
	driver.client.add<networking::Controls>(player);
	session.worlds.Step();
	prop.child_of(player);
	ASSERT_TRUE(session.worlds.StepUntil([&] {
		return On(*other.world, prop) && On(*other.world, prop).parent() == On(*other.world, player);
	}));

	player.add<Secret>();
	EXPECT_TRUE(session.worlds.StepUntil([&] { return !On(*other.world, player) && !On(*other.world, prop); }));
	EXPECT_TRUE(On(*driver.world, player));
	EXPECT_TRUE(On(*driver.world, prop));

	player.remove<Secret>();
	vehicle.add<Secret>();
	player.child_of(vehicle);
	EXPECT_TRUE(session.worlds.StepUntil([&] {
		return !On(*other.world, vehicle)
			   && !On(*other.world, player)
			   && !On(*other.world, prop)
			   && On(*driver.world, player)
			   && On(*driver.world, player).parent() == On(*driver.world, vehicle);
	}));

	player.remove(flecs::ChildOf, flecs::Wildcard);
	EXPECT_TRUE(session.worlds.StepUntil([&] {
		return On(*other.world, player) && On(*other.world, prop) && !On(*driver.world, vehicle);
	}));
}

TEST_P(ReplicationVisibility, OwnerOnlyComponentsFollowControlAndParent) {
	Session session{GetParam()};
	flecs::world& server = session.worlds.Server();
	const auto level = [](flecs::world& world) {
		return world.entity("Safe").add<engine::ecs::LevelEntity>().add<Replicated>();
	};
	const flecs::entity safe = level(server).set<Ammo>({1}).set<Hand>({{1}});
	const Joined first = session.Join(false);
	const flecs::entity safeOnFirst = level(*first.world);
	const Joined second = session.Join(false);
	level(*second.world);
	const flecs::entity one = Spawn(server, 1.0F);
	const flecs::entity two = Spawn(server, 2.0F);
	const flecs::entity gun = Spawn(server, 3.0F).set<Ammo>({30}).set<Hand>({{4, 2}});
	session.worlds.Step();
	gun.child_of(one);
	first.client.add<networking::Controls>(one);
	second.client.add<networking::Controls>(two);

	const auto has = [&](const Joined& joined, const flecs::entity theirs) {
		const flecs::entity ours = On(*joined.world, theirs);
		const auto ammo = Get<Ammo>(ours);
		const auto hand = Get<Hand>(ours);
		return ammo && hand && ammo->rounds == theirs.get<Ammo>().rounds && *hand == theirs.get<Hand>();
	};
	const auto lacks = [&](const Joined& joined, const flecs::entity theirs) {
		const flecs::entity ours = On(*joined.world, theirs);
		return ours && !ours.has<Ammo>() && !ours.has<Hand>();
	};
	const auto settles = [&](const Joined& owner, const Joined& outsider) {
		const bool settled = session.worlds.StepUntil([&] { return has(owner, gun) && lacks(outsider, gun); });
		// Nothing later brings it back.
		session.worlds.Step(60);
		return settled && has(owner, gun) && lacks(outsider, gun);
	};
	EXPECT_TRUE(settles(first, second));

	gun.child_of(two);
	gun.set<Ammo>({29}).set<Hand>({{4}});
	EXPECT_TRUE(settles(second, first));

	second.client.remove<networking::Controls>(flecs::Wildcard);
	first.client.add<networking::Controls>(two);
	EXPECT_TRUE(settles(first, second));

	gun.set<Ammo>({28}).set<Hand>({{9, 9}});
	EXPECT_TRUE(settles(first, second));

	// An entity of the Level, given up as it is hidden, keeps nothing that was its owner's.
	first.client.add<networking::Controls>(safe);
	ASSERT_TRUE(session.worlds.StepUntil([&] { return has(first, safe); }));
	first.client.add<Blind>();
	first.client.add<networking::Controls>(one);
	safe.add<Secret>();
	EXPECT_TRUE(session.worlds.StepUntil([&] {
		return !safeOnFirst.has<NetworkIdentity>() && !safeOnFirst.has<Ammo>() && !safeOnFirst.has<Hand>();
	}));
}

// A Client keeps a Level entity the Server stops replicating, and who owns it may change with no one to tell it.
TEST_P(ReplicationVisibility, AnOwnerKeepsNothingOwnerOnlyOnAnEntityThatIsReleased) {
	Session session{GetParam()};
	flecs::world& server = session.worlds.Server();
	const auto level = [](flecs::world& world, const char* name) {
		return world.entity(name).add<engine::ecs::LevelEntity>().add<Replicated>().set<spatial::Transform>({});
	};
	const flecs::entity safe = level(server, "Safe").set<Ammo>({1}).set<Hand>({{1}});
	const flecs::entity vault = level(server, "Vault").set<Ammo>({2}).set<Hand>({{2}});
	const flecs::entity drawer = level(server, "Drawer").set<Ammo>({3}).set<Hand>({{3}});
	const Joined client = session.Join(false);
	const flecs::entity safeThere = level(*client.world, "Safe");
	const flecs::entity vaultThere = level(*client.world, "Vault");
	const flecs::entity drawerThere = level(*client.world, "Drawer");
	const flecs::entity other = Spawn(server, 1.0F);
	const auto owns = [](const flecs::entity e) { return e.has<Ammo>() && e.has<Hand>(); };
	const auto bare = [](const flecs::entity e) {
		return e.has<NetworkIdentity>() && !e.has<Ammo>() && !e.has<Hand>();
	};
	for (const auto& [theirs, ours] :
		 {std::pair{safe, safeThere}, std::pair{vault, vaultThere}, std::pair{drawer, drawerThere}}) {
		client.client.add<networking::Controls>(theirs);
		ASSERT_TRUE(session.worlds.StepUntil([&] { return owns(ours); }));

		if (theirs == drawer) {
			// Destroyed and made again under its name within a Frame, which a Client takes for the same one.
			client.client.add<networking::Controls>(other);
			theirs.destruct();
			const flecs::entity remade = level(server, "Drawer").set<Ammo>({4}).set<Hand>({{4}});
			EXPECT_TRUE(session.worlds.StepUntil([&] { return bare(ours); })) << remade.name();
			continue;
		}
		theirs.remove<Replicated>();
		ASSERT_TRUE(session.worlds.StepUntil([&] { return !ours.has<NetworkIdentity>(); }));
		client.client.add<networking::Controls>(other);
		theirs.set<Ammo>({9}).set<Hand>({{9}});
		session.worlds.Step(10);
		// One is hidden by the time it is replicated again.
		if (theirs == vault) {
			client.client.add<Blind>();
			theirs.add<Secret>();
		}
		theirs.add<Replicated>();
		session.worlds.Step(60);
		EXPECT_FALSE(ours.has<Ammo>()) << ours.name();
		EXPECT_FALSE(ours.has<Hand>()) << ours.name();
	}
}

TEST_P(ReplicationVisibility, AMessageToAHiddenTargetRunsNoHandlerAndTheSessionGoesOn) {
	Session session{GetParam(), {}};
	flecs::world& server = session.worlds.Server();
	const Joined client = session.Join(true);
	const flecs::entity crate = Spawn(server, 1.0F);
	ASSERT_TRUE(session.worlds.StepUntil([&] { return static_cast<bool>(On(*client.world, crate)); }));
	const NetworkId id = IdOf(crate);

	networking::SendToServer(*client.world, Use{}, id);
	session.worlds.Step(5);
	EXPECT_EQ(server.get<Used>().count, 1);

	// Sent while the Client still had it, and delivered once it is hidden.
	crate.add<Secret>();
	networking::SendToServer(*client.world, Use{}, id);
	session.worlds.Step(5);
	networking::SendToServer(*client.world, Use{}, NetworkId{12345});
	session.worlds.Step(5);

	EXPECT_EQ(server.get<Used>().count, 1);
	ASSERT_TRUE(client.client.is_alive());
	EXPECT_EQ(client.client.get<networking::DroppedTargets>().count, 2U);
	EXPECT_EQ(client.world->get<networking::NetworkStatus>().progress, networking::JoinProgress::Joined);
}

} // namespace
