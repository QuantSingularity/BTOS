# CI/CD Pipeline

BTOS uses a single GitHub Actions workflow, [`cicd.yml`](../workflows/cicd.yml), to validate every change. It defines eleven jobs covering static analysis, compiler and sanitizer builds, coverage, Python bindings, end-to-end behaviour, cross-compiler determinism, benchmarks, and security scanning, with a final job that reports a single result. Matrix jobs expand these to 21 job runs on a pull request and 20 on other events. See the [root README](../../README.md) for the project overview.

## Triggers

| Trigger             | Scope                           | Purpose                                                       |
| :------------------ | :------------------------------ | :------------------------------------------------------------ |
| `push`              | `main`, `master`, and `v*` tags | Validate every commit on a main line and every tagged version |
| `pull_request`      | Any target branch               | Check changes before they are merged                          |
| `schedule`          | Mondays at 04:17 UTC            | Catch breakage from changes outside the repository            |
| `workflow_dispatch` | Any branch, run manually        | On-demand execution                                           |

A newer run on the same ref cancels the one in progress, except for tags. The workflow token is read-only; only CodeQL also gets `security-events: write`. Third-party actions are pinned to full commit SHAs.

## Pipeline Overview

```mermaid
flowchart LR
    t(["Trigger"])
    static["1. Lint<br/>9. CodeQL<br/>10. Dependency review"]
    build["2. Build and test<br/>3. Sanitizers<br/>4. Coverage<br/>5. Python bindings"]
    e2e["6. End to end"]
    det["7. Determinism"]
    bench["8. Benchmarks"]
    ok(["11. CI success"])

    t --> static --> ok
    t --> build --> ok
    t --> e2e --> det --> ok
    t --> bench --> ok
```

| #   | Job ID              | Display name                 | Depends on   | Timeout    | Runtime or matrix             |
| :-- | :------------------ | :--------------------------- | :----------- | :--------- | :---------------------------- |
| 1   | `lint`              | Lint and static analysis     | None         | 15 minutes | Python 3.12                   |
| 2   | `build-test`        | Build and test               | None         | 30 minutes | GCC, Clang × release, debug   |
| 3   | `sanitizers`        | Sanitizers                   | None         | 30 minutes | `asan`, `tsan`                |
| 4   | `coverage`          | Coverage                     | None         | 30 minutes | Python 3.12, gcovr            |
| 5   | `python`            | Python bindings              | None         | 30 minutes | Python 3.10, 3.11, 3.12, 3.13 |
| 6   | `end-to-end`        | End to end                   | None         | 30 minutes | GCC, Clang                    |
| 7   | `determinism`       | Determinism across compilers | `end-to-end` | 5 minutes  | Artifact comparison           |
| 8   | `benchmarks`        | Benchmarks                   | None         | 30 minutes | Release build                 |
| 9   | `codeql`            | CodeQL                       | None         | 45 minutes | C/C++, Python, Actions        |
| 10  | `dependency-review` | Dependency review            | None         | 10 minutes | Pull requests only            |
| 11  | `ci-success`        | CI success                   | Jobs 1 to 10 | 5 minutes  | Result gate                   |

All jobs run on `ubuntu-24.04`.

## Job 1: Lint and Static Analysis

| Stage         | Control area     | Detail                                                                                                                               |
| :------------ | :--------------- | :----------------------------------------------------------------------------------------------------------------------------------- |
| Shell         | ShellCheck       | `shellcheck scripts/*.sh`                                                                                                            |
| Workflows     | actionlint 1.7.7 | Downloaded from its release page and verified against a SHA-256 checksum before it runs                                              |
| Python        | Ruff 0.17.8      | `ruff check python`                                                                                                                  |
| C++           | cppcheck         | `warning`, `performance`, and `portability` checks on `src` and `apps`, with `include` on the header path; any finding fails the job |
| Configuration | JSON syntax      | Parses `configs/*.json` and `CMakePresets.json`                                                                                      |

