// Renders the text fixtures in this directory: screenshot-like pictures of
// Polish and English text whose ground truth is exact, because the text was
// written here rather than read off a screen. See README.md beside this file and
// MOLE-473.
//
// Not part of the build. generate.sh compiles and runs it; the PNGs and the .txt
// files it writes are what the repository keeps, so a different machine's fonts
// change nothing until somebody regenerates on purpose.

#include <QFile>
#include <QFont>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QStringList>
#include <QTextStream>

#include <functional>

namespace {

struct Theme
{
    QColor background;
    QColor panel;
    QColor text;
    QColor muted;
    QColor accent;
    QColor accentText;
};

const Theme kLight { QColor("#ffffff"), QColor("#eef0f3"), QColor("#1d1f23"), QColor("#6b7280"),
    QColor("#2f6fde"), QColor("#ffffff") };
const Theme kDark { QColor("#17191d"), QColor("#262a31"), QColor("#e6e8eb"), QColor("#9aa1ab"),
    QColor("#3b82f6"), QColor("#ffffff") };

/// One picture being drawn: the painter, the theme, and the lines of ground truth
/// in the order a reader takes them -- top to bottom, then left to right.
struct Canvas
{
    QPainter* painter = nullptr;
    Theme theme;
    QStringList truth;
    int width = 0;
};

QFont font(const QString& family, int pixelSize, bool bold = false)
{
    QFont f(family);
    f.setPixelSize(pixelSize);
    f.setBold(bold);
    f.setHintingPreference(QFont::PreferFullHinting);
    return f;
}

/// Breaks `text` into lines no wider than `width` in `f`, word by word.
QStringList wrap(const QString& text, const QFont& f, int width)
{
    const QFontMetrics metrics(f);
    QStringList lines;
    QString line;
    for (const QString& word : text.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
        const QString candidate = line.isEmpty() ? word : line + QLatin1Char(' ') + word;
        if (!line.isEmpty() && metrics.horizontalAdvance(candidate) > width) {
            lines << line;
            line = word;
        } else {
            line = candidate;
        }
    }
    if (!line.isEmpty())
        lines << line;
    return lines;
}

/// Draws wrapped text at (x, y) and records every line. Answers the y below it.
int paragraph(Canvas& c, const QString& text, const QFont& f, const QColor& colour, int x, int y, int width,
    qreal leading = 1.35)
{
    const QFontMetrics metrics(f);
    c.painter->setFont(f);
    c.painter->setPen(colour);
    const int step = qRound(metrics.height() * leading);
    for (const QString& line : wrap(text, f, width)) {
        c.painter->drawText(x, y + metrics.ascent(), line);
        c.truth << line;
        y += step;
    }
    return y;
}

int chat(Canvas& c, const QList<QPair<bool, QString>>& messages, const QStringList& times, const QString& who)
{
    QPainter& p = *c.painter;
    p.fillRect(0, 0, c.width, 56, c.theme.panel);
    const QFont title = font(QStringLiteral("Cantarell"), 17, true);
    p.setFont(title);
    p.setPen(c.theme.text);
    p.drawText(24, 36, who);
    c.truth << who;

    const QFont body = font(QStringLiteral("DejaVu Sans"), 14);
    const QFont small = font(QStringLiteral("DejaVu Sans"), 11);
    const QFontMetrics bm(body);
    int y = 80;
    for (int i = 0; i < messages.size(); ++i) {
        const bool mine = messages[i].first;
        const int maxWidth = c.width * 6 / 10;
        const QStringList lines = wrap(messages[i].second, body, maxWidth - 28);
        int textWidth = 0;
        for (const QString& line : lines)
            textWidth = qMax(textWidth, bm.horizontalAdvance(line));
        const int step = qRound(bm.height() * 1.3);
        const int boxW = textWidth + 28;
        const int boxH = lines.size() * step + 14 + 18;
        const int x = mine ? c.width - boxW - 24 : 24;
        QPainterPath bubble;
        bubble.addRoundedRect(x, y, boxW, boxH, 14, 14);
        p.fillPath(bubble, mine ? c.theme.accent : c.theme.panel);
        p.setFont(body);
        p.setPen(mine ? c.theme.accentText : c.theme.text);
        int ty = y + 10;
        for (const QString& line : lines) {
            p.drawText(x + 14, ty + bm.ascent(), line);
            c.truth << line;
            ty += step;
        }
        p.setFont(small);
        p.setPen(mine ? c.theme.accentText : c.theme.muted);
        const QString time = times.value(i);
        p.drawText(x + boxW - 14 - QFontMetrics(small).horizontalAdvance(time), y + boxH - 8, time);
        c.truth << time;
        y += boxH + 14;
    }
    return y;
}

int slide(Canvas& c, const QString& heading, const QStringList& bullets, const QString& footer)
{
    QPainter& p = *c.painter;
    p.fillRect(0, 0, c.width, 8, c.theme.accent);
    int y = paragraph(c, heading, font(QStringLiteral("Cantarell"), 34, true), c.theme.text, 64, 64, c.width - 128);
    y += 24;
    const QFont body = font(QStringLiteral("DejaVu Sans"), 20);
    for (const QString& bullet : bullets) {
        p.setBrush(c.theme.accent);
        p.setPen(Qt::NoPen);
        p.drawEllipse(QPointF(76, y + 14), 5, 5);
        y = paragraph(c, bullet, body, c.theme.text, 96, y, c.width - 160) + 14;
    }
    return paragraph(c, footer, font(QStringLiteral("DejaVu Sans"), 13), c.theme.muted, 64, y + 24, c.width - 128);
}

int list(Canvas& c, const QString& heading, const QList<QPair<QString, QString>>& rows)
{
    QPainter& p = *c.painter;
    paragraph(c, heading, font(QStringLiteral("Cantarell"), 20, true), c.theme.text, 24, 20, c.width - 48);
    const QFont name = font(QStringLiteral("DejaVu Sans"), 14);
    const QFont state = font(QStringLiteral("DejaVu Sans"), 12);
    int y = 70;
    for (int i = 0; i < rows.size(); ++i) {
        if (i % 2 == 0)
            p.fillRect(0, y - 6, c.width, 36, c.theme.panel);
        p.setFont(name);
        p.setPen(c.theme.text);
        p.drawText(24, y + 16, rows[i].first);
        p.setFont(state);
        p.setPen(c.theme.muted);
        p.drawText(c.width - 24 - QFontMetrics(state).horizontalAdvance(rows[i].second), y + 16, rows[i].second);
        c.truth << rows[i].first + QStringLiteral(" ") + rows[i].second;
        y += 36;
    }
    return y;
}

/// Renders one picture at `scale` and writes the PNG and its ground truth.
bool render(const QString& name, int width, int height, qreal scale, const Theme& theme,
    const std::function<int(Canvas&)>& draw)
{
    QImage image(qRound(width * scale), qRound(height * scale), QImage::Format_RGB32);
    image.fill(theme.background);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::TextAntialiasing);
    painter.scale(scale, scale);
    Canvas canvas;
    canvas.painter = &painter;
    canvas.theme = theme;
    canvas.width = width;
    const int bottom = draw(canvas);
    painter.end();
    // Text drawn past the edge would be in the ground truth and not in the
    // picture, and every reader would be marked wrong for missing it.
    if (bottom > height) {
        qWarning("%s: the text runs to %d, past the picture's %d", qPrintable(name), bottom, height);
        return false;
    }

