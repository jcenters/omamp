#include "backend.h"
#include "omamp_ffi.h"

#include <QDesktopServices>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMetaObject>
#include <QPointer>
#include <QSet>
#include <QUrl>
#include <cmath>
#include <limits>
#include <thread>

namespace {

QJsonObject callRust(OmampCore *core, const QJsonObject &cmd) {
    if (!core)
        return QJsonObject{{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("Core unavailable")}};
    const QByteArray payload = QJsonDocument(cmd).toJson(QJsonDocument::Compact);
    char *raw = omamp_command(core, payload.constData());
    if (!raw)
        return QJsonObject{{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("Empty core reply")}};
    const QByteArray bytes(raw);
    omamp_string_free(raw);
    return QJsonDocument::fromJson(bytes).object();
}

} // namespace

Backend::CoreHolder::~CoreHolder() {
    if (raw) {
        omamp_set_ipc_callback(raw, nullptr, nullptr);
        omamp_free(raw);
        raw = nullptr;
    }
}

Backend::Backend(const QString &dbPath, bool enableAudio, bool enableIpc, QObject *parent)
    : QObject(parent), m_picker(this) {
    m_spectrum.reserve(32);
    for (int i = 0; i < 32; ++i)
        m_spectrum.append(0.0);
    m_eqBands.reserve(10);
    for (int i = 0; i < 10; ++i)
        m_eqBands.append(0.0);

    m_core = std::make_shared<CoreHolder>();
    const QByteArray dbUtf8 = dbPath.toUtf8();
    m_core->raw = omamp_new(dbPath.isEmpty() ? nullptr : dbUtf8.constData(), enableAudio, enableIpc);
    if (m_core->raw && enableIpc)
        omamp_set_ipc_callback(m_core->raw, &Backend::onIpcNotify, this);

    // Adaptive playback timer: 30Hz when a visualizer is actively running,
    // slowing to 4Hz (250ms) when visualizers are hidden/inactive.
    updatePlaybackTimerInterval();
    connect(&m_playbackTimer, &QTimer::timeout, this, [this] {
        if (!m_core || !m_core->raw)
            return;
        OmampTelemetry tel{};
        if (!omamp_poll_telemetry(m_core->raw, &tel))
            return;
        if (tel.track_ended || tel.playing != m_playing) {
            refreshFromCore();
            return;
        }
        const qint64 rawPos = static_cast<qint64>(tel.position_ms);
        const qint64 pos = m_durationMs > 0 ? std::min(rawPos, m_durationMs) : rawPos;
        m_positionMs = pos;

        if (m_lastEmittedPosMs < 0 || std::abs(pos - m_lastEmittedPosMs) >= 200) {
            m_lastEmittedPosMs = pos;
            emit positionChanged();
        }
        const qint64 sec = pos / 1000;
        if (sec != m_lastEmittedPosSec) {
            m_lastEmittedPosSec = sec;
            emit positionSecChanged();
        }

        updateActiveLyricsLine();

        if (m_visualizerActive) {
            for (int i = 0; i < 32; ++i)
                m_spectrum[i] = static_cast<double>(tel.spectrum[i]);
            m_levelLeft = static_cast<double>(tel.level_left);
            m_levelRight = static_cast<double>(tel.level_right);
            emit spectrumChanged();
        }
    });

    // Only runs while waiting for the user to approve a Plex.tv PIN in their browser.
    m_plexPollTimer.setInterval(2000);
    connect(&m_plexPollTimer, &QTimer::timeout, this, &Backend::pollPlexPin);

    // Debounced auto-search for remote cloud services.
    m_searchDebounceTimer.setSingleShot(true);
    m_searchDebounceTimer.setInterval(400);
    connect(&m_searchDebounceTimer, &QTimer::timeout, this, [this] {
        runRemoteSearchInternal(true);
    });

    connect(&m_picker, &PortalFilePicker::folderChosen, this, &Backend::addLocalFolder);
    connect(&m_picker, &PortalFilePicker::failed, this, [this](const QString &err) {
        m_statusMessage = err;
        emit statusChanged();
    });

    refreshFromCore();
    reloadServices();
    reloadPlaylists();
    reloadLibrary();
}

Backend::~Backend() {
    m_playbackTimer.stop();
    m_plexPollTimer.stop();
    m_searchDebounceTimer.stop();
    if (m_core && m_core->raw)
        omamp_set_ipc_callback(m_core->raw, nullptr, nullptr);
}

void Backend::onIpcNotify(void *ctx) {
    auto *self = static_cast<Backend *>(ctx);
    if (!self)
        return;
    QMetaObject::invokeMethod(self, "refreshFromCore", Qt::QueuedConnection);
}

QJsonObject Backend::runSync(const QJsonObject &cmd) {
    return callRust(m_core ? m_core->raw : nullptr, cmd);
}

void Backend::runAsync(const QJsonObject &cmd, std::function<void(const QJsonObject &)> onDone,
                       bool surfaceErrors) {
    if (!m_core || !m_core->raw)
        return;
    setBusy(1);
    std::shared_ptr<CoreHolder> coreRef = m_core;
    QPointer<Backend> guard(this);
    std::thread([coreRef, cmd, guard, surfaceErrors, onDone = std::move(onDone)]() mutable {
        const QJsonObject reply = callRust(coreRef->raw, cmd);
        QMetaObject::invokeMethod(
            guard.data(),
            [guard, reply, surfaceErrors, onDone = std::move(onDone)]() mutable {
                if (!guard)
                    return;
                guard->setBusy(-1);
                if (surfaceErrors && !reply.value(QStringLiteral("ok")).toBool()) {
                    const QString err = reply.value(QStringLiteral("error")).toString();
                    if (!err.isEmpty()) {
                        guard->m_statusMessage = err;
                        guard->m_lastError = err;
                        emit guard->statusChanged();
                        emit guard->errorChanged();
                    }
                }
                if (onDone)
                    onDone(reply);
            },
            Qt::QueuedConnection);
    }).detach();
}

