#include "environment_light.hpp"

#include <glm/common.hpp>

#include "engine/core/srgb.hpp"

namespace engine::render {

DiffuseSh GradientDiffuse(const RenderEnvironment& environment) {
	// The gradient is horizon + (sky - horizon) * max(y, 0) + (ground - horizon) * max(-y, 0). These are max(y, 0)
	// projected on 1, y and 3yy - 1, then spread by the cosine lobe (1, 2/3 and 1/4 for bands 0, 1 and 2). max(-y, 0) is
	// its mirror image, with the sign of the y term turned.
	constexpr float kBand0 = 1.0F / 4.0F;
	constexpr float kBand1 = 1.0F / 3.0F;
	constexpr float kBand2 = 5.0F / 128.0F;

	const glm::vec3 horizon = core::ToLinear(environment.horizon);
	const glm::vec3 above = core::ToLinear(environment.sky) - horizon;
	const glm::vec3 below = core::ToLinear(environment.ground) - horizon;
	DiffuseSh sh{};
	sh[0] = horizon + (above + below) * kBand0;
	sh[2] = (above - below) * kBand1;
	sh[7] = (above + below) * kBand2;
	return sh;
}

glm::vec3 DiffuseLight(const DiffuseSh& sh, const glm::vec3 n) {
	const glm::vec3 sum = sh[0]
						  + sh[1] * n.x
						  + sh[2] * n.y
						  + sh[3] * n.z
						  + sh[4] * (n.x * n.y)
						  + sh[5] * (n.y * n.z)
						  + sh[6] * (n.z * n.x)
						  + sh[7] * (3.0F * n.y * n.y - 1.0F)
						  + sh[8] * (n.x * n.x - n.z * n.z);
	return glm::max(sum, glm::vec3{0.0F});
}

} // namespace engine::render
