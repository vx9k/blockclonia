# Third-party libraries.
#
# Vulkan (headers, loader, glslc) always comes from the system or the Vulkan
# SDK. SDL3, mimalloc and SQLite come from, depending on HM_DEPS:
#   AUTO    the system (or vcpkg/Conan/Homebrew via CMAKE_PREFIX_PATH or a
#           toolchain file) if a usable version is found, else the pinned
#           release below, downloaded and built as part of this project
#   SYSTEM  the system only; never touches the network (distro packaging)
#   FETCH   always the pinned release (macOS builds, portable Linux
#           tarballs, reproducible CI)
#
# libsodium always comes from the system, like Vulkan: it builds with
# autotools, and every platform the game runs on packages it.
#
# Provides the interface targets hm::mimalloc, hm::sqlite, hm::enet,
# hm::upnp, hm::zlibng, hm::sodium and hm::sdl3.

include(FetchContent)

# Pinned releases. To pin by content as well, set the *_SHA256 variables to
# the archive's hash (sha256sum of the downloaded tarball).
set(HM_MIMALLOC_VERSION 3.6.1 CACHE STRING "mimalloc release used when fetching")
set(HM_MIMALLOC_SHA256 "2672e6a99d4579fb4bb32d9de0d63aa424ce600d31fbfaf06eb74d940d2e07a6"
    CACHE STRING "Optional SHA256 of the mimalloc archive")
set(HM_SDL3_VERSION 3.4.20 CACHE STRING "SDL3 release used when fetching")
set(HM_SDL3_SHA256 "f3bb06f55bed9557227a700af2ea62e49497ebdf58037732a731a5fb3ef8581f"
    CACHE STRING "SHA256 of the SDL3 archive")
# sqlite.org files each release under the year it came out in and publishes
# SHA3-256 hashes; this SHA256 is of the zip whose SHA3-256 matched.
set(HM_SQLITE_VERSION 3.53.4 CACHE STRING "SQLite release used when fetching")
set(HM_SQLITE_YEAR 2026 CACHE STRING "Year directory of that release on sqlite.org")
set(HM_SQLITE_SHA256 "1e71ddf93849c6a6ecf58b827c0692073d2dd7ee40196158068f7b29f422e87d"
    CACHE STRING "SHA256 of the SQLite amalgamation zip")
set(HM_ENET_VERSION 1.3.18 CACHE STRING "ENet release used when fetching")
set(HM_ENET_SHA256 "28603c895f9ed24a846478180ee72c7376b39b4bb1287b73877e5eae7d96b0dd"
    CACHE STRING "SHA256 of the ENet archive")
set(HM_MINIUPNPC_VERSION 2_3_3 CACHE STRING "miniupnpc release (tag suffix) used when fetching")
set(HM_MINIUPNPC_SHA256 "8cf2c833b3e76fc4893ff29c2a376e3394962449e5970e373c0a91421724d222"
    CACHE STRING "SHA256 of the miniupnp archive")
set(HM_ZLIBNG_VERSION 2.3.3 CACHE STRING "zlib-ng release used when fetching")
set(HM_ZLIBNG_SHA256 "f9c65aa9c852eb8255b636fd9f07ce1c406f061ec19a2e7d508b318ca0c907d1"
    CACHE STRING "SHA256 of the zlib-ng archive")

if(POLICY CMP0135) # CMake 3.24+: extracted files get the extraction time
  cmake_policy(SET CMP0135 NEW)
endif()

if(NOT HM_DEPS MATCHES "^(AUTO|SYSTEM|FETCH)$")
  message(FATAL_ERROR "HM_DEPS must be AUTO, SYSTEM or FETCH (got '${HM_DEPS}')")
endif()

function(_hm_hash_arg out sha)
  if(sha)
    set(${out} URL_HASH SHA256=${sha} PARENT_SCOPE)
  else()
    set(${out} "" PARENT_SCOPE)
  endif()
endfunction()

