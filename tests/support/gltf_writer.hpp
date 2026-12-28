#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace test_support {

// One glTF animation for WriteQuadGlb: a translation track on the quad's node with keyframes at 0 and `end` seconds.
struct GltfClip {
	std::string name;
	float end{1.0F};
};

namespace detail {

inline void AppendU32(std::string& out, const uint32_t value) { out.append(reinterpret_cast<const char*>(&value), 4); }

template<typename T>
void AppendValues(std::string& out, const std::initializer_list<T> values) {
	for (const T v : values) {
		out.append(reinterpret_cast<const char*>(&v), sizeof(T));
	}
}

// Packs `json` (padded to 4 bytes here) and `bin` into a .glb in a fresh temp file named after `name`, and returns
// its path.
inline std::filesystem::path WriteGlb(const std::string& name, std::string json, const std::string& bin) {
	while (json.size() % 4 != 0) json.push_back(' ');

	std::string glb;
	AppendU32(glb, 0x46546C67); // "glTF"
	AppendU32(glb, 2);
	AppendU32(glb, static_cast<uint32_t>(12 + 8 + json.size() + 8 + bin.size()));
	AppendU32(glb, static_cast<uint32_t>(json.size()));
	AppendU32(glb, 0x4E4F534A); // "JSON"
	glb += json;
	AppendU32(glb, static_cast<uint32_t>(bin.size()));
	AppendU32(glb, 0x004E4942); // "BIN\0"
	glb += bin;

	// ctest runs each test in its own process, several at once: the run number keeps two processes' files apart.
	static const unsigned run = std::random_device{}();
	static std::atomic<int> counter{0};
	const auto dir = std::filesystem::temp_directory_path() / "gltf_writer";
	std::filesystem::create_directories(dir);
	const auto path = dir / (std::to_string(run) + "_" + std::to_string(counter++) + "_" + name);
	std::ofstream file(path, std::ios::binary);
	file.write(glb.data(), static_cast<std::streamsize>(glb.size()));
	return path;
}

} // namespace detail

// Writes a .glb to a fresh temp file, so no binary asset is committed: one mesh of two triangles (a unit quad in the
// XY plane, from (0, 0, 0) to (1, 1, 0)) on a node translated by (10, 0, 0), plus one animation per entry of `clips`.
// Returns the file's path.
inline std::filesystem::path WriteQuadGlb(const std::string& name, const std::vector<GltfClip>& clips = {}) {
	using detail::AppendU32;
	using detail::AppendValues;

	std::string bin;
	AppendValues<float>(bin, {0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0}); // 48 bytes of positions
	AppendValues<uint16_t>(bin, {0, 1, 2, 0, 2, 3});                // 12 bytes of indices
	std::string views = R"({"buffer":0,"byteOffset":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":12})";
	std::string accessors =
		R"({"bufferView":0,"componentType":5126,"count":4,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},)"
		R"({"bufferView":1,"componentType":5123,"count":6,"type":"SCALAR"})";
	std::string animations;
	int view = 2;
	for (const auto& clip : clips) {
		const auto offset = bin.size();
		AppendValues<float>(bin, {0.0F, clip.end});     // keyframe times
		AppendValues<float>(bin, {10, 0, 0, 10, 1, 0}); // two translations
		views += R"(,{"buffer":0,"byteOffset":)" + std::to_string(offset) + R"(,"byteLength":8})";
		views += R"(,{"buffer":0,"byteOffset":)" + std::to_string(offset + 8) + R"(,"byteLength":24})";
		accessors += R"(,{"bufferView":)"
					 + std::to_string(view)
					 + R"(,"componentType":5126,"count":2,"type":"SCALAR",)"
					   R"("min":[0],"max":[)"
					 + std::to_string(clip.end)
					 + "]}";
		accessors +=
			R"(,{"bufferView":)" + std::to_string(view + 1) + R"(,"componentType":5126,"count":2,"type":"VEC3"})";
		animations += std::string{animations.empty() ? "" : ","}
					  + R"({"name":")"
					  + clip.name
					  + R"(","channels":[{"sampler":0,"target":{"node":0,"path":"translation"}}],)"
					  + R"("samplers":[{"input":)"
					  + std::to_string(view)
					  + R"(,"output":)"
					  + std::to_string(view + 1)
					  + "}]}";
		view += 2;
	}

	std::string json = R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],)"
					   R"("nodes":[{"mesh":0,"translation":[10,0,0]}],)"
					   R"("meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1}]}],)"
					   R"("buffers":[{"byteLength":)"
					   + std::to_string(bin.size())
					   + R"(}],"bufferViews":[)"
					   + views
					   + R"(],"accessors":[)"
					   + accessors
					   + "]"
					   + (animations.empty() ? "" : R"(,"animations":[)" + animations + "]")
					   + "}";
	return detail::WriteGlb(name, std::move(json), bin);
}

