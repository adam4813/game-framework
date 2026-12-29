// The sky step: the environment behind the scene, drawn after the opaque surfaces at the far plane, so only where
// nothing is nearer. The output step exposes and tone-maps it like the rest. webgpu/sky.cpp binds it.
#include "color.wgsl"

struct Sky {
	forward: vec4f, // where the view looks, world space; w: the environment's intensity
	right: vec4f,   // from the middle of the view to its right edge, one unit ahead; 0 for an orthographic view
	up: vec4f,      // and to its top edge
}
@group(0) @binding(0) var<uniform> sky: Sky;
@group(0) @binding(1) var environment: texture_cube<f32>;
@group(0) @binding(2) var environment_sampler: sampler;

struct Varyings {
	@builtin(position) clip: vec4f,
	@location(0) direction: vec3f,
}

@vertex
fn vs_main(@builtin(vertex_index) index: u32) -> Varyings {
	let corner = vec2f(f32((index << 1u) & 2u), f32(index & 2u)) * 2.0 - 1.0; // (-1, -1), (3, -1), (-1, 3)
	let direction = sky.forward.xyz + sky.right.xyz * corner.x + sky.up.xyz * corner.y;
	return Varyings(vec4f(corner, 0.0, 1.0), direction); // depth 0 is the far plane
}

@fragment
fn fs_main(in: Varyings) -> @location(0) vec4f {
	let light = textureSampleLevel(environment, environment_sampler, in.direction, 0.0).rgb * sky.forward.w;
	return vec4f(min(light, vec3f(kBrightest)), 1.0);
}
