#pragma once

#include <cstddef>
#include <deque>
#include <iterator>
#include <list>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <flecs.h>

namespace engine::ecs {

/**
 * Reflects a std container as a Flecs vector, so a component can have one as a member and the Explorer, REST API and
 * JSON loaders read and write it element by element.
 *
 * Opt-in: the module that owns a component registers each container it holds, after the element type and before the
 * component: `world.component<Fact>().member(...); ecs::RegisterVector<Fact>(world);`. Call once per type, per world.
 *
 * **Name a container type in one translation unit only**: the `.cpp` that registers it and the components holding it.
 * Flecs sizes a static buffer for each type's name from GCC's `__PRETTY_FUNCTION__`, and GCC spells the same type
 * differently per unit (`std::__cxx11::list<int>` where code names it directly, `std::__cxx11::list<int,
 * std::allocator<int> >` where it arrives through a template parameter). The linker keeps one unit's buffer and the
 * other's copy, which overflows into the next static: a segfault on Linux at registration, nothing on MSVC. So no
 * shared module registers containers for everyone, and two modules don't both reflect a `std::vector<int>` member.
 *
 * Each container is named after its element's Flecs name (`vector<i32>`, `map<string, f32>`), in the registering
 * module's scope like the core module's `string`.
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

// The Flecs name of a registered type (`i32`, `string`, `vec3`). Asserts when T isn't registered, which catches a
// container registered before its element.
template<typename T>
std::string FlecsName(const flecs::world& world) {
	return world.entity(world.id<T>()).name().c_str();
}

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

// Registers a resizable, indexable-by-walk sequence (vector, deque, list) as `<kind><Element>`.
template<typename Container, typename Element>
void RegisterSequence(const flecs::world& world, const char* kind) {
	const std::string name = std::string{kind} + "<" + FlecsName<Element>(world) + ">";
	world.component<Container>(name.c_str()).opaque([](flecs::world& w) {
		return SequenceOpaque<Container, Element>(w).ensure_element([](Container* data, const size_t element) {
			if (data->size() <= element) {
				data->resize(element + 1);
			}
			return &*std::next(data->begin(), static_cast<std::ptrdiff_t>(element));
		});
	});
}

} // namespace detail

/// std::vector<Element> as a Flecs vector of Element.
template<typename Element>
void RegisterVector(const flecs::world& world) {
	detail::RegisterSequence<std::vector<Element>, Element>(world, "vector");
}

/// std::deque<Element> as a Flecs vector of Element. Also the way to reflect a queue.
template<typename Element>
void RegisterDeque(const flecs::world& world) {
	detail::RegisterSequence<std::deque<Element>, Element>(world, "deque");
}

/// std::list<Element> as a Flecs vector of Element. Loading walks to each element, so it is O(n^2): fine for the
/// short lists a component holds, a reason to prefer a vector for long ones.
template<typename Element>
void RegisterList(const flecs::world& world) {
	detail::RegisterSequence<std::list<Element>, Element>(world, "list");
}

/// std::set<Element> as a Flecs vector of Element, in key order. Read-only.
template<typename Element>
void RegisterSet(const flecs::world& world) {
	using Set = std::set<Element>;
	const std::string name = "set<" + detail::FlecsName<Element>(world) + ">";
	world.component<Set>(name.c_str()).opaque([](flecs::world& w) {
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

/// std::map<Key, Value> as a Flecs vector of `MapEntry<Key, Value>`, in key order. Read-only. Registers the entry
/// type too, as `map_entry<Key, Value>`.
template<typename Key, typename Value>
void RegisterMap(const flecs::world& world) {
	using Entry = MapEntry<Key, Value>;
	using Map = std::map<Key, Value>;
	const std::string args = detail::FlecsName<Key>(world) + ", " + detail::FlecsName<Value>(world) + ">";
	world.component<Entry>(("map_entry<" + args).c_str()).template member<Key>("key").template member<Value>("value");
	world.component<Map>(("map<" + args).c_str()).opaque([](flecs::world& w) {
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
