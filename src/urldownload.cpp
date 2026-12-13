#include "urldownload.h"

#include "cocoaimagedecoder.h"

#include <QDir>
#include <QNetworkReply>
#include <QSvgRenderer>
#include <QThread>
#include <QXmlStreamReader>
#include <algorithm>

namespace {
constexpr qint64 ChunkBytes = 64 * 1024;
constexpr qsizetype MaxRedirects = 5;
constexpr qint64 MaxRemoteSvgBytes = 2 * 1024 * 1024;

bool isRedirect(int status)
{
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

bool admittedRemoteSvg(const QString &path)
{
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly) || input.size() > MaxRemoteSvgBytes)
        return false;
    const auto content = input.readAll();
    QXmlStreamReader xml(content);
    xml.setEntityExpansionLimit(1024);
    int depth = 0;
    int elements = 0;
    while (!xml.atEnd()) {
        if (QvAsync::isCanceled())
            return false;
        const auto token = xml.readNext();
        if (token == QXmlStreamReader::DTD || token == QXmlStreamReader::ProcessingInstruction
            || token == QXmlStreamReader::EntityReference)
            return false;
        if (token == QXmlStreamReader::EndElement) {
            --depth;
            continue;
        }
        if (token != QXmlStreamReader::StartElement)
            continue;
        const auto name = xml.name();
        if ((++elements == 1 && name != u"svg") || elements > 20000 || ++depth > 64)
            return false;
        if (name == u"image" || name == u"use" || name == u"script" || name == u"foreignObject"
            || name == u"style" || name == u"filter" || name == u"mask" || name == u"pattern"
            || name == u"set" || name.startsWith(u"animate"))
            return false;
        for (const auto &attribute : xml.attributes()) {
            const auto value = attribute.value().trimmed();
            if ((attribute.name() == u"href" && !value.startsWith(u'#'))
                || attribute.qualifiedName() == u"xml:base" || attribute.name() == u"style"
                || value.contains(u"url(", Qt::CaseInsensitive))
                return false;
        }
    }
    if (elements == 0 || xml.hasError())
        return false;
    QSvgRenderer renderer(content);
    const QSize size = renderer.defaultSize();
    return renderer.isValid() && !size.isEmpty() && size.width() <= 16384 && size.height() <= 16384
            && qint64(size.width()) * size.height() <= 16000000;
}
} // namespace

UrlDownload::UrlDownload(QObject *parent) : UrlDownload(Policy{ }, parent) { }
UrlDownload::UrlDownload(Policy value, QObject *parent)
    : QObject(parent), policy(value), manager(this)
{
    qRegisterMetaType<Artifact>();
    idleTimer.setParent(this);
    totalTimer.setParent(this);
    output.setParent(this);
    idleTimer.setSingleShot(true);
    totalTimer.setSingleShot(true);
    connect(&idleTimer, &QTimer::timeout, this,
            [this] { finish(State::Failed, tr("Download idle timeout")); });
    connect(&totalTimer, &QTimer::timeout, this,
            [this] { finish(State::Failed, tr("Download total timeout")); });
}

UrlDownload::~UrlDownload()
{
    QvAsync::cancel(validation);
    releaseReply();
}

bool UrlDownload::isSupportedUrl(const QUrl &url)
{
    return url.isValid() && !url.host().isEmpty() && !url.authority().contains(QLatin1Char('@'))
            && (url.scheme() == QStringLiteral("http") || url.scheme() == QStringLiteral("https"));
}

void UrlDownload::start(const QUrl &url)
{
    Q_ASSERT(QThread::currentThread() == thread());
    if (state != State::Idle)
        return;
    state = State::Active;
    if (!isSupportedUrl(url) || policy.maxBytes <= 0 || policy.idleTimeoutMs <= 0
        || policy.totalTimeoutMs <= 0) {
        finish(State::Failed, tr("Invalid download URL or policy"));
        return;
    }
    artifact.directory =
            std::make_shared<QTemporaryDir>(QDir::tempPath() + "/FovelleDownload-XXXXXX");
    output.setFileName(artifact.directory->filePath(".download.part"));
    if (!artifact.directory->isValid() || !output.open(QIODevice::WriteOnly)) {
        finish(State::Failed, tr("Cannot create download file"));
        return;
    }
    totalTimer.start(policy.totalTimeoutMs);
    request(url);
}

void UrlDownload::request(const QUrl &url)
{
    requestedUrl = url.adjusted(QUrl::RemoveFragment | QUrl::NormalizePathSegments);
    visited.insert(requestedUrl);
    declaredBytes = -1;
    QNetworkRequest request(requestedUrl);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setRawHeader("Accept-Encoding", "identity");
    request.setTransferTimeout(policy.idleTimeoutMs);
    reply = manager.get(request);
    reply->setReadBufferSize(ChunkBytes);
    connect(reply, &QNetworkReply::metaDataChanged, this, &UrlDownload::checkHeaders);
    connect(reply, &QNetworkReply::readyRead, this, &UrlDownload::consume);
    connect(reply, &QNetworkReply::finished, this, [this] {
        if (state != State::Active || !reply)
            return;
        if (reply->error() != QNetworkReply::NoError) {
            finish(State::Failed, reply->errorString());
            return;
        }
        if (!reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).isValid()) {
            finish(State::Failed, tr("Invalid HTTP image response"));
            return;
        }
        if (!checkHeaders())
            return;
        consume();
        if (state != State::Active)
            return;
        if (!bytes || (declaredBytes >= 0 && declaredBytes != bytes)) {
            finish(State::Failed, tr("Invalid HTTP image response"));
            return;
        }
        if (!output.flush()) {
            finish(State::Failed, output.errorString());
            return;
        }
        output.close();
        releaseReply();
        idleTimer.stop();
        validateFile();
    });
    idleTimer.start(policy.idleTimeoutMs);
}

