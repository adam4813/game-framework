#if defined(__EMSCRIPTEN__)

#include "local_storage_save_store.hpp"

#include <algorithm>
#include <cstdlib>
#include <utility>

#include <emscripten.h>

// The localStorage bridge. Strings are marshalled through the heap; the char* the read and list helpers return is
// owned by the caller (freed with std::free).
// clang-format off
EM_JS(int, js_write_save, (const char* key, const char* data), {
	// setItem throws when the site's quota is full or the browser blocks storage.
	try {
		localStorage.setItem('game_save_' + UTF8ToString(key), UTF8ToString(data));
		return 1;
	} catch (e) {
		console.error('[Save] Cannot write "' + UTF8ToString(key) + '": ' + e);
		return 0;
	}
});
EM_JS(char*, js_read_save, (const char* key), {
	var v = localStorage.getItem('game_save_' + UTF8ToString(key));
	if (v === null) { return 0; }
	var len = lengthBytesUTF8(v) + 1;
	var buf = _malloc(len);
	stringToUTF8(v, buf, len);
	return buf;
});
EM_JS(int, js_has_save, (const char* key), {
	return localStorage.getItem('game_save_' + UTF8ToString(key)) === null ? 0 : 1;
});
EM_JS(void, js_delete_save, (const char* key), {
	localStorage.removeItem('game_save_' + UTF8ToString(key));
});
EM_JS(char*, js_list_saves, (), {
	var prefix = 'game_save_';
	var names = [];
	for (var i = 0; i < localStorage.length; i++) {
		var k = localStorage.key(i);
		if (k.indexOf(prefix) === 0) { names.push(k.substring(prefix.length)); }
	}
	var s = names.join('\n');
	var len = lengthBytesUTF8(s) + 1;
	var buf = _malloc(len);
	stringToUTF8(s, buf, len);
	return buf;
});
// clang-format on

namespace engine::save {

bool LocalStorageSaveStore::Write(const std::string_view name, const std::string_view data) {
	return js_write_save(std::string(name).c_str(), std::string(data).c_str()) != 0;
}

std::string LocalStorageSaveStore::Read(const std::string_view name) const {
	char* raw = js_read_save(std::string(name).c_str());
	if (raw == nullptr) {
		return {};
	}
	std::string result(raw);
	std::free(raw);
	return result;
}

bool LocalStorageSaveStore::Has(const std::string_view name) const {
	return js_has_save(std::string(name).c_str()) != 0;
}

void LocalStorageSaveStore::Delete(const std::string_view name) { js_delete_save(std::string(name).c_str()); }

std::vector<std::string> LocalStorageSaveStore::List() const {
	std::vector<std::string> names;
	char* raw = js_list_saves();
	if (raw == nullptr) {
		return names;
	}
	const std::string joined(raw);
	std::free(raw);
	for (size_t start = 0; start < joined.size();) {
		size_t end = joined.find('\n', start);
		if (end == std::string::npos) {
			end = joined.size();
		}
		// A key some other script wrote can hold a name the save:: functions refuse; it isn't a slot.
		if (std::string name = joined.substr(start, end - start); IsValidSaveName(name)) {
			names.push_back(std::move(name));
		}
		start = end + 1;
	}
	std::ranges::sort(names);
	return names;
}

} // namespace engine::save

#endif
