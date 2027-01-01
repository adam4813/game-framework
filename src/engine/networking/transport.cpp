#include "transport.hpp"

#include <atomic>

namespace engine::networking {

ConnectionId NextConnectionId() {
	// Atomic so worlds on different threads never share an id.
	static std::atomic<std::uint32_t> next{1};
	return ConnectionId{next.fetch_add(1)};
}

} // namespace engine::networking
