# Signal Room is out of the build

The root `CMakeLists.txt` and CI (`.github/actions/changed-targets/changed-targets.sh`) skip this folder while this
file exists. Delete it to put the game back.

**Why:** render phases 1 to 4 (spec #148) change game-facing APIs (`Platform` calls, assets, text, materials) one PR
at a time, and only Sandbox is kept building through them. Signal Room migrates once, after phase 4, by following
[`docs/render-migration.md`](../../docs/render-migration.md), then deletes this file.

**Reference shots:** how Signal Room looked under raylib before the change, from `main` at `6a70955` (#211):
`signal-room-room.png` and `signal-room-room-shift.png` in `.scratch/render-pipeline/ref-shots/6a70955/desktop/` and
`chrome/` (local, gitignored), also attached to
https://github.com/adam4813/game-framework/issues/211#issuecomment-7500698625. Judge the migrated game against them.
