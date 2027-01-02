// The sample Server as its owner runs it: its own process with no display, stopped by SIGTERM (POSIX) or Ctrl+Break
// (Windows, where Ctrl+C can't be sent to one process group; both reach the same handler).

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#ifdef SAMPLE_SERVER_GNS
#include "engine/engine.hpp"
#include "engine/networking/gns/gns_transport.hpp"
#include "free_udp_port.hpp"
#include "play_messages.hpp"
#endif
#include "temp_directory.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include <windows.h>
#else
#include <csignal>

#include <netinet/in.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;
#endif

namespace {

using namespace std::chrono_literals;

// Generous: only a broken server gets near it.
constexpr auto kTimeout = 30s;

bool WaitFor(const std::function<bool()>& done) {
	const auto deadline = std::chrono::steady_clock::now() + kTimeout;
	while (!done()) {
		if (std::chrono::steady_clock::now() > deadline) {
			return false;
		}
		std::this_thread::sleep_for(2ms);
	}
	return true;
}

std::string ReadText(const std::filesystem::path& path) {
	std::ifstream file(path);
	std::ostringstream text;
	text << file.rdbuf();
	return text.str();
}

#ifdef _WIN32

class Server {
public:
	explicit Server(const std::vector<std::string>& arguments) {
		std::string command = "\"" SAMPLE_SERVER_PATH "\"";
		for (const std::string& argument : arguments) {
			command += " \"" + argument + "\"";
		}
		// Ctrl+Break reaches only processes on the sender's console; a test run without one needs one.
		AllocConsole();
		STARTUPINFOA startup{.cb = sizeof(STARTUPINFOA)};
		if (!CreateProcessA(
				nullptr,
				command.data(),
				nullptr,
				nullptr,
				TRUE,
				CREATE_NEW_PROCESS_GROUP,
				nullptr,
				nullptr,
				&startup,
				&process_
			)) {
			ADD_FAILURE() << "couldn't start " << command << ": error " << GetLastError();
		}
	}
	~Server() {
		if (process_.hProcess != nullptr) {
			TerminateProcess(process_.hProcess, 1); // does nothing to one that already exited
			WaitForSingleObject(process_.hProcess, INFINITE);
			CloseHandle(process_.hProcess);
			CloseHandle(process_.hThread);
		}
	}
	Server(const Server&) = delete;
	Server& operator=(const Server&) = delete;

	void Stop() const { EXPECT_TRUE(GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, process_.dwProcessId)); }

	// The exit code, or empty when it hasn't exited in time.
	std::optional<int> Wait() const {
		DWORD code = 0;
		const auto timeout = static_cast<DWORD>(std::chrono::milliseconds(kTimeout).count());
		if (WaitForSingleObject(process_.hProcess, timeout) != WAIT_OBJECT_0
			|| !GetExitCodeProcess(process_.hProcess, &code)) {
			return std::nullopt;
		}
		return static_cast<int>(code);
	}

private:
	PROCESS_INFORMATION process_{};
};

using Socket = SOCKET;

void CloseSocket(const Socket socket) { closesocket(socket); }

void SetEnvironment(const char* name, const char* value) { SetEnvironmentVariableA(name, value); }

#else

class Server {
public:
	explicit Server(const std::vector<std::string>& arguments) {
		std::vector<std::string> words{SAMPLE_SERVER_PATH};
		words.insert(words.end(), arguments.begin(), arguments.end());
		std::vector<char*> argv;
		for (std::string& word : words) {
			argv.push_back(word.data());
		}
		argv.push_back(nullptr);
		if (const int error = posix_spawn(&pid_, SAMPLE_SERVER_PATH, nullptr, nullptr, argv.data(), environ)) {
			pid_ = 0;
			ADD_FAILURE() << "couldn't start " SAMPLE_SERVER_PATH ": error " << error;
		}
	}
	~Server() {
		if (pid_ > 0) {
			kill(pid_, SIGKILL);
			waitpid(pid_, nullptr, 0);
		}
	}
	Server(const Server&) = delete;
	Server& operator=(const Server&) = delete;

	void Stop() const { EXPECT_EQ(kill(pid_, SIGTERM), 0); }

