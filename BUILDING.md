# Building and running hemalith

This page covers what you need, how to compile the game on each platform
it supports, how to start it, and what to do when it won't start. For
the command-line options and the controls, see the [README](README.md).

## What you need

**A GPU with a Vulkan driver.** Vulkan 1.0 with no optional features
is enough; the game uses newer features only where the driver offers
them. That covers any desktop GPU from the last ten years, Intel and AMD
integrated graphics, Macs through MoltenVK, and ARM boards on young
open drivers. Only lavapipe and desktop drivers have been run below 1.2
so far, capped with `HM_VK_API`.
Without a GPU it runs on Mesa's software rasterizer, lavapipe, slowly
(see [No GPU](#no-gpu)). An older driver is refused at start-up with a
message saying so.

**A supported system:**

| System | Status |
|---|---|
| Ubuntu 26.04, x86-64 and arm64 | Supported, tested in CI on every change, `.deb` packages built |
| Alpine Linux, x86-64 and arm64 | Supported, tested in CI on every change, tarballs built |
| macOS on Apple Silicon | Supported through MoltenVK, built and unit-tested in CI on every change; not played on a real Mac yet |
| Other Linux (Debian, Arch, ...) | Builds from source; not tested in CI |
| 32-bit systems, Windows | Not supported |

On x86-64 the game needs an x86-64-v3 CPU (AVX2, FMA and BMI2: Intel
Haswell or AMD Excavator, 2013, or newer) and says so at start-up on an
older one. Every supported CPU then rounds multiply-adds the same way,
so the simulation replays exactly between x86-64 and arm64.

**To build it:**

- LLVM: clang 21 or newer, lld and LLVM's binutils (`llvm-ar` and
  friends), plus CMake 3.21 or newer and Ninja. gcc is not supported; see
  [Toolchain](#toolchain). clang's profile runtime (for PGO) and BOLT
  (`llvm-bolt`, 18 or newer) are optional and make release builds faster,
  and `ccache` is optional and makes `dev` rebuilds faster;
- the Vulkan headers and loader, and `glslc` (from shaderc) to compile
  the shaders;
- libsodium 1.0.18 or newer (multiplayer encryption);
- SDL3 3.4.20 (window, input, Vulkan surface and sound output),
  mimalloc 3.6, SQLite 3.37, ENet 1.3 and zlib-ng 2.0 (PNG
  screenshots) or newer.

You don't have to install the last five yourself: when a system copy is
missing or older than the build wants, the build downloads and compiles
a pinned release (SDL3 3.4.20, mimalloc 3.6.1, SQLite 3.53.4, ENet
1.3.18, zlib-ng 2.3.3). Debian and Ubuntu don't package
zlib-ng, so there it is always built. See [Dependencies](#dependencies)
to control that.

## Linux

### Ubuntu, Debian

```sh
sudo apt install clang lld llvm cmake ninja-build glslc libvulkan-dev \
                 libmimalloc-dev libsqlite3-dev libsodium-dev libenet-dev libminiupnpc-dev \
                 mesa-vulkan-drivers
v=$(clang --version | sed -n 's/.*clang version \([0-9]*\).*/\1/p')
sudo apt install bolt-$v libclang-rt-$v-dev   # optional: BOLT and PGO
cmake --preset native            # tuned for this machine
cmake --build --preset native
./build/native/hemalith
```

Most distributions still ship an SDL3 older than 3.4.20 and a mimalloc
older than 3.6, so the build downloads those. Compiling SDL3 needs the
X11, Wayland and audio development files (SDL builds only the back ends
whose headers it finds, and loads their libraries at run time):

```sh
sudo apt install libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev \
                 libxfixes-dev libwayland-dev libwayland-bin libxkbcommon-dev \
                 libdecor-0-dev libasound2-dev libpulse-dev libpipewire-0.3-dev libdbus-1-dev
```

### Alpine Linux

Alpine's SDL3 and mimalloc are older than the pinned releases, so the
build downloads them, which needs the X11, Wayland and audio headers. Alpine's clang links with
gcc's start-up files and `libgcc`, so `gcc` has to be installed too,
though nothing is compiled with it. Alpine has no BOLT, so release builds
get PGO only.

```sh
doas apk add clang22 lld22 llvm compiler-rt gcc musl-dev linux-headers cmake samurai pkgconf \
             shaderc vulkan-loader-dev vulkan-headers sqlite-dev libsodium-dev enet-dev \
             miniupnpc-dev zlib-ng-dev libx11-dev libxext-dev libxrandr-dev libxcursor-dev \
             libxi-dev libxfixes-dev wayland-dev libxkbcommon-dev libdecor-dev alsa-lib-dev \
             pulseaudio-dev pipewire-dev dbus-dev mesa-vulkan-swrast
cmake --preset native
cmake --build --preset native
./build/native/hemalith
```

Also install the Vulkan driver for your GPU: `mesa-vulkan-intel`,
`mesa-vulkan-ati` or `mesa-vulkan-nouveau`.

### Arch Linux, CachyOS, Manjaro

Arch packages are recent enough that nothing has to be downloaded:

```sh
sudo pacman -S --needed clang lld llvm cmake ninja shaderc vulkan-icd-loader \
                        vulkan-headers sdl3 mimalloc sqlite libsodium enet miniupnpc zlib-ng
cmake --preset native
cmake --build --preset native
./build/native/hemalith
```

Also install the Vulkan driver for your GPU: `vulkan-intel`,
`vulkan-radeon`, or NVIDIA's driver, which brings its own.

## macOS (Apple Silicon)

The renderer is written for Vulkan, which macOS doesn't have. MoltenVK
translates it to Metal, Apple's graphics API. Install the tools with
[Homebrew](https://brew.sh):

```sh
brew install cmake ninja libsodium mimalloc sdl3 vulkan-headers vulkan-loader molten-vk shaderc
cmake --preset macos -DCMAKE_PREFIX_PATH="$(brew --prefix)"
cmake --build --preset macos
./build/macos/hemalith
```

CI builds this and runs the unit tests on every change, and a failure
blocks the change, but nobody has played it on a Mac yet. If you try it, please report what happens,
working or not. A native Metal renderer is deferred;
[docs/design/metal.md](docs/design/metal.md) explains why.

## Build presets

`cmake --list-presets` lists them all. The ones you'll want:

| Preset | For |
|---|---|
| `native` | Playing: optimised for the CPU you build on |
| `release` | Packages: -O3, ThinLTO, PGO and BOLT, runs on any CPU of the architecture |
| `dev` | Working on the code: debug build, compiled through `ccache` when it is installed |
| `macos` | macOS with MoltenVK |
| `core` | Everything except the game itself; needs no Vulkan, SDL3 or audio |
| `asan` | AddressSanitizer and UBSan |
| `tsan` | ThreadSanitizer: data races between the worker, save and audio threads (`ctest --preset tsan` runs the unit tests) |
| `profile` | Profiling |
| `fuzz` | libFuzzer targets for the file decoders |
| `ci` | What CI builds: `release` with warnings as errors and system dependencies |

Options you can add when configuring, with `-D`:

- `HM_CPU=native|x86-64-v3` picks the CPU to tune for. Empty (the default)
  means x86-64-v3 on x86-64, the lowest x86 CPU the game supports.
- `HM_SOUND=OFF` builds without sound output (SDL3 then only opens the window).
- `HM_WERROR=ON` turns compiler warnings into errors.
- `HM_CCACHE=ON|OFF` compiles through `ccache` when it is installed.
  `dev` turns it on; `-DHM_CCACHE=OFF` turns it back off if the cache
  ever gets in the way (`ccache -C` empties it).
- `HM_PGO=AUTO|ON|OFF` compiles the game from a `--bench` profile
  (see [Toolchain](#toolchain)), in the same way as `HM_BOLT`.
- `HM_BOLT=AUTO|ON|OFF` optimises the game with BOLT after linking
  (see [Toolchain](#toolchain)). `release` and `native` use `AUTO`;
  `ON` makes a missing or unusable `llvm-bolt` an error.
- `HM_DISCORD_APP_ID=<digits>` builds in the Discord status the player
  can turn on in the settings, under the Discord application with that
  ID (discord.com/developers, "New Application"). Without it (the
  default) the setting is not offered and the game never contacts
  Discord. The status shows the application's Rich Presence art asset
  named `logo` when it has one.

## Toolchain

Every build uses LLVM: clang compiles, lld links, and `llvm-ar`,
`llvm-ranlib` and `llvm-strip` handle archives and packages
(`cmake/toolchains/llvm.cmake`). The build picks this toolchain itself,
with or without a preset. `-DCMAKE_C_COMPILER=clang-19` selects a
specific version, and the LLVM tools of the same version go with it. On
macOS, Xcode's clang is used with Apple's linker.

Release builds (`release`, `native`) compile the game with
**profile-guided optimisation** (PGO) where they can: Linux, building for
the same machine, with `llvm-profdata` and clang's profile runtime
(`libclang-rt-<version>-dev` on Debian and Ubuntu). The build compiles an
instrumented copy (`pgo/hemalith_pgogen`), runs it through `--bench`, and
compiles the game again from that profile, so the compiler knows which
calls and branches are hot. The mesher is compiled without the profile,
which made it slower (`cmake/Pgo.cmake` has the numbers).

They then run **BOLT** on the game where
it can: Linux on x86-64 or arm64, building for the same machine, with
`llvm-bolt` 18 or newer installed. The build instruments a copy of the
game, runs it through `--bench` (world generation, meshing, physics), and
rewrites the binary from that profile, so the hot code is laid out
together. All of this happens in one `cmake --build`, leaving one game
binary in the build folder; the training copies stay in `pgo/` and
`bolt/`, the un-optimised binary as `bolt/hemalith.prebolt` (compare
the two with `--bench`). Cross builds skip
both, since they can't run the binary to profile it, and 32-bit ARM skips
BOLT, which has no 32-bit ARM support.

## Dependencies

`HM_DEPS` decides where SDL3, mimalloc, SQLite, ENet, miniupnpc and zlib-ng come from:

- `AUTO` (the default) uses the system's copy when it is new enough and
  downloads the pinned release otherwise. On macOS it always builds the
  pinned SQLite: Apple's own libsqlite3 is a modified build that cannot
  read worlds the way the game needs.
- `SYSTEM` never downloads. It also accepts SDL3 3.2 and mimalloc 2.1,
  for distribution packages, and writes screenshots with the stock zlib (the same PNGs,
  two or three times slower) when zlib-ng is.
- `FETCH` always uses the pinned releases.

For a reproducible build, set `HM_MIMALLOC_SHA256`, `HM_SQLITE_SHA256`
and `HM_ENET_SHA256` (`HM_SDL3_SHA256` and `HM_ZLIBNG_SHA256` are set
already); see
[SECURITY.md](SECURITY.md#supply-chain). `HM_SQLITE_VERSION` and
`HM_SQLITE_YEAR` select a different pinned SQLite release.

**Offline:** point `FETCHCONTENT_SOURCE_DIR_MIMALLOC`, `..._SDL3`,
`..._SQLITE` and `..._ZLIBNG` at the `_deps/*-src` folders of an
earlier build, e.g.
`-DFETCHCONTENT_SOURCE_DIR_SDL3=$PWD/build/native/_deps/sdl3-src`.

## Packages

```sh
cmake --preset release && cmake --build --preset release
cd build/release && cpack
```

This makes a `.tar.gz` and, on Linux, a `.deb`.

## Running

```sh
./build/native/hemalith            # the title screen
./build/native/hemalith --play     # straight into a world
./build/native/hemalith --help     # every option
```

The world and settings are saved where your system keeps application
data; "Where files live" in the README has the exact paths. The
README also lists the controls and the command-line options.

### No GPU

Mesa's software rasterizer, lavapipe (`mesa-vulkan-drivers` on Debian,
`vulkan-swrast` on Arch), runs the game on the CPU. Select it with
`VK_ICD_FILENAMES`. On a machine without a display, wrap the command in
`xvfb-run` (`xvfb`, or `xorg-server-xvfb` on Arch):

```sh
xvfb-run -a env VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.x86_64.json \
  ./build/native/hemalith --frames 300 --screenshot shot.ppm --no-save --no-sound
```

## Tests

```sh
cmake --preset dev && cmake --build --preset dev
ctest --preset dev               # unit tests, benchmarks, and a render test when lavapipe and xvfb are installed
./build/dev/hm_tests             # just the unit tests, spread over the CPU's cores
tools/lint.sh                    # the lint checks CI runs (-Werror build, clang-tidy, cppcheck, clang-format)
```

## Troubleshooting

**`no Vulkan devices found` or `no Vulkan device can present to this window`.** Check the driver
with `vulkaninfo --summary` (from `vulkan-tools`). If it lists no GPU,
install your GPU's Vulkan driver, or use lavapipe as in
[No GPU](#no-gpu). With more than one GPU, `--gpu N` picks one.

**`SDL_Init failed`.** There is no display: run it from a desktop
session, or under `xvfb-run` (with `WAYLAND_DISPLAY` unset, so SDL
picks X11).

**Graphical glitches or crashes.** Run with `--validate` (needs the
Khronos validation layers: `vulkan-validationlayers` on Debian,
`vulkan-validation-layers` on Arch) and include the `[warn] vulkan:`
lines when you report it. `HM_VK_DISABLE=all` turns off every optional
Vulkan feature, and `HM_VK_API=1.0` caps the API version. If either one
fixes the problem, say so in the report: it narrows the bug down to one
feature.

**No sound.** The game prints a warning and continues without audio
when it can't open a sound device. `--no-sound` skips audio entirely.
