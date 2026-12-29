// Bloom: the scene's light blurred at several sizes, which output.wgsl mixes into the picture. webgpu/bloom.cpp halves
// the color target down a mip chain, then blends each mip up into the next larger one, a render pass each. Every step
// averages, so a chain over an even picture holds that picture's light.
#include "color.wgsl"
#include "tent.wgsl"

struct Bloom {
	exposure: f32, // what the output step multiplies the light by
	radius: f32,   // tent's
	padding: vec2f,
}
@group(0) @binding(0) var<uniform> params: Bloom;
@group(0) @binding(1) var source: texture_2d<f32>; // the color target, then the mip above or below the one drawn
@group(0) @binding(2) var linear_sampler: sampler;

struct Varyings {
	@builtin(position) clip: vec4f,
	@location(0) uv: vec2f, // 0..1 across the mip, top down
}

@vertex
fn vs_main(@builtin(vertex_index) index: u32) -> Varyings {
	let corner = vec2f(f32((index << 1u) & 2u), f32(index & 2u)); // (0, 0), (2, 0), (0, 2)
	var out: Varyings;
	out.clip = vec4f(corner * vec2f(2.0, -2.0) + vec2f(-1.0, 1.0), 0.0, 1.0);
	out.uv = corner;
	return out;
}

fn tap(uv: vec2f, texel: vec2f, x: f32, y: f32) -> vec3f {
	return textureSampleLevel(source, linear_sampler, uv + vec2f(x, y) * texel, 0.0).rgb;
}

// A tap of the color target. One NaN or infinity would spread over the whole picture: a NaN (it fails every comparison)
// and negative light become black, an infinity the brightest light.
fn scene_tap(uv: vec2f, texel: vec2f, x: f32, y: f32) -> vec3f {
	let light = tap(uv, texel, x, y);
	return select(vec3f(0.0), min(light, vec3f(kBrightest)), light >= vec3f(0.0));
}

// The Karis average of 4 taps: the brighter a tap on the screen, the less it counts, so one very bright texel neither
// takes over its block nor flickers as it moves.
fn karis_average(a: vec3f, b: vec3f, c: vec3f, d: vec3f) -> vec3f {
	let luma = vec3f(0.2126, 0.7152, 0.0722) * params.exposure;
	let w = 1.0 / (vec4f(1.0) + vec4f(dot(a, luma), dot(b, luma), dot(c, luma), dot(d, luma)));
	return (a * w.x + b * w.y + c * w.z + d * w.w) / (w.x + w.y + w.z + w.w);
}

// The 13-tap downsample (Jimenez, "Next Generation Post Processing in Call of Duty: Advanced Warfare", 2014): five
// overlapping 2x2 blocks of taps, the middle one half of the total. Here each is a Karis average.
@fragment
fn fs_first(in: Varyings) -> @location(0) vec4f {
	let t = 1.0 / vec2f(textureDimensions(source));
	let uv = in.uv;
	let a = scene_tap(uv, t, -2.0, -2.0);
	let b = scene_tap(uv, t, 0.0, -2.0);
	let c = scene_tap(uv, t, 2.0, -2.0);
	let d = scene_tap(uv, t, -2.0, 0.0);
	let e = scene_tap(uv, t, 0.0, 0.0);
	let f = scene_tap(uv, t, 2.0, 0.0);
	let g = scene_tap(uv, t, -2.0, 2.0);
	let h = scene_tap(uv, t, 0.0, 2.0);
	let i = scene_tap(uv, t, 2.0, 2.0);
	let middle = karis_average(
		scene_tap(uv, t, -1.0, -1.0),
		scene_tap(uv, t, 1.0, -1.0),
		scene_tap(uv, t, -1.0, 1.0),
		scene_tap(uv, t, 1.0, 1.0),
	);
	let corners = karis_average(a, b, d, e) + karis_average(b, c, e, f) + karis_average(d, e, g, h)
		+ karis_average(e, f, h, i);
	return vec4f(middle * 0.5 + corners * 0.125, 1.0);
}

// The same without the weights.
@fragment
fn fs_down(in: Varyings) -> @location(0) vec4f {
	let t = 1.0 / vec2f(textureDimensions(source));
	let uv = in.uv;
	let inner = tap(uv, t, -1.0, -1.0) + tap(uv, t, 1.0, -1.0) + tap(uv, t, -1.0, 1.0) + tap(uv, t, 1.0, 1.0);
	let edges = tap(uv, t, 0.0, -2.0) + tap(uv, t, -2.0, 0.0) + tap(uv, t, 2.0, 0.0) + tap(uv, t, 0.0, 2.0);
	let corners = tap(uv, t, -2.0, -2.0) + tap(uv, t, 2.0, -2.0) + tap(uv, t, -2.0, 2.0) + tap(uv, t, 2.0, 2.0);
	return vec4f((inner + tap(uv, t, 0.0, 0.0)) * 0.125 + edges * 0.0625 + corners * 0.03125, 1.0);
}

// Blended over the mip it's drawn into, at the share BloomChain gives the smaller ones.
@fragment
fn fs_up(in: Varyings) -> @location(0) vec4f {
	return vec4f(tent(source, linear_sampler, in.uv, params.radius), 1.0);
}
