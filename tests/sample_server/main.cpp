// A Server program as small as one gets, driven by sample_server_test through files in the directory it is given:
// `ready` once it has run some Frames (holding the milliseconds they took), `saves` with a line per save.
//
//   sample_server <directory> [--api <port>] [--hang-in-save]

#include <charconv>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string_view>
#include <thread>

#include "engine/app/run_headless.hpp"

namespace {

constexpr int kFramesBeforeReady = 11;

} // namespace

int main(const int argc, char** argv) {
	if (argc < 2) {
		return 2;
	}
	const std::filesystem::path directory = argv[1];
	engine::HeadlessConfig config{.log_file = (directory / "server.log").string(), .frame_rate = 100.0};
	bool hang = false;
	for (int i = 2; i < argc; ++i) {
		const std::string_view argument = argv[i];
		if (argument == "--hang-in-save") {
			hang = true;
		}
		else if (argument == "--api" && i + 1 < argc) {
			const std::string_view text = argv[++i];
			int port = 0;
			std::from_chars(text.data(), text.data() + text.size(), port);
			config.rest_port = port;
		}
	}
	config.save = [directory, hang](flecs::world&) {
		std::ofstream(directory / "saves", std::ios::app) << "saved\n";
		while (hang) {
			std::this_thread::sleep_for(std::chrono::seconds(1));
		}
	};

	return engine::RunHeadless(config, [&directory](flecs::world& world) {
		struct Progress {
			int frames{0};
			std::chrono::steady_clock::time_point start;
		};
		const auto progress = std::make_shared<Progress>();
		world.system("ReportReady").run([directory, progress](flecs::iter& it) {
			while (it.next()) {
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
}
