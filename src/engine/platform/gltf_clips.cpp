#include "gltf_clips.hpp"

#include <algorithm>
#include <memory>
#include <utility>

#include "engine/platform/cgltf_prefixed.hpp"

namespace engine::platform {

namespace {

// raylib keeps a clip's name in a char[32], so it holds 31 characters at most.
constexpr std::size_t kMaxClipNameLength = 31;

struct CgltfDeleter {
	void operator()(cgltf_data* data) const { cgltf_free(data); }
};

// The time of a sampler's last keyframe: glTF lists keyframe times in increasing order.
float LastKeyframeTime(const cgltf_animation_sampler& sampler) {
	const cgltf_accessor* input = sampler.input;
	if (input == nullptr || input->count == 0) return 0.0F;
	float time = 0.0F;
	if (cgltf_accessor_read_float(input, input->count - 1, &time, 1) == 0) return 0.0F;
	return time;
}

} // namespace

std::vector<GltfClip> LoadGltfClips(const std::string& path) {
	constexpr cgltf_options options{};
	cgltf_data* raw_data = nullptr;
	if (cgltf_parse_file(&options, path.c_str(), &raw_data) != cgltf_result_success) return {};
	const std::unique_ptr<cgltf_data, CgltfDeleter> data(raw_data);
	if (cgltf_load_buffers(&options, data.get(), path.c_str()) != cgltf_result_success) return {};

	std::vector<GltfClip> clips;
	clips.reserve(data->animations_count);
	for (cgltf_size a = 0; a < data->animations_count; ++a) {
		const cgltf_animation& animation = data->animations[a];
		GltfClip clip;
		if (animation.name != nullptr) {
			clip.name = std::string{animation.name}.substr(0, kMaxClipNameLength);
		}
		for (cgltf_size c = 0; c < animation.channels_count; ++c) {
			if (animation.channels[c].sampler != nullptr) {
				clip.duration = std::max(clip.duration, LastKeyframeTime(*animation.channels[c].sampler));
			}
		}
		clips.push_back(std::move(clip));
	}
	return clips;
}

} // namespace engine::platform
