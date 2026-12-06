#!/usr/bin/env bash
# hemalith lint gate: a warnings-as-errors build (clang, lld), unit tests,
# clang-tidy, cppcheck, shader checks, the CI and release tools' tests,
# clang-format on the working-tree diff.
# Usage: [HM_FORMAT_BASE=<commit>] tools/lint.sh [build-root]   (default: ./build-lint)
#        HM_LINT_SKIP_TESTS=1 leaves out the unit tests, for CI, where the
#        sanitize job runs them under ASan and UBSan anyway.
# Needs: cmake, ninja, clang, lld, llvm, run-clang-tidy (from any clang-tidy
#        package), cppcheck 2.13+, glslc, glslangValidator (optional), git (for
#        the format step), python3 3.8+ with venv, and network the first time:
#        clang-format and clang-tidy themselves are installed from
#        tools/lint-requirements.txt (HM_LINT_SYSTEM_TOOLS=1 uses the system's).
set -euo pipefail
src=$(cd "$(dirname "$0")/.." && pwd)
out=${1:-$src/build-lint}
jobs=$(nproc 2>/dev/null || echo 4)
fail=0
step() { printf '\n== %s\n' "$*"; }

# clang-format and clang-tidy at the versions CI runs: releases format and
# warn differently (23 folds a long one-line function body that 21 wants on
# three lines), so a check passed here would fail there. They live in a venv
# under the build root, installed again when the pins change.
if [ -z "${HM_LINT_SYSTEM_TOOLS:-}" ]; then
  req="$src/tools/lint-requirements.txt"
  tools="$out/lint-tools"
  if ! cmp -s "$req" "$tools/requirements.txt"; then
    step "installing the pinned clang-format and clang-tidy"
    rm -rf "$tools"
    { python3 -m venv "$tools" &&
      "$tools/bin/pip" install -q --disable-pip-version-check --only-binary :all: --require-hashes -r "$req" &&
      cp "$req" "$tools/requirements.txt"; } ||
      { echo "cannot install them; HM_LINT_SYSTEM_TOOLS=1 runs the system's instead" >&2; exit 1; }
  fi
  export PATH="$tools/bin:$PATH"
fi

step "build (clang, -Werror)"
cmake -S "$src" -B "$out/clang" -G Ninja -DCMAKE_BUILD_TYPE=Debug -DHM_WERROR=ON >/dev/null
cmake --build "$out/clang" || fail=1
[ -n "${HM_LINT_SKIP_TESTS:-}" ] || "$out/clang/hm_tests" || fail=1

step "clang-tidy (config: .clang-tidy)"
tidy_log="$out/clang-tidy.log"
clang-tidy --version | grep -m1 version
run-clang-tidy -clang-tidy-binary "$(command -v clang-tidy)" -p "$out/clang" -j "$jobs" -quiet \
  "$src/(src|tests)/.*\\.c\$" >"$tidy_log" 2>&1 || true
if grep -E 'warning:|error:' "$tidy_log"; then fail=1; else echo "clean"; fi

step "cppcheck"
mkdir -p "$out/cppcheck"
# The project file also lists SDL3 and mimalloc when HM_DEPS=AUTO builds
# them from source; only the project's own files are checked. The file
# filter only selects sources, so findings in fetched headers (mimalloc.h's
# inline functions) are suppressed separately.
cppcheck --project="$out/clang/compile_commands.json" --enable=all --inconclusive --std=c11 \
  --file-filter="$src/src/*" --file-filter="$src/tests/*" --suppress='*:*/_deps/*' \
  --library=posix --inline-suppr --cppcheck-build-dir="$out/cppcheck" -j "$jobs" -q \
  --suppressions-list="$src/tools/cppcheck-suppressions.txt" --error-exitcode=1 \
  --template='{file}:{line}: {severity}: {message} [{id}]' || fail=1

step "shaders (glslc -Werror, SPIR-V 1.0 for Vulkan 1.0, spirv-val, cross-stage link)"
for s in block.vert block.frag entity.vert entity.frag line.vert line.frag ui.vert ui.frag star.vert star.frag sky.vert sky.frag post.vert post.frag bloom.frag \
  block_shadow.vert block_shadow.frag shadow.vert; do
  # The SPIR-V the build embeds: 1.0, which every Vulkan version loads.
  glslc -Werror -O --target-env=vulkan1.0 -I "$src/shaders" -o "$out/$s.spv" "$src/shaders/$s" || { fail=1; continue; }
  if command -v spirv-val >/dev/null; then spirv-val --target-env vulkan1.0 "$out/$s.spv" || fail=1; fi
done
if command -v glslangValidator >/dev/null; then
  for pair in "block.vert block.frag" "entity.vert entity.frag" "line.vert line.frag" "ui.vert ui.frag" "star.vert star.frag" "sky.vert sky.frag" "post.vert post.frag" "post.vert bloom.frag" "block_shadow.vert block_shadow.frag"; do
    (cd "$src/shaders" && glslangValidator -V --target-env vulkan1.0 -l $pair -o /dev/null >/dev/null) \
      || { echo "link failed: $pair"; fail=1; }
  done
fi

step "CI and release tools (tools/tests)"
python3 -m unittest discover -s "$src/tools/tests" || fail=1

base=${HM_FORMAT_BASE:-HEAD}   # in CI: the merge base with the main branch
step "clang-format (lines changed since $base only)"
if git -C "$src" rev-parse --git-dir >/dev/null 2>&1; then
  clang-format --version
  # Follows renames, so moving a file doesn't hold its old lines to the format.
  (cd "$src" && python3 tools/format_check.py --base "$base" --binary "$(command -v clang-format)") || fail=1
fi

exit $fail
