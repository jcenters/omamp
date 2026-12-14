// omamp — Omarchy-native multi-service music player (Rust core + Qt Quick UI).

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QGuiApplication>
#include <QIcon>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeySequence>
#include <QLockFile>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <cstdio>
#include <memory>
#include <optional>

#include "backend.h"
#include "dotmatrixdisplay.h"
#include "gamepadcontroller.h"
#include "mpris.h"
#include "omamp_ffi.h"
#include "theme.h"
#include "balamdisplay.h"
#include "translator.h"

namespace {

int runCli(int argc, char *argv[]) {
    const QString cmd = QString::fromLocal8Bit(argv[1]);
    if (cmd == QStringLiteral("--help") || cmd == QStringLiteral("-h")) {
        std::printf("omamp — Omarchy music player\n\n"
                    "Usage:\n"
                    "  omamp [open] [path]     Launch the desktop player\n"
                    "  omamp status [--json]   Print current playback status\n"
                    "  omamp play|pause|toggle Control playback\n"
                    "  omamp next|prev|stop    Skip or stop playback\n"
                    "  omamp volume <0-100>    Set volume percentage\n"
                    "  omamp mute              Toggle mute\n"
                    "  omamp visualizer [mode] Cycle or set visualizer (next|prev|auto|1-8|name)\n"
                    "  omamp raise             Focus the Omamp window\n"
                    "  omamp --version         Print version\n");
        return 0;
    }
    if (cmd == QStringLiteral("--version") || cmd == QStringLiteral("-v")) {
        std::printf("omamp 0.1.0\n");
        return 0;
    }

    QJsonObject req;
    if (cmd == QStringLiteral("status") || cmd == QStringLiteral("play") || cmd == QStringLiteral("pause")
        || cmd == QStringLiteral("toggle") || cmd == QStringLiteral("next") || cmd == QStringLiteral("prev")
        || cmd == QStringLiteral("stop") || cmd == QStringLiteral("mute") || cmd == QStringLiteral("raise")) {
        req.insert(QStringLiteral("op"), cmd);
    } else if (cmd == QStringLiteral("volume") && argc >= 3) {
        const double pct = QString::fromLocal8Bit(argv[2]).toDouble();
        req.insert(QStringLiteral("op"), QStringLiteral("volume"));
        req.insert(QStringLiteral("value"), std::clamp(pct / 100.0, 0.0, 1.0));
    } else if (cmd == QStringLiteral("visualizer") || cmd == QStringLiteral("vis")) {
        req.insert(QStringLiteral("op"), QStringLiteral("visualizer"));
        req.insert(QStringLiteral("action"), argc >= 3 ? QString::fromLocal8Bit(argv[2]) : QStringLiteral("next"));
    } else {
        return -1;
    }

    const QByteArray payload = QJsonDocument(req).toJson(QJsonDocument::Compact);
    char *raw = omamp_ipc_call(payload.constData());
    if (!raw) {
        std::fprintf(stderr, "No response from omamp\n");
        return 1;
    }
    const QByteArray bytes(raw);
    omamp_string_free(raw);
    const QJsonObject reply = QJsonDocument::fromJson(bytes).object();
    const bool ok = reply.value(QStringLiteral("ok")).toBool();
    std::printf("%s\n", bytes.constData());
    return ok ? 0 : 1;
}

QJsonObject sendIpcJson(const QJsonObject &req) {
    const QByteArray payload = QJsonDocument(req).toJson(QJsonDocument::Compact);
    char *raw = omamp_ipc_call(payload.constData());
    if (!raw)
        return {};
    const QByteArray bytes(raw);
    omamp_string_free(raw);
    return QJsonDocument::fromJson(bytes).object();
}

// No value means no instance answered; never replay a partial import.
std::optional<int> tryHandOffToExistingInstance(const QStringList &paths) {
    const QJsonObject raised = sendIpcJson({{QStringLiteral("op"), QStringLiteral("raise")}});
    if (!raised.value(QStringLiteral("ok")).toBool())
        return std::nullopt;
    int status = 0;
    for (const QString &p : paths) {
        const auto reply = sendIpcJson({{QStringLiteral("op"), QStringLiteral("add_local_folder")},
                                        {QStringLiteral("path"), p}});
        if (!reply.value(QStringLiteral("ok")).toBool()) {
            std::fprintf(stderr, "Could not import %s: %s\n", qPrintable(p),
                         qPrintable(reply.value(QStringLiteral("error")).toString(QStringLiteral("no valid reply"))));
            status = 1;
        }
    }
    return status;
}

} // namespace

