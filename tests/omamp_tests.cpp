#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>

#include "backend.h"
#include "mpris.h"
#include "dotmatrixdisplay.h"
#include "gamepadcontroller.h"
#include "theme.h"
#include "translator.h"
#include "balamdisplay.h"
#include "balam_banks.h"
#ifdef __linux__
#include <linux/input.h>
#endif

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

bool localSong(const QString &path) {
    // Ten seconds of mono PCM silence. Sidecar lyrics keep tests offline.
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return false;
    QDataStream out(&file);
    out.setByteOrder(QDataStream::LittleEndian);
    file.write("RIFF"); out << quint32(160036); file.write("WAVEfmt ");
    out << quint32(16) << quint16(1) << quint16(1) << quint32(8000) << quint32(16000)
        << quint16(2) << quint16(16);
    file.write("data"); out << quint32(160000); file.write(QByteArray(160000, 0));
    return write(QFileInfo(path).absolutePath() + "/" + QFileInfo(path).completeBaseName() + ".lrc", "[00:00.00]test");
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

} // namespace

class OmampTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QQuickStyle::setStyle("Material");
        DotMatrixDisplay::registerQmlType();
        BalamDisplay::registerQmlType();
    }

    void mprisLoopWritesAreAbsolute() {
        QTemporaryDir dir;
        Backend backend(dir.filePath("omamp.db"), false, false);
        MprisService service(&backend);
        auto *player = service.findChild<MprisPlayerAdaptor *>();
        QVERIFY(player);
        for (const auto &mode : QStringList{"Track", "Track", "Playlist", "None"}) {
            player->setLoopStatus(mode);
            QTRY_COMPARE(player->loopStatus(), mode);
        }
        player->setLoopStatus("invalid");
        QCOMPARE(player->loopStatus(), "None");
    }

    void mprisOpensFileWithoutImportingAFolder() {
        QTemporaryDir dir;
        const auto path = dir.filePath("test song.wav");
        QVERIFY(localSong(path));
        Backend backend(dir.filePath("omamp.db"), false, false);
        MprisService service(&backend);
        auto *player = service.findChild<MprisPlayerAdaptor *>();
        QVERIFY(player);
        player->OpenUri(QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded));
        QTRY_COMPARE_WITH_TIMEOUT(backend.trackTitle(), "test song", 1500);
        QVERIFY(backend.localFolders().isEmpty());
        player->Pause();
        QTRY_VERIFY(!backend.playing());
        const auto id = player->metadata().value("mpris:trackid").value<QDBusObjectPath>();
        player->SetPosition(id, 2000000);
        QTRY_COMPARE(backend.positionMs(), 2000);
        player->SetPosition(QDBusObjectPath("/stale"), 7000000);
        QTRY_VERIFY(!backend.busy());
        QCOMPARE(backend.positionMs(), 2000);
        QCOMPARE(service.findChild<MprisRootAdaptor *>()->supportedUriSchemes(), QStringList{"file"});
        player->OpenUri(QUrl::fromLocalFile(dir.path()).toString());
        QTRY_VERIFY(!backend.busy());
        QVERIFY(backend.localFolders().isEmpty());
    }

    void playbackStopDoesNotOvertakeQueuedPlay() {
        QTemporaryDir dir;
        auto path = dir.filePath("first.wav");
        QVERIFY(localSong(path));
        Backend backend(dir.filePath("omamp.db"), false, false);
        backend.addLocalFolder(dir.path());
        QTRY_COMPARE(backend.tracks().size(), 1);
        backend.playTrackIndex(0);
        backend.stop();
        QTRY_VERIFY(!backend.busy());
        QCOMPARE(backend.trackTitle(), "first");
        QVERIFY(!backend.playing());
    }

    void naturalAdvanceReportsFailure() {
        QTemporaryDir dir;
        const auto first = dir.filePath("a.wav"), second = dir.filePath("z.wav");
        QVERIFY(localSong(first));
        QVERIFY(localSong(second));
        Backend backend(dir.filePath("omamp.db"), false, false);
        backend.addLocalFolder(dir.path());
        QTRY_COMPARE(backend.tracks().size(), 2);
        QVERIFY(QFile::remove(second));
        backend.playTrackIndex(0);
        QTRY_COMPARE(backend.trackTitle(), "a");
        backend.seekMs(9900);
        QTRY_VERIFY_WITH_TIMEOUT(backend.lastError().contains("Local file not found"), 2000);
        QTRY_VERIFY(!backend.playing());
    }

    void destructionDrainsAcceptedFolderImports() {
        QTemporaryDir dir;
        const auto path = dir.filePath("omamp.db");
        {
            Backend backend(path, false, false);
            for (int i = 0; i < 8; ++i) {
                const auto folder = dir.filePath(QString::number(i));
                QVERIFY(QDir().mkpath(folder));
                backend.addLocalFolder(folder);
            }
        }
        Backend reopened(path, false, false);
        QCOMPARE(reopened.localFolders().size(), 8);
    }

    void rustCoreScaffoldsAllSevenServices() {
        QTemporaryDir dir;
        Backend backend(dir.filePath("omamp.db"), false, false);
        QCOMPARE(backend.services().size(), 7);

        QStringList keys;
        for (const QVariant &v : backend.services())
            keys << v.toMap().value("service").toString();
        QVERIFY(keys.contains("local"));
        QVERIFY(keys.contains("jellyfin"));
        QVERIFY(keys.contains("plex"));
        QVERIFY(keys.contains("navidrome"));
        QVERIFY(keys.contains("spotify"));
        QVERIFY(keys.contains("ytm"));
        QVERIFY(keys.contains("soundcloud"));
    }

    void rustCoreHandlesEqPlaylistsAndTransport() {
        QTemporaryDir dir;
        Backend backend(dir.filePath("omamp.db"), false, false);

        backend.applyEqPreset("Rock");
        QCOMPARE(backend.eqPreset(), QString("Rock"));
        QCOMPARE(backend.eqBands().size(), 10);
        QCOMPARE(backend.eqBands().first().toDouble(), 4.5);

        backend.setVolume(0.5);
        QCOMPARE(qRound(backend.volume() * 100), 50);
        backend.toggleMute();
        QVERIFY(backend.muted());
        backend.toggleShuffle();
        QVERIFY(backend.shuffle());
        backend.cycleRepeat();
        QCOMPARE(backend.repeatMode(), QString("all"));
        backend.cycleRepeat();
        QCOMPARE(backend.repeatMode(), QString("one"));

        backend.createPlaylist("Late Night Mix");
        QCOMPARE(backend.playlists().size(), 1);
        const QString plId = backend.playlists().first().toMap().value("id").toString();
        QVariantMap t1{{"id", "jellyfin:1"}, {"service", "jellyfin"}, {"service_track_id", "1"},
                       {"title", "Track One"}, {"artist", "Artist A"}, {"album", "Album A"},
                       {"duration_ms", 180000}, {"art_url", ""}, {"stream_ref", "http://example.invalid/1"},
                       {"format", "FLAC"}};
        QVariantMap t2{{"id", "plex:2"}, {"service", "plex"}, {"service_track_id", "2"},
                       {"title", "Track Two"}, {"artist", "Artist B"}, {"album", "Album B"},
                       {"duration_ms", 200000}, {"art_url", ""}, {"stream_ref", "http://example.invalid/2"},
                       {"format", "MP3"}};
        backend.addTrackToPlaylist(plId, t1);
        backend.addTrackToPlaylist(plId, t2);
        backend.openPlaylist(plId);
        QCOMPARE(backend.tracks().size(), 2);
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void lightModeWithoutColorsUsesFallbacks() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkdir("theme"));
        QVERIFY(write(dir.filePath("theme/colors.toml"), "mode = 'light'\n"));
        Theme theme(dir.path());
        QVERIFY(theme.light());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void englishCatalogListsEveryString() {
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void vimKeysMoveTheCursorReliably() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend(dir.filePath("omamp.db"), false, false);

        backend.createPlaylist("Vim");
        const QString plId = backend.playlists().first().toMap().value("id").toString();
        for (int i = 1; i <= 5; ++i) {
            QVariantMap t{{"id", QString("local:%1").arg(i)}, {"service", "local"},
                          {"service_track_id", QString::number(i)}, {"title", QString("Track %1").arg(i)},
                          {"artist", "Artist"}, {"album", "Album"}, {"duration_ms", 1000},
                          {"art_url", ""}, {"stream_ref", "file:///dev/null"}, {"format", "FLAC"}};
            backend.addTrackToPlaylist(plId, t);
        }
        backend.openPlaylist(plId);
        QCOMPARE(backend.tracks().size(), 5);

        GamepadController gamepad;
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("gamepad", &gamepad);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        auto *list = item(window->contentItem(), "trackList");
        QVERIFY(list);
        auto index = [&] { return list->property("currentIndex").toInt(); };
        QTRY_COMPARE(list->property("count").toInt(), 5);
        QCOMPARE(index(), 0);

        // j / k / arrows move one row; the ends stop instead of wrapping around.
        QTest::keyClick(window, Qt::Key_J);
        QTest::keyClick(window, Qt::Key_J);
        QCOMPARE(index(), 2);
        QTest::keyClick(window, Qt::Key_K);
        QCOMPARE(index(), 1);
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(index(), 2);
        QTest::keyClick(window, Qt::Key_Up);
        QCOMPARE(index(), 1);
        QTest::keyClick(window, Qt::Key_G, Qt::ShiftModifier);
        QCOMPARE(index(), 4);
        QTest::keyClick(window, Qt::Key_J);
        QCOMPARE(index(), 4);
        QTest::keyClick(window, Qt::Key_G);
        QCOMPARE(index(), 0);
        QTest::keyClick(window, Qt::Key_K);
        QCOMPARE(index(), 0);

        // The keys still work after a search: Enter hands the keyboard back, Escape too.
        QTest::keyClick(window, Qt::Key_Slash);
        auto *search = item(window->contentItem(), "searchField");
        QVERIFY(search);
        QTRY_VERIFY(search->property("activeFocus").toBool());
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!search->property("activeFocus").toBool());
        QTest::keyClick(window, Qt::Key_J);
        QCOMPARE(index(), 1);

        // From the full-screen visualizer, a navigation key leaves it and moves the cursor.
        QTest::keyClick(window, Qt::Key_V, Qt::ShiftModifier);
        QVERIFY(window->property("ambientActive").toBool());
        QTest::keyClick(window, Qt::Key_J);
        QVERIFY(!window->property("ambientActive").toBool());
        QCOMPARE(index(), 2);

        QCoreApplication::removeTranslator(&translator);
    }

    void windowLoadsAndAnswersTheKeyboard() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend(dir.filePath("omamp.db"), false, false);

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        GamepadController gamepad;
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("gamepad", &gamepad);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        // Play button uses readable accentForeground.
        auto *playGlyph = item(window->contentItem(), "playGlyph");
        QVERIFY(playGlyph);
        QCOMPARE(playGlyph->property("color").value<QColor>(), theme.accentForeground());

        // cliamp keyboard shortcuts: e opens/cycles EQ, m toggles mute, z toggles shuffle,
        // Shift+V toggles full-screen dot-matrix visualizer, ? opens help.
        QTest::keyClick(window, Qt::Key_E);
        QCOMPARE(window->property("drawerTab").toInt(), 2);

        QTest::keyClick(window, Qt::Key_M);
        QVERIFY(backend.muted());

        QTest::keyClick(window, Qt::Key_Z);
        QVERIFY(backend.shuffle());

        QTest::keyClick(window, Qt::Key_V, Qt::ShiftModifier);
        QVERIFY(window->property("ambientActive").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(!window->property("ambientActive").toBool());

        auto *help = window->findChild<QObject *>("help");
        QVERIFY(help);
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void balamRendersAllBanksAndColors() {
        // Pure-math chroma-intensity -> RGBA checks: black at intensity 0, yellow at (15,15,255).
        QCOMPARE(BalamDisplay::chromaToRgba(0x0000), 0xFF000000u);
        QCOMPARE(BalamDisplay::chromaToRgba(0xFFFF), 0xFF00FFFFu);

        BalamDisplay balam;
        QVariantList spec;
        for (int i = 0; i < 32; ++i)
            spec.append(0.65);
        balam.setPlaying(true);
        balam.setSpectrum(spec);
        balam.setLevelLeft(0.7);
        balam.setLevelRight(0.7);
        balam.setPadX(0.5);
        balam.setPadY(-0.3);
        balam.setButtonA(true);
        balam.setButtonB(true);
        balam.setButtonC(true);

        // Step across all 10 banks x 9 effects (including Secret Bank 10).
        for (int b = 1; b <= balam::kBankCount; ++b) {
            balam.setBank(b);
            for (int e = 1; e <= balam::kEffectsPerBank; ++e) {
                balam.setEffect(e);
                balam.stepFrame(1.0f / 60.0f);
                const QImage &img = balam.frameImage();
                QCOMPARE(img.width(), BalamDisplay::kWidth);
                QCOMPARE(img.height(), BalamDisplay::kHeight);
                QVERIFY(!img.isNull());
            }
        }
        balam.setBank(10);
        balam.setEffect(5);
        QCOMPARE(balam.presetCode(), QStringLiteral("SECRET 10-5"));
        balam.cycleSymmetry();
        QCOMPARE(balam.symmetryLabel(), QStringLiteral("OFF"));
        balam.resetOverrides();
        QCOMPARE(balam.symmetryLabel(), QStringLiteral("AUTO"));
    }

    void gamepadMapsSticksButtonsAndTriggersToBalam() {
        QCOMPARE(GamepadController::normalizeAxis(0, -32768, 32767, 0.15), 0.0);
        QVERIFY(GamepadController::normalizeAxis(32767, -32768, 32767, 0.15) > 0.99);
        QVERIFY(GamepadController::normalizeAxis(-32768, -32768, 32767, 0.15) < -0.99);

#ifdef __linux__
        GamepadController pad;
        QSignalSpy nextFx(&pad, &GamepadController::nextEffectRequested);
        QSignalSpy prevFx(&pad, &GamepadController::prevEffectRequested);
        QSignalSpy nextBank(&pad, &GamepadController::nextBankRequested);
        QSignalSpy prevBank(&pad, &GamepadController::prevBankRequested);
        QSignalSpy sym(&pad, &GamepadController::cycleSymmetryRequested);
        QSignalSpy hud(&pad, &GamepadController::toggleHudRequested);

        pad.injectTestEvent(EV_ABS, ABS_X, 32767);
        pad.injectTestEvent(EV_ABS, ABS_Y, -32768);
        QVERIFY(pad.leftX() > 0.95);
        QVERIFY(pad.leftY() < -0.95);

        pad.injectTestEvent(EV_KEY, BTN_SOUTH, 1);
        pad.injectTestEvent(EV_KEY, BTN_EAST, 1);
        pad.injectTestEvent(EV_KEY, BTN_WEST, 1);
        QVERIFY(pad.buttonA() && pad.buttonB() && pad.buttonC());
        pad.injectTestEvent(EV_KEY, BTN_SOUTH, 0);
        QVERIFY(!pad.buttonA());

        pad.injectTestEvent(EV_KEY, BTN_TR, 1);
        pad.injectTestEvent(EV_KEY, BTN_TL, 1);
        pad.injectTestEvent(EV_ABS, ABS_RZ, 240);
        pad.injectTestEvent(EV_ABS, ABS_Z, 240);
        pad.injectTestEvent(EV_KEY, BTN_NORTH, 1);
        pad.injectTestEvent(EV_KEY, BTN_START, 1);

        QCOMPARE(nextFx.count(), 1);
        QCOMPARE(prevFx.count(), 1);
        QCOMPARE(nextBank.count(), 1);
        QCOMPARE(prevBank.count(), 1);
        QCOMPARE(sym.count(), 1);
        QCOMPARE(hud.count(), 1);
#endif
    }
};

QTEST_MAIN(OmampTests)
#include "omamp_tests.moc"