# ---------------------------------------------------------------- mimalloc
# How the override of malloc (for SDL3, the Vulkan loader and the driver)
# works per platform:
#   Linux/BSD  shared libmimalloc (system package) or static with MI_OVERRIDE:
#              either way the process's malloc symbol resolves to mimalloc,
#              including in drivers the Vulkan loader dlopen()s later.
#   macOS      static build registers mimalloc as the default malloc zone
#              (expected from mimalloc's docs; not yet tested here).
#   Android    no override is possible (bionic); explicit mi_* only.
# Where there is no override, VkAllocationCallbacks (HM_VK_ALLOC=1) and
# SDL_SetMemoryFunctions are the way to reach third-party code.
add_library(hm_mimalloc INTERFACE)
add_library(hm::mimalloc ALIAS hm_mimalloc)

# The game targets mimalloc 3.x (the pinned release). AUTO only takes a
# system copy at least as new as HM_MIMALLOC_MIN_AUTO and otherwise builds
# the pinned release. 3.6 fixes the rollback of failed huge allocations and
# stops over-allocating naturally aligned blocks (mem_alloc_aligned). SYSTEM still accepts 2.1+ so distributions that ship
# an older mimalloc can package the game: mem.c needs mi_option_arena_reserve
# and mi_option_arena_eager_commit, which appeared in 2.1.0 and remain in 3.x.
set(HM_MIMALLOC_MIN_AUTO 3.6 CACHE STRING "Oldest system mimalloc HM_DEPS=AUTO will use")
if(HM_DEPS STREQUAL "AUTO")
  # The minimum goes in the call: CMake loads a package's targets only when
  # its version file accepts it, so a rejected system copy leaves no
  # imported mimalloc targets behind to collide with the ones the fetched
  # release defines. mimalloc's version file also rejects other major
  # versions, which then build the pinned release too.
  find_package(mimalloc ${HM_MIMALLOC_MIN_AUTO} CONFIG QUIET)
  if(NOT mimalloc_FOUND AND mimalloc_CONSIDERED_VERSIONS)
    list(REMOVE_DUPLICATES mimalloc_CONSIDERED_VERSIONS)
    list(JOIN mimalloc_CONSIDERED_VERSIONS ", " _mi_seen)
    message(STATUS "hemalith: system mimalloc ${_mi_seen} is not "
                   "${HM_MIMALLOC_MIN_AUTO}+; building ${HM_MIMALLOC_VERSION} instead")
  endif()
elseif(HM_DEPS STREQUAL "SYSTEM")
  # No version in the call: mimalloc's version file rejects any other major
  # version. Checked by hand instead; SYSTEM never fetches, so nothing can
  # collide with the targets this loads.
  find_package(mimalloc CONFIG QUIET)
  if(mimalloc_FOUND AND mimalloc_VERSION VERSION_LESS 2.1)
    message(STATUS "hemalith: system mimalloc ${mimalloc_VERSION} is too old (need 2.1+)")
    set(mimalloc_FOUND FALSE)
  endif()
endif()

if(mimalloc_FOUND AND (TARGET mimalloc OR TARGET mimalloc-static))
  if(TARGET mimalloc AND NOT ANDROID)
    target_link_libraries(hm_mimalloc INTERFACE mimalloc)        # shared: overrides malloc
  else()
    target_link_libraries(hm_mimalloc INTERFACE mimalloc-static)
  endif()
  message(STATUS "hemalith: mimalloc ${mimalloc_VERSION} (system)")
elseif(HM_DEPS STREQUAL "SYSTEM")
  message(FATAL_ERROR "mimalloc 2.1+ not found and HM_DEPS=SYSTEM. Install it "
                      "(Debian/Ubuntu: libmimalloc-dev) or use HM_DEPS=AUTO.")
