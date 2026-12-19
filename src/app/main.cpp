#include "SingleInstance.h"
#include "ThumbnailImageProvider.h"
#include "app/SessionLog.h"
#include "host/PluginManager.h"
#include "plugins/builtin/BuiltinPlugin.h"
#include "plugins/builtin/previews/VideoPreview.h"
#include "sdk/VisionModuleLoader.h"
#include "ui/AppController.h"
#include "ui/DragSource.h"

#include "core/CoreMetaTypes.h"
#include "core/data/ParquetTable.h"
#include "core/diagnostics/Diagnostics.h"
#include "core/vcs/Repository.h"

#include <QByteArray>
#include <QDir>
#include <QDrag>
#include <QGuiApplication>
#include <QLoggingCategory>
#include <QMimeData>
#include <QPainter>
#include <QPixmap>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTextStream>

namespace {

/// What this binary is, in the one shape anything here prints it in.
void printWhatThisIs(QTextStream& out)
{
    out << "Mole " << QStringLiteral(MOLE_VERSION) << Qt::endl;
}

/// Prints what the binary is and what it found, then exits. Handy when a
/// packaged build misbehaves: it answers "did the plugin load?" without
/// needing a display.
int runDiagnostics(mole::AppController& controller, bool listPlugins)
{
    QTextStream out(stdout);
    printWhatThisIs(out);
    if (!listPlugins)
        return 0;

    out << "plugin search path:" << Qt::endl;
    for (const QString& path : mole::PluginManager::defaultSearchPaths())
        out << "  " << path << Qt::endl;

    out << "loaded plugins:" << Qt::endl;
    for (const QString& line : controller.pluginSummary())
        out << "  " << line << Qt::endl;

    // The media stack, because the first question anybody will ask about a
    // build that shows no video is which of two things happened: no multimedia
    // module at all, or a backend that is there and reported no codecs. Those
    // used to be indistinguishable from outside, and the second looked like a
    // decision rather than a missing feature.
    out << "media:" << Qt::endl;
    for (const QString& line : mole::VideoPreviewProvider::diagnosticLines())
        out << "  " << line << Qt::endl;

    // Git state, beside the media stack and for the same reason: the .deb links
    // libgit2 statically, so nothing in the package says whether a build has it,
    // and a build that lost it shows no band and reports no error. See MOLE-458.
    out << "git:" << Qt::endl;
    out << "  " << mole::Repository::diagnosticLine() << Qt::endl;

    // And the Parquet module, which is the one feature here that a package can
    // carry and still not have: the .deb ships it on all three distributions and it
    // loads on one. Whether it loaded, and if not why, is the first question about
    // a .parquet file that opened as file information. See MOLE-459.
    out << "parquet:" << Qt::endl;
    out << "  " << mole::ParquetTable::diagnosticLine() << Qt::endl;

    // And the vision module, which runs the models that read text in images and
    // describe them. A build without ONNX Runtime has none, and this is where it
    // says so rather than in a dialog. See ADR-0111.
    out << "vision:" << Qt::endl;
    out << "  " << mole::visionModule::diagnosticLine() << Qt::endl;

    const QStringList problems = controller.pluginErrors();
    if (!problems.isEmpty()) {
        out << "problems:" << Qt::endl;
        for (const QString& line : problems)
            out << "  " << line << Qt::endl;
    }
    return problems.isEmpty() ? 0 : 1;
}

/// What the pointer carries while a drag of more than one file is in flight.
///
/// A cursor with nothing attached to it says nothing about how much is going, and
/// the difference between dragging one file and dragging forty is exactly what
/// somebody wants confirmed before they let go over another window.
QPixmap countBadge(int count, const mole::Palette::Tokens& colour)
{
    const QString text = QStringLiteral("%1 items").arg(count);
    QFont font;
    font.setPixelSize(13);
    const QFontMetrics metrics(font);
    const int width = metrics.horizontalAdvance(text) + 18;
    const int height = metrics.height() + 10;

    QPixmap badge(width, height);
    badge.fill(Qt::transparent);
    QPainter painter(&badge);
    painter.setRenderHint(QPainter::Antialiasing);
    // From the palette rather than stated here: the badge is a piece of this
    // window that happens to be painted with QPainter instead of by the scene
    // graph, and it has no business having colours of its own. See ADR-0072.
    painter.setBrush(colour.selection);
    painter.setPen(colour.border);
    painter.drawRoundedRect(QRectF(0.5, 0.5, width - 1, height - 1), 3, 3);
    painter.setFont(font);
    painter.setPen(colour.text);
    painter.drawText(QRect(0, 0, width, height), Qt::AlignCenter, text);
    return badge;
}

/// The one call this application makes to the platform's drag machinery.
///
/// Everything that is Mole's own behaviour -- which rows go, what the payload
/// holds, which action is offered -- happened before this and is tested without a
/// platform. See ADR-0040 for why the seam is here.
void installDragHook(mole::AppController& controller, QQuickWindow* window)
{
    mole::DragSource* source = controller.dragSource();
    if (!source || !window)
        return;

    // The palette rather than a copy of its values: a theme chosen after startup
    // has to reach the badge too, and a captured Tokens would have frozen it at
    // whatever the window opened in.
    mole::Palette* colour = controller.colour();
    source->setStartHook([window, colour](std::unique_ptr<QMimeData> mime, Qt::DropActions actions) {
        const int count = static_cast<int>(mime->urls().size());
        // Parented to the window, which is also what the receiving application
        // is told the drag came from.
        auto* drag = new QDrag(window);
        drag->setMimeData(mime.release());
        if (count > 1)
            drag->setPixmap(countBadge(count, colour->tokens()));
        // Blocks until the gesture ends, which is what QDrag is: the nested loop
        // is the drag.
        drag->exec(actions);
        return true;
    });
}

/// Brings the window forward for a second launch that handed over.
///
/// Un-minimised without losing a maximised state, then raised and activated.
/// On Wayland a client cannot give itself focus: the compositor wants the
/// activation token the launcher handed to the *new* process, so it is put back
/// into this one's environment just before requestActivate(), which is where
/// Qt's Wayland plugin looks for it. Without it GNOME and KDE show "Mole is
/// ready" instead of the window. See ADR-0117.
void bringForward(QQuickWindow* window, const mole::SingleInstance::Message& message)
{
    if (!window)
        return;
    if (!message.activationToken.isEmpty())
        qputenv("XDG_ACTIVATION_TOKEN", message.activationToken);
    if (!message.startupId.isEmpty())
        qputenv("DESKTOP_STARTUP_ID", message.startupId);
    const Qt::WindowStates states = window->windowStates();
    if (states.testFlag(Qt::WindowMinimized))
        window->setWindowStates(states & ~Qt::WindowMinimized);
    window->show();
    window->raise();
    window->requestActivate();
}

} // namespace

