#include "btos/engine.hpp"

#include <cmath>
#include <map>
#include <sstream>
#include <unordered_map>

#include "btos/core/event_log.hpp"
#include "btos/core/hash.hpp"

using namespace std;

namespace btos {

struct Engine::Impl {
    InstrumentMaster instruments;
    bool have_instruments{false};
    std::vector<std::pair<std::string, std::shared_ptr<IBarReader>>> feeds;
    Calendar calendar{Calendar::always_open()};
    CorporateActionBook corp_actions;
    std::unique_ptr<IStrategy> strategy;
    std::map<std::string, double> params;
    std::unique_ptr<ILatencyModel> latency;
    std::unique_ptr<ISlippageModel> slippage;
    std::unique_ptr<ICommissionModel> commission;
    RiskLimits limits;
    PortfolioConfig pf_cfg;
    std::uint64_t seed{0};
    TimestampNs win_start{kNoTimestamp};
    TimestampNs win_end{kMaxTimestamp};
    std::string event_log_path;
    bool ran{false};
};

namespace {

class EngineContext final : public StrategyContext {
  public:
    EngineContext(Kernel& kernel, BarExchangeSim& exchange, Portfolio& portfolio,
                  const InstrumentMaster& instruments, StandardPreTradeCheck& risk,
                  std::unordered_map<std::uint32_t, PointInTimeBars>& bars)
        : kernel_(kernel),
          exchange_(exchange),
          portfolio_(portfolio),
          instruments_(instruments),
          risk_(risk),
          bars_(bars) {}

    [[nodiscard]] TimestampNs now() const override { return kernel_.now(); }

    OrderId submit_order(InstrumentId instrument, Side side, OrderType type, double qty,
                         double limit_price, double stop_price, TimeInForce tif) override {
        Order o;
        o.id = OrderId{next_order_++};
        o.instrument = instrument;
        o.side = side;
        o.type = type;
        o.tif = tif;
        o.quantity = qty;
        o.limit_price = limit_price;
        o.stop_price = stop_price;
        double ref = limit_price;
        auto bit = bars_.find(instrument.value);
        if (bit != bars_.end() && bit->second.size() > 0) ref = bit->second.latest().close;
        const RiskDecision d =
            risk_.evaluate(o, ref, portfolio_, kernel_.now(), open_exposure(instrument));
        if (!d.accepted) {
            kernel_.schedule(kernel_.now(), EventPriority::OrderAck,
                             OrderAckEvent{o.id, false, "risk: " + d.reason});
            return o.id;
        }
        exchange_.submit(o);
        return o.id;
    }

    void cancel_order(OrderId id) override { exchange_.cancel(id); }

    [[nodiscard]] double pending_quantity(InstrumentId id) const override {
        return exchange_.pending_quantity(id, Side::Buy) -
               exchange_.pending_quantity(id, Side::Sell);
    }

    void schedule_timer(TimestampNs when, std::uint64_t token) override {
        kernel_.schedule(when, EventPriority::Timer, TimerEvent{token});
    }

    [[nodiscard]] const PointInTimeBars& bars(InstrumentId id) const override {
        auto it = bars_.find(id.value);
        if (it == bars_.end()) throw std::out_of_range("engine: no bar feed for instrument");
        return it->second;
    }

    [[nodiscard]] const Portfolio& portfolio() const override { return portfolio_; }

    [[nodiscard]] InstrumentId instrument(const std::string& symbol) const override {
        auto id = instruments_.find(symbol);
        if (!id) throw std::out_of_range("engine: unknown symbol " + symbol);
        return *id;
    }

  private:
    [[nodiscard]] OpenExposure open_exposure(InstrumentId target) const {
        OpenExposure open;
        for (const auto& [iid, series] : bars_) {
            const InstrumentId id{iid};
            const double buy = exchange_.pending_quantity(id, Side::Buy);
            const double sell = exchange_.pending_quantity(id, Side::Sell);
            if (id == target) {
                open.buy_qty = buy;
                open.sell_qty = sell;
            } else if ((buy > 0 || sell > 0) && series.size() > 0) {
                const double cur = portfolio_.position(id).quantity;
                const double worst = std::max(std::fabs(cur + buy), std::fabs(cur - sell));
                const double extra = std::max(0.0, worst - std::fabs(cur));
                open.other_gross +=
                    portfolio_.notional(id, extra, series.latest().close, kernel_.now());
            }
        }
        return open;
    }

