#pragma once

#include <QElapsedTimer>
#include <QImage>
#include <QQuickItem>
#include <QString>
#include <QTimer>
#include <QVariantList>
#include <array>
#include <cstdint>
#include <vector>

// Native GPU interactive light-synth visualizer ("Balam", the Mayan name for Jaguar).
// Renders a 384x240 16-bit chroma-intensity framebuffer across 10 banks x 9 effects
// (Banks 1-9 plus Secret Bank 10), with 5 phosphor-blur Digital Video Feedback modes,
// LFO oscillator modulation, beat-transient triggers, rotational spiral symmetry,
// 3D wireframes/grids, plasma, particles, Lissajous waves, arcs, and gamepad ADSR/XY.
class BalamDisplay : public QQuickItem {
    Q_OBJECT

    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    Q_PROPERTY(bool compact READ compact WRITE setCompact NOTIFY compactChanged)
    Q_PROPERTY(bool playing READ playing WRITE setPlaying NOTIFY playingChanged)
    Q_PROPERTY(QVariantList spectrum READ spectrum WRITE setSpectrum NOTIFY spectrumChanged)
    Q_PROPERTY(double levelLeft READ levelLeft WRITE setLevelLeft NOTIFY levelsChanged)
    Q_PROPERTY(double levelRight READ levelRight WRITE setLevelRight NOTIFY levelsChanged)

    Q_PROPERTY(int bank READ bank WRITE setBank NOTIFY presetChanged)
    Q_PROPERTY(int effect READ effect WRITE setEffect NOTIFY presetChanged)
    Q_PROPERTY(QString presetCode READ presetCode NOTIFY presetChanged)
    Q_PROPERTY(QString presetSummary READ presetSummary NOTIFY presetChanged)
    Q_PROPERTY(QString symmetryLabel READ symmetryLabel NOTIFY symmetryChanged)
    Q_PROPERTY(bool frozen READ frozen WRITE setFrozen NOTIFY frozenChanged)

    // Real-time controller inputs (bound from GamepadController + keyboard overrides).
    Q_PROPERTY(double padX READ padX WRITE setPadX NOTIFY controlsChanged)
    Q_PROPERTY(double padY READ padY WRITE setPadY NOTIFY controlsChanged)
    Q_PROPERTY(double rightX READ rightX WRITE setRightX NOTIFY controlsChanged)
    Q_PROPERTY(double rightY READ rightY WRITE setRightY NOTIFY controlsChanged)
    Q_PROPERTY(bool buttonA READ buttonA WRITE setButtonA NOTIFY controlsChanged)
    Q_PROPERTY(bool buttonB READ buttonB WRITE setButtonB NOTIFY controlsChanged)
    Q_PROPERTY(bool buttonC READ buttonC WRITE setButtonC NOTIFY controlsChanged)

public:
    static constexpr int kWidth = 384;
    static constexpr int kHeight = 240;

    explicit BalamDisplay(QQuickItem *parent = nullptr);
    ~BalamDisplay() override;

    static void registerQmlType();
    static uint32_t chromaToRgba(uint16_t ci);

    bool active() const { return m_active; }
    void setActive(bool v);

    bool compact() const { return m_compact; }
    void setCompact(bool v);

    bool playing() const { return m_playing; }
    void setPlaying(bool v);

    QVariantList spectrum() const { return m_spectrumList; }
    void setSpectrum(const QVariantList &v);

    double levelLeft() const { return m_levelLeft; }
    void setLevelLeft(double v);

    double levelRight() const { return m_levelRight; }
    void setLevelRight(double v);

    int bank() const { return m_bank; }
    void setBank(int b);

    int effect() const { return m_effect; }
    void setEffect(int e);

    QString presetCode() const;
    QString presetSummary() const;
    QString symmetryLabel() const;

    bool frozen() const { return m_frozen; }
    void setFrozen(bool v);

    double padX() const { return m_padX; }
    void setPadX(double v);
    double padY() const { return m_padY; }
    void setPadY(double v);
    double rightX() const { return m_rightX; }
    void setRightX(double v);
    double rightY() const { return m_rightY; }
    void setRightY(double v);
    bool buttonA() const { return m_buttonA; }
    void setButtonA(bool v);
    bool buttonB() const { return m_buttonB; }
    void setButtonB(bool v);
    bool buttonC() const { return m_buttonC; }
    void setButtonC(bool v);

