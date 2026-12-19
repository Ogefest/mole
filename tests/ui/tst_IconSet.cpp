#include "support/MoleTestMain.h"
#include "ui/IconSet.h"

#include <QTest>

using namespace mole;

/// The bundled icons, restated as one path apiece. See ADR-0118.
class TestIconSet : public QObject
{
    Q_OBJECT

private slots:
    void everyBundledIconBecomesAPath();
    void aNameTheSetDoesNotHaveIsNoIcon();
    void aPathThatStartsWithARelativeMoveStaysWhereItWas();
    void circlesRectanglesAndLinesBecomePathsToo();
};

void TestIconSet::everyBundledIconBecomesAPath()
{
    const QStringList names = IconSet::names();
    QVERIFY2(names.size() >= 40, qPrintable(QStringLiteral("only %1 icons are bundled").arg(names.size())));
    for (const QString& name : names)
        QVERIFY2(IconSet::has(name), qPrintable(name));
}

void TestIconSet::aNameTheSetDoesNotHaveIsNoIcon()
{
    QVERIFY(!IconSet::has(QStringLiteral("not-an-icon-anybody-drew")));
    QVERIFY(!IconSet::has(QString()));
}

/// Joining paths is only safe if each starts where it said. A leading "m" is
/// absolute at the start of its own path and relative after another one's end,
/// and the pairs after it are relative line-tos -- "m12 14 1.5-1.6" is a move to
/// (12,14) and then a line by (1.5,-1.6).
void TestIconSet::aPathThatStartsWithARelativeMoveStaysWhereItWas()
{
    const QString path = IconSet::pathFromSvg(R"(<svg viewBox="0 0 24 24">
        <path d="M2 2h4" />
        <path d="m12 14 1.535-1.605a5 5 0 0 1 8 1.5" />
        <path d="m4 4" />
    </svg>)");
    QCOMPARE(path, QStringLiteral("M2 2h4 M12 14 l 1.535-1.605a5 5 0 0 1 8 1.5 M4 4 "));
}

void TestIconSet::circlesRectanglesAndLinesBecomePathsToo()
{
    QCOMPARE(IconSet::pathFromSvg(R"(<svg><circle cx="12" cy="12" r="3" /></svg>)"),
        QStringLiteral("M9 12 a3 3 0 1 0 6 0 a3 3 0 1 0 -6 0 Z"));
    QCOMPARE(IconSet::pathFromSvg(R"(<svg><line x1="1" y1="2" x2="3" y2="4" /></svg>)"),
        QStringLiteral("M1 2 L3 4"));
    QCOMPARE(IconSet::pathFromSvg(R"(<svg><polyline points="1,2 3,4 5,6" /></svg>)"),
        QStringLiteral("M1 2 L3 4 L5 6"));
    QCOMPARE(IconSet::pathFromSvg(R"(<svg><rect x="2" y="3" width="10" height="6" /></svg>)"),
        QStringLiteral("M2 3 h10 v6 h-10 Z"));
    // A rounded one keeps its corners inside the box: starts after the first
    // corner, and the four straight runs are the sides less two radii.
    QCOMPARE(IconSet::pathFromSvg(R"(<svg><rect x="2" y="2" width="20" height="10" rx="2" /></svg>)"),
        QStringLiteral(
            "M4 2 h16 a2 2 0 0 1 2 2 v6 a2 2 0 0 1 -2 2 h-16 a2 2 0 0 1 -2 -2 v-6 a2 2 0 0 1 2 -2 Z"));
}

MOLE_TEST_MAIN(TestIconSet)

#include "tst_IconSet.moc"
