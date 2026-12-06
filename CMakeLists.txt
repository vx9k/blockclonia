# blockclonia build. CMake 3.21+ with Ninja is the reference setup; see
# CMakePresets.json for the supported configurations (`cmake --list-presets`).
cmake_minimum_required(VERSION 3.21...3.31)
# Every build uses LLVM (cmake/toolchains/llvm.cmake): clang, lld, llvm-ar.
if(NOT CMAKE_TOOLCHAIN_FILE)
  set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_SOURCE_DIR}/cmake/toolchains/llvm.cmake")
endif()
project(blockclonia
  VERSION 0.1.0
  DESCRIPTION "Minecraft-style voxel sandbox for low-end hardware (C11, Vulkan 1.2)"
  LANGUAGES C)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

# clang 21 is Ubuntu 26.04's, the oldest toolchain CI builds with (Alpine has
# 22, Xcode reports AppleClang and is not checked here).
if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang")
  message(FATAL_ERROR "blockclonia builds with clang (LLVM), not ${CMAKE_C_COMPILER_ID}; see BUILDING.md")
endif()
if(CMAKE_C_COMPILER_ID STREQUAL "Clang" AND CMAKE_C_COMPILER_VERSION VERSION_LESS 21)
  message(FATAL_ERROR "clang ${CMAKE_C_COMPILER_VERSION} is too old: blockclonia needs clang 21 or newer")
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON) # glibc feature macros (clock_gettime, mkdir)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

