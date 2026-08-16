#!/usr/bin/env python3
"""
plot_results.py — Performance comparison plots from benchmark CSVs.

Reads CSVs from:
    metrics/

Writes plots to:
    metrics/plots/

Plots produced:
    1_latency_violin.png
    2_latency_histogram.png
    3_latency_summary_bar.png
    4_memory_vmrss.png
    5_memory_pss.png
    6_memory_cpu.png
    7_combined_dashboard.png
"""

import csv
from pathlib import Path
import numpy as np
import matplotlib.pyplot as plt

# directories
PROJECT_ROOT = Path(__file__).resolve().parent.parent
METRICS = PROJECT_ROOT / "metrics"
PLOTS = METRICS / "plots"
PLOTS.mkdir(parents=True, exist_ok=True)

SERVERS = ["fork", "thread", "nonblocking"]

COLORS = {
    "fork": "#e74c3c",
    "thread": "#27ae60",
    "nonblocking": "#2980b9",
}

LABELS = {
    "fork": "Fork",
    "thread": "Thread",
    "nonblocking": "Non-blocking",
}

MAX_N = 10


# -----------------------------------------------------------
# CSV loaders
# -----------------------------------------------------------

def load_lat_raw(server):
    path = METRICS / f"{server}_latency_raw.csv"
    if not path.exists():
        return []
    data = []
    with open(path) as f:
        for row in csv.DictReader(f):
            data.append(float(row["delivery_ms"]))
    return data


def load_lat_summary(server):
    path = METRICS / f"{server}_latency_summary.csv"
    if not path.exists():
        return None
    with open(path) as f:
        rows = list(csv.DictReader(f))
    if not rows:
        return None
    r = rows[0]
    return {
        "avg": float(r["avg_ms"]),
        "std": float(r["std_ms"]),
        "p95": float(r["p95_ms"])
    }


def load_memory(server):
    path = METRICS / f"{server}_memory.csv"
    if not path.exists():
        return []

    rows = []
    with open(path) as f:
        for r in csv.DictReader(f):
            rows.append({
                "n": int(r["n"]),
                "vmrss": int(r["vmrss_kb"]),
                "pss": int(r["pss_kb"]),
                "cpu": float(r["cpu_pct"])
            })
    return rows


def save(fig, name):
    out = PLOTS / name
    fig.savefig(out, dpi=150, bbox_inches="tight")
    plt.close(fig)
    print("saved", out)


# -----------------------------------------------------------
# Latency violin plot
# -----------------------------------------------------------

def plot_violin():

    data = []
    labels = []
    colors = []

    for s in SERVERS:
        d = load_lat_raw(s)
        if d:
            data.append(d)
            labels.append(LABELS[s])
            colors.append(COLORS[s])

    if not data:
        return

    fig, ax = plt.subplots(figsize=(8,6))

    parts = ax.violinplot(data, showmedians=True)

    for body, c in zip(parts['bodies'], colors):
        body.set_facecolor(c)
        body.set_alpha(0.5)

    ax.set_xticks(range(1, len(labels)+1))
    ax.set_xticklabels(labels)

    ax.set_ylabel("Latency (ms)")
    ax.set_title("Latency distribution")

    save(fig, "1_latency_violin.png")


# -----------------------------------------------------------
# Histogram comparison
# -----------------------------------------------------------

def plot_histogram():

    fig, ax = plt.subplots(figsize=(8,6))

    for s in SERVERS:
        data = load_lat_raw(s)
        if data:
            ax.hist(data, bins=30,
                    alpha=0.5,
                    color=COLORS[s],
                    label=LABELS[s])

    ax.set_xlabel("Latency (ms)")
    ax.set_ylabel("Count")
    ax.set_title("Latency histogram")
    ax.legend()

    save(fig, "2_latency_histogram.png")


# -----------------------------------------------------------
# Latency summary bar
# -----------------------------------------------------------

def plot_latency_bar():

    servers = []
    avg = []
    std = []
    p95 = []

    for s in SERVERS:
        d = load_lat_summary(s)
        if d:
            servers.append(s)
            avg.append(d["avg"])
            std.append(d["std"])
            p95.append(d["p95"])

    if not servers:
        return

    x = np.arange(len(servers))

    fig, ax = plt.subplots(figsize=(8,6))

    ax.bar(x, avg,
           yerr=std,
           color=[COLORS[s] for s in servers],
           alpha=0.7)

    ax.scatter(x, p95, color="black", label="P95")

    ax.set_xticks(x)
    ax.set_xticklabels([LABELS[s] for s in servers])

    ax.set_ylabel("Latency (ms)")
    ax.set_title("Latency comparison")
    ax.legend()

    save(fig, "3_latency_summary_bar.png")


# -----------------------------------------------------------
# Memory plots
# -----------------------------------------------------------

def plot_memory(metric, filename, ylabel):

    fig, ax = plt.subplots(figsize=(8,6))

    for s in SERVERS:
        rows = load_memory(s)

        if rows:
            x = [r["n"] for r in rows]

            if metric == "vmrss":
                y = [r["vmrss"]/1024 for r in rows]
            elif metric == "pss":
                y = [r["pss"]/1024 for r in rows]
            else:
                y = [r["cpu"] for r in rows]

            ax.plot(x, y,
                    marker="o",
                    label=LABELS[s],
                    color=COLORS[s])

    ax.set_xlabel("Clients")
    ax.set_ylabel(ylabel)
    ax.set_xticks(range(1, MAX_N+1))
    ax.legend()

    save(fig, filename)


# -----------------------------------------------------------
# Combined dashboard
# -----------------------------------------------------------

def plot_dashboard():

    fig, axes = plt.subplots(2,2, figsize=(12,10))

    # latency violin
    data = [load_lat_raw(s) for s in SERVERS]
    axes[0,0].violinplot(data)
    axes[0,0].set_title("Latency distribution")

    # memory
    for s in SERVERS:
        rows = load_memory(s)
        if rows:
            axes[0,1].plot(
                [r["n"] for r in rows],
                [r["vmrss"]/1024 for r in rows],
                label=LABELS[s]
            )

    axes[0,1].set_title("Memory usage")
    axes[0,1].legend()

    # cpu
    for s in SERVERS:
        rows = load_memory(s)
        if rows:
            axes[1,0].plot(
                [r["n"] for r in rows],
                [r["cpu"] for r in rows],
                label=LABELS[s]
            )

    axes[1,0].set_title("CPU usage")

    # histogram
    for s in SERVERS:
        data = load_lat_raw(s)
        if data:
            axes[1,1].hist(data, bins=30, alpha=0.5)

    axes[1,1].set_title("Latency histogram")

    plt.tight_layout()

    save(fig, "7_combined_dashboard.png")


# -----------------------------------------------------------
# main
# -----------------------------------------------------------

def main():

    print("Reading CSVs from:", METRICS)

    plot_latency_bar()
    plot_memory("vmrss", "4_memory_vmrss.png", "VmRSS (MB)")
    plot_memory("pss", "5_memory_pss.png", "PSS (MB)")
    plot_memory("cpu", "6_memory_cpu.png", "CPU %")


    print("All plots saved to:", PLOTS)


if __name__ == "__main__":
    main()