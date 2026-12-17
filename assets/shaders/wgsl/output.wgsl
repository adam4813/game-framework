// The output step: copies the Frame's RGBA16F color target onto the window's surface, one texel per pixel, clamped to
// what the surface holds. The tone curve and exposure join it with HDR (phase 3). Drawn as one triangle covering the
// viewport, which the Renderer sets to the Canvas's letterboxed rect, the color target's size.

@group(0) @binding(0) var color_target: texture_2d<f32>;

struct Varyings {
	@builtin(position) clip: vec4f,
	@location(0) uv: vec2f, // 0..1 across the viewport, top down
}

@vertex
fn vs_main(@builtin(vertex_index) index: u32) -> Varyings {
	let corner = vec2f(f32((index << 1u) & 2u), f32(index & 2u)); // (0, 0), (2, 0), (0, 2)
	var out: Varyings;
	out.clip = vec4f(corner * vec2f(2.0, -2.0) + vec2f(-1.0, 1.0), 0.0, 1.0);
	out.uv = corner;
	return out;
}

@fragment
fn fs_main(in: Varyings) -> @location(0) vec4f {
	// At a pixel's center uv * size is the texel's center, so the floor is that texel.
	let size = textureDimensions(color_target);
	let texel = min(vec2u(in.uv * vec2f(size)), size - vec2u(1u));
	return saturate(textureLoad(color_target, texel, 0));
}
