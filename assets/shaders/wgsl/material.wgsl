// Group 2, material: the standard layout, the material's fields and its 4 PBR maps (only albedo is read until phase 3).
// A shader's own textures and params are generated into this group later; gfx's MakeSurfaceLayouts builds the same
// layout.

struct Material {
	color: vec4f,      // the material color, 0..1
	alpha_cutoff: f32, // ALPHA_MASK drops a fragment whose SurfaceOut.coverage is below it
}
@group(2) @binding(0) var<uniform> material: Material;
@group(2) @binding(1) var tex_albedo: texture_2d<f32>;
@group(2) @binding(2) var samp_albedo: sampler;
@group(2) @binding(3) var tex_normal: texture_2d<f32>;
@group(2) @binding(4) var samp_normal: sampler;
@group(2) @binding(5) var tex_orm: texture_2d<f32>;
@group(2) @binding(6) var samp_orm: sampler;
@group(2) @binding(7) var tex_emissive: texture_2d<f32>;
@group(2) @binding(8) var samp_emissive: sampler;