void Backend::setBusy(int delta) {
    const bool was = m_busyCount > 0;
    m_busyCount = std::max(0, m_busyCount + delta);
    if ((m_busyCount > 0) != was)
        emit busyChanged();
}

void Backend::refreshFromCore() {
    const QJsonObject raiseRes = runSync({{QStringLiteral("op"), QStringLiteral("consume_raise")}});
    if (raiseRes.value(QStringLiteral("ok")).toBool()) {
        const QJsonObject d = raiseRes.value(QStringLiteral("data")).toObject();
        if (d.value(QStringLiteral("raise")).toBool())
            emit raiseWindowRequested();
        if (d.value(QStringLiteral("library_dirty")).toBool()) {
            reloadServices();
            reloadLibrary();
        }
        const int vs = d.value(QStringLiteral("visualizer_style")).toInt(m_visualizerStyle);
        const bool va = d.value(QStringLiteral("visualizer_auto")).toBool(m_visualizerAutoCycle);
        if (vs != m_visualizerStyle || va != m_visualizerAutoCycle) {
            m_visualizerStyle = vs;
            m_visualizerAutoCycle = va;
            emit visualizerChanged();
        }
    }

    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("snapshot")}});
    if (res.value(QStringLiteral("ok")).toBool())
        applySnapshot(res.value(QStringLiteral("data")).toObject());
}

void Backend::applySnapshot(const QJsonObject &snap) {
    const bool playing = snap.value(QStringLiteral("playing")).toBool();
    const QJsonObject trk = snap.value(QStringLiteral("current_track")).toObject();
    const QString trackId = trk.value(QStringLiteral("id")).toString();
    const QString title = trk.value(QStringLiteral("title")).toString();
    const QString artist = trk.value(QStringLiteral("artist")).toString();
    const QString album = trk.value(QStringLiteral("album")).toString();
    const QString service = trk.value(QStringLiteral("service")).toString();
    const QString artUrl = trk.value(QStringLiteral("art_url")).toString();
    const QString format = trk.value(QStringLiteral("format")).toString();
    const int bitrate = trk.value(QStringLiteral("bitrate_kbps")).toInt();
    const qint64 posMs = static_cast<qint64>(snap.value(QStringLiteral("position_ms")).toDouble());
    const qint64 durMs = static_cast<qint64>(snap.value(QStringLiteral("duration_ms")).toDouble());
    const double vol = snap.value(QStringLiteral("volume")).toDouble(0.85);
    const bool muted = snap.value(QStringLiteral("muted")).toBool();
    const double bal = snap.value(QStringLiteral("balance")).toDouble(0.0);
    const bool shuf = snap.value(QStringLiteral("shuffle")).toBool();
    const QString rep = snap.value(QStringLiteral("repeat")).toString(QStringLiteral("off"));
    const int qIdx = snap.value(QStringLiteral("queue_index")).toInt(-1);
    const QString status = snap.value(QStringLiteral("status_message")).toString();

    const bool trackChanged = trackId != m_trackId;
    const bool playbackDirty = playing != m_playing || trackChanged || title != m_trackTitle
                               || artist != m_trackArtist || album != m_trackAlbum
                               || artUrl != m_trackArtUrl || durMs != m_durationMs
                               || std::abs(vol - m_volume) > 0.001 || muted != m_muted
                               || std::abs(bal - m_balance) > 0.001 || shuf != m_shuffle
                               || rep != m_repeatMode;

    m_playing = playing;
    m_trackId = trackId;
    m_trackTitle = title;
    m_trackArtist = artist;
    m_trackAlbum = album;
    m_trackService = service;
    m_trackArtUrl = artUrl;
    m_trackFormat = format;
    m_trackBitrate = bitrate;
    m_currentTrackMap = trk.toVariantMap();
    m_durationMs = durMs;
    m_volume = vol;
    m_muted = muted;
    m_balance = bal;
    m_shuffle = shuf;
    m_repeatMode = rep;

    if (m_playing && !m_playbackTimer.isActive())
        m_playbackTimer.start();
    else if (!m_playing && m_playbackTimer.isActive())
        m_playbackTimer.stop();
    updatePlaybackTimerInterval();

    if (qIdx != m_queueIndex) {
        m_queueIndex = qIdx;
        emit queueChanged();
    }

    if (status != m_statusMessage) {
        m_statusMessage = status;
        emit statusChanged();
    }

    // EQ state
    const QJsonObject eq = snap.value(QStringLiteral("eq")).toObject();
    if (!eq.isEmpty()) {
        const bool eqEn = eq.value(QStringLiteral("enabled")).toBool(true);
        const double preamp = eq.value(QStringLiteral("preamp_db")).toDouble(0.0);
        const QString preset = eq.value(QStringLiteral("preset")).toString(QStringLiteral("Flat"));
        const QJsonArray bandsArr = eq.value(QStringLiteral("bands_db")).toArray();
        QVariantList bands;
        for (const QJsonValue &v : bandsArr)
            bands.append(v.toDouble());
        if (bands.size() == 10
            && (eqEn != m_eqEnabled || std::abs(preamp - m_eqPreamp) > 0.01 || preset != m_eqPreset
                || bands != m_eqBands)) {
            m_eqEnabled = eqEn;
            m_eqPreamp = preamp;
            m_eqPreset = preset;
            m_eqBands = bands;
            emit eqChanged();
        }
    }

    // Telemetry (position + spectrum + VU)
    const bool posChanged = (posMs != m_lastEmittedPosMs);
    const qint64 posSec = posMs / 1000;
    const bool secChanged = (posSec != m_lastEmittedPosSec);
    m_positionMs = posMs;
    m_lastEmittedPosMs = posMs;
    m_lastEmittedPosSec = posSec;

    const QJsonArray specArr = snap.value(QStringLiteral("spectrum")).toArray();
    if (specArr.size() == 32) {
        for (int i = 0; i < 32; ++i)
            m_spectrum[i] = specArr[i].toDouble();
    }
    m_levelLeft = snap.value(QStringLiteral("level_left")).toDouble();
    m_levelRight = snap.value(QStringLiteral("level_right")).toDouble();
    updateActiveLyricsLine();

    if (playbackDirty)
        emit playbackChanged();
    if (posChanged)
        emit positionChanged();
    if (secChanged)
        emit positionSecChanged();
    emit spectrumChanged();

    if (trackChanged && !m_trackId.isEmpty() && m_trackId != m_lyricsTrackId)
        fetchLyricsForCurrent();
}

