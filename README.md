<div align="center">

# BTOS: Backtesting Operating System

**A deterministic, event-driven C++20 platform for researching systematic trading strategies**

[![CI/CD](https://github.com/QuantSingularity/BTOS/actions/workflows/cicd.yml/badge.svg)](https://github.com/QuantSingularity/BTOS/actions/workflows/cicd.yml)
![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white)
![Python](https://img.shields.io/badge/Python-3.10%E2%80%933.13-3776AB?logo=python&logoColor=white)
[![License: MIT](https://img.shields.io/badge/License-MIT-green.svg)](LICENSE)

</div>

## Contents

- [Features](#features)
- [Architecture](#architecture)
- [Getting started](#getting-started)
- [CLI](#command-line-interface)
- [Configuration](#configuration)
- [Strategies](#strategies)
- [Simulation model](#simulation-model)
- [Python](#python-bindings)
- [Library use](#library-use)
- [Testing and CI/CD](#testing-and-cicd)
- [Layout](#project-layout)

## Features

| Area           | What you get                                                                 |
| -------------- | ---------------------------------------------------------------------------- |
| **Core**       | Deterministic event kernel, binary event log with replay, seeded RNG streams |
| **Data**       | CSV and `.btosd` bars, trading calendar, corporate actions, validation       |
| **Synthetic**  | GBM and Heston bar generators, Poisson trade generator                       |
| **Execution**  | Market, limit, stop and stop-limit orders with latency, slippage and impact  |
| **Portfolio**  | Multi-currency cash, FIFO tax lots, commissions, borrow and financing costs  |
| **Risk**       | Pre-trade limits, drawdown kill switch, VaR, expected shortfall, sizing      |
| **Research**   | Grid, random, Bayesian and CMA-ES optimizers, deflated Sharpe ratio          |
| **Analytics**  | Performance metrics, HTML report, SQLite or JSONL experiment tracking        |
| **Interfaces** | Command line, C++ library, Python package, Streamlit app, C plugin ABI       |

## Architecture

Every interface drives the same C++ engine.

```mermaid
flowchart LR
    APP["Streamlit app"] --> PY["Python bindings"]
    CLI["btos CLI"]
    OPT["Optimizers<br/>grid · random<br/>Bayes · CMA-ES"]
    ENGINE(["btos::Engine"])
    STORE[("Experiment store<br/>SQLite or JSONL")]
    METRICS["Metrics and<br/>HTML report"]
    LOG[("Event log")]

    PY --> ENGINE
    CLI -->|run| ENGINE
    CLI -->|optimize| OPT
    OPT -->|one per candidate| ENGINE
    CLI --> STORE
    ENGINE --> METRICS
    ENGINE --> LOG

    classDef core fill:#1f6feb,stroke:#58a6ff,color:#fff
    class ENGINE core
```

### Simulation loop

Inside the engine, the event kernel orders everything that happens.

```mermaid
flowchart LR
    DATA["Data layer<br/>bars · calendar<br/>corporate actions"]
    KERNEL(["Event kernel<br/>time · priority · sequence"])
    STRAT["Strategy"]
    RISK["Pre-trade risk"]
    EXCH["Exchange simulator<br/>latency · slippage"]
    PORT["Portfolio<br/>cash · lots · financing"]

    DATA -->|bars and actions| KERNEL
    KERNEL -->|decisions| STRAT
    STRAT -->|orders| RISK
    RISK -->|accepted| EXCH
    KERNEL <-->|market data / fills| EXCH
    KERNEL -->|fills and actions| PORT
    PORT -.->|positions| STRAT
    PORT -.->|exposure| RISK

    classDef core fill:#1f6feb,stroke:#58a6ff,color:#fff
    class KERNEL core
```

### Event order

Events are processed by timestamp, then priority, then sequence number, so a strategy
always decides with a portfolio that already includes that bar's executions.

| Priority | Event            | What happens                              |
| :------: | ---------------- | ----------------------------------------- |
|    0     | Session          | Halts and resumes                         |
|    1     | Corporate action | Splits, dividends and delistings          |
|    2     | Market data      | Bars become visible, resting orders fill  |
|    3     | Order ack        | Order arrivals, acknowledgements, cancels |
|    4     | Fill             | Portfolio updates, then `on_fill`         |
|    5     | Decision         | `on_bar` runs, then equity is recorded    |
|    6     | Timer            | Strategy timers                           |

More detail is in [ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Getting started

### Requirements

| Tool           | Version or package                    | Needed for          |
| -------------- | ------------------------------------- | ------------------- |
| C++ compiler   | GCC 13+ or Clang 18+                  | Everything          |
| CMake          | 3.25+                                 | Everything          |
| Ninja          | Any recent version                    | Build presets       |
| SQLite 3       | `libsqlite3-dev` on Debian and Ubuntu | Experiment store    |
| Network access | First configure only                  | Pinned dependencies |
| Python         | 3.10 to 3.13                          | Bindings (optional) |

### Build

```
git clone https://github.com/QuantSingularity/BTOS.git
cd BTOS
cmake --preset release
cmake --build --preset release
```

| Preset           | Purpose                                         |
| ---------------- | ----------------------------------------------- |
| `release`        | Optimized build                                 |
| `debug`          | Debug build with accounting checks              |
| `relwithdebinfo` | Optimized build with debug symbols              |
| `asan`           | AddressSanitizer and UndefinedBehaviorSanitizer |
| `tsan`           | ThreadSanitizer                                 |

### Quickstart on synthetic data

```
cd build/release
B=apps/btos_cli/btos

$B synth --out syn.btosd --bars 1500 --seed 42
$B validate --data syn.btosd

cat > run.json << 'EOF'
{
  "seed": 42,
  "data": [{"symbol": "SYN", "path": "syn.btosd", "period_sec": 86400}],
  "strategy": {"name": "ma_crossover", "symbol": "SYN",
               "params": {"fast": 8, "slow": 30, "quantity": 100}},
  "execution": {"latency_ms": 1, "slippage_bps": 2, "commission_bps": 1},
  "portfolio": {"initial_capital": 1000000}
}
EOF

$B run --config run.json --report report.html --metrics metrics.json \
       --db experiments.jsonl --event-log events.log
$B replay --event-log events.log
$B report --db experiments.jsonl
```

Open `report.html` for the equity curve, drawdowns, monthly returns and trade
statistics. Running the same config twice produces the same event log hash.

### Optimize parameters

```
cat > opt.json << 'EOF'
{
  "seed": 42,
  "data": [{"symbol": "SYN", "path": "syn.btosd", "period_sec": 86400}],
  "strategy": {"name": "ma_crossover", "symbol": "SYN", "params": {"quantity": 100}},
  "optimize": {"method": "random", "budget": 24, "metric": "sharpe",
    "space": [{"name": "fast", "lo": 3, "hi": 15, "step": 1},
              {"name": "slow", "lo": 20, "hi": 60, "step": 5}]}
}
EOF
$B optimize --config opt.json --db experiments.jsonl
cd ../..  # back to the repository root
```

| Method   | Search style                                       |
| -------- | -------------------------------------------------- |
| `grid`   | Every combination; warns if the budget cuts it off |
| `random` | Uniform random sampling                            |
| `bayes`  | Gaussian process with expected improvement         |
| `cmaes`  | Covariance matrix adaptation evolution strategy    |

Available metrics are `sharpe`, `total_return` and `cagr`. The optimizer also prints the
deflated Sharpe ratio of the best candidate, which penalizes selection bias.

## Command line interface

| Command    | Purpose                        | Main flags                                                       |
| ---------- | ------------------------------ | ---------------------------------------------------------------- |
| `synth`    | Generate synthetic bars        | `--out` `--model gbm\|heston` `--bars` `--seed` `--mu` `--sigma` |
| `ingest`   | Convert CSV bars to `.btosd`   | `--csv` `--out` `--period-sec`                                   |
| `validate` | Check a data file for problems | `--data` `--period-sec`                                          |
| `run`      | Run one backtest               | `--config` `--report` `--metrics` `--db` `--event-log`           |
| `optimize` | Search strategy parameters     | `--config` `--db`                                                |
| `report`   | Query past experiments         | `--db` `--run-id` `--limit`                                      |
| `replay`   | Replay a recorded event log    | `--event-log`                                                    |

CSV input uses the header `ts,open,high,low,close,volume` with ISO-8601 UTC timestamps.
`--db` writes JSONL for a `.jsonl` file and SQLite for any other extension.

## Configuration

Runs are described in JSON. Unknown keys are rejected, so a mistyped key cannot silently
change a result.

| Section             | Keys                                                                                                     | Notes                                  |
| ------------------- | -------------------------------------------------------------------------------------------------------- | -------------------------------------- |
| `seed`              | integer                                                                                                  | Seeds the run                          |
| `data`              | `symbol`, `path`, `period_sec`                                                                           | One entry per instrument               |
| `strategy`          | `name`, `symbol`, `symbol_y`, `symbol_x`, `params`                                                       | See [Strategies](#strategies)          |
| `execution`         | `latency_ms`, `slippage_bps` or `impact_k`, `commission_bps` or `commission_per_share`                   | Default: 1 ms latency, no costs        |
| `risk`              | `max_position_qty`, `max_position_value`, `max_concentration`, `max_gross_leverage`, `max_drawdown_kill` | 0 disables a limit                     |
| `portfolio`         | `initial_capital`, `base_currency`, `borrow_rate_annual`, `financing_rate_annual`                        | Default capital: 1,000,000 USD         |
| `analytics`         | `periods_per_year`                                                                                       | Default 252                            |
| `instruments`       | CSV path                                                                                                 | Optional instrument master             |
| `corporate_actions` | CSV path                                                                                                 | Optional splits, dividends, delistings |
| `optimize`          | `method`, `metric`, `budget`, `space`                                                                    | Used by `btos optimize`                |

Ready-made examples are in `configs/run_ma.json` and `configs/opt_ma.json`.

## Strategies

| Name                 | Idea                                         | Parameters (defaults)                                            |
| -------------------- | -------------------------------------------- | ---------------------------------------------------------------- |
| `ma_crossover`       | Long when the fast average is above the slow | `fast` (10), `slow` (30), `quantity` (100)                       |
| `pairs_stat_arb`     | Trade the z-score of a two-asset spread      | `window` (60), `entry_z` (2.0), `exit_z` (0.5), `quantity` (100) |
| `naive_market_maker` | Quote both sides around the last price       | `spread_bps` (10), `quote_size` (100), `max_inventory` (500)     |

To write your own, implement `IStrategy` and pass it to `btos::Engine`.
`VectorizedSignalStrategy` turns a function of past closes into target positions.

## Simulation model

| Topic             | Behaviour                                                                       |
| ----------------- | ------------------------------------------------------------------------------- |
| Market orders     | Fill at the next bar's open, plus slippage                                      |
| Limit orders      | Fill only when the bar trades through the limit                                 |
| Stop-limit orders | On the trigger bar, fill only if the limit is marketable at the stop price      |
| Volume            | Each instrument's fills are capped at 10% of bar volume                         |
| Risk checks       | Include orders in flight; orders that only shrink a position are always allowed |
| Splits            | Positions and working orders are rescaled                                       |
| Delistings        | Orders are cancelled and the position is settled                                |
| Calendar          | Bars outside the calendar are ignored                                           |

## Python bindings

The pybind11 layer drives the same C++ engine, so Python is never on the hot path.

```
pip install -r python/requirements.txt
scripts/build_python.sh
cd python
```

```python
import btos

result = btos.run_backtest({
    "strategy": "ma_crossover",
    "symbol": "SYN",
    "bars": {"SYN": btos.synthetic_gbm(n=2000, seed=42)},
    "params": {"fast": 5, "slow": 20, "quantity": 100},
    "seed": 42,
})
print(result.final_equity, result.metrics()["sharpe"])
```

| API                                      | Purpose                      |
| ---------------------------------------- | ---------------------------- |
| `run_backtest(config)`                   | Run and return the results   |
| `synthetic_gbm()`, `synthetic_heston()`  | Seeded synthetic bars        |
| `load_bars(path)`                        | Read a `.btosd` or CSV file  |
| `result.equity`, `result.fills`          | Equity curve and executions  |
| `result.metrics()`, `result.returns()`   | Performance statistics       |
| `result.to_frame()`                      | Equity as a pandas DataFrame |
| `result.run_id`, `result.event_log_hash` | Reproducibility identifiers  |

From the repository root, `scripts/run_app.sh` opens the Streamlit app. See [python/README.md](python/README.md)
for the full API.

## Library use

After `cmake --install build/release --prefix <dir>`, link against the installed package:

```cmake
find_package(btos REQUIRED)
target_link_libraries(my_app PRIVATE btos::lib)
```

## Testing and CI/CD

```
ctest --test-dir build/release
./build/release/bench/btos_bench
```

The suite covers unit, property, integration and regression tests, a messy-data fixture
and a real plugin loaded with `dlopen`. The pipeline in `.github/workflows/cicd.yml`
runs on pushes, pull requests and a weekly schedule.

| Job               | What it checks                                          |
| ----------------- | ------------------------------------------------------- |
| Lint              | shellcheck, actionlint, ruff, cppcheck, JSON files      |
| Build and test    | GCC and Clang, release and debug                        |
| Sanitizers        | ASan with UBSan, and TSan                               |
| Coverage          | At least 80% of lines                                   |
| Python            | 3.10 to 3.13, plus cross-validation on 3.12             |
| End to end        | CLI, demo script, documented configs, installed library |
| Determinism       | GCC and Clang produce identical results                 |
| Benchmarks        | Recorded as an artifact                                 |
| CodeQL            | C++, Python and workflow analysis                       |
| Dependency review | Pull requests only                                      |
| CI success        | Single check to require in branch protection            |

To release, set the version in `CMakeLists.txt` and push a matching `vX.Y.Z` tag.

## Project layout

| Path             | Contents                                       |
| ---------------- | ---------------------------------------------- |
| `include/btos/`  | Public headers                                 |
| `src/`           | Library implementation                         |
| `apps/btos_cli/` | Command line interface                         |
| `python/`        | Bindings, Python package, Streamlit app, tests |
| `examples/`      | Out-of-tree plugins built against the C ABI    |
| `configs/`       | Example run and optimization configs           |
| `scripts/`       | Build, test, demo and app-launch helpers       |
| `tests/`         | C++ tests and the install consumer project     |
| `bench/`         | Google Benchmark suite                         |
| `docs/`          | Architecture notes                             |

## License

Released under the [MIT License](LICENSE).
