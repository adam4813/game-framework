# AI Agent Instructions for Game Engine

## Project Overview

Prototype for a game using: C++23 / WebGPU (Dawn) / SDL3 / imgui (debug/in-game editor) / nlohmann_json / Flecs 4.x ECS / CMake +
VCPKG.

Working examples of engine features (scenes, level JSON, particles, nav graphs, overlays, panels): `games/sandbox/src/game/README.md`.

## Coding standards

- **Read `CODING_STANDARDS.md` before writing code, and apply every rule in it when reviewing.** It holds the
  data-driven, ECS, scene, platform, style, docs and test rules.
- **Load the `flecs-systems` skill before writing or changing any Flecs code** (systems, components, singletons,
  observers, reflection, scene `Load`/`Unload`) and before debugging a Flecs assert. It holds the Flecs 4 API patterns
  and the gotchas that have crashed this project.

- **Put a game's assets in `games/<name>/assets/`, not the root `assets/`.** The root folder is for content shared by
  several games. Keep the same relative path (`games/<name>/assets/audio/<name>/x.wav` loads as `audio/<name>/x.wav`).
  Check where a new texture, sound, JSON or script file landed before committing, and point generator tools and tests
  at the game's folder.

- **Game Targets carry their own rules.** Before working on a game in `games/<name>/`, read `games/<name>/AGENTS.md`
  if it exists. Its rules take precedence over this file and `CODING_STANDARDS.md` for that game.

## Build

- Configure the desktop build with:
  - `cmake --preset desktop`
  - `cmake --build --preset desktop-release`
- Configure the WASM build with:
  - `cmake --preset wasm`
  - `cmake --build --preset wasm-release`
- On the Intel Mac, use the `macos-intel` and `macos-intel-test` presets (and their `-release`/`-debug` build and test
  presets) in place of `desktop`/`desktop-test`. They carry
  the toolchain environment (README, "macOS Intel"). Emscripten isn't installed there, so the `wasm` preset is checked
  by CI on the pull request.
- CMake uses `GLOB_RECURSE` — new `.cpp` files in `src/` are auto-discovered.
- VCPKG manages dependencies (Dawn, SDL3, nlohmann-json, Flecs). `vcpkg-ports/` holds our overlay ports, which win over
  the baseline's; each portfile says why it exists and when to drop it.

- **Test executables live under `build/desktop-test/`**, built by `cmake --build --preset desktop-test-release`. The
  `desktop` presets build the games only, so a test exe path under `build/desktop/` doesn't exist (exit 127).

- **Verify before calling work done.** No pre-commit hook runs, so run both builds yourself. Each line must finish
  with no warnings and no failed tests:
  - `cmake --preset desktop-test && cmake --build --preset desktop-test-release && ctest --preset desktop-test-release`
    (one build covers the games and the tests)
  - `cmake --preset wasm && cmake --build --preset wasm-release`
  - `git clang-format --extensions c,cpp,hpp,h --diff origin/main` (formatting of the lines the branch changed; it must
    print `no modified files to format` or `clang-format did not modify any files`). `.clang-format` covers C++ only, so
    without `--extensions` the command fails on a branch that changes a `.js` file. Apply the fix with the same command
    minus `--diff` and commit it. It checks changed lines only, so a Game Target picks the rule up as it is touched. Run
    it after the last code edit, once the branch is committed or staged. Where `python3` isn't on `PATH` (Windows), run
    the script through `python`: `python "<LLVM>/bin/git-clang-format" --extensions c,cpp,hpp,h --diff origin/main`.

- **Wait on the exit code, never on log text.** Run a long build or test with `run_in_background` and act on its
  completion notice, which carries the exit code. To watch a log instead, end the command with
  `; echo "EXIT=$?" >> "$log"` and poll for `^EXIT=` in a bounded loop
  (`for i in $(seq 120); do grep -q '^EXIT=' "$log" && break; sleep 10; done`). Progress text is not a finish line:
  ninja's last line is `[N-1/N] … Linking`, `N` changes as files are added, and ctest prints no summary when it
  crashes, so a watcher keyed on them never wakes. Write logs to `$CLAUDE_JOB_DIR/tmp/`; parallel agents share
  `/tmp` and overwrite each other's logs. A subagent stops every background shell and Monitor it started before its
  handback.

