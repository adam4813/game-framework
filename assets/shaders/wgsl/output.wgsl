// The output step: exposes the Frame's linear HDR color target, tone-maps it, and writes it sRGB-encoded to the window's
// surface, one texel per pixel. Under MSAA it tone-maps each sample before averaging them, so one very bright sample
// can't take over an edge's pixel. Drawn as one triangle covering the viewport, which the Renderer sets to the Canvas's
// letterboxed rect, the color target's size.
#include "color.wgsl"
#include "tent.wgsl"

struct Output {
	exposure: f32,     // what to multiply the light by
	desaturation: f32, // tone_map's
	false_color: u32,  // 1: show how bright the light is instead of its color
	bloom: f32,        // how much of the light is bloom, 0 for none
}

// Both are the color target: each entry point reads one, and its pipeline's layout binds that one.
@group(0) @binding(0) var color_target: texture_2d<f32>;
@group(0) @binding(0) var color_samples: texture_multisampled_2d<f32>;
@group(0) @binding(1) var<uniform> output: Output;

struct Bloom { // bloom.wgsl's
	exposure: f32,
	radius: f32,
	padding: vec2f,
}
@group(1) @binding(0) var<uniform> bloom: Bloom;
@group(1) @binding(1) var bloom_mip: texture_2d<f32>; // the scene's light, blurred
@group(1) @binding(2) var bloom_sampler: sampler;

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

// The texel under a pixel: at its center uv * size is the texel's center, so the floor is that texel.
fn texel_at(uv: vec2f, size: vec2u) -> vec2u {
	return min(vec2u(uv * vec2f(size)), size - vec2u(1u));
}

// The false-color exposure view: the color of the band the light's brightest channel falls in, in stops from middle gray.
// The render README and the False color tooltip (system_stats_panel.cpp) list the bands: change them together.
fn false_color(light: vec3f) -> vec3f {
	var edges = array<f32, 8>(-6.0, -4.0, -2.0, -0.5, 0.5, 2.0, 4.0, 6.0);
	var colors = array<vec3f, 9>( // sRGB, 0..255
		vec3f(90.0, 30.0, 130.0),
		vec3f(30.0, 70.0, 220.0),
		vec3f(40.0, 170.0, 200.0),
		vec3f(80.0, 80.0, 80.0),
		vec3f(60.0, 180.0, 70.0),
		vec3f(170.0, 170.0, 170.0),
		vec3f(240.0, 220.0, 50.0),
		vec3f(240.0, 130.0, 30.0),
		vec3f(220.0, 30.0, 30.0),
	);
	let peak = max(light.r, max(light.g, light.b));
	let stops = log2(max(peak, 1e-6) / 0.18);
	var band = 0u;
	while (band < 8u && stops >= edges[band]) {
		band++;
	}
	return srgb_to_linear(colors[band] / 255.0);
}

fn bloom_at(uv: vec2f) -> vec3f {
	if (output.bloom == 0.0) {
		return vec3f(0.0);
	}
	return tent(bloom_mip, bloom_sampler, uv, bloom.radius);
}

// `light` as the screen shows it, with `glow`, the bloom there, in place of some of it: the total stays the same. Mixed
// before the exposure, which scales both, so the share that glows doesn't depend on it.
fn shown(light: vec4f, glow: vec3f) -> vec4f {
	var mixed = light.rgb;
	if (output.bloom > 0.0) {
		mixed = mix(mixed, glow, output.bloom);
	}
	let exposed = mixed * output.exposure;
	if (output.false_color != 0u) {
		return vec4f(false_color(exposed), light.a);
	}
	return vec4f(tone_map(exposed, output.desaturation), light.a);
}

fn encoded(color: vec4f) -> vec4f {
	return vec4f(linear_to_srgb(saturate(color.rgb)), color.a);
}

@fragment
fn fs_main(in: Varyings) -> @location(0) vec4f {
	let light = textureLoad(color_target, texel_at(in.uv, textureDimensions(color_target)), 0);
	return encoded(shown(light, bloom_at(in.uv)));
}

@fragment
fn fs_samples(in: Varyings) -> @location(0) vec4f {
	let texel = texel_at(in.uv, textureDimensions(color_samples));
	let samples = textureNumSamples(color_samples);
	let glow = bloom_at(in.uv);
	var total = vec4f(0.0);
	for (var i = 0u; i < samples; i++) {
		total += shown(textureLoad(color_samples, texel, i), glow);
	}
	return encoded(total / f32(samples));
}
