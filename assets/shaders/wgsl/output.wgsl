// The output step: copies the Frame's RGBA16F color target onto the window's surface, one texel per pixel, clamped to
// what the surface holds. The tone curve and exposure join it with HDR (phase 3). Drawn as one triangle covering the
// target.

@group(0) @binding(0) var color_target: texture_2d<f32>;

@vertex
fn vs_main(@builtin(vertex_index) index: u32) -> @builtin(position) vec4f {
	let corner = vec2f(f32((index << 1u) & 2u), f32(index & 2u)); // (0, 0), (2, 0), (0, 2)
	return vec4f(corner * 2.0 - 1.0, 0.0, 1.0);
}

@fragment
fn fs_main(@builtin(position) pixel: vec4f) -> @location(0) vec4f {
	return saturate(textureLoad(color_target, vec2i(pixel.xy), 0));
}