int main(int argc, char* argv[])
{
    // --version is answered here, off the raw arguments, before anything at all
    // is constructed.
    //
    // **The build somebody most needs to identify is the build that will not
    // start.** This used to be handled alongside --plugins, after a
    // QGuiApplication and the whole plugin host were up -- so on a machine with
    // no display Qt aborted while initialising a platform plugin and the binary
    // said nothing about itself at all. That is the one question that has to be
    // answerable when everything else is broken, and a bug report begins with
    // it. Found by the Fedora job in MOLE-297, where there is no X server.
    //
    // --plugins stays where it is, because what it reports is what the host
    // loaded, and there is nothing to report before the host exists.
    for (int i = 1; i < argc; ++i) {
        if (qstrcmp(argv[i], "--version") == 0) {
            QTextStream out(stdout);
            printWhatThisIs(out);
            return 0;
        }
    }

    QGuiApplication app(argc, argv);
    app.setOrganizationName(QStringLiteral("Mole"));
    app.setOrganizationDomain(QStringLiteral("io.github.ogefest"));
    app.setApplicationName(QStringLiteral("Mole"));
    app.setApplicationVersion(QStringLiteral(MOLE_VERSION));

    // Before anything else can complain. A crash takes the terminal's
    // scrollback with it, and the lines printed just before the fall are the
    // ones worth reading.
    const QString logPath = mole::sessionLog::install();
    if (!logPath.isEmpty())
        qInfo("Logging this session to %s", qPrintable(logPath));

    // Extra detail only when it was asked for. What it records goes to the same
    // file, so a report about a copy that went wrong is one file to send.
    const QStringList loud = mole::diagnostics::applyEnvironment();
    if (!loud.isEmpty())
        qInfo("Recording in detail: %s", qPrintable(loud.join(QStringLiteral(", "))));

    // Value types have to be known to the meta-object system before any task
    // can ship one across a thread boundary.
    mole::registerCoreMetaTypes();

    QQuickStyle::setStyle(QStringLiteral("Material"));

    mole::AppController controller;

    // The application decides what ships in the box; everything else is found
    // on disk. Both go through the identical registration path.
    std::vector<std::unique_ptr<mole::IPlugin>> builtIns;
    builtIns.push_back(
        std::make_unique<mole::BuiltinPlugin>(mole::VfsUri::fromLocalPath(QDir::homePath()).toString()));

    const QStringList arguments = app.arguments();
    // --diagnostics is a second spelling of --plugins, and it is the one this is
    // called by everywhere except on the command line: the function is
    // runDiagnostics(), and asking for it by that name used to start the
    // application instead, which on a machine with no display looks exactly like
    // a hang.
    const bool listPlugins = arguments.contains(QStringLiteral("--plugins"))
        || arguments.contains(QStringLiteral("--diagnostics"));

    // One Mole per user session. After the argument checks, because --plugins is
    // how somebody inspects a running install and must answer the same whether a
    // Mole is open or not; before initialise(), so a launch that hands over never
    // opens a database. MOLE_ALLOW_SECOND_INSTANCE=1 is the escape hatch for
    // development. See ADR-0117.
    mole::SingleInstance single(mole::SingleInstance::defaultServerName());
    const bool checkForAnother
        = !listPlugins && qEnvironmentVariable("MOLE_ALLOW_SECOND_INSTANCE") != QLatin1String("1");
    if (checkForAnother) {
        mole::SingleInstance::Message hello;
        hello.arguments = arguments.mid(1);
        hello.activationToken = qgetenv("XDG_ACTIVATION_TOKEN");
        hello.startupId = qgetenv("DESKTOP_STARTUP_ID");
        switch (single.claim(hello)) {
        case mole::SingleInstance::Outcome::Primary:
            break;
        case mole::SingleInstance::Outcome::HandedOver:
            qInfo("Mole is already running; brought it to the front");
            mole::sessionLog::shutdown();
            return 0;
        case mole::SingleInstance::Outcome::NoAnswer:
            qCritical("Mole could not start: %s", qPrintable(single.lastError()));
            mole::sessionLog::shutdown();
            return 1;
        }
    }

    QString error;
    if (!controller.initialise(std::move(builtIns), &error)) {
        qCritical("Mole could not start: %s", qPrintable(error));
        return 1;
    }
    // --version was answered before any of this was built, above.
    if (listPlugins)
        return runDiagnostics(controller, listPlugins);

    QQmlApplicationEngine engine;
    // Exposed as a context property rather than a registered singleton so the
    // QML side stays free of C++ type registration -- QML reaches every
    // property through the meta-object system anyway.
    engine.rootContext()->setContextProperty(QStringLiteral("App"), &controller);

    // How a tile asks what a file looks like. Registered before the window loads,
    // because a delegate built in the first frame asks straight away.
    engine.addImageProvider(
        mole::ThumbnailKey::providerName(), new mole::ThumbnailImageProvider(controller.services()));

    // Qt 6.4 has no loadFromModule(); the explicit resource url is the
    // portable spelling until the baseline moves to 6.5.
    engine.load(QUrl(QStringLiteral("qrc:/qt/qml/Mole/ui/Main.qml")));

    if (engine.rootObjects().isEmpty()) {
        qCritical("Mole could not load its user interface");
        return 1;
    }

    // Once there is a window: a QDrag needs a real one as its source.
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().constFirst());
    installDragHook(controller, window);

    // And only now answering a second launch, so there is a window to bring
    // forward. A launch that arrived since claim() has been waiting on the lock.
    if (checkForAnother) {
        QObject::connect(&single, &mole::SingleInstance::messageReceived, window,
            [window](const mole::SingleInstance::Message& message) { bringForward(window, message); });
        if (!single.listen())
            qWarning("A second launch will start a second Mole: %s", qPrintable(single.lastError()));
    }

    // And once there is a window, whether a newer Mole exists. Here rather than in
    // initialise() because the answer arrives whenever it arrives, and a notice
    // over a half-drawn window on a slow machine is the failure worth designing
    // against. Nothing is held up: the request goes out on the event loop below
    // and a signal comes back. See UpdateCheck.h -- including why there is no
    // thread, and what does and does not leave the machine.
    controller.startUpdateCheck();

    const int code = app.exec();

    // Closed before the engine and the plugins come down, so a message emitted
    // during teardown still reaches a file that is open to receive it.
    mole::sessionLog::shutdown();
    return code;
}
