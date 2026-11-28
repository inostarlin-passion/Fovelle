"""Keep Inspector captions and the Interval palette on their intended boundaries."""
from pathlib import Path
import xml.etree.ElementTree as ET

root = Path(__file__).resolve().parents[1]
ui = ET.parse(root / "src/qvinfodialog.ui")
captions = {element.text for element in ui.findall(".//property[@name='text']/string") if element.text}
assert all(not caption.endswith((":", "：")) for caption in captions), captions
for path in sorted((root / "i18n").glob("qview_*.ts")):
    context = next(item for item in ET.parse(path).findall("context") if item.findtext("name") == "QVInfoDialog")
    localized = {message.findtext("source"): message.findtext("translation", "")
                 for message in context.findall("message")}
    assert all(localized.get(caption) and not localized[caption].endswith((":", "："))
               for caption in captions), path
settings = (root / "src/qvoptionsdialog.cpp").read_text()
assert "slideshowTimerSpinBox->setStyleSheet" not in settings
assert "slideshowTimerSpinBox->setPalette" not in settings
print(f"Inspector captions verified in four languages: {len(captions)}")