get_property(MC_MULTI_CONFIG GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(NOT MC_MULTI_CONFIG AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# ---------------------------------------------------------------- options
option(MC_BUILD_GAME  "Build the game (needs Vulkan headers/loader, SDL3 and glslc)" ON)
option(MC_SOUND       "Sound output through SDL3 audio (off: silent build)" ON)
option(MC_BUILD_TESTS "Build unit tests" ON)
option(MC_BUILD_FUZZ  "Build libFuzzer targets" OFF)
option(MC_VK_MIMALLOC "Compile mimalloc-backed VkAllocationCallbacks (enabled at run time with MC_VK_ALLOC=1)" ON)
set(MC_SANITIZE OFF CACHE STRING "Sanitizers: OFF, address (ASan + LSan + UBSan) or thread (TSan)")
set_property(CACHE MC_SANITIZE PROPERTY STRINGS OFF address thread)
if(MC_SANITIZE AND NOT MC_SANITIZE MATCHES "^(address|thread)$")
  message(FATAL_ERROR "MC_SANITIZE is '${MC_SANITIZE}': use OFF, address or thread")
endif()
option(MC_LTO         "Link-time optimisation in Release/MinSizeRel builds" ON)
option(MC_WERROR      "Treat compiler and shader warnings as errors (CI)" OFF)
option(MC_NATIVE      "Deprecated alias for MC_CPU=native" OFF)
option(MC_CCACHE      "Compile through ccache when it is installed (the dev preset turns it on)" OFF)
# Rebuilds after a branch switch or a header touch are mostly recompiling
# what was compiled before; ccache hands those back. Only the dev preset
# uses it: the release builds' PGO and BOLT steps want clean, reproducible
# compiles, and CI starts with an empty cache anyway.
if(MC_CCACHE)
  find_program(MC_CCACHE_PROGRAM ccache)
  if(MC_CCACHE_PROGRAM)
    set(CMAKE_C_COMPILER_LAUNCHER "${MC_CCACHE_PROGRAM}")
    set(CMAKE_CXX_COMPILER_LAUNCHER "${MC_CCACHE_PROGRAM}")
  else()
    message(STATUS "ccache not found: compiling without it")
  endif()
endif()
set(MC_CPU "" CACHE STRING
  "CPU to optimise for: empty = x86-64-v3 on x86-64 and the compiler default on arm64, native, x86-64-v3")
set_property(CACHE MC_CPU PROPERTY STRINGS "" native x86-64-v3)
set(MC_DISCORD_APP_ID "" CACHE STRING
  "Discord application ID for the status the player can turn on (empty: no Discord status)")
if(NOT MC_DISCORD_APP_ID MATCHES "^[0-9]*$")
  message(FATAL_ERROR "MC_DISCORD_APP_ID must be digits only, got '${MC_DISCORD_APP_ID}'")
endif()
set(MC_DEPS AUTO CACHE STRING
  "Where SDL3 and mimalloc come from: AUTO (system, else pinned download), SYSTEM, FETCH")
set_property(CACHE MC_DEPS PROPERTY STRINGS AUTO SYSTEM FETCH)
set(MC_BOLT OFF CACHE STRING
  "Optimise the game's layout with LLVM BOLT, trained on --bench: OFF, ON, or AUTO (where it can run)")
set_property(CACHE MC_BOLT PROPERTY STRINGS OFF ON AUTO)
set(MC_PGO OFF CACHE STRING
  "Profile-guided optimisation of the game, trained on --bench: OFF, ON, or AUTO (where it can run)")
set_property(CACHE MC_PGO PROPERTY STRINGS OFF ON AUTO)

# ---------------------------------------------------------------- CPU flags
# Applied with add_compile_options so fetched dependencies (mimalloc, SDL3)
# get the same -mcpu as the game.
if(MC_NATIVE)
  set(MC_CPU native)
endif()
set(MC_ARM64 OFF)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)")
  set(MC_ARM64 ON)
endif()

set(MC_CPU_FLAGS "")
if(MC_CPU STREQUAL "" AND NOT MC_ARM64)
  # x86-64-v3 (AVX2, FMA, BMI2: Haswell, 2013, and Excavator on) is the
  # floor, so every build fuses multiply-adds the same way arm64 does and
  # physics replays exactly between them.
  set(MC_CPU_FLAGS -march=x86-64-v3 -mtune=generic)
elseif(MC_CPU STREQUAL "")
elseif(MC_CPU STREQUAL "native")
  if(MC_ARM64)
    set(MC_CPU_FLAGS -mcpu=native)
  else()
    set(MC_CPU_FLAGS -march=native)
  endif()
elseif(MC_CPU STREQUAL "x86-64-v3")
  set(MC_CPU_FLAGS -march=${MC_CPU} -mtune=generic)
else()
  message(FATAL_ERROR "Unknown MC_CPU '${MC_CPU}'")
endif()
if(MC_CPU_FLAGS)
  message(STATUS "blockclonia: CPU flags ${MC_CPU_FLAGS}")
  add_compile_options(${MC_CPU_FLAGS})
  add_link_options(${MC_CPU_FLAGS}) # LTO code generation happens at link time
endif()

# ---------------------------------------------------------------- code generation
# The game never reads errno after a maths call, so sqrtf, floorf and lrintf
# can become single instructions (and loops calling them can vectorise).
# Results don't change: those operations are exact or correctly rounded.
add_compile_options(-fno-math-errno)
if(NOT APPLE)
  # One section per function lets lld drop unused code and fold identical
  # functions (safe mode: only those whose address is never compared).
  # -fno-plt with -z now binds libc, SDL and Vulkan loader calls at load time:
  # one indirect jump fewer per call, and the tables become read-only.
  add_compile_options(-ffunction-sections -fdata-sections -fno-plt)
  add_link_options(LINKER:--gc-sections LINKER:--icf=safe LINKER:-z,now LINKER:-z,relro)
endif()

# ---------------------------------------------------------------- dependencies
find_package(Threads REQUIRED)
if(MC_BUILD_GAME)
  find_package(Vulkan REQUIRED)
endif()
include(Dependencies) # mc::mimalloc, mc::sqlite, and mc::sdl3 when MC_BUILD_GAME

# ---------------------------------------------------------------- LTO
# Set after the dependencies so only our own targets are affected, and for
# every one of them: a test linking the LTO-built core must use LTO too.
if(MC_LTO)
  include(CheckIPOSupported)
  check_ipo_supported(RESULT MC_IPO_OK OUTPUT _ipo_msg LANGUAGES C)
  if(MC_IPO_OK)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_MINSIZEREL ON)
  else()
    message(STATUS "blockclonia: LTO not available (${_ipo_msg})")
  endif()
endif()

# ---------------------------------------------------------------- warnings
# Linked privately to our own targets, so fetched SDL3 and mimalloc never
# see these flags. The gcc/clang set is in cmake/warnings.cmake.
add_library(mc_warnings INTERFACE)
include(warnings)
target_compile_options(mc_warnings INTERFACE ${MC_WARNINGS})

