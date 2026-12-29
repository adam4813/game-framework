# draw2d

The Frame's 2D drawing as plain data. It depends on `core` only, so a scene, a debug overlay or the Renderer can use it
without the UI module. Include `draw2d.hpp`.

`DrawList` is a singleton the `UIModule` sets. Every 2D draw in the engine is a `DrawCommand` pushed onto it:

| Who | Layer | When |
|---|---|---|
| a scene's `SceneBase::DrawUI` | `kSceneOverlayLayer`, under every UI element | `ecs::OnUI` |
| the UI tree | each element's `z_index` | `flecs::PreStore` |
| a debug overlay, such as the path debug draw | `kDebugOverlayLayer`, over all of it | `ecs::OnUI` |

`UIExtractDrawList` moves the list into `RenderFrame::canvas` in `ecs::OnUIFlush`, sorted by `(layer, seq)`, and the
Renderer draws it after the 3D scene. A world with no UI module has no list, so code that may run in one checks
`ecs::HasSingleton<draw2d::DrawList>(world)` first.

```cpp
auto& list = world.get_mut<draw2d::DrawList>();
list.SetLayer(draw2d::kDebugOverlayLayer);
list.PushLine({10.0F, 10.0F}, {90.0F, 40.0F}, 2.0F, core::Rgba{.r = 255, .g = 80, .b = 80, .a = 255});
```
