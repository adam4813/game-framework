#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>

#include <gtest/gtest.h>

#include "engine/networking/network_role.hpp" // nothing public changes the role yet
#include "engine_world.hpp"

using engine::ecs::RemoteClientOnly;
using engine::ecs::ServerOnly;
using engine::networking::NetworkRole;
using engine::networking::NetworkStatus;
using engine::networking::SetNetworkRole;

namespace {

// The probes that ran, as "<tag>/<pipeline>".
using Ran = std::set<std::string>;

const Ran kUnmarked{"unmarked/sample", "unmarked/frame", "unmarked/tick"};
const Ran kServer{"server/sample", "server/frame", "server/tick"};
const Ran kRemote{"remote/sample", "remote/frame", "remote/tick"};

Ran Both(Ran a, const Ran& b) {
	a.insert(b.begin(), b.end());
	return a;
}

// One system per tag per pipeline, each noting that it ran. With no `parent`, they are a module's gameplay systems.
void AddProbes(const flecs::world& world, Ran& ran, const flecs::entity parent = {}) {
	const auto add = [&](const std::string& tag, const std::string& pipeline) {
		const std::string name = tag + "/" + pipeline;
		flecs::entity system = world.system().kind(flecs::OnUpdate).run([&ran, name](flecs::iter& it) {
			ran.insert(name);
			while (it.next()) {}
		});
		if (parent) {
			system.child_of(parent);
		}
		else {
			system.add<engine::ecs::GameScene>();
		}
		if (pipeline == "sample") {
			system.add<engine::ecs::FrameSample>();
		}
		else if (pipeline == "tick") {
			system.add<engine::ecs::FixedStep>();
		}
		if (tag == "server") {
			system.add<ServerOnly>();
		}
		else if (tag == "remote") {
			system.add<RemoteClientOnly>();
		}
	};
	for (const auto* tag : {"unmarked", "server", "remote"}) {
		for (const auto* pipeline : {"sample", "frame", "tick"}) {
			add(tag, pipeline);
		}
	}
}

// The probes one Frame runs.
Ran StepAndCollect(test_support::EngineWorld& world, Ran& ran) {
	ran.clear();
	world.Step(1, 2.5F / 60.0F); // always at least one Tick
	return ran;
}

struct FirstSceneTag {};
struct SecondSceneTag {};

// A scene whose systems are created when it loads, into its own set.
class ProbeScene : public engine::scene::SceneBase {
public:
	ProbeScene(std::string name, Ran& ran) : name_(std::move(name)), ran_(ran) {}

	void Load(flecs::world& world) override {
		root_ = world.entity(name_.c_str());
		AddProbes(world, ran_, root_);
	}

	void Unload(flecs::world&) override { root_.destruct(); }

private:
	std::string name_;
	Ran& ran_;
	flecs::entity root_;
};

TEST(NetworkRole, AWorldWithoutNetworkingRunsServerOnlySystemsAndNoRemoteClientOnlyOnes) {
	test_support::EngineWorld w;
	Ran ran;
	AddProbes(w.World(), ran);
	engine::scene::RegisterScene<FirstSceneTag>(w.World(), std::make_shared<engine::scene::SceneBase>());
	engine::scene::ActivateScene<FirstSceneTag>(w.World());

	EXPECT_EQ(StepAndCollect(w, ran), Both(kUnmarked, kServer));
}

TEST(NetworkRole, ARoleChangeSwitchesTheSystemsOfARunningScene) {
	test_support::EngineWorld w{".", [](engine::EngineContext& ctx) {
									ctx.GetModuleRegistry().Import(*ctx.GetWorld(), "networking");
								}};
	flecs::world& world = w.World();
	EXPECT_EQ(world.get<NetworkStatus>().role, NetworkRole::Server);

	Ran module_ran;
	Ran scene_ran;
	AddProbes(world, module_ran);
	engine::scene::RegisterScene<FirstSceneTag>(world, std::make_shared<ProbeScene>("First", scene_ran));
	engine::scene::RegisterScene<SecondSceneTag>(world, std::make_shared<ProbeScene>("Second", scene_ran));
	engine::scene::ActivateScene<FirstSceneTag>(world);

	// A role change asked for from inside the pipeline, as a networking system will.
	std::optional<std::pair<NetworkRole, bool>> request;
	world.system("ChangeRole").kind(flecs::OnLoad).run([&request](flecs::iter& it) {
		if (request) {
			SetNetworkRole(it.stage(), request->first, request->second);
			request.reset();
		}
		while (it.next()) {}
	});

	const auto expect_running = [&](const Ran& expected) {
		module_ran.clear();
		EXPECT_EQ(StepAndCollect(w, scene_ran), expected) << "scene systems";
		EXPECT_EQ(module_ran, expected) << "module systems";
	};

	expect_running(Both(kUnmarked, kServer));

	SetNetworkRole(world, NetworkRole::RemoteClient);
	EXPECT_EQ(world.get<NetworkStatus>().role, NetworkRole::RemoteClient);
	expect_running(Both(kUnmarked, kRemote));

	// Frozen: still a Remote Client, but neither kind runs.
	request = {NetworkRole::RemoteClient, true};
	world.progress(0.0F); // ChangeRole is a Frame system: one Frame to ask, so the next one is all in the new role
	EXPECT_TRUE(world.get<NetworkStatus>().frozen);
	expect_running(kUnmarked);

	request = {NetworkRole::RemoteClient, false};
	world.progress(0.0F);
	expect_running(Both(kUnmarked, kRemote));

	// The Scene switch: the second scene's systems are added while the role is already set.
	engine::scene::ActivateScene<SecondSceneTag>(world);
	expect_running(Both(kUnmarked, kRemote));

	// A system tagged while it is disabled, then enabled.
	flecs::entity late = world.system().kind(flecs::OnUpdate).run([&module_ran](flecs::iter& it) {
		module_ran.insert("disabled when tagged");
		while (it.next()) {}
	});
	late.disable();
	late.add<ServerOnly>();
	late.enable();
	expect_running(Both(kUnmarked, kRemote));
	late.destruct();

	SetNetworkRole(world, NetworkRole::Server);
	expect_running(Both(kUnmarked, kServer));
}

} // namespace
