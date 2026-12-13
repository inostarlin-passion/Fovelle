"""Check application-owned translation keys and the structure of each published message."""

from collections import Counter
import json
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory
import xml.etree.ElementTree as ET


ROOT = Path(__file__).resolve().parents[1]
LANGUAGES = {"es": 2, "ja": 1, "zh_Hans": 1, "zh_Hant": 1}
PLACEHOLDER = re.compile(r"%(?:L?[1-9]\d*|L?n)")
LINK = re.compile(r'href="([^"]+)"')
LITERAL = r'"(?:\\.|[^"\\])*"'
INVARIANT_TEXT = {"Fovelle", "sRGB", "Display P3", "%1 x %2 (%3 MP)", "%1 × %2 (%3 MP)",
                  " ms", " · %1 × %2 px", "HDR", "ISO", "%1 DPI", "%1 × %2 DPI", "%1 EV"}
SAME_WORDS = {
    "es": {"Error", "Error ", "Error: %1", "error", "Internet", "Multimedia", "Cursor",
           "General", "Zoom", "%1 (%2 bytes)", "No", "%1 mm"},
    "ja": {"OK", "%1 mm"},
}
THUMBNAIL_COMMANDS = {
    "es": ("Abrir miniaturas", "Abrir miniaturas de fotogramas"),
    "ja": ("サムネイルを開く", "フレームのサムネイルを開く"),
    "zh_Hans": ("打开缩略图", "打开帧缩略图"),
    "zh_Hant": ("開啟縮圖", "開啟影格縮圖"),
}
FRAMEWORK_KEYS = {
    "QPlatformTheme": ("OK", "Cancel", "Save", "Discard", "&Yes", "&No", "Restore Defaults"),
    "QCocoaTheme": ("Don't Save",),
    "QLineEdit": ("&Undo", "&Redo", "Cu&t", "&Copy", "&Paste", "Delete", "Select All"),
    "QWidgetTextControl": ("&Copy", "Copy &Link Location", "Select All"),
}


def catalog(path):
    pairs = []
    for context in ET.parse(path).findall("context"):
        for message in context.findall("message"):
            translation = message.find("translation")
            if translation is not None and translation.get("type") in {"obsolete", "vanished"}:
                continue
            key = (context.findtext("name"), message.findtext("source"), message.findtext("comment", ""))
            pairs.append((key, message))
    keys = Counter(key for key, _ in pairs)
    assert max(keys.values(), default=0) <= 1, (path, [key for key, count in keys.items() if count > 1])
    return dict(pairs)


def runtime_keys(lupdate):
    with TemporaryDirectory(prefix="fovelle-catalogs-") as directory:
        output = Path(directory) / "source.ts"
        files = sorted(p for p in (ROOT / "src").iterdir() if p.suffix in {".cpp", ".h", ".mm", ".ui"})
        subprocess.run([lupdate, *map(str, files), "-locations", "none", "-ts", str(output)],
                       check=True, cwd=ROOT)
        keys = set(catalog(output))
    # The conversion panel uses a runtime helper with a fixed context.
    source = (ROOT / "src/conversiondialog.cpp").read_text()
    groups = re.findall(rf"\blocalized\(\s*((?:{LITERAL}\s*)+)\)", source)
    assert len(groups) == len(re.findall(r"\blocalized\(", source)) - 1, "unexpected dynamic localization call"
    for group in groups:
        text = "".join(json.loads(literal) for literal in re.findall(LITERAL, group))
        keys.add(("ConversionDialog", text, ""))
    keys.update((context, text, "") for context, messages in FRAMEWORK_KEYS.items() for text in messages)
    return keys


def main():
    expected = runtime_keys(sys.argv[1])
    errors = []
    for name in (*LANGUAGES, "template"):
        filename = "template.ts" if name == "template" else f"qview_{name}.ts"
        messages = catalog(ROOT / "i18n" / filename)
        for key in sorted(expected - messages.keys()):
            errors.append(f"{name}: missing {key!r}")
        print(f"{name}: {len(messages)} active entries, {len(expected & messages.keys())}/{len(expected)} runtime keys")
        for source in ("Focus Thumbnails", "Focus Frame Thumbnails", "Website"):
            if ("ActionManager", source, "") in messages:
                errors.append(f"{name}: outdated menu action {source}")
        if name == "template":
            continue
        for source, label in zip(("Open Thumbnails", "Open Frame Thumbnails"), THUMBNAIL_COMMANDS[name]):
            message = messages.get(("ActionManager", source, ""))
            if message is None or message.findtext("translation") != label:
                errors.append(f"{name}: expected {label!r} for {source!r}")
        for (context, source, comment), message in messages.items():
            translation = message.find("translation")
            plural = message.get("numerus") == "yes"
            forms = [] if translation is None else translation.findall("numerusform") if plural else [translation]
            identity = f"{name}/{context}/{source!r}/{comment!r}"
            if (translation is None or translation.get("type") == "unfinished"
                    or len(forms) != (LANGUAGES[name] if plural else 1)):
                errors.append(f"{identity}: unfinished, missing or invalid plural forms")
                continue
            for form in forms:
                value = form.text or ""
                if not value.strip():
                    errors.append(f"{identity}: empty")
                if Counter(PLACEHOLDER.findall(value)) != Counter(PLACEHOLDER.findall(source)):
                    errors.append(f"{identity}: placeholder mismatch in {value!r}")
                if Counter(LINK.findall(value)) != Counter(LINK.findall(source)):
                    errors.append(f"{identity}: link mismatch")
                if (source == value and source not in INVARIANT_TEXT and source not in SAME_WORDS.get(name, ())
                        and re.search(r"[A-Za-z]{2,}", PLACEHOLDER.sub("", source))):
                    errors.append(f"{identity}: untranslated text")
    if errors:
        print("\n".join(errors), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
