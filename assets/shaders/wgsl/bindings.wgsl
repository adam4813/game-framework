// The engine's fixed bind groups, read by every pass of every surface shader. gfx's MakeSurfaceLayouts
// (src/engine/gfx/surface_layouts.cpp) builds the same layout; change both together.

// Group 0, frame/view: one view's uniforms, picked by dynamic offset.
struct Frame {
	view_proj: mat4x4f,
	eye: vec4f,           // xyz: where the camera is; w: time in seconds
	forward: vec4f,       // xyz: the way the camera looks (unit length)
	viewport: vec4f,      // x, y, width, height in the target's pixels
	sun_direction: vec4f, // xyz: the way the directional light travels (unit length)
	sun_color: vec4f,     // rgb: its color, linear as every color here; a: its intensity
	environment: vec4f,   // x: its intensity
	environment_diffuse: array<vec4f, 9>, // rgb: the SH9 environment_diffuse() sums, without the intensity
	cluster_grid: vec4u,  // tiles across, tiles up, depth slices, point and spot lights kept
	cluster_slice: vec4f, // a fragment's slice is floor(log(view depth) * x + y)
	shadow: vec4u,        // x: the directional light's shadow maps, 0 when it casts none; y: 1 to tint by cascade; z: samples
	                      // a pixel
	exposure: vec4f,      // x: what the output step multiplies light by
}
@group(0) @binding(0) var<uniform> frame: Frame;

// Group 1, pass. Of the 9 engine textures, the probes and AO belong to passes still to come, and environment_irradiance is
// spare (diffuse is SH9): they are 1x1 dummies, so the layout never changes.
@group(1) @binding(0) var shadow_cascades: texture_depth_2d_array; // a layer per shadow map of the directional light
@group(1) @binding(1) var shadow_atlas: texture_depth_2d; // a square tile per shadow map of a point or spot light
@group(1) @binding(2) var environment_specular: texture_cube<f32>; // a mip per roughness, 0 to 1
@group(1) @binding(3) var environment_irradiance: texture_cube<f32>;
@group(1) @binding(4) var environment_brdf: texture_2d<f32>; // render/brdf_table.hpp
@group(1) @binding(5) var probe_irradiance: texture_3d<f32>;
@group(1) @binding(6) var probe_distance: texture_3d<f32>;
@group(1) @binding(7) var probe_offsets: texture_3d<f32>;
@group(1) @binding(8) var ambient_occlusion: texture_2d<f32>;
@group(1) @binding(9) var engine_sampler: sampler; // blends texels and mips, clamped
@group(1) @binding(10) var shadow_sampler: sampler_comparison;

// The point and spot lights the CPU's BuildLightClusters kept, most important first.
struct PointLight {
	position_range: vec4f, // xyz: position; w: range
	color: vec4f,          // rgb: color; a: intensity
	falloff: vec4f,        // constant, linear and quadratic attenuation; w: the cone fade's offset, 1 for a point light
	cone: vec4f,           // xyz: the way a spot light shines (unit length); w: the cone fade's scale, 0 for a point light
	shadow: vec4u,         // x: its first shadow map in shadow_maps; y: how many: 0 (no shadows), 1, or a point light's 6
}
@group(1) @binding(11) var<storage, read> point_lights: array<PointLight>;
// Per cluster: its first entry in cluster_lights, and how many. x + tiles across * (y + tiles up * slice).
@group(1) @binding(12) var<storage, read> clusters: array<vec2u>;
@group(1) @binding(13) var<storage, read> cluster_lights: array<u32>; // indices into point_lights
// One layer of shadow_cascades, or one tile of shadow_atlas.
struct ShadowMap {
	view_proj: mat4x4f, // world to clip space, with reversed depth
	texel: f32,         // a texel's side in meters; a tile's at 1 m along its light's axis
	depth: f32,         // a layer's: the depth it holds, in half widths of the map
	tile: vec4f,        // a tile's place in the atlas in texels: xy its corner, z its side
}
@group(1) @binding(14) var<storage, read> shadow_maps: array<ShadowMap>; // the layers, then the tiles

// Group 3, per draw: indexed by instance_index, so a single draw is instancing with a count of 1.
struct Draw {
	model: mat4x4f,
	normal: mat3x3f, // the inverse transpose of model's upper 3x3
	material: u32,   // its material's slot in group 2's material_slots
}
@group(3) @binding(0) var<storage, read> draws: array<Draw>;
