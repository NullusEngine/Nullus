"""Run the full GoogleTest executable in isolated CTest workers."""

from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import sys


def main():
    executable, build_dir, max_workers = sys.argv[1:]
    # A caller selecting cases, shards or a single output file owns the run.
    single_run_options = (
        "GTEST_FILTER", "GTEST_TOTAL_SHARDS", "GTEST_SHARD_INDEX",
        "GTEST_SHARD_STATUS_FILE", "GTEST_OUTPUT", "GTEST_LIST_TESTS",
    )
    if any(key in os.environ for key in single_run_options):
        return subprocess.call([executable])

    # Scale the target's budget down on smaller machines.
    count = min(int(max_workers), max(1, (os.cpu_count() or 1) // 4))
    # Deep artifact paths must still fit the Windows file APIs used by the loaders.
    group = Path(executable).stem.lower().removeprefix("nullus").removesuffix("tests")
    temp_root = Path(os.environ.get("NLS_TEST_TEMP_DIR") or Path(build_dir) / "tmp")

    def run_shard(index):
        env = dict(
            os.environ,
            GTEST_TOTAL_SHARDS=str(count),
            GTEST_SHARD_INDEX=str(index),
            NLS_TEST_TEMP_DIR=str(temp_root / f"{group}-{index}"),
        )
        prefix = f"[{index + 1}/{count}] ".encode()
        with subprocess.Popen(
            [executable], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT
        ) as child:
            for line in child.stdout:
                sys.stdout.buffer.write(prefix + line)
            result = child.wait()
        print(f"Shard {index + 1}/{count} exited with {result}", flush=True)
        return result

    with ThreadPoolExecutor(max_workers=count) as workers:
        results = list(workers.map(run_shard, range(count)))
    return int(any(results))


if __name__ == "__main__":
    sys.exit(main())