- **CI skips what didn't change**: `.github/actions/changed-targets/changed-targets.sh` decides. A new top-level
  folder that nothing builds from goes in that script's ignore list.

- **A game folder holding `OUT_OF_BUILD.md` is out of the build**: the root CMake and CI skip it until the file is
  deleted, and the file says why. Don't fix such a game in an engine PR.

- **An engine PR that breaks a game-facing API adds its old-to-new entries to `docs/upgrade-guide.md`**, under the next
  release. Leave no alias or forwarding header behind: fix the games in the build, and let the guide serve the rest.
  Breaks include C++ names, headers, script functions, level JSON fields and full Flecs paths.

- **vcpkg ports are cached by hand.** `setup-environment` restores them and `save-vcpkg-cache` saves them after the
  build, because vcpkg-tool dropped the `x-gha` backend run-vcpkg relied on. A job that sets up the environment ends
  with `save-vcpkg-cache`.

- **Same-repo actions use `uses: $/<path>`**, e.g. `uses: $/.github/actions/setup-environment`. It's GitHub's
  self-repository reference: the repo at the running commit, with no checkout needed. Don't "fix" it to `./`, which
  resolves against the checked-out workspace instead. Not available on GitHub Enterprise Server.
  [Workflow syntax: using an action in the same repository](https://docs.github.com/en/actions/reference/workflows-and-actions/workflow-syntax#example-using-an-action-in-the-same-repository-as-the-workflow)

- **Scene equivalence output is committed.** After changing an authored component, run from the repo root
  `./build/desktop-test/tests/scene_equivalence/Release/scene_equivalence_test.exe scene_test_output` (`ctest` writes
  into the build directory instead) and commit the changed `scene_test_output/` files. CI regenerates it and fails
  the `test` job when the committed files differ. See README, "Scene Equivalence Test".

## vcpkg baseline

`vcpkg.json` `builtin-baseline` is the single source of truth; CI reads it. When changing the vcpkg commit:

1. Check out the target tag in `$VCPKG_ROOT` and re-run `bootstrap-vcpkg`.
2. Set `builtin-baseline` in `vcpkg.json`.
3. Find every other copy of the old commit (`git grep <old-sha>`) and update it. Expect `README.md`; the workflows and
   the `setup-environment` action should hold none, since they default to `vcpkg.json`. A copy there is an
   intentional override (e.g. a game needing a different commit), so keep it and say why in a comment.
4. Re-copy the imgui overlay from upstream: replace `vcpkg-ports/imgui/` with `$VCPKG_ROOT/ports/imgui/`, then put back
   its two changes: the header comment in `portfile.cmake`, which says why, and `"default-features": false` on the
   `webgpu-binding` feature's `dawn` dependency in `vcpkg.json`. Skip it if upstream now does the same; then
   delete the folder.
5. Re-copy the GameNetworkingSockets overlay the same way: replace `vcpkg-ports/gamenetworkingsockets/` with
   `$VCPKG_ROOT/ports/gamenetworkingsockets/`, then put back the header comment in `portfile.cmake`, which says why,
   and its two `STEAMNETWORKINGSOCKETS_MAX_LANES` lines.
6. Re-copy the libdatachannel overlay the same way: replace `vcpkg-ports/libdatachannel/` with
   `$VCPKG_ROOT/ports/libdatachannel/`, then put back the header comment in `portfile.cmake`, which says why, and its
   `set(VCPKG_LIBRARY_LINKAGE static)` line.
7. Run the verify steps (Build).

A bump can move other ports (flecs 4.1.0 → 4.2.0 dropped the world's deferred mode), so keep `overrides` in
`vcpkg.json` for anything the engine isn't migrated to yet. Docs under `docs/research/` cite historical baselines on purpose; leave them.

## Git

- Use targeted commits — only stage files associated with the change, `git add <specific-file>` for each file.
- Conventional commits.
- **Commit before `/code-review`**: it reviews `<base>...HEAD`, so uncommitted and untracked files are invisible to it.
  Review fixes land as follow-up commits.
- **Be on this feature's branch before the first commit.** A skill that says "commit to the current branch" means this
  branch. When the checked-out branch is `main` or belongs to other work, start one from the latest `main` (or the
  ticket's `Base:` trunk) first, unless told otherwise:
  `git fetch origin && git switch --no-track -c <type>/<slug> origin/main`. `--no-track`
  keeps a bare `git push` off `main`; push with `git push -u origin <branch>` and open a pull request to merge.
- **A long series lands on a trunk, not on `main`.** A `trunk/<name>` branch (e.g. `trunk/render`) is cut from `main`
  and takes the series as a `gh stack` with `--base trunk/<name>`. CI runs for pull requests into and pushes to
  `trunk/**`. `main` can still take fixes meanwhile; merge `main` into the trunk to pick them up, and merge the trunk
  into `main` when the series is done. A ticket's `Base: trunk/<name>` line says it belongs to the series
  (`docs/agents/issue-tracker.md`).
- **Post-merge verification:** After merging an integration branch into your feature branch, rerun the verify steps
  (Build). The test count must equal or exceed the pre-merge baseline — a drop
  means conflict resolution silently discarded tests or source files. The exception is a game the merge took out of
  the build (`OUT_OF_BUILD.md`): its tests leave the count.
- **Multi-ticket worktrees:** Work only in your assigned worktree, not the main repo checkout. Never merge your
  branch into the integration branch yourself — the coordinator does that. Verify before starting:
  ```powershell
  git rev-parse --show-toplevel   # must end with your worktree name, not the main repo
  git rev-parse --abbrev-ref HEAD  # must equal your feature branch
  ```
- **Create and remove an agent worktree with `tools/agent-worktree.js`, never bare `git worktree`.**
  `node tools/agent-worktree.js add ../pinball-<slug> <branch> <base>` turns clangd's background index off in that
  worktree. Without it, Claude Code's clangd indexes every worktree that has a build (8 GB for two). When the work is
  pushed, run `node tools/agent-worktree.js remove ../pinball-<slug>`. It stops processes started from the worktree,
  restarts the session's clangd to drop the worktree's index, and deletes the worktree. Both commands exit non-zero
  when a step fails.

## Debugging and Inspection

### Flecs Remote API

**After implementing any new playable scene or gameplay loop, launch the game and verify it via
the Flecs Remote API before declaring the work done.** Build success and passing unit tests are
insufficient — crashes, wrong item IDs, broken interactions, and scale problems only appear at
runtime. Use the `flecs_*` MCP tools (preferred when available) or `tools/flecs-api.js`:

```bash
# Switch to the new scene and confirm it loads
node tools/flecs-api.js switch-scene <SceneName>

# Walk the player around; confirm the core loop works
# Query entity state to verify component values
node tools/flecs-api.js query <ComponentType>
```

For all other debugging and inspection tasks, use the **`flecs-remote-api` skill** — it covers
scene switching, UI navigation, input overrides, component queries, and ECS introspection.

For screenshots (desktop and browser), logs, the headless test harness, and finding a component's full path, see
`docs/agents/debugging-toolbelt.md`. **A native crash with no log line: read its "Crash tripwire" first.**

## Interaction style

- **Suggestions are guidance, not mandates.** When the user (or a doc) *suggests* an approach, judge whether it is the
  best fit and say so, proposing the simpler or better option with a short rationale. Treat direction as
  non-negotiable only when the user **explicitly** requires it ("you must", "do it this way").
- **Ask through your harness's structured question tool** (the form-style tool the user answers in place) for all
  questions during any skill session (grilling, planning, clarification, etc.). Bundle a full question round into a
  single call (one form, multiple fields); one round = one tool call = one user response.
- **Scope expansion during active ticket work:** if a request clearly falls outside the current ticket's acceptance
  criteria, name it. Implement it if it's small and the user explicitly accepts the scope change; otherwise note it as
  a follow-up ticket before starting work on it.

## Agent skills

### Issue tracker

Framework issues live on GitHub (`adam4813/game-framework`); Game Target tickets live as gitignored local markdown
under `games/<name>/`. See `docs/agents/issue-tracker.md`.

### Triage labels

Default five-role vocabulary (`needs-triage`, `needs-info`, `ready-for-agent`, `ready-for-human`, `wontfix`). See
`docs/agents/triage-labels.md`.

### Domain docs

Multi-context: `GLOSSARY-MAP.md` says where the engine and each Game Target keep their glossary and ADRs. See `docs/agents/domain.md`.