## Job 2: Build and Test

| Stage       | Control area | Detail                                                                    |
| :---------- | :----------- | :------------------------------------------------------------------------ |
| Environment | Toolchains   | GCC and Clang, each with Ninja and `libsqlite3-dev`                       |
| Build       | Presets      | Configures and builds the `release` and `debug` presets                   |
| Tests       | CTest        | Runs the suite with output on failure and a 600 second timeout per test   |
| Matrix      | Isolation    | `fail-fast: false`, so one failing combination does not cancel the others |

## Job 3: Sanitizers

| Stage         | Control area   | Detail                                                                                                              |
| :------------ | :------------- | :------------------------------------------------------------------------------------------------------------------ |
| Memory and UB | `asan` preset  | AddressSanitizer and UndefinedBehaviorSanitizer; `halt_on_error=1` makes an undefined behaviour report fail the run |
| Concurrency   | `tsan` preset  | ThreadSanitizer                                                                                                     |
| Runner setup  | Address layout | Sets `vm.mmap_rnd_bits=28` so the sanitizers can map shadow memory                                                  |
| Tests         | CTest          | 900 second timeout per test                                                                                         |

## Job 4: Coverage

| Stage     | Control area    | Detail                                                                                  |
| :-------- | :-------------- | :-------------------------------------------------------------------------------------- |
| Build     | Instrumentation | Debug build in `build/cov` with `--coverage` and benchmarks disabled                    |
| Tests     | CTest           | Runs the full suite on the instrumented build                                           |
| Gate      | gcovr 8.9       | Fails below 80% line coverage of `src/` and `include/`; exception branches are excluded |
| Reporting | Artifact        | Uploads the HTML and XML reports, even when the job fails                               |

## Job 5: Python Bindings

| Stage       | Control area            | Detail                                                                                         |
| :---------- | :---------------------- | :--------------------------------------------------------------------------------------------- |
| Environment | Dependencies            | `python/requirements.txt`, with pip caching keyed on that file                                 |
| Build       | Extension               | `scripts/build_python.sh`                                                                      |
| Tests       | pytest                  | `python -m pytest python/tests`                                                                |
| Example     | Smoke test              | Runs `python/examples/quickstart.py`                                                           |
| Validation  | Cross-check (3.12 only) | `python/validation/cross_validate.py` compares results with an independent ledger and vectorbt |

## Job 6: End to End

Runs once with GCC and once with Clang, on a release build without tests or benchmarks.

| Stage         | Control area      | Detail                                                                                                                                        |
| :------------ | :---------------- | :-------------------------------------------------------------------------------------------------------------------------------------------- |
| CLI           | Command coverage  | Exercises `synth`, `validate`, `run`, `replay`, `report`, and `optimize`                                                                      |
| CLI           | Repeatability     | Two runs of `configs/run_ma.json` must report the same run ID, events line, and final equity                                                  |
| CLI           | Input validation  | A config with an unknown key must be rejected                                                                                                 |
| Demo          | Script            | `scripts/demo.sh`                                                                                                                             |
| Documentation | References        | Relative links and backticked repository paths in `README.md`, `docs/ARCHITECTURE.md`, `python/README.md`, and `scripts/README.md` must exist |
| Documentation | Configs           | Every complete run config in those files is executed; `instruments` and `corporate_actions` entries are removed first                         |
| Packaging     | Installed library | Installs the library, then builds and runs `tests/consumer` against it                                                                        |
| Reporting     | Fingerprint       | Saves run, replay, metrics, and best optimization results for job 7                                                                           |

## Job 7: Determinism Across Compilers

| Stage | Control area | Detail                                         |
| :---- | :----------- | :--------------------------------------------- |
| Input | Fingerprints | Downloads the GCC and Clang files from job 6   |
| Gate  | Exact match  | `diff -u` fails on any difference between them |

The comparison covers both compilers on the same runner image. It does not test other operating systems or CPU architectures.

