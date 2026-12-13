#pragma once

#include <QColor>
#include <QElapsedTimer>
#include <QImage>
#include <QQuickItem>
#include <QString>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <array>
#include <atomic>
#include <vector>

// High-performance GPU scene-graph unified LED dot-matrix display.
// Renders the entire idle screen (5x7 scrolling track marquee, live stereo VU rail,
// 8 music-reactive dot-matrix visualizers, progress rail, and 3x5 LED telemetry footer)
// OR a compact embedded dot-matrix visualizer on ONE physical dot grid in 2 GPU draw calls.
class DotMatrixDisplay : public QQuickItem {
    Q_OBJECT

    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    Q_PROPERTY(bool compact READ compact WRITE setCompact NOTIFY compactChanged)
    Q_PROPERTY(int styleIndex READ styleIndex WRITE setStyleIndex NOTIFY styleIndexChanged)
    Q_PROPERTY(bool playing READ playing WRITE setPlaying NOTIFY playingChanged)
    Q_PROPERTY(QString marqueeText READ marqueeText WRITE setMarqueeText NOTIFY marqueeTextChanged)
    Q_PROPERTY(QString timeText READ timeText WRITE setTimeText NOTIFY timeTextChanged)
    Q_PROPERTY(double progress READ progress WRITE setProgress NOTIFY progressChanged)
    Q_PROPERTY(QVariantList spectrum READ spectrum WRITE setSpectrum NOTIFY spectrumChanged)
    Q_PROPERTY(double levelLeft READ levelLeft WRITE setLevelLeft NOTIFY levelsChanged)
    Q_PROPERTY(double levelRight READ levelRight WRITE setLevelRight NOTIFY levelsChanged)

    Q_PROPERTY(QColor backgroundColor READ backgroundColor WRITE setBackgroundColor NOTIFY themeChanged)
    Q_PROPERTY(QColor unlitColor READ unlitColor WRITE setUnlitColor NOTIFY themeChanged)
    Q_PROPERTY(QColor accentColor READ accentColor WRITE setAccentColor NOTIFY themeChanged)
    Q_PROPERTY(QColor foregroundColor READ foregroundColor WRITE setForegroundColor NOTIFY themeChanged)
    Q_PROPERTY(QVariantMap themeColors READ themeColors WRITE setThemeColors NOTIFY themeChanged)
    Q_PROPERTY(bool lightTheme READ lightTheme WRITE setLightTheme NOTIFY themeChanged)

public:
    static constexpr int ModeCount = 8;

    explicit DotMatrixDisplay(QQuickItem *parent = nullptr);
    ~DotMatrixDisplay() override;

    static void registerQmlType();
    Q_INVOKABLE static QString modeName(int index);
    Q_INVOKABLE static int modeCount() { return ModeCount; }

    bool active() const { return m_active; }
    void setActive(bool v);

    bool compact() const { return m_compact; }
    void setCompact(bool v);

    int styleIndex() const { return m_styleIndex; }
    void setStyleIndex(int v);

    bool playing() const { return m_playing; }
    void setPlaying(bool v);

    QString marqueeText() const { return m_marqueeText; }
    void setMarqueeText(const QString &v);

    QString timeText() const { return m_timeText; }
    void setTimeText(const QString &v);

    double progress() const { return m_progress; }
    void setProgress(double v);

    QVariantList spectrum() const { return m_spectrumList; }
    void setSpectrum(const QVariantList &v);

    double levelLeft() const { return m_levelLeft; }
    void setLevelLeft(double v);

    double levelRight() const { return m_levelRight; }
    void setLevelRight(double v);

    QColor backgroundColor() const { return m_bgColor; }
    void setBackgroundColor(const QColor &c);

    QColor unlitColor() const { return m_unlitColor; }
    void setUnlitColor(const QColor &c);

    QColor accentColor() const { return m_accentColor; }
    void setAccentColor(const QColor &c);

    QColor foregroundColor() const { return m_fgColor; }
    void setForegroundColor(const QColor &c);

    QVariantMap themeColors() const { return m_paletteMap; }
    void setThemeColors(const QVariantMap &p);

    bool lightTheme() const { return m_lightTheme; }
    void setLightTheme(bool v);

signals:
    void activeChanged();
    void compactChanged();
    void styleIndexChanged();
    void playingChanged();
    void marqueeTextChanged();
    void timeTextChanged();
    void progressChanged();
    void spectrumChanged();
    void levelsChanged();
    void themeChanged();

protected:
    void geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) override;
    void itemChange(ItemChange change, const ItemChangeData &value) override;
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) override;