bool UrlDownload::checkHeaders()
{
    if (state != State::Active || !reply)
        return false;
    const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
    if (!status.isValid())
        return false;
    const auto source = reply->url().adjusted(QUrl::RemoveFragment | QUrl::NormalizePathSegments);
    if (!isSupportedUrl(source) || source != requestedUrl) {
        finish(State::Failed, tr("Invalid HTTP image response"));
        return false;
    }
    if (isRedirect(status.toInt())) {
        const auto location = QUrl::fromEncoded(reply->rawHeader("Location"), QUrl::StrictMode);
        const auto destination = source.resolved(location).adjusted(QUrl::RemoveFragment
                                                                    | QUrl::NormalizePathSegments);
        if (location.isEmpty() || !location.isValid() || !isSupportedUrl(destination)
            || (source.scheme() == "https" && destination.scheme() != "https")
            || visited.size() > MaxRedirects || visited.contains(destination)) {
            finish(State::Failed, tr("Invalid or unsafe image redirect"));
            return false;
        }
        releaseReply();
        request(destination);
        return false;
    }
    const auto encoding = reply->rawHeader("Content-Encoding").trimmed();
    if (status.toInt() != 200 || reply->hasRawHeader("Content-Range")
        || (!encoding.isEmpty() && encoding.compare("identity", Qt::CaseInsensitive) != 0)
        || reply->attribute(QNetworkRequest::OriginalContentLengthAttribute).isValid()) {
        finish(State::Failed, tr("Invalid HTTP image response"));
        return false;
    }
    if (reply->hasRawHeader("Content-Length")) {
        const auto length = reply->rawHeader("Content-Length").trimmed();
        bool valid = false;
        declaredBytes = length.toLongLong(&valid);
        if (!valid || declaredBytes < 0 || reply->hasRawHeader("Transfer-Encoding")
            || !std::all_of(
                    length.cbegin(), length.cend(), [](char c) { return c >= '0' && c <= '9'; })) {
            finish(State::Failed, tr("Invalid HTTP image response"));
            return false;
        }
        if (declaredBytes > policy.maxBytes) {
            finish(State::Failed, tr("Download exceeds byte limit"));
            return false;
        }
    }
    return true;
}

void UrlDownload::consume()
{
    Q_ASSERT(QThread::currentThread() == thread());
    if (!checkHeaders())
        return;
    while (state == State::Active && reply && reply->bytesAvailable() > 0) {
        // Read at most one extra byte to detect an unknown-length overflow.
        const auto chunk = reply->read(qMin(ChunkBytes - 1, policy.maxBytes - bytes) + 1);
        if (chunk.isEmpty())
            break;
        if (chunk.size() > policy.maxBytes - bytes) {
            finish(State::Failed, tr("Download exceeds byte limit"));
            return;
        }
        if (output.write(chunk) != chunk.size()) {
            finish(State::Failed, output.errorString());
            return;
        }
        bytes += chunk.size();
        idleTimer.start(policy.idleTimeoutMs);
        emit progress(bytes, declaredBytes);
    }
}

void UrlDownload::validateFile()
{
    validation = QvAsync::run(
            *this,
            [path = output.fileName(), directory = artifact.directory] {
                Q_UNUSED(directory) // Keep the input alive until the worker exits.
                try {
                    const QString suffix = QVCocoaFunctions::admittedRemoteRasterSuffix(path);
                    if (suffix.isEmpty() && !QvAsync::isCanceled() && admittedRemoteSvg(path))
                        return QStringLiteral("svg");
                    return suffix;
                } catch (const std::bad_alloc &) {
                    return QString();
                }
            },
            [this](const QString &suffix) {
                if (suffix.isEmpty()) {
                    finish(State::Failed, tr("Unsupported or oversized remote image"));
                    return;
                }
                artifact.path = artifact.directory->filePath("download." + suffix);
                if (!QFile::rename(output.fileName(), artifact.path)) {
                    finish(State::Failed, tr("Cannot finalize download file"));
                    return;
                }
                finish(State::Succeeded);
            },
            0, QvAsync::Lane::FileMetadata);
    if (validation->canceled.load())
        finish(State::Failed, tr("Unsupported or oversized remote image"));
}

void UrlDownload::releaseReply()
{
    if (!reply)
        return;
    auto *retired = reply.data();
    reply.clear();
    retired->disconnect(this);
    if (!retired->isFinished())
        retired->abort();
    retired->deleteLater();
}

void UrlDownload::cancel()
{
    finish(State::Canceled);
}

void UrlDownload::finish(State terminal, const QString &message)
{
    Q_ASSERT(QThread::currentThread() == thread());
    if (state != State::Active)
        return;
    state = terminal; // Before abort(): finished can be emitted synchronously.
    idleTimer.stop();
    totalTimer.stop();
    output.close();
    QvAsync::cancel(validation);
    validation.reset();
    releaseReply();
    if (terminal == State::Succeeded) {
        const Artifact delivered = artifact;
        artifact = { };
        emit succeeded(delivered);
    } else {
        artifact = { };
        if (terminal == State::Canceled)
            emit canceled();
        else
            emit failed(message);
    }
}