void Backend::reloadLibrary() {
    if (!m_activePlaylistId.isEmpty()) {
        const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("playlist_tracks")},
                                         {QStringLiteral("id"), m_activePlaylistId}});
        if (res.value(QStringLiteral("ok")).toBool())
            m_tracks = res.value(QStringLiteral("data")).toObject().value(QStringLiteral("tracks")).toArray().toVariantList();
    } else {
        QJsonObject cmd{{QStringLiteral("op"), QStringLiteral("query_tracks")},
                        {QStringLiteral("search"), m_searchQuery}};
        if (m_activeService != QStringLiteral("all"))
            cmd.insert(QStringLiteral("service"), m_activeService);
        const QJsonObject res = runSync(cmd);
        if (res.value(QStringLiteral("ok")).toBool())
            m_tracks = res.value(QStringLiteral("data")).toObject().value(QStringLiteral("tracks")).toArray().toVariantList();
    }
    emit libraryChanged();
}

void Backend::reloadPlaylists() {
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("list_playlists")}});
    if (res.value(QStringLiteral("ok")).toBool()) {
        m_playlists = res.value(QStringLiteral("data")).toObject().value(QStringLiteral("playlists")).toArray().toVariantList();
        emit playlistsChanged();
    }
}

void Backend::reloadServices() {
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("service_statuses")}});
    if (res.value(QStringLiteral("ok")).toBool())
        m_services = res.value(QStringLiteral("data")).toObject().value(QStringLiteral("services")).toArray().toVariantList();

    const QJsonObject fl = runSync({{QStringLiteral("op"), QStringLiteral("local_folders")}});
    if (fl.value(QStringLiteral("ok")).toBool()) {
        QStringList list;
        for (const QJsonValue &v : fl.value(QStringLiteral("data")).toObject().value(QStringLiteral("folders")).toArray())
            list << v.toString();
        m_localFolders = list;
    }
    emit servicesChanged();
    emit searchStateChanged();
}

QString Backend::remoteSearchTarget() const {
    if (m_activeService == QStringLiteral("local"))
        return {};
    if (m_activeService == QStringLiteral("ytm") || m_activeService == QStringLiteral("soundcloud"))
        return m_activeService;

    auto isConnected = [this](const QString &svc) {
        for (const QVariant &v : m_services) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("service")).toString() == svc)
                return m.value(QStringLiteral("connected")).toBool();
        }
        return false;
    };

    if (m_activeService != QStringLiteral("all"))
        return isConnected(m_activeService) ? m_activeService : QString{};

    for (const QString &svc : {QStringLiteral("ytm"), QStringLiteral("plex"), QStringLiteral("jellyfin"),
                               QStringLiteral("navidrome"), QStringLiteral("spotify"), QStringLiteral("soundcloud")}) {
        if (isConnected(svc))
            return svc;
    }
    return {};
}

void Backend::reloadQueue() {
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("get_queue")}});
    if (res.value(QStringLiteral("ok")).toBool()) {
        const QJsonObject data = res.value(QStringLiteral("data")).toObject();
        m_queue = data.value(QStringLiteral("queue")).toArray().toVariantList();
        m_queueIndex = data.value(QStringLiteral("queue_index")).toInt(-1);
        emit queueChanged();
    }
}

void Backend::togglePlay() {
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("toggle")}});
    if (res.value(QStringLiteral("ok")).toBool())
        applySnapshot(res.value(QStringLiteral("data")).toObject());
}

void Backend::play() {
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("play")}});
    if (res.value(QStringLiteral("ok")).toBool())
        applySnapshot(res.value(QStringLiteral("data")).toObject());
}

void Backend::pause() {
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("pause")}});
    if (res.value(QStringLiteral("ok")).toBool())
        applySnapshot(res.value(QStringLiteral("data")).toObject());
}

void Backend::stop() {
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("stop")}});
    if (res.value(QStringLiteral("ok")).toBool())
        applySnapshot(res.value(QStringLiteral("data")).toObject());
}

void Backend::nextTrack() {
    runAsync({{QStringLiteral("op"), QStringLiteral("next")}}, [this](const QJsonObject &res) {
        if (res.value(QStringLiteral("ok")).toBool())
            applySnapshot(res.value(QStringLiteral("data")).toObject());
    });
}

void Backend::prevTrack() {
    runAsync({{QStringLiteral("op"), QStringLiteral("prev")}}, [this](const QJsonObject &res) {
        if (res.value(QStringLiteral("ok")).toBool())
            applySnapshot(res.value(QStringLiteral("data")).toObject());
    });
}

void Backend::seekMs(qint64 ms) {
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("seek")},
                                     {QStringLiteral("position_ms"), static_cast<double>(std::max<qint64>(0, ms))}});
    if (res.value(QStringLiteral("ok")).toBool())
        applySnapshot(res.value(QStringLiteral("data")).toObject());
}

