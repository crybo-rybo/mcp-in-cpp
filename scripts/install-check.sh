#!/usr/bin/env bash
# Verifies downstream packaging and the standalone calculator quickstart:
#   1. Installs a built preset (or build directory) into an isolated prefix.
#   2. Builds and runs tests/install against that prefix.
#   3. Verifies SameMinorVersion compatibility (0.6 accepts 0.6.0 and rejects
#      0.5.0; 0.5 rejects 0.6.0) inside CMake probes.
#   4. Builds and tests examples/calculator against the isolated prefix via
#      find_package (disconnected) and against this checkout via FetchContent.
#
# Usage:
#   scripts/install-check.sh release                 # pre-release CI path
#   scripts/install-check.sh --release-pin           # post-publish tag check
#   scripts/install-check.sh release --release-pin   # both
#
# Environment:
#   INSTALL_CHECK_DIR          Parent directory for a unique mktemp -d work
#                              directory (default: <repo>/build).
#   CMAKE_BUILD_PARALLEL_LEVEL Optional parallel build limit for cmake --build.
source "$(dirname "$0")/common.sh"

preset=""
run_release_pin=0

while [[ $# -gt 0 ]]; do
  case "$1" in
    --release-pin)
      run_release_pin=1
      shift
      ;;
    --help|-h)
      sed -n '2,19p' "$0"
      exit 0
      ;;
    -*)
      echo "unknown option: $1" >&2
      exit 2
      ;;
    *)
      if [[ -n "$preset" ]]; then
        echo "unexpected argument: $1" >&2
        exit 2
      fi
      preset=$1
      shift
      ;;
  esac
done

if [[ -z "$preset" && "$run_release_pin" -eq 0 ]]; then
  echo "usage: scripts/install-check.sh <preset|build-dir> [--release-pin]" >&2
  exit 2
fi

base="${INSTALL_CHECK_DIR:-$root/build}"
mkdir -p "$base"
base="$(cd "$base" && pwd)"
work="$(mktemp -d "$base/install-check.XXXXXX")"
trap 'rm -rf "$work"' EXIT

empty_root="$work/empty-root"
mkdir -p "$empty_root"

isolated_find_flags=(
  -DCMAKE_FIND_PACKAGE_NO_PACKAGE_REGISTRY=ON
  -DCMAKE_FIND_PACKAGE_NO_SYSTEM_PACKAGE_REGISTRY=ON
  -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=ONLY
)

run_probe() {
  local name=$1
  local prefix=$2
  local requested=$3
  local expected=$4
  local expect_found=$5
  local check_deps=${6:-OFF}
  cmake -S tests/install/version_probe -B "$work/probe-$name" -G Ninja \
    -DCMAKE_PREFIX_PATH="$prefix" \
    -DCMAKE_FIND_ROOT_PATH="$prefix" \
    -DMCP_REQUESTED_VERSION="$requested" \
    -DMCP_EXPECTED_VERSION="$expected" \
    -DMCP_EXPECTED_PREFIX="$prefix" \
    -DMCP_EXPECT_FOUND="$expect_found" \
    -DMCP_CHECK_DEPENDENCIES="$check_deps" \
    "${isolated_find_flags[@]}"
}

check_version_compatibility() {
  local prefix=$1
  run_probe accept-06 "$prefix" 0.6 0.6.0 ON ON
  run_probe reject-05 "$prefix" 0.5 0.6.0 OFF OFF

  local prev_prefix="$work/prefix-05"
  local prev_dir="$prev_prefix/lib/cmake/mcp-in-cpp"
  mkdir -p "$prev_dir"
  printf 'set(mcp-in-cpp_FOUND TRUE)\n' >"$prev_dir/mcp-in-cppConfig.cmake"
  cat >"$work/write-prev-version.cmake" <<EOF
include(CMakePackageConfigHelpers)
write_basic_package_version_file(
  "${prev_dir}/mcp-in-cppConfigVersion.cmake"
  VERSION "0.5.0"
  COMPATIBILITY SameMinorVersion
)
EOF
  cmake -P "$work/write-prev-version.cmake"

  run_probe prev-accept-05 "$prev_prefix" 0.5 0.5.0 ON OFF
  run_probe prev-reject-06 "$prev_prefix" 0.6 0.5.0 OFF OFF
}

if [[ -n "$preset" ]]; then
  build_dir="$preset"
  [[ -d "$build_dir" ]] || build_dir="build/$preset"

  prefix="$work/prefix"
  cmake --install "$build_dir" --prefix "$prefix"

  # 1. Verify SameMinorVersion compatibility and installed dependencies.
  check_version_compatibility "$prefix"

  # 2. Build and run the minimal installed-package consumer.
  cmake -S tests/install -B "$work/consumer" -G Ninja \
    -DCMAKE_PREFIX_PATH="$prefix" \
    -DCMAKE_FIND_ROOT_PATH="$prefix" \
    "${isolated_find_flags[@]}"
  cmake --build "$work/consumer"
  "$work/consumer/consumer"

  # 3. Exercise examples/calculator against the isolated installed package.
  cmake -S examples/calculator -B "$work/starter-installed" -G Ninja \
    -DCMAKE_PREFIX_PATH="$prefix" \
    -DCMAKE_FIND_ROOT_PATH="$prefix" \
    -DCMAKE_REQUIRE_FIND_PACKAGE_mcp-in-cpp=ON \
    -DFETCHCONTENT_FULLY_DISCONNECTED=ON \
    "${isolated_find_flags[@]}"
  cmake --build "$work/starter-installed"
  ctest --test-dir "$work/starter-installed" --output-on-failure --no-tests=error -V

  # 4. Exercise examples/calculator against this checkout via FetchContent.
  cmake -S examples/calculator -B "$work/starter-checkout" -G Ninja \
    -DFETCHCONTENT_SOURCE_DIR_MCP-IN-CPP="$root" \
    -DCMAKE_FIND_ROOT_PATH="$empty_root" \
    "${isolated_find_flags[@]}"
  cache_vars="$(cmake -LA -N "$work/starter-checkout")"
  grep -Fxq "FETCHCONTENT_SOURCE_DIR_MCP-IN-CPP:PATH=$root" <<<"$cache_vars"
  grep -Fxq "MCP_BUILD_TESTS:BOOL=OFF" <<<"$cache_vars"
  grep -Fxq "SCHEMACPP_BUILD_TESTS:BOOL=OFF" <<<"$cache_vars"
  if grep -Eq "^HTTPLIB_" <<<"$cache_vars"; then
    echo "starter-checkout unexpectedly pulled in cpp-httplib" >&2
    exit 1
  fi
  cmake --build "$work/starter-checkout"
  ctest --test-dir "$work/starter-checkout" --output-on-failure --no-tests=error -V
fi

if [[ "$run_release_pin" -eq 1 ]]; then
  cmake -S examples/calculator -B "$work/starter-release" -G Ninja \
    -DFETCHCONTENT_TRY_FIND_PACKAGE_MODE=NEVER \
    -DCMAKE_FIND_ROOT_PATH="$empty_root" \
    "${isolated_find_flags[@]}"
  cache_vars="$(cmake -LA -N "$work/starter-release")"
  grep -Fxq "MCP_BUILD_TESTS:BOOL=OFF" <<<"$cache_vars"
  if grep -Eq "^HTTPLIB_" <<<"$cache_vars"; then
    echo "starter-release unexpectedly pulled in cpp-httplib" >&2
    exit 1
  fi
  cmake --build "$work/starter-release"
  ctest --test-dir "$work/starter-release" --output-on-failure --no-tests=error -V
fi
