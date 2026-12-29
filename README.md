# Exercism Sather Test Runner

The Docker image to automatically run tests on Sather solutions submitted to [Exercism], conforming to the [Test Runner interface specification][test-runners].

## How it works

Sather solutions are compiled with GNU Sather 1.2.2 (`sacomp`) and run with full runtime checking (`-chk`), so a failed assertion, a void access or an arithmetic overflow surfaces as a named Sather error rather than undefined behaviour.

Each exercise ships a test file (`<exercise>_test.sa`) and the shared harness (`exercism_test.sa`).
The harness keeps the idiomatic Sather test API — `class_name`, `test`, `finish` — and additionally writes one machine-readable record per test to stderr.
The runner compiles everything, executes the test program, and turns those records into an interface-version-3 `results.json`:

1. `bin/run.sh` stages the solution, compiles it with `sacomp -chk`, and runs it.
2. `bin/records-to-json.awk` parses the record stream on stderr.
3. `bin/extract-tests.awk` lists the tests the test file contains, with each one's `test_code` and `task_id`.
4. `jq` lines the two lists up and assembles `results.json`.

The running program cannot report its own source, and cannot report tests it never reached, so both come from reading the test file:

- **`task_id`**: a comment line `-- Task N` in `main` links every test after it to task `N`, up to the next such comment.
  Practice exercises have none, and their tests have no `task_id`.
- **`test_code`**: a test is the statement that calls `test(`, together with the statements since the previous test (the setup that builds its value).
  A `protect ... when $STR then ... end;` block with a `test(` in each arm is one test.
  Blank lines and whole-line comments are left out.
- **Tests a crash kept from running**: a raise nobody catches, or a failed precondition, postcondition, invariant or bounds check, ends the program.
  The first listed test the program never reported is the one it stopped in.
  It is reported as an `error` carrying the runtime error, and every test after it is an `error` that did not run.
  So a concept exercise whose final task is still the stub's `raise "unimplemented";` shows tasks 1 to N-1 and a failing task N.

If the reported names are not exactly the first names in the file (for example a name built at runtime), the runner trusts the program and reports what ran, without `test_code`.

The human-readable test report stays on stdout; only stderr is parsed, so a solution printing record-shaped text cannot manufacture results.

## The Sather toolchain

The Dockerfile:

- fetches `sather-1.2.2.tar.bz2` from [ftp.gnu.org][gnu-sather] over HTTPS, verified against a pinned SHA-256 digest;
- applies the patches in [`patches/`](patches/):
  - `float-hypot-mod-remainder.patch` — `hypot`, `mod` and `remainder` on `FLTD`, and `remainder` on `FLT`, compiled to C calls missing their second argument, so any program using them failed in the C compiler with "too few arguments to function"; and `is_normal`, `is_zero`, `is_subnormal`, `signbit_set` and `unbiased_exponent` on `FLT` called themselves until the stack ran out;
  - `fmap-copy.patch` — `FMAP::copy` now works on a void map, which crashed with signal 11 although every other `FMAP` routine accepts one, and `FMAP` and `FMULTIMAP` can now copy a table of size 0, which broke `create`'s `n>=1` precondition under `-chk`;
  - `int-is-32-bits.patch` — Sather's `INT` must be exactly 32 bits (the library hardcodes `asize := 32`); the type is now selected by range from `<limits.h>` instead of "`long` except on ALPHA", which broke on LP64 hosts;
  - `libc-isnormal-iszero.patch` — the runtime no longer redefines `isnormal` and `iszero` over `<math.h>`'s own macros, which made `FLTD::is_normal` true for zero, infinity and NaN, and drew a warning in every generated C file;
  - `preprocess-config-freestanding.patch` — one flag so a modern C preprocessor does not corrupt the generated compiler configuration;
  - `return-bind.patch` — lets `return` and `yield` take a `bind(...)` expression, as the language manual allows; the parser's list of tokens that can start an expression had never been given `bind`, so `return bind(f(_))` failed with "'end' expected, but found 'bind'";
  - `worlds-lines.patch` — adds `sacomp -worlds_trace <file>`, which puts a call to a line tracer before each statement of that file, for the Worlds projects (see "Run a program"); without the option, the generated C is unchanged;
  - `worlds-runtime-errors.patch` — with `-worlds_trace`, a failed check and a raise that nothing catches each call the tracer before the program stops;
