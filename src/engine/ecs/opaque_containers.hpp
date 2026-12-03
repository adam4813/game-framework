#pragma once

#include <cstddef>
#include <deque>
#include <iterator>
#include <list>
#include <map>
#include <set>
#include <vector>

#include <flecs.h>

namespace engine::ecs {

/**
 * Reflects a std container as a Flecs vector, so a component can have one as a member and the Explorer, REST API and
 * JSON loaders read and write it element by element. The element type must be reflected first (register
 * `world.component<Element>()`, with its members, before the container). Call once per element type, per world.
 *
 * Writable (serialize and deserialize): `RegisterVector`, `RegisterDeque`, `RegisterList`.
 * Read-only (serialize only; loading JSON into one does nothing): `RegisterSet`, `RegisterMap`. A set or map slot
 * can't be written in place, since an element's key fixes where it sits in the tree.
 *
 * Not registered, on purpose:
 * - `std::queue` / `std::stack` / `std::priority_queue`: adaptors with no iteration or indexing (the container is a
 *   protected member), so there is nothing to walk. Use a `std::deque` member where the queue must be reflected.
 * - `std::vector<bool>`: its elements are proxies, not `bool&`, so no element pointer exists.
 * - `std::unordered_map` / `std::unordered_set`: iteration order is unspecified, so an Explorer view would reorder
 *   between runs. Use `std::map` / `std::set`.
 */

namespace detail {

template<typename Container, typename Element>
flecs::opaque<Container, Element> SequenceOpaque(flecs::world& w) {
	return flecs::opaque<Container, Element>()
		.as_type(w.vector<Element>())
		.serialize([](const flecs::serializer* s, const Container* data) {
			for (const Element& element : *data) {
				s->value(element);
			}
			return 0;
		})
		.count([](const Container* data) { return data->size(); })
		.resize([](Container* data, const size_t size) { data->resize(size); });
}

} // namespace detail

/// std::vector<Element> as a Flecs vector of Element.
template<typename Element>
void RegisterVector(flecs::world& world) {
	using Vector = std::vector<Element>;
	world.component<Vector>().opaque([](flecs::world& w) {
		return detail::SequenceOpaque<Vector, Element>(w).ensure_element([](Vector* data, const size_t element) {
			if (data->size() <= element) {
				data->resize(element + 1);
			}
			return &(*data)[element];
		});
	});
}

/// std::deque<Element> as a Flecs vector of Element. Also the way to reflect a queue.
template<typename Element>
void RegisterDeque(flecs::world& world) {
	using Deque = std::deque<Element>;
	world.component<Deque>().opaque([](flecs::world& w) {
		return detail::SequenceOpaque<Deque, Element>(w).ensure_element([](Deque* data, const size_t element) {
			if (data->size() <= element) {
				data->resize(element + 1);
			}
			return &(*data)[element];
		});
	});
}

/// std::list<Element> as a Flecs vector of Element. Loading walks to each element, so it is O(n^2): fine for the
/// short lists a component holds, a reason to prefer a vector for long ones.
template<typename Element>
void RegisterList(flecs::world& world) {
	using List = std::list<Element>;
	world.component<List>().opaque([](flecs::world& w) {
		return detail::SequenceOpaque<List, Element>(w).ensure_element([](List* data, const size_t element) {
			if (data->size() <= element) {
				data->resize(element + 1);
			}
			return &*std::next(data->begin(), static_cast<std::ptrdiff_t>(element));
		});
	});
}

/// std::set<Element> as a Flecs vector of Element, in key order. Read-only.
template<typename Element>
void RegisterSet(flecs::world& world) {
	using Set = std::set<Element>;
	world.component<Set>().opaque([](flecs::world& w) {
		return flecs::opaque<Set, Element>()
			.as_type(w.vector<Element>())
			.serialize([](const flecs::serializer* s, const Set* data) {
				for (const Element& element : *data) {
					s->value(element);
				}
				return 0;
			})
			.count([](const Set* data) { return data->size(); });
	});
}

/// One map entry as the Explorer shows it: `{key, value}`.
template<typename Key, typename Value>
struct MapEntry {
	Key key;
	Value value;
};

/// std::map<Key, Value> as a Flecs vector of `MapEntry<Key, Value>`, in key order. Read-only. Key and Value must be
/// reflected first. Registers the entry type too.
template<typename Key, typename Value>
void RegisterMap(flecs::world& world) {
	using Entry = MapEntry<Key, Value>;
	using Map = std::map<Key, Value>;
	world.component<Entry>().template member<Key>("key").template member<Value>("value");
	world.component<Map>().opaque([](flecs::world& w) {
		return flecs::opaque<Map, Entry>()
			.as_type(w.vector<Entry>())
			.serialize([](const flecs::serializer* s, const Map* data) {
				for (const auto& [key, value] : *data) {
					s->value(Entry{key, value});
				}
				return 0;
			})
			.count([](const Map* data) { return data->size(); });
	});
}

} // namespace engine::ecs
