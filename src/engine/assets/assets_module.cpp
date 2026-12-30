#include "assets_module.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "engine/core/core.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/ecs/opaque_containers.hpp"
#include "image_file.hpp"
#include "material.hpp"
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
	AssetType::Material,
};

// Compose the cache key so a mesh and an animation set sharing a path never collide.
std::string MakeKey(const AssetType type, const std::string_view path) {
	return std::to_string(static_cast<int>(type)) + ":" + std::string{path};
}

} // namespace

flecs::entity LoadPathAsset(
	const flecs::world& world,
	const AssetType type,
	const std::string_view path,
	const std::function<void(flecs::entity, const std::string& file)>& fill
) {
	if (path.empty() || !ecs::HasSingleton<AssetRegistry>(world)) {
		return {};
	}
	const std::string file = core::ResolvePath(world.get<core::AssetRoot>(), path);
	const std::string key = MakeKey(type, file);
	const auto& registry = world.get<AssetRegistry>();
	if (const auto it = registry.entities.find(key); it != registry.entities.end() && world.is_alive(it->second)) {
		return world.entity(it->second);
	}
	const flecs::entity asset =
		world.entity().child_of(registry.root).set<AssetKind>({type}).set<AssetPath>({file}).set<AssetUsers>({});
	fill(asset, file);
	world.get_mut<AssetRegistry>().entities[key] = asset.id();
	return asset;
}

flecs::entity FindPathAsset(const flecs::world& world, const AssetType type, const std::string_view path) {
	if (path.empty() || !ecs::HasSingleton<AssetRegistry>(world)) {
		return {};
	}
	const auto& registry = world.get<AssetRegistry>();
	const auto it = registry.entities.find(MakeKey(type, core::ResolvePath(world.get<core::AssetRoot>(), path)));
	return it != registry.entities.end() && world.is_alive(it->second) ? world.entity(it->second) : flecs::entity{};
}

flecs::entity NewRuntimeAsset(const flecs::world& world, const AssetType type) {
	const flecs::entity asset = world.entity().set<AssetKind>({type});
	if (ecs::HasSingleton<AssetRegistry>(world)) {
		asset.child_of(world.get<AssetRegistry>().root);
	}
	return asset;
}

AssetsModule::AssetsModule(flecs::world& world) {
	world.import<core::CoreModule>(); // the AssetRoot paths resolve against
	world.component<AssetRegistry>();
	world.component<AssetRole>();
	world.component<AssetType>()
		.constant("Texture", AssetType::Texture)
		.constant("Sound", AssetType::Sound)
		.constant("Mesh", AssetType::Mesh)
		.constant("Music", AssetType::Music)
		.constant("Animation", AssetType::Animation)
		.constant("Shader", AssetType::Shader)
		.constant("Font", AssetType::Font)
		.constant("Material", AssetType::Material);
	world.component<AssetKind>().member<AssetType>("type");
	// What the RenderFrame points at is Sparse, so its address holds until the component goes. A scene switched between
	// extraction and drawing (the Remote API's) tags and adds Assets, which moves everything stored in tables.
	world.component<AssetPath>().member<std::string>("path").add(flecs::Sparse);
	world.component<AssetUsers>().member<int>("count");
	world.component<AssetUnused>();
	world.component<SurfaceInterface>().member(&SurfaceInterface::version, "version").add(flecs::Sparse);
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
		.member(&ImageData::sampler, "sampler")
		.add(flecs::Sparse);
	world.component<MeshData>().member(&MeshData::version, "version").add(flecs::Sparse);
	world.component<MeshBounds>().member<glm::vec3>("min").member<glm::vec3>("max");
	world.component<MeshPart>()
		.member(&MeshPart::first_index, "first_index")
		.member(&MeshPart::index_count, "index_count")
		.member(flecs::Entity, "material", 0, offsetof(MeshPart, material))
		.member(&MeshPart::bounds, "bounds");
	ecs::RegisterVector<MeshPart>(world);
	world.component<MeshParts>().member<std::vector<MeshPart>>("parts").add(flecs::Sparse);
	// The streams and the skin stay out of reflection, like the pixels; the parts and bounds say what the mesh is.
	world.component<MeshAsset>().add(flecs::Sparse);
	world.component<AnimationClip>().member(&AnimationClip::name, "name").member(&AnimationClip::duration, "duration");
	ecs::RegisterVector<AnimationClip>(world);
	world.component<AnimationClips>().member<std::vector<AnimationClip>>("clips").add(flecs::Sparse);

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

	// A mesh Asset holds the material Assets its parts draw with; one pair per material, so not exclusive.
	RegisterAssetRole<PartMaterial>(world, RoleTargets::Many);

	RegisterMaterialComponents(world);

	RegisterRuntimeAssetScripts(world);

	ecs::Log(world).info("[AssetsModule] Registered asset registry");
}

flecs::entity LoadTexture(const flecs::world& world, const std::string_view path) {
	return LoadPathAsset(world, AssetType::Texture, path, [&](const flecs::entity texture, const std::string& file) {
		std::optional<DecodedImage> decoded = DecodeImageFile(file);
		if (!decoded) {
			ecs::Log(world).warn("[AssetsModule] Failed to load texture '{}'", file);
		}
		texture.set<ImageData>(FileImageData(std::move(decoded)));
	});
}

