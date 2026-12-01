"""Build each component independently, then run the component CTest tests."""
import argparse
import subprocess


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("build")
    parser.add_argument("--with-regression", action="store_true")
    args = parser.parse_args()
    targets = [f"fovelle_architecture_{name}"
               for name in ("async", "core", "platform", "viewport", "thumbnail", "conversion")]
    targets += ["fovelle_imageloader_lifecycle_tests", "fovelle_scrollhelper_tests"]
    for target in targets:
        subprocess.run(["cmake", "--build", args.build, "--target", target], check=True)
    subprocess.run(["ctest", "--test-dir", args.build, "--output-on-failure",
                    "-L", "architecture"], check=True)
    if args.with_regression:
        subprocess.run(["cmake", "--build", args.build], check=True)
        subprocess.run(["ctest", "--test-dir", args.build, "--output-on-failure"],
                       check=True)


if __name__ == "__main__":
    main()