# ---------------------------------------------------------------- core
# Everything that does not touch Vulkan or a window: the tests and the
# fuzzer link this alone.
set(MC_CORE_SOURCES
  src/core/bench.c
  src/core/cli.c
  src/world/block.c
  src/render/bloom.c
  src/game/camera.c
  src/ui/debug.c
  src/net/discord.c
  src/render/blood.c
  src/render/fx.c
  src/render/gpucaps.c
  src/render/gpupool.c
  src/health/health.c
  src/health/health_tags.c
  src/health/medbag.c
  src/health/circulation.c
  src/health/conduction.c
  src/health/autonomic.c
  src/ui/hud.c
  src/health/thoughts.c
  src/game/interact.c
  src/game/inventory.c
  src/ui/invui.c
  src/game/item.c
  src/game/mob.c
  src/game/limp.c
  src/game/npc.c
  src/game/options.c
  src/render/mobskin.c
  src/game/combat.c
  src/sim/atmos.c
  src/sim/ballistics.c
  src/core/jobs.c
  src/world/light.c
  src/render/lightfx.c
  src/render/lamps.c
  src/render/shadow.c
  src/core/log.c
  src/core/mem.c
  src/ui/menu.c
  src/render/mesher.c
  src/net/net.c
  src/net/mp.c
  src/net/netcrypto.c
  src/net/netkeys.c
  src/core/noise.c
  src/core/os.c
  src/core/paths.c
  src/sim/fluid.c
  src/sim/physics.c
  src/sim/posture.c
  src/sim/skeleton.c
  src/sim/ragdoll.c
  src/sim/muscle.c
  src/sim/muscle_data.c
  src/core/png.c
  src/game/recoil.c
  src/game/impair.c
  src/game/gamemode.c
  src/save/save.c
  src/save/save_batch.c
  src/save/save_db.c
  src/save/world_state.c
  src/save/settings.c
  src/render/sky.c
  src/audio/ambi.c
  src/audio/ambi_decode.c
  src/audio/hrtf.c
  src/audio/loudness.c
  src/audio/audition.c
  src/audio/sound.c
  src/audio/sound_synth.c
  src/health/survival.c
  src/core/sysinfo.c
  src/render/texgen.c
  src/render/treetex.c
  src/world/trees.c
  src/sim/thermo.c
  src/render/torch_model.c
  src/render/itemmodel.c
  src/ui/ui.c
  src/net/upnp.c
  src/render/viewmodel.c
  src/render/avatar.c
  src/render/muscle_view.c
  src/world/world.c
  src/world/worldgen.c
  src/net/wire.c
  src/net/tagged.c
  src/save/worlds.c
  src/save/backups.c
)

# ASan cannot see mi_* allocations, and the static mimalloc's malloc
# override crashes ASan's own start-up, so sanitizer and fuzz builds
# allocate through libc.
set(MC_MEM_LIBC OFF)
if(MC_SANITIZE OR MC_BUILD_FUZZ)
  set(MC_MEM_LIBC ON)
endif()

function(mc_add_core name)
  add_library(${name} STATIC ${MC_CORE_SOURCES})
  # Headers sit beside their sources, one folder per subsystem; includes name
  # the header alone ("world.h"), so every folder is on the path.
  target_include_directories(${name} PUBLIC src/core src/world src/sim src/health src/render src/audio src/ui src/net
                                            src/save src/game)
  target_link_libraries(${name} PUBLIC Threads::Threads mc::sqlite mc::sodium mc::enet mc::upnp mc::zlibng PRIVATE mc_warnings)
  # Physics and health replay exactly, so multiply-adds fuse only where the
  # source writes a * b + c as one expression, decided before optimisation:
  # every supported CPU (arm64, x86-64-v3) then fuses the same ones.
  target_compile_options(${name} PUBLIC -ffp-contract=on)
  if(MC_MEM_LIBC)
    target_compile_definitions(${name} PUBLIC MC_MEM_LIBC)
  else()
    target_link_libraries(${name} PUBLIC mc::mimalloc)
  endif()
  target_link_libraries(${name} PUBLIC m)
endfunction()

# --version reports these; only options.c rebuilds when they change.
set_source_files_properties(src/game/options.c PROPERTIES COMPILE_DEFINITIONS
  "MC_VERSION=\"${PROJECT_VERSION}\";MC_BUILD_TYPE=\"$<IF:$<CONFIG:>,unknown build,$<CONFIG>>\"")

mc_add_core(mccore)

if(MC_SANITIZE STREQUAL "address")
  # -fno-sanitize-recover: a UBSan finding fails the test instead of
  # printing a line nobody reads.
  # Beyond UBSan's default set: a float division by zero, where an inf or
  # NaN starts that would otherwise surface far downstream in physics or
  # health; out-of-bounds indexing of local arrays; and integer truncation
  # the code didn't spell out as a cast.
  set(_san -fsanitize=address,undefined,float-divide-by-zero,local-bounds,implicit-integer-truncation
           -fno-sanitize-recover=undefined,float-divide-by-zero,local-bounds,implicit-integer-truncation)
  set(_san -fsanitize=address,undefined -fno-sanitize-recover=undefined)