// Writes a .glb with one mesh of `parts` primitives on one node at the origin: primitive k is a unit quad in the XY
// plane, from (0, 2k, 0) to (1, 2k + 1, 0). Returns the file's path.
inline std::filesystem::path WritePartsGlb(const std::string& name, const int parts) {
	std::string bin;
	std::string views;
	std::string accessors;
	std::string primitives;
	for (int k = 0; k < parts; ++k) {
		const auto y = static_cast<float>(2 * k);
		const auto offset = bin.size();
		detail::AppendValues<float>(bin, {0, y, 0, 1, y, 0, 1, y + 1, 0, 0, y + 1, 0}); // 48 bytes of positions
		detail::AppendValues<uint16_t>(bin, {0, 1, 2, 0, 2, 3});                        // 12 bytes of indices
		const std::string sep = k == 0 ? "" : ",";
		const std::string positions = std::to_string(2 * k);
		const std::string indices = std::to_string(2 * k + 1);
		views += sep + R"({"buffer":0,"byteOffset":)" + std::to_string(offset) + R"(,"byteLength":48},)";
		views += R"({"buffer":0,"byteOffset":)" + std::to_string(offset + 48) + R"(,"byteLength":12})";
		accessors += sep + R"({"bufferView":)" + positions + R"(,"componentType":5126,"count":4,"type":"VEC3",)";
		accessors += R"("min":[0,)" + std::to_string(y) + R"(,0],"max":[1,)" + std::to_string(y + 1) + R"(,0]},)";
		accessors += R"({"bufferView":)" + indices + R"(,"componentType":5123,"count":6,"type":"SCALAR"})";
		primitives += sep + R"({"attributes":{"POSITION":)" + positions + R"(},"indices":)" + indices + "}";
	}
	std::string json = R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)";
	json += R"("meshes":[{"primitives":[)" + primitives + R"(]}],)";
	json += R"("buffers":[{"byteLength":)" + std::to_string(bin.size()) + R"(}],)";
	json += R"("bufferViews":[)" + views + R"(],"accessors":[)" + accessors + "]}";
	return detail::WriteGlb(name, std::move(json), bin);
}

// Builds a .glb a test describes: its binary data added one accessor (or raw buffer view) at a time, the rest of its
// JSON (scenes, nodes, meshes, materials, skins, animations, images, extensions) given as text to Write.
class GlbBuilder {
public:
	// An accessor over `values` of glTF `type` ("SCALAR", "VEC3", "MAT4", ...); returns its index.
	int Floats(const std::vector<float>& values, const std::string& type) { return Add(values, type, 5126); }
	// Unsigned 16-bit integers: indices ("SCALAR") or joints ("VEC4").
	int U16(const std::vector<uint16_t>& values, const std::string& type) { return Add(values, type, 5123); }

	// A buffer view over raw bytes, such as an embedded image file; returns the view's index.
	int View(const std::string& bytes) {
		Align();
		views_.push_back(
			R"({"buffer":0,"byteOffset":)"
			+ std::to_string(bin_.size())
			+ R"(,"byteLength":)"
			+ std::to_string(bytes.size())
			+ "}"
		);
		bin_ += bytes;
		return static_cast<int>(views_.size() - 1);
	}

