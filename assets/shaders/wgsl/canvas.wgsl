// The 2D list (render phase 2, #149 section 8): one instanced quad pipeline for every UIDrawList shape and textured
// rect, drawn onto the window's surface after the output step, in window pixels. Each instance (canvas_batch.hpp's
// CanvasInstance) is a quad and a shape: a shape's edge is anti-aliased by its signed distance in pixels, a textured
// rect samples its texels, tinted, and a glyph reads its distance from its font's SDF atlas. Blended on the surface's
// 8-bit, sRGB-encoded values, as raylib blends.
// The Renderer's own pipeline layout: group 0 the window's size, group 1 the batch's texture and its sampler.

struct Surface {
	size: vec2f, // the surface in pixels
}
@group(0) @binding(0) var<uniform> surface: Surface;
@group(1) @binding(0) var batch_texture: texture_2d<f32>; // a font's atlas, an image, or a white texel for neither
@group(1) @binding(1) var batch_sampler: sampler;

// CanvasShape.
const kBox: u32 = 0u;
const kBoxOutline: u32 = 1u;
const kLine: u32 = 2u;
const kCircle: u32 = 3u;
const kTriangle: u32 = 4u;
const kTextured: u32 = 5u;
const kGlyph: u32 = 6u;

struct Instance {
	@location(0) quad: vec4f, // x, y, width, height in pixels
	@location(1) a: vec4f,
	@location(2) b: vec4f,
	@location(3) color: vec4f,
	@location(4) shape: u32,
}

struct Varyings {
	@builtin(position) clip: vec4f,
	@location(0) @interpolate(flat) a: vec4f,
	@location(1) @interpolate(flat) b: vec4f,
	@location(2) color: vec4f,
	@location(3) @interpolate(flat) shape: u32,
	@location(4) texel: vec2f, // a textured rect's texel under the pixel
}

@vertex
fn vs_main(@builtin(vertex_index) index: u32, instance: Instance) -> Varyings {
	// Two triangles: (0, 0), (1, 0), (0, 1), then (0, 1), (1, 0), (1, 1).
	let corners = array<vec2f, 6>(
		vec2f(0.0, 0.0), vec2f(1.0, 0.0), vec2f(0.0, 1.0), vec2f(0.0, 1.0), vec2f(1.0, 0.0), vec2f(1.0, 1.0)
	);
	let corner = corners[index];
	let pixel = instance.quad.xy + corner * instance.quad.zw;
	var out: Varyings;
	out.clip = vec4f(pixel / surface.size * vec2f(2.0, -2.0) + vec2f(-1.0, 1.0), 0.0, 1.0);
	out.a = instance.a;
	out.b = instance.b;
	out.color = instance.color;
	out.shape = instance.shape;
	out.texel = mix(instance.a.xy, instance.a.zw, corner);
	return out;
}

// A box of half size `half` around the origin with corners of radius `radius`.
fn box_distance(p: vec2f, half: vec2f, radius: f32) -> f32 {
	let r = min(radius, min(half.x, half.y));
	let q = abs(p) - half + r;
	return length(max(q, vec2f(0.0))) + min(max(q.x, q.y), 0.0) - r;
}

// A segment from `start` to `end` with flat ends (as raylib draws it), `half_width` either side.
fn line_distance(p: vec2f, start: vec2f, end: vec2f, half_width: f32) -> f32 {
	let along = end - start;
	let span = length(along);
	let dir = along / span;
	let local = vec2f(dot(p - start, dir), dot(p - start, vec2f(-dir.y, dir.x)));
	return box_distance(local - vec2f(span * 0.5, 0.0), vec2f(span * 0.5, half_width), 0.0);
}

// A triangle of either winding (Inigo Quilez's exact distance).
fn triangle_distance(p: vec2f, p0: vec2f, p1: vec2f, p2: vec2f) -> f32 {
	let e0 = p1 - p0;
	let e1 = p2 - p1;
	let e2 = p0 - p2;
	let v0 = p - p0;
	let v1 = p - p1;
	let v2 = p - p2;
	let pq0 = v0 - e0 * clamp(dot(v0, e0) / dot(e0, e0), 0.0, 1.0);
	let pq1 = v1 - e1 * clamp(dot(v1, e1) / dot(e1, e1), 0.0, 1.0);
	let pq2 = v2 - e2 * clamp(dot(v2, e2) / dot(e2, e2), 0.0, 1.0);
	let s = sign(e0.x * e2.y - e0.y * e2.x);
	let d = min(
		min(vec2f(dot(pq0, pq0), s * (v0.x * e0.y - v0.y * e0.x)), vec2f(dot(pq1, pq1), s * (v1.x * e1.y - v1.y * e1.x))),
		vec2f(dot(pq2, pq2), s * (v2.x * e2.y - v2.y * e2.x))
	);
	return -sqrt(d.x) * sign(d.y);
}

@fragment
fn fs_main(in: Varyings) -> @location(0) vec4f {
	// Sampled for every shape, outside any branch, so the derivatives a mipmapped texture needs are defined.
	let texel = textureSample(batch_texture, batch_sampler, in.texel / vec2f(textureDimensions(batch_texture)));
	if (in.shape == kTextured) {
		return texel * in.color;
	}
	if (in.shape == kGlyph) {
		// The atlas's red channel is the field: b.y on the edge, and b.x window pixels of distance per unit.
		let inside = (texel.r - in.b.y) * in.b.x;
		return vec4f(in.color.rgb, in.color.a * saturate(0.5 + inside));
	}
	let p = in.clip.xy; // the pixel's center
	var d: f32;
	switch in.shape {
		case kBox: {
			d = box_distance(p - in.a.xy, in.a.zw, in.b.x);
		}
		case kBoxOutline: {
			let edge = box_distance(p - in.a.xy, in.a.zw, in.b.x);
			d = abs(edge + in.b.y * 0.5) - in.b.y * 0.5;
		}
		case kLine: {
			d = line_distance(p, in.a.xy, in.a.zw, in.b.x);
		}
		case kCircle: {
			d = length(p - in.a.xy) - in.a.z;
		}
		case kTriangle: {
			d = triangle_distance(p, in.a.xy, in.a.zw, in.b.xy);
		}
		default: {
			d = 1.0;
		}
	}
	let coverage = saturate(0.5 - d); // d is in pixels: half a pixel of soft edge either side
	return vec4f(in.color.rgb, in.color.a * coverage);
}
