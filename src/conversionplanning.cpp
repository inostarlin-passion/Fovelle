#include "conversionplanning.h"
#include "conversioninternals_p.h"
#include "conversionlimits.h"
#include "conversionprocess.h"
#include "fileversion.h"
#include "imagedecoding.h"
#include <QJsonDocument>
#include <QCache>
#include <QMutex>
#include <future>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QSet>
#include <QtMath>
#include <fcntl.h>
#include <limits>

namespace ImageConversion {
using namespace Internal;

namespace {
constexpr int MaxSources = 500;
constexpr int MaxOutputs = 4000;

QString outputBase(const QJsonObject &request, const QString &path, int sourceCount)
{
    QString base = QFileInfo(path).completeBaseName();
    QString name = request.value("name").toString().trimmed();
    if (sourceCount == 1 && !name.isEmpty()) {
        const QStringList suffixes = formats() + QStringList{ "jpeg", "tif" };
        if (suffixes.contains(QFileInfo(name).suffix().toLower()))
            name.chop(QFileInfo(name).suffix().size() + 1);
        return name;
    }
    return base + request.value("suffix").toString("-converted");
}

QString outputDirectory(const QJsonObject &request, const QJsonArray &sources)
{
    const QString chosen = request.value("directory").toString();
    if (!chosen.isEmpty())
        return QFileInfo(chosen).absoluteFilePath();
    if (!request.value("batch").toBool())
        return { };

    const QString folder = QFileInfo(sources.first().toString()).absolutePath();
    for (const auto &source : sources) {
        if (QFileInfo(source.toString()).absolutePath() != folder)
            return { };
    }
    return folder;
}

QString sizeMode(const QJsonObject &options)
{
    const auto mode = options.value("sizeMode");
    if (!mode.isUndefined())
        return mode.toString();
    // Older conversion requests could supply dimensions or a percentage without a mode.
    if (options.value("width").toDouble() != 0 || options.value("height").toDouble() != 0)
        return QStringLiteral("custom");
    return QStringLiteral("percent");
}

QJsonObject prepare(const QString &path, const QJsonObject &request, const std::atomic_bool &cancel)
{
    const QString version = QString::fromLatin1(QvFile::version(path));
    if (version.isEmpty())
        return failure("source-unreadable");
    auto item = callWorker({ { "source", path }, { "version", version }, { "options", request } },
                           cancel);
    if (item.contains("error"))
        return item;
    const QString target = request.value("target").toString();
    const QString type = item.value("type").toString();
    const auto sizes = item.value("sizes").toArray();
    const int count = item.value("count").toInt();
    QString sequence = request.value("sequence").toString();
    const bool animation = type == "animation";
    const bool pages = type == "pages";
    const bool canPreserve =
            (animation && (target == "gif" || target == "webp") && !item.contains("timelineError"))
            || (pages && target == "tiff");
    if (count < 1 || count > MaxFrames || sizes.size() != count)
        return failure("source-count");
    if (!animation && !pages)
        sequence = "first";
    else if (animation && (target != "gif" && target != "webp"))
        sequence = "first";
    else if (sequence.isEmpty() && canPreserve)
        sequence = "preserve";
    else if (animation && (sequence.isEmpty() || sequence == "selected" || sequence == "split"))
        sequence = "first";
    else if (sequence.isEmpty() && request.value("standardDefaults").toBool())
        sequence = "first";
    if (sequence == "preserve" && !canPreserve)
        return failure("sequence-unavailable");
    if (sequence != "preserve" && sequence != "split" && sequence != "first"
        && sequence != "selected") {
        item.insert("error", "choose-sequence");
        return item;
    }
    const bool split = sequence == "split";
    const bool preserve = sequence == "preserve";
    const int first = sequence == "selected" ? request.value("index").toInt(-1) : 0;
    if (first < 0 || first >= count)
        return failure("frame-index");
    QJsonArray dimensions;
    qint64 estimatedBytes = 0;
    bool stretches = false;
    const bool explicitStretch = sizeMode(request) == "custom"
            && !request.value("lock").toBool(true) && request.value("width").toDouble() > 0
            && request.value("height").toDouble() > 0;
    const bool lossless = request.value("lossless").toBool()
            || (request.value("standardDefaults").toBool() && target == "webp" && animation
                && preserve);
    for (int i = first; i < ((split || preserve) ? count : first + 1); ++i) {
        const auto sourceSize = sizes.at(i).toArray();
        const QSize original(sourceSize.at(0).toInt(), sourceSize.at(1).toInt());
        const QSize size = plannedSize(original, request, type == "vector");
        if (!validSize(size, target)) {
            item.insert("first", first);
            item.insert("sequence", sequence);
            item.insert("error", size.isEmpty() ? "dimension-invalid" : "dimension-limit");
            return item;
        }
        // Only the planner has the requested geometry. The worker receives
        // codec options and checks the final dimensions again before encoding.
        if (!representableRaster(size))
            return failure("dimension-invalid");
        if (explicitStretch
            && qint64(original.width()) * size.height()
                    != qint64(original.height()) * size.width()) {
            stretches = true;
        }
        dimensions.append(QJsonArray{ size.width(), size.height() });
        if (target == "bmp") {
            const auto bytes = bmpOutputBytes(size);
            if (bytes > MaxStagedBytes - estimatedBytes)
                return failure("dimension-invalid");
            estimatedBytes += bytes;
        }
    }

    QJsonArray impacts = item.value("impacts").toArray();
    if (!preserve && (animation || pages))
        impacts.append(animation ? "animation-timeline" : "page-structure");
    if (stretches)
        impacts.append("stretch");
    item.insert("version", version);
    item.insert("dimensions", dimensions);
    item.insert("sequence", sequence);
    if (estimatedBytes > 0)
        item.insert("estimatedBytes", estimatedBytes);
    item.insert("lossless", lossless);
    item.insert("first", first);
    item.insert("impacts", impacts);
    return item;
}

QJsonArray outputNames(const QJsonObject &options, const QJsonObject &item)
{
    const auto base = outputBase(options, item.value("source").toString(),
                                 options.value("sources").toArray().size());
    const auto target = options.value("target").toString();
    const bool split = item.value("sequence") == "split";
    const int count = split ? item.value("dimensions").toArray().size() : 1;
    QJsonArray names;
    for (int i = 0; i < count; ++i) {
        QString name = base;
        if (split) {
            name += item.value("type") == "animation" ? "-frame-" : "-page-";
            name += QString("%1").arg(item.value("first").toInt() + i + 1, 4, 10, QChar('0'));
        }
        name += '.' + target;
        if (!validName(name))
            return { };
        names.append(name);
    }
    return names;
}

QJsonObject applyOutputNames(QJsonObject plan, const std::atomic_bool &cancel)
{
    const auto options = plan.value("options").toObject();
    const auto directory = QDir(plan.value("directory").toString());
    const bool hasDirectory = !plan.value("directoryIdentity").toString().isEmpty();
    QSet<QString> destinations;
    QJsonArray namedItems;
    int outputCount = 0;
    for (const auto &entry : plan.value("items").toArray()) {
        if (cancel)
            return failure("cancelled");
        auto item = entry.toObject();
        if (item.value("error") == "output-name")
            item.remove("error");
        if (item.contains("error")) {
            namedItems.append(item);
            continue;
        }
        const auto names = outputNames(options, item);
        if (names.isEmpty())
            item.insert("error", "output-name");
        int conflicts = 0;
        for (const auto &entry : names) {
            const auto name = entry.toString();
            const QFileInfo candidate(directory.filePath(name));
            const auto key = name.normalized(QString::NormalizationForm_C).toCaseFolded();
            if (destinations.contains(key)
                || (hasDirectory && (candidate.exists() || candidate.isSymLink())))
                ++conflicts;
            destinations.insert(key);
        }
        item.insert("outputs", names);
        item.insert("conflicts", conflicts);
        outputCount += names.size();
        namedItems.append(item);
    }
    plan.insert("items", namedItems);
    plan.insert("outputCount", outputCount);
    if (plan.value("error") == "batch-output-limit")
        plan.remove("error");
    if (!plan.contains("error") && outputCount > MaxOutputs)
        plan.insert("error", "batch-output-limit");
    return plan;
}
} // namespace

QStringList formats()
{
    return { "jpg", "png", "webp", "gif", "bmp", "tiff" };
}

double pixelsPerUnit(const QString &unit, int originalAxis)
{
    if (unit == "px")
        return 1;
    if (unit == "percent")
        return originalAxis / 100.0;
    if (unit == "in")
        return PixelsPerInch;
    if (unit == "cm")
        return PixelsPerInch / 2.54;
    if (unit == "mm")
        return PixelsPerInch / 25.4;
    return 0;
}

QSize plannedSize(QSize original, const QJsonObject &options, bool vector)
{
    if (original.isEmpty())
        return { };

    const QString mode = sizeMode(options);
    double w = original.width();
    double h = original.height();
    if (mode == "percent") {
        const auto requestedPercent = options.value("percent");
        const int percent = requestedPercent.isUndefined() ? 100 : requestedPercent.toInt();
        if (percent <= 0)
            return { };
        w = w * percent / 100.0;
        h = h * percent / 100.0;
    } else if (mode == "custom") {
        const auto width = options.value("width");
        const auto height = options.value("height");
        if ((!width.isUndefined() && !width.isDouble())
            || (!height.isUndefined() && !height.isDouble()))
            return { };
        const QString unit = options.value("unit").toString("px");
        const double widthFactor = pixelsPerUnit(unit, original.width());
        const double heightFactor = pixelsPerUnit(unit, original.height());
        if (widthFactor <= 0 || heightFactor <= 0)
            return { };
        const double requestedWidth = width.toDouble() * widthFactor;
        const double requestedHeight = height.toDouble() * heightFactor;
        if (!std::isfinite(requestedWidth) || !std::isfinite(requestedHeight) || requestedWidth < 0
            || requestedHeight < 0
            || qMax(requestedWidth, requestedHeight) > std::numeric_limits<int>::max()
            || (unit == "px"
                && (requestedWidth != std::floor(requestedWidth)
                    || requestedHeight != std::floor(requestedHeight)))) {
            return { };
        }
        if (requestedWidth || requestedHeight) {
            const bool fit = options.value("lock").toBool(true);
            if (requestedHeight == 0
                || (requestedWidth > 0 && fit && requestedWidth * h <= requestedHeight * w)) {
                h = h * requestedWidth / w;
                w = requestedWidth;
            } else if (requestedWidth == 0 || fit) {
                w = w * requestedHeight / h;
                h = requestedHeight;
            } else {
                w = requestedWidth;
                h = requestedHeight;
            }
        }
    }
    const bool limitEnlarge =
            options.value("limitEnlarge").toBool(options.value("sizeMode") != "custom");
    if (!vector && limitEnlarge) {
        w = qMin(w, double(original.width()));
        h = qMin(h, double(original.height()));
    }
    w = std::round(w);
    h = std::round(h);
    if (!std::isfinite(w) || !std::isfinite(h) || qMax(w, h) > std::numeric_limits<int>::max())
        return { };
    return { qMax(1, int(w)), qMax(1, int(h)) };
}

QJsonObject measureSizes(QJsonObject plan, const std::atomic_bool &cancel, bool quick)
{
    constexpr qint64 maxOutputPixels = 48 * 1000 * 1000;
    const qint64 maxPreviewPixels = quick ? 4 * 1000 * 1000 : 96 * 1000 * 1000;
    const qint64 maxSourcePixels = quick ? 1500 * 1000 : maxPreviewPixels;
    const qint64 maxPreviewTime = quick ? 350 : 12000;
    const qint64 maxSourceTime = quick ? 250 : 10000;
    // Shared across preview revisions; keep only verified sizes and bounded keys.
    static QMutex cacheMutex;
    static QCache<QByteArray, qint64> sizes(1024 * 1024);
    QElapsedTimer clock;
    clock.start();
    qint64 remainingPixels = maxPreviewPixels;
    auto items = plan.value("items").toArray();
    for (qsizetype index = 0; index < items.size(); ++index) {
        const qint64 remainingTime = maxPreviewTime - clock.elapsed();
        if (cancel || remainingTime <= 0 || remainingPixels <= 0)
            break;
        auto item = items.at(index).toObject();
        if (item.contains("estimatedBytes") || item.contains("error"))
            continue;
        const auto dimensions = item.value("dimensions").toArray();
        const auto sources = item.value("sizes").toArray();
        const int first = item.value("first").toInt();
        auto options = plan.value("options").toObject();
        options.insert("lossless", item.value("lossless"));
        const auto version = item.value("version").toString();
        const auto path = item.value("source").toString();
        if (version.isEmpty() || QvFile::version(path) != version.toLatin1())
            continue;
        const QJsonObject fields{ { "source", path },
                                  { "version", version },
                                  { "dimensions", dimensions },
                                  { "first", first },
                                  { "sequence", item.value("sequence") },
                                  { "options", codecOptions(options) } };
        const auto key = QJsonDocument(fields).toJson(QJsonDocument::Compact);
        {
            QMutexLocker lock(&cacheMutex);
            if (const auto *hit = sizes.object(key)) {
                item.insert("estimatedBytes", double(*hit));
                items.replace(index, item);
                continue;
            }
        }
        qint64 decodePixels = 0;
        qint64 outputPixels = 0;
        // A sequential reader must also consume any skipped leading samples.
        if (item.value("type") == "animation") {
            for (int skipped = 0; skipped < first; ++skipped) {
                const auto source = sources.at(skipped).toArray();
                decodePixels += qint64(source.at(0).toInt()) * source.at(1).toInt();
                if (decodePixels > remainingPixels)
                    break;
            }
        }
        for (qsizetype frame = 0; frame < dimensions.size(); ++frame) {
            const auto output = dimensions.at(frame).toArray();
            const auto source = sources.at(first + frame).toArray();
            outputPixels += qint64(output.at(0).toInt()) * output.at(1).toInt();
            if (item.value("type") != "vector")
                decodePixels += qint64(source.at(0).toInt()) * source.at(1).toInt();
            if (outputPixels > maxOutputPixels || decodePixels > remainingPixels)
                break;
        }
        if (outputPixels <= 0 || outputPixels > maxOutputPixels
            || decodePixels > qMin(remainingPixels, maxSourcePixels) - outputPixels)
            continue;
        remainingPixels -= decodePixels + outputPixels;
        const auto measurement = callWorker({ { "source", item.value("source") },
                                              { "version", item.value("version") },
                                              { "options", options },
                                              { "plan", item },
                                              { "measure", true } },
                                            cancel, -1, -1, qMin(remainingTime, maxSourceTime));
        if (measurement.value("bytes").toDouble() > 0) {
            QMutexLocker lock(&cacheMutex);
            if (key.size() < 65536)
                sizes.insert(key, new qint64(qRound64(measurement.value("bytes").toDouble())),
                             int(key.size()) + 128);
            item.insert("estimatedBytes", measurement.value("bytes"));
            items.replace(index, item);
        }
    }
    plan.insert("items", items);
    return plan;
}

QJsonObject preflight(const QJsonObject &request, const std::atomic_bool &cancel, bool measure)
{
    const auto sources = request.value("sources").toArray();
    if (sources.isEmpty() || sources.size() > MaxSources
        || !formats().contains(request.value("target").toString()))
        return failure("input-options");
    const QString directory = outputDirectory(request, sources);
    const Descriptor destination(
            open(QFile::encodeName(directory), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    const QString identity = directoryIdentity(destination.fd);
    QJsonObject result{ { "directory", directory },
                        { "directoryIdentity", identity },
                        { "options", request } };
    QJsonArray items;
    QSet<QString> seen;
    std::future<QJsonObject> pending;
    const auto drain = [&] {
        if (pending.valid())
            items.append(pending.get());
    };
    for (const auto source : sources) {
        if (cancel)
            return failure("cancelled");
        const QString path = source.toString();
        const auto version = QString::fromLatin1(QvFile::version(path));
        if (!version.isEmpty() && seen.contains(version))
            continue;
        if (!version.isEmpty())
            seen.insert(version);
        auto inspect = [&, path] {
            auto item = prepare(path, request, cancel);
            item.insert("source", path);
            return item;
        };
        const bool small = sources.size() > 1 && QFileInfo(path).size() <= 8 * 1024 * 1024
                && (path.endsWith(".jpg", Qt::CaseInsensitive)
                    || path.endsWith(".png", Qt::CaseInsensitive));
        if (!pending.valid() && small) {
            if (auto lease = QvImage::reserveResources(128ULL * 1024 * 1024, false)) {
                pending = std::async(std::launch::async | std::launch::deferred,
                                     [inspect, lease] { return inspect(); });
                continue;
            }
        }
        if (!small || QvImage::underMemoryPressure())
            drain();
        const auto item = inspect();
        drain();
        items.append(item);
    }
    drain();
    result.insert("items", items);
    if (identity.isEmpty())
        result.insert("error",
                      directory.isEmpty() ? "destination-required" : "destination-unavailable");
    result = applyOutputNames(result, cancel);
    return measure ? measureSizes(result, cancel) : result;
}

QJsonObject replanBatchNames(QJsonObject plan, const QString &suffix,
                             const std::atomic_bool &cancel)
{
    auto options = plan.value("options").toObject();
    options.insert("suffix", suffix);
    plan.insert("options", options);
    return applyOutputNames(plan, cancel);
}

int pendingSources(const QJsonObject &plan)
{
    const auto items = plan.value("items").toArray();
    const auto handled = plan.value("options").toObject().value("published").toObject();
    int count = 0;
    for (int position = 0; position < items.size(); ++position) {
        const auto item = items.at(position).toObject();
        if (!item.contains("error")
            && handled.value(QString::number(position)).toArray().size()
                    < item.value("outputs").toArray().size())
            ++count;
    }
    return count;
}

} // namespace ImageConversion
