#pragma once

// A UDP port for a test to listen on. A listener must be given a port number, so this asks the system for a free one
// and lets go of it again; something else may take it in between, so listen at once and try another if that fails.

#include <cstdint>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace test_support {

// Bound to loopback, and clear of the ports games serve the Flecs API on. 0 when the system gave none.
inline std::uint16_t FreeUdpPort() {
#ifdef _WIN32
	WSADATA data;
	if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
		return 0;
	}
#endif
	std::uint16_t port = 0;
	for (int attempt = 0; attempt < 10 && (port == 0 || (port >= 27750 && port <= 27760)); ++attempt) {
		const auto udp = socket(AF_INET, SOCK_DGRAM, 0);
		sockaddr_in address{};
		address.sin_family = AF_INET;
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		socklen_t size = sizeof(address);
		if (bind(udp, reinterpret_cast<sockaddr*>(&address), size) == 0
			&& getsockname(udp, reinterpret_cast<sockaddr*>(&address), &size) == 0) {
			port = ntohs(address.sin_port);
		}
#ifdef _WIN32
		closesocket(udp);
#else
		close(udp);
#endif
	}
#ifdef _WIN32
	WSACleanup();
#endif
	return port;
}

} // namespace test_support