- deletes the 2005-vintage 32-bit objects the tarball ships, so the bootstrap builds from the shipped C sources;
- uses the Linux distribution's Boehm collector (`libgc-dev`) — the `gc4.14` tarball GNU published alongside Sather predates x86-64 entirely;
- runs the distribution's own library test suite, compiled with `-chk`, before the image is allowed to build.

## Testing your solutions locally

You do not need to build the Sather compiler yourself.
Students run `exercism test` in an exercise's directory, which runs:

```shell
podman run --rm --network none -v .:/solution:ro,Z --entrypoint /opt/test-runner/bin/run-local docker.io/exercism/sather-test-runner
```

`bin/run-local` compiles the exercise in a temporary directory, with `-chk` as the website does, and prints the readable test report rather than `results.json`.

## Run the test runner

To run the tests of a single solution without Docker, do the following:

1. Build the patched compiler (see the Dockerfile for the steps) and set `SATHER_HOME` to it, with `$SATHER_HOME/Bin` on your `PATH`
2. Open a terminal in the project's root
3. Run `./bin/run.sh <exercise-slug> <solution-dir> <output-dir>`

Once the test runner has finished, its results will be written to `<output-dir>/results.json`.

Behaviour can be tuned through environment variables: `COMPILE_TIMEOUT` and `RUN_TIMEOUT` (seconds), `MAX_MESSAGE_BYTES` (cap on the `message` field of `results.json`) and `MAX_OUTPUT_BYTES` (cap on any file the test program writes).

## Run the test runner on a solution using Docker

_This script is provided for testing purposes, as it mimics how test runners run in Exercism's production environment._

To run the tests of a single solution using the Docker image, do the following:

1. Open a terminal in the project's root
2. Run `./bin/run-in-docker.sh <exercise-slug> <solution-dir> <output-dir>`

Once the test runner has finished, its results will be written to `<output-dir>/results.json`.

## Run the tests

To run the tests to verify the behavior of the test runner, do the following:

1. Open a terminal in the project's root
2. Run `./bin/run-tests.sh`

These are [golden tests][golden] that compare the `results.json` generated by running the current state of the code against the "known good" `tests/<test-name>/expected_results.json`.
All files created during the test run itself are discarded.

When you've made modifications to the code that will result in a new "golden" state, you'll need to update the affected `tests/<test-name>/expected_results.json` file(s).

## Run the tests using Docker

_This script is provided for testing purposes, as it mimics how test runners run in Exercism's production environment._

To run the tests to verify the behavior of the test runner using the Docker image, do the following:

1. Open a terminal in the project's root
2. Run `./bin/run-tests-in-docker.sh`

These are [golden tests][golden] that compare the `results.json` generated by running the current state of the code against the "known good" `tests/<test-name>/expected_results.json`.
All files created during the test run itself are discarded.

## Run a program

A caller that runs one program several times builds it once, so building and running are two scripts.

`./bin/build-program.sh <program-dir>` builds the program in that folder with `sacomp -chk -debug_source`, and leaves it in the folder as `program`.
The program is class `MAIN` in `main.sa`, and the script compiles every `.sa` file in the folder with it.
`sacomp` doesn't compile a C file it is given, so the script compiles each `.c` file in the folder with `tcc -g` and gives `sacomp` the result to link.
If the program builds, the script prints nothing.
If it doesn't, the compiler's output goes to stderr and the exit code is not 0.

`./bin/run-program.sh <program-dir>` runs that program once.
The caller sets `INTEROP_CALLS` and `INTEROP_REPLIES` to the paths of two named pipes before it starts the script.
The program inherits them, and its library uses them to send each call to the caller and read the reply.
The program's output, error output and exit code are its own.

`bin/build-program.sh` and `bin/run-program.sh` each start by sending one line on the calls pipe, which names the runner's features: `@launched`, then `tests.results_per_test`, `tests.task_ids`, `programs.stdout`, `programs.executed_lines`, `programs.structured_errors` and `programs.stdout_per_line`, separated by tabs.

### The line tracer

