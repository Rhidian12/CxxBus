from os import path
import subprocess
import shutil
import json
import pathlib
import matplotlib.pyplot as plt


def process_benchmark_output(filename: str) -> tuple[list[str], list[float]]:
    """
    processes a benchmark file as produced by GoogleBenchmark (JSON) and returns a list of benchmarks ran by name
    and a list of times of the benchmarks
    """
    with open(filename, "r") as f:
        data = json.loads(f.read())

    benchmark_names: list[str] = [
        benchmark["name"][
            benchmark["name"].find("_") + 1 : benchmark["name"].find("/")
        ]  # Strip the 'CxxBus_' / 'SDBus_' prefix
        for benchmark in data["benchmarks"]  # Loop over all benchmarks
        if "median" in benchmark["name"]  # Only grab the medians
        # and benchmark["name"][
        #     benchmark["name"].find("_") + 1 : benchmark["name"].find("/")
        # ]
        # not in names
    ]

    benchmark_times: list[float] = [
        benchmark["real_time"]  # Grab the wall-time
        for benchmark in data["benchmarks"]  # Loop over all benchmarks
        if "median" in benchmark["name"]  # Only grab the medians
    ]

    return (benchmark_names, benchmark_times)


def configure_cxxbus() -> None:
    # Configure the project in Release mode for running benchmarks
    shutil.rmtree("build")
    subprocess.run(
        [
            "cmake",
            "-DCMAKE_CXX_COMPILER=/usr/bin/clang++",
            "-DCMAKE_BUILD_TYPE=Release",
            "-DCXXBUS_ENABLE_BENCHMARKS=ON",
            "-DCXXBUS_LOGLEVEL=OFF",
            "-G",
            "Ninja",
            "-S",
            ".",
            "-B",
            "build",
        ],
        check=True,
    )


def build_benchmark(binary_to_build: str) -> None:
    subprocess.run(
        ["cmake", "--build", "build", "--target", binary_to_build], check=True
    )


def run_benchmarks(
    binary_to_run: str, output_filename: str
) -> tuple[list[str], list[float]]:
    build_benchmark(binary_to_run)

    subprocess.run(
        [
            f"./build/bin/{binary_to_run}",
            "--benchmark_repetitions=20",
            "--benchmark_report_aggregates_only=true",
            "--benchmark_out_format=json",
            f"--benchmark_out={output_filename}",
        ],
        check=True,
    )

    benchmark_names, benchmark_times = process_benchmark_output(output_filename)
    pathlib.Path(output_filename).unlink()
    return (benchmark_names, benchmark_times)


def create_graph(
    output: str,
    title: str,
    cxxbus_benchmarks: tuple[list[str], list[float]],
    sdbus_benchmarks: tuple[list[str], list[float]],
) -> None:
    fig, ax = plt.subplots(figsize=(12, 6))

    assert cxxbus_benchmarks[0] == sdbus_benchmarks[0], (
        "Every CxxBus benchmark should have an identically-named SDBus counterpart"
    )
    benchmark_names = cxxbus_benchmarks[0]
    benchmark_times = [
        cxxbus_benchmarks[1],
        sdbus_benchmarks[1],
    ]  # Coalesce the 2 lists into 1

    list_range = list(range(len(benchmark_names)))
    width_per_bar = 0.8 / 2

    for i in range(2):
        offset = (i - (2 - 1) / 2) * width_per_bar
        positions = [pos + offset for pos in list_range]
        bar = ax.bar(
            positions,
            benchmark_times[i],
            width_per_bar,
            label="CxxBus" if i == 0 else "SDBus",
        )
        ax.bar_label(
            bar,
            labels=[f"{t:.0f} ns" for t in benchmark_times[i]],
            padding=2,
            fontsize=7,
        )

    ax.set_xticks(list_range)
    ax.set_xticklabels(benchmark_names, rotation=45, ha="right")
    ax.set_ylabel("Real time (nanoseconds)")
    # ax.set_yscale("log")
    ax.legend(title=title)
    plt.setp(ax.get_xticklabels(), rotation=45, ha="right")

    fig.tight_layout()
    fig.savefig(output)


def main():
    configure_cxxbus()

    # Run the CxxBus and SDBus Benchmarks
    create_graph(
        "results.png",
        "CxxBus vs SDBus benchmarks",
        run_benchmarks("benchmark_cxxbus", "cxxbus_results.json"),
        run_benchmarks("benchmark_sdbus", "sdbus_results.json"),
    )

    # Run the large CxxBus and SDBus Benchmarks
    create_graph(
        "results_large.png",
        "CxxBus vs SDBus Large benchmarks",
        run_benchmarks("benchmark_large_cxxbus", "cxxbus_results.json"),
        run_benchmarks("benchmark_large_sdbus", "sdbus_results.json"),
    )


if __name__ == "__main__":
    main()