    Q_INVOKABLE void nextEffect();
    Q_INVOKABLE void prevEffect();
    Q_INVOKABLE void nextBank();
    Q_INVOKABLE void prevBank();
    Q_INVOKABLE void randomEffect();
    Q_INVOKABLE void cycleSymmetry();
    Q_INVOKABLE void toggleFreeze();
    Q_INVOKABLE void resetOverrides();

    // Deterministic single-step renderer exposed for unit tests.
    void stepFrame(float dt);
    const QImage &frameImage() const { return m_image; }

signals:
    void activeChanged();
    void compactChanged();
    void playingChanged();
    void spectrumChanged();
    void levelsChanged();
    void presetChanged();
    void symmetryChanged();
    void frozenChanged();
    void controlsChanged();

protected:
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *data) override;

private:
    struct Star {
        float x = 0.0f;
        float y = 0.0f;
        float z = 1.0f;
        uint8_t chroma = 0x88;
    };

    struct Particle {
        float x = 0.0f;
        float y = 0.0f;
        float vx = 0.0f;
        float vy = 0.0f;
        float life = 0.0f;
        uint8_t chroma = 0x88;
    };

    void updateTimerState();
    void onTick();
    void resetSceneBuffers();
    void initStarsAndParticles();

    void plotPixel(int x, int y, uint8_t chroma, uint8_t intensity);
    void plotSymmetric(float x, float y, uint8_t chroma, uint8_t intensity,
                       int symMode, int rotOrder, int pixRadius, bool spiralScale = false);
    void drawLine(float x0, float y0, float x1, float y1, uint8_t chroma, uint8_t intensity,
                  int symMode, int rotOrder, bool spiralScale = false);

    void renderFeedback(int subIdx, float dt, float bass, float mid, float energy);
    void renderRing(int subIdx, float bass, float mid, float high, float energy);
    void renderStarfield(int subIdx, float dt, float bass, float energy);
    void renderSpectrum(int subIdx, float energy);
    void renderPlasma(int subIdx, float mid, float high, float energy);
    void renderParticles(int subIdx, float dt, float bass, float energy);
    void renderPolygon3D(int subIdx, float bass, float mid, float energy);
    void renderWaveSurface(int subIdx, float bass, float mid, float energy);
    void renderEmblem(int subIdx, float bass, float energy);
    void renderSpiralWeb(int subIdx, float bass, float mid, float energy);
    void renderGrid3D(int subIdx, float bass, float mid, float energy);
    void renderArcs(int subIdx, float bass, float high, float energy);

    void convertToRgba();
    int effectiveSymmetry(int presetSym, int presetOrder, int &outOrder) const;

    bool m_active = false;
    bool m_compact = false;
    bool m_playing = false;
    bool m_frozen = false;

    int m_bank = 1;    // 1..10 (10 = Secret Balam bank)
    int m_effect = 1;  // 1..9
    int m_symmetryOverride = -1; // -1=preset, 0=off, 1=H, 2=V, 3=Quad, 4..12=Rotational

    QVariantList m_spectrumList;
    std::array<float, 32> m_spectrum{};
    std::array<float, 32> m_smoothSpec{};
    double m_levelLeft = 0.0;
    double m_levelRight = 0.0;

    // Beat transient detector (drives VLM-style _mtrig bursts)
    float m_prevBass = 0.0f;
    float m_beatEnv = 0.0f;

    // Raw controller inputs
    double m_padX = 0.0;
    double m_padY = 0.0;
    double m_rightX = 0.0;
    double m_rightY = 0.0;
    bool m_buttonA = false;
    bool m_buttonB = false;
    bool m_buttonC = false;

    // Inertial XY steering & A/B/C ADSR envelopes
    float m_px = 0.0f;
    float m_py = 0.0f;
    float m_vx = 0.0f;
    float m_vy = 0.0f;
    float m_adsrA = 0.0f;
    float m_adsrB = 0.0f;
    float m_adsrC = 0.0f;
    float m_zoomBias = 0.0f;
    float m_rotBias = 0.0f;

    float m_time = 0.0f;
    uint32_t m_rngState = 0x5EED1995u;
    bool m_textureDirty = true;

    std::vector<uint16_t> m_fbFront;
    std::vector<uint16_t> m_fbBack;
    QImage m_image;

    std::array<Star, 96> m_stars{};
    std::array<Particle, 96> m_particles{};

    QTimer m_timer;
    QElapsedTimer m_clock;
};