private:
    struct RGB {
        float r = 1.0f;
        float g = 1.0f;
        float b = 1.0f;
    };

    struct Cell {
        float r = 0.0f;
        float g = 0.0f;
        float b = 0.0f;
        float intensity = 0.0f;
    };

    struct Span {
        int start = 0;
        int end = -1;
    };

    struct Shockwave {
        float radius = 0.0f;
        float speed = 0.0f;
        float life = 0.0f;
        float colorT = 0.5f;
    };

    struct Star {
        float x = 0.0f;
        float y = 0.0f;
        float z = 1.0f;
        float prevX = 0.0f;
        float prevY = 0.0f;
        float colorT = 0.5f;
        int band = 0;
    };

    struct Particle {
        float x = 0.0f;
        float y = 0.0f;
        float vx = 0.0f;
        float vy = 0.0f;
        float life = 0.0f;
        float maxLife = 1.0f;
        float colorT = 0.5f;
    };

    struct RainDrop {
        float y = 0.0f;
        float speed = 12.0f;
        float length = 10.0f;
        float phase = 0.0f;
    };

    void updateTimerState();
    void rebuildGridDimensions();
    void rebuildPalette();
    void rebuildStampMasks();
    void rebuildBackgroundImage();
    void renderFrameImage();
    void seedVisualizers();
    void stepSimulation(float dt);

    RGB samplePalette(float t) const;
    void clearStage(float persistenceDecay);
    void plotDot(int col, int row, const RGB &color, float intensity, bool maxBlend = true);
    void plotSoftDot(float col, float row, const RGB &color, float intensity);
    void drawLine(float x0, float y0, float x1, float y1, const RGB &color, float intensity);

    // Unified HUD regions on the same physical dot grid
    void renderMarquee(int topRow, int rows);
    void renderStereoVuRail(int row);
    void renderProgressRail(int row);
    void renderFooter(int topRow);
    void drawMiniText3x5(int startCol, int startRow, const QString &text, const RGB &color, float intensity);
    void drawPlayPauseIcon3x5(int startCol, int startRow, const RGB &color, float intensity);

    // 8 music-reactive dot-matrix visualizers
    void renderSpectrum(int y0, int h, float dt);
    void renderReactor(int y0, int h, float dt);
    void renderTerrain(int y0, int h, float dt);
    void renderPlasma(int y0, int h, float dt);
    void renderGalaxy(int y0, int h, float dt);
    void renderWaveform(int y0, int h, float dt);
    void renderSparks(int y0, int h, float dt);
    void renderCascade(int y0, int h, float dt);

    float randFloat();

    QTimer m_timer;
    QElapsedTimer m_clock;
    uint32_t m_rng = 0x5EED1234u;

    bool m_active = false;
    bool m_compact = false;
    int m_styleIndex = 0;
    bool m_playing = false;
    QString m_marqueeText = QStringLiteral("OMAMP");
    QString m_normalizedMarquee = QStringLiteral("OMAMP   •   ");
    QString m_timeText = QStringLiteral("00:00 / 00:00");
    double m_progress = 0.0;
    QVariantList m_spectrumList;
    std::array<float, 32> m_targetSpectrum{};
    std::array<float, 32> m_smoothSpectrum{};
    std::array<float, 32> m_prevSpectrum{};
    std::array<float, 32> m_peakHold{};
    std::array<float, 32> m_peakVel{};
    double m_levelLeft = 0.0;
    double m_levelRight = 0.0;
    float m_smoothLeft = 0.0f;
    float m_smoothRight = 0.0f;
    float m_vuPeakLeft = 0.0f;
    float m_vuPeakRight = 0.0f;

    // Musical feature extraction
    float m_time = 0.0f;
    float m_marqueeColOffset = 0.0f;
    float m_modeFlash = 0.0f;
    float m_demoMix = 1.0f;
    float m_bass = 0.0f;
    float m_mid = 0.0f;
    float m_treble = 0.0f;
    float m_avgBass = 0.12f;
    float m_avgSnare = 0.10f;
    float m_beatPulse = 0.0f;
    float m_snarePulse = 0.0f;
    float m_beatCooldown = 0.0f;
    float m_sonarY = -10.0f;

    // Theme & palette
    QColor m_bgColor = QColor(QStringLiteral("#101218"));
    QColor m_unlitColor = QColor(QStringLiteral("#2a2f3a"));
    QColor m_accentColor = QColor(QStringLiteral("#ffd60a"));
    QColor m_fgColor = QColor(QStringLiteral("#eaeef4"));
    QVariantMap m_paletteMap;
    bool m_lightTheme = false;
    std::array<RGB, 5> m_ramp{};
    RGB m_accentRgb{};
    RGB m_fgRgb{};
    RGB m_unlitRgb{};

    // Physical dot matrix grid & precomputed LED stamp buffers
    float m_pitch = 10.0f;
    float m_renderPitch = 7.0f;
    int m_cols = 0;
    int m_rows = 0;
    float m_offsetX = 0.0f;
    float m_offsetY = 0.0f;
    int m_imgW = 0;
    int m_imgH = 0;
    float m_renderOffsetX = 0.0f;
    float m_renderOffsetY = 0.0f;
    bool m_bgDirty = true;
    bool m_frameDirty = true;
    std::atomic<bool> m_framePending{false};
    int m_missedFrames = 0;
    std::vector<Cell> m_cells;
    std::vector<int> m_colCenterX;
    std::vector<int> m_rowCenterY;

    int m_stampR = 0;
    int m_stampSize = 0;
    std::vector<uint8_t> m_haloMask;
    std::vector<uint8_t> m_coreMask;
    std::vector<uint8_t> m_hotMask;
    std::vector<Span> m_haloSpans;
    std::vector<Span> m_coreSpans;
    QImage m_bgImage;
    QImage m_frameImage;

    // Persistent visualizer simulation state
    std::array<Shockwave, 6> m_shockwaves{};
    int m_nextShockwave = 0;

    static constexpr int TerrainDepth = 26;
    std::array<std::array<float, 32>, TerrainDepth> m_terrainHistory{};
    int m_terrainHead = 0;
    float m_terrainAccum = 0.0f;

    std::vector<Star> m_stars;
    std::vector<Particle> m_particles;
    std::vector<RainDrop> m_rain;
};