void Backend::seekRelativeMs(qint64 deltaMs) {
    if (!hasTrack())
        return;
    const qint64 target = std::clamp<qint64>(m_positionMs + deltaMs, 0, std::max<qint64>(0, m_durationMs));
    seekMs(target);
}

void Backend::prefetchTrack(const QVariantMap &track) {
    if (track.value(QStringLiteral("service")).toString() != QStringLiteral("ytm") || !m_core || !m_core->raw)
        return;
    // Fire-and-forget on a background thread so prefetching NEVER touches the GUI thread.
    std::shared_ptr<CoreHolder> coreRef = m_core;
    const QJsonObject cmd{{QStringLiteral("op"), QStringLiteral("prefetch_track")},
                          {QStringLiteral("track"), QJsonObject::fromVariantMap(track)}};
    std::thread([coreRef, cmd]() {
        callRust(coreRef->raw, cmd);
    }).detach();
}

void Backend::cycleEqPreset(int delta) {
    static const QStringList kPresets{
        QStringLiteral("Flat"), QStringLiteral("Bass Boost"), QStringLiteral("Rock"),
        QStringLiteral("Electronic"), QStringLiteral("Jazz"), QStringLiteral("Classical"),
        QStringLiteral("Vocal"), QStringLiteral("Loudness"),
    };
    int idx = kPresets.indexOf(m_eqPreset);
    if (idx < 0)
        idx = 0;
    const int next = (idx + delta + kPresets.size()) % kPresets.size();
    applyEqPreset(kPresets[next]);
}

void Backend::setVolume(double value) {
    const double clamped = std::clamp(value, 0.0, 1.0);
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("volume")},
                                     {QStringLiteral("value"), clamped}});
    if (res.value(QStringLiteral("ok")).toBool())
        applySnapshot(res.value(QStringLiteral("data")).toObject());
}

void Backend::adjustVolume(double delta) {
    setVolume(m_volume + delta);
}

void Backend::toggleMute() {
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("mute")}});
    if (res.value(QStringLiteral("ok")).toBool())
        applySnapshot(res.value(QStringLiteral("data")).toObject());
}

void Backend::setBalance(double value) {
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("balance")},
                                     {QStringLiteral("value"), std::clamp(value, -1.0, 1.0)}});
    if (res.value(QStringLiteral("ok")).toBool())
        applySnapshot(res.value(QStringLiteral("data")).toObject());
}

void Backend::toggleShuffle() {
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("shuffle")}});
    if (res.value(QStringLiteral("ok")).toBool())
        applySnapshot(res.value(QStringLiteral("data")).toObject());
}

void Backend::cycleRepeat() {
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("repeat")}});
    if (res.value(QStringLiteral("ok")).toBool())
        applySnapshot(res.value(QStringLiteral("data")).toObject());
}

void Backend::playTrackIndex(int index) {
    if (index < 0 || index >= m_tracks.size())
        return;
    QJsonArray arr;
    for (const QVariant &v : m_tracks)
        arr.append(QJsonObject::fromVariantMap(v.toMap()));
    const QJsonObject cmd{{QStringLiteral("op"), QStringLiteral("set_queue_and_play")},
                          {QStringLiteral("tracks"), arr},
                          {QStringLiteral("index"), index}};
    runAsync(cmd, [this](const QJsonObject &res) {
        if (res.value(QStringLiteral("ok")).toBool()) {
            applySnapshot(res.value(QStringLiteral("data")).toObject());
            reloadQueue();
        }
    });
}

void Backend::playQueueIndex(int index) {
    runAsync({{QStringLiteral("op"), QStringLiteral("play_queue_index")}, {QStringLiteral("index"), index}},
             [this](const QJsonObject &res) {
                 if (res.value(QStringLiteral("ok")).toBool())
                     applySnapshot(res.value(QStringLiteral("data")).toObject());
             });
}

void Backend::enqueueTrack(const QVariantMap &track) {
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("enqueue_track")},
                                     {QStringLiteral("track"), QJsonObject::fromVariantMap(track)}});
    if (res.value(QStringLiteral("ok")).toBool()) {
        reloadQueue();
        m_statusMessage = tr("Added to queue");
        emit statusChanged();
    }
}

void Backend::removeQueueIndex(int index) {
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("remove_queue_index")},
                                     {QStringLiteral("index"), index}});
    if (res.value(QStringLiteral("ok")).toBool())
        reloadQueue();
}

void Backend::clearQueue() {
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("clear_queue")}});
    if (res.value(QStringLiteral("ok")).toBool()) {
        applySnapshot(res.value(QStringLiteral("data")).toObject());
        reloadQueue();
    }
}

void Backend::selectService(const QString &service) {
    m_activeService = service.isEmpty() ? QStringLiteral("all") : service;
    m_activePlaylistId.clear();
    m_browseKind.clear();
    m_browseTitle.clear();
    m_browseSubtitle.clear();
    m_browseArtUrl.clear();
    m_browseAlbums.clear();
    m_searchArtists.clear();
    m_searchAlbums.clear();
    m_searchPlaylists.clear();
    m_savedSearchTracks.clear();
    ++m_searchGeneration;
    m_searchDebounceTimer.stop();
    m_remoteSearchCompleted = false;

    const QString trimmed = m_searchQuery.trimmed();
    if (!trimmed.isEmpty() && trimmed.size() >= 2 && !remoteSearchTarget().isEmpty()) {
        m_remoteSearching = true;
        m_searchDebounceTimer.start();
    } else {
        m_remoteSearching = false;
    }
    emit searchStateChanged();
    reloadLibrary();
}