	// The exit code, or empty when it hasn't exited in time or a signal killed it.
	std::optional<int> Wait() {
		int status = 0;
		if (pid_ <= 0 || !WaitFor([&] { return waitpid(pid_, &status, WNOHANG) == pid_; })) {
			return std::nullopt;
		}
		pid_ = 0;
		return WIFEXITED(status) ? std::optional<int>{WEXITSTATUS(status)} : std::nullopt;
	}

private:
	pid_t pid_{0};
};

using Socket = int;

void CloseSocket(const Socket socket) { close(socket); }

void SetEnvironment(const char* name, const char* value) {
	if (value != nullptr) {
		setenv(name, value, 1);
	}
	else {
		unsetenv(name);
	}
}

#endif

sockaddr_in Address(const uint32_t host, const int port) {
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(host);
	address.sin_port = htons(static_cast<uint16_t>(port));
	return address;
}

// Binds and listens on `port` (0: any free one) and lets go again. The port it got, or empty when something else
// listens there. Quicker than connecting, which Windows retries for seconds on a closed port.
std::optional<int> TryListen(const int port) {
	const Socket listener = socket(AF_INET, SOCK_STREAM, 0);
#ifndef _WIN32
	const int reuse = 1; // not past a live listener on Linux, only past a closed connection's leftovers
	setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
#endif
	sockaddr_in address = Address(INADDR_LOOPBACK, port);
	socklen_t size = sizeof(address);
	std::optional<int> got;
	if (bind(listener, reinterpret_cast<sockaddr*>(&address), size) == 0
		&& listen(listener, 1) == 0
		&& getsockname(listener, reinterpret_cast<sockaddr*>(&address), &size) == 0) {
		got = ntohs(address.sin_port);
	}
	CloseSocket(listener);
	return got;
}

// A port nothing listens on, clear of the ones games serve the Flecs API on.
int FreePort() {
	for (;;) {
		const int port = TryListen(0).value_or(0);
		if (port != 0 && (port < 27750 || port > 27760)) {
			return port;
		}
	}
}

