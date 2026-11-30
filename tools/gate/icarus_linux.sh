#!/bin/bash
# icarus_linux.sh plain|asan|thread [apart]: the Icarus lane's Linux step (tools/gate/icarus_remote.py; mend M-024), in WSL, from the
# clone it proves: check.yml's linux-unit and linux-sanitizers jobs, the engine's unit tests and the game's. `apart` leaves the timing
# tests out of the run: they are run alone afterwards, by
# icarus_linux.sh timing SET...: the timing tests from the builds those sets left, with nothing else running (mend M-037).
# The build folders are kept between runs. Exit 0 passed; 1 a build or a test failed (the line `FAILED <step>`); 2 this machine could
# not run it.
set -u
export NEBULA_LLVM=/opt/nebula/llvm
export PATH=/root/.cargo/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
tree=$(cd "$(dirname "$0")/../.." && pwd)
work=/root/build
# The tests that judge a thread's processor time against the clock: other work on the machine moves their figures.
timing_tests='^galaxy_(perf_hint|work_cpu)_tests$'
usage() { echo "icarus_linux.sh plain|asan|thread [apart] | timing SET..."; exit 2; }
mode=${1:-}
apart=
if [ "$mode" = timing ]; then
    shift
    sets=("$@")
else
    case ${2:-} in ""|apart) apart=${2:-} ;; *) usage ;; esac
    sets=("$mode")
fi
[ ${#sets[@]} -gt 0 ] || usage
for name in "${sets[@]}"; do
    case $name in plain|asan|thread) ;; *) usage ;; esac
done
[ -x "$NEBULA_LLVM/bin/clang" ] && command -v cmake ninja ctest > /dev/null || { echo "the toolchain is not there"; exit 2; }
mkdir -p "$work" && cd "$tree" || exit 2
set_up() { # plain|asan|thread: its sanitizers, its limit for one test and its options for a test run
    set_name=$1
    case $set_name in
    plain) san= ; limit=600 ;;
    asan) san=address,undefined ; limit=1200 ;;
    thread) san=thread ; limit=1200 ;;
    esac
    unset ASAN_OPTIONS UBSAN_OPTIONS TSAN_OPTIONS
    if [ -n "$san" ]; then
        export ASAN_OPTIONS=detect_leaks=1:abort_on_error=1:strict_string_checks=1
        export UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1
        export TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1
    fi
}
step() { # name, command...
    local name=$1
    shift
    echo "STEP $name"
    "$@" || { echo "FAILED $set_name-$name"; exit 1; }
}
if [ "$mode" = timing ]; then
    for name in "${sets[@]}"; do
        set_up "$name"
        step timing-ctest ctest --test-dir "$work/$set_name-unit" -R "$timing_tests" --output-on-failure --timeout $limit --no-tests=error
    done
    echo "PASSED timing"
    exit 0
fi
set_up "$mode"
toolchain="-DCMAKE_TOOLCHAIN_FILE=$tree/platform/linux/llvm-toolchain.cmake"
unit_flags=()
game_flags=()
if [ -n "$san" ]; then
    flags="-fsanitize=$san -fno-omit-frame-pointer -fno-sanitize-recover=all -g"
    link="-fuse-ld=lld -fsanitize=$san"
    unit_flags=("-DCMAKE_C_FLAGS=$flags" "-DCMAKE_CXX_FLAGS=$flags" "-DCMAKE_EXE_LINKER_FLAGS=$link"
                "-DCMAKE_SHARED_LINKER_FLAGS=$link" "-DCMAKE_MODULE_LINKER_FLAGS=$link")
    game_flags=("-DNEBULA_SANITIZE=$san")
fi
leave_out=()
[ -z "$apart" ] || leave_out=(-E "$timing_tests")
step unit-configure cmake -S tests/unit -B "$work/$set_name-unit" -G Ninja -DCMAKE_BUILD_TYPE=Release "$toolchain" "${unit_flags[@]}"
step unit-build cmake --build "$work/$set_name-unit" -- -k 0
step unit-ctest ctest --test-dir "$work/$set_name-unit" --output-on-failure --timeout $limit --no-tests=error "${leave_out[@]}"
step game-configure cmake -S native -B "$work/$set_name-game" -G Ninja -DCMAKE_BUILD_TYPE=Release "$toolchain" "${game_flags[@]}"
step game-build cmake --build "$work/$set_name-game" --target native_tests
step game-ctest ctest --test-dir "$work/$set_name-game" --output-on-failure --timeout $limit --no-tests=error
echo "PASSED $set_name"
