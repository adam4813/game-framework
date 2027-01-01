#include "library.hpp"

#include <format>
#include <map>
#include <mutex>
#include <utility>

namespace engine::networking::gns {

namespace {

std::mutex usersMutex;
int users = 0;

std::mutex routesMutex;

std::map<HSteamListenSocket, ListenSocket*>& Routes() {
	static std::map<HSteamListenSocket, ListenSocket*> routes;
	return routes;
}

} // namespace

std::expected<std::unique_ptr<Library>, std::string> Library::Acquire() {
	const std::lock_guard lock(usersMutex);
	if (users == 0) {
		SteamDatagramErrMsg error;
		if (!GameNetworkingSockets_Init(nullptr, error)) {
			return std::unexpected(std::format("GameNetworkingSockets couldn't start: {}", error));
		}
	}
	++users;
	return std::unique_ptr<Library>(new Library());
}

Library::~Library() {
	const std::lock_guard lock(usersMutex);
	if (--users == 0) {
		GameNetworkingSockets_Kill();
	}
}

ListenSocket::ListenSocket(const SteamNetworkingIPAddr& address, std::vector<SteamNetworkingConfigValue_t> options) {
	options.emplace_back().SetPtr(
		k_ESteamNetworkingConfig_Callback_ConnectionStatusChanged,
		reinterpret_cast<void*>(&ListenSocket::OnStatusChanged)
	);
	const std::lock_guard lock(routesMutex);
	socket = SteamNetworkingSockets()->CreateListenSocketIP(address, static_cast<int>(options.size()), options.data());
	if (Listening()) {
		Routes()[socket] = this;
	}
}

ListenSocket::~ListenSocket() {
	if (!Listening()) {
		return;
	}
	{
		const std::lock_guard lock(routesMutex);
		Routes().erase(socket);
	}
	// Closes whatever was accepted and never taken, too.
	SteamNetworkingSockets()->CloseListenSocket(socket);
}

std::vector<HSteamNetConnection> ListenSocket::TakeAccepted() {
	const std::lock_guard lock(routesMutex);
	return std::exchange(accepted, {});
}

// Only a connection that is arriving needs telling: every other change is read from the connection itself.
void ListenSocket::OnStatusChanged(SteamNetConnectionStatusChangedCallback_t* change) {
	if (change->m_info.m_eState != k_ESteamNetworkingConnectionState_Connecting
		|| change->m_info.m_hListenSocket == k_HSteamListenSocket_Invalid) {
		return;
	}
	const std::lock_guard lock(routesMutex);
	const auto route = Routes().find(change->m_info.m_hListenSocket);
	if (route != Routes().end() && SteamNetworkingSockets()->AcceptConnection(change->m_hConn) == k_EResultOK) {
		route->second->accepted.push_back(change->m_hConn);
	}
	else {
		SteamNetworkingSockets()->CloseConnection(change->m_hConn, 0, nullptr, false);
	}
}

} // namespace engine::networking::gns