namespace {

// ReadSurfaceInterface for the shader file at `path`: a new Asset's AssetPath may still be queued on a stage.
void ReadSurfaceInterfaceAt(const flecs::entity shader, const std::string_view path) {
	const flecs::world world = shader.world();
	const std::filesystem::path file{path};
	const std::filesystem::path manifest_path = file.parent_path() / gfx::kManifestFile;
	const auto manifest = gfx::LoadShaderManifest(manifest_path);
	const auto entry =
		manifest ? std::ranges::find(manifest->shaders, file.filename().generic_string(), &gfx::ManifestEntry::path)
				 : std::vector<gfx::ManifestEntry>::const_iterator{};
	if (!manifest || entry == manifest->shaders.end()) {
		ecs::Log(world).error(
			"[AssetsModule] Surface shader '{}': {}; its draws are magenta",
			file.generic_string(),
			manifest ? manifest_path.generic_string() + " doesn't list it" : manifest.error()
		);
		shader.remove<SurfaceInterface>();
		return;
	}
	const auto* current = shader.try_get<SurfaceInterface>();
	if (current != nullptr && current->entry == *entry) {
		return;
	}
	SurfaceInterface surface{.entry = *entry, .version = current != nullptr ? current->version + 1 : 0};
	for (const std::string& texture : entry->textures) {
		const flecs::entity role = SurfaceTextureRole(world, texture);
		if (!role.is_valid()) {
			ecs::Log(world).error(
				"[AssetsModule] Surface shader '{}': texture role '{}' can't be made on a stage; load the shader in a "
				"level or OnInit",
				file.generic_string(),
				texture
			);
			return;
		}
		surface.roles.push_back(role.id());
	}
	shader.set<SurfaceInterface>(std::move(surface));
}

} // namespace

flecs::entity LoadSurfaceShader(const flecs::world& world, const std::string_view path) {
	return LoadPathAsset(world, AssetType::Shader, path, [](const flecs::entity shader, const std::string& file) {
		ReadSurfaceInterfaceAt(shader, file);
	});
}

void ReadSurfaceInterface(const flecs::entity shader) { ReadSurfaceInterfaceAt(shader, shader.get<AssetPath>().path); }

flecs::entity SurfaceTextureRole(const flecs::world& world, const std::string_view name) {
	const std::string path = "SurfaceRole::" + std::string{name};
	// At the root, outside every module and scene, so no Unload destroys a role.
	const flecs::entity previous = world.set_scope(0);
	flecs::entity role = world.lookup(path.c_str());
	if (!role && (world.is_stage() || ecs_stage_is_readonly(world.c_ptr()))) {
		world.set_scope(previous);
		return {};
	}
	if (!role) {
		role = world.entity(path.c_str());
		world.set_scope(role.parent()); // its observers sit beside it: SurfaceRole::Count<name>Users
		RegisterAssetRole(world, role);
	}
	world.set_scope(previous);
	return role;
}

flecs::entity LoadSound(const flecs::world& world, const std::string_view path) {
	return LoadPathAsset(world, AssetType::Sound, path, [](flecs::entity, const std::string&) {});
}

flecs::entity LoadMusic(const flecs::world& world, const std::string_view path) {
	return LoadPathAsset(world, AssetType::Music, path, [](flecs::entity, const std::string&) {});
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
			"[AssetsModule] Runtime mesh with {} vertices and {} indices won't draw: it needs 1 to {} vertices and "
			"some "
			"indices",
			data.positions.size(),
			data.indices.size(),
			kMaxMeshVertices
		);
	}
	const MeshBounds bounds = MeshBounds::Around(data.positions);
	const MeshPart part{.index_count = static_cast<uint32_t>(data.indices.size()), .bounds = bounds};
	data.version = 0;
	return NewRuntimeAsset(world, AssetType::Mesh)
		.set<MeshBounds>(bounds)
		.set<MeshParts>({{part}})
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

void RegisterAssetRole(const flecs::world& world, const flecs::entity role, const RoleTargets targets) {
	world.component<AssetRole>();
	if (targets == RoleTargets::One) {
		role.add(flecs::Exclusive);
	}
	role.add(flecs::OnInstantiate, flecs::Inherit);
	role.add<AssetRole>();
	const std::string name{role.name()};
	// Self only: an instance inheriting a prefab's pair adds no user; the prefab's own pair is the one counted.
	// Observers skip prefabs and disabled entities unless told otherwise, which would leave a prefab's pair uncounted, and
	// an Asset shared with a disabled entity miscounted.
	constexpr ecs_flags32_t kEveryUser = EcsQueryMatchPrefab | EcsQueryMatchDisabled;
	world.observer(("Count" + name + "Users").c_str())
		.with(role, flecs::Wildcard)
		.self()
		.query_flags(kEveryUser)
		.event(flecs::OnAdd)
		.each([](flecs::iter& it, size_t) { CountAssetUser(it.stage(), it.pair(0).second()); });
	world.observer(("Release" + name + "Users").c_str())
		.with(role, flecs::Wildcard)
		.self()
		.query_flags(kEveryUser)
		.event(flecs::OnRemove)
		.each([](flecs::iter& it, size_t) { ReleaseAssetUser(it.stage(), it.pair(0).second()); });
}

void CountAssetUser(const flecs::world& world, const flecs::entity_t asset) {
	if (auto* users = world.entity(asset).try_get_mut<AssetUsers>()) {
		++users->count;
	}
}

void ReleaseAssetUser(const flecs::world& world, const flecs::entity_t asset) {
	// World teardown deletes everything anyway; an Asset may already be gone. Flecs gives a pair whose target is gone as
	// 0, which is_alive asserts on in Debug.
	if (asset == 0 || ecs_is_fini(ecs_get_world(world.c_ptr())) || !world.is_alive(asset)) {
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
