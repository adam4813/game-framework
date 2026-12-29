// The Sandbox's own Surface Shader (ADR 0013): the standard material times its own `pattern` texture, with
// stripes of `stripe_color` across uv0 when the material turns STRIPES on. shaders.json beside it declares the flag,
// the texture and the params; the engine generates their bindings, so this file reads tex_pattern and material.*.
fn surface(in: SurfaceIn) -> SurfaceOut {
	var out = standard_surface(in);
	out.albedo *= srgb_to_linear(textureSample(tex_pattern, samp_pattern, in.uv0).rgb);
	if (STRIPES) {
		let band = step(0.5, fract(in.uv0.x * material.frequency));
		out.albedo = mix(out.albedo, material.stripe_color.rgb, band);
	}
	return out;
}
