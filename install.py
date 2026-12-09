#!/usr/bin/env python3
"""Build with iiSDKBuilder, run CTest, then install to an explicit prefix."""
import argparse
import json
from pathlib import Path
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--prefix", required=True, help="Destination chosen by the caller")
    parser.add_argument("--builder", default="iisdk-builder", help="Path to the iiSDKBuilder executable")
    parser.add_argument("--jobs", type=int, default=2, help="Maximum concurrent compiler jobs")
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    project = Path(__file__).resolve().parent
    subprocess.run([args.builder, "build", "--mode", "library", "--project", str(project),
                    "--platform", "host", "--jobs", str(args.jobs)], check=True)
    report = json.loads((project / "build" / "iiSDKBuilder" / "report.json").read_text(encoding="utf-8"))
    kits = report.get("kits", [])
    if not report.get("succeeded") or len(kits) != 1:
        raise RuntimeError("iiSDKBuilder did not produce one successful host kit")
    installs = [step for step in kits[0]["steps"] if step["phase"] == "install" and step["status"] == "succeeded"]
    if len(installs) != 1 or not installs[0]["arguments"][-1].endswith("cmake_install.cmake"):
        raise RuntimeError("iiSDKBuilder did not report an installable build tree")
    build = str(Path(installs[0]["arguments"][-1]).parent)
    subprocess.run(["cmake", "-S", str(project), "-B", build, "-DBUILD_TESTING=ON"], check=True)
    subprocess.run(["cmake", "--build", build, "--config", "Release", "--parallel", str(args.jobs)], check=True)
    subprocess.run(["ctest", "--test-dir", build, "--build-config", "Release", "--output-on-failure"], check=True)
    subprocess.run(["cmake", "--install", build, "--config", "Release", "--prefix", args.prefix], check=True)


if __name__ == "__main__":
    main()
