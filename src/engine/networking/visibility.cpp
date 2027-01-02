#include "visibility.hpp"

#include <algorithm>
#include <functional>

#include "networking_components.hpp"

namespace engine::networking {

Sights::Sights(const flecs::world& world, const ServerReplication& server) : world_(world), server_(server) {
	nodes_.reserve(server.replicas.size());
	for (const auto& [id, replica] : server.replicas) {
		Node node{.id = id, .gone = replica.gone, .spawned = replica.path.empty(), .secret = replica.secret};
		NetworkId above = NetworkId::None;
		if (!replica.gone && world.is_alive(replica.entity)) {
			node.entity = replica.entity;
			for (flecs::entity parent = world.entity(replica.entity).parent(); parent; parent = parent.parent()) {
				if (const NetworkId found = ServerIdOf(world, server, parent.id()); found != NetworkId::None) {
					above = found;
					break;
				}
			}
			node.root = above == NetworkId::None;
		}
		if (above != NetworkId::None) {
			followers_[above].push_back(id);
		}
		if (replica.anchor != NetworkId::None && replica.anchor != above) {
			followers_[replica.anchor].push_back(id);
		}
		nodes_.push_back(node);
	}
}

Sight Sights::Of(
	const flecs::entity client,
	const ReplicationFilter& filter,
	const std::set<NetworkId>& was,
	const bool owners
) const {
	Sight sight;
	const flecs::entity controlled = client.target<Controls>();
	const bool controls = controlled && world_.is_alive(controlled);

	// Always sent: the controlled entity, what is above it, and the anchors of those with what is above them.
	std::set<NetworkId> forced;
	const std::function<void(flecs::entity)> force = [&](flecs::entity entity) {
		for (; entity; entity = entity.parent()) {
			const NetworkId id = ServerIdOf(world_, server_, entity.id());
			if (id == NetworkId::None || !forced.insert(id).second) {
				continue;
			}
			const NetworkId anchor = server_.replicas.at(id).anchor;
			if (anchor != NetworkId::None) {
				const flecs::entity_t brought = server_.replicas.at(anchor).entity;
				if (world_.is_alive(brought)) {
					force(world_.entity(brought));
				}
				forced.insert(anchor);
			}
		}
	};
	if (controls) {
		force(controlled);
	}

	std::vector<NetworkId> spreading;
	const auto hide = [&](const NetworkId id) {
		if (!forced.contains(id) && sight.hidden.insert(id).second) {
			spreading.push_back(id);
		}
	};
	for (const Node& node : nodes_) {
		if (node.gone) {
			if (node.secret && !node.spawned) {
				hide(node.id);
			}
		}
		else if (node.entity == 0) {
			if (was.contains(node.id)) {
				hide(node.id);
			}
		}
		else if (
			node.root && filter && !forced.contains(node.id) && !filter(world_, client, world_.entity(node.entity))
		) {
			hide(node.id);
		}
	}
	while (!spreading.empty()) {
		const NetworkId id = spreading.back();
		spreading.pop_back();
		if (const auto found = followers_.find(id); found != followers_.end()) {
			for (const NetworkId follower : found->second) {
				hide(follower);
			}
		}
	}

	// What is anchored has the higher id, so one destroyed and brought by another is settled first.
	for (auto node = nodes_.rbegin(); node != nodes_.rend() && !sight.hidden.empty(); ++node) {
		if (!node->gone || !node->spawned || forced.contains(node->id)) {
			continue;
		}
		const auto found = followers_.find(node->id);
		if (found != followers_.end()
			&& std::ranges::all_of(found->second, [&sight](const NetworkId id) { return sight.hidden.contains(id); })) {
			sight.hidden.insert(node->id);
		}
	}

	if (owners && controls) {
		for (const Node& node : nodes_) {
			for (flecs::entity step = node.entity == 0 ? flecs::entity{} : world_.entity(node.entity); step;
				 step = step.parent()) {
				if (step == controlled) {
					sight.owned.insert(node.id);
					break;
				}
			}
		}
	}
	return sight;
}

} // namespace engine::networking
