#include "heifpacking_p.h"
#include "metalvector.h"
#include "qvfileenumerator.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QPainter>
#include <QTemporaryDir>
#include <QDebug>
#include <algorithm>
#include <array>
#include <vector>

#define CHECK(x)                           \
    do {                                   \
        if (!(x)) {                        \
            qCritical() << #x << __LINE__; \
            return 1;                      \
        }                                  \
    } while (false)

static int packing()
{
    constexpr int w = 257, h = 257;
    for (int depth : { 8, 9, 10, 12, 16, 0 }) {
        for (int channels : { 3, 4 }) {
            CocoaImageInternal::Plane planes[4]{ };
            std::vector<uint8_t> storage[4];
            std::vector<uint16_t> actual(4 * w * h + 1, 123), expected(actual);
            for (int c = 0; c < 4; ++c) {
                const int bits = depth ? depth : std::array{ 8, 10, 12, 16 }[c];
                const unsigned peak = (1u << bits) - 1;
                const size_t bytes = bits > 8 ? 2 : 1;
                const size_t stride = bytes * w + 2 * c + 1;
                storage[c].resize(1 + stride * h);
                auto *p = storage[c].data() + 1;
                if (c < channels)
                    planes[c] = { p, stride, peak, bytes == 2 };
                for (int i = 0; i < w * h; ++i) {
                    const uint16_t v = (i + 131 * c) & peak;
                    memcpy(p + stride * (i / w) + bytes * (i % w), &v, bytes);
                    expected[4 * i + c] = c >= channels ? 65535 : qRound(double(v) * 65535 / peak);
                }
            }
            CocoaImageInternal::packPlanes(planes, actual.data(), w, h);
            CHECK(actual == expected);
        }
    }
    return 0;
}

static int directory()
{
    QTemporaryDir dir;
    CHECK(dir.isValid());
    QVFileEnumerator::ScanOptions settings;
    settings.extensions.insert(".png");
    settings.collator = QCollator(QLocale("en_US"));
    settings.collator.setNumericMode(true);
    settings.collator.setCaseSensitivity(Qt::CaseInsensitive);
    for (int i = 0; i < 1050; ++i) {
        QFile file(dir.filePath(QStringLiteral("%1%2.png").arg(i % 2 ? "数" : "É").arg(i)));
        CHECK(file.open(QIODevice::WriteOnly));
    }
    for (bool reverse : { false, true }) {
        settings.sortDescending = reverse;
        auto list = QVFileEnumerator::scan(dir.path(), settings);
        CHECK(list.size() == 1050);
        for (int i = 1; i < list.size(); ++i) {
            auto cmp = settings.collator.compare(list[i - 1].stringSortKey, list[i].stringSortKey);
            CHECK(reverse ? cmp > 0 : cmp < 0);
        }
    }
    return 0;
}

static int texture()
{
    QImage image(3072, 2400, QImage::Format_RGB32);
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            image.setPixel(x, y, qRgb((x / 4) % 256, (y / 3) % 256, (x + y) % 256));
    const auto tex = QVCocoaFunctions::VectorTexture::create(image);
    if (!tex) {
        qInfo() << "Metal unavailable";
        CHECK(!qEnvironmentVariableIsSet("FOVELLE_REQUIRE_METAL"));
        return 0;
    }
    QImage gpu(2560, 1920, QImage::Format_RGB32), cpu(gpu.size(), gpu.format());
    QPainter gp(&gpu), cp(&cpu);
    cp.setRenderHint(QPainter::SmoothPixmapTransform);
    const QRectF dest(0, 0, 2560, 1920);
    std::vector<qint64> times[2];
    for (int i = 0; i < 51; ++i) {
        QRectF src(10 + 0.125 * i, 15 + 0.375 * i, 2820, 2040);
        QElapsedTimer clock;
        clock.start();
        CHECK(tex->draw(gp, dest, src));
        times[0].push_back(clock.nsecsElapsed());
        clock.restart();
        cp.drawImage(dest, image, src);
        times[1].push_back(clock.nsecsElapsed());
        if (i % 10 == 0) {
            int delta = 0;
            for (int y = 0; y < 1920; ++y)
                for (int x = 0; x < 2560; ++x) {
                    QRgb a = gpu.pixel(x, y), b = cpu.pixel(x, y);
                    delta = std::max({ delta, abs(qRed(a) - qRed(b)), abs(qGreen(a) - qGreen(b)),
                                       abs(qBlue(a) - qBlue(b)) });
                }
            qInfo() << "MPS sample" << i << "max RGB difference" << delta;
            CHECK(delta <= 6);
        }
    }
    // Compare partially transparent samples over a non-black destination.
    QImage alpha(image.size(), QImage::Format_ARGB32_Premultiplied);
    alpha.fill(Qt::transparent);
    QPainter ap(&alpha);
    ap.setOpacity(.5);
    ap.drawImage(0, 0, image);
    ap.end();
    const auto blend = QVCocoaFunctions::VectorTexture::create(alpha);
    CHECK(blend);
    gp.fillRect(dest, Qt::yellow);
    cp.fillRect(dest, Qt::yellow);
    const QRectF source(40.25, 32.75, 2780, 2048);
    CHECK(blend->draw(gp, dest, source));
    cp.drawImage(dest, alpha, source);
    for (int y = 0; y < gpu.height(); y += 11)
        for (int x = 0; x < gpu.width(); x += 13) {
            const QRgb a = gpu.pixel(x, y), b = cpu.pixel(x, y);
            CHECK(std::max({ abs(qRed(a) - qRed(b)), abs(qGreen(a) - qGreen(b)),
                             abs(qBlue(a) - qBlue(b)) })
                  <= 6);
        }
    for (int i = 0; i < 2; ++i) {
        auto &t = times[i];
        std::sort(t.begin(), t.end());
        qInfo() << (i ? "Qt" : "MPS") << "ms p50 p95 p99" << t[25] / 1e6 << t[48] / 1e6
                << t[50] / 1e6;
    }
    return 0;
}
int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    return packing() || directory() || texture();
}
