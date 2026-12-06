#!/usr/bin/env bash
# Runs the game once per Vulkan tier with the validation layer on, and fails
# if any run crashes, draws no frame or logs a "vulkan:" message.
#
# Tiers: every HM_VK_API from 1.0 to 1.4, each with no feature turned off
# and with HM_VK_DISABLE=all, on each driver; with -p also lavapipe under
# the Khronos profiles layer, as Android's 2021, 2022 and 2025 baselines
# and the 1.0 minimum (versions, features, limits and extensions as those
# devices report them).
#
# Usage: tools/vk_matrix.sh [-b binary] [-o outdir] [-d drivers] [-f frames] [-p] [-q]
#   -b  the game (default: build/dev/hemalith)
#   -o  logs, screenshots and summary.md (default: build/vk-matrix)
#   -d  space-separated drivers (default: lavapipe and every GPU driver
#       installed): an ICD manifest path, picked with VK_DRIVER_FILES, or a
#       name such as intel, radeon or lvp, picked with
#       VK_LOADER_DRIVERS_SELECT=*name*
#   -f  frames per run (default: 120)
#   -p  add the profile runs (lavapipe only)
#   -q  quick: only 1.0, 1.2 and the newest, each with nothing off and all off
#
# Runs one at a time, 640x360 at render distance 4, without sound or saves.
# Without a display (or with HM_MATRIX_XVFB=1) each run goes through
# xvfb-run, with WAYLAND_DISPLAY unset so SDL picks X11; GPU drivers are
# then skipped, as Xvfb cannot present their images.
set -euo pipefail
src=$(cd "$(dirname "$0")/.." && pwd)
bin=$src/build/dev/hemalith
out=$src/build/vk-matrix
drivers=""
frames=120
profiles=0
quick=0
while getopts "b:o:d:f:pqh" opt; do
  case $opt in
  b) bin=$OPTARG ;;
  o) out=$OPTARG ;;
  d) drivers=$OPTARG ;;
  f) frames=$OPTARG ;;
  p) profiles=1 ;;
  q) quick=1 ;;
  *) sed -n '2,25p' "$0" | sed 's/^# \{0,1\}//'; exit 2 ;;
  esac
done
[ -x "$bin" ] || { echo "no game at $bin: build it first (cmake --build --preset dev)" >&2; exit 2; }
mkdir -p "$out"

icd_dirs="/usr/share/vulkan/icd.d /etc/vulkan/icd.d /usr/local/share/vulkan/icd.d"
# The manifest for a driver name, for the default list: this machine's
# architecture's where there is one per architecture (lvp_icd.x86_64.json,
# not lvp_icd.i686.json); nothing when it is not installed.
find_icd() {
  local d f any=""
  for d in $icd_dirs; do
    for f in "$d/$1"_icd*.json; do
      [ -f "$f" ] || continue
      case $f in *"$(uname -m)"*) echo "$f"; return 0 ;; esac
      case $f in *i686* | *i386* | *x86_64* | *aarch64* | *armv7*) ;; *) any=${any:-$f} ;; esac
    done
  done
  [ -n "$any" ] && echo "$any"
  return 0
}
if [ -z "$drivers" ]; then
  drivers=$(find_icd lvp)
  # Only drivers with a device here: Mesa installs every manifest.
  for name in intel radeon nouveau freedreno panfrost broadcom asahi; do
    f=$(find_icd "$name")
    [ -n "$f" ] || continue
    if command -v vulkaninfo >/dev/null; then
      VK_DRIVER_FILES=$f VK_ICD_FILENAMES=$f vulkaninfo --summary 2>/dev/null | grep -q deviceName || continue
    fi
    drivers="$drivers $f"
  done
fi
[ -n "${drivers// /}" ] || { echo "no Vulkan driver manifests found in $icd_dirs" >&2; exit 2; }
lavapipe=$(find_icd lvp)

wrap=()
if [ -n "${HM_MATRIX_XVFB:-}" ] || { [ -z "${DISPLAY:-}" ] && [ -z "${WAYLAND_DISPLAY:-}" ]; }; then
  command -v xvfb-run >/dev/null || { echo "no display and no xvfb-run" >&2; exit 2; }
  wrap=(env -u WAYLAND_DISPLAY xvfb-run -a)
fi

apis="1.0 1.1 1.2 1.3 1.4"
[ "$quick" = 1 ] && apis="1.0 1.2 1.4"
failed=0
summary=$out/summary.md
printf '| Run | Driver | HM_VK_API | HM_VK_DISABLE | Result | Messages | Renderer |\n|---|---|---|---|---|---|---|\n' >"$summary"