void Backend::setSearchQuery(const QString &query) {
    if (m_searchQuery == query)
        return;
    m_searchQuery = query;
    m_browseKind.clear();
    m_browseTitle.clear();
    m_browseSubtitle.clear();
    m_browseArtUrl.clear();
    m_browseAlbums.clear();
    ++m_searchGeneration;
    m_searchArtists.clear();
    m_searchAlbums.clear();
    m_searchPlaylists.clear();
    m_savedSearchTracks.clear();

    const QString trimmed = m_searchQuery.trimmed();
    if (trimmed.isEmpty()) {
        m_searchDebounceTimer.stop();
        m_remoteSearching = false;
        m_remoteSearchCompleted = false;
        emit searchStateChanged();
        reloadLibrary();
        return;
    }

    reloadLibrary();
    if (trimmed.size() >= 2 && !remoteSearchTarget().isEmpty()) {
        m_remoteSearching = true;
        m_remoteSearchCompleted = false;
        emit searchStateChanged();
        m_searchDebounceTimer.start();
    } else {
        m_searchDebounceTimer.stop();
        m_remoteSearching = false;
        m_remoteSearchCompleted = false;
        emit searchStateChanged();
    }
}

void Backend::runRemoteSearch() {
    runRemoteSearchInternal(false);
}

void Backend::runRemoteSearchInternal(bool silentErrors) {
    m_searchDebounceTimer.stop();
    const QString trimmed = m_searchQuery.trimmed();
    if (trimmed.isEmpty()) {
        m_searchArtists.clear();
        m_searchAlbums.clear();
        m_searchPlaylists.clear();
        m_savedSearchTracks.clear();
        m_browseKind.clear();
        m_remoteSearching = false;
        m_remoteSearchCompleted = false;
        emit searchStateChanged();
        reloadLibrary();
        return;
    }

    QString target = remoteSearchTarget();
    if (target.isEmpty() && !silentErrors && m_activeService == QStringLiteral("all"))
        target = QStringLiteral("ytm");
    if (target.isEmpty()) {
        m_remoteSearching = false;
        m_remoteSearchCompleted = true;
        emit searchStateChanged();
        reloadLibrary();
        return;
    }

    const quint64 gen = ++m_searchGeneration;
    const QString activeSvc = m_activeService;
    m_remoteSearching = true;
    m_remoteSearchCompleted = false;
    emit searchStateChanged();

    runAsync({{QStringLiteral("op"), QStringLiteral("remote_search")},
              {QStringLiteral("service"), target},
              {QStringLiteral("query"), trimmed}},
             [this, gen, activeSvc, trimmed](const QJsonObject &res) {
                 if (gen != m_searchGeneration)
                     return;
                 m_remoteSearching = false;
                 m_remoteSearchCompleted = true;
                 emit searchStateChanged();
                 if (res.value(QStringLiteral("ok")).toBool()) {
                     const QJsonObject data = res.value(QStringLiteral("data")).toObject();
                     m_activePlaylistId.clear();
                     m_browseKind.clear();
                     m_browseTitle.clear();
                     m_browseSubtitle.clear();
                     m_browseArtUrl.clear();
                     m_browseAlbums.clear();

                     QVariantList remoteTracks = data.value(QStringLiteral("tracks")).toArray().toVariantList();
                     if (activeSvc == QStringLiteral("all")) {
                         const QJsonObject localRes = runSync({{QStringLiteral("op"), QStringLiteral("query_tracks")},
                                                               {QStringLiteral("search"), trimmed}});
                         QVariantList combined;
                         QSet<QString> seen;
                         if (localRes.value(QStringLiteral("ok")).toBool()) {
                             const QVariantList localList =
                                 localRes.value(QStringLiteral("data")).toObject().value(QStringLiteral("tracks")).toArray().toVariantList();
                             for (const QVariant &v : localList) {
                                 const QString id = v.toMap().value(QStringLiteral("id")).toString();
                                 if (!id.isEmpty())
                                     seen.insert(id);
                                 combined.append(v);
                             }
                         }
                         for (const QVariant &v : remoteTracks) {
                             const QString id = v.toMap().value(QStringLiteral("id")).toString();
                             if (id.isEmpty() || !seen.contains(id)) {
                                 if (!id.isEmpty())
                                     seen.insert(id);
                                 combined.append(v);
                             }
                         }
                         m_tracks = combined;
                     } else {
                         m_tracks = remoteTracks;
                     }

                     m_savedSearchTracks = m_tracks;
                     m_searchArtists = data.value(QStringLiteral("artists")).toArray().toVariantList();
                     m_searchAlbums = data.value(QStringLiteral("albums")).toArray().toVariantList();
                     m_searchPlaylists = data.value(QStringLiteral("playlists")).toArray().toVariantList();
                     emit libraryChanged();
                     // Proactively prefetch top 2 YouTube Music search results so playing them is instant.
                     int prefetched = 0;
                     for (const QVariant &v : remoteTracks) {
                         const QVariantMap m = v.toMap();
                         if (m.value(QStringLiteral("service")).toString() == QStringLiteral("ytm")) {
                             prefetchTrack(m);
                             if (++prefetched >= 2)
                                 break;
                         }
                     }
                 }
             },
             !silentErrors);
}

