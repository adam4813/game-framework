// The shadow lookups. They take a world position and nothing of the fragment (no pixel, no derivatives), so a compute
// pass can ask too.

struct ShadowLookup {
	covered: bool, // whether a shadow map holds the position; without one it counts as lit
	lit: f32,      // how much of the light reaches it: 0 in shadow, 1 in the open
}

// The directional light's shadow at a world-space point, from the first of its maps that holds the point.
fn sun_shadow(position: vec3f) -> ShadowLookup {
	for (var layer = 0u; layer < frame.shadow.x; layer++) {
		let clip = (shadow_matrices[layer] * vec4f(position, 1.0)).xyz;
		// A point past the near plane (depth above 1) is nearer the light than every caster: held, and lit.
		if (any(abs(clip.xy) > vec2f(1.0)) || clip.z < 0.0) {
			continue;
		}
		let uv = clip.xy * vec2f(0.5, -0.5) + 0.5;
		return ShadowLookup(true, textureSampleCompareLevel(shadow_cascades, shadow_sampler, uv, layer, clip.z));
	}
	return ShadowLookup(false, 1.0);
}
