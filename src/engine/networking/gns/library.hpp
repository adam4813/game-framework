#pragma once

// GameNetworkingSockets itself: started while a Transport lives, and where its incoming connections go. Internal to the
// adapter.

#include <expected>
#include <memory>
#include <string>
#include <vector>

#include <steam/isteamnetworkingutils.h>
#include <steam/steamnetworkingsockets.h>

namespace engine::networking::gns {

// Holding one keeps the library started. The last one to go shuts it down.
class Library {
public:
	[[nodiscard]] static std::expected<std::unique_ptr<Library>, std::string> Acquire();
	~Library();
	Library(const Library&) = delete;
	Library& operator=(const Library&) = delete;

private:
	Library() = default;
};

// A listening socket and the connections it has accepted since they were last taken. The library calls back about every
// socket in the process from whichever thread polls, so what it says is held here, for the owner's own Poll().
class ListenSocket {
public:
	// `options` are the socket's, which its connections inherit.
	ListenSocket(const SteamNetworkingIPAddr& address, std::vector<SteamNetworkingConfigValue_t> options);
	~ListenSocket();
	ListenSocket(const ListenSocket&) = delete;
	ListenSocket& operator=(const ListenSocket&) = delete;

	[[nodiscard]] bool Listening() const { return socket != k_HSteamListenSocket_Invalid; }
	[[nodiscard]] std::vector<HSteamNetConnection> TakeAccepted();

private:
	static void OnStatusChanged(SteamNetConnectionStatusChangedCallback_t* change);

	HSteamListenSocket socket{k_HSteamListenSocket_Invalid};
	std::vector<HSteamNetConnection> accepted; // guarded by the routes' mutex
};

} // namespace engine::networking::gns
