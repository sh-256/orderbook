"""Order-book imbalance vs the next mid-price move, from replayed NASDAQ ITCH data.

Input: CSVs written by `itch_replay --track SYMBOL --out FILE` - one row per change of the
top of book during regular hours (09:30-16:00 ET): timestamp_ns, bid/ask price (1/10000 $), sizes.

For every top-of-book state the queue imbalance is
    I = (bid_size - ask_size) / (bid_size + ask_size)        in [-1, 1]
and the label is the direction of the NEXT change of the mid price (up or down). The question
is how much the visible queues at the touch say about which way the price moves next.

Only one-tick spreads are used ($0.01): then a mid move requires one queue to be consumed or
the spread to open, which is where imbalance is meaningful. This is a descriptive, in-sample
statistic for one day, not a trading strategy: it ignores the spread, fees and latency.

usage: python scripts/imbalance_study.py data/AAPL_top.csv data/MSFT_top.csv --out docs/imbalance
"""

import argparse
import pathlib

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np
import pandas as pd

TICK = 100  # $0.01 in ITCH price units
BINS = np.linspace(-1.0, 1.0, 11)
# Reference palette, categorical slots 1 and 2 (validated: CVD dE 26.6, normal-vision dE 35.2).
COLORS = ["#257de0", "#f47230"]
MARKERS = ["o", "s"]
TEXT, TEXT_2, GRID = "#1f1f1f", "#6b6b6b", "#e6e6e6"


def load(path: pathlib.Path) -> pd.DataFrame:
    df = pd.read_csv(path)
    df = df[(df.bid_size > 0) & (df.ask_size > 0) & (df.ask_price > df.bid_price)].copy()
    df["mid"] = (df.bid_price + df.ask_price) / 2
    df["spread"] = df.ask_price - df.bid_price
    df["imbalance"] = (df.bid_size - df.ask_size) / (df.bid_size + df.ask_size)

    # Label each state with the direction of the next mid change: group consecutive equal mids,
    # then compare each group's mid with the following group's.
    group = (df.mid != df.mid.shift()).cumsum()
    group_mid = df.groupby(group).mid.first()
    next_mid = group_mid.shift(-1)
    df["next_move"] = np.sign(group.map(next_mid) - df.mid)
    return df.dropna(subset=["next_move"])


def summarize(df: pd.DataFrame) -> tuple[pd.DataFrame, dict]:
    one_tick = df[df.spread == TICK]
    bins = pd.cut(one_tick.imbalance, BINS, include_lowest=True)
    table = one_tick.groupby(bins, observed=False).agg(states=("next_move", "size"),
                                                       p_up=("next_move", lambda s: (s > 0).mean()))
    signal = one_tick[one_tick.imbalance != 0]
    hit = (np.sign(signal.imbalance) == signal.next_move).mean()
    strong = signal[signal.imbalance.abs() >= 0.6]
    stats = {
        "states": len(df),
        "one_tick_share": len(one_tick) / len(df),
        "mid_changes": int((df.mid != df.mid.shift()).sum() - 1),
        "hit_rate": hit,
        "strong_hit_rate": (np.sign(strong.imbalance) == strong.next_move).mean(),
        "strong_share": len(strong) / len(signal),
    }
    return table, stats


def plot(results: dict, out: pathlib.Path) -> None:
    fig, ax = plt.subplots(figsize=(8, 5), dpi=150)
    centers = (BINS[:-1] + BINS[1:]) / 2
    ax.axhline(0.5, color=TEXT_2, linewidth=1, linestyle=(0, (4, 3)), zorder=1)
    ax.text(-1.0, 0.505, "coin flip", color=TEXT_2, fontsize=9, va="bottom")

    for i, (symbol, (table, _)) in enumerate(results.items()):
        ax.plot(centers, table.p_up.values, color=COLORS[i], linewidth=2, marker=MARKERS[i], markersize=7,
                markeredgecolor="white", markeredgewidth=1.5, zorder=3, label=symbol)
        # Direct label at the line end, in text ink; the marker beside it carries the colour.
        ax.annotate(symbol, (centers[-1], table.p_up.values[-1]), xytext=(10, -12 * i), textcoords="offset points",
                    color=TEXT, fontsize=10, fontweight="bold", va="center")

    ax.set_xlim(-1.05, 1.2)
    ax.set_ylim(0, 1)
    ax.set_xticks(np.linspace(-1, 1, 5))
    ax.yaxis.set_major_formatter(matplotlib.ticker.PercentFormatter(1.0, decimals=0))
    ax.set_xlabel("Queue imbalance at the touch  (bid size - ask size) / (bid size + ask size)", color=TEXT_2)
    ax.set_ylabel("Probability next mid move is up", color=TEXT_2)
    ax.set_title("Top-of-book imbalance predicts the next price move\nNASDAQ ITCH, 30 Jan 2019, regular hours, one-tick spread",
                 color=TEXT, fontsize=11, loc="left")
    ax.grid(axis="y", color=GRID, linewidth=0.8)
    ax.set_axisbelow(True)
    for side in ("top", "right"):
        ax.spines[side].set_visible(False)
    for side in ("left", "bottom"):
        ax.spines[side].set_color(GRID)
    ax.tick_params(colors=TEXT_2)
    ax.legend(frameon=False, loc="upper left", bbox_to_anchor=(0.0, 0.93))
    fig.tight_layout()
    fig.savefig(out.with_suffix(".png"))


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("csv", nargs="+", type=pathlib.Path)
    parser.add_argument("--out", type=pathlib.Path, default=pathlib.Path("docs/imbalance"))
    args = parser.parse_args()

    results = {}
    for path in args.csv:
        symbol = path.stem.split("_")[0]
        results[symbol] = summarize(load(path))

    lines = ["| Imbalance bin | " + " | ".join(f"{s} P(up) | {s} states" for s in results) + " |",
             "|---|" + "---:|---:|" * len(results)]
    first = next(iter(results.values()))[0]
    for b in first.index:
        cells = [f"{results[s][0].loc[b, 'p_up']:.1%} | {results[s][0].loc[b, 'states']:,}" for s in results]
        lines.append(f"| {b} | " + " | ".join(cells) + " |")
    lines.append("")
    for s, (_, st) in results.items():
        lines.append(f"**{s}**: {st['states']:,} top-of-book states, {st['mid_changes']:,} mid changes, "
                     f"{st['one_tick_share']:.0%} at one-tick spread. sign(I) predicts the next move "
                     f"{st['hit_rate']:.1%} of the time; {st['strong_hit_rate']:.1%} when |I| >= 0.6 "
                     f"({st['strong_share']:.0%} of states).")
    report = "\n".join(lines)
    print(report)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.with_suffix(".md").write_text(report + "\n")
    plot(results, args.out)


if __name__ == "__main__":
    main()
