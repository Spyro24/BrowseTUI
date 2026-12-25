#!/bin/sh
# Build helper for btui.
#   tools/build.sh          configure + build ./build (browser and tests)
#   tools/build.sh --fast   quick dev build: browser only, no test targets,
#                           Debug (-O0), in ./build-fast -- skips compiling
#                           the unit tests, the html5lib runner and test deps
#   tools/build.sh --asan   configure + build the sanitizer tree ./build-asan
#   tools/build.sh --test   after building, run ctest in the selected tree
#   tools/build.sh --clean  delete the selected build tree first
set -eu
cd "$(dirname "$0")/.."

mode=normal
run_tests=0
clean=0
for arg in "$@"; do
  case "$arg" in
    --fast) mode=fast ;;
    --asan) mode=asan ;;
    --test) run_tests=1 ;;
    --clean) clean=1 ;;
    -h|--help) sed -n '2,8p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "build.sh: unknown option: $arg (try --help)" >&2; exit 2 ;;
  esac
done

case "$mode" in
  fast) dir=build-fast; type=Debug; tests=OFF ;;
  asan) dir=build-asan; type=RelWithDebInfo; tests=ON ;;
  *)    dir=build;      type=RelWithDebInfo; tests=ON ;;
esac
[ "$clean" = 1 ] && rm -rf "$dir"

configure() {
  if [ -f "$dir/CMakeCache.txt" ]; then
    cmake -S . -B "$dir" "$@"
  else
    cmake -S . -B "$dir" -G Ninja "$@"
  fi
}

if [ "$mode" = fast ]; then
  configure -DCMAKE_BUILD_TYPE="$type" -DBTUI_BUILD_TESTS="$tests" -DBUILD_TESTING=OFF
  cmake --build "$dir" --target btui
  echo "built $dir/btui (fast build: no tests)"
  exit 0
fi

san=OFF; [ "$mode" = asan ] && san=ON
configure -DCMAKE_BUILD_TYPE="$type" -DBTUI_SANITIZE="$san" -DBTUI_BUILD_TESTS="$tests" -DBUILD_TESTING=ON
cmake --build "$dir"
if [ "$run_tests" = 1 ]; then
  ctest --test-dir "$dir" --output-on-failure
else
  tag=""; [ "$mode" = asan ] && tag=" --asan"
  echo "built $dir/btui (run tests with: tools/build.sh$tag --test)"
fi