## Job 8: Benchmarks

| Stage       | Control area     | Detail                                                                                            |
| :---------- | :--------------- | :------------------------------------------------------------------------------------------------ |
| Build       | Release          | Tests disabled                                                                                    |
| Measurement | Google Benchmark | Runs `btos_bench` with JSON output                                                                |
| Policy      | No threshold     | Timings are recorded but not gated, because shared runners are noisy; a crash still fails the job |

## Job 9: CodeQL

| Stage     | Control area      | Detail                                                      |
| :-------- | :---------------- | :---------------------------------------------------------- |
| C and C++ | Manual build      | Analyses a release build with tests and benchmarks disabled |
| Python    | Source analysis   | No build step                                               |
| Actions   | Workflow analysis | No build step                                               |

## Job 10: Dependency Review

| Stage         | Control area       | Detail                                                                                          |
| :------------ | :----------------- | :---------------------------------------------------------------------------------------------- |
| Pull requests | Dependency changes | Runs `actions/dependency-review-action` with its default settings; skipped for all other events |

## Job 11: CI Success

| Stage             | Control area   | Detail                                                                                  |
| :---------------- | :------------- | :-------------------------------------------------------------------------------------- |
| Aggregation       | Always runs    | Fails if any earlier job failed or was cancelled; skipped jobs do not count as failures |
| Branch protection | Required check | This is the single check to require                                                     |

## Artifacts

| Artifact                               | Produced by | Contents                       | Retention          |
| :------------------------------------- | :---------- | :----------------------------- | :----------------- |
| `coverage`                             | Coverage    | `coverage*` HTML and XML files | Repository default |
| `fingerprint-gcc`, `fingerprint-clang` | End to end  | Results compared by job 7      | Repository default |
| `benchmarks`                           | Benchmarks  | `benchmarks.json`              | Repository default |

## Advisory Steps

No step uses `continue-on-error`, so any failing command fails its job. Benchmark timings are the only results recorded without a pass or fail threshold.

## Reproducing the Checks Locally

Run these from the repository root.

```bash
# Job 1: lint (needs shellcheck, actionlint, and cppcheck installed)
pip install ruff==0.17.8
shellcheck scripts/*.sh
actionlint
ruff check python
cppcheck --enable=warning,performance,portability --std=c++20 --language=c++ \
  --inline-suppr --error-exitcode=1 --suppress=missingIncludeSystem -I include src apps
for f in configs/*.json CMakePresets.json; do python -m json.tool "$f" > /dev/null; done

# Jobs 2 and 3: repeat with debug, asan, or tsan in place of release
cmake --preset release
cmake --build --preset release
ctest --test-dir build/release --output-on-failure

# Job 4: coverage
pip install gcovr==8.9
cmake -S . -G Ninja -B build/cov -DCMAKE_BUILD_TYPE=Debug -DBTOS_BUILD_BENCH=OFF \
  -DCMAKE_CXX_FLAGS=--coverage -DCMAKE_EXE_LINKER_FLAGS=--coverage
cmake --build build/cov
ctest --test-dir build/cov --output-on-failure
gcovr -r . build/cov --filter src/ --filter include/ --exclude-throw-branches \
  --print-summary --fail-under-line 80

# Job 5: Python bindings
pip install -r python/requirements.txt
bash scripts/build_python.sh
python -m pytest python/tests
PYTHONPATH=python python python/examples/quickstart.py
pip install vectorbt
PYTHONPATH=python python python/validation/cross_validate.py

# Job 6: demo and installed library (after the release build above)
scripts/demo.sh
cmake --install build/release --prefix /tmp/btos
cmake -S tests/consumer -B /tmp/btos-consumer -G Ninja -DCMAKE_PREFIX_PATH=/tmp/btos
cmake --build /tmp/btos-consumer
/tmp/btos-consumer/btos_consumer

# Job 8: benchmarks
./build/release/bench/btos_bench
```
