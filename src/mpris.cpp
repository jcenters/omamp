#include "mpris.h"
#include "backend.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QUrl>
#include <QFileInfo>

namespace {
constexpr auto kServiceName = "org.mpris.MediaPlayer2.omamp";
constexpr auto kObjectPath = "/org/mpris/MediaPlayer2";
} // namespace

MprisService::MprisService(Backend *backend, QObject *parent)
    : QObject(parent), m_backend(backend) {
    new MprisRootAdaptor(this);
    new MprisPlayerAdaptor(this, backend);

    auto bus = QDBusConnection::sessionBus();
    if (bus.isConnected()) {
        if (bus.registerService(QString::fromLatin1(kServiceName))) {
            m_registered = bus.registerObject(QString::fromLatin1(kObjectPath), this);
        }
    }

    connect(m_backend, &Backend::playbackChanged, this, &MprisService::notifyPropertiesChanged);
}

MprisService::~MprisService() {
    if (m_registered) {
        auto bus = QDBusConnection::sessionBus();
        bus.unregisterObject(QString::fromLatin1(kObjectPath));
        bus.unregisterService(QString::fromLatin1(kServiceName));
    }
}

void MprisService::notifyPropertiesChanged() {
    if (!m_registered)
        return;
    auto *player = findChild<MprisPlayerAdaptor *>();
    if (!player)
        return;
    QVariantMap changed;
    changed.insert(QStringLiteral("PlaybackStatus"), player->playbackStatus());
    changed.insert(QStringLiteral("Metadata"), player->metadata());
    changed.insert(QStringLiteral("Volume"), player->volume());
    changed.insert(QStringLiteral("Shuffle"), player->shuffle());
    changed.insert(QStringLiteral("LoopStatus"), player->loopStatus());

    QDBusMessage sig = QDBusMessage::createSignal(
        QString::fromLatin1(kObjectPath),
        QStringLiteral("org.freedesktop.DBus.Properties"),
        QStringLiteral("PropertiesChanged"));
    sig << QStringLiteral("org.mpris.MediaPlayer2.Player") << changed << QStringList{};
    QDBusConnection::sessionBus().send(sig);
}

MprisRootAdaptor::MprisRootAdaptor(MprisService *parent)
    : QDBusAbstractAdaptor(parent), m_service(parent) {}

void MprisRootAdaptor::Raise() { emit m_service->raiseRequested(); }
void MprisRootAdaptor::Quit() { emit m_service->quitRequested(); }

MprisPlayerAdaptor::MprisPlayerAdaptor(MprisService *parent, Backend *backend)
    : QDBusAbstractAdaptor(parent), m_backend(backend) {}

QString MprisPlayerAdaptor::playbackStatus() const {
    if (!m_backend->hasTrack())
        return QStringLiteral("Stopped");
    return m_backend->playing() ? QStringLiteral("Playing") : QStringLiteral("Paused");
}

QString MprisPlayerAdaptor::loopStatus() const {
    const QString mode = m_backend->repeatMode();
    if (mode == QStringLiteral("one"))
        return QStringLiteral("Track");
    if (mode == QStringLiteral("all"))
        return QStringLiteral("Playlist");
    return QStringLiteral("None");
}

void MprisPlayerAdaptor::setLoopStatus(const QString &status) {
    if (status == "Track") m_backend->setRepeatMode("one");
    else if (status == "Playlist") m_backend->setRepeatMode("all");
    else if (status == "None") m_backend->setRepeatMode("off");
}
bool MprisPlayerAdaptor::shuffle() const { return m_backend->shuffle(); }
void MprisPlayerAdaptor::setShuffle(bool enabled) {
    m_backend->setShuffle(enabled);
}

QVariantMap MprisPlayerAdaptor::metadata() const {
    QVariantMap m;
    if (!m_backend->hasTrack())
        return m;
    const QString cleanId = QString::fromLatin1(m_backend->trackId().toUtf8().toHex());
    m.insert(QStringLiteral("mpris:trackid"),
             QVariant::fromValue(QDBusObjectPath(QStringLiteral("/org/omamp/track/") + cleanId)));
    m.insert(QStringLiteral("mpris:length"), static_cast<qlonglong>(m_backend->durationMs() * 1000));
    m.insert(QStringLiteral("xesam:title"), m_backend->trackTitle());
    m.insert(QStringLiteral("xesam:artist"), QStringList{m_backend->trackArtist()});
    m.insert(QStringLiteral("xesam:album"), m_backend->trackAlbum());
    const QUrl art(m_backend->trackArtUrl());
    if (art.isLocalFile() && art.authority().isEmpty() && QFileInfo(art.toLocalFile()).isAbsolute()
        && !art.hasQuery() && !art.hasFragment())
        m.insert(QStringLiteral("mpris:artUrl"), m_backend->trackArtUrl());
    m.insert(QStringLiteral("omamp:service"), m_backend->trackService());
    return m;
}

double MprisPlayerAdaptor::volume() const { return m_backend->muted() ? 0.0 : m_backend->volume(); }
void MprisPlayerAdaptor::setVolume(double v) { m_backend->setVolume(v); }
qlonglong MprisPlayerAdaptor::position() const { return static_cast<qlonglong>(m_backend->positionMs() * 1000); }

void MprisPlayerAdaptor::Next() { m_backend->nextTrack(); }
void MprisPlayerAdaptor::Previous() { m_backend->prevTrack(); }
void MprisPlayerAdaptor::Pause() { m_backend->pause(); }
void MprisPlayerAdaptor::PlayPause() { m_backend->togglePlay(); }
void MprisPlayerAdaptor::Stop() { m_backend->stop(); }
void MprisPlayerAdaptor::Play() { m_backend->play(); }

void MprisPlayerAdaptor::Seek(qlonglong offsetUs) {
    m_backend->seekMs(m_backend->positionMs() + offsetUs / 1000);
}

void MprisPlayerAdaptor::SetPosition(const QDBusObjectPath &id, qlonglong positionUs) {
    if (!m_backend->hasTrack() || positionUs < 0 ||
        id != metadata().value("mpris:trackid").value<QDBusObjectPath>()) return;
    m_backend->seekTrackMs(m_backend->trackId(), positionUs / 1000);
}

void MprisPlayerAdaptor::OpenUri(const QString &uri) {
    const QUrl url(uri, QUrl::StrictMode);
    if (url.isValid() && url.isLocalFile() && url.authority().isEmpty()
        && !url.hasQuery() && !url.hasFragment())
        m_backend->openLocalFile(url.toLocalFile());
}