int main(int argc, char *argv[]) {
    if (argc >= 2) {
        const QString arg1 = QString::fromLocal8Bit(argv[1]);
        if (arg1 != QStringLiteral("open") && !QFileInfo::exists(arg1)) {
            const int cliResult = runCli(argc, argv);
            if (cliResult >= 0)
                return cliResult;
        }
    }

    QGuiApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("omamp"));
    app.setApplicationVersion(QStringLiteral("0.1.0"));

    // Matches the window to omamp.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon.
    app.setDesktopFileName(QStringLiteral("omamp"));
    auto refreshWindowIcon = [&app] {
        const QString themedIcon = QDir::homePath() + QStringLiteral("/.local/state/omarchy/current/icons/omamp.svg");
        if (QFileInfo::exists(themedIcon))
            app.setWindowIcon(QIcon(themedIcon));
        else
            app.setWindowIcon(QIcon::fromTheme(QStringLiteral("omamp"), QIcon(QStringLiteral(":/omamp.svg"))));
    };
    refreshWindowIcon();

    QQuickStyle::setStyle(QStringLiteral("Material"));
    // Follow Omarchy's system-wide monospace font alias (written by `omarchy font set`).
    QFont omarchyFont(QStringLiteral("monospace"));
    omarchyFont.setStyleHint(QFont::Monospace);
    app.setFont(omarchyFont);
    DotMatrixDisplay::registerQmlType();
    BalamDisplay::registerQmlType();

    Translator translator;
    app.installTranslator(&translator);

    const bool lookMode = !qEnvironmentVariableIsEmpty("OMARCHY_LOOK_SCREENSHOT");
    QStringList initialPaths;
    for (int i = 1; i < argc; ++i) {
        const QString p = QString::fromLocal8Bit(argv[i]);
        if (p != QStringLiteral("open") && QFileInfo::exists(p))
            initialPaths << QFileInfo(p).absoluteFilePath();
    }

    std::unique_ptr<QLockFile> lockFile;
    if (!lookMode) {
        if (const auto status = tryHandOffToExistingInstance(initialPaths))
            return *status;

        const QString runtimeDir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
        if (runtimeDir.isEmpty()) {
            std::fprintf(stderr, "No private runtime directory available for the instance lock\n");
            return 1;
        }
        lockFile = std::make_unique<QLockFile>(runtimeDir + QStringLiteral("/omamp.lock"));
        lockFile->setStaleLockTime(0);
        // tryLock recovers dead owners. Never force-remove a live owner's lock.
        for (int attempt = 0; !lockFile->tryLock(0); ++attempt) {
            if (lockFile->error() != QLockFile::LockFailedError) {
                std::fprintf(stderr, "Cannot create Omamp instance lock in %s (error %d)\n",
                             qPrintable(runtimeDir), int(lockFile->error()));
                return 1;
            }
            if (const auto status = tryHandOffToExistingInstance(initialPaths))
                return *status;
            if (attempt == 8) {
                std::fprintf(stderr, "Omamp instance lock is held but handoff failed\n");
                return 1;
            }
            QThread::msleep(150);
        }
    }

    Theme theme;
    QObject::connect(&theme, &Theme::changed, &app, refreshWindowIcon);
    GamepadController gamepad;
    Backend backend({}, !lookMode, !lookMode);
    std::unique_ptr<MprisService> mpris;
    if (!lookMode)
        mpris = std::make_unique<MprisService>(&backend);

    // Optional path passed on command line: index/play immediately.
    for (const QString &p : initialPaths)
        backend.addLocalFolder(p);

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty(QStringLiteral("translator"), &translator);
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
    engine.rootContext()->setContextProperty(QStringLiteral("backend"), &backend);
    engine.rootContext()->setContextProperty(QStringLiteral("gamepad"), &gamepad);
    engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));
    if (engine.rootObjects().isEmpty())
        return 1;

    auto raiseWindow = [&engine] {
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst())) {
            window->show();
            window->raise();
            window->requestActivate();
        }
        if (qEnvironmentVariableIsSet("HYPRLAND_INSTANCE_SIGNATURE")) {
            QProcess::startDetached(QStringLiteral("hyprctl"),
                                    {QStringLiteral("dispatch"), QStringLiteral("focuswindow"),
                                     QStringLiteral("class:^(omamp)$")});
        }
    };
    QObject::connect(&backend, &Backend::raiseWindowRequested, &app, raiseWindow);
    if (mpris) {
        QObject::connect(mpris.get(), &MprisService::raiseRequested, &app, raiseWindow);
        QObject::connect(mpris.get(), &MprisService::quitRequested, &app, &QCoreApplication::quit);
    }

    // `omarchy agent look app` runs the app offscreen with these set, to see
    // the window without a display.
    if (const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT"); !shot.isEmpty()) {
        const QStringList size = qEnvironmentVariable("OMARCHY_LOOK_SIZE").split('x');
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()); window && size.size() == 2)
            window->resize(size[0].toInt(), size[1].toInt());
        const QStringList keys = qEnvironmentVariable("OMARCHY_LOOK_KEYS").split(' ', Qt::SkipEmptyParts);
        for (int i = 0; i < keys.size(); ++i) {
            QTimer::singleShot(800 + i * 300, &app, [&engine, key = QKeySequence(keys[i])] {
                for (QObject *shortcut : engine.rootObjects().constFirst()->findChildren<QObject *>()) {
                    if (qstrcmp(shortcut->metaObject()->className(), "QQuickShortcut") == 0
                        && shortcut->property("enabled").toBool()
                        && QKeySequence(shortcut->property("sequence").toString()) == key) {
                        QMetaObject::invokeMethod(shortcut, "activated");
                        break;
                    }
                }
            });
        }
        const int delay = qEnvironmentVariableIsSet("OMARCHY_LOOK_DELAY_MS") ? qEnvironmentVariableIntValue("OMARCHY_LOOK_DELAY_MS") : 1500;
        QTimer::singleShot(800 + keys.size() * 300 + delay, &app, [&engine, shot] {
            if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()))
                window->grabWindow().save(shot);
            QCoreApplication::quit();
        });
    }

    return app.exec();
}