The build passes `sacomp` the option `-worlds_trace main.sa`, which `patches/worlds-lines.patch` adds.
`sacomp` then puts a call to `worlds_line` before each statement of `main.sa`, and a call to `worlds_return` wherever one of its routines returns.
Both calls pass the routine's frame.
The frame points at each of the routine's arguments and named locals, and a table that `sacomp` writes gives each one's name, type and line.
`bin/worlds_trace.c` defines the two functions, and the build compiles it with `tcc` and links it into the program.

For each line of `main.sa` that runs, the tracer sends:

- `@variable_changed` for each argument or local that the line before changed, with its value as Sather writes it (`5`, `true`, `'c'`, `"text"`, `void`), a list as `[1, 2]` and any other object as `POINT(x=1, y=2)`;
- `@line_started` with the line, once for several statements on one line, and again after the line has called a routine of `main.sa`;
- a routine's arguments on its first line, and a local once the line that declares it has run;
- `@lines_stopped` after 10,000 lines, after which the program goes on untraced.

A change made by a line that calls a routine, as in `x ::= double(3);`, comes after the routine's lines and names the calling line.
An iter's arguments are sent again each time the loop calls it.
The tracer writes each event to the calls pipe as soon as it has it, so the events stay in order with the calls that `interop.c` sends.

If the C with the tracer's calls fails to build, and `sacomp` reported no error in the Sather code, the script builds the program again without the tracer.
It then sends `@launched` again without `programs.executed_lines`, and leaves a file named `.worlds-untraced` in the folder, so that `bin/run-program.sh` does the same.

`./bin/run-tests-in-docker.sh` also runs `bin/run-program-tests.sh`, which builds and runs the programs in `program-tests/` with a stand-in for the caller.

### Errors

If the program doesn't build, `bin/build-program.sh` sends `@error_raised` on the calls pipe for each error that `sacomp` reported in `main.sa`, with its line, columns and the message without the routine's name.
`sacomp` parses every file before it checks any, and stops at the first syntax error.
So the script runs `sacomp -only_parse` on the files, and if that fails, it sends the one error with the kind `syntax`.
Otherwise each error has the kind `compile`.
`sacomp` counts a tab as reaching the next multiple of 8, and points at the end of a word or string, so `bin/send-compile-errors.awk` reads the line to find the columns where the word or string starts and ends.
If no error names a line of `main.sa`, the script sends one error with the compiler's first line that mentions an error, and no line.

At run time, `patches/worlds-runtime-errors.patch` makes `-worlds_trace` programs call `bin/worlds_errors.c` before they stop:

- a failed check, such as an index out of bounds, a void access or a failed `assert`, sends its line and message;
- a raise that nothing catches sends the line that raised it, the exception's class, and its text if it is a `STR`;
- a crash, such as a stack overflow from deep recursion, sends the line that was running, from a signal handler on a stack of its own.

After the error, one `@error_frame_added` names each routine of `main.sa` that was running and its line, innermost first, up to 50.
The program then prints its own message to stderr and stops, as before.

### Output

Sather compiles its whole library into the program, and everything that `FILE` and `OUT` write goes through C's `fwrite` and `fputc`.
The build passes the C compiler `-Dfwrite=worlds_fwrite -Dfputc=worlds_fputc`, which sends those calls to `bin/worlds_stdout.c`.
The build compiles that file on its own, so the renames don't apply to it.
For each write to stdout, it sends `@stdout_written` on the calls pipe, with the line of `main.sa` that the tracer is on, in place of stdout.
A line such as `#OUT + "moved " + n + "\n";` makes three writes, so it sends three events.
Writes to other files go on to the C library.

## Benchmarking

There are two scripts you can use to benchmark the test runner:

1. `./bin/benchmark.sh`: benchmark the test runner code
2. `./bin/benchmark-in-docker.sh`: benchmark the Docker image

These scripts can give a rough estimation of the test runner's performance.
Bear in mind though that the performance on Exercism's production servers is often lower.

[test-runners]: https://exercism.org/docs/building/tooling/test-runners
[golden]: https://ro-che.info/articles/2017-12-04-golden-tests
[exercism]: https://exercism.org
[gnu-sather]: https://ftp.gnu.org/gnu/sather/
