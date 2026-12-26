// One test per defect found in review; each failed before its fix.
#include <gtest/gtest.h>

#include <memory>
#include <set>

#include "btos/analytics/metrics.hpp"
#include "btos/data/synthetic.hpp"
#include "btos/engine.hpp"
#include "btos/strategy/reference.hpp"

using namespace std;
using namespace btos;

namespace {

constexpr int64_t kDayNs = 86'400'000'000'000LL;
const InstrumentId kId{1};

InstrumentMaster master(double multiplier = 1.0) {
    InstrumentMaster m;
    Instrument i;
    i.id = kId;
    i.symbol = "S";
    i.multiplier = multiplier;
    i.listing = TimestampNs{0};
    m.add(i);
    return m;
}

Bar bar(int day, double o, double h, double l, double c) {
    return Bar{TimestampNs{day * kDayNs}, o, h, l, c, 1e6};
}

vector<Bar> flat(int n, double px = 100) {
    vector<Bar> v;
    for (int d = 1; d <= n; ++d) v.push_back(bar(d, px, px, px, px));
    return v;
}

struct Script final : IStrategy {
    function<void(StrategyContext&, int)> fn;
    int i{0};
    explicit Script(function<void(StrategyContext&, int)> f) : fn(std::move(f)) {}
    void on_bar(StrategyContext& c, const BarEvent&) override { fn(c, i++); }
    string name() const override { return "script"; }
};

struct Opts {
    RiskLimits limits{};
    CorporateActionBook actions{};
    PortfolioConfig portfolio{};
    double multiplier{1.0};
    TimestampNs end{kMaxTimestamp};
};

RunResult run(const vector<Bar>& bars, unique_ptr<IStrategy> strategy, const Opts& s = {}) {
    Engine e;
    e.with_instruments(master(s.multiplier))
        .with_bars("S", make_shared<MemoryBarReader>(bars, seconds(86400)))
        .with_strategy(std::move(strategy))
        .with_risk_limits(s.limits)
        .with_portfolio(s.portfolio)
        .with_corporate_actions(s.actions)
        .with_window(kNoTimestamp, s.end);
    return e.run();
}

RunResult script(const vector<Bar>& bars, function<void(StrategyContext&, int)> f,
                 const Opts& s = {}) {
    return run(bars, make_unique<Script>(std::move(f)), s);
}

void buy(StrategyContext& c, double qty) { c.submit_order(kId, Side::Buy, OrderType::Market, qty); }

double net(const RunResult& r) {
    double q = 0;
    for (const auto& f : r.fills) q += f.quantity * sign(f.side);
    return q;
}

}

TEST(Regression, StrategySeesFillsBeforeDeciding) {
    const auto r = run(flat(10), make_unique<VectorizedSignalStrategy>(
                                     "S", [](const vector<double>&) { return 100.0; }));
    ASSERT_EQ(r.fills.size(), 1u);
    EXPECT_DOUBLE_EQ(net(r), 100.0);
}

TEST(Regression, BuyStopLimitCannotFillBelowItsStop) {
    const vector<Bar> bars{bar(1, 100, 101, 99, 100), bar(2, 100, 106, 99, 104),
                           bar(3, 104, 105, 103, 104)};
    const auto r = script(bars, [](auto& c, int i) {
        if (i == 0) c.submit_order(kId, Side::Buy, OrderType::StopLimit, 10, 107, 105);
    });
    ASSERT_EQ(r.fills.size(), 1u);
    EXPECT_DOUBLE_EQ(r.fills[0].price, 105.0);
}

TEST(Regression, ClosingSellIsNotBlockedByLeverageLimit) {
    Opts s;
    s.limits.max_gross_leverage = 1.0;
    s.portfolio.initial_capital = 10'000;
    const auto r = script(
        flat(5),
        [](auto& c, int i) {
            if (i == 0) buy(c, 90);
            if (i == 2) c.submit_order(kId, Side::Sell, OrderType::Market, 90);
        },
        s);
    EXPECT_DOUBLE_EQ(net(r), 0.0);
    EXPECT_EQ(r.fills.size(), 2u);
}

TEST(Regression, PendingOrdersCountTowardsLimits) {
    Opts s;
    s.limits.max_gross_leverage = 1.0;
    s.portfolio.initial_capital = 10'000;
    const auto r = script(
        flat(5),
        [](auto& c, int i) {
            if (i == 0) {
                buy(c, 90);
                buy(c, 90);
            }
        },
        s);
    EXPECT_DOUBLE_EQ(net(r), 90.0);
}

TEST(Regression, RiskLimitsApplyContractMultiplier) {
    Opts s;
    s.limits.max_position_value = 20'000;
    s.multiplier = 50;
    const auto r = script(flat(4), [](auto& c, int i) { if (i == 0) buy(c, 100); }, s);
    EXPECT_TRUE(r.fills.empty());
}