else()
  # Variables set inside a function only reach the subproject added from it;
  # CMP0077 makes them override mimalloc's option() defaults, and CMP0126
  # its set(... CACHE) ones (MI_SECURE).
  function(_hm_fetch_mimalloc)
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
    set(CMAKE_POLICY_DEFAULT_CMP0126 NEW)
    set(MI_BUILD_TESTS OFF)
    set(MI_BUILD_OBJECT OFF)
    # Newer mimalloc releases can add -march=armv8.1-a (LSE atomics) on
    # arm64, which faults on ARMv8.0 cores the arm64 packages still run on
    # (Cortex-A72, Graviton 1). HM_CPU decides.
    set(MI_OPT_ARCH OFF)
    # Guard pages around mimalloc's own metadata, so a heap overflow from a
    # malformed world file or packet can't quietly rewrite the allocator's
    # state. Free lists stay unencoded, which is what keeps the cost near
    # 1% (none measurable in --bench); ON would encode them too.
    set(MI_SECURE MINIMAL)
    if(ANDROID)
      set(MI_BUILD_SHARED OFF)
      set(MI_BUILD_STATIC ON)
      set(MI_OVERRIDE OFF)
    else()
      set(MI_BUILD_SHARED OFF)
      set(MI_BUILD_STATIC ON)
      set(MI_OVERRIDE ON)
    endif()
    _hm_hash_arg(hash "${HM_MIMALLOC_SHA256}")
    FetchContent_Declare(mimalloc
      URL https://github.com/microsoft/mimalloc/archive/refs/tags/v${HM_MIMALLOC_VERSION}.tar.gz
      ${hash})
    FetchContent_MakeAvailable(mimalloc)
  endfunction()
  _hm_fetch_mimalloc()
  target_link_libraries(hm_mimalloc INTERFACE mimalloc-static)
  message(STATUS "hemalith: mimalloc ${HM_MIMALLOC_VERSION} (built from source)")
endif()

# ---------------------------------------------------------------- SQLite
# World saves (save_db.c), so the core needs it, game or not. 3.37 is the
# oldest release with STRICT tables, which world format 2 uses, after
# SQLITE_OPEN_NOFOLLOW and trusted_schema (3.31), which opening shared
# world files safely relies on; Debian bookworm has 3.40.
set(HM_SQLITE_MIN 3.37 CACHE STRING "Oldest system SQLite used")
add_library(hm_sqlite INTERFACE)
add_library(hm::sqlite ALIAS hm_sqlite)
set(HM_SQLITE_SYSTEM OFF)
# macOS's own libsqlite3 is Apple's modified build: its read-only
# connections fail where stock SQLite's work (save_db_peek), so AUTO builds
# the pinned release there.
if(HM_DEPS STREQUAL "SYSTEM" OR (HM_DEPS STREQUAL "AUTO" AND NOT APPLE))
  find_package(SQLite3 ${HM_SQLITE_MIN} QUIET)
endif()
if(SQLite3_FOUND)
  if(TARGET SQLite3::SQLite3) # CMake 4.1+
    target_link_libraries(hm_sqlite INTERFACE SQLite3::SQLite3)
  else()
    target_link_libraries(hm_sqlite INTERFACE SQLite::SQLite3)
  endif()
  set(HM_SQLITE_SYSTEM ON)
  message(STATUS "hemalith: SQLite ${SQLite3_VERSION} (system)")
elseif(HM_DEPS STREQUAL "SYSTEM")
  message(FATAL_ERROR "SQLite ${HM_SQLITE_MIN}+ not found and HM_DEPS=SYSTEM. Install it "
                      "(Debian/Ubuntu: libsqlite3-dev) or use HM_DEPS=AUTO.")
