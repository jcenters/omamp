#pragma once

#include <QJsonObject>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QThreadPool>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>
#include <memory>

#include "portalfilepicker.h"

struct OmampCore;

// Thin Qt bridge over the Rust omamp-core static library.
// All audio playback, DSP/EQ, SQLite persistence, service APIs, and IPC live in Rust.
class Backend : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool playing READ playing NOTIFY playbackChanged)
    Q_PROPERTY(bool hasTrack READ hasTrack NOTIFY playbackChanged)
    Q_PROPERTY(QString trackId READ trackId NOTIFY playbackChanged)
    Q_PROPERTY(QString trackTitle READ trackTitle NOTIFY playbackChanged)
    Q_PROPERTY(QString trackArtist READ trackArtist NOTIFY playbackChanged)
    Q_PROPERTY(QString trackAlbum READ trackAlbum NOTIFY playbackChanged)
    Q_PROPERTY(QString trackService READ trackService NOTIFY playbackChanged)
    Q_PROPERTY(QString trackArtUrl READ trackArtUrl NOTIFY playbackChanged)
    Q_PROPERTY(QString trackFormat READ trackFormat NOTIFY playbackChanged)
    Q_PROPERTY(int trackBitrate READ trackBitrate NOTIFY playbackChanged)
    Q_PROPERTY(qint64 positionMs READ positionMs NOTIFY positionChanged)
    Q_PROPERTY(QString formattedPosition READ formattedPosition NOTIFY positionSecChanged)
    Q_PROPERTY(qint64 durationMs READ durationMs NOTIFY playbackChanged)
    Q_PROPERTY(QString formattedDuration READ formattedDuration NOTIFY playbackChanged)
    Q_PROPERTY(double volume READ volume NOTIFY playbackChanged)
    Q_PROPERTY(bool muted READ muted NOTIFY playbackChanged)
    Q_PROPERTY(double balance READ balance NOTIFY playbackChanged)
    Q_PROPERTY(bool shuffle READ shuffle NOTIFY playbackChanged)
    Q_PROPERTY(QString repeatMode READ repeatMode NOTIFY playbackChanged)
    Q_PROPERTY(QVariantList spectrum READ spectrum NOTIFY spectrumChanged)
    Q_PROPERTY(double levelLeft READ levelLeft NOTIFY spectrumChanged)
    Q_PROPERTY(double levelRight READ levelRight NOTIFY spectrumChanged)
    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY statusChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY errorChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)

    Q_PROPERTY(QString activeService READ activeService NOTIFY libraryChanged)
    Q_PROPERTY(QString activePlaylistId READ activePlaylistId NOTIFY libraryChanged)
    Q_PROPERTY(QString searchQuery READ searchQuery NOTIFY libraryChanged)
    Q_PROPERTY(QVariantList tracks READ tracks NOTIFY libraryChanged)
    Q_PROPERTY(QVariantList searchArtists READ searchArtists NOTIFY libraryChanged)
    Q_PROPERTY(QVariantList searchAlbums READ searchAlbums NOTIFY libraryChanged)
    Q_PROPERTY(QVariantList searchPlaylists READ searchPlaylists NOTIFY libraryChanged)
    Q_PROPERTY(bool remoteSearching READ remoteSearching NOTIFY searchStateChanged)
    Q_PROPERTY(bool remoteSearchCompleted READ remoteSearchCompleted NOTIFY searchStateChanged)
    Q_PROPERTY(bool canRemoteSearch READ canRemoteSearch NOTIFY searchStateChanged)
    Q_PROPERTY(QString browseKind READ browseKind NOTIFY libraryChanged)
    Q_PROPERTY(QString browseTitle READ browseTitle NOTIFY libraryChanged)
    Q_PROPERTY(QString browseSubtitle READ browseSubtitle NOTIFY libraryChanged)
    Q_PROPERTY(QString browseArtUrl READ browseArtUrl NOTIFY libraryChanged)
    Q_PROPERTY(QVariantList browseAlbums READ browseAlbums NOTIFY libraryChanged)
    Q_PROPERTY(QVariantList queue READ queue NOTIFY queueChanged)
    Q_PROPERTY(int queueIndex READ queueIndex NOTIFY queueChanged)
    Q_PROPERTY(QVariantList playlists READ playlists NOTIFY playlistsChanged)
    Q_PROPERTY(QVariantList services READ services NOTIFY servicesChanged)
    Q_PROPERTY(QStringList localFolders READ localFolders NOTIFY servicesChanged)

    Q_PROPERTY(bool eqEnabled READ eqEnabled NOTIFY eqChanged)
    Q_PROPERTY(double eqPreamp READ eqPreamp NOTIFY eqChanged)
    Q_PROPERTY(QVariantList eqBands READ eqBands NOTIFY eqChanged)
    Q_PROPERTY(QString eqPreset READ eqPreset NOTIFY eqChanged)

    Q_PROPERTY(QVariantList lyricsLines READ lyricsLines NOTIFY lyricsChanged)
    Q_PROPERTY(bool lyricsSynced READ lyricsSynced NOTIFY lyricsChanged)
    Q_PROPERTY(QString lyricsSource READ lyricsSource NOTIFY lyricsChanged)
    Q_PROPERTY(int activeLyricsIndex READ activeLyricsIndex NOTIFY activeLyricsIndexChanged)

    Q_PROPERTY(QString plexPinCode READ plexPinCode NOTIFY plexPinChanged)
    Q_PROPERTY(QString plexAuthToken READ plexAuthToken NOTIFY plexPinChanged)
    Q_PROPERTY(QString plexAuthUrl READ plexAuthUrl NOTIFY plexPinChanged)

    Q_PROPERTY(int visualizerStyle READ visualizerStyle NOTIFY visualizerChanged)
    Q_PROPERTY(bool visualizerAutoCycle READ visualizerAutoCycle NOTIFY visualizerChanged)

