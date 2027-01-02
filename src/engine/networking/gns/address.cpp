#include "address.hpp"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstring>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

namespace engine::networking::gns {

namespace {

std::optional<std::uint16_t> ParsePort(const std::string_view text) {
	std::uint16_t port = 0;
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), port);
	if (error != std::errc{} || end != text.data() + text.size() || port == 0) {
		return std::nullopt;
	}
	return port;
}

std::optional<IpBytes> Resolve(const std::string& name) {
#ifdef _WIN32
	// Its own, since the library may shut down, and take its own with it, while this runs.
	WSADATA data;
	if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
		return std::nullopt;
	}
#endif
	std::optional<IpBytes> found;
	addrinfo hints{};
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_DGRAM;
	addrinfo* results = nullptr;
	if (getaddrinfo(name.c_str(), nullptr, &hints, &results) == 0) {
		for (const addrinfo* result = results; result != nullptr; result = result->ai_next) {
			if (result->ai_family == AF_INET) {
				const auto* address = reinterpret_cast<const sockaddr_in*>(result->ai_addr);
				found = IpBytes{};
				std::memcpy(found->bytes.data(), &address->sin_addr, 4);
				break;
			}
			if (result->ai_family == AF_INET6 && !found) {
				const auto* address = reinterpret_cast<const sockaddr_in6*>(result->ai_addr);
				found = IpBytes{.v6 = true};
				std::memcpy(found->bytes.data(), &address->sin6_addr, 16);
			}
		}
		freeaddrinfo(results);
	}
#ifdef _WIN32
	WSACleanup();
#endif
	return found;
}

} // namespace

std::optional<HostPort> SplitAddress(const std::string_view address, const std::uint16_t defaultPort) {
	std::string_view host = address;
	std::optional<std::string_view> port;
	if (address.starts_with('[')) {
		const std::size_t close = address.find(']');
		if (close == std::string_view::npos) {
			return std::nullopt;
		}
		host = address.substr(1, close - 1);
		const std::string_view rest = address.substr(close + 1);
		if (host.find(':') == std::string_view::npos || (!rest.empty() && !rest.starts_with(':'))) {
			return std::nullopt;
		}
		if (!rest.empty()) {
			port = rest.substr(1);
		}
	}
	else if (std::ranges::count(address, ':') == 1) {
		const std::size_t colon = address.find(':');
		host = address.substr(0, colon);
		port = address.substr(colon + 1);
	}
	const std::optional<std::uint16_t> number = port ? ParsePort(*port) : std::optional{defaultPort};
	if (host.empty() || host.find_first_of(" /[]") != std::string_view::npos || !number) {
		return std::nullopt;
	}
	return HostPort{.host = std::string(host), .port = *number};
}

struct Lookup::State {
	std::atomic<bool> done{false};
	std::optional<IpBytes> found; // written before `done`
};

Lookup::Lookup(std::string name) : state(std::make_shared<State>()) {
	// Detached: a lookup can't be cancelled, and nobody may wait for a slow one.
	std::thread([state = state, name = std::move(name)] {
		state->found = Resolve(name);
		state->done.store(true, std::memory_order_release);
	}).detach();
}

bool Lookup::Done() const { return state->done.load(std::memory_order_acquire); }

std::optional<IpBytes> Lookup::Found() const { return state->found; }

} // namespace engine::networking::gns