else()
  # The amalgamation: one C file, built here without the game's warnings.
  string(REPLACE "." ";" _sq_v "${HM_SQLITE_VERSION}")
  list(GET _sq_v 0 _sq_major)
  list(GET _sq_v 1 _sq_minor)
  list(GET _sq_v 2 _sq_patch)
  math(EXPR _sq_id "${_sq_major} * 1000000 + ${_sq_minor} * 10000 + ${_sq_patch} * 100")
  _hm_hash_arg(hash "${HM_SQLITE_SHA256}")
  FetchContent_Declare(sqlite
    URL https://www.sqlite.org/${HM_SQLITE_YEAR}/sqlite-amalgamation-${_sq_id}.zip
    ${hash}
    SOURCE_SUBDIR no-cmake-project)
  FetchContent_MakeAvailable(sqlite)
  add_library(hm_sqlite_impl STATIC "${sqlite_SOURCE_DIR}/sqlite3.c")
  target_include_directories(hm_sqlite_impl SYSTEM PUBLIC "${sqlite_SOURCE_DIR}")
  # Nothing the game does needs extension loading, double-quoted strings,
  # shared cache or allocation statistics; leaving them out shrinks what a
  # crafted world file can reach.
  target_compile_definitions(hm_sqlite_impl PRIVATE SQLITE_OMIT_LOAD_EXTENSION SQLITE_DQS=0
                             SQLITE_OMIT_SHARED_CACHE SQLITE_OMIT_DEPRECATED SQLITE_DEFAULT_MEMSTATUS=0)
  target_compile_options(hm_sqlite_impl PRIVATE -w)
  target_link_libraries(hm_sqlite_impl PUBLIC Threads::Threads m)
  target_link_libraries(hm_sqlite INTERFACE hm_sqlite_impl)
  message(STATUS "hemalith: SQLite ${HM_SQLITE_VERSION} (built from source)")
endif()

# ---------------------------------------------------------------- libsodium
# Multiplayer encryption (netcrypto.c): X25519 key exchange and
# ChaCha20-Poly1305. 1.0.18 (Debian bookworm, Ubuntu 24.04) has all of it.
add_library(hm_sodium INTERFACE)
add_library(hm::sodium ALIAS hm_sodium)
find_path(HM_SODIUM_INCLUDE_DIR sodium.h)
find_library(HM_SODIUM_LIBRARY NAMES sodium libsodium)
if(NOT HM_SODIUM_INCLUDE_DIR OR NOT HM_SODIUM_LIBRARY)
  message(FATAL_ERROR "libsodium not found. Install it (Debian/Ubuntu: libsodium-dev, "
                      "Homebrew: libsodium, Arch: libsodium).")
endif()
target_include_directories(hm_sodium SYSTEM INTERFACE "${HM_SODIUM_INCLUDE_DIR}")
target_link_libraries(hm_sodium INTERFACE "${HM_SODIUM_LIBRARY}")
message(STATUS "hemalith: libsodium ${HM_SODIUM_LIBRARY} (system)")

# ---------------------------------------------------------------- ENet
# Multiplayer transport (net.c): reliable and unreliable messages over
# UDP. The API has been stable through the whole 1.3 series.
add_library(hm_enet INTERFACE)
add_library(hm::enet ALIAS hm_enet)
if(NOT HM_DEPS STREQUAL "FETCH")
  find_path(HM_ENET_INCLUDE_DIR enet/enet.h)
  find_library(HM_ENET_LIBRARY NAMES enet)
endif()
if(HM_ENET_INCLUDE_DIR AND HM_ENET_LIBRARY)
  target_include_directories(hm_enet SYSTEM INTERFACE "${HM_ENET_INCLUDE_DIR}")
  target_link_libraries(hm_enet INTERFACE "${HM_ENET_LIBRARY}")
  message(STATUS "hemalith: ENet ${HM_ENET_LIBRARY} (system)")
elseif(HM_DEPS STREQUAL "SYSTEM")
  message(FATAL_ERROR "ENet not found and HM_DEPS=SYSTEM. Install it "
                      "(Debian/Ubuntu: libenet-dev) or use HM_DEPS=AUTO.")
