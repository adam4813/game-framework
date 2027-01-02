#pragma once

// A plain address, split and looked up. Internal to the GameNetworkingSockets adapter; nothing here names the library,
// so the system's socket headers stay out of the files that do.

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace engine::networking::gns {

struct HostPort {
	std::string host; // without brackets
	std::uint16_t port;
};

// `host:port`, `[IPv6]:port`, `[IPv6]`, or a host alone, which takes `defaultPort`. An IPv6 address without brackets is
// all host. Empty when `address` is none of these.
[[nodiscard]] std::optional<HostPort> SplitAddress(std::string_view address, std::uint16_t defaultPort);

// An IP address as its bytes, in network order: the first 4 for IPv4.
struct IpBytes {
	std::array<std::uint8_t, 16> bytes{};
	bool v6{false};
};

// A name lookup on a thread of its own, which outlives whoever asked.
class Lookup {
public:
	explicit Lookup(std::string name);

	// Whether the answer is in. Never blocks.
	[[nodiscard]] bool Done() const;
	// Once Done(): the address, IPv4 where the name has one, or empty when it couldn't be found.
	[[nodiscard]] std::optional<IpBytes> Found() const;

private:
	struct State;
	std::shared_ptr<State> state;
};

} // namespace engine::networking::gns