	// Writes the file to a fresh temp path named after `name`. `fields` is the JSON object's other members, without the
	// surrounding braces: `"nodes":[...],"meshes":[...]`.
	[[nodiscard]] std::filesystem::path Write(const std::string& name, const std::string& fields) const {
		std::string json = R"({"asset":{"version":"2.0"},)" + fields;
		json += R"(,"buffers":[{"byteLength":)" + std::to_string(bin_.size()) + "}]";
		json += R"(,"bufferViews":[)" + Join(views_) + "]";
		json += R"(,"accessors":[)" + Join(accessors_) + "]}";
		return detail::WriteGlb(name, std::move(json), bin_);
	}

private:
	template<typename T>
	int Add(const std::vector<T>& values, const std::string& type, const int component_type) {
		static const std::vector<std::pair<std::string, size_t>> kWidths =
			{{"SCALAR", 1}, {"VEC2", 2}, {"VEC3", 3}, {"VEC4", 4}, {"MAT4", 16}};
		size_t width = 1;
		for (const auto& [name, w] : kWidths) {
			if (name == type) width = w;
		}
		const int view = View(std::string(reinterpret_cast<const char*>(values.data()), values.size() * sizeof(T)));
		accessors_.push_back(
			R"({"bufferView":)"
			+ std::to_string(view)
			+ R"(,"componentType":)"
			+ std::to_string(component_type)
			+ R"(,"count":)"
			+ std::to_string(values.size() / width)
			+ R"(,"type":")"
			+ type
			+ R"("})"
		);
		return static_cast<int>(accessors_.size() - 1);
	}

	void Align() {
		while (bin_.size() % 4 != 0) bin_.push_back('\0');
	}

	static std::string Join(const std::vector<std::string>& items) {
		std::string out;
		for (const auto& item : items) out += (out.empty() ? "" : ",") + item;
		return out;
	}

	std::string bin_;
	std::vector<std::string> views_;
	std::vector<std::string> accessors_;
};

// Writes a .glb skinned on two joints: Root at the origin and Tip, its child, 2 up. The unit quad in the XY plane,
// (0, 0, 0) to (1, 1, 0), is drawn `primitives` times on one node (one part each); its bottom vertices follow Root, its
// top ones Tip, so Root's radius is 1 and Tip's sqrt(2). `node_transform` is JSON members added to the mesh node
// (`,"translation":[...]`). Each entry of `clips` is a LINEAR animation lifting Tip from (0, 2, 0) at 0 s to (0, 4, 0)
// at `end` s. Returns the file's path.
inline std::filesystem::path WriteSkinnedQuadGlb(
	const std::string& name,
	const std::string& node_transform = "",
	const int primitives = 1,
	const std::vector<GltfClip>& clips = {}
) {
	GlbBuilder glb;
	const int positions = glb.Floats({0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0}, "VEC3");
	const int indices = glb.U16({0, 1, 2, 0, 2, 3}, "SCALAR");
	const int joints = glb.U16({0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}, "VEC4");
	const int weights = glb.Floats({1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}, "VEC4");
	const int inverse_binds = glb.Floats(
		{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0,  0, 1,  // Root: identity
		 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -2, 0, 1}, // Tip: move down 2 (column-major)
		"MAT4"
	);
	const std::string primitive = R"({"attributes":{"POSITION":)"
								  + std::to_string(positions)
								  + R"(,"JOINTS_0":)"
								  + std::to_string(joints)
								  + R"(,"WEIGHTS_0":)"
								  + std::to_string(weights)
								  + R"(},"indices":)"
								  + std::to_string(indices)
								  + "}";
	std::string all_primitives;
	for (int p = 0; p < primitives; ++p) all_primitives += (p == 0 ? "" : ",") + primitive;
	std::string animations;
	for (const GltfClip& clip : clips) {
		const int times = glb.Floats({0.0F, clip.end}, "SCALAR");
		const int lifts = glb.Floats({0, 2, 0, 0, 4, 0}, "VEC3");
		animations += std::string{animations.empty() ? "" : ","}
					  + R"({"name":")"
					  + clip.name
					  + R"(","channels":[{"sampler":0,"target":{"node":2,"path":"translation"}}],)"
					  + R"("samplers":[{"input":)"
					  + std::to_string(times)
					  + R"(,"output":)"
					  + std::to_string(lifts)
					  + "}]}";
	}
	return glb.Write(
		name,
		R"("nodes":[{"mesh":0,"skin":0)"
			+ node_transform
			+ R"(},)"
			  R"({"name":"Root","children":[2]},{"name":"Tip","translation":[0,2,0]}],)"
			  R"("skins":[{"joints":[1,2],"inverseBindMatrices":)"
			+ std::to_string(inverse_binds)
			+ "}],"
			+ R"("meshes":[{"primitives":[)"
			+ all_primitives
			+ "]}]"
			+ (animations.empty() ? "" : R"(,"animations":[)" + animations + "]")
	);
}

} // namespace test_support