else()
  # Built here from its sources rather than through its CMakeLists, whose
  # install rules would end up in the game's packages. Every platform the
  # game builds on is POSIX with the functions its configure step probes.
  _hm_hash_arg(hash "${HM_ENET_SHA256}")
  FetchContent_Declare(enet
    URL https://github.com/lsalzman/enet/archive/refs/tags/v${HM_ENET_VERSION}.tar.gz
    ${hash}
    SOURCE_SUBDIR no-cmake-project)
  FetchContent_MakeAvailable(enet)
  set(_enet_src callbacks.c compress.c host.c list.c packet.c peer.c protocol.c unix.c)
  list(TRANSFORM _enet_src PREPEND "${enet_SOURCE_DIR}/")
  add_library(hm_enet_impl STATIC ${_enet_src})
  target_include_directories(hm_enet_impl SYSTEM PUBLIC "${enet_SOURCE_DIR}/include")
  target_compile_definitions(hm_enet_impl PRIVATE HAS_FCNTL=1 HAS_POLL=1 HAS_GETADDRINFO=1
                             HAS_GETNAMEINFO=1 HAS_INET_PTON=1 HAS_INET_NTOP=1
                             HAS_MSGHDR_FLAGS=1 HAS_SOCKLEN_T=1)
  target_compile_options(hm_enet_impl PRIVATE -w)
  target_link_libraries(hm_enet INTERFACE hm_enet_impl)
  message(STATUS "hemalith: ENet ${HM_ENET_VERSION} (built from source)")
endif()

# ---------------------------------------------------------------- zlib-ng
# Deflate for PNG screenshots (png.c), through zlib-ng's own zng_ API, so
# it never clashes with a zlib something else links; the API has been
# stable since 2.0. Arch and Fedora package it, Debian and Ubuntu do not,
# so AUTO builds the pinned release there. SYSTEM, which never downloads,
# falls back to the stock zlib instead: the same PNGs, two or three times
# slower to write. HM_ZLIBNG tells png.c which one it has.
add_library(hm_zlibng INTERFACE)
add_library(hm::zlibng ALIAS hm_zlibng)
if(NOT HM_DEPS STREQUAL "FETCH")
  find_path(HM_ZLIBNG_INCLUDE_DIR zlib-ng.h)
  find_library(HM_ZLIBNG_LIBRARY NAMES z-ng)
endif()
if(HM_ZLIBNG_INCLUDE_DIR AND HM_ZLIBNG_LIBRARY)
  target_include_directories(hm_zlibng SYSTEM INTERFACE "${HM_ZLIBNG_INCLUDE_DIR}")
  target_link_libraries(hm_zlibng INTERFACE "${HM_ZLIBNG_LIBRARY}")
  target_compile_definitions(hm_zlibng INTERFACE HM_ZLIBNG=1)
  message(STATUS "hemalith: zlib-ng ${HM_ZLIBNG_LIBRARY} (system)")
elseif(HM_DEPS STREQUAL "SYSTEM")
  find_package(ZLIB REQUIRED)
  target_link_libraries(hm_zlibng INTERFACE ZLIB::ZLIB)
  message(STATUS "hemalith: zlib ${ZLIB_VERSION_STRING} (system; no zlib-ng found)")
else()
  # Static, without its tests or install rules (which would end up in the
  # game's packages). Its SIMD paths are chosen at run time, so the arm64
  # packages stay safe on any ARM core.
  function(_hm_fetch_zlibng)
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
    set(BUILD_SHARED_LIBS OFF)
    set(BUILD_TESTING OFF)
    set(ZLIB_COMPAT OFF)
    set(WITH_GZFILEOP OFF)
    set(WITH_NATIVE_INSTRUCTIONS OFF)
    set(SKIP_INSTALL_ALL ON)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    _hm_hash_arg(hash "${HM_ZLIBNG_SHA256}")
    FetchContent_Declare(zlibng
      URL https://github.com/zlib-ng/zlib-ng/archive/refs/tags/${HM_ZLIBNG_VERSION}.tar.gz
      ${hash})
    FetchContent_MakeAvailable(zlibng)
  endfunction()
  _hm_fetch_zlibng()
  target_link_libraries(hm_zlibng INTERFACE zlib-ng)
  target_compile_definitions(hm_zlibng INTERFACE HM_ZLIBNG=1)
  message(STATUS "hemalith: zlib-ng ${HM_ZLIBNG_VERSION} (built from source)")
endif()

# ---------------------------------------------------------------- miniupnpc
# Opening the host's port on the home router with UPnP (upnp.c). The
# 2.x API; upnp.c covers the change to UPNP_GetValidIGD in API 18.
add_library(hm_upnp INTERFACE)
add_library(hm::upnp ALIAS hm_upnp)
if(NOT HM_DEPS STREQUAL "FETCH")
  find_path(HM_UPNP_INCLUDE_DIR miniupnpc.h PATH_SUFFIXES miniupnpc)
  find_library(HM_UPNP_LIBRARY NAMES miniupnpc)
