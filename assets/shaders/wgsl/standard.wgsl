// The engine's default surface shader: every material without a shader of its own draws with it.
fn surface(in: SurfaceIn) -> SurfaceOut {
	return standard_surface(in);
}
