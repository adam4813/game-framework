// The opaque pass: places each vertex by its draw's transform (and the shader's vertex_offset), then lights the
// surface() of each fragment. The depth-only pass runs the same vertex stage, with fs_depth_only for a cutout and no
// fragment stage otherwise. The engine composes it after the variant's flags, the bindings, the contract and the
// surface shader (gfx's ComposeSurfaceSource).
#include "lighting.wgsl"

// The one rigid vertex layout: each stream in its own buffer.
struct VertexInput {
	@location(0) position: vec3f,
	@location(1) normal: vec3f,
	@location(2) uv0: vec2f,
	@location(3) color: vec4f,
	@location(4) tangent: vec4f, // all 0 for none
	@builtin(instance_index) instance: u32,
}

struct VertexOutput {
	// Invariant, so a depth-only pass that runs the same vertex math lands on the same depth.
	@invariant @builtin(position) clip: vec4f,
	@location(0) world_position: vec3f,
	@location(1) normal: vec3f,
	@location(2) uv0: vec2f,
	@location(3) color: vec4f,
	@location(4) @interpolate(flat) material_slot: u32,
	@location(5) tangent: vec4f,
}

@vertex
fn vs_main(vertex: VertexInput) -> VertexOutput {
	let item = draws[vertex.instance];
	let color = vec4f(srgb_to_linear(vertex.color.rgb), vertex.color.a); // before it is interpolated
	load_material(item.material); // before vertex_offset, which may read it
	let normal = normalize(item.normal * vertex.normal);
	var world = (item.model * vec4f(vertex.position, 1.0)).xyz;
	world += vertex_offset(VertexIn(world, normal, vertex.uv0, vec2f(0.0), color, frame.eye.w));

	var out: VertexOutput;
	out.clip = frame.view_proj * vec4f(world, 1.0);
	out.world_position = world;
	out.normal = normal;
	out.uv0 = vertex.uv0;
	out.color = color;
	out.material_slot = item.material;
	let linear = mat3x3f(item.model[0].xyz, item.model[1].xyz, item.model[2].xyz);
	let tangent = linear * vertex.tangent.xyz;
	// A mirroring transform turns the cross product the bitangent is made from around.
	out.tangent = vec4f(
		tangent * inverseSqrt(max(dot(tangent, tangent), 1e-20)),
		vertex.tangent.w * sign(determinant(linear)),
	);
	return out;
}

// A back face is drawn only for a double-sided material. It carries its front face's normal, so flip it to light the
// side the camera sees.
fn surface_in(in: VertexOutput, front_facing: bool) -> SurfaceIn {
	let normal = normalize(in.normal);
	return SurfaceIn(
		in.world_position,
		select(-normal, normal, front_facing),
		in.tangent,
		front_facing,
		in.uv0,
		vec2f(0.0),
		in.color,
		frame.eye.w,
	);
}

@fragment
fn fs_main(in: VertexOutput, @builtin(front_facing) front_facing: bool) -> @location(0) vec4f {
	load_material(in.material_slot);
	let point = surface_in(in, front_facing);
	let pixel_size = length(dpdx(point.position)) + length(dpdy(point.position));
	let s = surface(point);
	if (ALPHA_MASK && s.coverage < material.alpha_cutoff) {
		discard;
	}
	var color: vec3f;
	if (UNLIT) {
		color = inverse_tone_map(s.albedo, frame.exposure.x); // reaches the screen as authored
	} else {
		color = scene_lighting(lit_point(point.position, pixel_size, point.normal, s), in.clip.xy);
	}
	return vec4f(min(color + s.emissive, vec3f(kBrightest)), saturate(s.alpha));
}

// A cutout in the depth-only pass: writes depth where the opaque pass would draw.
@fragment
fn fs_depth_only(in: VertexOutput, @builtin(front_facing) front_facing: bool) {
	load_material(in.material_slot);
	let s = surface(surface_in(in, front_facing));
	if (s.coverage < material.alpha_cutoff) {
		discard;
	}
}