endif()
if(HM_UPNP_INCLUDE_DIR AND HM_UPNP_LIBRARY)
  target_include_directories(hm_upnp SYSTEM INTERFACE "${HM_UPNP_INCLUDE_DIR}")
  target_link_libraries(hm_upnp INTERFACE "${HM_UPNP_LIBRARY}")
  message(STATUS "hemalith: miniupnpc ${HM_UPNP_LIBRARY} (system)")
elseif(HM_DEPS STREQUAL "SYSTEM")
  message(FATAL_ERROR "miniupnpc not found and HM_DEPS=SYSTEM. Install it "
                      "(Debian/Ubuntu: libminiupnpc-dev) or use HM_DEPS=AUTO.")
else()
  # Built from its sources, as ENet is, with the version header its own
  # build would generate.
  _hm_hash_arg(hash "${HM_MINIUPNPC_SHA256}")
  FetchContent_Declare(miniupnp
    URL https://github.com/miniupnp/miniupnp/archive/refs/tags/miniupnpc_${HM_MINIUPNPC_VERSION}.tar.gz
    ${hash}
    SOURCE_SUBDIR no-cmake-project)
  FetchContent_MakeAvailable(miniupnp)
  set(_upnp_dir "${miniupnp_SOURCE_DIR}/miniupnpc")
  set(_upnp_src igd_desc_parse.c miniupnpc.c minixml.c minisoap.c minissdpc.c miniwget.c upnpcommands.c
                upnpdev.c upnpreplyparse.c upnperrors.c connecthostport.c portlistingparse.c receivedata.c
                addr_is_reserved.c)
  list(TRANSFORM _upnp_src PREPEND "${_upnp_dir}/src/")
  string(REPLACE "_" "." _upnp_ver "${HM_MINIUPNPC_VERSION}")
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/miniupnpc_gen/miniupnpcstrings.h"
       "#ifndef MINIUPNPCSTRINGS_H_INCLUDED\n#define MINIUPNPCSTRINGS_H_INCLUDED\n"
       "#define OS_STRING \"${CMAKE_SYSTEM_NAME}\"\n#define MINIUPNPC_VERSION_STRING \"${_upnp_ver}\"\n"
       "#define UPNP_VERSION_MAJOR 1\n#define UPNP_VERSION_MINOR 1\n#define UPNP_VERSION_STRING \"UPnP/1.1\"\n#endif\n")
  add_library(hm_upnp_impl STATIC ${_upnp_src})
  target_include_directories(hm_upnp_impl SYSTEM PUBLIC "${_upnp_dir}/include")
  target_include_directories(hm_upnp_impl PRIVATE "${_upnp_dir}/src" "${CMAKE_CURRENT_BINARY_DIR}/miniupnpc_gen")
  target_compile_definitions(hm_upnp_impl PUBLIC MINIUPNP_STATICLIB
                             PRIVATE MINIUPNPC_SET_SOCKET_TIMEOUT MINIUPNPC_GET_SRC_ADDR _BSD_SOURCE _DEFAULT_SOURCE)
  if(APPLE)
    target_compile_definitions(hm_upnp_impl PRIVATE _DARWIN_C_SOURCE)
  elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_definitions(hm_upnp_impl PRIVATE _XOPEN_SOURCE=600)
  endif()
  target_compile_options(hm_upnp_impl PRIVATE -w)
  target_link_libraries(hm_upnp INTERFACE hm_upnp_impl)
  message(STATUS "hemalith: miniupnpc ${_upnp_ver} (built from source)")
endif()

