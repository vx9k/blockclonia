# AGENTS.md

Working notes for anyone changing this code, human or AI coding agent
(Claude Code, Codex, Copilot, Cursor, ...). `CLAUDE.md` imports this file;
keep the rules here and tool-specific notes there.

hemalith is a voxel sandbox in C11 and Vulkan: streamed terrain, SI-unit
physics with structural collapse and thermodynamics, a simulated human
body, procedural textures and sound. It sizes itself to the machine
(`sysinfo.c`: cores, RAM, CPU caches), from a small laptop up to a
workstation, rather than holding every machine to the smallest one's
budgets.
`README.md` covers what the game does, and
[`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) explains the frame loop,
threads and data flow.

## Build and test

```sh
cmake --preset dev && cmake --build --preset dev   # Debug, fetches pinned deps if the system's are old
ctest --preset dev                                 # unit tests, --bench, render smoke test (if lavapipe + xvfb)
./build/dev/hm_tests                               # the unit tests alone, one process per core (~45 s on 8)
tools/lint.sh                                      # the CI lint gate; run it before you commit
```

- `hm_tests` runs each suite in a child process of its own. Name suites
  to run only those (`hm_tests circulation cardio`, `--list` shows them),
  add `-v` for each one's time, and `-j 1` to run in one process under a
  debugger.
- `cmake --preset core` builds everything except the game (no Vulkan, SDL3
  or audio needed); the unit tests only link against the core library.
- Run the game with `./build/dev/hemalith --play`. Useful flags for
  checking changes: `--validate` (Vulkan validation layers), `--no-save`,
  `--seed 1337`, `--frames N --screenshot out.png`, `--debug` (F3 on),
  `--screen settings|pause|inventory|...`, `--give log:8`, `--hurt fracture`,
  `--time 21`, `--no-sound`. `--help` lists all of them.
- No GPU (CI, containers): `VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.x86_64.json`
  selects Mesa's software rasterizer; under a headless session wrap the
  command in `xvfb-run -a`.
- Offline: point `FETCHCONTENT_SOURCE_DIR_MIMALLOC`, `..._SDL3`,
  `..._SQLITE` and `..._ZLIBNG` at an existing `build/*/_deps/*-src`
  checkout.
- The toolchain is LLVM only: clang, lld and LLVM's binutils, picked by
  `cmake/toolchains/llvm.cmake` with or without a preset. gcc is refused
  at configure time. Release builds also use PGO (`cmake/Pgo.cmake`) and
  BOLT (`cmake/Bolt.cmake`), both trained on `--bench`; a change to what
  `--bench` exercises changes what they optimise.

A change is done when clang builds it with `-DHM_WERROR=ON`,
`hm_tests` passes, `tools/lint.sh` is clean, and anything visible has been
run (a screenshot through `--frames`/`--screenshot` is the cheapest proof).

## Code rules

The compiler enforces most of these: `cmake/warnings.cmake` turns on
`-Wconversion -Wsign-conversion -Wdouble-promotion -Wshadow -Wvla
-Wframe-larger-than=262144` and more, and CI builds with `-Werror` on
clang 21 (Ubuntu 26.04), Alpine edge's clang and macOS's Apple clang.
`.clang-tidy` and `cppcheck` run in `tools/lint.sh`.

- **Where code goes**: `src/<subsystem>/` (`core`, `world`, `sim`,
  `health`, `render`, `audio`, `ui`, `net`, `save`, `game`), each header
  beside its `.c`. Includes name the header alone (`#include "world.h"`):
  every folder is on the include path in `CMakeLists.txt`, so a new folder
  goes there too, and file names stay unique across folders.
- **C11, no extensions.** No VLAs. Stack frames stay under 256 KB
  (threads get `OS_THREAD_STACK`, 8 MB, on every OS, and frames are
  probed with `-fstack-clash-protection`). Scratch buffers that fit go on
  the stack; bigger or long-lived ones go on the heap. Budgets that depend on the machine (threads, caches,
  default view distance) come from `sys_plan`, not fixed numbers. Casts are explicit wherever a conversion narrows
  or changes sign.
- **Initialise every local**: scalars and pointers to `0`, `0.0f` or
  `NULL`, structs and arrays with `= {0}` (or a designated initialiser
  where zero is not a valid enum value). clang-tidy's
  `cppcoreguidelines-init-variables` enforces the scalars. Leave a buffer
  uninitialised only where zeroing it measurably slows a hot path and it
  is fully written before any read, with a comment saying so (the
  mesher's per-section buffers). `va_list` is never initialised.
- **Allocate through `src/core/mem.h` only** (`mem_alloc`, `mem_calloc`,
  `mem_realloc`, `mem_free`, `mem_array_size` for `n * size`). Never call
  `malloc`/`free`/`mi_*` directly. Allocation failure aborts, so callers
  do not check for NULL.
- **Units are SI**: metres, seconds, kilograms, watts; temperatures in °C.
  One block is one metre. World positions are `double` (`dvec3`); rendering
  works in `float`, relative to the camera.
- **Physics and health are deterministic.** They run at a fixed 60 Hz
  (`PHYS_DT`), get their randomness from seeded state (never `rand()` or
  the clock), and tests depend on exact replay. Frame-rate-dependent code
  (animation, camera, UI) takes the frame's `dt` and must look the same at
  30 and 144 fps.
- **Keep modules headless.** Everything except `main.c`, `renderer.c` and
  `audio_device.c` builds without a window, GPU or audio device, and is
  unit-tested that way. Don't include SDL3 or Vulkan headers anywhere else:
  those three files turn SDL events into plain flags and key states, and
  nothing else sees an `SDL_*` type. Use core SDL3 only: the renderer stays
  plain Vulkan (no `SDL_GPU`), every sound is the game's own (no
  `SDL3_mixer`), and multiplayer is ENet + libsodium (no `SDL3_net`). Keep
  SDL calls out of hot loops (meshing, noise, mixing); its CPU-feature and
  aligned-allocation helpers aren't used, since `sysinfo.c` and `mem.h`
  already cover them.
  UI code writes quads into a `ui` batch; sound code mixes into a buffer.
- **Naming**: `module_verb` for functions (`world_set`, `inv_add`),
  `UPPER_CASE` for macros and `static const` tables, a `g_` prefix for
  globals. Every header starts with a comment that says what the module
  does and what it deliberately doesn't. Public functions get a comment
  unless the name says everything.
- **Comments explain why**, in plain sentences: the physics behind a number,
  the hardware reason for a layout, the bug a check prevents. Don't narrate
  what the next line does.
- **Credit research.** Code that implements a method from a paper or a
  standard gets a full citation in [`CREDITS.md`](CREDITS.md) (Research:
  all authors, title, venue, year, link, what was taken, which file uses
  it) and a short comment at the code pointing there. Add the entry in
  the pull request that implements the method; papers only read get none.
- **Formatting** is `.clang-format` (4 spaces, 120 columns), applied by
  the clang-format that `tools/lint.sh` installs from
  `tools/lint-requirements.txt` (CI's version; others format differently):
  run it as `build-lint/lint-tools/bin/clang-format`. CI only checks
  the lines you changed, so don't reformat untouched code.

## Subsystem rules

### Renderer (`renderer.c`, `gpucaps.c`, `shaders/`)

- **Vulkan 1.0 with no optional features must keep working.** It is the
  minimum (`GPU_API_MIN`), as Android's 2021 baseline, old Mesa drivers
  on ARM boards and early MoltenVK report it. Everything newer (1.1–1.4
  core, extensions, optional features) is optional: `gpucaps.c` decides
  from what the device reports, which structures may be queried at the
  negotiated version (`gpucaps_query_plan`), and every feature has a
  fallback on a bare 1.0 device. Add a feature by adding a `GPUCAP_*`
  bit, its rule in `gpucaps_choose`, a test in `tests/test_gpucaps.c`,
  and the fallback. Shaders are built as SPIR-V 1.0.
- **Load newer entry points at run time.** Every platform CI builds on
  (Ubuntu 26.04, Alpine edge, Homebrew) ships Vulkan 1.4 headers, so no
  header guards are needed, but load entry points newer than 1.0 with
  `vkGetDeviceProcAddr`/`vkGetInstanceProcAddr`, never by linking.
- **Test the fallbacks** on a capable machine with `HM_VK_API=1.0` (up to
  `1.4`) to cap the API version and `HM_VK_DISABLE=all` (or a comma list:
  `mdi,dynrend,sync2,aniso,hostcopy,budget,timestamps,pcache,relaxed,light4,shadow,timeline,hostreset`).
  Any renderer change must run with `--validate` and zero validation
  messages, on a real GPU and on lavapipe. `tools/vk_matrix.sh` runs
  every version with and without the optional features, and with `-p`
  as Android's baseline devices through the Khronos profiles layer.
- The hot path is built for weak GPUs: 4-byte vertices, one pool buffer,
  push constants rather than uniform buffers, no `discard`, reversed-Z. Read
  the comments in `renderer.h` and `mesher.h` before changing formats, and
  update `shaders/push_vert.glsl` when constants shared with C change (the
  `_Static_assert`s catch most of them).

### Files on disk (`save.c`, `settings.c`, `survival.c`, `inventory.c`)

- **Everything read from disk is untrusted.** World folders get shared.
  Decoders validate every field and reject malformed input without
  touching the destination. File access goes through `save_read_file` and
  `save_write_file`: regular files only, no symlinks followed, writes made
  atomic through a temporary file and `rename`. Don't open world files any
  other way.
- Each world lives in one SQLite database, `world.db`, opened through
  `save_db.c`. Treat it as untrusted input too: it is opened without
  following symlinks, with SQLite's defensive mode, untrusted schema and
  no extensions, and refused unless its schema matches exactly. Callers
  still decode every row through the checked decoders in `save.c`.
- Formats are versioned by a magic tag (`INV1`, ...). Change the tag when
  the layout changes, and keep reading the old one when that is cheap.
- New parsers get a round-trip test, a corruption test and, when they read
  large or structured data, a libFuzzer target like `tests/fuzz_save.c`.

### Sound (`sound.c`, `sound_synth.c`, `audio_device.c`)

- The audio callback runs on the device's thread: **no locks, allocation,
  I/O or logging there.** The game thread talks to it only through the
  lock-free command ring in `sound.c`.
- Every sound is synthesized; the project ships no audio or image files.
  Impacts are baked at start-up, on worker threads and within ~100 ms
  total on a desktop CPU (`test_sound` has a benchmark). Continuous
  sounds are synthesized live on the audio thread, within the audio
  budget `sys_plan` sets.
- **Today's sounds are placeholders.** The maintainer finds every one of
  them artificial, and the overhaul in
  [`docs/design/sound.md`](docs/design/sound.md) (issue #110) replaces
  them. Don't tune, extend or copy the current recipes in
  `sound_synth.c`. Make new sounds the way that page describes, in its
  order. A sound is done when it holds up next to a recording of the
  real thing and the maintainer has listened to it, not when it plays
  and the tests pass.

### Threads

Worker threads (`jobs.c`) generate terrain and build meshes from private
snapshots. Their results are applied on the main thread in `jobs_poll`.
Game state is main-thread only: don't touch `world`, `physics` or `health`
from a job.

## Tests

- `tests/test_main.c` holds the older suites; newer areas have their own
  file (`test_thermo.c`, `test_health2.c`, `test_bodies.c`,
  `test_visual.c`, `test_sound.c`, `test_gpucaps.c`) with an entry point
  declared in `tests/test_util.h` and listed in `SUITES` in
  `test_main.c`. A new test file also goes into the `hm_tests` source
  list in `CMakeLists.txt`. Suites run in parallel processes, so none may
  depend on another having run first. A suite that takes more than a few
  seconds calls its tests through `TEST_PART` and is listed with `SPLIT`
  near the top, so its tests spread over several processes.
- Use the `CHECK(cond)` macro and the helpers in `test_util.h`: a flat
  test world (`tw_init`, `run_steps`) for physics, and `new_body`,
  `calm_env` and `live` for the health model. Tests must not need a window,
  GPU, audio device or network, and must not write to the working
  directory: make a directory under `$TMPDIR` (falling back to `/tmp`)
  with `mkdtemp`.
- A bug fix comes with a test that fails without it.
- A pull request adds at least one line of tests for every line of code
  it adds. `tools/pr_check.py` (the `Title and 1:1 test ratio` check)
  counts the added lines that are neither blank nor comments: `tests/`
  and `tools/tests/` against `src/` and `tools/*.py`. `main.c`, `renderer.c`,
  `audio_device.c` and `shaders/` count for neither side, since only a
  window, GPU or audio device runs them; check those by running the game.
- The release and pull request tools have Python tests in `tools/tests`
  (`python3 -m unittest discover -s tools/tests`); `tools/lint.sh` runs
  them.

## When behaviour changes, update

- **Controls**: the README table, the controls screen in `menu.c`
  (`controls_screen`), and the HUD hints.
- **Command-line options**: one row in `OPTS` in `options.c` (parsing, `--help`
  and the completions follow from it) and the README.
- **Settings**: `settings.c` (field table, defaults), the settings screen
  in `menu.c`, and the README.
- **Renderer features**: `gpucaps.h` and the README's renderer table.
- **Dependencies**: `cmake/Dependencies.cmake` (version pins),
  `BUILDING.md` (and the README's short build section), and
  `.github/workflows/ci.yml`.

## Git

- Every change reaches `main` through a pull request. Don't push to
  `main` directly, and don't rewrite history that is already on it.
- Branches, pull request titles and descriptions follow the rules below.
- Commit messages follow
  [Conventional Commits 1.0.0](https://www.conventionalcommits.org/en/v1.0.0/)
  (details below).
- Don't commit build output, `world/`, `hemalith.cfg`,
  `hemalith.pipelines` or screenshots (`.gitignore` covers them).
- Security issues go through [`SECURITY.md`](SECURITY.md), not public issues.

### Branches and pull requests

- Branch from an up-to-date `main`. Name the branch
  `<type>/<short-description>`: the Conventional Commits type the change
  will carry, a slash, then a few lower-case words joined by hyphens
  (`fix/water-column-edges`, `feat/camera-fov`). Put the issue number
  first when there is one: `fix/57-water-column-edges`.
- One topic per pull request. A refactor and a feature go in separate
  pull requests, even when one needs the other.
- **Title**: a Conventional Commits header, following the same rules as a
  commit subject (below), e.g.
  `fix(physics): stop water duplicating at column edges`. A squash merge
  uses the title as the commit subject on `main`, so the title has to
  stand on its own. Mark a breaking change with `!` in the title too.
- **Description**: fill in every section of
  `.github/pull_request_template.md`.
  - *What and why*: the problem and the approach taken, not a list of
    files.
  - *How it was checked*: the commands you ran and their results, and
    screenshots for anything visible.
  - *Checklist*: tick only what you actually did.

  Put any breaking change and anything the reviewer should look at first
  at the top, and link the issue with `Closes #N`.
- Open the pull request ready for review and turn on auto-merge
  (`gh pr merge --auto --squash`). It lands by itself, squashed under its
  title, once the two checks the `main` ruleset requires pass:
  `CI passed`, which stands for every CI job (on a pull request
  sanitizers and lint; on `main` also macOS and the release builds for
  Ubuntu and Alpine on x86_64 and arm64), and `Title and 1:1 test ratio`
  (from `pr.yml`). Open a draft only for work that is not meant to land
  yet. A macOS or release build that breaks on `main` gets a fix pull
  request at once: no nightly or release ships until it is green again.
- The ruleset merges only a branch that holds `main`'s newest commit, so
  bring a waiting pull request up to date ("Update branch", or rebase).
  Before review starts you may rebase your own branch on `main` and push
  with `--force-with-lease`. Once review has started, add commits instead
  of rewriting them.
- The maintainer can review a pull request while its checks run, and
  turns auto-merge off to hold one back. Never merge by hand or around
  the required checks.

### Commit messages

Every commit message follows
[Conventional Commits 1.0.0](https://www.conventionalcommits.org/en/v1.0.0/):

```
<type>[optional scope][!]: <description>

[optional body]

[optional footer(s)]
```

What the specification requires:

- The header is a type, an optional scope in parentheses, an optional
  `!`, then a colon, a space and the description.
- `feat` MUST be used for a commit that adds a feature, and `fix` for one
  that fixes a bug. Other types are allowed.
- A scope is a noun naming a section of the codebase, e.g. `fix(save):`.
- The body is optional, free-form, and starts one blank line after the
  description.
- Footers are optional and start one blank line after the body. Each is a
  token, then `: ` or ` #`, then a value (`Refs #42`,
  `Co-Authored-By: Name <email>`). Tokens use `-` in place of spaces; the
  only exception is `BREAKING CHANGE`.
- A breaking change is marked with `!` just before the colon, with a
  `BREAKING CHANGE: <description>` footer, or with both. The footer token
  must be uppercase. `BREAKING-CHANGE` means the same thing.

What this project adds on top:

- **Types**: `feat`, `fix`, `perf`, `refactor`, `test`, `docs`, `build`
  (CMake, dependencies, packaging), `ci` (`.github/workflows`), `style`
  (formatting only, no behaviour change), `chore` (anything else that
  touches no shipped code) and `revert`. Don't invent others.
- **Scopes** are optional. When you use one, make it the module's file
  name without the extension (`renderer`, `gpucaps`, `mesher`, `physics`,
  `thermo`, `health`, `save`, `settings`, `sound`, `worldgen`, `menu`,
  ...), or `shaders`, `tests`, `lint`, `agents`, `readme` or `docs` for
  those areas. Leave the scope out when a change spans several modules.
  The exception is `fix(security):`, for the fix of a vulnerability
  reported through `SECURITY.md`: it releases as soon as it reaches `main`
  (see Releases).
- **Description**: imperative mood, starting with a lower-case letter
  (names and identifiers such as `Vulkan` or `INV1` keep their case), no
  full stop, and the whole header within 72 columns
  (`fix(save): reject columns with negative heights`).
- **Body**: say what changed and why, wrapped at 72 columns.
- **Breaking changes**: mark anything that breaks users with `!` and a
  `BREAKING CHANGE:` footer. That includes a save or settings format old
  files can no longer be read from, a removed or renamed command-line
  option or settings key, and a raised minimum Vulkan version or
  dependency.
- One logical change per commit. If a header needs two types, split the
  commit.

Examples (illustrative, not real history):

```
feat(camera): add a --fov option for the field of view
```

```
fix(physics): stop water duplicating at column edges

The flow step read a neighbour's level after that neighbour had already
been updated this tick, so water was counted twice. Snapshot the levels
before the step.

Refs #57
```

```
feat(inventory)!: store item durability in the saved inventory

BREAKING CHANGE: the inventory tag changes from INV1 to INV2, and
inventories saved by older builds are no longer read.
```

### Releases

CI releases on its own; nobody tags by hand. Every Monday the scheduled
run checks `main`'s head, and once `CI passed` is green the `release` job
(`tools/release.sh`) bumps the calendar version (`YY.M.PATCH`) in
`project()` in `CMakeLists.txt`, writes the changelog entry at the top of
`CHANGELOG.md` from the Conventional Commits since the last tag, commits
`chore(release): <version> after green CI` onto `main` and tags it
`v<version>`. The packages (Ubuntu `.deb`s and Alpine tarballs, each
for x86_64 and arm64) are then built from that tag, attested
(`gh attestation verify <file> --repo vx9k/hemalith`) and published
as the GitHub release. A push to `main` releases at once only for
a `fix(security):` commit, or when the weekly release was missed. "Run
workflow" on the CI workflow releases by hand. Every green push to `main`
also publishes a `nightly-<date>-<commit>` prerelease and deletes the
older ones; its packages are versioned `<release>+git.<date>.<commit>`.
The repository publishes immutable releases: once published, a release's
tag and packages can't change, so `tools/release.sh` attaches the packages
to a draft and publishes it last. Every nightly has its own tag because a
tag an immutable release has used can never be used again.

So write commit headers for the changelog: `feat` lands under Added, `fix`
under Fixed, `perf` under Performance, the rest under Maintenance, and a
`BREAKING CHANGE:` footer's text is quoted under Breaking changes.
