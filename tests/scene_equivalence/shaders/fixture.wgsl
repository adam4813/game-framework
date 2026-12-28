// The scene equivalence fixture's surface shader: only its shaders.json entry is read, so the three authoring paths
// set the same flag, texture and params on TestSurfaceInputs.
fn surface(in: SurfaceIn) -> SurfaceOut {
	var out = standard_surface(in);
	out.albedo *= textureSample(tex_noise, samp_noise, in.uv0).rgb * material.tint.rgb;
	if (WIND) {
		out.albedo *= material.wind;
	}
	return out;
}