# ---------------------------------------------------------------- SDL3
# The window, input, Vulkan surface and audio output. Only core SDL3: the
# renderer stays plain Vulkan (no SDL_GPU), the game mixes every sound
# itself (no SDL3_mixer) and multiplayer is ENet + libsodium (no
# SDL3_net). Provides hm::sdl3.
#
# AUTO wants the pinned 3.4.20 (its Wayland, X11 and Android input and
# surface fixes); SYSTEM accepts 3.2+, where every call the game makes
# exists, so distributions can package against their own SDL3.
if(HM_BUILD_GAME)
  add_library(hm_sdl3 INTERFACE)
  add_library(hm::sdl3 ALIAS hm_sdl3)
  set(HM_SDL3_MIN_AUTO 3.4.20 CACHE STRING "Oldest system SDL3 HM_DEPS=AUTO will use")
  if(HM_DEPS STREQUAL "AUTO")
    # The minimum goes in the call so a system SDL3 that is too old never
    # defines the imported SDL3:: targets the fetched release also creates.
    find_package(SDL3 ${HM_SDL3_MIN_AUTO} CONFIG QUIET COMPONENTS SDL3)
    if(NOT SDL3_FOUND AND SDL3_CONSIDERED_VERSIONS)
      list(REMOVE_DUPLICATES SDL3_CONSIDERED_VERSIONS)
      list(JOIN SDL3_CONSIDERED_VERSIONS ", " _sdl_seen)
      message(STATUS "hemalith: system SDL3 ${_sdl_seen} is older than "
                     "${HM_SDL3_MIN_AUTO}; building ${HM_SDL3_VERSION} instead")
    endif()
  elseif(HM_DEPS STREQUAL "SYSTEM")
    find_package(SDL3 3.2 CONFIG QUIET COMPONENTS SDL3)
  endif()

  if(SDL3_FOUND)
    target_link_libraries(hm_sdl3 INTERFACE SDL3::SDL3)
    message(STATUS "hemalith: SDL3 ${SDL3_VERSION} (system)")
  elseif(HM_DEPS STREQUAL "SYSTEM")
    message(FATAL_ERROR "SDL3 3.2+ not found and HM_DEPS=SYSTEM. Install it "
                        "(Debian/Ubuntu: libsdl3-dev) or use HM_DEPS=AUTO.")
  else()
    # Static, with what the game doesn't use left out. On Linux SDL picks
    # Wayland or X11 at run time and loads their libraries (and the audio
    # server's) with dlopen, so the build needs their headers only.
    function(_hm_fetch_sdl3)
      set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
      set(SDL_SHARED OFF)
      set(SDL_STATIC ON)
      set(SDL_TEST_LIBRARY OFF)
      set(SDL_TESTS OFF)
      set(SDL_EXAMPLES OFF)
      set(SDL_INSTALL OFF)
      set(SDL_GPU OFF)
      set(SDL_RENDER OFF)
      set(SDL_CAMERA OFF)
      set(SDL_OPENGL OFF)
      set(SDL_OPENGLES OFF)
      set(SDL_VULKAN ON)
      # SDL refuses to configure when any X11 extension it wants has no
      # headers. These four serve nothing the game does (XScreenSaver's
      # suspend call, where SDL falls back to D-Bus and resetting the
      # timer; shaped windows; synthetic input; double-buffered message
      # boxes), so builds don't need libxss, libxtst and the rest.
      set(SDL_X11_XSCRNSAVER OFF)
      set(SDL_X11_XSHAPE OFF)
      set(SDL_X11_XTEST OFF)
      set(SDL_X11_XDBE OFF)
      _hm_hash_arg(hash "${HM_SDL3_SHA256}")
      FetchContent_Declare(SDL3
        URL https://github.com/libsdl-org/SDL/releases/download/release-${HM_SDL3_VERSION}/SDL3-${HM_SDL3_VERSION}.tar.gz
        ${hash})
      FetchContent_MakeAvailable(SDL3)
    endfunction()
    _hm_fetch_sdl3()
    target_link_libraries(hm_sdl3 INTERFACE SDL3::SDL3-static)
    message(STATUS "hemalith: SDL3 ${HM_SDL3_VERSION} (built from source)")
  endif()
endif()
set(HM_SOUND_ENABLED OFF)
if(HM_BUILD_GAME AND HM_SOUND)
  set(HM_SOUND_ENABLED ON)
endif()
