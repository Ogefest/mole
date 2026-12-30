#include "ui/PastePlan.h"

#include "core/tasks/Extraction.h"
#include "core/text/DateWords.h"

#include <QBuffer>
#include <QDateTime>
#include <QFileInfo>
#include <QImage>
#include <QMimeData>
#include <QUrl>

#include <algorithm>

namespace mole {

namespace {

    struct Encoding
    {
        QLatin1String mime;
        QLatin1String extension;
    };

    /// The picture formats kept as they are, best first. An application offering
    /// several has converted all but one of them, and a PNG has lost nothing.
    constexpr Encoding kKeptAsTheyAre[] = {
        { QLatin1String("image/png"), QLatin1String("png") },
        { QLatin1String("image/jpeg"), QLatin1String("jpg") },
        { QLatin1String("image/webp"), QLatin1String("webp") },
    };

    /// Plain text as such. `QMimeData::hasText()` is true of a list of addresses
    /// as well, and that is not text anybody copied.
    bool offersText(const QMimeData& clipboard)
    {
        return clipboard.hasFormat(QStringLiteral("text/plain"))
            || clipboard.hasFormat(QStringLiteral("text/plain;charset=utf-8"));
    }

    bool offersImage(const QMimeData& clipboard)
    {
        if (clipboard.hasImage())
            return true;
        const QStringList formats = clipboard.formats();
        return std::any_of(formats.begin(), formats.end(),
            [](const QString& format) { return format.startsWith(QLatin1String("image/")); });
    }

    /// The local file one line of text names, or an empty string when it names
    /// none that exists.
    QString fileNamedBy(const QString& line)
    {
        QString path = line;
        if (line.startsWith(QLatin1String("file://"))) {
            path = QUrl(line).toLocalFile();
        } else if (line.startsWith(QLatin1Char(':'))) {
            // Absolute to Qt, and it means something inside this program.
            return {};
        }
        const QFileInfo info(path);
        // Not the root of a disk: a lone "/" is an absolute path of something that
        // exists, and nobody who copied one meant the whole machine.
        if (path.isEmpty() || !info.isAbsolute() || info.isRoot())
            return {};
        // A link whose target has gone is still there to be copied.
        return info.exists() || info.isSymLink() ? path : QString();
    }

    /// Every line's file, or nothing at all when one of them is not one.
    QStringList filesNamedBy(const QString& text)
    {
        QStringList urls;
        for (const QStringView part : QStringView(text).split(QLatin1Char('\n'))) {
            const QString line = part.trimmed().toString();
            if (line.isEmpty())
                continue;
            const QString path = fileNamedBy(line);
            if (path.isEmpty())
                return {};
            urls.append(QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded));
        }
        return urls;
    }

    /// The picture on the clipboard as somebody's application decoded it, or as
    /// Qt can decode it from a format this does not keep.
    QImage decodedPicture(const QMimeData& clipboard)
    {
        QImage image = qvariant_cast<QImage>(clipboard.imageData());
        if (!image.isNull())
            return image;
        for (const QString& format : clipboard.formats()) {
            if (format.startsWith(QLatin1String("image/")) && image.loadFromData(clipboard.data(format)))
                return image;
        }
        return {};
    }

    /// "Pasted image 2026-12-21 14-03-22.png", or the first of "… (2).png" that is
    /// free. Dashes in the time because a colon is not a legal character in a
    /// name on Windows or on most shares.
    QString madeUpName(const QString& what, const QString& extension, const QDateTime& now,
        const std::function<bool(const QString&)>& taken)
    {
        const QString stem
            = QStringLiteral("Pasted %1 %2 %3")
                  .arg(what, dateInWords(now.date()), now.time().toString(QStringLiteral("HH-mm-ss")));
        const QString suffix = QLatin1Char('.') + extension;
        // Counted before the extension: a "(2)" after it would be the extension.
        return extraction::freeName(stem, [&](const QString& candidate) { return taken(candidate + suffix); })
            + suffix;
    }

} // namespace

PastePlan pastePlan(
    const QMimeData& clipboard, const QDateTime& now, const std::function<bool(const QString&)>& taken)
{
    PastePlan plan;

    if (clipboard.hasUrls()) {
        for (const QUrl& url : clipboard.urls()) {
            if (url.isLocalFile())
                plan.urls.append(url.toString(QUrl::FullyEncoded));
            else
                ++plan.leftOut;
        }
        if (!plan.urls.isEmpty()) {
            plan.kind = PastePlan::Kind::Files;
            return plan;
        }
        // A list with no file in it names no files, so what else is offered is
        // asked next: a picture copied out of a page can come with its address.
    }

    const QString text = offersText(clipboard) ? clipboard.text() : QString();
    plan.urls = filesNamedBy(text);
    if (!plan.urls.isEmpty()) {
        plan.kind = PastePlan::Kind::Files;
        return plan;
    }

    for (const Encoding& encoding : kKeptAsTheyAre) {
        plan.bytes = clipboard.data(encoding.mime);
        if (plan.bytes.isEmpty())
            continue;
        plan.kind = PastePlan::Kind::Image;
        plan.name = madeUpName(QStringLiteral("image"), encoding.extension, now, taken);
        return plan;
    }
    if (offersImage(clipboard)) {
        const QImage image = decodedPicture(clipboard);
        QBuffer buffer(&plan.bytes);
        buffer.open(QIODevice::WriteOnly);
        if (!image.isNull() && image.save(&buffer, "PNG")) {
            plan.kind = PastePlan::Kind::Image;
            plan.name = madeUpName(QStringLiteral("image"), QStringLiteral("png"), now, taken);
            return plan;
        }
        plan.bytes.clear();
    }

    if (!text.isEmpty()) {
        plan.kind = PastePlan::Kind::Text;
        plan.name = madeUpName(QStringLiteral("text"), QStringLiteral("txt"), now, taken);
        plan.bytes = text.toUtf8();
    }
    return plan;
}

bool clipboardOffersAPaste(const QMimeData& clipboard)
{
    return clipboard.hasUrls() || offersImage(clipboard) || offersText(clipboard);
}

} // namespace mole