# run <tag> <driver> <api> <disable> [VAR=value ...]: one run, one summary row.
run() {
  local tag=$1 driver=$2 api=$3 disable=$4
  shift 4
  local sel=() log=$out/$tag.log shot=$out/$tag.png
  if [[ $driver == *.json ]]; then sel=(VK_DRIVER_FILES="$driver" VK_ICD_FILENAMES="$driver")
  else sel=(VK_LOADER_DRIVERS_SELECT="*$driver*"); fi
  rm -f "$shot"
  local code=0
  # NODEVICE_SELECT: Mesa's device-select layer calls 1.1 functions for a
  # 1.0 device itself, which validation then reports; the driver is
  # already chosen here.
  env "${sel[@]}" NODEVICE_SELECT=1 HM_VK_API="$api" HM_VK_DISABLE="$disable" "$@" \
    "${wrap[@]}" "$bin" --no-save --no-sound --seed 1337 --play --size 640x360 --radius 4 \
    --frames "$frames" --validate --screenshot "$shot" >"$log" 2>&1 || code=$?
  local msgs gpu result=ok
  msgs=$(grep -c 'vulkan:' "$log" || true)
  gpu=$(grep -o 'GPU: .*' "$log" | head -1 | sed 's/^GPU: //' || true)
  if [ "$code" != 0 ]; then result="exit $code"
  elif [ ! -s "$shot" ]; then result="no frame"
  elif [ "$msgs" != 0 ]; then result="messages"; fi
  [ "$result" = ok ] || failed=$((failed + 1))
  printf '| %s | %s | %s | %s | %s | %s | %s |\n' "$tag" "$(basename "$driver" .json)" "${api:-default}" \
    "${disable:-none}" "$result" "$msgs" "${gpu:-$(grep -m1 -o 'fatal.*' "$log" || echo '?')}" >>"$summary" || true
  printf '%-32s %-10s %s\n' "$tag" "$result" "${gpu:0:110}"
}

for driver in $drivers; do
  name=$(basename "$driver" .json)
  # Mesa's GPU drivers present only through DRI3, which Xvfb lacks.
  if [ ${#wrap[@]} -gt 0 ] && [[ $name != lvp* ]]; then
    echo "$name skipped: Xvfb has no DRI3, which GPU drivers need to present; run from a desktop session"
    printf '| %s | %s | | | skipped (Xvfb) | | |\n' "$name" "$name" >>"$summary"
    continue
  fi
  for api in $apis; do
    for disable in "" all; do
      run "$name-$api-${disable:-none}" "$driver" "$api" "$disable"
    done
  done
done

if [ "$profiles" = 1 ]; then
  [ -n "$lavapipe" ] || { echo "the profile runs need lavapipe" >&2; exit 2; }
  pdir=""
  for d in /usr/share/vulkan/config/VK_LAYER_KHRONOS_profiles /usr/local/share/vulkan/config/VK_LAYER_KHRONOS_profiles \
    "${VULKAN_SDK:-/nonexistent}/share/vulkan/config/VK_LAYER_KHRONOS_profiles"; do
    [ -d "$d" ] && { pdir=$d; break; }
  done
  [ -n "$pdir" ] || { echo "no VK_LAYER_KHRONOS_profiles profiles found (install the Khronos profiles layer)" >&2; exit 2; }
  # Validation above the profiles layer, so it checks the renderer against
  # the emulated device. Formats stay the driver's: the profiles leave out
  # vertex formats that every device must support, and the format
  # fallbacks (light4, shadow) are tested with HM_VK_DISABLE.
  layers=(VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation:VK_LAYER_KHRONOS_profiles
    VK_KHRONOS_PROFILES_PROFILE_DIRS="$pdir")
  full=SIMULATE_API_VERSION_BIT,SIMULATE_FEATURES_BIT,SIMULATE_PROPERTIES_BIT,SIMULATE_EXTENSIONS_BIT
  for p in VP_ANDROID_vulkan_profile_2021 VP_ANDROID_vulkan_profile_2022 VP_ANDROID_vulkan_profile_2025; do
    for disable in "" all; do
      run "${p#VP_}-${disable:-none}" "$lavapipe" "" "$disable" "${layers[@]}" \
        VK_KHRONOS_PROFILES_PROFILE_NAME="$p" VK_KHRONOS_PROFILES_SIMULATE_CAPABILITIES="$full"
    done
  done
  # The 1.0 minimum lists no extensions at all, not even the swapchain,
  # so it keeps the driver's.
  run "LUNARG_minimum_1_0" "$lavapipe" "" "" "${layers[@]}" \
    VK_KHRONOS_PROFILES_PROFILE_NAME=VP_LUNARG_minimum_requirements_1_0 \
    VK_KHRONOS_PROFILES_SIMULATE_CAPABILITIES=SIMULATE_API_VERSION_BIT,SIMULATE_FEATURES_BIT,SIMULATE_PROPERTIES_BIT
fi

echo
echo "$failed failed; logs, screenshots and $summary in $out"
[ "$failed" = 0 ]