void Backend::openRemoteBrowse(const QString &kind, const QString &browseId,
                               const QString &title, const QString &artUrl,
                               const QString &service) {
    if (browseId.trimmed().isEmpty())
        return;
    m_browseKind = kind;
    m_browseTitle = title;
    m_browseSubtitle.clear();
    m_browseArtUrl = artUrl;
    m_browseAlbums.clear();
    m_tracks.clear();
    emit libraryChanged();

    QString target = service.trimmed();
    if (target.isEmpty()) {
        target = remoteSearchTarget();
        if (target.isEmpty())
            target = QStringLiteral("ytm");
    }
    runAsync({{QStringLiteral("op"), QStringLiteral("browse_remote")},
              {QStringLiteral("service"), target},
              {QStringLiteral("kind"), kind},
              {QStringLiteral("browse_id"), browseId}},
             [this, kind](const QJsonObject &res) {
                 if (!res.value(QStringLiteral("ok")).toBool())
                     return;
                 const QJsonObject data = res.value(QStringLiteral("data")).toObject();
                 m_browseKind = data.value(QStringLiteral("kind")).toString(kind);
                 const QString t = data.value(QStringLiteral("title")).toString();
                 if (!t.isEmpty())
                     m_browseTitle = t;
                 m_browseSubtitle = data.value(QStringLiteral("subtitle")).toString();
                 const QString art = data.value(QStringLiteral("art_url")).toString();
                 if (!art.isEmpty())
                     m_browseArtUrl = art;
                 m_tracks = data.value(QStringLiteral("tracks")).toArray().toVariantList();
                 m_browseAlbums = data.value(QStringLiteral("albums")).toArray().toVariantList();
                 emit libraryChanged();
                 int prefetched = 0;
                 for (const QVariant &v : m_tracks) {
                     const QVariantMap m = v.toMap();
                     if (m.value(QStringLiteral("service")).toString() == QStringLiteral("ytm")) {
                         prefetchTrack(m);
                         if (++prefetched >= 2)
                             break;
                     }
                 }
             });
}

void Backend::backToSearchResults() {
    m_browseKind.clear();
    m_browseTitle.clear();
    m_browseSubtitle.clear();
    m_browseArtUrl.clear();
    m_browseAlbums.clear();
    if (!m_savedSearchTracks.isEmpty()) {
        m_tracks = m_savedSearchTracks;
        emit libraryChanged();
    } else {
        reloadLibrary();
    }
}

void Backend::createPlaylist(const QString &name) {
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("create_playlist")},
                                     {QStringLiteral("name"), name}});
    if (res.value(QStringLiteral("ok")).toBool())
        reloadPlaylists();
}

void Backend::createPlaylistAndAddTrack(const QString &name, const QVariantMap &track) {
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty())
        return;
    QJsonObject cmd{{QStringLiteral("op"), QStringLiteral("create_playlist")},
                    {QStringLiteral("name"), trimmed}};
    if (!track.isEmpty())
        cmd.insert(QStringLiteral("track"), QJsonObject::fromVariantMap(track));
    const QJsonObject res = runSync(cmd);
    if (res.value(QStringLiteral("ok")).toBool()) {
        reloadPlaylists();
        if (!m_activePlaylistId.isEmpty())
            reloadLibrary();
        m_statusMessage = QStringLiteral("Added to %1").arg(trimmed);
        emit statusChanged();
    }
}

void Backend::renamePlaylist(const QString &id, const QString &name) {
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("rename_playlist")},
                                     {QStringLiteral("id"), id},
                                     {QStringLiteral("name"), name}});
    if (res.value(QStringLiteral("ok")).toBool())
        reloadPlaylists();
}

void Backend::deletePlaylist(const QString &id) {
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("delete_playlist")},
                                     {QStringLiteral("id"), id}});
    if (res.value(QStringLiteral("ok")).toBool()) {
        if (m_activePlaylistId == id)
            m_activePlaylistId.clear();
        reloadPlaylists();
        reloadLibrary();
    }
}

void Backend::openPlaylist(const QString &id) {
    m_activePlaylistId = id;
    m_browseKind.clear();
    m_browseTitle.clear();
    m_browseSubtitle.clear();
    m_browseArtUrl.clear();
    m_browseAlbums.clear();
    m_searchArtists.clear();
    m_searchAlbums.clear();
    m_searchPlaylists.clear();
    m_savedSearchTracks.clear();
    ++m_searchGeneration;
    m_searchDebounceTimer.stop();
    m_remoteSearching = false;
    m_remoteSearchCompleted = false;
    emit searchStateChanged();
    // Check if this is a remote playlist with no cached tracks yet; if so, fetch off the GUI thread.
    bool needsRemoteFetch = false;
    for (const QVariant &v : m_playlists) {
        const QVariantMap pm = v.toMap();
        if (pm.value(QStringLiteral("id")).toString() == id) {
            if (!pm.value(QStringLiteral("remote_id")).toString().isEmpty()
                && pm.value(QStringLiteral("track_count")).toInt() == 0) {
                needsRemoteFetch = true;
            }
            break;
        }
    }
    if (!needsRemoteFetch) {
        reloadLibrary();
        return;
    }
    m_tracks.clear();
    emit libraryChanged();
    runAsync({{QStringLiteral("op"), QStringLiteral("playlist_tracks")}, {QStringLiteral("id"), id}},
             [this, id](const QJsonObject &res) {
                 if (m_activePlaylistId != id)
                     return;
                 if (res.value(QStringLiteral("ok")).toBool()) {
                     m_tracks = res.value(QStringLiteral("data")).toObject().value(QStringLiteral("tracks")).toArray().toVariantList();
                     reloadPlaylists();
                     emit libraryChanged();
                 }
             });
}

void Backend::addTrackToPlaylist(const QString &playlistId, const QVariantMap &track) {
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("add_to_playlist")},
                                     {QStringLiteral("playlist_id"), playlistId},
                                     {QStringLiteral("track"), QJsonObject::fromVariantMap(track)}});
    if (res.value(QStringLiteral("ok")).toBool()) {
        reloadPlaylists();
        if (m_activePlaylistId == playlistId)
            reloadLibrary();
    }
}

void Backend::removeTrackFromPlaylist(const QString &playlistId, int position) {
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("remove_from_playlist")},
                                     {QStringLiteral("playlist_id"), playlistId},
                                     {QStringLiteral("position"), position}});
    if (res.value(QStringLiteral("ok")).toBool()) {
        reloadPlaylists();
        if (m_activePlaylistId == playlistId)
            reloadLibrary();
    }
}

