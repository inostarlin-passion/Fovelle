"""Run every registered test in the default local build within 15 seconds."""

import argparse
import os
from pathlib import Path

from run_fast_tests import run_command


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build_directory", type=Path)
    args = parser.parse_args()
    build = args.build_directory.resolve()
    if not (build / "CTestTestfile.cmake").is_file():
        parser.error(f"{build} is not a configured CTest build directory")

    output = build / "test-results" / "local"
    budget = 15
    command = ["ctest", "--test-dir", str(build), "-j", "1", "--no-tests=error",
               "--output-on-failure"]
    result = run_command("ctest", command, os.environ.copy(), output, timeout=budget)
    print((output / "ctest.log").read_text(), end="")
    if error := result.get("error"):
        print(error)
    elapsed = result["elapsed_seconds"]
    print(f"Local elapsed time: {elapsed:.3f} s (budget: < {budget} s, {result['status']})")
    return int(result["status"] != "passed" or elapsed >= budget)


if __name__ == "__main__":
    raise SystemExit(main())
