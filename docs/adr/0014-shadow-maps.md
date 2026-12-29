# Shadows Are Stable Cascades and One Cached Atlas

Dynamic shadows replace the planar projection. The one shadowed `DirectionalLight` (the first by entity id) gets
cascaded shadow maps: `RenderSettings.shadow_cascades` layers (default 4) of a `depth32float` 2D array, reversed-Z like
every depth target, out to `DirectionalLight.shadow_distance` (default 80 m), split by a log/linear blend. Each cascade
is fitted to its slice's bounding sphere and its light-space origin snapped to whole texels, so it doesn't shimmer when
the camera turns or moves. Its near plane is pulled back on the CPU until it takes in every caster's bounding sphere
along the light, so casters in front of the cascade still shadow it. Spot and point lights share one `depth32float`
atlas. A point light uses 6 square tiles, one 90° face each plus a
6-texel border: the filter reaches 3 texels past the face and the normal offset up to 3 more, so a lookup never needs a
second tile. `PickShadowedLights`, a pure CPU function, gives tiles to
at most `RenderSettings.max_shadowed_lights` lights, ranked as the clusters rank them, and sizes them by rank band.
A tile is redrawn only when the view its light gives it changed (a new color or intensity doesn't count: a range
derived from the intensity is rounded up to a power of two for the map), a caster
that changed touches the tile's frustum with its old or new bounds (from the `Renderer`'s `DrawTracker`), the tile was
reassigned or resized, or everything was invalidated, as when a surface shader is reloaded. When unsure it redraws, since
a stale shadow is worse: a tile counts as drawn only once none of its draws was skipped and the device has accepted every
pipeline of that Frame, a caster whose shader has a `vertex_offset` always counts as moved, and a light that was out of
view or over the budget for a Frame while another had tiles starts over. Cascades follow the camera and are redrawn every
Frame. The Renderer has no public `InvalidateAll`: the tracker compares materials and texture versions, so an editor's
edits need no signal.

Culling is one independent job per view (`CollectCasters`). The Renderer runs after the world's Frame and can't use
Flecs's workers, so in a Frame of 4,096 draws or more it spreads the views over up to 8 threads (`std::async`).
Smaller Frames, and the web, whose build has no threads, cull on the calling thread. Four cascades over 20,000 draws
took 1.22 ms on one thread and 0.41 ms this way; at 1,000 draws one thread takes 0.04 ms (Release, Windows desktop).

Filtering is Castaño's optimized PCF: 9 bilinear comparison taps, about 5x5 texels. Self-shadowing is kept off by the
depth-only pipelines' slope bias plus an offset along the surface's normal in the lookup, both in texels, so there are
no bias settings. An atlas tile's texels grow with the distance along its light's axis, and so does its offset. With MSAA the surface
shader also moves the looked-up point half a pixel's size toward the camera: a pixel on an edge is shaded at its center,
which can lie behind the next wall, in its shadow. Centroid interpolation doesn't help where one wall runs on behind the
other. In a band along a cascade's edge the lookup dithers into the next one. The caller passes the dither
value, since a compute pass has no pixel.

Every lookup takes a world position and can answer "not covered", so phase 6 can sample the same cascades and atlas at
probe hits, in compute, with one more coarse cascade layer added to the array.

Rejected:

- **A thread pool for culling.** The engine has none, and threads started per Frame already get the time back where it
  matters. A pool would only save their start-up cost.
- **`depth-clip-control` (`unclippedDepth`) for casters in front of a cascade.** It's missing on some GPUs (ARM Bifrost),
  so a fallback is needed anyway, and two paths would both need testing. Clamping depth in the vertex shader
  ("pancaking") skews large triangles that cross the near plane.
- **Cascades fitted tightly to the view frustum.** Tighter, but the shadow edges crawl whenever the camera turns.
- **Cube maps for point lights.** They'd be a second kind of shadow binding in every pass and in phase 6's compute. In an
  atlas, a face is a tile like a spot light's and is cached on its own.
- **Redrawing every tile every Frame, or a whole light when one face is touched.** Still lights with still casters,
  most of a scene, would cost a full redraw each Frame. Testing per face redraws one or two faces for a moving prop.

Consequences: sphere fitting wastes some cascade resolution. A light changing rank band gets a new tile size and
redraws, which can pop. Lights past the budget, and lights without `casts_shadows` (off by default on point and spot
lights), are unshadowed. `DrawTracker` compares every caster with the last Frame's, 0.35 to 0.5 ms for 20,000 on the CPU, whenever a
point or spot light has a tile, and never otherwise. That buys back the culling, grouping and drawing of each kept tile.
