#!/usr/bin/env bash

# Synopsis:
# Test bin/build-program.sh and bin/run-program.sh by building the programs in
# program-tests/ and running them with a stand-in for the caller on the other
# end of the two named pipes.

# Output:
# Outputs what differs from the expected calls, output and exit codes.

# Example:
# ./bin/run-program-tests.sh

exit_code=0
work_dir=$(mktemp -d)
trap 'rm -rf "${work_dir}"' EXIT

# Copies a program's folder to a place the build can write to, and builds it.
# What the build sends on the calls pipe goes to build-events.
# $1: program folder
build_program() {
    rm -rf "${work_dir}/program"
    cp -r "$1" "${work_dir}/program"
    INTEROP_CALLS="${work_dir}/build-events" bin/build-program.sh "${work_dir}/program" > "${work_dir}/build-output" 2>&1
    build_exit_code=$?
}

# Runs the built program, records each line it sends, and answers each one with the given reply.
# $1: reply to each call
run_program() {
    rm -f "${work_dir}/calls" "${work_dir}/replies"
    mkfifo "${work_dir}/calls" "${work_dir}/replies"
    : > "${work_dir}/received"

    INTEROP_CALLS="${work_dir}/calls" INTEROP_REPLIES="${work_dir}/replies" \
        bin/run-program.sh "${work_dir}/program" > "${work_dir}/output" 2>&1 &
    local program=$!

    # A program that never opens the pipes would leave these opens waiting, so they run in the background.
    # The replies pipe is opened for reading too, so that its open doesn't wait for a program
    # that sends many events before its first call.
    (
        exec 3< "${work_dir}/calls" 4<> "${work_dir}/replies"
        while IFS= read -r call <&3; do
            echo "${call}" >> "${work_dir}/received"
            case "${call}" in @*) continue ;; esac
            case "${call}" in
                program_started*) printf 'ok\n' >&4 ;;
                *) printf '%b\n' "$1" >&4 ;;
            esac
        done
    ) &
    local caller=$!

    wait "${program}"
    program_exit_code=$?
    # The caller stops at the end of the calls pipe, once it has read everything the program sent.
    wait "${caller}" 2> /dev/null
}

# What the program sent, without the lines and variables, joined into one line.
calls_sent() {
    grep -v -e '^@line_started' -e '^@variable_changed' "${work_dir}/received" | tr '\n\t' ', '
}

check() {
    if [[ "$2" != "$3" ]]; then
        echo "$1: expected '$3', got '$2'"
        exit_code=1
    fi
}

echo "maze: one build, then three runs of it"
build_program program-tests/maze
check "maze: build exit code" "${build_exit_code}" 0
check "maze: build output" "$(cat "${work_dir}/build-output")" ""
# The runs below would fail if they built the program again.
rm "${work_dir}/program/main.sa"

echo "maze: comparing the calls to expected_calls.txt"
run_program 'ok\ttrue'
diff "${work_dir}/received" program-tests/maze/expected_calls.txt || exit_code=1
check "maze: exit code" "${program_exit_code}" 0
# The program sends what it prints on the calls pipe, in place of stdout.
check "maze: output" "$(cat "${work_dir}/output")" ""

echo "maze: a failed call stops the program"
run_program 'error\tYou walked into a wall'
check "maze, failed call: calls" "$(calls_sent)" "@launched tests.results_per_test tests.task_ids programs.stdout programs.executed_lines programs.structured_errors programs.stdout_per_line,program_started 0,move 6,"
check "maze, failed call: exit code" "${program_exit_code}" 1

echo "maze: a done reply ends the program"
run_program 'done'
check "maze, done: calls" "$(calls_sent)" "@launched tests.results_per_test tests.task_ids programs.stdout programs.executed_lines programs.structured_errors programs.stdout_per_line,program_started 0,move 6,"
check "maze, done: exit code" "${program_exit_code}" 0

echo "lines: comparing what the program sent to expected_events.txt"
build_program program-tests/lines
check "lines: build exit code" "${build_exit_code}" 0
check "lines: build output" "$(cat "${work_dir}/build-output")" ""
run_program 'ok\ttrue'
diff "${work_dir}/received" program-tests/lines/expected_events.txt || exit_code=1
check "lines: exit code" "${program_exit_code}" 0

echo "line-limit: the tracer stops after 10,000 lines, and the program goes on"
build_program program-tests/line-limit
check "line-limit: build exit code" "${build_exit_code}" 0
run_program 'ok'
check "line-limit: lines" "$(grep -c '^@line_started' "${work_dir}/received")" 10000
check "line-limit: last event" "$(tail -n 1 "${work_dir}/received" | tr '\t' ' ')" "@lines_stopped 6"
check "line-limit: exit code" "${program_exit_code}" 0

echo "prints: each print names its line, also after a call has returned into it"
build_program program-tests/prints
run_program 'ok'
check "prints: events" "$(grep '^@stdout_written' "${work_dir}/received")" "$(printf '@stdout_written\t8\thi\n@stdout_written\t8\t\\n\n@stdout_written\t9\tc\n@stdout_written\t9\t5\n@stdout_written\t9\t\\n')"
check "prints: output" "$(cat "${work_dir}/output")" ""

echo "does-not-compile: the compiler's error comes back from the build"
build_program program-tests/does-not-compile
if (( build_exit_code == 0 )); then
    echo "does-not-compile: expected an exit code other than 0"
    exit_code=1
fi
if ! grep -q "^main.sa:4:" "${work_dir}/build-output"; then
    echo "does-not-compile: the build's output has no compile error for line 4"
    cat "${work_dir}/build-output"
    exit_code=1
fi

check "does-not-compile: events" "$(tail -n +2 "${work_dir}/build-events" | cut -f 1-5,7-13)" "$(printf '@error_raised\tcompile\t4\t\tString literals are not subtypes of INT.\tmain.sa\tstart_column\t20\tend_line\t4\tend_column\t26')"

echo "does-not-compile: a program that wasn't built doesn't run"
run_program 'ok'
check "does-not-compile: exit code" "${program_exit_code}" 1
if ! grep -q "Run bin/build-program.sh first" "${work_dir}/output"; then
    echo "does-not-compile: the output doesn't say that the program wasn't built"
    exit_code=1
fi


echo "syntax-error: the build sends the first syntax error"
build_program program-tests/syntax-error
check "syntax-error: build exit code" "${build_exit_code}" 1
check "syntax-error: events" "$(tail -n +2 "${work_dir}/build-events" | cut -f 1-5,7-13)" "$(printf "@error_raised\tsyntax\t5\t\tsemicolon expected, but found 'if' (in list of statements)\tmain.sa\tstart_column\t7\tend_line\t5\tend_column\t8")"

echo "runtime-error: a failed check sends its line and the lines that called it"
build_program program-tests/runtime-error
check "runtime-error: build exit code" "${build_exit_code}" 0
run_program 'ok'
check "runtime-error: events" "$(grep '^@error' "${work_dir}/received")" "$(printf '@error_raised\truntime\t4\t\tOut of bounds\n@error_frame_added\t4\tmain.sa\tpick\n@error_frame_added\t9\tmain.sa\tmain')"

echo "uncaught-raise: a raise that nothing catches sends its class and text"
build_program program-tests/uncaught-raise
run_program 'ok'
check "uncaught-raise: events" "$(grep '^@error' "${work_dir}/received")" "$(printf '@error_raised\truntime\t4\tSTR\ttoo far: 2\n@error_frame_added\t4\tmain.sa\tcheck\n@error_frame_added\t9\tmain.sa\tmain')"

exit "${exit_code}"
