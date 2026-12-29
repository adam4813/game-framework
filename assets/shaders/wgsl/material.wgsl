// The standard material, over the four PBR maps. The engine composes it after the
// material group it generates from the shader's shaders.json entry (gfx's MaterialDeclarations: the Material block,
// tex_albedo and samp_albedo, ...), and leaves it out of a shader whose entry turns "pbr_maps" off.

// How far from 1 a stored normal's length can be by rounding to 8 bits alone.
const kNormalRounding = 0.005;

// The roughness of a surface whose normal map holds bumps too small to see. Where filtering or a mip averaged normals that
// disagree, the average is shorter than 1: that length gives the spread of a cone of normals (von Mises-Fisher), which
// widens GGX's lobe. `scale` is the normal map's.
fn with_unseen_bumps(roughness: f32, normal_length: f32, scale: f32) -> f32 {
	let r = clamp(normal_length + kNormalRounding, 0.1, 1.0);
	let variance = (1.0 - r * r) / (3.0 * r - r * r * r) * scale * scale;
	let a = roughness * roughness;
	return sqrt(sqrt(saturate(a * a + 2.0 * variance)));
}

// The default material: the albedo map times the material color times the vertex color; the material's roughness and
// metallic times the ORM map's green and blue, whose red is occlusion, as much of it as the material's occlusion_strength;
// its emissive times the emissive map; and the normal map, leaning as far as its normal_scale says. A map the material lacks reads as white, a normal map as exactly flat, so it changes nothing.
fn standard_surface(in: SurfaceIn) -> SurfaceOut {
	let texel = textureSample(tex_albedo, samp_albedo, in.uv0);
	let orm = textureSample(tex_orm, samp_orm, in.uv0).rgb;
	var out: SurfaceOut;
	out.albedo = texel.rgb * material.color.rgb * in.color.rgb;
	out.alpha = texel.a * material.color.a * in.color.a;
	out.coverage = texel.a;
	out.emissive = material.emissive * textureSample(tex_emissive, samp_emissive, in.uv0).rgb;
	let bump = textureSample(tex_normal, samp_normal, in.uv0).xyz * 2.0 - 1.0;
	out.normal = perturb_normal(in, bump * vec3f(vec2f(material.normal_scale), 1.0));
	out.metallic = material.metallic * orm.b;
	out.roughness = with_unseen_bumps(material.roughness * orm.g, length(bump), material.normal_scale);
	out.occlusion = mix(1.0, orm.r, material.occlusion_strength);
	return out;
}