    Kernel& kernel_;
    BarExchangeSim& exchange_;
    Portfolio& portfolio_;
    const InstrumentMaster& instruments_;
    StandardPreTradeCheck& risk_;
    std::unordered_map<std::uint32_t, PointInTimeBars>& bars_;
    std::uint64_t next_order_{1};
};

}

Engine::Engine() : impl_(std::make_unique<Impl>()) {}
Engine::~Engine() = default;

Engine& Engine::with_instruments(InstrumentMaster master) {
    impl_->instruments = std::move(master);
    impl_->have_instruments = true;
    return *this;
}
Engine& Engine::with_bars(const std::string& symbol, std::shared_ptr<IBarReader> reader) {
    impl_->feeds.emplace_back(symbol, std::move(reader));
    return *this;
}
Engine& Engine::with_calendar(Calendar cal) {
    impl_->calendar = std::move(cal);
    return *this;
}
Engine& Engine::with_corporate_actions(CorporateActionBook book) {
    impl_->corp_actions = std::move(book);
    return *this;
}
Engine& Engine::with_strategy(std::unique_ptr<IStrategy> strategy) {
    impl_->strategy = std::move(strategy);
    return *this;
}
Engine& Engine::with_params(std::map<std::string, double> params) {
    impl_->params = std::move(params);
    return *this;
}
Engine& Engine::with_latency(std::unique_ptr<ILatencyModel> latency) {
    impl_->latency = std::move(latency);
    return *this;
}
Engine& Engine::with_slippage(std::unique_ptr<ISlippageModel> slippage) {
    impl_->slippage = std::move(slippage);
    return *this;
}
Engine& Engine::with_commission(std::unique_ptr<ICommissionModel> commission) {
    impl_->commission = std::move(commission);
    return *this;
}
Engine& Engine::with_risk_limits(const RiskLimits& limits) {
    impl_->limits = limits;
    return *this;
}
Engine& Engine::with_portfolio(PortfolioConfig cfg) {
    impl_->pf_cfg = std::move(cfg);
    return *this;
}
Engine& Engine::with_seed(std::uint64_t seed) {
    impl_->seed = seed;
    return *this;
}
Engine& Engine::with_window(TimestampNs start, TimestampNs end) {
    impl_->win_start = start;
    impl_->win_end = end;
    return *this;
}
Engine& Engine::with_event_log(const std::string& path) {
    impl_->event_log_path = path;
    return *this;
}

namespace {

void check_bars(const std::string& symbol, const std::vector<Bar>& bars) {
    for (std::size_t i = 0; i < bars.size(); ++i) {
        const Bar& b = bars[i];
        const auto fail = [&](const char* why) {
            throw std::invalid_argument("engine: " + symbol + " bar " + std::to_string(i) + ": " +
                                        why);
        };
        if (!(b.open > 0 && b.high > 0 && b.low > 0 && b.close > 0)) fail("non-positive price");
        if (!(b.volume >= 0)) fail("negative volume");
        if (i > 0 && !(bars[i - 1].ts < b.ts)) fail("timestamps must be strictly increasing");
    }
}

}

RunResult Engine::run() {
    Impl& s = *impl_;
    if (s.ran) throw std::logic_error("engine: run() may only be called once per Engine");
    if (!s.have_instruments) throw std::logic_error("engine: instruments are required");
    if (!s.strategy) throw std::logic_error("engine: a strategy is required");
    if (s.feeds.empty()) throw std::logic_error("engine: at least one bar feed is required");
    if (!s.latency) s.latency = std::make_unique<FixedLatency>(milliseconds(1));
    if (!s.slippage) s.slippage = std::make_unique<FixedBpsSlippage>(0.0);
    if (!s.commission) s.commission = std::make_unique<NoCommission>();

    // Ordered by instrument id so event order does not depend on the standard library.
    std::map<std::uint32_t, std::unique_ptr<MemoryBarReader>> readers;
    for (const auto& [symbol, reader] : s.feeds) {
        const auto id = s.instruments.find(symbol);
        if (!id) throw std::logic_error("engine: feed symbol not in instrument master: " + symbol);
        check_bars(symbol, reader->bars());
        const bool daily = reader->period().ns >= days(1).ns;
        std::vector<Bar> in_session;
        in_session.reserve(reader->bars().size());
        for (const Bar& b : reader->bars())
            if (daily ? s.calendar.is_trading_day(b.ts) : s.calendar.is_open(b.ts))
                in_session.push_back(b);
        if (!readers
                 .emplace(id->value, std::make_unique<MemoryBarReader>(std::move(in_session),
                                                                       reader->period()))
                 .second)
            throw std::logic_error("engine: more than one bar feed for symbol: " + symbol);
    }

    Kernel kernel;
    EventLogWriter log(s.event_log_path);
    kernel.set_sink(&log);

    FxRates fx(s.pf_cfg.base_currency);
    Portfolio portfolio(s.pf_cfg, s.instruments, fx);
    StandardPreTradeCheck risk(s.limits);
    BarExchangeSim exchange(kernel, s.instruments, std::move(s.latency), std::move(s.slippage));
    s.ran = true;

    std::unordered_map<std::uint32_t, PointInTimeBars> bars;
    Fnv1a64 dataset_hash;
    TimestampNs first_ts = kMaxTimestamp;
    for (const auto& [iid, reader] : readers) {
        bars.emplace(iid, PointInTimeBars{*reader});
        for (const auto& b : reader->bars()) {
            if (b.ts < s.win_start || b.ts > s.win_end) continue;
            if (b.ts < first_ts) first_ts = b.ts;
            dataset_hash.update_value(iid);
            dataset_hash.update_value(b.ts.ns);
            dataset_hash.update_value(b.open);
            dataset_hash.update_value(b.high);
            dataset_hash.update_value(b.low);
            dataset_hash.update_value(b.close);
            dataset_hash.update_value(b.volume);
            BarEvent ev;
            ev.instrument = InstrumentId{iid};
            ev.open = b.open;
            ev.high = b.high;
            ev.low = b.low;
            ev.close = b.close;
            ev.volume = b.volume;
            ev.period = reader->period();
            kernel.schedule(b.ts, EventPriority::MarketData, ev);
        }
    }
    if (first_ts == kMaxTimestamp) throw std::logic_error("engine: no bars inside the window");
    for (const auto& a : s.corp_actions.all()) {
        if (a.effective < first_ts || a.effective > s.win_end) continue;
        CorporateActionEvent ev;
        ev.instrument = a.instrument;
        ev.ratio = a.ratio;
        ev.amount = a.amount;
        switch (a.kind) {
            case CorporateAction::Kind::Split:
                ev.kind = CorporateActionEvent::Kind::Split;
                break;
            case CorporateAction::Kind::CashDividend:
                ev.kind = CorporateActionEvent::Kind::CashDividend;
                break;
            case CorporateAction::Kind::Delisting:
                ev.kind = CorporateActionEvent::Kind::Delisting;
                break;
        }
        dataset_hash.update_value(a.instrument.value);
        dataset_hash.update_value(a.effective.ns);
        dataset_hash.update_value(ev.kind);
        dataset_hash.update_value(a.ratio);
        dataset_hash.update_value(a.amount);
        kernel.schedule(a.effective, EventPriority::CorporateAction, ev);
    }

    EngineContext ctx(kernel, exchange, portfolio, s.instruments, risk, bars);
    for (const auto& [k, v] : s.params) s.strategy->set_param(k, v);

    RunResult result;
    Fnv1a64 fill_hash;
    bool debug_accounting = false;
#ifndef NDEBUG
    debug_accounting = true;
#endif
#ifdef BTOS_FORCE_ACCOUNTING_CHECKS
    debug_accounting = true;
#endif

    std::unordered_map<std::uint32_t, double> last_close;
    TimestampNs accrued_to = kNoTimestamp;

    const auto record_fill = [&](const FillEvent& f, TimestampNs ts) {
        portfolio.apply_fill(f, ts);
        // apply_fill marks at the fill price; the latest close is the better mark.
        const auto close = last_close.find(f.instrument.value);
        if (close != last_close.end()) portfolio.mark(f.instrument, close->second);
        if (debug_accounting) portfolio.check_identity(ts);
        result.fills.push_back(f);
        fill_hash.update_value(f.fill.value);
        fill_hash.update_value(f.instrument.value);
        fill_hash.update_value(f.side);
        fill_hash.update_value(f.quantity);
        fill_hash.update_value(f.price);
        fill_hash.update_value(f.commission);
    };

    kernel.subscribe([&](const Event& ev) {
        exchange.on_event(ev);
        if (const auto* bar = std::get_if<BarEvent>(&ev.payload)) {
            // Phase 1: market data and executions. The strategy runs in phase 2,
            // after every fill from this timestamp has reached the portfolio.
            if (accrued_to != kNoTimestamp && accrued_to < ev.ts)
                portfolio.accrue_financing(ev.ts - accrued_to);
            accrued_to = ev.ts;
            auto it = bars.find(bar->instrument.value);
            if (it != bars.end()) it->second.advance_to(ev.ts);
            portfolio.mark(bar->instrument, bar->close);
            last_close[bar->instrument.value] = bar->close;
            kernel.schedule(ev.ts, EventPriority::Decision, BarCloseEvent{*bar});
        } else if (const auto* close = std::get_if<BarCloseEvent>(&ev.payload)) {
            s.strategy->on_bar(ctx, close->bar);
            const double eq = portfolio.equity(ev.ts);
            risk.observe_equity(eq);
            const double exposure = eq > 0 ? portfolio.gross_exposure(ev.ts) / eq : 0.0;
            // One point per timestamp, however many instruments traded at it.
            if (!result.equity_curve.empty() && result.equity_curve.back().first == ev.ts) {
                result.equity_curve.back().second = eq;
                result.exposure_curve.back().second = exposure;
            } else {
                result.equity_curve.emplace_back(ev.ts, eq);
                result.exposure_curve.emplace_back(ev.ts, exposure);
            }
        } else if (const auto* fill = std::get_if<FillEvent>(&ev.payload)) {
            FillEvent f = *fill;
            const Instrument& inst = s.instruments.get(f.instrument);
            f.commission = s.commission->commission(f.quantity, f.price, inst.multiplier);
            record_fill(f, ev.ts);
            s.strategy->on_fill(ctx, f);
        } else if (const auto* ca = std::get_if<CorporateActionEvent>(&ev.payload)) {
            const auto close = last_close.find(ca->instrument.value);
            if (ca->kind == CorporateActionEvent::Kind::Delisting) {
                // Settle any open position at the delisting price, or the last close.
                const double qty = portfolio.position(ca->instrument).quantity;
                const double px = ca->amount > 0              ? ca->amount
                                  : close != last_close.end() ? close->second
                                                              : 0.0;
                if (std::fabs(qty) > 1e-9 && px > 0) {
                    last_close[ca->instrument.value] = px;
                    FillEvent f;
                    f.fill = exchange.allocate_fill_id();
                    f.instrument = ca->instrument;
                    f.side = qty > 0 ? Side::Sell : Side::Buy;
                    f.quantity = std::fabs(qty);
                    f.price = px;
                    record_fill(f, ev.ts);
                }
            } else {
                if (ca->kind == CorporateActionEvent::Kind::Split && ca->ratio > 0 &&
                    close != last_close.end())
                    close->second /= ca->ratio;
                portfolio.apply_corporate_action(*ca, ev.ts);
                if (debug_accounting && ca->kind == CorporateActionEvent::Kind::Split)
                    portfolio.check_identity(ev.ts);
            }
        } else if (const auto* timer = std::get_if<TimerEvent>(&ev.payload)) {
            s.strategy->on_timer(ctx, timer->token);
        }
    });

    s.strategy->on_start(ctx);
    result.events_dispatched = kernel.run(s.win_end);
    s.strategy->on_stop(ctx);
    log.close();

    result.event_log_hash = log.digest();
    result.fill_log_hash = fill_hash.digest();
    result.final_state = portfolio.serialize_state();
    result.final_equity =
        result.equity_curve.empty() ? s.pf_cfg.initial_capital : result.equity_curve.back().second;
    result.dataset_hash = to_hex(dataset_hash.digest());

    Fnv1a64 run_id;
    run_id.update_value(s.seed);
    run_id.update_value(dataset_hash.digest());
    run_id.update_value(result.event_log_hash);
    run_id.update_value(result.fill_log_hash);
    run_id.update(result.final_state);
    run_id.update_value(s.pf_cfg.initial_capital);
    for (const auto& [name, value] : s.params) {
        run_id.update(name);
        run_id.update_value(value);
    }
    result.run_id = to_hex(run_id.digest());
    return result;
}

}
