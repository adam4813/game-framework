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
	return out;
}

@fragment
fn fs_main(in: VertexOutput, @builtin(front_facing) front_facing: bool) -> @location(0) vec4f {
	load_material(in.material_slot);
	// A back face is drawn only for a double-sided material. It carries its front face's normal, so flip it to light
	// the side the camera sees.
	var normal = normalize(in.normal);
	if (!front_facing) {
		normal = -normal;
	}
	let s = surface(SurfaceIn(in.world_position, normal, in.uv0, vec2f(0.0), in.color, frame.eye.w));
	if (ALPHA_MASK && s.coverage < material.alpha_cutoff) {
		discard;
	}
	var color: vec3f;
	if (UNLIT) {
		color = inverse_tone_map(s.albedo, frame.exposure.x); // reaches the screen as authored
	} else {
		color = s.albedo * scene_lighting(in.world_position, s.normal, normal, in.clip.xy);
	}
	return vec4f(min(color + s.emissive, vec3f(kBrightest)), saturate(s.alpha));
}

// A cutout in the depth-only pass: writes depth where the opaque pass would draw.
@fragment
fn fs_depth_only(in: VertexOutput, @builtin(front_facing) front_facing: bool) {
	load_material(in.material_slot);
	let normal = normalize(select(-in.normal, in.normal, front_facing));
	let s = surface(SurfaceIn(in.world_position, normal, in.uv0, vec2f(0.0), in.color, frame.eye.w));
	if (s.coverage < material.alpha_cutoff) {
		discard;
	}
}
