#include "ui/IconSet.h"

#include <QDir>
#include <QFile>
#include <QHash>
#include <QMutex>
#include <QXmlStreamReader>

namespace mole {
namespace {

    constexpr auto kPrefix = ":/mole/icons/";

    QString number(double value)
    {
        return QString::number(value, 'g', 6);
    }

    /// One element's path data with its opening move made absolute.
    ///
    /// Joining several paths into one is only safe if each still starts where
    /// it said: SVG reads the first `m` of a path as absolute, but the same `m`
    /// after another path's end is relative to that end. So a leading `m x y` is
    /// written `M x y`, and any coordinate pairs that followed it -- implicit
    /// relative line-tos -- get the `l` they meant.
    QString withAbsoluteStart(const QString& d)
    {
        const QString trimmed = d.trimmed();
        if (!trimmed.startsWith(QLatin1Char('m')))
            return trimmed;

        // Numbers as SVG writes them: "1.5-2", ".5.5" and "1e-3" all count.
        int at = 1;
        const auto skipSeparators = [&] {
            while (at < trimmed.size() && (trimmed.at(at).isSpace() || trimmed.at(at) == QLatin1Char(',')))
                ++at;
        };
        const auto readNumber = [&]() -> QString {
            skipSeparators();
            const int start = at;
            if (at < trimmed.size()
                && (trimmed.at(at) == QLatin1Char('-') || trimmed.at(at) == QLatin1Char('+')))
                ++at;
            bool dot = false;
            while (at < trimmed.size()) {
                const QChar c = trimmed.at(at);
                if (c.isDigit()) {
                    ++at;
                } else if (c == QLatin1Char('.') && !dot) {
                    dot = true;
                    ++at;
                } else if ((c == QLatin1Char('e') || c == QLatin1Char('E')) && at > start) {
                    ++at;
                    if (at < trimmed.size()
                        && (trimmed.at(at) == QLatin1Char('-') || trimmed.at(at) == QLatin1Char('+')))
                        ++at;
                } else {
                    break;
                }
            }
            return trimmed.mid(start, at - start);
        };

        const QString x = readNumber();
        const QString y = readNumber();
        skipSeparators();
        QString out = QStringLiteral("M%1 %2").arg(x, y);
        // Anything before the next command letter is a run of relative line-tos.
        if (at < trimmed.size() && !trimmed.at(at).isLetter())
            out += QStringLiteral(" l");
        out += QLatin1Char(' ') + trimmed.mid(at);
        return out;
    }

    double attribute(const QXmlStreamAttributes& attributes, const char* name)
    {
        return attributes.value(QLatin1String(name)).toDouble();
    }

    /// A circle or an ellipse as two half arcs, which is the shortest path
    /// that draws a closed one.
    QString ellipse(double cx, double cy, double rx, double ry)
    {
        return QStringLiteral("M%1 %2 a%3 %4 0 1 0 %5 0 a%3 %4 0 1 0 %6 0 Z")
            .arg(number(cx - rx), number(cy), number(rx), number(ry), number(2 * rx), number(-2 * rx));
    }

    QString rect(double x, double y, double w, double h, double rx, double ry)
    {
        if (rx <= 0 && ry <= 0)
            return QStringLiteral("M%1 %2 h%3 v%4 h%5 Z")
                .arg(number(x), number(y), number(w), number(h), number(-w));
        // SVG's rule: a missing radius takes the other one's value, and neither
        // may exceed half the side.
        if (rx <= 0)
            rx = ry;
        if (ry <= 0)
            ry = rx;
        rx = std::min(rx, w / 2);
        ry = std::min(ry, h / 2);
        return QStringLiteral(
            "M%1 %2 h%3 a%4 %5 0 0 1 %4 %5 v%6 a%4 %5 0 0 1 %7 %5 h%8 a%4 %5 0 0 1 %7 %9 v%10 "
            "a%4 %5 0 0 1 %4 %9 Z")
            .arg(number(x + rx), number(y), number(w - 2 * rx), number(rx), number(ry), number(h - 2 * ry),
                number(-rx), number(-(w - 2 * rx)), number(-ry), number(-(h - 2 * ry)));
    }

    QString polyline(const QString& points)
    {
        const QStringList values = points.simplified()
                                       .replace(QLatin1Char(','), QLatin1Char(' '))
                                       .split(QLatin1Char(' '), Qt::SkipEmptyParts);
        QString out;
        for (int i = 0; i + 1 < values.size(); i += 2)
            out += (i == 0 ? QStringLiteral("M") : QStringLiteral(" L")) + values.at(i) + QLatin1Char(' ')
                + values.at(i + 1);
        return out;
    }

} // namespace

QString IconSet::pathFromSvg(const QByteArray& svg)
{
    QStringList parts;
    QXmlStreamReader xml(svg);
    while (!xml.atEnd()) {
        if (xml.readNext() != QXmlStreamReader::StartElement)
            continue;
        const QStringView element = xml.name();
        const QXmlStreamAttributes a = xml.attributes();
        if (element == QLatin1String("path")) {
            parts.append(withAbsoluteStart(a.value(QLatin1String("d")).toString()));
        } else if (element == QLatin1String("circle")) {
            const double r = attribute(a, "r");
            parts.append(ellipse(attribute(a, "cx"), attribute(a, "cy"), r, r));
        } else if (element == QLatin1String("ellipse")) {
            parts.append(
                ellipse(attribute(a, "cx"), attribute(a, "cy"), attribute(a, "rx"), attribute(a, "ry")));
        } else if (element == QLatin1String("line")) {
            parts.append(QStringLiteral("M%1 %2 L%3 %4")
                    .arg(number(attribute(a, "x1")), number(attribute(a, "y1")), number(attribute(a, "x2")),
                        number(attribute(a, "y2"))));
        } else if (element == QLatin1String("polyline")) {
            parts.append(polyline(a.value(QLatin1String("points")).toString()));
        } else if (element == QLatin1String("polygon")) {
            parts.append(polyline(a.value(QLatin1String("points")).toString()) + QStringLiteral(" Z"));
        } else if (element == QLatin1String("rect")) {
            parts.append(rect(attribute(a, "x"), attribute(a, "y"), attribute(a, "width"),
                attribute(a, "height"), attribute(a, "rx"), attribute(a, "ry")));
        }
    }
    if (xml.hasError())
        return {};
    return parts.join(QLatin1Char(' '));
}

QString IconSet::pathFor(const QString& name)
{
    static QMutex mutex;
    static QHash<QString, QString> cache;
    if (name.isEmpty())
        return {};
    const QMutexLocker locked(&mutex);
    if (const auto found = cache.constFind(name); found != cache.constEnd())
        return *found;
    QString path;
    QFile file(QLatin1String(kPrefix) + name + QStringLiteral(".svg"));
    if (file.open(QIODevice::ReadOnly))
        path = pathFromSvg(file.readAll());
    cache.insert(name, path);
    return path;
}

QStringList IconSet::names()
{
    QStringList out;
    const QDir bundled(QString::fromLatin1(kPrefix).chopped(1));
    for (const QString& file : bundled.entryList({ QStringLiteral("*.svg") }, QDir::Files, QDir::Name))
        out.append(file.chopped(4));
    return out;
}

} // namespace mole
