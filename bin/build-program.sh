#!/usr/bin/env bash

# Synopsis:
# Build the program in a folder once, so bin/run-program.sh can run it any number of times.

# Arguments:
# $1: path to the folder that holds the program, with class MAIN in main.sa

# Output:
# Nothing if the program built. The built program is left in the folder as `program`.
# The program sends each line of main.sa that it runs, and the variables each line changes, on the calls pipe.
# It sends what it prints there too, in place of stdout.
# If it didn't build, the compiler's output goes to stderr, each error goes on the calls pipe as @error_raised,
# and the exit code is not 0.

# Example:
# ./bin/build-program.sh path/to/program/folder/

if [[ -z "${1:-}" ]]; then
    echo "usage: ./bin/build-program.sh path/to/program/folder/" >&2
    exit 1
fi

if [ -n "${INTEROP_CALLS:-}" ]; then
    exec 9> "${INTEROP_CALLS}"
else
    exec 9> /dev/null
fi
printf '@launched\ttests.results_per_test\ttests.task_ids\tprograms.stdout\tprograms.executed_lines\tprograms.structured_errors\tprograms.stdout_per_line\n' >&9

bin_dir=$(cd "$(dirname "$0")" && pwd)
cd "$1" || exit 1

export LC_ALL=C
export SATHER_HOME="${SATHER_HOME:-/opt/sather}"

rm -rf ./program ./program.code ./.build-output ./.worlds-untraced

# A program's library may have a part written in C. sacomp doesn't compile
# a C file it is given, so tcc compiles each one and sacomp links the result.
objects=()
for file in *.c; do
    [[ -e "${file}" ]] || continue
    tcc -g -c "${file}" -o "${file%.c}.o" || exit $?
    objects+=("${file%.c}.o")
done

# The tracer is compiled on its own, so that flags meant for the program's C don't apply to it.
tcc -g -c "${bin_dir}/worlds_trace.c" -o worlds_trace.o || exit $?
tcc -g -c "${bin_dir}/worlds_errors.c" -o worlds_errors.o || exit $?
tcc -g -c "${bin_dir}/worlds_stdout.c" -o worlds_stdout.o || exit $?
trace_flags=(-worlds_trace main.sa)
trace_objects=(worlds_trace.o worlds_errors.o worlds_stdout.o)
# Everything the program prints goes through fwrite or fputc, which these
# send to bin/worlds_stdout.c.
trace_flags+=(-C_flag -Dfwrite=worlds_fwrite -C_flag -Dfputc=worlds_fputc)

# The same runtime checking as bin/run.sh uses for a solution.
# -debug_source puts each Sather statement on the C line with the statement's
# own number and compiles the C with -g, so the program holds the line of
# each call.
# -worlds_trace, added by patches/worlds-lines.patch, puts a call to the
# tracer before each statement of main.sa.
# shellcheck disable=SC2035 # sacomp rejects --, and a program's file names don't start with -
sacomp -chk -debug_source "${trace_flags[@]}" *.sa "${objects[@]}" "${trace_objects[@]}" -main MAIN -o program > .build-output 2>&1
status=$?

# A Sather error names its file, line and column. Without one, the C with
# the tracer's calls in it failed to build, so the program is built without
# them and runs untraced.
if [[ ! -x ./program ]] && ! grep -q '^[^:]*\.sa:[0-9]*:[0-9]*:' .build-output; then
    # shellcheck disable=SC2035
    sacomp -chk -debug_source *.sa "${objects[@]}" -main MAIN -o program > .build-output 2>&1
    status=$?
    touch .worlds-untraced
    printf '@launched\ttests.results_per_test\ttests.task_ids\tprograms.stdout\n' >&9
fi
rm "${trace_objects[@]}"

# sacomp can report failure through its output alone, so test for the
# program. When it builds, the output is only the C compiler's warnings
# about the Sather runtime.
# sacomp parses every file before it checks any, and stops at the first
# syntax error, so if parsing alone fails, the error is a syntax error.
if [[ ! -x ./program ]]; then
    cat .build-output >&2
    kind=compile
    # shellcheck disable=SC2035
    sacomp -only_parse *.sa > /dev/null 2>&1 || kind=syntax
    awk -v kind="${kind}" -f "${bin_dir}/send-compile-errors.awk" main.sa .build-output >&9
    (( status == 0 )) && status=1
    exit "${status}"
fi

# The program needs neither the generated C nor the captured output.
rm -rf ./program.code ./.build-output
