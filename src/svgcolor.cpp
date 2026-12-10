#include "svgcolor.h"
#include <QBuffer>
#include <QColor>
#include <QColorTransform>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QRectF>
#include <QRegularExpression>
#include <QSet>
#include <QCryptographicHash>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>
#include <cmath>
#include <zlib.h>

namespace QvColor {
namespace {
constexpr qsizetype MaximumSvgBytes = 64 * 1024 * 1024;
bool paintProperty(const QString &name)
{
    static const QSet<QString> names{ "fill",        "stroke",         "color",      "stop-color",
                                      "flood-color", "lighting-color", "solid-color" };
    return names.contains(name.toLower());
}
double number(QString value, bool *ok)
{
    const bool percent = value.endsWith('%');
    if (percent)
        value.chop(1);
    const double result = value.toDouble(ok) / (percent ? 100.0 : 1.0);
    *ok = *ok && std::isfinite(result);
    return result;
}
QColor parsePaint(const QString &value, QColorSpace *source)
{
    *source = QColorSpace::SRgb;
    static const QRegularExpression modern(
            "^color\\(\\s*(display-p3|srgb|srgb-linear)\\s+([^()]+)\\)$",
            QRegularExpression::CaseInsensitiveOption);
    const auto match = modern.match(value);
    if (match.hasMatch()) {
        QString components = match.captured(2);
        components.replace('/', " / ");
        const auto parts = components.split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
        if (parts.size() != 3 && !(parts.size() == 5 && parts[3] == "/"))
            return { };
        double rgba[4] = { 0, 0, 0, 1 };
        for (int i = 0; i < 4; ++i) {
            if (i == 3 && parts.size() == 3)
                break;
            bool ok = false;
            rgba[i] = number(parts[i == 3 ? 4 : i], &ok);
            if (!ok)
                return { };
            rgba[i] = qBound(0.0, rgba[i], 1.0);
        }
        const QString name = match.captured(1).toLower();
        *source = name == "display-p3"  ? QColorSpace::DisplayP3
                : name == "srgb-linear" ? QColorSpace::SRgbLinear
                                        : QColorSpace::SRgb;
        return QColor::fromRgbF(rgba[0], rgba[1], rgba[2], rgba[3]);
    }
    static const QRegularExpression rgb("^(rgb|rgba)\\(\\s*([^()]+)\\)$",
                                        QRegularExpression::CaseInsensitiveOption);
    const auto rgbMatch = rgb.match(value);
    if (rgbMatch.hasMatch()) {
        const auto parts = rgbMatch.captured(2).split(QRegularExpression("\\s*,\\s*"));
        if (parts.size() != 3 && parts.size() != 4)
            return { };
        double rgba[4] = { 0, 0, 0, 1 };
        for (int i = 0; i < parts.size(); ++i) {
            bool ok = false;
            rgba[i] = number(parts[i], &ok);
            if (!ok)
                return { };
            if (i < 3 && !parts[i].endsWith('%'))
                rgba[i] /= 255.0;
            rgba[i] = qBound(0.0, rgba[i], 1.0);
        }
        return QColor::fromRgbF(rgba[0], rgba[1], rgba[2], rgba[3]);
    }
    return QColor(value);
}

QColor parseOpaqueCssColor(const QString &value, QColorSpace *space)
{
    // QColor and CSS order the components of eight-digit hex colors differently.
    if (value.startsWith('#') && value.size() != 4 && value.size() != 7)
        return { };
    const QColor color = parsePaint(value, space);
    return color.isValid() && color.alphaF() == 1.0 ? color : QColor();
}

// Split declarations and function arguments without splitting a nested var()
// fallback, a quoted string or the contents of url().
QList<QStringView> splitCss(QStringView text, QChar separator)
{
    QList<QStringView> parts;
    qsizetype start = 0;
    int depth = 0;
    QChar quote;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text[i];
        if (c == '\\') {
            ++i;
        } else if (!quote.isNull()) {
            if (c == quote)
                quote = { };
        } else if (c == '\'' || c == '"') {
            quote = c;
        } else if (c == '(') {
            ++depth;
        } else if (c == ')') {
            if (--depth < 0)
                return { };
        } else if (c == separator && depth == 0) {
            parts.append(text.mid(start, i - start).trimmed());
            start = i + 1;
        }
    }
    if (depth != 0 || !quote.isNull())
        return { };
    parts.append(text.mid(start).trimmed());
    return parts;
}

struct CssDeclaration
{
    QString value;
    int priority = 0;
};

struct SvgTheme
{
    QHash<QString, CssDeclaration> properties;
    CssDeclaration background;
    QRectF canvas;
};

bool takeImportant(QString &value)
{
    static const QRegularExpression important("!\\s*important\\s*$",
                                              QRegularExpression::CaseInsensitiveOption);
    const auto match = important.match(value);
    if (match.hasMatch())
        value = value.left(match.capturedStart()).trimmed();
    return match.hasMatch();
}

const QRegularExpression &cssComment()
{
    static const QRegularExpression pattern("/\\*.*?\\*/",
                                            QRegularExpression::DotMatchesEverythingOption);
    return pattern;
}

// Ranks use specificity within this subset: svg, :root, then inline style.
// A rank of zero detects custom properties outside the supported root scope.
bool readThemeDeclarations(const QString &css, int rank, SvgTheme &theme)
{
    QString clean = css;
    clean.remove(cssComment());
    const auto declarations = splitCss(clean, ';');
    if (declarations.isEmpty())
        return false;
    for (const QStringView declaration : declarations) {
        const auto colon = declaration.indexOf(':');
        if (colon < 0)
            continue;
        const QString name = declaration.left(colon).trimmed().toString();
        const bool custom = name.startsWith("--");
        if (custom && rank == 0)
            return false;
        const bool background = rank == 3
                && (name.compare("background", Qt::CaseInsensitive) == 0
                    || name.compare("background-color", Qt::CaseInsensitive) == 0);
        if (!custom && !background)
            continue;
        QString value = declaration.mid(colon + 1).trimmed().toString();
        const int priority = rank + (takeImportant(value) ? 3 : 0);
        auto &selected = custom ? theme.properties[name] : theme.background;
        if (priority >= selected.priority)
            selected = { value, priority };
    }
    return true;
}

bool readThemeStylesheet(QString css, SvgTheme &theme)
{
    css.remove(cssComment());
    qsizetype offset = 0;
    for (qsizetype open = css.indexOf('{'); open >= 0; open = css.indexOf('{', offset)) {
        const qsizetype close = css.indexOf('}', open + 1);
        const qsizetype nested = css.indexOf('{', open + 1);
        if (close < 0 || (nested >= 0 && nested < close))
            return false;
        // Top-level statements such as @import precede a flat rule.
        const auto prelude = splitCss(QStringView(css).mid(offset, open - offset), ';');
        if (prelude.isEmpty())
            return false;
        const QStringView selector = prelude.constLast();
        const int rank = selector == QLatin1String("svg") ? 1
                : selector == QLatin1String(":root")      ? 2
                                                          : 0;
        if (!readThemeDeclarations(css.mid(open + 1, close - open - 1), rank, theme))
            return false;
        offset = close + 1;
    }
    return true;
}

QRectF svgCanvas(const QXmlStreamAttributes &attributes)
{
    const auto viewBox = attributes.value("viewBox").toString().trimmed().split(
            QRegularExpression("[,\\s]+"), Qt::SkipEmptyParts);
    if (viewBox.size() == 4) {
        qreal coordinates[4];
        for (int i = 0; i < 4; ++i) {
            bool ok = false;
            coordinates[i] = viewBox[i].toDouble(&ok);
            if (!ok || !std::isfinite(coordinates[i]))
                return { };
        }
        return QRectF(coordinates[0], coordinates[1], coordinates[2], coordinates[3]);
    }
    const auto length = [](QString value) {
        if (value.endsWith("px"))
            value.chop(2);
        const double result = value.toDouble();
        return std::isfinite(result) ? result : 0.0;
    };
    return QRectF(0, 0, length(attributes.value("width").toString().trimmed()),
                  length(attributes.value("height").toString().trimmed()));
}

bool readSvgTheme(const QByteArray &xml, SvgTheme &theme)
{
    QXmlStreamReader reader(xml);
    if (!reader.readNextStartElement() || reader.name() != QLatin1String("svg")
        || (!reader.namespaceUri().isEmpty()
            && reader.namespaceUri() != QLatin1String("http://www.w3.org/2000/svg")))
        return false;
    const QString rootStyle = reader.attributes().value("style").toString();
    theme.canvas = svgCanvas(reader.attributes());
    while (!reader.atEnd()) {
        reader.readNext();
        if (!reader.isStartElement())
            continue;
        const auto style = reader.attributes().value("style");
        if (reader.name() == QLatin1String("svg")
            || (style.contains(QLatin1String("--"))
                && !readThemeDeclarations(style.toString(), 0, theme)))
            return false;
        if (reader.name() == QLatin1String("style")
            && !readThemeStylesheet(reader.readElementText(), theme))
            return false;
    }
    return !reader.hasError() && readThemeDeclarations(rootStyle, 3, theme);
}

bool cssFunction(const QString &value, const char *name)
{
    return value.startsWith(QLatin1String(name), Qt::CaseInsensitive) && value.endsWith(')');
}

QString resolveThemePaint(const QString &value, const SvgTheme &theme, QSet<QString> &active,
                          int &budget, int depth, bool &unsupported);

QString mixThemePaint(const QList<QStringView> &parts, const SvgTheme &theme, QSet<QString> &active,
                      int &budget, int depth, bool &unsupported)
{
    static const QRegularExpression srgb("^in\\s+srgb$", QRegularExpression::CaseInsensitiveOption);
    if (parts.size() != 3 || !srgb.match(parts[0].toString()).hasMatch())
        return { };
    QColor colors[2];
    double weights[2] = { -1, -1 };
    static const QRegularExpression percentage(
            "(?:^|\\s)([+-]?(?:[0-9]+(?:\\.[0-9]*)?|\\.[0-9]+))%$");
    for (int i = 0; i < 2; ++i) {
        QString paint = parts[i + 1].toString();
        const auto weight = percentage.match(paint);
        if (weight.hasMatch()) {
            weights[i] = weight.captured(1).toDouble() / 100.0;
            if (weights[i] < 0 || weights[i] > 1)
                return { };
            paint = paint.left(weight.capturedStart()).trimmed();
        }
        QColorSpace space;
        paint = resolveThemePaint(paint, theme, active, budget, depth + 1, unsupported);
        colors[i] = parseOpaqueCssColor(paint, &space);
        if (!colors[i].isValid() || space != QColorSpace::SRgb)
            return { };
    }
    if (weights[0] < 0 && weights[1] < 0)
        weights[0] = weights[1] = 0.5;
    if (weights[0] < 0)
        weights[0] = 1 - weights[1];
    if (weights[1] < 0)
        weights[1] = 1 - weights[0];
    const double total = weights[0] + weights[1];
    if (total < 1.0 - 1e-12)
        return { };
    const double fraction = weights[0] / total;
    const auto mix = [&](double first, double second) {
        return qRound(255 * (first * fraction + second * (1 - fraction)));
    };
    return QColor(mix(colors[0].redF(), colors[1].redF()),
                  mix(colors[0].greenF(), colors[1].greenF()),
                  mix(colors[0].blueF(), colors[1].blueF()))
            .name();
}

QString resolveThemePaint(const QString &value, const SvgTheme &theme, QSet<QString> &active,
                          int &budget, int depth, bool &unsupported)
{
    if (--budget < 0 || depth > 32) {
        unsupported = true;
        return { };
    }
    if (cssFunction(value, "var(")) {
        const auto parts = splitCss(QStringView(value).mid(4, value.size() - 5), ',');
        if (parts.isEmpty() || parts.size() > 2 || !parts[0].startsWith(QLatin1String("--"))) {
            unsupported = true;
            return { };
        }
        const QString name = parts[0].toString();
        if (active.contains(name)) {
            unsupported = true;
            return { };
        }
        const auto variable = theme.properties.constFind(name);
        if (variable != theme.properties.constEnd()) {
            active.insert(name);
            const QString paint = resolveThemePaint(variable->value, theme, active, budget,
                                                    depth + 1, unsupported);
            active.remove(name);
            if (!paint.isEmpty() || unsupported)
                return paint;
        }
        if (parts.size() == 2)
            return resolveThemePaint(parts[1].toString(), theme, active, budget, depth + 1,
                                     unsupported);
        return { };
    }
    if (cssFunction(value, "color-mix(")) {
        const auto parts = splitCss(QStringView(value).mid(10, value.size() - 11), ',');
        const QString mixed = mixThemePaint(parts, theme, active, budget, depth, unsupported);
        unsupported = unsupported || mixed.isEmpty();
        return mixed;
    }
    return value;
}

QString resolveThemePaint(QString value, const SvgTheme &theme)
{
    const bool important = takeImportant(value);
    QSet<QString> active;
    int budget = 256;
    bool unsupported = false;
    QString paint = resolveThemePaint(value.trimmed(), theme, active, budget, 0, unsupported);
    if (important && !paint.isEmpty())
        paint += " !important";
    return unsupported ? QString() : paint;
}

struct PaintServers
{
    QVector<QColor> colors;
    QString prefix;
};
QString normalizePaint(QString value, QString *error, PaintServers *servers,
                       const QString &property)
{
    QString important;
    if (value.trimmed().endsWith("!important", Qt::CaseInsensitive)) {
        value = value.left(value.lastIndexOf('!'));
        important = " !important";
    }
    value = value.trimmed();
    // References and inherited values keep their semantics; their declarations
    // are converted at their definition, rather than flattened at each use.
    if (value.startsWith("url(", Qt::CaseInsensitive)) {
        const int end = value.indexOf(')');
        if (end >= 0 && !value.mid(end + 1).trimmed().isEmpty())
            return value.left(end + 1) + ' '
                    + normalizePaint(value.mid(end + 1), error, servers, property) + important;
        return value + important;
    }
    QColorSpace source;
    QColor color = parsePaint(value, &source);
    if (!color.isValid()) {
        if (value.contains(QRegularExpression("\\bcolor\\s*\\(",
                                              QRegularExpression::CaseInsensitiveOption)))
            *error = QStringLiteral("Unsupported or invalid SVG color expression: %1")
                             .arg(value.left(160));
        return value + important;
    }
    color = source.transformationToColorSpace(QColorSpace::DisplayP3).map(color);
    // SVG Tiny solidColor carries intrinsic alpha independently of inherited
    // fill/stroke opacity. Qt supports it, whereas rgba() becomes black.
    if (color.alphaF() < 1.0 && (property == "fill" || property == "stroke")) {
        const QString id = servers->prefix + QString::number(servers->colors.size());
        servers->colors.append(color);
        return "url(#" + id + ')' + important;
    }
    if (color.alphaF() < 1.0) {
        *error = QStringLiteral("Alpha in SVG %1 requires an opacity property").arg(property);
        return { };
    }
    return color.name(QColor::HexRgb) + important;
}

const QRegularExpression &themeFunction()
{
    static const QRegularExpression pattern("\\b(?:var|color-mix)\\(",
                                            QRegularExpression::CaseInsensitiveOption);
    return pattern;
}

QString preparePaint(QString value, const QString &name, const SvgTheme *theme, bool wide,
                     QString *error, PaintServers *servers)
{
    if (theme && value.contains(themeFunction())) {
        const QString resolved = resolveThemePaint(value, *theme);
        if (!resolved.isEmpty())
            value = resolved;
    }
    return wide ? normalizePaint(value, error, servers, name) : value;
}

QString normalizeStyle(QString css, const SvgTheme *theme, bool wide, QString *error,
                       PaintServers *servers)
{
    static const QRegularExpression declarations("(^|[;{])([\\s\\w-]+):([^;{}]+)");
    if (theme)
        css.remove(cssComment());
    QString result;
    qsizetype offset = 0;
    auto matches = declarations.globalMatch(css);
    while (matches.hasNext()) {
        const auto match = matches.next();
        const QString name = match.captured(2).trimmed().toLower();
        // Qt's CSS parser can skip subsequent rules after encountering a
        // custom property. Its value has already been collected from the source.
        if (theme && name.startsWith("--")) {
            result += css.mid(offset, match.capturedStart(2) - offset);
        } else {
            result += css.mid(offset, match.capturedStart(3) - offset);
            result += paintProperty(name)
                    ? preparePaint(match.captured(3), name, theme, wide, error, servers)
                    : match.captured(3);
        }
        offset = match.capturedEnd(3);
    }
    return result + css.mid(offset);
}

void writeThemeBackground(QXmlStreamWriter &writer, const SvgTheme &theme, const QString &prefix,
                          bool wide)
{
    if (!theme.canvas.isValid() || theme.background.value.isEmpty())
        return;
    QColorSpace source;
    const QColor paint =
            parseOpaqueCssColor(resolveThemePaint(theme.background.value, theme), &source);
    if (!paint.isValid() || (!wide && source != QColorSpace::SRgb))
        return;
    const QColor color =
            wide ? source.transformationToColorSpace(QColorSpace::DisplayP3).map(paint) : paint;
    writer.writeStartElement(prefix.isEmpty() ? QStringLiteral("rect") : prefix + ":rect");
    writer.writeAttribute("x", QString::number(theme.canvas.x(), 'g', 17));
    writer.writeAttribute("y", QString::number(theme.canvas.y(), 'g', 17));
    writer.writeAttribute("width", QString::number(theme.canvas.width(), 'g', 17));
    writer.writeAttribute("height", QString::number(theme.canvas.height(), 'g', 17));
    writer.writeAttribute("style", "fill:" + color.name() + ";stroke:none");
    writer.writeEndElement();
}

QString normalizeImage(const QString &href, const QString &path, QString *error)
{
    if (href.startsWith('#'))
        return href;
    QImage image;
    if (href.startsWith("data:", Qt::CaseInsensitive)) {
        const int separator = href.indexOf(',');
        if (separator < 0 || !href.left(separator).endsWith(";base64", Qt::CaseInsensitive)) {
            *error = QStringLiteral(
                    "Wide-color SVG images require a base64 image data URL or a local image");
            return { };
        }
        image.loadFromData(QByteArray::fromBase64(href.mid(separator + 1).toLatin1()));
    } else if (!href.contains("://")) {
        image.load(QFileInfo(path).dir().absoluteFilePath(href));
    }
    if (image.isNull()) {
        *error = QStringLiteral("An image in the wide-color SVG could not be color converted");
        return { };
    }
    if (!image.colorSpace().isValid())
        image.setColorSpace(QColorSpace::SRgb);
    image = image.convertedToColorSpace(QColorSpace::DisplayP3);
    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    if (!image.save(&buffer, "PNG")) {
        *error = QStringLiteral("An SVG image could not be normalized");
        return { };
    }
    return "data:image/png;base64," + QString::fromLatin1(png.toBase64());
}
} // namespace
QByteArray prepareSvg(const QByteArray &encoded, const QString &sourcePath, QColorSpace *space,
                      QString *error)
{
    error->clear();
    *space = QColorSpace::SRgb;
    QByteArray xml = encoded;
    if (encoded.startsWith(QByteArray::fromHex("1f8b"))) {
        z_stream stream{ };
        if (inflateInit2(&stream, 15 + 16) != Z_OK) {
            *error = "SVG decompressor initialization failed";
            return { };
        }
        stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(encoded.constData()));
        stream.avail_in = encoded.size();
        xml.clear();
        int status;
        do {
            char block[32768];
            stream.next_out = reinterpret_cast<Bytef *>(block);
            stream.avail_out = sizeof(block);
            status = inflate(&stream, Z_NO_FLUSH);
            xml.append(block, sizeof(block) - stream.avail_out);
        } while (status == Z_OK && xml.size() <= MaximumSvgBytes);
        inflateEnd(&stream);
        if (status != Z_STREAM_END || xml.size() > MaximumSvgBytes) {
            *error = "Compressed SVG is invalid or exceeds the decoded size limit";
            return { };
        }
    }
    if (xml.size() > MaximumSvgBytes) {
        *error = "SVG exceeds the decoded size limit";
        return { };
    }
    const QString text = QString::fromUtf8(xml);
    const QRegularExpression modernColor("\\bcolor\\s*\\(",
                                         QRegularExpression::CaseInsensitiveOption);
    bool wide = text.contains(modernColor);
    bool images = text.contains("<image");
    bool themeCss = text.contains(themeFunction());
    // XML permits UTF-16. Byte-oriented UTF-8 scanning cannot see its CSS
    // tokens; let the XML reader detect the encoding before choosing a path.
    if (xml.contains('\0')) {
        QXmlStreamReader scan(xml);
        while (!scan.atEnd()) {
            scan.readNext();
            if (scan.isStartElement()) {
                images = images || scan.name() == QLatin1String("image");
                for (const auto &attribute : scan.attributes()) {
                    const QString value = attribute.value().toString();
                    wide = wide || value.contains(modernColor);
                    themeCss = themeCss || value.contains(themeFunction());
                }
            } else if (scan.isCharacters()) {
                const QString value = scan.text().toString();
                wide = wide || value.contains(modernColor);
                themeCss = themeCss || value.contains(themeFunction());
            }
        }
        if (scan.hasError()) {
            *error = scan.errorString();
            return { };
        }
    }
    SvgTheme svgTheme;
    const SvgTheme *theme = themeCss && readSvgTheme(xml, svgTheme) ? &svgTheme : nullptr;
    if (!wide && !images && !theme)
        return xml;
    if (wide)
        *space = QColorSpace::DisplayP3;
    QXmlStreamReader reader(xml);
    QByteArray output;
    QXmlStreamWriter writer(&output);
    PaintServers servers;
    servers.prefix =
            "_fovelle_color_"
            + QString::fromLatin1(
                    QCryptographicHash::hash(xml, QCryptographicHash::Sha256).toHex().left(24))
            + '_';
    bool inStyle = false;
    int depth = 0;
    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.isStartElement()) {
            ++depth;
            inStyle = reader.name() == QLatin1String("style");
            writer.writeStartElement(reader.qualifiedName().toString());
            for (const auto &ns : reader.namespaceDeclarations()) {
                if (ns.prefix().isEmpty())
                    writer.writeDefaultNamespace(ns.namespaceUri().toString());
                else
                    writer.writeNamespace(ns.namespaceUri().toString(), ns.prefix().toString());
            }
            const QString animationProperty = reader.attributes().value("attributeName").toString();
            for (const auto &attribute : reader.attributes()) {
                const QString name = attribute.name().toString();
                QString value = attribute.value().toString();
                if ((wide || theme) && paintProperty(name))
                    value = preparePaint(value, name, theme, wide, error, &servers);
                else if ((wide || theme) && name == "style")
                    value = normalizeStyle(value, theme, wide, error, &servers);
                else if (reader.name() == QLatin1String("image") && name == "href") {
                    if (wide)
                        value = normalizeImage(value, sourcePath, error);
                    else if (!value.startsWith("data:") && !value.contains("://")
                             && !value.startsWith('#'))
                        value = QFileInfo(sourcePath).dir().absoluteFilePath(value);
                } else if (wide && paintProperty(animationProperty)
                           && (name == "from" || name == "to" || name == "values")) {
                    QStringList values = value.split(';');
                    for (QString &v : values)
                        v = normalizePaint(v, error, &servers, animationProperty);
                    value = values.join(';');
                }
                writer.writeAttribute(attribute.qualifiedName().toString(), value);
            }
            if (theme && depth == 1)
                writeThemeBackground(writer, *theme, reader.prefix().toString(), wide);
        } else if ((wide || theme) && reader.isCharacters() && inStyle)
            writer.writeCharacters(
                    normalizeStyle(reader.text().toString(), theme, wide, error, &servers));
        else {
            if (reader.isEndElement()) {
                if (depth == 1 && !servers.colors.isEmpty()) {
                    writer.writeStartElement("defs");
                    for (int i = 0; i < servers.colors.size(); ++i) {
                        const QColor color = servers.colors[i];
                        writer.writeStartElement("solidColor");
                        writer.writeAttribute("id", servers.prefix + QString::number(i));
                        writer.writeAttribute("solid-color", color.name(QColor::HexRgb));
                        writer.writeAttribute("solid-opacity",
                                              QString::number(color.alphaF(), 'g', 9));
                        writer.writeEndElement();
                    }
                    writer.writeEndElement();
                }
                --depth;
                inStyle = false;
            }
            writer.writeCurrentToken(reader);
        }
        if (!error->isEmpty())
            return { };
        if (output.size() > MaximumSvgBytes) {
            *error = "Normalized SVG exceeds the size limit";
            return { };
        }
    }
    if (reader.hasError()) {
        *error = reader.errorString();
        return { };
    }
    return output;
}
} // namespace QvColor
