// The standard material, over the PBR maps (only albedo is read until phase 3). The engine composes it after the
// material group it generates from the shader's shaders.json entry (gfx's MaterialDeclarations: the Material block,
// tex_albedo and samp_albedo, ...), and leaves it out of a shader whose entry turns "pbr_maps" off.

// The default material: the albedo map times the material color times the vertex color, lit as it faces.
fn standard_surface(in: SurfaceIn) -> SurfaceOut {
	let texel = textureSample(tex_albedo, samp_albedo, in.uv0);
	var out: SurfaceOut;
	out.albedo = texel.rgb * material.color.rgb * in.color.rgb;
	out.alpha = texel.a * material.color.a * in.color.a;
	out.coverage = texel.a;
	out.emissive = vec3f(0.0);
	out.normal = in.normal;
	out.metallic = 0.0;
	out.roughness = 1.0;
	out.occlusion = 1.0;
	return out;
}
