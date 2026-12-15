#include "assets_module.hpp"

#include <functional>
#include <string>
#include <utility>

#include "engine/ecs/ecs.hpp"
#include "engine/ecs/opaque_containers.hpp"
#include "gltf_clips.hpp"
#include "gltf_geometry.hpp"
#include "image_file.hpp"
#include "runtime_asset_scripts.hpp"

namespace engine::assets {

namespace {

constexpr AssetType kAssetTypes[] = {
	AssetType::Texture,
	AssetType::Sound,
	AssetType::Mesh,
	AssetType::Music,
	AssetType::Animation,
	AssetType::Shader,
	AssetType::Font,
};

// Compose the cache key so a mesh and an animation set sharing a path never collide.
std::string MakeKey(const AssetType type, const std::string_view path) {
	return std::to_string(static_cast<int>(type)) + ":" + std::string{path};
}

// The box around `positions`; empty when there are none.
MeshBounds BoundsOf(const std::vector<glm::vec3>& positions) {
	if (positions.empty()) {
		return {};
	}
	MeshBounds bounds{.min = positions.front(), .max = positions.front()};
	for (const glm::vec3& p : positions) {
		bounds.min = glm::min(bounds.min, p);
		bounds.max = glm::max(bounds.max, p);
	}
	return bounds;
}

} // namespace

flecs::entity LoadPathAsset(
	const flecs::world& world,
	const AssetType type,
	const std::string_view path,
	const std::function<void(flecs::entity)>& fill
) {
	if (path.empty() || !ecs::HasSingleton<AssetRegistry>(world)) {
		return {};
	}
	const std::string key = MakeKey(type, path);
	const auto& registry = world.get<AssetRegistry>();
	if (const auto it = registry.entities.find(key); it != registry.entities.end() && world.is_alive(it->second)) {
		return world.entity(it->second);
	}
	const flecs::entity asset = world.entity()
									.child_of(registry.root)
									.set<AssetKind>({type})
									.set<AssetPath>({std::string{path}})
									.set<AssetUsers>({});
	fill(asset);
	world.get_mut<AssetRegistry>().entities[key] = asset.id();
	return asset;
}

flecs::entity NewRuntimeAsset(const flecs::world& world, const AssetType type) {
	const flecs::entity asset = world.entity().set<AssetKind>({type});
	if (ecs::HasSingleton<AssetRegistry>(world)) {
		asset.child_of(world.get<AssetRegistry>().root);
	}
	return asset;
}

AssetModule::AssetModule(const flecs::world& world) {
	world.component<AssetRegistry>();
	world.component<AssetRole>();
	world.component<AssetType>()
		.constant("Texture", AssetType::Texture)
		.constant("Sound", AssetType::Sound)
		.constant("Mesh", AssetType::Mesh)
		.constant("Music", AssetType::Music)
		.constant("Animation", AssetType::Animation)
		.constant("Shader", AssetType::Shader)
		.constant("Font", AssetType::Font);
	world.component<AssetKind>().member<AssetType>("type");
	world.component<AssetPath>().member<std::string>("path");
	world.component<AssetUsers>().member<int>("count");
	world.component<AssetUnused>();
	world.component<OwnedBy>().add(flecs::OnDeleteTarget, flecs::Delete);
	world.component<TextureFilter>()
		.constant("Nearest", TextureFilter::Nearest)
		.constant("Linear", TextureFilter::Linear)
		.constant("Mipmapped", TextureFilter::Mipmapped);
	world.component<TextureWrap>().constant("Repeat", TextureWrap::Repeat).constant("Clamp", TextureWrap::Clamp);
	world.component<TextureSampler>().member<TextureFilter>("filter").member<TextureWrap>("wrap");
	// The pixels and vertices stay out of reflection: the Explorer and REST API would otherwise list every byte.
	world.component<ImageData>()
		.member(&ImageData::width, "width")
		.member(&ImageData::height, "height")
		.member(&ImageData::version, "version")
		.member(&ImageData::sampler, "sampler");
	world.component<MeshData>().member(&MeshData::version, "version");
	world.component<MeshBounds>().member<glm::vec3>("min").member<glm::vec3>("max");
	ecs::RegisterVector<MeshBounds>(world);
	world.component<MeshParts>().member<std::vector<MeshBounds>>("parts");
	world.component<AnimationClip>().member<std::string>("name").member<float>("duration");
	ecs::RegisterVector<AnimationClip>(world);
	world.component<AnimationClips>().member<std::vector<AnimationClip>>("clips");

	// The root sits outside the module's scope, and outside every scene, so no scene's Unload destroys an Asset.
	const flecs::entity previous = world.set_scope(0);
	const flecs::entity root = world.entity("assets");
	world.set_scope(previous);
	world.set<AssetRegistry>({.root = root.id()});

	// A destroyed path Asset leaves the path map, so the next Load of its path makes a new one. The Asset doesn't say
	// its kind, so each kind's key for the path is checked against it.
	world.observer<const AssetPath>("ForgetAssetPath")
		.event(flecs::OnRemove)
		.each([](const flecs::entity asset, const AssetPath& path) {
			if (!ecs::HasSingleton<AssetRegistry>(asset.world())) {
				return;
			}
			auto& entities = asset.world().get_mut<AssetRegistry>().entities;
			for (const AssetType type : kAssetTypes) {
				if (const auto it = entities.find(MakeKey(type, path.path));
					it != entities.end() && it->second == asset.id()) {
					entities.erase(it);
				}
			}
		});

	// The destroy half of ReleaseAssetUser. A system, not an observer of the tag: what an observer queues is applied
	// before the rest of the batch that triggered it, so a user added later in that batch would lose the Asset.
	// Immediate, so every change queued before it is merged and the count is final. PreFrame, not PostFrame: the
	// RenderFrame points at each Asset's data until its next extraction and is drawn after world.progress(), so an
	// Asset goes at the start of the next Frame, before that extraction, never between extraction and drawing.
	world.system<const AssetUsers>("DestroyUnusedAssets")
		.kind(flecs::PreFrame)
		.with<AssetUnused>()
		.immediate()
		.each([](const flecs::iter& it, const size_t i, const AssetUsers& users) {
			const flecs::entity asset = it.entity(i);
			if (users.count > 0) {
				asset.remove<AssetUnused>();
			}
			else {
				asset.destruct();
			}
		});

	RegisterRuntimeAssetScripts(world);

	ecs::Log(world).info("[AssetModule] Registered asset registry");
}

flecs::entity LoadTexture(const flecs::world& world, const std::string_view path) {
	return LoadPathAsset(world, AssetType::Texture, path, [&](const flecs::entity texture) {
		ImageData image;
		if (auto decoded = DecodeImageFile(path)) {
			image = {
				.width = decoded->width,
				.height = decoded->height,
				.version = 0,
				.rgba = std::move(decoded->rgba),
				.sampler = {.filter = TextureFilter::Mipmapped, .wrap = TextureWrap::Repeat},
			};
		}
		else {
			ecs::Log(world).warn("[AssetModule] Failed to load texture '{}'", path);
		}
		texture.set<ImageData>(std::move(image));
	});
}

flecs::entity LoadMesh(const flecs::world& world, const std::string_view path) {
	return LoadPathAsset(world, AssetType::Mesh, path, [&](const flecs::entity mesh) {
		const GltfGeometry geometry = LoadGltfGeometry(std::string{path});
		const MeshBounds bounds = BoundsOf(geometry.positions);
		if (bounds.Empty()) {
			ecs::Log(world).warn("[AssetModule] No triangles read from model '{}'", path);
		}
		MeshParts parts;
		for (const GltfPart& part : geometry.parts) {
			const auto first = geometry.positions.begin() + part.first;
			parts.parts.push_back(BoundsOf({first, first + part.count}));
		}
		mesh.set<MeshBounds>(bounds).set<MeshParts>(std::move(parts));
	});
}

flecs::entity LoadAnimationSet(const flecs::world& world, const std::string_view path) {
	return LoadPathAsset(world, AssetType::Animation, path, [&](const flecs::entity set) {
		AnimationClips clips{.clips = LoadGltfClips(std::string{path})};
		if (clips.clips.empty()) {
			ecs::Log(world).warn("[AssetModule] No animation clips read from '{}'", path);
		}
		set.set<AnimationClips>(std::move(clips));
	});
}

flecs::entity LoadSurfaceShader(const flecs::world& world, const std::string_view path) {
	return LoadPathAsset(world, AssetType::Shader, path, [](flecs::entity) {});
}

flecs::entity LoadSound(const flecs::world& world, const std::string_view path) {
	return LoadPathAsset(world, AssetType::Sound, path, [](flecs::entity) {});
}

flecs::entity LoadMusic(const flecs::world& world, const std::string_view path) {
	return LoadPathAsset(world, AssetType::Music, path, [](flecs::entity) {});
}

flecs::entity CreateImage(
	const flecs::world& world,
	const int width,
	const int height,
	std::vector<uint8_t> rgba,
	const TextureSampler sampler
) {
	return NewRuntimeAsset(world, AssetType::Texture)
		.set<ImageData>({.width = width, .height = height, .version = 0, .rgba = std::move(rgba), .sampler = sampler});
}

void UpdateImage(const flecs::entity image, std::vector<uint8_t> rgba) {
	auto& data = image.get_mut<ImageData>();
	data.rgba = std::move(rgba);
	++data.version;
}

flecs::entity CreateMesh(const flecs::world& world, MeshData data) {
	if (data.positions.empty() || data.indices.empty() || data.positions.size() > kMaxMeshVertices) {
		ecs::Log(world).warn(
			"[AssetModule] Runtime mesh with {} vertices and {} indices won't draw: it needs 1 to {} vertices and some "
			"indices",
			data.positions.size(),
			data.indices.size(),
			kMaxMeshVertices
		);
	}
	const MeshBounds bounds = BoundsOf(data.positions);
	data.version = 0;
	return NewRuntimeAsset(world, AssetType::Mesh)
		.set<MeshBounds>(bounds)
		.set<MeshParts>({{bounds}})
		.set<MeshData>(std::move(data));
}

void UpdateMeshUVs(const flecs::entity mesh, std::vector<glm::vec2> uvs) {
	auto& data = mesh.get_mut<MeshData>();
	data.uvs = std::move(uvs);
	++data.version;
}

void UpdateMeshColors(const flecs::entity mesh, std::vector<glm::vec4> colors) {
	auto& data = mesh.get_mut<MeshData>();
	data.colors = std::move(colors);
	++data.version;
}

void UpdateMesh(const flecs::entity mesh, std::vector<glm::vec2> uvs, std::vector<glm::vec4> colors) {
	auto& data = mesh.get_mut<MeshData>();
	data.uvs = std::move(uvs);
	data.colors = std::move(colors);
	++data.version;
}

void CountAssetUser(const flecs::world& world, const flecs::entity_t asset) {
	if (auto* users = world.entity(asset).try_get_mut<AssetUsers>()) {
		++users->count;
	}
}

void ReleaseAssetUser(const flecs::world& world, const flecs::entity_t asset) {
	// World teardown deletes everything anyway; an Asset may already be gone.
	if (ecs_is_fini(ecs_get_world(world.c_ptr())) || !world.is_alive(asset)) {
		return;
	}
	const flecs::entity entity = world.entity(asset);
	auto* users = entity.try_get_mut<AssetUsers>();
	if (users == nullptr || --users->count > 0) {
		return;
	}
	if (entity.has<AssetPath>()) {
		entity.add<AssetUnused>(); // DestroyUnusedAssets destroys it unless a user returns first
	}
}

} // namespace engine::assets
