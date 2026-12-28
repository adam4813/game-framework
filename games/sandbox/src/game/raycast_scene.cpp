#include "raycast_scene.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>

#include "engine/engine.hpp"
#include "title_scene.hpp"

using namespace engine;

namespace game {

namespace {

// The ray starts here, at chest height in front of the camera, and swings in the horizontal plane.
constexpr glm::vec3 kRayOrigin{0.0F, 1.0F, -8.0F};
constexpr float kSweepAmplitudeDeg = 35.0F;
constexpr float kSweepSpeed = 0.6F; // radians per second of the sweep's sine
constexpr float kMarkerRadius = 0.15F;
constexpr float kNormalLength = 0.8F;

constexpr core::Rgba kRayHitColor{.r = 80, .g = 230, .b = 100, .a = 255};
constexpr core::Rgba kRayMissColor{.r = 240, .g = 220, .b = 60, .a = 255};
constexpr core::Rgba kNormalColor{.r = 80, .g = 220, .b = 240, .a = 255};
constexpr core::Rgba kSweptSphereColor{.r = 240, .g = 140, .b = 60, .a = 110};

glm::vec3 AimDirection(const float angleDeg) {
	const float radians = glm::radians(angleDeg);
	return {std::sin(radians), 0.0F, std::cos(radians)};
}

} // namespace

void RaycastScene::RegisterComponents(const flecs::world& world) {
	world.component<RaycastDemo>()
		.member<bool>("sweep")
		.member<float>("angle_deg")
		.member<bool>("skip_characters")
		.member<float>("max_distance")
		.member<bool>("sphere_cast")
		.member<float>("sphere_radius")
		.member<bool>("hit")
		.member<uint64_t>("hit_entity")
		.member<std::string>("hit_name")
		.member<glm::vec3>("hit_point")
		.member<glm::vec3>("normal")
		.member<float>("distance");
	world.set<RaycastDemo>({});
}

void RaycastScene::InitializePipeline(const flecs::world& world) {
	pipeline_ = ecs::FramePipeline(world).without<scene::MenuScene>().build();
	fixedStepPipeline_ = ecs::FixedStepPipeline(world).without<scene::MenuScene>().build();
}

void RaycastScene::Load(flecs::world& world) {
	sceneRoot_ = world.entity("RaycastSceneRoot");
	level::LoadLevel(world, assets::ResolveAsset(world, "levels/raycast_demo.level.json"), sceneRoot_);
	world.set<RaycastDemo>({});
	sweepTime_ = 0.0F;
	marker_ = world.entity("RaycastHitMarker")
				  .child_of(sceneRoot_)
				  .set<spatial::Transform>({.scale = glm::vec3{0.0F}})
				  .set<render::SpherePrimitive>({.radius = kMarkerRadius})
				  .set<render::Material>(
					  {.color = {.r = 255, .g = 60, .b = 60, .a = 255}, .cast_shadow = false, .unlit = true}
				  );
	// A unit sphere, see-through so what it touches shows, scaled to the cast's radius where it stopped, and to nothing
	// when there's none to show.
	sweptSphere_ = world.entity("SphereCastShape")
					   .child_of(sceneRoot_)
					   .set<spatial::Transform>({.scale = glm::vec3{0.0F}})
					   .set<render::SpherePrimitive>({.radius = 1.0F})
					   .set<render::Material>({.color = kSweptSphereColor, .cast_shadow = false, .unlit = true})
					   .add<render::Translucent>();
}

void RaycastScene::HandleInput(const flecs::world& world, const input::InputState& input) {
	if (input.keys[input::KeyCode::Escape].pressed) {
		scene::ActivateScene<TitleSceneTag>(world);
		return;
	}
	auto& demo = world.get_mut<RaycastDemo>();
	if (input.keys[input::KeyCode::Space].pressed) demo.sweep = !demo.sweep;
	if (input.keys[input::KeyCode::L].pressed) demo.skip_characters = !demo.skip_characters;
	if (input.keys[input::KeyCode::C].pressed) demo.sphere_cast = !demo.sphere_cast;
}

void RaycastScene::Tick(const flecs::world& world, const float deltaTime) {
	auto& demo = world.get_mut<RaycastDemo>();
	if (demo.sweep) {
		sweepTime_ += deltaTime;
		demo.angle_deg = kSweepAmplitudeDeg * std::sin(sweepTime_ * kSweepSpeed);
	}

	const physics::Ray ray{
		.origin = kRayOrigin,
		.direction = AimDirection(demo.angle_deg),
		.max_distance = demo.max_distance
	};
	physics::RaycastFilter filter;
	if (demo.skip_characters) {
		filter.layer_mask &= ~physics::LayerBit(physics::CollisionLayer::Player);
	}
	const auto result = demo.sphere_cast ? physics::SphereCast(world, ray, demo.sphere_radius, filter)
										 : physics::Raycast(world, ray, filter);

	demo.hit = result.has_value();
	demo.hit_entity = result ? result->entity : 0;
	demo.hit_name = result ? std::string{world.entity(result->entity).name().c_str()} : std::string{};
	demo.hit_point = result ? result->hit_point : glm::vec3{0.0F};
	demo.normal = result ? result->normal : glm::vec3{0.0F};
	demo.distance = result ? result->distance : 0.0F;

	// Hide the marker on a miss by scaling it to nothing.
	if (marker_ && marker_.is_alive()) {
		world.entity(marker_).set<spatial::Transform>(
			{.position = demo.hit_point, .scale = glm::vec3{result ? 1.0F : 0.0F}}
		);
	}

	// The line runs along the ray, or the sphere's center path, to where it stopped. A sphere's contact is off that
	// line, so its normal starts at the contact point (the marker), not at the line's end.
	const float reach = result ? result->distance : demo.max_distance;
	const glm::vec3 end = ray.origin + ray.direction * reach;
	if (sweptSphere_ && sweptSphere_.is_alive()) {
		const float scale = demo.sphere_cast ? demo.sphere_radius : 0.0F;
		world.entity(sweptSphere_).set<spatial::Transform>({.position = end, .scale = glm::vec3{scale}});
	}

	if (!world.has<render::LineQueue>()) return;
	auto& lines = world.get_mut<render::LineQueue>().lines;
	lines.push_back({.from = ray.origin, .to = end, .color = result ? kRayHitColor : kRayMissColor});
	if (result) {
		lines.push_back(
			{.from = result->hit_point, .to = result->hit_point + result->normal * kNormalLength, .color = kNormalColor}
		);
	}
}

void RaycastScene::DrawUI(const flecs::world& world, const input::InputState&, ui::UIDrawList& list) {
	const auto& demo = world.get<RaycastDemo>();
	const std::string status = demo.hit ? std::format(
											  "Hit {}   distance {:.2f}   point ({:.2f}, {:.2f}, {:.2f})",
											  demo.hit_name.empty() ? "(unnamed)" : demo.hit_name,
											  demo.distance,
											  demo.hit_point.x,
											  demo.hit_point.y,
											  demo.hit_point.z
										  )
										: std::string{"Miss"};
	list.PushText(status, 16.0F, 14.0F, 20.0F, core::colors::Title);
	list.PushText(
		std::format(
			"{}   angle {:.1f}   sweep {}   characters {}",
			demo.sphere_cast ? std::format("Sphere cast (radius {:.2f})", demo.sphere_radius) : std::string{"Ray"},
			demo.angle_deg,
			demo.sweep ? "on" : "off",
			demo.skip_characters ? "filtered out" : "hit"
		),
		16.0F,
		40.0F,
		20.0F,
		core::colors::Title
	);
	list.PushText(
		"Space: pause the sweep   L: filter out characters (Player layer)   C: ray / sphere cast   Esc: back",
		16.0F,
		66.0F,
		16.0F,
		core::colors::Subtle
	);
}

void RaycastScene::Unload(flecs::world& world) {
	if (sceneRoot_) {
		sceneRoot_.destruct();
		sceneRoot_ = flecs::entity{};
	}
	marker_ = flecs::entity{};
	sweptSphere_ = flecs::entity{};
	if (world.has<render::AmbientLight>()) {
		world.remove<render::AmbientLight>();
	}
}

} // namespace game
