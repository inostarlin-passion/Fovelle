"""Shared checks for the local tools used by both GitHub Actions build profiles."""
import json
from pathlib import Path


def local_tool_checks(repo: Path) -> dict[str, bool]:
    gh = repo / ".github"
    build, release = [(gh / "workflows" / (name + ".yml")).read_text() for name in ("build", "release")]
    selector = (gh / "scripts/local-tools.sh").read_text()
    policy = json.loads((gh / "ci-environment.json").read_text())
    validator = (gh / "scripts/verify_environment.py").read_text()
    packages = (gh / "requirements-ci.txt").read_text().splitlines()
    provisioned = all(
        0 <= workflow.find("bash .github/scripts/local-tools.sh")
        < workflow.find("verify_environment.py --lane main")
        < workflow.find("cmake -S .")
        for workflow in (build, release)
    )
    return {
        "clang_tidy": provisioned
        and f"clang-tidy=={policy['llvm']}" in packages
        and "clang-tidy" in selector
        and "['clang-tidy', '--version']" in validator
        and "expected['clang_tidy'] = policy['llvm']" in validator
        and all(f"-DCMAKE_{lang}_CLANG_TIDY=clang-tidy" in build for lang in ("CXX", "OBJCXX")),
        "ghostscript": provisioned
        and "test -x /opt/homebrew/bin/gs" in selector
        and all("package-macos-release.sh" in workflow for workflow in (build, release))
        and "FOVELLE_GHOSTSCRIPT_FORCE_SOURCE=true" in (repo / "dist/scripts/package-macos-release.sh").read_text(),
    }
