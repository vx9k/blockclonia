# CLAUDE.md

@AGENTS.md

## Notes for Claude Code

- `AGENTS.md` above holds the project rules; this file only adds what is
  specific to working through Claude Code.
- Build in `build/<preset>` through the presets and keep scratch files
  (edit scripts, screenshots, benchmarks) under `build/`, which git
  ignores. Never leave them in the source tree.
- To see what a change looks like, render a frame instead of guessing:
  `./build/dev/hemalith --no-save --seed 1337 --play --frames 150 --screenshot build/shot.png`
  and read the PNG. Add `--screen settings`, `--debug`, `--give ...` or `--hurt ...`
  to reach the screen you changed.
- The game opens a window and an audio device. In a sandbox without a
  display, use `xvfb-run -a` with the lavapipe ICD (see AGENTS.md) and
  `--no-sound`.
- Before a renderer change is finished, run it with `--validate` at the
  default API version and at `HM_VK_API=1.0`, and read the log for
  `[warn] vulkan:` lines. The unit tests cannot see these.
  `HM_MATRIX_XVFB=1 tools/vk_matrix.sh -p` does every tier on lavapipe
  headless; GPU drivers need a real session, as Xvfb cannot present
  for them.
- Prefer the smallest diff that fits the surrounding code. Match its
  comment density and naming, and don't reformat lines you didn't change.
- Work goes through pull requests (AGENTS.md, Git): branch from an
  up-to-date `main` as `<type>/<short-description>`, commit there, push
  the branch and open the pull request with `gh pr create`. Use a
  Conventional Commits title and fill in every section of the template.
  Open it ready for review, not as a draft, and turn on auto-merge with
  `gh pr merge --auto --squash`: it lands when the required checks pass.
  Never push to `main`, force-push a branch under review, or merge by
  hand.
- Add no AI attribution anywhere: no "Generated with Claude Code" line
  in pull requests, issues or comments, and no `Co-Authored-By: Claude`
  or similar trailer in commits.
- Write every commit message in the Conventional Commits 1.0.0 form that
  AGENTS.md (Git) describes: `<type>[optional scope][!]: <description>`.
  Before committing, check the header against the allowed types and the
  72-column limit.
- Subagents live in `.claude/agents/` (see its `README.md`), in four
  tiers: `scout` (Haiku 5.5, low effort) for read-only lookups,
  `docs-writer` (Haiku 5.5, medium effort) for prose-only work,
  `general-dev` (Sonnet, medium effort) for everyday development, and
  `deep-reasoning` (Opus, high effort) for the hard and high-stakes
  work: design decisions, cross-module bugs, file formats, the Vulkan
  1.0 baseline, Vulkan synchronization, mem.h, chunk meshing, rendering
  pipeline design, sound synthesis and audio DSP (the sound overhaul)
  and anything security-sensitive. Pick the cheapest
  tier that fits, and delegate when the user asks for it.