elseif(MC_SANITIZE STREQUAL "thread")
  # Data races between the job workers, the save writer and the audio
  # thread's command ring, which ASan can't see. It can't share a build
  # with ASan.
  set(_san -fsanitize=thread)
endif()
if(MC_SANITIZE)
  target_compile_options(mccore PUBLIC ${_san} -fno-omit-frame-pointer)
  target_link_options(mccore PUBLIC ${_san})
endif()

# ---------------------------------------------------------------- game
if(MC_BUILD_GAME)
  if(MC_SOUND_ENABLED)
    add_executable(blockclonia src/game/main.c src/render/renderer.c src/audio/audio_device.c)
  else()
    add_executable(blockclonia src/game/main.c src/render/renderer.c src/audio/audio_null.c)
  endif()
  target_link_libraries(blockclonia PRIVATE mccore Vulkan::Vulkan mc::sdl3 mc_warnings)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # musl (Alpine) gives threads it didn't size a 128 KB stack, and takes a
    # bigger default only from the program's PT_GNU_STACK header. Mesa starts
    # its shader-compiler threads that way, and LLVM's AArch64 backend
    # overflowed 128 KB compiling lavapipe's first pipeline. glibc sizes such
    # threads from RLIMIT_STACK (8 MB) and ignores this header.
    target_link_options(blockclonia PRIVATE LINKER:-z,stack-size=8388608)
  endif()
  target_compile_definitions(blockclonia PRIVATE MC_DISCORD_APP_ID="${MC_DISCORD_APP_ID}")
  if(MC_VK_MIMALLOC AND NOT MC_MEM_LIBC)
    # renderer.c's VkAllocationCallbacks; libc builds (sanitizer, fuzz) lack the aligned mem_* calls.
    target_compile_definitions(blockclonia PRIVATE MC_VK_MIMALLOC)
  endif()

  include(Shaders)
  mc_compile_shaders(blockclonia
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/shaders
    SOURCES block.vert block.frag entity.vert entity.frag line.vert line.frag ui.vert ui.frag post.vert post.frag star.vert
            star.frag sky.vert sky.frag bloom.frag block_shadow.vert block_shadow.frag shadow.vert)

  # PGO compiles the game from a profile; BOLT then lays out the result.
  include(Pgo)
  mc_pgo(mccore blockclonia)
  include(Bolt)
  mc_bolt(blockclonia)
endif()

