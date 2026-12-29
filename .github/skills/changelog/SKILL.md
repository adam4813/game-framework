---
name: changelog
description: >
  Write the Framework's next CHANGELOG.md entry for a release ("Version X.Y.Z" PR). Use when cutting a release, bumping
  the version, or backfilling a changelog entry from merged PRs.
---

# Changelog entry

One entry per Framework release, newest first in `CHANGELOG.md`. Read the top two entries first and match their voice.
Game Targets keep their own `project()` version; a Game Target's release is noted inside the Framework entry it shipped
with.

## Steps

1. **Find the range.** `git fetch origin`, then the last tag (`git tag --sort=-creatordate | head -1`). The range is
   `<tag>..origin/main`. List it with `git log <tag>..origin/main --first-parent --format='%h %ad %s' --date=short`.
   Every first-parent commit is one PR; its number is in the subject.
2. **Read every PR body**, not only the subject (`gh pr view N --json title,body`). The body's Summary, Decisions and
   "Merge Danger" explain the behavior change. The entry is done when each PR in the range is placed in a section and
   in the PR list.
3. **Classify each PR** into the sections below. A PR can feed several (a feature with a breaking edge).
4. **Settle the uncertain.** For a PR you can't place (internal tooling, a borderline break), ask through the
   structured question tool, one bundled round, before writing.
5. **Check `docs/upgrade-guide.md`**: every breaking change in the range has an entry under this release's heading. Date the
   heading, and link the guide from the entry's Breaking changes instead of repeating it.
6. **Write the entry** at the top of `CHANGELOG.md`, dated today, headed `## X.Y.Z - YYYY-MM-DD`.
7. **Bump the version everywhere it lives**: `vcpkg.json` `version` and the README footer ("Last updated" month and
   "Framework version"). `git grep` the old version to catch a third copy.
8. **Open the PR** titled `Version X.Y.Z`, on a branch from `origin/main`, using the `pr` skill for the body.

## Entry shape

```markdown
## X.Y.Z - YYYY-MM-DD

**Highlight: <one sentence naming the release's biggest themes>.**

### Breaking changes
### Added
### Changed
### Fixed
### Documentation
### Pull requests
```

Omit a section with nothing in it, except **Pull requests**, which is always present. **Removed** is its own section
when something was removed; list the removal there, not under Breaking changes.

### What goes where

- **Breaking changes**: an existing Game Target, test or script must change, or behaves differently, after upgrading.
  Include enforced-but-previously-ignored data (a mask), a new registration or ordering rule, a changed default, and a
  changed type. Say what a downstream user does about it.
- **Added**: a feature a game can now use. Group by area with a bold area name and nested bullets when an area has
  three or more items (Physics, UI). Name the public symbols and level-JSON keys.
- **Changed**: behavior that shifts without forcing an edit.
- **Fixed**: a bug, stated as what now happens.
- **Documentation**: docs, skills, agent and tooling changes that touch no engine behavior.
- **Pull requests**: one line per PR in number order, `- #N <PR title>`, taken from the PR title. This is the
  completeness check: every PR in the range appears here exactly once.

### Style

- American English, wrapped at 120 columns, no emphasis outside the leading bold phrase of a bullet.
- Open each bullet with a bold phrase or the symbol it concerns, then the effect, then the PR number in parentheses:
  `- **Character jump** (#163): ...`.
- Say what a game sees, not how the code does it. Keep a bullet to one to three lines.
- Dates are absolute.