void Backend::setEqEnabled(bool enabled) {
    m_eqEnabled = enabled;
    pushEq();
}

void Backend::setEqPreamp(double db) {
    m_eqPreamp = std::clamp(db, -12.0, 12.0);
    pushEq();
}

void Backend::setEqBand(int band, double db) {
    if (band < 0 || band >= 10)
        return;
    m_eqBands[band] = std::clamp(db, -12.0, 12.0);
    m_eqPreset = QStringLiteral("Custom");
    pushEq();
}

void Backend::applyEqPreset(const QString &preset) {
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("apply_eq_preset")},
                                     {QStringLiteral("preset"), preset}});
    if (res.value(QStringLiteral("ok")).toBool())
        applySnapshot(res.value(QStringLiteral("data")).toObject());
}

void Backend::pushEq() {
    QJsonArray arr;
    for (const QVariant &v : m_eqBands)
        arr.append(v.toDouble());
    const QJsonObject eq{{QStringLiteral("enabled"), m_eqEnabled},
                         {QStringLiteral("preamp_db"), m_eqPreamp},
                         {QStringLiteral("bands_db"), arr},
                         {QStringLiteral("preset"), m_eqPreset}};
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("set_eq")},
                                     {QStringLiteral("eq"), eq}});
    if (res.value(QStringLiteral("ok")).toBool())
        applySnapshot(res.value(QStringLiteral("data")).toObject());
}

void Backend::chooseLocalFolder() {
    m_picker.chooseFolder(tr("Add music folder"));
}

void Backend::addLocalFolder(const QString &path) {
    if (path.trimmed().isEmpty())
        return;
    runAsync({{QStringLiteral("op"), QStringLiteral("add_local_folder")}, {QStringLiteral("path"), path}},
             [this](const QJsonObject &res) {
                 if (res.value(QStringLiteral("ok")).toBool()) {
                     reloadServices();
                     reloadLibrary();
                 }
             });
}

void Backend::removeLocalFolder(const QString &path) {
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("remove_local_folder")},
                                     {QStringLiteral("path"), path}});
    if (res.value(QStringLiteral("ok")).toBool()) {
        reloadServices();
        reloadLibrary();
    }
}

void Backend::rescanLocal() {
    runAsync({{QStringLiteral("op"), QStringLiteral("rescan_local")}}, [this](const QJsonObject &res) {
        if (res.value(QStringLiteral("ok")).toBool()) {
            reloadServices();
            reloadLibrary();
        }
    });
}

void Backend::clearError() {
    if (!m_lastError.isEmpty()) {
        m_lastError.clear();
        emit errorChanged();
    }
}

void Backend::setVisualizerStyle(int style) {
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("visualizer")},
                                     {QStringLiteral("action"), QStringLiteral("set")},
                                     {QStringLiteral("style"), style}});
    if (res.value(QStringLiteral("ok")).toBool()) {
        const QJsonObject d = res.value(QStringLiteral("data")).toObject();
        m_visualizerStyle = d.value(QStringLiteral("style")).toInt(style);
        m_visualizerAutoCycle = d.value(QStringLiteral("auto")).toBool(m_visualizerAutoCycle);
        emit visualizerChanged();
    }
}

void Backend::cycleVisualizer(int delta) {
    const QString action = delta < 0 ? QStringLiteral("prev") : QStringLiteral("next");
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("visualizer")},
                                     {QStringLiteral("action"), action}});
    if (res.value(QStringLiteral("ok")).toBool()) {
        const QJsonObject d = res.value(QStringLiteral("data")).toObject();
        m_visualizerStyle = d.value(QStringLiteral("style")).toInt(m_visualizerStyle);
        m_visualizerAutoCycle = d.value(QStringLiteral("auto")).toBool(m_visualizerAutoCycle);
        emit visualizerChanged();
    }
}

void Backend::toggleVisualizerAutoCycle() {
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("visualizer")},
                                     {QStringLiteral("action"), QStringLiteral("auto")}});
    if (res.value(QStringLiteral("ok")).toBool()) {
        const QJsonObject d = res.value(QStringLiteral("data")).toObject();
        m_visualizerStyle = d.value(QStringLiteral("style")).toInt(m_visualizerStyle);
        m_visualizerAutoCycle = d.value(QStringLiteral("auto")).toBool(!m_visualizerAutoCycle);
        emit visualizerChanged();
    }
}

void Backend::setVisualizerActive(bool active) {
    if (m_visualizerActive == active)
        return;
    m_visualizerActive = active;
    updatePlaybackTimerInterval();
    if (!m_visualizerActive) {
        std::fill(m_spectrum.begin(), m_spectrum.end(), 0.0);
        m_levelLeft = 0.0;
        m_levelRight = 0.0;
        emit spectrumChanged();
    }
}

void Backend::updatePlaybackTimerInterval() {
    const int targetMs = m_visualizerActive ? 33 : 250;
    if (m_playbackTimer.interval() != targetMs)
        m_playbackTimer.setInterval(targetMs);
}

void Backend::connectService(const QString &service, const QVariantMap &params) {
    clearError();
    m_plexPollTimer.stop();
    QJsonObject cmd = QJsonObject::fromVariantMap(params);
    cmd.insert(QStringLiteral("op"), QStringLiteral("connect_service"));
    cmd.insert(QStringLiteral("service"), service);
    runAsync(cmd, [this, service](const QJsonObject &res) {
        if (res.value(QStringLiteral("ok")).toBool()) {
            m_activeService = service;
            m_activePlaylistId.clear();
            reloadServices();
            reloadPlaylists();
            reloadLibrary();
            refreshFromCore();
            emit serviceConnected(service);
        } else {
            const QString err = res.value(QStringLiteral("error")).toString();
            emit serviceConnectFailed(service, err.isEmpty() ? tr("Connection failed") : err);
        }
    });
}