# ---------------------------------------------------------------- tests
if(MC_BUILD_TESTS)
  enable_testing()
  add_executable(mc_tests tests/test_main.c tests/test_runner.c tests/test_util.c tests/test_thermo.c tests/test_health2.c
                          tests/test_bodies.c tests/test_visual.c tests/test_sound.c tests/test_ambi.c tests/test_audition.c tests/test_gpucaps.c tests/test_light.c tests/test_itemmodel.c
                          tests/test_lightfx.c tests/test_bloom.c
                          tests/test_health_debug.c tests/test_thoughts.c tests/test_drugs.c tests/test_faint.c tests/test_fear.c tests/test_conscious.c tests/test_impair.c tests/test_dark.c tests/test_lamps.c tests/test_shadow.c tests/test_mobmodel.c tests/test_avatar.c tests/test_defib.c tests/test_cpr.c tests/test_death.c tests/test_paths.c tests/test_blood.c tests/test_posture.c tests/test_npc.c tests/test_skeleton.c tests/test_ragdoll.c tests/test_limp.c tests/test_muscle.c tests/test_muscle_view.c
                          tests/test_save_db.c tests/test_worlds.c tests/test_backups.c tests/test_hud.c tests/test_cardio.c tests/test_circulation.c tests/test_conduction.c tests/test_autonomic.c
                          tests/test_discord.c tests/test_netcrypto.c tests/test_wire.c tests/test_tagged.c tests/test_save_body.c tests/test_save_writer.c tests/test_net.c tests/test_mp.c
                          tests/test_worldgen.c tests/test_noise.c tests/test_trees.c tests/test_treetex.c tests/test_edge.c tests/test_tools.c tests/test_materials.c
                          tests/test_strata.c tests/test_fluid.c tests/test_liquids.c
                          tests/test_combat.c tests/test_ballistics.c tests/test_muzzle.c tests/test_recoil.c tests/test_gamemode.c tests/test_invui.c
                          tests/test_plants.c
                          tests/test_body_risks.c tests/test_png.c tests/test_options.c tests/test_cli.c)
  target_link_libraries(mc_tests PRIVATE mccore mc_warnings)
  if(MC_SANITIZE STREQUAL "thread")
    target_compile_definitions(mc_tests PRIVATE MC_TEST_SLOWDOWN=5.0)
  endif()
  add_test(NAME unit COMMAND mc_tests)
  # Under qemu user emulation (cross builds) and the sanitizers the suite
  # runs several times slower than a plain build. A plain build takes 70 to
  # 90 s on GitHub's shared macOS runners and over 120 s on a slow one, so
  # it gets room to grow.
  if(CMAKE_CROSSCOMPILING_EMULATOR)
    set(_mc_unit_timeout 600)
  elseif(MC_SANITIZE STREQUAL "thread")
    # TSan slows the health and physics suites 5 to 15 times, more than
    # ASan; on GitHub's runners the unit run already takes about 355 s.
    set(_mc_unit_timeout 900)
  elseif(MC_SANITIZE)
    set(_mc_unit_timeout 360)
  else()
    set(_mc_unit_timeout 300)
  endif()
  set_tests_properties(unit PROPERTIES LABELS headless TIMEOUT ${_mc_unit_timeout})

  if(MC_BUILD_GAME)
    add_test(NAME bench COMMAND blockclonia --bench)
    set_tests_properties(bench PROPERTIES LABELS headless TIMEOUT 300)

    # A real frame loop on Mesa's software Vulkan driver under Xvfb, with the
    # validation layer: catches renderer regressions on machines without a GPU.
    find_program(MC_XVFB_RUN xvfb-run)
    # Debian names the ICD file per architecture (lvp_icd.aarch64.json).
    find_file(MC_LVP_ICD NAMES lvp_icd.json lvp_icd.${CMAKE_SYSTEM_PROCESSOR}.json
      PATHS /usr/share/vulkan/icd.d /etc/vulkan/icd.d NO_DEFAULT_PATH)
    if(MC_XVFB_RUN AND MC_LVP_ICD AND NOT CMAKE_CROSSCOMPILING)
      add_test(NAME render_smoke
        COMMAND ${MC_XVFB_RUN} -a $<TARGET_FILE:blockclonia>
                --frames 120 --radius 4 --size 640x360 --seed 42 --no-save --validate)
      set_tests_properties(render_smoke PROPERTIES
        LABELS render TIMEOUT 120
        ENVIRONMENT "VK_ICD_FILENAMES=${MC_LVP_ICD}"
        FAIL_REGULAR_EXPRESSION "\\[(error|fatal)\\]|\\[warn\\] vulkan:|validation requested but")
      if(MC_SANITIZE STREQUAL "address")
        # The loader would unload the driver at vkDestroyInstance, and
        # LeakSanitizer then counts what the driver's own data still held.
        set_property(TEST render_smoke APPEND PROPERTY ENVIRONMENT
          "LSAN_OPTIONS=fast_unwind_on_malloc=0:suppressions=${CMAKE_CURRENT_SOURCE_DIR}/tools/lsan-suppressions.txt"
          "VK_LOADER_DISABLE_DYNAMIC_LIBRARY_UNLOADING=1")
      endif()
    endif()
  endif()
endif()

if(MC_BUILD_FUZZ)
  # libFuzzer only learns from code compiled with coverage hooks, so the core
  # is built a second time with -fsanitize=fuzzer-no-link.
  mc_add_core(mccore_fuzz)
  target_compile_options(mccore_fuzz PUBLIC -fsanitize=fuzzer-no-link,address,undefined)
  add_executable(fuzz_save tests/fuzz_save.c)
  target_link_libraries(fuzz_save PRIVATE mccore_fuzz)
  target_link_options(fuzz_save PRIVATE -fsanitize=fuzzer,address,undefined)
  add_executable(fuzz_net tests/fuzz_net.c)
  target_link_libraries(fuzz_net PRIVATE mccore_fuzz)
  target_link_options(fuzz_net PRIVATE -fsanitize=fuzzer,address,undefined)
  add_executable(fuzz_save_db tests/fuzz_save_db.c)
  target_link_libraries(fuzz_save_db PRIVATE mccore_fuzz)
  target_link_options(fuzz_save_db PRIVATE -fsanitize=fuzzer,address,undefined)
  add_executable(fuzz_files tests/fuzz_files.c)
  target_link_libraries(fuzz_files PRIVATE mccore_fuzz)
  target_link_options(fuzz_files PRIVATE -fsanitize=fuzzer,address,undefined)
endif()

# ---------------------------------------------------------------- install / package
if(MC_BUILD_GAME)
  include(Packaging)
endif()
