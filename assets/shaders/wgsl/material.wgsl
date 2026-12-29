// The standard material, over the four PBR maps. The engine composes it after the
// material group it generates from the shader's shaders.json entry (gfx's MaterialDeclarations: the Material block,
// tex_albedo and samp_albedo, ...), and leaves it out of a shader whose entry turns "pbr_maps" off.

// The default material: the albedo map times the material color times the vertex color; the material's roughness and
// metallic times the ORM map's green and blue, whose red is occlusion; its emissive times the emissive map; and the
// normal map. A map the material lacks reads as white, a normal map as exactly flat, so it changes nothing.
fn standard_surface(in: SurfaceIn) -> SurfaceOut {
	let texel = textureSample(tex_albedo, samp_albedo, in.uv0);
	let orm = textureSample(tex_orm, samp_orm, in.uv0).rgb;
	var out: SurfaceOut;
	out.albedo = texel.rgb * material.color.rgb * in.color.rgb;
	out.alpha = texel.a * material.color.a * in.color.a;
	out.coverage = texel.a;
	out.emissive = material.emissive * textureSample(tex_emissive, samp_emissive, in.uv0).rgb;
	out.normal = perturb_normal(in, textureSample(tex_normal, samp_normal, in.uv0).xyz * 2.0 - 1.0);
	out.metallic = material.metallic * orm.b;
	out.roughness = material.roughness * orm.g;
	out.occlusion = orm.r;
	return out;
}