    // Grey: a screenshot's colour carries nothing a reader needs, and an eight-bit
    // palette keeps the files a fraction of the size.
    if (!image.convertToFormat(QImage::Format_Grayscale8).save(name + QStringLiteral(".png")))
        return false;
    QFile truth(name + QStringLiteral(".txt"));
    if (!truth.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    QTextStream(&truth) << canvas.truth.join(QLatin1Char('\n')) << '\n';
    return true;
}

const QList<QPair<bool, QString>> kChatPl {
    { false, QStringLiteral("Cześć! Wysłałam ci prezentację z wynikami za trzeci kwartał.") },
    { true, QStringLiteral("Dzięki, zerknę po spotkaniu. Czy są tam też koszty logistyki?") },
    { false, QStringLiteral("Tak, na slajdzie siódmym. Źródła danych są w przypisach pod wykresem.") },
    { true, QStringLiteral("Świetnie. Pogadamy jutro o 9:30 przy kawie w małej sali.") },
    { false, QStringLiteral("Pamiętaj, żeby zabrać ładowarkę, bo rzutnik się wyłącza.") },
};
const QStringList kChatPlTimes { QStringLiteral("10:42"), QStringLiteral("10:44"), QStringLiteral("10:45"),
    QStringLiteral("10:47"), QStringLiteral("10:52") };

const QList<QPair<bool, QString>> kChatEn {
    { false, QStringLiteral("Did Zoë send the slides from the Łódź office yet?") },
    { true, QStringLiteral("Yes, the quarterly results deck is in the shared folder.") },
    { false, QStringLiteral("Great. Can we meet at the café near Plac Grunwaldzki at noon?") },
    { true, QStringLiteral("Sure, I will bring the printed handouts and the budget sheet.") },
};
const QStringList kChatEnTimes { QStringLiteral("09:12"), QStringLiteral("09:15"), QStringLiteral("09:16"),
    QStringLiteral("09:20") };

const QString kParagraphPl = QStringLiteral(
    "Zażółć gęślą jaźń. W sprawozdaniu za ubiegły rok zarząd zwrócił uwagę na rosnące koszty energii oraz na "
    "opóźnienia w dostawach podzespołów, które wpłynęły na terminy realizacji zamówień. Mimo to przychody ze "
    "sprzedaży wzrosły o dwanaście procent, a liczba stałych klientów przekroczyła tysiąc dwieście. Najwięcej "
    "nowych umów podpisano w województwie łódzkim i świętokrzyskim. W przyszłym kwartale planowane jest "
    "uruchomienie drugiej linii produkcyjnej w Żyrardowie oraz rozbudowa magazynu w Gdańsku.");
const QString kParagraphEn = QStringLiteral(
    "The committee reviewed the proposal from the Kraków team, which suggests moving the archive of scanned "
    "invoices to cheaper storage. Their estimate assumes that most files are never opened again after the "
    "first year, and that a search by the text printed on each invoice would replace the folder names nobody "
    "remembers. Señor Muñoz asked how long the first indexing would take, and whether the café receipts from "
    "the Gdańsk trip would be readable at all.");

bool writeAll()
{
    bool ok = true;
    ok &= render(QStringLiteral("chat-pl-light-100"), 760, 620, 1.0, kLight,
        [](Canvas& c) { return chat(c, kChatPl, kChatPlTimes, QStringLiteral("Agnieszka Wróbel")); });
    ok &= render(QStringLiteral("chat-pl-dark-150"), 760, 620, 1.5, kDark,
        [](Canvas& c) { return chat(c, kChatPl, kChatPlTimes, QStringLiteral("Agnieszka Wróbel")); });
    ok &= render(QStringLiteral("chat-en-light-150"), 760, 470, 1.5, kLight,
        [](Canvas& c) { return chat(c, kChatEn, kChatEnTimes, QStringLiteral("Tomasz Kęsicki")); });

    const QStringList bulletsPl { QStringLiteral("Przychody wzrosły o 12% rok do roku"),
        QStringLiteral("Koszty logistyki spadły dzięki nowej umowie przewozowej"),
        QStringLiteral("Zespół sprzedaży pozyskał 48 nowych klientów"),
        QStringLiteral("Następny krok: wejście na rynek czeski i słowacki") };
    ok &= render(QStringLiteral("slide-pl-dark-100"), 960, 540, 1.0, kDark, [&](Canvas& c) {
        return slide(c, QStringLiteral("Prezentacja wyników kwartalnych dla zarządu"), bulletsPl,
            QStringLiteral("Źródło: dział finansów, październik 2025"));
    });
    ok &= render(QStringLiteral("slide-pl-light-150"), 960, 540, 1.5, kLight, [&](Canvas& c) {
        return slide(c, QStringLiteral("Prezentacja wyników kwartalnych dla zarządu"), bulletsPl,
            QStringLiteral("Źródło: dział finansów, październik 2025"));
    });
    ok &= render(QStringLiteral("slide-en-light-100"), 960, 540, 1.0, kLight, [](Canvas& c) {
        return slide(c, QStringLiteral("Quarterly results at a glance"),
            { QStringLiteral("Revenue grew by 12% year on year"),
                QStringLiteral("Logistics costs fell after the Poznań contract"),
                QStringLiteral("48 new customers, most of them in Wrocław"),
                QStringLiteral("Next: the Czech and Slovak markets") },
            QStringLiteral("Prepared by Zoë Łukasik for the board"));
    });

    ok &= render(QStringLiteral("paragraph-pl-light-100"), 820, 330, 1.0, kLight, [](Canvas& c) {
        return paragraph(c, kParagraphPl, font(QStringLiteral("DejaVu Serif"), 15), c.theme.text, 32, 28, 756);
    });
    ok &= render(QStringLiteral("paragraph-pl-dark-150"), 820, 330, 1.5, kDark, [](Canvas& c) {
        return paragraph(c, kParagraphPl, font(QStringLiteral("DejaVu Serif"), 15), c.theme.text, 32, 28, 756);
    });
    ok &= render(QStringLiteral("paragraph-en-dark-100"), 820, 300, 1.0, kDark, [](Canvas& c) {
        return paragraph(c, kParagraphEn, font(QStringLiteral("DejaVu Sans"), 14), c.theme.text, 32, 28, 756);
    });

    const QList<QPair<QString, QString>> rows {
        { QStringLiteral("Faktura za prąd — październik"), QStringLiteral("zapłacona") },
        { QStringLiteral("Umowa najmu mieszkania w Łodzi"), QStringLiteral("do podpisu") },
        { QStringLiteral("Wyciąg z konta — wrzesień"), QStringLiteral("pobrany") },
        { QStringLiteral("Zaświadczenie o zatrudnieniu"), QStringLiteral("wysłane") },
        { QStringLiteral("Rachunek za internet światłowodowy"), QStringLiteral("zaległy") },
        { QStringLiteral("Polisa ubezpieczeniowa samochodu"), QStringLiteral("odnowiona") },
        { QStringLiteral("Zwrot podatku — PIT 37"), QStringLiteral("złożony") },
    };
    ok &= render(QStringLiteral("list-pl-light-100"), 640, 330, 1.0, kLight,
        [&](Canvas& c) { return list(c, QStringLiteral("Dokumenty do sprawdzenia"), rows); });
    ok &= render(QStringLiteral("list-pl-dark-150"), 640, 330, 1.5, kDark,
        [&](Canvas& c) { return list(c, QStringLiteral("Dokumenty do sprawdzenia"), rows); });

    // A scrolled capture: one picture many screens tall, the shape that must be
    // cut into tiles rather than shrunk until its text cannot be read (MOLE-478).
    ok &= render(QStringLiteral("scroll-pl-light-100"), 760, 4200, 1.0, kLight, [](Canvas& c) {
        QList<QPair<bool, QString>> messages;
        QStringList times;
        for (int round = 0; round < 6; ++round) {
            for (int i = 0; i < kChatPl.size(); ++i) {
                messages << kChatPl[i];
                times << QStringLiteral("%1:%2").arg(11 + round).arg(10 + i * 7);
            }
        }
        return chat(c, messages, times, QStringLiteral("Zespół sprzedaży — archiwum rozmowy"));
    });
    return ok;
}

} // namespace

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    return writeAll() ? 0 : 1;
}