public:
    explicit Backend(const QString &dbPath = {}, bool enableAudio = true, bool enableIpc = true,
                     QObject *parent = nullptr);
    ~Backend() override;

    bool playing() const { return m_playing; }
    bool hasTrack() const { return !m_trackId.isEmpty(); }
    QString trackId() const { return m_trackId; }
    QString trackTitle() const { return m_trackTitle; }
    QString trackArtist() const { return m_trackArtist; }
    QString trackAlbum() const { return m_trackAlbum; }
    QString trackService() const { return m_trackService; }
    QString trackArtUrl() const { return m_trackArtUrl; }
    QString trackFormat() const { return m_trackFormat; }
    int trackBitrate() const { return m_trackBitrate; }
    qint64 positionMs() const { return m_positionMs; }
    QString formattedPosition() const { return formatDuration(m_positionMs); }
    qint64 durationMs() const { return m_durationMs; }
    QString formattedDuration() const { return formatDuration(m_durationMs); }
    double volume() const { return m_volume; }
    bool muted() const { return m_muted; }
    double balance() const { return m_balance; }
    bool shuffle() const { return m_shuffle; }
    QString repeatMode() const { return m_repeatMode; }
    QVariantList spectrum() const { return m_spectrum; }
    double levelLeft() const { return m_levelLeft; }
    double levelRight() const { return m_levelRight; }
    QString statusMessage() const { return m_statusMessage; }
    QString lastError() const { return m_lastError; }
    bool busy() const { return m_busyCount > 0; }

    QString activeService() const { return m_activeService; }
    QString activePlaylistId() const { return m_activePlaylistId; }
    QString searchQuery() const { return m_searchQuery; }
    QVariantList tracks() const { return m_tracks; }
    QVariantList searchArtists() const { return m_searchArtists; }
    QVariantList searchAlbums() const { return m_searchAlbums; }
    QVariantList searchPlaylists() const { return m_searchPlaylists; }
    bool remoteSearching() const { return m_remoteSearching; }
    bool remoteSearchCompleted() const { return m_remoteSearchCompleted; }
    bool canRemoteSearch() const { return !remoteSearchTarget().isEmpty(); }
    QString browseKind() const { return m_browseKind; }
    QString browseTitle() const { return m_browseTitle; }
    QString browseSubtitle() const { return m_browseSubtitle; }
    QString browseArtUrl() const { return m_browseArtUrl; }
    QVariantList browseAlbums() const { return m_browseAlbums; }
    QVariantList queue() const { return m_queue; }
    int queueIndex() const { return m_queueIndex; }
    QVariantList playlists() const { return m_playlists; }
    QVariantList services() const { return m_services; }
    QStringList localFolders() const { return m_localFolders; }

    bool eqEnabled() const { return m_eqEnabled; }
    double eqPreamp() const { return m_eqPreamp; }
    QVariantList eqBands() const { return m_eqBands; }
    QString eqPreset() const { return m_eqPreset; }

    QVariantList lyricsLines() const { return m_lyricsLines; }
    bool lyricsSynced() const { return m_lyricsSynced; }
    QString lyricsSource() const { return m_lyricsSource; }
    int activeLyricsIndex() const { return m_activeLyricsIndex; }

    QString plexPinCode() const { return m_plexPinCode; }
    QString plexAuthToken() const { return m_plexAuthToken; }
    QString plexAuthUrl() const { return m_plexAuthUrl; }

    int visualizerStyle() const { return m_visualizerStyle; }
    bool visualizerAutoCycle() const { return m_visualizerAutoCycle; }

    // Playback actions
    Q_INVOKABLE void togglePlay();
    Q_INVOKABLE void play();
    Q_INVOKABLE void pause();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void nextTrack();
    Q_INVOKABLE void prevTrack();
    Q_INVOKABLE void seekMs(qint64 ms);
    Q_INVOKABLE void seekRelativeMs(qint64 deltaMs);
    Q_INVOKABLE void prefetchTrack(const QVariantMap &track);
    Q_INVOKABLE void cycleEqPreset(int delta);
    Q_INVOKABLE void setVolume(double value);
    Q_INVOKABLE void adjustVolume(double delta);
    Q_INVOKABLE void toggleMute();
    Q_INVOKABLE void setBalance(double value);
    Q_INVOKABLE void toggleShuffle();
    Q_INVOKABLE void cycleRepeat();
    void openLocalFile(const QString &path);
    void seekTrackMs(const QString &id, qint64 ms);
    void setShuffle(bool enabled);
    void setRepeatMode(const QString &mode);

    // Queue & library actions
    Q_INVOKABLE void playTrackIndex(int index);
    Q_INVOKABLE void playQueueIndex(int index);
    Q_INVOKABLE void enqueueTrack(const QVariantMap &track);
    Q_INVOKABLE void removeQueueIndex(int index);
    Q_INVOKABLE void clearQueue();
    Q_INVOKABLE void selectService(const QString &service);
    Q_INVOKABLE void setSearchQuery(const QString &query);
    Q_INVOKABLE void runRemoteSearch();
    Q_INVOKABLE void openRemoteBrowse(const QString &kind, const QString &browseId,
                                      const QString &title = {}, const QString &artUrl = {},
                                      const QString &service = {});
    Q_INVOKABLE void backToSearchResults();

    // Mixed playlists
    Q_INVOKABLE void createPlaylist(const QString &name);
    Q_INVOKABLE void createPlaylistAndAddTrack(const QString &name, const QVariantMap &track);
    Q_INVOKABLE void renamePlaylist(const QString &id, const QString &name);
    Q_INVOKABLE void deletePlaylist(const QString &id);
    Q_INVOKABLE void openPlaylist(const QString &id);
    Q_INVOKABLE void addTrackToPlaylist(const QString &playlistId, const QVariantMap &track);
    Q_INVOKABLE void removeTrackFromPlaylist(const QString &playlistId, int position);

    // Equalizer
    Q_INVOKABLE void setEqEnabled(bool enabled);
    Q_INVOKABLE void setEqPreamp(double db);
    Q_INVOKABLE void setEqBand(int band, double db);
    Q_INVOKABLE void applyEqPreset(const QString &preset);

    // Services & local folders
    Q_INVOKABLE void chooseLocalFolder();
    Q_INVOKABLE void addLocalFolder(const QString &path);
    Q_INVOKABLE void removeLocalFolder(const QString &path);
    Q_INVOKABLE void rescanLocal();
    Q_INVOKABLE void connectService(const QString &service, const QVariantMap &params);
    Q_INVOKABLE void disconnectService(const QString &service);
    Q_INVOKABLE void syncService(const QString &service);
    Q_INVOKABLE void startPlexPin();
    Q_INVOKABLE void pollPlexPin();
    Q_INVOKABLE void fetchLyricsForCurrent();
    Q_INVOKABLE void clearError();

    // Visualizer control (synced across UI, CLI, IPC, and Omarchy bar plugin)
    Q_INVOKABLE void setVisualizerStyle(int style);
    Q_INVOKABLE void cycleVisualizer(int delta = 1);
    Q_INVOKABLE void toggleVisualizerAutoCycle();
    Q_INVOKABLE void setVisualizerActive(bool active);

    // Helper for QML time display
    Q_INVOKABLE QString formatDuration(qint64 ms) const;

