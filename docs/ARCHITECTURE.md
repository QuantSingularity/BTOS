# BTOS Architecture

BTOS is an event-driven C++20 backtesting engine for bar data. A run is a function of
its dataset, configuration and seed: the same inputs give the same event log, fills and
final portfolio state. All time is `TimestampNs` (epoch nanoseconds) and nothing on the
simulation path reads the wall clock.

## Modules

| Module      | Contents                                                                     |
| ----------- | ---------------------------------------------------------------------------- |
| `core`      | event kernel, event log, seeded RNG streams, hashing, thread pool            |
| `data`      | instrument master, calendar, CSV and `.btosd` readers, corporate actions,    |
|             | validation, synthetic data (GBM, Heston, Poisson trades)                     |
| `exec`      | bar-driven exchange simulator, limit order book, latency and slippage models |
| `portfolio` | multi-currency cash, FIFO tax lots, commissions, financing                   |
| `strategy`  | strategy interface and reference strategies                                  |
| `risk`      | pre-trade checks, kill switch, VaR, expected shortfall, sizing               |
| `opt`       | grid, random, Bayesian and CMA-ES optimizers, walk-forward and purged K-fold |
|             | split generators, deflated Sharpe ratio, experiment store                    |
| `analytics` | metrics and HTML report                                                      |

All of these build into the static library `btos::lib`. `btos::Engine` is the facade
used by the CLI and the Python bindings.

## Event order

Events are dispatched by `(timestamp, priority, sequence)`:

| Priority | Class           | What happens                                |
| -------: | --------------- | ------------------------------------------- |
|        0 | Session         | halts and resumes                           |
|        1 | CorporateAction | splits, dividends, delistings               |
|        2 | MarketData      | bars become visible; resting orders execute |
|        3 | OrderAck        | order arrivals, acks, cancels               |
|        4 | Fill            | fills reach the portfolio, then `on_fill`   |
|        5 | Decision        | `on_bar`, then equity is recorded           |
|        6 | Timer           | strategy timers                             |

So `on_bar` for time T always sees a portfolio that includes every execution on the
bars at T. Orders sent from `on_bar` can execute on the next bar at the earliest.

## Execution model

- Market orders fill at the next bar's open, plus slippage.
- Limit orders fill only if the bar trades strictly through the limit.
- A stop triggers when the bar reaches it. A stop-limit triggered inside a bar fills on
  that bar only if the limit is marketable at the stop price; otherwise it rests.
- Each instrument's fills are capped at 10% of bar volume.
- Cancels take effect immediately.

`BarExchangeSim` is the only simulator the engine uses. `BookExchangeSim` and the order
book are library components for tick data; `Engine` has no tick feed.

## Risk

Checks run when an order is submitted and include quantity still in flight, the
contract multiplier and FX. Orders that only shrink a position are always accepted,
including after the drawdown kill switch.

## Corporate actions and calendar

Bars are raw (unadjusted). A split rescales positions and working orders. A delisting
cancels working orders, settles the position at the action's `amount` (or the last
close if the amount is 0) and rejects later orders. Bars outside the calendar are
ignored; the default calendar is always open.

## Configuration

JSON. Unknown keys are errors.

```json
{
  "seed": 42,
  "data": [{ "symbol": "SYN", "path": "syn.btosd", "period_sec": 86400 }],
  "instruments": "instruments.csv",
  "corporate_actions": "actions.csv",
  "strategy": {
    "name": "ma_crossover",
    "symbol": "SYN",
    "params": { "fast": 5, "slow": 20, "quantity": 100 }
  },
  "execution": {
    "latency_ms": 1,
    "slippage_bps": 1.0,
    "commission_per_share": 0.005
  },
  "risk": {
    "max_position_qty": 0,
    "max_position_value": 0,
    "max_concentration": 0,
    "max_gross_leverage": 2.0,
    "max_drawdown_kill": 0.2
  },
  "portfolio": {
    "initial_capital": 1000000,
    "base_currency": "USD",
    "borrow_rate_annual": 0.05,
    "financing_rate_annual": 0.0
  },
  "analytics": { "periods_per_year": 252 }
}
```

`instruments` and `corporate_actions` are optional CSV paths. `execution` accepts
`impact_k` instead of `slippage_bps`, and `commission_bps` instead of
`commission_per_share`. `optimize` takes `method`, `metric`, `budget` and `space`.

## Plugins

`include/btos/plugin_abi.h` defines a C ABI for slippage and commission models.
`PluginRegistry` loads them with `dlopen`; see `examples/plugins`. The registry must
outlive every model it creates.

## Extension points

`IBarReader`, `ITickReader`, `ILatencyModel`, `ISlippageModel`, `ICommissionModel`,
`IStrategy`, `IPreTradeCheck`, `IOptimizer`, `IEvaluationBackend`, `IExperimentStore`.

## Known limitations

- Indicators see raw prices, so a split shows as a price jump in strategy history.
- Trade statistics (round trips, win rate) ignore commission, contract multipliers and
  splits.
- Walk-forward and purged K-fold are library functions with no CLI command.
- Engine runs are bar-based only.
