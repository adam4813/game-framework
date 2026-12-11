# Scene `Load()` Runs Undeferred; Data-Reading Observers React to `OnSet`

The scene module's `OnSceneActivate` observer passes `Load()` the real world (`it.world()`), not the stage, so its
changes always apply at once, whether activation came from a merge or from a constructor. The real world is writable
there: adding `Active` from a system queues, so the observer runs outside `progress()` or at a merge. A scene can then
look up and mutate what it has just created. `Tick()` and `Unload()` get the stage, so what they change queues.

The price is that observers see each operation as it happens rather than a merged batch. On the real world,
`set<T>(v)` adds `T` default-constructed and fires `OnAdd` before copying `v` in, and level JSON applies an entity's
components one at a time in alphabetical key order (`rigid_body` before `transform`). So every observer that reads
component data reacts to `OnSet`, not `OnAdd`, and tolerates the components it depends on arriving in either order
(each dependency's `OnSet` re-checks). `OnAdd`/`OnRemove` remain for structure only (tags, pairs, teardown).

Rejected: running `Load()` on the stage (the 0.6.0 behavior, when the whole world was deferred). That hides the
ordering bugs instead of fixing them, since the same observers run at once whenever a script, a save restore or a
runtime spawn sets components outside a system, which is how rigid bodies came to spawn at the origin. It also leaves
every scene that needs read-back to find the real world itself, which is easy to get wrong.

`tests/unit/scene_load_order_test.cpp` runs the same level on the real world and on a stage and expects identical
transforms and bodies.