TEST(Regression, DelistingSettlesPositionAndBlocksTrading) {
    Opts s;
    s.actions.add({CorporateAction::Kind::Delisting, kId, TimestampNs{3 * kDayNs}, 1, 80});
    const auto r = script(
        flat(6),
        [](auto& c, int i) {
            if (i == 0) buy(c, 10);
            if (i == 4) buy(c, 10);
        },
        s);
    ASSERT_EQ(r.fills.size(), 2u);
    EXPECT_DOUBLE_EQ(r.fills[1].price, 80.0);
    EXPECT_DOUBLE_EQ(net(r), 0.0);
    EXPECT_DOUBLE_EQ(r.final_equity, 1'000'000.0 - 200.0);
}

TEST(Regression, SplitAdjustsRestingOrders) {
    Opts s;
    s.actions.add({CorporateAction::Kind::Split, kId, TimestampNs{3 * kDayNs}, 2, 0});
    auto bars = flat(5);
    for (int i = 2; i < 5; ++i) bars[static_cast<size_t>(i)] = bar(i + 1, 50, 50, 50, 50);
    const auto r = script(
        bars,
        [](auto& c, int i) {
            if (i == 0) c.submit_order(kId, Side::Buy, OrderType::Limit, 10, 90);
        },
        s);
    EXPECT_TRUE(r.fills.empty());
}

TEST(Regression, BorrowCostIsCharged) {
    Opts s;
    s.portfolio.initial_capital = 10'000;
    s.portfolio.borrow_rate_annual = 0.10;
    const auto r = script(flat(366), [](auto& c, int i) { if (i == 0) buy(c, 1000); }, s);
    // About 90k borrowed for a year at 10%.
    EXPECT_LT(r.final_equity, 1'500.0);
    EXPECT_GT(r.final_equity, 0.0);
}

TEST(Regression, FillsOnTheLastBarOfAWindowAreKept) {
    Opts s;
    const auto bars = flat(3);
    s.end = bars[1].ts;
    const auto r = script(bars, [](auto& c, int i) { if (i == 0) buy(c, 10); }, s);
    EXPECT_EQ(r.fills.size(), 1u);
}

TEST(Regression, SyntheticDailyVolatilityMatchesRequest) {
    mt19937_64 rng(1);
    GbmParams p;
    p.sigma = 0.2;
    const auto bars = generate_gbm_bars(rng, p, TimestampNs{0}, days(1), 20'000);
    double sum = 0, sq = 0;
    for (size_t i = 1; i < bars.size(); ++i) {
        const double r = log(bars[i].close / bars[i - 1].close);
        sum += r;
        sq += r * r;
    }
    const double n = static_cast<double>(bars.size() - 1);
    EXPECT_NEAR(sqrt((sq - sum * sum / n) / (n - 1)) * sqrt(252.0), 0.2, 0.01);
}

TEST(Regression, MonthlyReturnsCompoundToTotal) {
    vector<pair<TimestampNs, double>> equity;
    double x = 100;
    for (int d = 0; d < 90; ++d) {
        equity.emplace_back(TimestampNs{d * kDayNs}, x);
        if (d == 30 || d == 58) x *= 1.10;
    }
    const auto m = compute_metrics(equity, {}, {}, {}, {});
    double c = 1;
    for (const auto& [month, r] : m.returns_by_month) c *= 1 + r;
    EXPECT_NEAR(c - 1, m.total_return, 1e-12);
}

TEST(Regression, CommissionChangesRunId) {
    const auto go = [](double bps) {
        Engine e;
        e.with_instruments(master())
            .with_bars("S", make_shared<MemoryBarReader>(flat(5), seconds(86400)))
            .with_strategy(make_unique<Script>([](auto& c, int i) { if (i == 0) buy(c, 10); }))
            .with_commission(make_unique<BpsCommission>(bps));
        return e.run();
    };
    EXPECT_NE(go(0).run_id, go(500).run_id);
}

TEST(Regression, EngineRejectsASecondRun) {
    Engine e;
    e.with_instruments(master())
        .with_bars("S", make_shared<MemoryBarReader>(flat(3), seconds(86400)))
        .with_strategy(make_unique<Script>([](auto&, int) {}));
    e.run();
    EXPECT_THROW(e.run(), logic_error);
}

TEST(Regression, InvalidInputsAreRejected) {
    auto unsorted = flat(3);
    swap(unsorted[0], unsorted[1]);
    EXPECT_THROW(script(unsorted, [](auto&, int) {}), invalid_argument);
    MaCrossoverStrategy typo("S");
    EXPECT_THROW(typo.set_param("fats", 5), invalid_argument);
    auto inverted = make_unique<MaCrossoverStrategy>("S");
    inverted->set_param("fast", 50);
    inverted->set_param("slow", 10);
    EXPECT_THROW(run(flat(3), std::move(inverted)), invalid_argument);
}

TEST(Regression, CalendarExcludesNonTradingDays) {
    Engine e;
    int seen = 0;
    e.with_instruments(master())
        .with_bars("S", make_shared<MemoryBarReader>(flat(14), seconds(86400)))
        .with_calendar(Calendar::weekday_session(seconds(48'600), seconds(72'000)))
        .with_strategy(make_unique<Script>([&](auto&, int) { ++seen; }));
    e.run();
    EXPECT_EQ(seen, 10);
}
