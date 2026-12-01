"""Source inventory for legacy cross-capability Cocoa checks."""
from pathlib import Path
import subprocess


IMPLEMENTATIONS = (
    "src/cocoametalrenderer.mm",
    "src/cocoahdr.mm",
    "src/cocoawindow.mm",
    "src/cocoaimagedecoder.mm",
    "src/cocoaimageutils.mm",
)
INTERFACES = (
    "src/cocoametalrenderer.h",
    "src/cocoahdr.h",
    "src/cocoawindow.h",
    "src/cocoaimagedecoder.h",
    "src/imageresources.h",
)


def read_sources(repo: Path, paths=IMPLEMENTATIONS) -> str:
    return "\n".join((repo / path).read_text(encoding="utf-8") for path in paths)


def head_sources(repo: Path) -> str:
    def show(relative: str) -> subprocess.CompletedProcess:
        return subprocess.run(["git", "show", f"HEAD:{relative}"], cwd=repo, text=True,
                              capture_output=True, check=False)

    previous = show("src/qvcocoafunctions.mm")
    if previous.returncode == 0:
        return previous.stdout

    results = [show(path) for path in IMPLEMENTATIONS]
    for result in results:
        result.check_returncode()
    return "\n".join(result.stdout for result in results)