void Backend::disconnectService(const QString &service) {
    const QJsonObject res = runSync({{QStringLiteral("op"), QStringLiteral("disconnect_service")},
                                     {QStringLiteral("service"), service}});
    if (res.value(QStringLiteral("ok")).toBool()) {
        reloadServices();
        reloadLibrary();
    }
}

void Backend::syncService(const QString &service) {
    runAsync({{QStringLiteral("op"), QStringLiteral("sync_service")}, {QStringLiteral("service"), service}},
             [this](const QJsonObject &res) {
                 if (res.value(QStringLiteral("ok")).toBool()) {
                     reloadServices();
                     reloadPlaylists();
                     reloadLibrary();
                     refreshFromCore();
                 }
             });
}

void Backend::startPlexPin() {
    m_plexAuthToken.clear();
    m_plexPinCode.clear();
    emit plexPinChanged();
    runAsync({{QStringLiteral("op"), QStringLiteral("plex_start_pin")}}, [this](const QJsonObject &res) {
        if (!res.value(QStringLiteral("ok")).toBool())
            return;
        const QJsonObject data = res.value(QStringLiteral("data")).toObject();
        m_plexPinId = static_cast<qint64>(data.value(QStringLiteral("pin_id")).toDouble());
        m_plexClientId = data.value(QStringLiteral("client_id")).toString();
        m_plexPinCode = data.value(QStringLiteral("code")).toString();
        m_plexAuthUrl = data.value(QStringLiteral("auth_url")).toString();
        emit plexPinChanged();
        if (!m_plexAuthUrl.isEmpty())
            QDesktopServices::openUrl(QUrl(m_plexAuthUrl));
        if (m_plexPinId > 0)
            m_plexPollTimer.start();
    });
}

void Backend::pollPlexPin() {
    if (m_plexPinId <= 0 || m_plexClientId.isEmpty()) {
        m_plexPollTimer.stop();
        return;
    }
    runAsync({{QStringLiteral("op"), QStringLiteral("plex_poll_pin")},
              {QStringLiteral("pin_id"), static_cast<double>(m_plexPinId)},
              {QStringLiteral("client_id"), m_plexClientId}},
             [this](const QJsonObject &res) {
                 if (!res.value(QStringLiteral("ok")).toBool())
                     return;
                 const QString token = res.value(QStringLiteral("data")).toObject().value(QStringLiteral("token")).toString();
                 if (!token.isEmpty()) {
                     m_plexPollTimer.stop();
                     m_plexAuthToken = token;
                     emit plexPinChanged();
                 }
             },
             false);
}

void Backend::fetchLyricsForCurrent() {
    if (m_currentTrackMap.isEmpty()) {
        m_lyricsLines.clear();
        m_lyricsTimestamps.clear();
        m_lyricsSynced = false;
        m_lyricsSource.clear();
        const bool idxChanged = (m_activeLyricsIndex != -1);
        m_activeLyricsIndex = -1;
        m_lyricsTrackId.clear();
        emit lyricsChanged();
        if (idxChanged)
            emit activeLyricsIndexChanged();
        return;
    }
    const QString wantedId = m_trackId;
    m_lyricsTrackId = wantedId;
    // Lyrics lookup is best-effort background metadata; never surface network timeouts as playback errors.
    runAsync({{QStringLiteral("op"), QStringLiteral("fetch_lyrics")},
              {QStringLiteral("track"), QJsonObject::fromVariantMap(m_currentTrackMap)}},
             [this, wantedId](const QJsonObject &res) {
                 if (wantedId != m_trackId)
                     return;
                 if (!res.value(QStringLiteral("ok")).toBool()) {
                     m_lyricsLines.clear();
                     m_lyricsTimestamps.clear();
                     m_lyricsSynced = false;
                     m_lyricsSource.clear();
                     const bool idxChanged = (m_activeLyricsIndex != -1);
                     m_activeLyricsIndex = -1;
                     emit lyricsChanged();
                     if (idxChanged)
                         emit activeLyricsIndexChanged();
                     return;
                 }
                 const QJsonObject data = res.value(QStringLiteral("data")).toObject();
                 m_lyricsSynced = data.value(QStringLiteral("synced")).toBool();
                 m_lyricsSource = data.value(QStringLiteral("source")).toString();
                 m_lyricsLines = data.value(QStringLiteral("lines")).toArray().toVariantList();
                 m_lyricsTimestamps.clear();
                 m_lyricsTimestamps.reserve(m_lyricsLines.size());
                 for (const QVariant &v : m_lyricsLines) {
                     const QVariantMap row = v.toMap();
                     m_lyricsTimestamps.append(
                         row.contains(QStringLiteral("time_ms"))
                             ? row.value(QStringLiteral("time_ms")).toLongLong()
                             : std::numeric_limits<qint64>::max());
                 }
                 m_activeLyricsIndex = -1;
                 updateActiveLyricsLine();
                 emit lyricsChanged();
             },
             false);
}

void Backend::updateActiveLyricsLine() {
    int best = -1;
    if (m_lyricsSynced && !m_lyricsTimestamps.isEmpty()) {
        for (int i = 0; i < m_lyricsTimestamps.size(); ++i) {
            if (m_lyricsTimestamps[i] <= m_positionMs)
                best = i;
            else
                break;
        }
    }
    if (best != m_activeLyricsIndex) {
        m_activeLyricsIndex = best;
        emit activeLyricsIndexChanged();
    }
}

QString Backend::formatDuration(qint64 ms) const {
    if (ms <= 0)
        return QStringLiteral("0:00");
    const qint64 totalSecs = ms / 1000;
    const qint64 mins = totalSecs / 60;
    const qint64 secs = totalSecs % 60;
    return QStringLiteral("%1:%2").arg(mins).arg(secs, 2, 10, QChar('0'));
}
