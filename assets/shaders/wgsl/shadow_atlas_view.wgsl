// The shadow atlas as a picture for the debug UI: near the light is bright, and what no caster covers is blue.
// webgpu/shadow_atlas_view.cpp binds it.
@group(0) @binding(0) var shadow_atlas: texture_depth_2d;

// Depth is about the near plane over the distance (render::kLightNear is 5 cm): this one is half gray at 5 m.
const kHalfGray = 0.01;

struct Varyings {
	@builtin(position) clip: vec4f,
	@location(0) uv: vec2f,
}

@vertex
fn vs_main(@builtin(vertex_index) index: u32) -> Varyings {
	let uv = vec2f(f32((index << 1u) & 2u), f32(index & 2u)); // (0, 0), (2, 0), (0, 2)
	return Varyings(vec4f(uv * vec2f(2.0, -2.0) + vec2f(-1.0, 1.0), 0.0, 1.0), uv);
}

@fragment
fn fs_main(in: Varyings) -> @location(0) vec4f {
	let size = vec2f(textureDimensions(shadow_atlas));
	let depth = textureLoad(shadow_atlas, vec2u(in.uv * size), 0);
	if (depth == 0.0) {
		return vec4f(0.05, 0.1, 0.3, 1.0);
	}
	return vec4f(vec3f(depth / (depth + kHalfGray)), 1.0);
}