public slots:
    void refreshFromCore();

signals:
    void playbackChanged();
    void positionChanged();
    void positionSecChanged();
    void spectrumChanged();
    void activeLyricsIndexChanged();
    void statusChanged();
    void errorChanged();
    void busyChanged();
    void serviceConnected(const QString &service);
    void serviceConnectFailed(const QString &service, const QString &error);
    void libraryChanged();
    void searchStateChanged();
    void queueChanged();
    void playlistsChanged();
    void servicesChanged();
    void eqChanged();
    void lyricsChanged();
    void plexPinChanged();
    void visualizerChanged();
    void raiseWindowRequested();

private:
    struct CoreHolder {
        OmampCore *raw = nullptr;
        ~CoreHolder();
    };

    QJsonObject runSync(const QJsonObject &cmd);
    void runAsync(const QJsonObject &cmd, std::function<void(const QJsonObject &)> onDone,
                  bool surfaceErrors = true, QThreadPool *pool = nullptr);
    void playbackSetting(const QJsonObject &cmd);
    void playback(const QJsonObject &cmd, bool queueChanged = false);
    void applySnapshot(const QJsonObject &snap);
    void reloadLibrary();
    void reloadPlaylists();
    void reloadServices();
    void reloadQueue();
    QString remoteSearchTarget() const;
    void runRemoteSearchInternal(bool silentErrors);
    void updatePlaybackTimerInterval();
    void updateActiveLyricsLine();
    void pushEq();
    void setBusy(int delta);
    static void onIpcNotify(void *ctx);

    std::shared_ptr<CoreHolder> m_core;
    QThreadPool m_workers;
    QThreadPool m_transport;
    int m_pendingTransport = 0;
    PortalFilePicker m_picker;
    QTimer m_playbackTimer;
    QTimer m_plexPollTimer;
    QTimer m_searchDebounceTimer;

    bool m_playing = false;
    QString m_trackId;
    QString m_trackTitle;
    QString m_trackArtist;
    QString m_trackAlbum;
    QString m_trackService;
    QString m_trackArtUrl;
    QString m_trackFormat;
    int m_trackBitrate = 0;
    QVariantMap m_currentTrackMap;
    qint64 m_positionMs = 0;
    qint64 m_durationMs = 0;
    double m_volume = 0.85;
    bool m_muted = false;
    double m_balance = 0.0;
    bool m_shuffle = false;
    QString m_repeatMode = QStringLiteral("off");
    QVariantList m_spectrum;
    double m_levelLeft = 0.0;
    double m_levelRight = 0.0;
    QString m_statusMessage;
    QString m_lastError;
    int m_busyCount = 0;

    QString m_activeService = QStringLiteral("all");
    QString m_activePlaylistId;
    QString m_searchQuery;
    QVariantList m_tracks;
    QVariantList m_savedSearchTracks;
    QVariantList m_searchArtists;
    QVariantList m_searchAlbums;
    QVariantList m_searchPlaylists;
    quint64 m_searchGeneration = 0;
    bool m_remoteSearching = false;
    bool m_remoteSearchCompleted = false;
    QString m_browseKind;
    QString m_browseTitle;
    QString m_browseSubtitle;
    QString m_browseArtUrl;
    QVariantList m_browseAlbums;
    QVariantList m_queue;
    int m_queueIndex = -1;
    QVariantList m_playlists;
    QVariantList m_services;
    QStringList m_localFolders;

    bool m_eqEnabled = true;
    double m_eqPreamp = 0.0;
    QVariantList m_eqBands;
    QString m_eqPreset = QStringLiteral("Flat");

    QVariantList m_lyricsLines;
    QVector<qint64> m_lyricsTimestamps;
    bool m_lyricsSynced = false;
    QString m_lyricsSource;
    int m_activeLyricsIndex = -1;
    QString m_lyricsTrackId;

    qint64 m_lastEmittedPosMs = -1;
    qint64 m_lastEmittedPosSec = -1;
    bool m_visualizerActive = false;

    qint64 m_plexPinId = 0;
    QString m_plexClientId;
    QString m_plexPinCode;
    QString m_plexAuthToken;
    QString m_plexAuthUrl;

    int m_visualizerStyle = 0;
    bool m_visualizerAutoCycle = false;
};
