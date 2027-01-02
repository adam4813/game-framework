# Replication is opt-in and delta-based, encoded through Flecs reflection

A game tags the entities that replicate and marks the component types to send, as Latest (newest value, unreliable) or
Ordered (every change, reliable). The Server keeps a Baseline per Client and sends what differs. Values are encoded by
walking Flecs reflection, in binary by default or in JSON for debugging. Movement is a networking-owned state filled
from `WorldTransform` or `Transform`, whichever is the truth for that entity.

## Considered options

- **Send every reflected component**: rejected; it leaks Server-only state and wastes upload.
- **JSON only**: rejected; about four times the size, which a browser host's home upload can't spare.
- **Protobuf or hand-written serializers**: rejected; they drift from the component definitions. An
  Ordered component may still register its own delta functions, for large lists and buffers.
- **Mark `Transform` alone**: rejected; physics moves a dynamic body only in `WorldTransform`.
- **Named build functions for spawns**: not chosen; spawned entities come from Flecs prefabs.

## Consequences

- Games that spawn replicated entities define a prefab for each kind, on both sides.
- Only prefabs tagged `Replicated` are checked at the join, so builds may differ in their other prefabs. An entity
  tagged itself from an untagged prefab is checked as its spawn arrives, which ends the Session if it is unknown.
- Two encoders are kept working, so replication tests run with each.
- Renaming a replicated component or field changes the fingerprint, so older builds can't join.
