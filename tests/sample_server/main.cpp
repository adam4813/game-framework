// A Server program as small as one gets, driven by sample_server_test through files in the directory it is given:
// `ready` once it has run some Frames (holding the milliseconds they took), `saves` with a line per save.
//
//   sample_server <directory> [--api <port>] [--hang-in-save] [--remote-clients] [--host <port>]
//
// With --remote-clients it hosts, and two Remote Clients join it from worlds of their own in this process. `ready` then
// waits for them, each save line counts the Client entities, and `clients` says how each one's Session ended.
//
// With --host, built with the GameNetworkingSockets Transport, it is a Dedicated Server on that UDP port of loopback. It
// answers each Ping (play_messages.hpp), and `players` holds the number of Client entities.

#include <charconv>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string_view>
#include <thread>
#include <vector>

#include "engine/app/run_headless.hpp"
#include "engine/engine.hpp"

#ifdef SAMPLE_SERVER_GNS
#include "engine/networking/gns/gns_transport.hpp"
#include "play_messages.hpp"
#endif

namespace {

constexpr int kFramesBeforeReady = 11;

namespace networking = engine::networking;

// The Remote Clients, stepped from the Server's Frames and from its stop. They outlive the Server's world.
struct RemoteClients {
	std::vector<std::unique_ptr<engine::EngineContext>> worlds;

	void Step() {
		for (const auto& context : worlds) {
			engine::fixed_step::RunFrame(*context->GetWorld(), 0.01F);
		}
	}

	[[nodiscard]] bool AllJoined() const {
		for (const auto& context : worlds) {
			if (context->GetWorld()->get<networking::NetworkStatus>().progress != networking::JoinProgress::Joined) {
				return false;
			}
		}
		return true;
	}
};

void HostWithRemoteClients(flecs::world& world, RemoteClients& clients) {
	world.import<networking::NetworkingModule>();
	world.get_mut<networking::NetworkSettings>().localClient = false;
	const auto listener = std::make_shared<networking::InMemoryTransport>();
	networking::Host(world, {.transports = {listener}});
	for (int i = 0; i < 2; ++i) {
		auto context = std::make_unique<engine::EngineContext>();
		context->GetModuleRegistry().Import(*context->GetWorld(), "networking");
		networking::Join(*context->GetWorld(), {listener->MakeConnectingEnd()});
		clients.worlds.push_back(std::move(context));
	}
	world.system("StepRemoteClients").kind(flecs::OnUpdate).run([&clients](flecs::iter& it) {
		while (it.next()) {}
		clients.Step();
	});
	// So the Server's wait for its goodbyes ends as soon as they have arrived.
	world.get_mut<engine::core::StopSteps>().steps.push_back({.finished = [&clients](flecs::world&) {
		clients.Step();
		return true;
	}});
}

// Does nothing in a build without the Transport.
void HostOnPort(
	[[maybe_unused]] flecs::world& world,
	[[maybe_unused]] const std::uint16_t port,
	[[maybe_unused]] const std::filesystem::path& directory
) {
#ifdef SAMPLE_SERVER_GNS
	world.import<networking::NetworkingModule>();
	networking::RegisterGnsTransport(world);
	sample::RegisterPlayMessages(world);
	world.get_mut<networking::NetworkSettings>().localClient = false;
	networking::Host(world, {.port = port, .bindAddress = "127.0.0.1"});
	world.system("ReportPlayers").run([directory, reported = std::make_shared<int>(-1)](flecs::iter& it) {
		while (it.next()) {}
		const auto& status = it.world().get<networking::NetworkStatus>();
		const int players = status.hosting ? it.world().count<networking::Client>() : -1;
		if (players != *reported) {
			*reported = players;
			std::ofstream(directory / "players.tmp") << players;
			std::error_code ignored; // a reader has it open: the next change writes it again
			std::filesystem::rename(directory / "players.tmp", directory / "players", ignored);
		}
	});
#endif
}

} // namespace

int main(const int argc, char** argv) {
	if (argc < 2) {
		return 2;
	}
	const std::filesystem::path directory = argv[1];
	engine::HeadlessConfig config{.log_file = (directory / "server.log").string(), .frame_rate = 100.0};
	bool hang = false;
	bool host = false;
	std::uint16_t udpPort = 0;
	for (int i = 2; i < argc; ++i) {
		const std::string_view argument = argv[i];
		if (argument == "--hang-in-save") {
			hang = true;
		}
		else if (argument == "--remote-clients") {
			host = true;
		}
		else if (argument == "--host" && i + 1 < argc) {
			const std::string_view text = argv[++i];
			std::from_chars(text.data(), text.data() + text.size(), udpPort);
		}
		else if (argument == "--api" && i + 1 < argc) {
			const std::string_view text = argv[++i];
			int port = 0;
			std::from_chars(text.data(), text.data() + text.size(), port);
			config.rest_port = port;
		}
	}
	RemoteClients clients;
	config.save = [directory, hang, host](flecs::world& world) {
		std::ofstream file(directory / "saves", std::ios::app);
		file << "saved";
		if (host) {
			file << " with " << world.count<networking::Client>() << " Clients";
		}
		file << "\n" << std::flush;
		while (hang) {
			std::this_thread::sleep_for(std::chrono::seconds(1));
		}
	};

	const int code = engine::RunHeadless(config, [&directory, &clients, host, udpPort](flecs::world& world) {
		if (host) {
			HostWithRemoteClients(world, clients);
		}
		if (udpPort != 0) {
			HostOnPort(world, udpPort, directory);
		}
		struct Progress {
			int frames{0};
			std::chrono::steady_clock::time_point start;
		};
		const auto progress = std::make_shared<Progress>();
		world.system("ReportReady").run([directory, progress, &clients](flecs::iter& it) {
			while (it.next()) {}
			if (!clients.AllJoined()) {
				return;
			}
			if (progress->frames == 0) {
				progress->start = std::chrono::steady_clock::now();
			}
			if (++progress->frames == kFramesBeforeReady) {
				const auto elapsed = std::chrono::steady_clock::now() - progress->start;
				// Written whole, then renamed, so the test never reads half of it.
				std::ofstream(directory / "ready.tmp")
					<< std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count();
				std::filesystem::rename(directory / "ready.tmp", directory / "ready");
			}
		});
	});
	if (host) {
		std::ofstream file(directory / "clients");
		for (const auto& context : clients.worlds) {
			const auto& status = context->GetWorld()->get<networking::NetworkStatus>();
			file
				<< (status.failure == networking::NetworkFailure::ServerClosed ? "told the Server closed" : "not told")
				<< "\n";
		}
	}
	return code;
}