bool Connects(const int port) {
	const Socket client = socket(AF_INET, SOCK_STREAM, 0);
	sockaddr_in address = Address(INADDR_LOOPBACK, port);
	const bool connected = connect(client, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0;
	CloseSocket(client);
	return connected;
}

class SampleServer : public testing::Test {
protected:
	void SetUp() override {
#ifdef _WIN32
		WSADATA data;
		ASSERT_EQ(WSAStartup(MAKEWORD(2, 2), &data), 0);
#endif
		std::filesystem::create_directories(directory_.Path());
		SetEnvironment("FLECS_REST_PORT", nullptr); // the Server started next inherits this process's environment
	}

	[[nodiscard]] std::string Directory() const { return directory_.Path().string(); }
	[[nodiscard]] bool WaitForFile(const std::string& name) const {
		return WaitFor([&] { return std::filesystem::exists(directory_.Path() / name); });
	}
	[[nodiscard]] std::string Text(const std::string& name) const { return ReadText(directory_.Path() / name); }

	test_support::TempDirectory directory_{"sample_server"};
};

TEST_F(SampleServer, StopSavesOnceAndExitsWithZeroAndTheApiStaysClosedUnasked) {
	const int port = FreePort();
	SetEnvironment("FLECS_REST_PORT", std::to_string(port).c_str());
	Server server({Directory()});
	ASSERT_TRUE(WaitForFile("ready"));

	// 10 Frame periods at 100 Frames a second: the loop waits between Frames rather than spinning.
	EXPECT_GE(std::stoi(Text("ready")), 90);
	EXPECT_TRUE(TryListen(port)) << "the variable alone opened the Flecs API";
	EXPECT_EQ(Text("saves"), "");

	server.Stop();
	EXPECT_EQ(server.Wait(), 0);
	EXPECT_EQ(Text("saves"), "saved\n");
}

TEST_F(SampleServer, AStoppingServerTellsItsRemoteClientsAndSavesWithThemStillPresent) {
	Server server({Directory(), "--remote-clients"});
	ASSERT_TRUE(WaitForFile("ready"));

	server.Stop();
	EXPECT_EQ(server.Wait(), 0);
	EXPECT_EQ(Text("saves"), "saved with 2 Clients\n");
	EXPECT_EQ(Text("clients"), "told the Server closed\ntold the Server closed\n");
}

TEST_F(SampleServer, TheApiOpensWhenAskedForAndClosesWithTheProgram) {
	const int port = FreePort();
	Server server({Directory(), "--api", std::to_string(port)});
	ASSERT_TRUE(WaitForFile("ready"));
	// Flecs listens from a thread of its own, which may start after the first Frames.
	EXPECT_TRUE(WaitFor([port] { return Connects(port); }));

	server.Stop();
	EXPECT_EQ(server.Wait(), 0);
	EXPECT_TRUE(TryListen(port));
}

TEST_F(SampleServer, ASecondStopEndsAHungSaveAtOnce) {
	Server server({Directory(), "--hang-in-save"});
	ASSERT_TRUE(WaitForFile("ready"));

	server.Stop();
	ASSERT_TRUE(WaitForFile("saves"));
	server.Stop();

	const std::optional<int> code = server.Wait();
	ASSERT_TRUE(code);
	EXPECT_NE(*code, 0);
}

#ifdef SAMPLE_SERVER_GNS

namespace networking = engine::networking;

// This process's Client of the sample Server, which is another program.
struct Player {
	std::unique_ptr<engine::EngineContext> context = std::make_unique<engine::EngineContext>();
	flecs::world& world = *context->GetWorld();
	std::vector<int> pongs;

	Player() {
		context->GetModuleRegistry().Import(world, "networking");
		networking::RegisterGnsTransport(world);
		sample::RegisterPlayMessages(world, [this](const int number) { pongs.push_back(number); });
	}

	bool StepUntil(const std::function<bool()>& done) const {
		return WaitFor([&] {
			engine::fixed_step::RunFrame(world, 0.005F);
			return done();
		});
	}
	[[nodiscard]] const networking::NetworkStatus& Status() const { return world.get<networking::NetworkStatus>(); }
};

TEST_F(SampleServer, AnotherProgramJoinsByAddressPlaysAndLeaves) {
	const std::uint16_t port = test_support::FreeUdpPort();
	Server server({Directory(), "--host", std::to_string(port)});
	ASSERT_TRUE(WaitForFile("players"));
	ASSERT_EQ(Text("players"), "0") << Text("server.log");

	Player player;
	networking::Join(player.world, "127.0.0.1:" + std::to_string(port));
	ASSERT_TRUE(player.StepUntil([&] { return player.Status().progress == networking::JoinProgress::Joined; }))
		<< player.Status().failureText;
	EXPECT_TRUE(player.StepUntil([&] { return Text("players") == "1"; }));

	networking::SendToServer(player.world, sample::Ping{7});
	EXPECT_TRUE(player.StepUntil([&] { return !player.pongs.empty(); }));
	EXPECT_EQ(player.pongs, std::vector<int>{7});

	networking::Leave(player.world);
	// Well inside the 10 s silence limit, so the Server was told rather than left to notice.
	const auto left = std::chrono::steady_clock::now();
	EXPECT_TRUE(player.StepUntil([&] { return Text("players") == "0"; }));
	EXPECT_LT(std::chrono::steady_clock::now() - left, 5s);

	server.Stop();
	EXPECT_EQ(server.Wait(), 0);
}

// The Server is ended without a word, as by a crash or a pulled cable.
TEST_F(SampleServer, AServerThatStopsAnsweringIsNoticedAfterTheSilenceSetting) {
	const std::uint16_t port = test_support::FreeUdpPort();
	std::optional<Server> server;
	server.emplace(std::vector<std::string>{Directory(), "--host", std::to_string(port)});
	ASSERT_TRUE(WaitForFile("players"));

	Player player;
	player.world.get_mut<networking::NetworkSettings>().silenceSeconds = 3.0F;
	networking::Join(player.world, "127.0.0.1:" + std::to_string(port));
	ASSERT_TRUE(player.StepUntil([&] { return player.Status().progress == networking::JoinProgress::Joined; }))
		<< player.Status().failureText;

	server.reset();
	const auto killed = std::chrono::steady_clock::now();
	ASSERT_TRUE(player.StepUntil([&] { return player.Status().failure != networking::NetworkFailure::None; }));
	const auto noticed = std::chrono::steady_clock::now() - killed;
	EXPECT_EQ(player.Status().failure, networking::NetworkFailure::Silent);
	// Something arrived within the second before, the keep-alive's interval, so no sooner than 2 s.
	EXPECT_GE(noticed, 2s) << player.Status().failureText;
	EXPECT_LT(noticed, 8s) << player.Status().failureText;
}

#endif

} // namespace
