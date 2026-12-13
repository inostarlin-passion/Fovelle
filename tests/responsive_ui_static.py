"""Check that potentially slow work stays behind the UI dispatch boundary."""

from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[1] / "src"


def section(file, start, end):
    return (ROOT / file).read_text().split(start, 1)[1].split(end, 1)[0]


class ResponsiveUi(unittest.TestCase):
    def test_T1_preview_pixels_are_prepared_by_worker(self):
        request = section("qvthumbnailstrip.cpp", "void QVThumbnailStrip::requestPreviews()",
                          "void QVThumbnailStrip::moveFocus(")
        for operation in (".toImage(", ".scaled(", "ColorSpace(", "QvFile::stamp("):
            self.assertFalse(operation in request, operation)
        preview = section("qvthumbnailstrip.cpp", "Preview readPreview(", "class PreviewQueue")
        self.assertIn("source.version == file.version", preview)
        self.assertIn("preparePreviewImage", preview)
        worker = section("qvthumbnailstrip.cpp", "bool start(bool slow)", "auto find(quint64 id)")
        self.assertLess(worker.index("QvAsync::schedule("), worker.index("readPreview("))
        self.assertIn("QvAsync::Lane::ThumbnailDecode", worker)

    def test_T2_preview_updates_are_coalesced_and_loading_style_is_shared(self):
        strip = (ROOT / "qvthumbnailstrip.cpp").read_text()
        self.assertIn("previewRenderTimer.setSingleShot(true)", strip)
        self.assertIn("PreviewRenderIntervalMs = 8", strip)
        self.assertIn("previewRenderTimer.start(PreviewRenderIntervalMs)", strip)
        delivery = section("qvthumbnailstrip.cpp", "[this, generation, path = cell.path, size]",
                           "void QVThumbnailStrip::moveFocus(")
        self.assertIn("queuePreviewRendering(", delivery)
        self.assertNotIn("updateRendering(", delivery)
        rendering = section("qvthumbnailstrip.cpp", "void QVThumbnailStrip::updateRendering(",
                            "void QVThumbnailStrip::syncAccessibleButtons(")
        self.assertIn("cell.status == PreviewStatus::Unavailable", rendering)
        self.assertNotIn("int(cell.status)", rendering)

    def test_scrolling_tiles_do_not_shape_text_on_the_gui_thread(self):
        rendering = section("qvthumbnailstrip.cpp", "void QVThumbnailStrip::updateRendering(",
                            "void QVThumbnailStrip::syncAccessibleButtons(")
        ordinal = section("qvthumbnailstrip.cpp", "void QVThumbnailStrip::drawOrdinal(",
                          "void QVThumbnailStrip::drawContent(")
        for operation in (".drawText(", ".drawStaticText(", "QFontMetrics", "QTextLayout"):
            self.assertNotIn(operation, rendering)
            self.assertNotIn(operation, ordinal)

    def test_T3_preview_delivery_checks_subscription_and_dimensions(self):
        request = section("qvthumbnailstrip.cpp", "void QVThumbnailStrip::requestPreviews()",
                          "void QVThumbnailStrip::moveFocus(")
        self.assertIn("cell.completedPreviewSize == size", request)
        self.assertIn("generation != previewGeneration", request)
        self.assertIn("c.path == path", request)
        self.assertIn("c.requestedPreviewSize == size", request)
        self.assertRegex(request, r"(?s)if \(preview.status == PreviewStatus::Ready\s*"
                                  r"\|\| preview.status == PreviewStatus::Unavailable\)\s*"
                                  r"bound->completedPreviewSize = size;")

    def test_L1_decode_version_reads_are_inside_worker(self):
        start = section("qvimageloader.cpp", "void QVImageLoader::startJob(",
                        "void QVImageLoader::jobFinished(")
        registration, work = start.split("task->work =", 1)
        self.assertFalse("fileVersion(path)" in registration, "GUI reads initial version")
        self.assertFalse("readVersion(path)" in registration, "GUI reads initial version")
        self.assertIn("task->finishing", registration)
        self.assertLess(work.index("initialVersion = readVersion(path)"), work.index("readFile("))
        self.assertLess(work.index("finishing.store(true)"), work.index("finalVersion"))
        self.assertIn("finalVersion != initialVersion", work)

    def test_L2_decode_checks_cancellation_after_the_first_probe(self):
        work = section("qvimageloader.cpp", "initialVersion = readVersion(path)",
                       "const bool changed = finalVersion")
        self.assertLess(work.index("if (!QvAsync::isCanceled())"), work.index("readFile("))
        self.assertRegex(work, r"if \(QvAsync::isCanceled\(\)\)\s+return;\s+"
                               r"const auto finalVersion = readVersion\(path\);")

    def test_L3_closed_tasks_cannot_accept_new_subscribers_or_remove_a_replacement(self):
        start = section("qvimageloader.cpp", "void QVImageLoader::startJob(",
                        "void QVImageLoader::jobFinished(")
        self.assertIn("!task || task->ticket->canceled || task->finishing.load()", start)
        self.assertLess(start.index("finishing.store(true)"), start.index("finalVersion"))
        self.assertRegex(start, r"if \(registry.value\(identity\).lock\(\) == active\)\s+"
                                r"registry.remove\(identity\);")

    def test_L4_shared_decode_can_claim_the_foreground_lane_only_once(self):
        schedule = section("qvimageloader.cpp", "static void schedule(", "void notify(")
        self.assertIn("!task->claimed.exchange(true)", schedule)
        self.assertIn("priority > 0 ? QvAsync::Lane::Shared : QvAsync::Lane::Foreground", schedule)
        request = section("qvimageloader.cpp", "void QVImageLoader::startJob(",
                          "void QVImageLoader::jobFinished(")
        self.assertRegex(request, r"if \(priority == 0 && task->priority.exchange\(0\) > 0 "
                                  r"&& !task->claimed\)\s+DecodeTask::schedule\(task, 0\);")

    def test_I1_dialog_updates_use_a_metadata_snapshot(self):
        probe = section("qvinfodialog.cpp", "void QVInfoDialog::setInfo(",
                        "void QVInfoDialog::setSequencePosition(")
        self.assertTrue("QvAsync::run(" in probe, "file metadata is read synchronously")
        self.assertIn("QvAsync::Lane::FileMetadata", probe)
        self.assertLess(probe.index("QvAsync::run("), probe.index("QMimeDatabase::MatchContent"))
        display = section("qvinfodialog.cpp", "void QVInfoDialog::updateInfo()",
                          "void QVInfoDialog::fitToContent()")
        for operation in ("fileInfo.size(", "fileInfo.exists(", "fileInfo.birthTime(",
                          "fileInfo.lastModified(", "QMimeDatabase::MatchContent"):
            self.assertFalse(operation in display, operation)

    def test_I2_dialog_supersedes_the_old_ticket_before_probing(self):
        info = section("qvinfodialog.cpp", "void QVInfoDialog::setInfo(",
                       "void QVInfoDialog::setSequencePosition(")
        self.assertLess(info.index("QvAsync::cancel(metadataTicket)"), info.index("fileMetadata = { }"))
        self.assertLess(info.index("fileMetadata = { }"), info.index("QvAsync::run("))
        delivery = (ROOT / "asyncwork.h").read_text()
        self.assertRegex(delivery, r"if \(!ticket->canceled.load\(\)\)\s+completion\(")

    def test_C1_conversion_source_checks_are_worker_owned(self):
        append = section("conversiondialog.cpp", "void append(", "void changed()")
        self.assertTrue("QvAsync::run(" in append, "source checks run synchronously")
        self.assertLess(append.index("QvAsync::run("), append.index("QvFile::stamp("))
        self.assertIn("QvAsync::Lane::FileMetadata", append)
        thumb = section("conversiondialog.cpp", "void requestThumbnail(", "QLineEdit *dimension(")
        self.assertIn("sourceRows.value(path)", thumb)
        self.assertNotIn("topLevelItemCount()", thumb)
        self.assertNotIn("QFileInfo(path).size()", (ROOT / "conversiondialog.cpp").read_text())

    def test_C2_source_identity_and_single_opening_keep_their_guards(self):
        append = section("conversiondialog.cpp", "void startSourceProbe()", "void applySourceProbe(")
        self.assertIn("files.size() >= 500", append)
        self.assertIn("versions.contains(stamp.version)", append)
        thumb = section("conversiondialog.cpp", "void requestThumbnail(", "QLineEdit *dimension(")
        self.assertIn("file.version != version", thumb)
        self.assertIn("QvFile::version(path) != version", thumb)
        present = section("conversiondialog.cpp", "void presentPreparedSingle()", "static QSpinBox")
        for guard in ("!singleOpening->previewReady", "!singleOpening->thumbnailReady"):
            self.assertLess(present.index(guard), present.index("presentEditor()"))

    def test_R1_recent_files_load_without_waiting_for_menu_cleanup(self):
        recent = section("mainwindow.cpp", "void MainWindow::openRecent(", "void MainWindow::fileChanged(")
        self.assertFalse("QFile::exists(" in recent, "recent entry is checked on the GUI thread")
        self.assertIn("graphicsView->loadFile(filePath)", recent)
        audit = section("actionmanager.cpp", "void ActionManager::auditMissingRecents(",
                        "void ActionManager::clearRecentsList()")
        self.assertLess(audit.index("QvAsync::run("), audit.index("QFileInfo::exists("))
        self.assertIn("generation != recentsGeneration", audit)
        self.assertIn("QvAsync::Lane::FileMetadata", audit)

    def test_R2_recent_cleanup_requires_the_current_list_generation(self):
        manager = (ROOT / "actionmanager.cpp").read_text()
        for method in ("addFileToRecentsList", "clearRecentsList"):
            self.assertIn("++recentsGeneration", manager.split(f"ActionManager::{method}(", 1)[1]
                          .split("\n}", 1)[0])
        audit = section("actionmanager.cpp", "void ActionManager::auditMissingRecents(",
                        "void ActionManager::clearRecentsList()")
        self.assertLess(audit.index("generation != recentsGeneration"), audit.index("recentsList.erase("))

    def test_E1_frame_writer_is_serial_and_application_owned(self):
        entry = section("mainwindow.cpp", "void MainWindow::saveFrameAs()", "void MainWindow::pause()")
        self.assertIn("qvApp->saveAnimationFrame(", entry)
        writer = section("qvapplication.cpp", "void QVApplication::saveAnimationFrame(",
                         "void QVApplication::queueFileOpen(")
        self.assertLess(writer.index("QvAsync::run("), writer.index("QImageWriter writer("))
        self.assertLess(writer.index("writer.write(frame)"), writer.index("output.commit()"))
        self.assertIn("QvAsync::Lane::FrameExport", writer)
        executor = (ROOT / "asyncwork.cpp").read_text()
        self.assertIn("setMaxThreadCount(1)", executor.split("QThreadPool &frameExportPool()", 1)[1].split("\n}", 1)[0])
        quit_event = section("qvapplication.cpp", "event->type() == QEvent::Quit", "void QVApplication::saveAnimationFrame(")
        self.assertLess(quit_event.index("pendingFrameExports"), quit_event.index("isApplicationQuitting = true"))

    def test_E2_frame_is_captured_before_the_destination_dialog(self):
        entry = section("mainwindow.cpp", "void MainWindow::saveFrameAs()", "void MainWindow::pause()")
        self.assertLess(entry.index("const QImage frame = movie.currentImage()"),
                        entry.index("new QFileDialog"))
        self.assertIn("[this, frame]", entry)
        self.assertIn("qvApp->saveAnimationFrame(frame, fileName, this)", entry)

    def test_E3_encoding_failure_cancels_the_atomic_output(self):
        writer = section("qvapplication.cpp", "void QVApplication::saveAnimationFrame(",
                         "void QVApplication::queueFileOpen(")
        self.assertIn("QSaveFile output(fileName)", writer)
        self.assertRegex(writer, r"(?s)if \(!writer.write\(frame\)\).*?"
                                 r"output.cancelWriting\(\);.*?return writer.errorString\(\);.*?"
                                 r"output.commit\(\)")
        self.assertIn("NativeDialogs::showMessage", writer)


if __name__ == "__main__":
    unittest.main()
