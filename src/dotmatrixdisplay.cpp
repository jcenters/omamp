#include "dotmatrixdisplay.h"

#include <QQmlEngine>
#include <QQuickWindow>
#include <QSGSimpleTextureNode>
#include <QSGTexture>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr float kMaxRenderPitch = 7.0f;

inline int clamp255(int v) {
    return v < 0 ? 0 : (v > 255 ? 255 : v);
}

inline uint32_t packRgba32(int r, int g, int b) {
    return 0xFF000000u
         | (static_cast<uint32_t>(clamp255(b)) << 16)
         | (static_cast<uint32_t>(clamp255(g)) << 8)
         | static_cast<uint32_t>(clamp255(r));
}

inline float smoothstep(float edge0, float edge1, float x) {
    const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// 5x7 dot-matrix bitmap font (each row is a 5-bit mask, MSB on left).
struct Glyph5x7 {
    std::array<uint8_t, 7> rows;
};

Glyph5x7 lookup5x7(char ch) {
    switch (ch) {
    case 'A': return {{0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}};
    case 'B': return {{0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}};
    case 'C': return {{0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}};
    case 'D': return {{0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C}};
    case 'E': return {{0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}};
    case 'F': return {{0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}};
    case 'G': return {{0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0E}};
    case 'H': return {{0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}};
    case 'I': return {{0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}};
    case 'J': return {{0x07, 0x02, 0x02, 0x02, 0x12, 0x12, 0x0C}};
    case 'K': return {{0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}};
    case 'L': return {{0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}};
    case 'M': return {{0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}};
    case 'N': return {{0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}};
    case 'O': return {{0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}};
    case 'P': return {{0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}};
    case 'Q': return {{0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}};
    case 'R': return {{0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}};
    case 'S': return {{0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}};
    case 'T': return {{0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}};
    case 'U': return {{0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}};
    case 'V': return {{0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}};
    case 'W': return {{0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11}};
    case 'X': return {{0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}};
    case 'Y': return {{0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}};
    case 'Z': return {{0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}};
    case '0': return {{0x0E, 0x13, 0x15, 0x15, 0x19, 0x11, 0x0E}};
    case '1': return {{0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}};
    case '2': return {{0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F}};
    case '3': return {{0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E}};
    case '4': return {{0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}};
    case '5': return {{0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}};
    case '6': return {{0x0E, 0x10, 0x1E, 0x11, 0x11, 0x11, 0x0E}};
    case '7': return {{0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}};
    case '8': return {{0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}};
    case '9': return {{0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}};
    case '.': return {{0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}};
    case ',': return {{0x00, 0x00, 0x00, 0x00, 0x04, 0x04, 0x08}};
    case ':': return {{0x00, 0x04, 0x04, 0x00, 0x04, 0x04, 0x00}};
    case '-': return {{0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}};
    case '*': return {{0x00, 0x00, 0x04, 0x0E, 0x04, 0x00, 0x00}}; // diamond bullet
    case '/': return {{0x01, 0x02, 0x02, 0x04, 0x08, 0x08, 0x10}};
    case '&': return {{0x0C, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0D}};
    case '\'': return {{0x04, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00}};
    case '"': return {{0x0A, 0x0A, 0x00, 0x00, 0x00, 0x00, 0x00}};
    case '!': return {{0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04}};
    case '?': return {{0x0E, 0x11, 0x01, 0x06, 0x04, 0x00, 0x04}};
    case '(': return {{0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02}};
    case ')': return {{0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08}};
    case '+': return {{0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00}};
    case '#': return {{0x0A, 0x1F, 0x0A, 0x0A, 0x1F, 0x0A, 0x00}};
    case '[': return {{0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E}};
    case ']': return {{0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E}};
    default:  return {{0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}};
    }
}

// Crisp 3x5 micro dot-matrix font for footer telemetry (each row is a 3-bit mask).
struct Glyph3x5 {
    std::array<uint8_t, 5> rows;
};

Glyph3x5 lookup3x5(char ch) {
    switch (ch) {
    case '0': return {{0x7, 0x5, 0x5, 0x5, 0x7}};
    case '1': return {{0x2, 0x6, 0x2, 0x2, 0x7}};
    case '2': return {{0x7, 0x1, 0x7, 0x4, 0x7}};
    case '3': return {{0x7, 0x1, 0x7, 0x1, 0x7}};
    case '4': return {{0x5, 0x5, 0x7, 0x1, 0x1}};
    case '5': return {{0x7, 0x4, 0x7, 0x1, 0x7}};
    case '6': return {{0x7, 0x4, 0x7, 0x5, 0x7}};
    case '7': return {{0x7, 0x1, 0x1, 0x2, 0x2}};
    case '8': return {{0x7, 0x5, 0x7, 0x5, 0x7}};
    case '9': return {{0x7, 0x5, 0x7, 0x1, 0x7}};
    case ':': return {{0x0, 0x2, 0x0, 0x2, 0x0}};
    case '/': return {{0x1, 0x1, 0x2, 0x4, 0x4}};
    case '-': return {{0x0, 0x0, 0x7, 0x0, 0x0}};
    case '.': return {{0x0, 0x0, 0x0, 0x0, 0x2}};
    case 'A': return {{0x2, 0x5, 0x7, 0x5, 0x5}};
    case 'B': return {{0x6, 0x5, 0x6, 0x5, 0x6}};
    case 'C': return {{0x7, 0x4, 0x4, 0x4, 0x7}};
    case 'D': return {{0x6, 0x5, 0x5, 0x5, 0x6}};
    case 'E': return {{0x7, 0x4, 0x6, 0x4, 0x7}};
    case 'F': return {{0x7, 0x4, 0x6, 0x4, 0x4}};
    case 'G': return {{0x7, 0x4, 0x5, 0x5, 0x7}};
    case 'H': return {{0x5, 0x5, 0x7, 0x5, 0x5}};
    case 'I': return {{0x7, 0x2, 0x2, 0x2, 0x7}};
    case 'J': return {{0x1, 0x1, 0x1, 0x5, 0x7}};
    case 'K': return {{0x5, 0x5, 0x6, 0x5, 0x5}};
    case 'L': return {{0x4, 0x4, 0x4, 0x4, 0x7}};
    case 'M': return {{0x5, 0x7, 0x7, 0x5, 0x5}};
    case 'N': return {{0x5, 0x7, 0x7, 0x7, 0x5}};
    case 'O': return {{0x7, 0x5, 0x5, 0x5, 0x7}};
    case 'P': return {{0x7, 0x5, 0x7, 0x4, 0x4}};
    case 'Q': return {{0x7, 0x5, 0x5, 0x7, 0x1}};
    case 'R': return {{0x6, 0x5, 0x6, 0x5, 0x5}};
    case 'S': return {{0x7, 0x4, 0x7, 0x1, 0x7}};
    case 'T': return {{0x7, 0x2, 0x2, 0x2, 0x2}};
    case 'U': return {{0x5, 0x5, 0x5, 0x5, 0x7}};
    case 'V': return {{0x5, 0x5, 0x5, 0x5, 0x2}};
    case 'W': return {{0x5, 0x5, 0x7, 0x7, 0x5}};
    case 'X': return {{0x5, 0x5, 0x2, 0x5, 0x5}};
    case 'Y': return {{0x5, 0x5, 0x2, 0x2, 0x2}};
    case 'Z': return {{0x7, 0x1, 0x2, 0x4, 0x7}};
    default:  return {{0x0, 0x0, 0x0, 0x0, 0x0}};
    }
}

QString normalizeAsciiMarquee(const QString &input) {
    QString src = input.isEmpty() ? QStringLiteral("OMAMP  *  READY") : input;
    src = src.normalized(QString::NormalizationForm_KD);
    QString out;
    out.reserve(std::min<qsizetype>(src.size(), 96) + 10);
    for (const QChar c : src) {
        if (out.size() >= 84)
            break;
        if (c.category() == QChar::Mark_NonSpacing)
            continue;
        const ushort u = c.unicode();
        if (u == 0x2022 || u == 0x00B7) {
            out.append(QLatin1Char('*'));
        } else if (u == 0x2013 || u == 0x2014) {
            out.append(QLatin1Char('-'));
        } else if (u == 0x00D8 || u == 0x00F8) {
            out.append(QLatin1Char('O'));
        } else if (u == 0x00C6 || u == 0x00E6) {
            out.append(QStringLiteral("AE"));
        } else if (u < 128) {
            out.append(c.toUpper());
        } else {
            out.append(QLatin1Char(' '));
        }
    }
    out = out.trimmed();
    if (out.isEmpty())
        out = QStringLiteral("OMAMP");
    out += QStringLiteral("   *   ");
    return out;
}

} // namespace

void DotMatrixDisplay::registerQmlType() {
    qmlRegisterType<DotMatrixDisplay>("Omamp", 1, 0, "DotMatrixDisplay");
}

QString DotMatrixDisplay::modeName(int index) {
    static const QString names[ModeCount] = {
        QStringLiteral("SPECTRUM"),
        QStringLiteral("REACTOR"),
        QStringLiteral("TERRAIN"),
        QStringLiteral("PLASMA"),
        QStringLiteral("GALAXY"),
        QStringLiteral("WAVEFORM"),
        QStringLiteral("SPARKS"),
        QStringLiteral("CASCADE"),
    };
    const int idx = ((index % ModeCount) + ModeCount) % ModeCount;
    return names[idx];
}

DotMatrixDisplay::DotMatrixDisplay(QQuickItem *parent) : QQuickItem(parent) {
    setFlag(ItemHasContents, true);
    setClip(true);

    m_spectrumList.reserve(32);
    for (int i = 0; i < 32; ++i)
        m_spectrumList.append(0.0);

    rebuildPalette();
    seedVisualizers();

    m_timer.setInterval(33);
    connect(&m_timer, &QTimer::timeout, this, [this] {
        // Gate on compositor consumption so occluded/off-workspace windows do 0 work.
        if (m_framePending.load(std::memory_order_acquire)) {
            if (++m_missedFrames >= 3 && m_timer.interval() != 250)
                m_timer.setInterval(250);
            return;
        }
        if (m_missedFrames > 0 || m_timer.interval() != 33) {
            m_missedFrames = 0;
            m_timer.setInterval(33);
        }
        const qint64 ns = m_clock.isValid() ? m_clock.restart() : 33'000'000;
        const float dt = std::clamp(static_cast<float>(ns) * 1e-9f, 0.004f, 0.08f);
        stepSimulation(dt);
        m_frameDirty = true;
        m_framePending.store(true, std::memory_order_release);
        update();
    });
}

DotMatrixDisplay::~DotMatrixDisplay() {
    m_timer.stop();
}

float DotMatrixDisplay::randFloat() {
    uint32_t x = m_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    m_rng = x;
    return static_cast<float>(x & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
}

void DotMatrixDisplay::setActive(bool v) {
    if (m_active == v)
        return;
    m_active = v;
    emit activeChanged();
    updateTimerState();
    if (m_active && m_cols > 0 && m_rows > 0) {
        stepSimulation(0.016f);
        m_frameDirty = true;
        update();
    }
}

void DotMatrixDisplay::setCompact(bool v) {
    if (m_compact == v)
        return;
    m_compact = v;
    emit compactChanged();
    rebuildGridDimensions();
    if (m_cols > 0 && m_rows > 0) {
        stepSimulation(0.016f);
        m_frameDirty = true;
        update();
    }
}

void DotMatrixDisplay::setStyleIndex(int v) {
    const int norm = ((v % ModeCount) + ModeCount) % ModeCount;
    if (m_styleIndex == norm)
        return;
    m_styleIndex = norm;
    m_modeFlash = 1.0f;
    // Softly clear previous trails so the new mode opens crisp and dramatic.
    for (auto &c : m_cells)
        c.intensity *= 0.25f;
    emit styleIndexChanged();
    if (m_cols > 0 && m_rows > 0) {
        stepSimulation(0.016f);
        m_frameDirty = true;
        update();
    }
}

void DotMatrixDisplay::setPlaying(bool v) {
    if (m_playing == v)
        return;
    m_playing = v;
    emit playingChanged();
    updateTimerState();
    if (!m_playing && m_active && isVisible() && m_cols > 0 && m_rows > 0) {
        stepSimulation(0.016f);
        m_frameDirty = true;
        update();
    }
}

void DotMatrixDisplay::setMarqueeText(const QString &v) {
    if (m_marqueeText == v)
        return;
    m_marqueeText = v;
    m_normalizedMarquee = normalizeAsciiMarquee(v);
    m_marqueeColOffset = 0.0f;
    emit marqueeTextChanged();
    if (!m_timer.isActive() && m_active && isVisible() && m_cols > 0 && m_rows > 0) {
        stepSimulation(0.0f);
        m_frameDirty = true;
        update();
    }
}

void DotMatrixDisplay::setTimeText(const QString &v) {
    if (m_timeText == v)
        return;
    m_timeText = v;
    emit timeTextChanged();
    if (!m_timer.isActive() && m_active && isVisible() && m_cols > 0 && m_rows > 0) {
        stepSimulation(0.0f);
        m_frameDirty = true;
        update();
    }
}

void DotMatrixDisplay::setProgress(double v) {
    const double clamped = std::clamp(v, 0.0, 1.0);
    if (std::abs(m_progress - clamped) < 1e-4)
        return;
    m_progress = clamped;
    emit progressChanged();
    if (!m_timer.isActive() && m_active && isVisible() && m_cols > 0 && m_rows > 0) {
        stepSimulation(0.0f);
        m_frameDirty = true;
        update();
    }
}

void DotMatrixDisplay::setSpectrum(const QVariantList &v) {
    m_spectrumList = v;
    const int n = std::min<int>(32, static_cast<int>(v.size()));
    for (int i = 0; i < n; ++i)
        m_targetSpectrum[static_cast<size_t>(i)] = std::clamp(v[i].toFloat(), 0.0f, 1.0f);
    for (int i = n; i < 32; ++i)
        m_targetSpectrum[static_cast<size_t>(i)] = 0.0f;
    emit spectrumChanged();
}

void DotMatrixDisplay::setLevelLeft(double v) {
    m_levelLeft = std::clamp(v, 0.0, 1.0);
    emit levelsChanged();
}

void DotMatrixDisplay::setLevelRight(double v) {
    m_levelRight = std::clamp(v, 0.0, 1.0);
    emit levelsChanged();
}

void DotMatrixDisplay::setBackgroundColor(const QColor &c) {
    if (m_bgColor == c)
        return;
    m_bgColor = c;
    rebuildPalette();
    m_bgDirty = true;
    m_frameDirty = true;
    emit themeChanged();
    update();
}

void DotMatrixDisplay::setUnlitColor(const QColor &c) {
    if (m_unlitColor == c)
        return;
    m_unlitColor = c;
    rebuildPalette();
    m_bgDirty = true;
    m_frameDirty = true;
    emit themeChanged();
    update();
}

void DotMatrixDisplay::setAccentColor(const QColor &c) {
    if (m_accentColor == c)
        return;
    m_accentColor = c;
    rebuildPalette();
    m_frameDirty = true;
    emit themeChanged();
    update();
}

void DotMatrixDisplay::setForegroundColor(const QColor &c) {
    if (m_fgColor == c)
        return;
    m_fgColor = c;
    rebuildPalette();
    m_bgDirty = true;
    m_frameDirty = true;
    emit themeChanged();
    update();
}

void DotMatrixDisplay::setThemeColors(const QVariantMap &p) {
    m_paletteMap = p;
    rebuildPalette();
    m_bgDirty = true;
    m_frameDirty = true;
    emit themeChanged();
    update();
}

void DotMatrixDisplay::setLightTheme(bool v) {
    if (m_lightTheme == v)
        return;
    m_lightTheme = v;
    rebuildPalette();
    m_bgDirty = true;
    m_frameDirty = true;
    emit themeChanged();
    update();
}

void DotMatrixDisplay::updateTimerState() {
    const bool shouldRun = m_active && m_playing && isVisible() && width() > 4 && height() > 4;
    if (shouldRun) {
        if (!m_timer.isActive()) {
            m_framePending.store(false, std::memory_order_release);
            m_missedFrames = 0;
            m_timer.setInterval(33);
            m_clock.start();
            m_timer.start();
        }
    } else {
        m_timer.stop();
        m_framePending.store(false, std::memory_order_release);
        m_missedFrames = 0;
    }
}

void DotMatrixDisplay::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) {
    QQuickItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size()) {
        rebuildGridDimensions();
        updateTimerState();
        if (m_cols > 0 && m_rows > 0) {
            stepSimulation(0.016f);
            m_frameDirty = true;
            update();
        }
    }
}

void DotMatrixDisplay::itemChange(ItemChange change, const ItemChangeData &value) {
    QQuickItem::itemChange(change, value);
    if (change == ItemVisibleHasChanged || change == ItemSceneChange) {
        m_framePending.store(false, std::memory_order_release);
        m_missedFrames = 0;
        updateTimerState();
        if (m_active && isVisible() && m_cols > 0 && m_rows > 0) {
            stepSimulation(0.016f);
            m_frameDirty = true;
            update();
        }
    }
}

void DotMatrixDisplay::rebuildGridDimensions() {
    const float w = static_cast<float>(width());
    const float h = static_cast<float>(height());
    if (w < 8.0f || h < 8.0f) {
        m_cols = 0;
        m_rows = 0;
        m_imgW = 0;
        m_imgH = 0;
        m_cells.clear();
        m_colCenterX.clear();
        m_rowCenterY.clear();
        m_bgDirty = true;
        m_frameDirty = true;
        return;
    }

    if (m_compact) {
        m_pitch = std::clamp(std::floor(std::min(w / 38.0f, h / 14.0f)), 5.0f, 8.0f);
    } else {
        // Aim for ~96-128 columns on standard desktop windows, scaling down smoothly for small Hyprland tiles.
        const float ideal = std::min(w / 104.0f, h / 64.0f);
        m_pitch = std::clamp(std::round(ideal), 6.0f, 13.0f);
    }

    const int newCols = std::max(12, static_cast<int>(std::floor(w / m_pitch)));
    const int newRows = std::max(8, static_cast<int>(std::floor(h / m_pitch)));

    m_offsetX = (w - static_cast<float>(newCols) * m_pitch) * 0.5f;
    m_offsetY = (h - static_cast<float>(newRows) * m_pitch) * 0.5f;

    // Cap the CPU raster buffer pitch while preserving logical LED grid density;
    // the scene-graph quad hardware-filters to the window size.
    m_renderPitch = std::min(m_pitch, kMaxRenderPitch);
    const float scale = m_renderPitch / m_pitch;
    m_imgW = std::max(1, static_cast<int>(std::round(w * scale)));
    m_imgH = std::max(1, static_cast<int>(std::round(h * scale)));
    m_renderOffsetX = m_offsetX * scale;
    m_renderOffsetY = m_offsetY * scale;

    if (newCols != m_cols || newRows != m_rows) {
        m_cols = newCols;
        m_rows = newRows;
        m_cells.assign(static_cast<size_t>(m_cols * m_rows), Cell{});
        m_rain.resize(static_cast<size_t>(m_cols));
        for (int c = 0; c < m_cols; ++c) {
            auto &r = m_rain[static_cast<size_t>(c)];
            r.y = randFloat() * static_cast<float>(m_rows);
            r.speed = 9.0f + randFloat() * 14.0f;
            r.length = 6.0f + randFloat() * 12.0f;
            r.phase = randFloat() * kTwoPi;
        }
    }

    m_colCenterX.resize(static_cast<size_t>(m_cols));
    for (int c = 0; c < m_cols; ++c)
        m_colCenterX[static_cast<size_t>(c)] = static_cast<int>(std::round(m_renderOffsetX + (static_cast<float>(c) + 0.5f) * m_renderPitch));
    m_rowCenterY.resize(static_cast<size_t>(m_rows));
    for (int r = 0; r < m_rows; ++r)
        m_rowCenterY[static_cast<size_t>(r)] = static_cast<int>(std::round(m_renderOffsetY + (static_cast<float>(r) + 0.5f) * m_renderPitch));

    rebuildStampMasks();
    m_bgDirty = true;
    m_frameDirty = true;
}

void DotMatrixDisplay::rebuildStampMasks() {
    m_stampR = std::max(3, static_cast<int>(std::ceil(m_renderPitch * 0.90f)));
    m_stampSize = m_stampR * 2 + 1;
    const size_t total = static_cast<size_t>(m_stampSize * m_stampSize);
    m_haloMask.assign(total, 0);
    m_coreMask.assign(total, 0);
    m_hotMask.assign(total, 0);
    m_haloSpans.assign(static_cast<size_t>(m_stampSize), Span{});
    m_coreSpans.assign(static_cast<size_t>(m_stampSize), Span{});

    const float coreR = m_renderPitch * 0.34f;
    const float haloSigma = m_renderPitch * 0.54f;
    const float hotSigma = m_renderPitch * 0.21f;
    const float hotShift = -m_renderPitch * 0.06f;

    for (int dy = -m_stampR; dy <= m_stampR; ++dy) {
        int hMin = m_stampSize, hMax = -1;
        int cMin = m_stampSize, cMax = -1;
        const int sy = dy + m_stampR;
        for (int dx = -m_stampR; dx <= m_stampR; ++dx) {
            const int sx = dx + m_stampR;
            const size_t idx = static_cast<size_t>(sy * m_stampSize + sx);
            const float fx = static_cast<float>(dx);
            const float fy = static_cast<float>(dy);
            const float d = std::sqrt(fx * fx + fy * fy);

            // Smooth radial Gaussian optical bloom.
            const float halo = (d <= static_cast<float>(m_stampR))
                ? std::exp(-(d * d) / (haloSigma * haloSigma)) * smoothstep(static_cast<float>(m_stampR), static_cast<float>(m_stampR) * 0.55f, d)
                : 0.0f;
            // Anti-aliased crisp circular LED lens.
            const float core = smoothstep(coreR + 0.72f, coreR - 0.72f, d);
            // Subtle 3D glass dome incandescent hot-spot.
            const float hd = std::hypot(fx - hotShift, fy - hotShift);
            const float hot = core * std::exp(-(hd * hd) / (hotSigma * hotSigma));

            const uint8_t hv = static_cast<uint8_t>(std::clamp(halo * 255.0f, 0.0f, 255.0f));
            const uint8_t cv = static_cast<uint8_t>(std::clamp(core * 255.0f, 0.0f, 255.0f));
            m_haloMask[idx] = hv;
            m_coreMask[idx] = cv;
            m_hotMask[idx] = static_cast<uint8_t>(std::clamp(hot * 255.0f, 0.0f, 255.0f));

            if (hv >= 4) {
                hMin = std::min(hMin, sx);
                hMax = std::max(hMax, sx);
            }
            if (cv > 0) {
                cMin = std::min(cMin, sx);
                cMax = std::max(cMax, sx);
            }
        }
        m_haloSpans[static_cast<size_t>(sy)] = (hMax >= hMin) ? Span{hMin - m_stampR, hMax - m_stampR} : Span{0, -1};
        m_coreSpans[static_cast<size_t>(sy)] = (cMax >= cMin) ? Span{cMin - m_stampR, cMax - m_stampR} : Span{0, -1};
    }
}

void DotMatrixDisplay::rebuildBackgroundImage() {
    m_bgDirty = false;
    const int iw = std::max(1, m_imgW);
    const int ih = std::max(1, m_imgH);

    m_bgImage = QImage(iw, ih, QImage::Format_RGBA8888);
    if (m_bgImage.isNull()) {
        m_frameImage = {};
        return;
    }
    const int bgr = m_bgColor.red();
    const int bgg = m_bgColor.green();
    const int bgb = m_bgColor.blue();
    m_bgImage.fill(m_bgColor);

    if (m_cols <= 0 || m_rows <= 0 || m_stampSize <= 0) {
        m_frameImage = m_bgImage.copy();
        return;
    }

    const int ur = static_cast<int>(m_unlitRgb.r * 255.0f);
    const int ug = static_cast<int>(m_unlitRgb.g * 255.0f);
    const int ub = static_cast<int>(m_unlitRgb.b * 255.0f);

    // Subtle specular glint on the recessed unlit glass LED dome.
    const int glintDelta = m_lightTheme ? -12 : 14;
    const int wellR = std::max(2, static_cast<int>(std::ceil(m_renderPitch * 0.38f)));

    auto *bits = reinterpret_cast<uint32_t *>(m_bgImage.bits());
    if (!bits)
        return;
    const auto stride = m_bgImage.bytesPerLine() / 4;

    for (int r = 0; r < m_rows; ++r) {
        const int cy = m_rowCenterY[static_cast<size_t>(r)];
        const int yMin = std::max(0, cy - wellR);
        const int yMax = std::min(ih - 1, cy + wellR);
        for (int py = yMin; py <= yMax; ++py) {
            const int sy = (py - cy) + m_stampR;
            const Span span = m_coreSpans[static_cast<size_t>(sy)];
            if (span.end < span.start)
                continue;
            uint32_t *rowPtr = bits + py * stride;
            const uint8_t *cRow = m_coreMask.data() + sy * m_stampSize;
            const uint8_t *hRow = m_hotMask.data() + sy * m_stampSize;
            for (int c = 0; c < m_cols; ++c) {
                const int cx = m_colCenterX[static_cast<size_t>(c)];
                const int xMin = std::max(0, cx + span.start);
                const int xMax = std::min(iw - 1, cx + span.end);
                for (int px = xMin; px <= xMax; ++px) {
                    const int sx = (px - cx) + m_stampR;
                    const int cm = cRow[sx];
                    if (cm == 0)
                        continue;
                    const int hm = hRow[sx];
                    const int lr = ur + ((glintDelta * hm + 128) >> 8);
                    const int lg = ug + ((glintDelta * hm + 128) >> 8);
                    const int lb = ub + ((glintDelta * hm + 128) >> 8);
                    const int inv = 256 - cm;
                    const int outR = (bgr * inv + lr * cm + 128) >> 8;
                    const int outG = (bgg * inv + lg * cm + 128) >> 8;
                    const int outB = (bgb * inv + lb * cm + 128) >> 8;
                    rowPtr[px] = packRgba32(outR, outG, outB);
                }
            }
        }
    }

    m_frameImage = m_bgImage.copy();
}

void DotMatrixDisplay::renderFrameImage() {
    if (m_bgDirty || m_bgImage.isNull()
        || m_bgImage.width() != std::max(1, m_imgW)
        || m_bgImage.height() != std::max(1, m_imgH)) {
        rebuildBackgroundImage();
    }
    if (m_bgImage.isNull() || m_cols <= 0 || m_rows <= 0 || m_stampSize <= 0)
        return;

    if (m_frameImage.size() != m_bgImage.size() || m_frameImage.format() != m_bgImage.format())
        m_frameImage = QImage(m_bgImage.size(), m_bgImage.format());
    auto *bits = reinterpret_cast<uint32_t *>(m_frameImage.bits());
    if (!bits)
        return;
    std::memcpy(bits, m_bgImage.constBits(), static_cast<size_t>(m_bgImage.sizeInBytes()));

    const int iw = m_frameImage.width();
    const int ih = m_frameImage.height();
    const auto stride = m_frameImage.bytesPerLine() / 4;
    const int coreLim = std::max(2, static_cast<int>(std::ceil(m_renderPitch * 0.42f)));

    // Pass 1: Optical radial Gaussian LED bloom (additive in dark mode, tinted shadow in light mode).
    for (int r = 0; r < m_rows; ++r) {
        const int cy = m_rowCenterY[static_cast<size_t>(r)];
        const int yMin = std::max(0, cy - m_stampR);
        const int yMax = std::min(ih - 1, cy + m_stampR);
        const size_t rowBase = static_cast<size_t>(r * m_cols);
        for (int c = 0; c < m_cols; ++c) {
            const auto &cell = m_cells[rowBase + static_cast<size_t>(c)];
            if (cell.intensity <= 0.20f)
                continue;
            const int cx = m_colCenterX[static_cast<size_t>(c)];
            const float glow = cell.intensity * cell.intensity * (m_lightTheme ? 0.22f : 0.46f);
            const int gr = static_cast<int>(cell.r * glow * 255.0f);
            const int gg = static_cast<int>(cell.g * glow * 255.0f);
            const int gb = static_cast<int>(cell.b * glow * 255.0f);
            const int glowAlpha = static_cast<int>(glow * 255.0f);
            const int cr = static_cast<int>(cell.r * 255.0f);
            const int cg = static_cast<int>(cell.g * 255.0f);
            const int cb = static_cast<int>(cell.b * 255.0f);

            for (int py = yMin; py <= yMax; ++py) {
                const int sy = (py - cy) + m_stampR;
                const Span span = m_haloSpans[static_cast<size_t>(sy)];
                if (span.end < span.start)
                    continue;
                const int xMin = std::max(0, cx + span.start);
                const int xMax = std::min(iw - 1, cx + span.end);
                uint32_t *rowPtr = bits + py * stride;
                const uint8_t *hRow = m_haloMask.data() + sy * m_stampSize;
                for (int px = xMin; px <= xMax; ++px) {
                    const int hm = hRow[(px - cx) + m_stampR];
                    if (hm < 4)
                        continue;
                    const uint32_t dst = rowPtr[px];
                    const int dr = static_cast<int>(dst & 0xFFu);
                    const int dg = static_cast<int>((dst >> 8) & 0xFFu);
                    const int db = static_cast<int>((dst >> 16) & 0xFFu);
                    if (!m_lightTheme) {
                        rowPtr[px] = packRgba32(dr + ((gr * hm + 128) >> 8),
                                                dg + ((gg * hm + 128) >> 8),
                                                db + ((gb * hm + 128) >> 8));
                    } else {
                        const int a = (glowAlpha * hm + 128) >> 8;
                        const int inv = 256 - a;
                        rowPtr[px] = packRgba32((dr * inv + cr * a + 128) >> 8,
                                                (dg * inv + cg * a + 128) >> 8,
                                                (db * inv + cb * a + 128) >> 8);
                    }
                }
            }
        }
    }

    // Pass 2: Crisp circular LED cores with subtle 3D incandescent glass dome hot-spot.
    for (int r = 0; r < m_rows; ++r) {
        const int cy = m_rowCenterY[static_cast<size_t>(r)];
        const int yMin = std::max(0, cy - coreLim);
        const int yMax = std::min(ih - 1, cy + coreLim);
        const size_t rowBase = static_cast<size_t>(r * m_cols);
        for (int c = 0; c < m_cols; ++c) {
            const auto &cell = m_cells[rowBase + static_cast<size_t>(c)];
            if (cell.intensity <= 0.04f)
                continue;
            const int cx = m_colCenterX[static_cast<size_t>(c)];
            const int alpha255 = static_cast<int>(std::clamp(cell.intensity * 1.12f, 0.0f, 1.0f) * 255.0f);
            const int cr = static_cast<int>(cell.r * 255.0f);
            const int cg = static_cast<int>(cell.g * 255.0f);
            const int cb = static_cast<int>(cell.b * 255.0f);
            const int hotBoost = m_lightTheme ? 0 : static_cast<int>(cell.intensity * cell.intensity * 140.0f);

            for (int py = yMin; py <= yMax; ++py) {
                const int sy = (py - cy) + m_stampR;
                const Span span = m_coreSpans[static_cast<size_t>(sy)];
                if (span.end < span.start)
                    continue;
                const int xMin = std::max(0, cx + span.start);
                const int xMax = std::min(iw - 1, cx + span.end);
                uint32_t *rowPtr = bits + py * stride;
                const uint8_t *cRow = m_coreMask.data() + sy * m_stampSize;
                const uint8_t *hRow = m_hotMask.data() + sy * m_stampSize;
                for (int px = xMin; px <= xMax; ++px) {
                    const int sx = (px - cx) + m_stampR;
                    const int cm = cRow[sx];
                    if (cm == 0)
                        continue;
                    const int a = (cm * alpha255 + 128) >> 8;
                    const int inv = 256 - a;
                    const int hm = (hRow[sx] * hotBoost + 128) >> 8;
                    const int lr = cr + (((255 - cr) * hm + 128) >> 8);
                    const int lg = cg + (((255 - cg) * hm + 128) >> 8);
                    const int lb = cb + (((255 - cb) * hm + 128) >> 8);
                    const uint32_t dst = rowPtr[px];
                    const int dr = static_cast<int>(dst & 0xFFu);
                    const int dg = static_cast<int>((dst >> 8) & 0xFFu);
                    const int db = static_cast<int>((dst >> 16) & 0xFFu);
                    rowPtr[px] = packRgba32((dr * inv + lr * a + 128) >> 8,
                                            (dg * inv + lg * a + 128) >> 8,
                                            (db * inv + lb * a + 128) >> 8);
                }
            }
        }
    }
}

void DotMatrixDisplay::rebuildPalette() {
    auto toRgb = [](const QColor &c) -> RGB {
        return {static_cast<float>(c.redF()), static_cast<float>(c.greenF()), static_cast<float>(c.blueF())};
    };
    auto pick = [&](const char *key, const QColor &fallback) -> QColor {
        const QVariant v = m_paletteMap.value(QLatin1String(key));
        if (v.isValid()) {
            const QColor c = v.value<QColor>();
            if (c.isValid())
                return c;
        }
        return fallback;
    };

    const QColor blue = pick("blue", m_accentColor);
    const QColor cyan = pick("cyan", m_accentColor);
    const QColor magenta = pick("magenta", m_accentColor);
    const QColor yellow = pick("yellow", m_fgColor);

    m_accentRgb = toRgb(m_accentColor);
    m_fgRgb = toRgb(m_fgColor);

    // 5-stop Omarchy theme spectrum ramp: cool -> cyan -> accent -> magenta -> hot highlight.
    m_ramp[0] = toRgb(blue);
    m_ramp[1] = toRgb(cyan);
    m_ramp[2] = m_accentRgb;
    m_ramp[3] = toRgb(magenta);
    m_ramp[4] = toRgb(yellow);

    // Subtle recessed physical LED dot-well color that stays visibly textured on any theme.
    const RGB bg = toRgb(m_bgColor);
    const RGB sel = toRgb(m_unlitColor.isValid() ? m_unlitColor : m_fgColor);
    const float mix = m_lightTheme ? 0.14f : 0.24f;
    m_unlitRgb = {
        bg.r + (sel.r - bg.r) * mix + (m_lightTheme ? -0.04f : 0.045f),
        bg.g + (sel.g - bg.g) * mix + (m_lightTheme ? -0.04f : 0.045f),
        bg.b + (sel.b - bg.b) * mix + (m_lightTheme ? -0.04f : 0.052f),
    };
    m_unlitRgb.r = std::clamp(m_unlitRgb.r, 0.0f, 1.0f);
    m_unlitRgb.g = std::clamp(m_unlitRgb.g, 0.0f, 1.0f);
    m_unlitRgb.b = std::clamp(m_unlitRgb.b, 0.0f, 1.0f);
}

DotMatrixDisplay::RGB DotMatrixDisplay::samplePalette(float t) const {
    const float clamped = std::clamp(t, 0.0f, 1.0f) * 4.0f;
    const int idx = std::min(3, static_cast<int>(clamped));
    const float f = clamped - static_cast<float>(idx);
    const RGB &a = m_ramp[static_cast<size_t>(idx)];
    const RGB &b = m_ramp[static_cast<size_t>(idx + 1)];
    return {
        a.r + (b.r - a.r) * f,
        a.g + (b.g - a.g) * f,
        a.b + (b.b - a.b) * f,
    };
}

void DotMatrixDisplay::seedVisualizers() {
    // Pre-seed 3D terrain with rolling musical ridges so frame 1 is immediately dramatic.
    for (int d = 0; d < TerrainDepth; ++d) {
        const float df = static_cast<float>(d) / static_cast<float>(TerrainDepth);
        for (int b = 0; b < 32; ++b) {
            const float bf = static_cast<float>(b) / 31.0f;
            const float ridge = 0.20f
                + 0.22f * std::sin(bf * 9.0f + df * 5.0f) * std::sin(bf * 3.14f)
                + 0.12f * std::cos(bf * 17.0f - df * 7.0f);
            m_terrainHistory[static_cast<size_t>(d)][static_cast<size_t>(b)] = std::clamp(ridge, 0.04f, 0.65f);
        }
    }

    // Pre-seed 180 3D warp stars distributed through depth space.
    m_stars.resize(180);
    for (size_t i = 0; i < m_stars.size(); ++i) {
        auto &s = m_stars[i];
        const float angle = randFloat() * kTwoPi;
        const float dist = 0.08f + randFloat() * 1.15f;
        s.x = std::cos(angle) * dist;
        s.y = std::sin(angle) * dist;
        s.z = 0.08f + randFloat() * 0.92f;
        s.prevX = s.x;
        s.prevY = s.y;
        s.colorT = randFloat();
        s.band = static_cast<int>(i % 32);
    }

    m_particles.reserve(240);
}

void DotMatrixDisplay::clearStage(float persistenceDecay) {
    for (auto &c : m_cells) {
        c.intensity *= persistenceDecay;
        if (c.intensity < 0.02f)
            c.intensity = 0.0f;
    }
}

void DotMatrixDisplay::plotDot(int col, int row, const RGB &color, float intensity, bool maxBlend) {
    if (col < 0 || col >= m_cols || row < 0 || row >= m_rows)
        return;
    const float v = std::clamp(intensity, 0.0f, 1.0f);
    if (v <= 0.001f)
        return;
    auto &cell = m_cells[static_cast<size_t>(row * m_cols + col)];
    if (!maxBlend || v >= cell.intensity) {
        cell.r = color.r;
        cell.g = color.g;
        cell.b = color.b;
        cell.intensity = v;
    } else if (v > 0.15f) {
        const float mix = v * 0.35f;
        cell.r = cell.r * (1.0f - mix) + color.r * mix;
        cell.g = cell.g * (1.0f - mix) + color.g * mix;
        cell.b = cell.b * (1.0f - mix) + color.b * mix;
        cell.intensity = std::min(1.0f, cell.intensity + v * 0.22f);
    }
}

void DotMatrixDisplay::plotSoftDot(float col, float row, const RGB &color, float intensity) {
    const int c0 = static_cast<int>(std::floor(col));
    const int r0 = static_cast<int>(std::floor(row));
    const float fc = col - static_cast<float>(c0);
    const float fr = row - static_cast<float>(r0);
    plotDot(c0, r0, color, intensity * (1.0f - fc) * (1.0f - fr));
    plotDot(c0 + 1, r0, color, intensity * fc * (1.0f - fr));
    plotDot(c0, r0 + 1, color, intensity * (1.0f - fc) * fr);
    plotDot(c0 + 1, r0 + 1, color, intensity * fc * fr);
}

void DotMatrixDisplay::drawLine(float x0, float y0, float x1, float y1, const RGB &color, float intensity) {
    const float dx = x1 - x0;
    const float dy = y1 - y0;
    const int steps = std::max(1, static_cast<int>(std::ceil(std::max(std::abs(dx), std::abs(dy)))));
    if (steps > 240)
        return;
    for (int i = 0; i <= steps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        const int c = static_cast<int>(std::round(x0 + dx * t));
        const int r = static_cast<int>(std::round(y0 + dy * t));
        plotDot(c, r, color, intensity);
    }
}

void DotMatrixDisplay::stepSimulation(float dt) {
    if (m_cols <= 0 || m_rows <= 0)
        return;

    m_time += dt;
    m_modeFlash = std::max(0.0f, m_modeFlash - dt * 0.65f);
    m_beatCooldown = std::max(0.0f, m_beatCooldown - dt);

    // Check live audio energy; gracefully crossfade to calm ambient breath when paused/quiet.
    float rawEnergy = 0.0f;
    for (float v : m_targetSpectrum)
        rawEnergy += v;
    rawEnergy /= 32.0f;

    const bool hasLiveAudio = m_playing && (rawEnergy > 0.015f || m_levelLeft > 0.015 || m_levelRight > 0.015);
    const float targetDemo = hasLiveAudio ? 0.0f : 1.0f;
    m_demoMix += (targetDemo - m_demoMix) * std::min(1.0f, dt * 4.5f);

    // Smooth 32-band spectrum + synthetic calm idle breath when paused.
    for (int i = 0; i < 32; ++i) {
        m_prevSpectrum[static_cast<size_t>(i)] = m_smoothSpectrum[static_cast<size_t>(i)];
        const float fi = static_cast<float>(i) / 31.0f;
        // Musical idle wave (gentle pulsing bass + harmonic shimmer) so idle display stays alive.
        const float idleWave = 0.14f
            + 0.24f * std::pow(0.5f + 0.5f * std::sin(m_time * 2.1f - fi * 5.5f), 2.0f) * (1.0f - 0.4f * fi)
            + 0.16f * (0.5f + 0.5f * std::sin(m_time * 3.7f + fi * 11.0f))
            + 0.12f * std::pow(0.5f + 0.5f * std::sin(m_time * 1.45f), 4.0f) * std::exp(-fi * 3.2f);
        const float target = m_targetSpectrum[static_cast<size_t>(i)] * (1.0f - m_demoMix)
                             + idleWave * m_demoMix;
        const float cur = m_smoothSpectrum[static_cast<size_t>(i)];
        const float coeff = (target > cur) ? std::min(1.0f, dt * 28.0f) : std::min(1.0f, dt * 10.0f);
        m_smoothSpectrum[static_cast<size_t>(i)] = cur + (target - cur) * coeff;

        // Gravity-accelerated peak hold.
        if (m_smoothSpectrum[static_cast<size_t>(i)] >= m_peakHold[static_cast<size_t>(i)]) {
            m_peakHold[static_cast<size_t>(i)] = m_smoothSpectrum[static_cast<size_t>(i)];
            m_peakVel[static_cast<size_t>(i)] = 0.0f;
        } else {
            m_peakVel[static_cast<size_t>(i)] += dt * 1.15f;
            m_peakHold[static_cast<size_t>(i)] = std::max(
                m_smoothSpectrum[static_cast<size_t>(i)],
                m_peakHold[static_cast<size_t>(i)] - m_peakVel[static_cast<size_t>(i)] * dt);
        }
    }

    // Band energies: bass (0..4), mid (5..15), treble (16..31).
    float bass = 0.0f, mid = 0.0f, treble = 0.0f;
    for (int i = 0; i < 5; ++i) bass += m_smoothSpectrum[static_cast<size_t>(i)];
    for (int i = 5; i < 16; ++i) mid += m_smoothSpectrum[static_cast<size_t>(i)];
    for (int i = 16; i < 32; ++i) treble += m_smoothSpectrum[static_cast<size_t>(i)];
    m_bass = bass / 5.0f;
    m_mid = mid / 11.0f;
    m_treble = treble / 16.0f;

    // Stereo VU smoothing (with gentle idle pulse when paused).
    const float idleVuL = 0.25f + 0.28f * std::pow(0.5f + 0.5f * std::sin(m_time * 2.1f), 2.0f);
    const float idleVuR = 0.25f + 0.28f * std::pow(0.5f + 0.5f * std::sin(m_time * 2.1f + 0.45f), 2.0f);
    const float targetL = static_cast<float>(m_levelLeft) * (1.0f - m_demoMix) + idleVuL * m_demoMix;
    const float targetR = static_cast<float>(m_levelRight) * (1.0f - m_demoMix) + idleVuR * m_demoMix;
    m_smoothLeft += (targetL - m_smoothLeft) * std::min(1.0f, dt * 18.0f);
    m_smoothRight += (targetR - m_smoothRight) * std::min(1.0f, dt * 18.0f);
    m_vuPeakLeft = std::max(m_smoothLeft, m_vuPeakLeft - dt * 0.45f);
    m_vuPeakRight = std::max(m_smoothRight, m_vuPeakRight - dt * 0.45f);

    // Beat & snare onset detector.
    m_avgBass += (m_bass - m_avgBass) * std::min(1.0f, dt * 2.5f);
    m_avgSnare += (m_mid - m_avgSnare) * std::min(1.0f, dt * 3.0f);
    m_beatPulse = std::max(0.0f, m_beatPulse - dt * 3.2f);
    m_snarePulse = std::max(0.0f, m_snarePulse - dt * 4.0f);

    const float bassThreshold = std::max(0.22f, m_avgBass * 1.24f + 0.045f);
    if (m_bass > bassThreshold && m_beatCooldown <= 0.0f) {
        m_beatPulse = std::clamp((m_bass - m_avgBass) * 3.8f + 0.45f, 0.45f, 1.0f);
        m_beatCooldown = 0.22f;

        // Spawn expanding shockwave ring (used by Reactor & Spectrum).
        auto &sw = m_shockwaves[static_cast<size_t>(m_nextShockwave)];
        m_nextShockwave = (m_nextShockwave + 1) % static_cast<int>(m_shockwaves.size());
        sw.radius = 2.0f;
        sw.speed = 24.0f + m_bass * 26.0f;
        sw.life = 1.0f;
        sw.colorT = std::fmod(m_time * 0.19f + m_treble, 1.0f);

        // Trigger sonar sweep for Cascade.
        m_sonarY = 0.0f;
    }

    if (m_mid > std::max(0.24f, m_avgSnare * 1.28f + 0.04f))
        m_snarePulse = std::max(m_snarePulse, 0.85f);

    // Determine phosphor persistence decay per visualizer mode.
    float decay = 0.72f;
    switch (m_styleIndex) {
    case 0: decay = 0.56f; break; // Spectrum: crisp responsive bars
    case 1: decay = 0.78f; break; // Reactor: glowing shockwave trails
    case 2: decay = 0.45f; break; // Terrain: sharp 3D wireframe horizon
    case 3: decay = 0.40f; break; // Plasma: crisp live field
    case 4: decay = 0.80f; break; // Galaxy: silky warp trails
    case 5: decay = 0.68f; break; // Waveform: glowing phosphor scope
    case 6: decay = 0.84f; break; // Sparks: long firework trails
    case 7: decay = 0.76f; break; // Cascade: luminous digital rain
    default: break;
    }
    // Frame-rate independent decay
    const float frameDecay = std::pow(decay, dt * 60.0f);
    clearStage(frameDecay);

    // Compute layout bands (unified full-screen HUD vs compact embedded).
    const bool showHud = !m_compact && m_rows >= 26 && m_cols >= 36;
    const int stageY0 = showHud ? 11 : 0;
    const int stageH = showHud ? std::max(8, m_rows - 20) : m_rows;

    // Render active visualizer into [stageY0, stageY0 + stageH).
    switch (m_styleIndex) {
    case 0: renderSpectrum(stageY0, stageH, dt); break;
    case 1: renderReactor(stageY0, stageH, dt); break;
    case 2: renderTerrain(stageY0, stageH, dt); break;
    case 3: renderPlasma(stageY0, stageH, dt); break;
    case 4: renderGalaxy(stageY0, stageH, dt); break;
    case 5: renderWaveform(stageY0, stageH, dt); break;
    case 6: renderSparks(stageY0, stageH, dt); break;
    case 7: renderCascade(stageY0, stageH, dt); break;
    default: renderSpectrum(stageY0, stageH, dt); break;
    }

    // Render unified HUD chrome directly onto the exact same physical dot grid.
    if (showHud) {
        // Clear HUD rows cleanly so visualizer trails don't muddy marquee/footer legibility.
        auto clearRows = [&](int r0, int r1) {
            const int a = std::max(0, r0);
            const int b = std::min(m_rows, r1);
            for (int r = a; r < b; ++r) {
                for (int c = 0; c < m_cols; ++c)
                    m_cells[static_cast<size_t>(r * m_cols + c)].intensity = 0.0f;
            }
        };
        clearRows(0, 11);
        clearRows(stageY0 + stageH, m_rows);

        m_marqueeColOffset += dt * 11.5f;
        renderMarquee(1, 7);
        renderStereoVuRail(9);
        renderProgressRail(m_rows - 8);
        renderFooter(m_rows - 6);
    }
}

void DotMatrixDisplay::renderMarquee(int topRow, int rows) {
    if (rows < 7 || m_normalizedMarquee.isEmpty())
        return;

    const int charAdv = 6;
    const int stripCols = static_cast<int>(m_normalizedMarquee.size()) * charAdv;
    if (stripCols <= 0)
        return;

    const float offset = std::fmod(m_marqueeColOffset, static_cast<float>(stripCols));
    const int baseShift = static_cast<int>(std::floor(offset));
    const float frac = offset - static_cast<float>(baseShift);
    // Smooth sub-dot S-curve crossfade so text glides like butter while locked to physical LEDs.
    const float smoothFrac = frac * frac * (3.0f - 2.0f * frac);

    const float beatGlow = 0.88f + 0.12f * m_beatPulse;

    auto sampleStripBit = [&](int stripCol, int r) -> bool {
        const int wrapped = ((stripCol % stripCols) + stripCols) % stripCols;
        const int ci = wrapped / charAdv;
        const int lc = wrapped % charAdv;
        if (lc >= 5)
            return false;
        const char ch = m_normalizedMarquee.at(ci).toLatin1();
        const Glyph5x7 g = lookup5x7(ch);
        return ((g.rows[static_cast<size_t>(r)] >> (4 - lc)) & 1) != 0;
    };

    for (int c = 1; c < m_cols - 1; ++c) {
        // Gentle bezel fade on extreme 2 edge columns.
        float edge = 1.0f;
        if (c == 1 || c == m_cols - 2)
            edge = 0.45f;
        else if (c == 2 || c == m_cols - 3)
            edge = 0.78f;

        const int s0 = baseShift + c;
        const int s1 = s0 + 1;
        for (int r = 0; r < 7; ++r) {
            const float a = sampleStripBit(s0, r) ? 1.0f : 0.0f;
            const float b = sampleStripBit(s1, r) ? 1.0f : 0.0f;
            const float v = a * (1.0f - smoothFrac) + b * smoothFrac;
            if (v > 0.04f) {
                // Slight horizontal shimmer across marquee using accent -> warm foreground on beat.
                RGB col = m_accentRgb;
                if (m_beatPulse > 0.35f) {
                    const float mix = (m_beatPulse - 0.35f) * 0.42f;
                    col.r = col.r + (m_fgRgb.r - col.r) * mix;
                    col.g = col.g + (m_fgRgb.g - col.g) * mix;
                    col.b = col.b + (m_fgRgb.b - col.b) * mix;
                }
                plotDot(c, topRow + r, col, v * beatGlow * edge, false);
            }
        }
    }
}

void DotMatrixDisplay::renderStereoVuRail(int row) {
    if (row < 0 || row >= m_rows || m_cols < 8)
        return;

    const int midL = (m_cols - 1) / 2;
    const int midR = m_cols / 2;
    const int halfSpan = std::max(1, midL - 1);

    const int litL = static_cast<int>(std::round(m_smoothLeft * static_cast<float>(halfSpan)));
    const int litR = static_cast<int>(std::round(m_smoothRight * static_cast<float>(halfSpan)));
    const int peakL = static_cast<int>(std::round(m_vuPeakLeft * static_cast<float>(halfSpan)));
    const int peakR = static_cast<int>(std::round(m_vuPeakRight * static_cast<float>(halfSpan)));

    for (int c = 1; c < m_cols - 1; ++c) {
        plotDot(c, row, m_ramp[0], 0.15f, false);
    }

    for (int d = 0; d <= litL; ++d) {
        const float t = static_cast<float>(d) / static_cast<float>(halfSpan);
        plotDot(midL - d, row, samplePalette(0.25f + t * 0.72f), 0.72f + 0.25f * t, false);
    }
    for (int d = 0; d <= litR; ++d) {
        const float t = static_cast<float>(d) / static_cast<float>(halfSpan);
        plotDot(midR + d, row, samplePalette(0.25f + t * 0.72f), 0.72f + 0.25f * t, false);
    }

    if (peakL > 1)
        plotDot(midL - peakL, row, m_fgRgb, 0.95f, false);
    if (peakR > 1)
        plotDot(midR + peakR, row, m_fgRgb, 0.95f, false);
}

void DotMatrixDisplay::renderProgressRail(int row) {
    if (row < 0 || row >= m_rows || m_cols < 8)
        return;

    const int startC = 2;
    const int endC = m_cols - 3;
    const int span = std::max(1, endC - startC);
    const int headC = startC + static_cast<int>(std::round(static_cast<float>(m_progress) * static_cast<float>(span)));

    for (int c = startC; c <= endC; ++c) {
        if (c < headC) {
            const float t = static_cast<float>(c - startC) / static_cast<float>(span);
            plotDot(c, row, samplePalette(0.35f + 0.4f * t), 0.68f, false);
        } else if (c == headC) {
            plotDot(c, row, m_fgRgb, 0.96f, false);
        } else {
            plotDot(c, row, m_ramp[0], 0.16f, false);
        }
    }
}

void DotMatrixDisplay::drawPlayPauseIcon3x5(int startCol, int startRow, const RGB &color, float intensity) {
    static constexpr std::array<uint8_t, 5> kPlay = {0x4, 0x6, 0x7, 0x6, 0x4};
    static constexpr std::array<uint8_t, 5> kPause = {0x5, 0x5, 0x5, 0x5, 0x5};
    const auto &mask = m_playing ? kPlay : kPause;
    for (int r = 0; r < 5; ++r) {
        for (int c = 0; c < 3; ++c) {
            if ((mask[static_cast<size_t>(r)] >> (2 - c)) & 1)
                plotDot(startCol + c, startRow + r, color, intensity, false);
        }
    }
}

void DotMatrixDisplay::drawMiniText3x5(int startCol, int startRow, const QString &text,
                                       const RGB &color, float intensity) {
    int cursor = startCol;
    for (const QChar qc : text) {
        const char ch = qc.toUpper().toLatin1();
        if (ch == ' ') {
            cursor += 2;
            continue;
        }
        const Glyph3x5 g = lookup3x5(ch);
        for (int r = 0; r < 5; ++r) {
            for (int c = 0; c < 3; ++c) {
                if ((g.rows[static_cast<size_t>(r)] >> (2 - c)) & 1)
                    plotDot(cursor + c, startRow + r, color, intensity, false);
            }
        }
        cursor += 4;
    }
}

void DotMatrixDisplay::renderFooter(int topRow) {
    if (topRow < 0 || topRow + 4 >= m_rows || m_cols < 24)
        return;

    // Left: play/pause LED glyph + time readout (e.g. "01:42 / 04:18")
    drawPlayPauseIcon3x5(2, topRow, m_accentRgb, 0.85f);
    drawMiniText3x5(7, topRow, m_timeText, m_fgRgb, 0.62f);

    int timeCols = 7;
    for (const QChar qc : m_timeText)
        timeCols += (qc == QLatin1Char(' ')) ? 2 : 4;

    // Right: mode index + name (flashes bright accent for ~1.5s when switched via `v`, bar, or IPC).
    const QString modeLabel = QString::number(m_styleIndex + 1) + QStringLiteral("/")
                              + QString::number(ModeCount) + QStringLiteral(" ") + modeName(m_styleIndex);
    int labelCols = 0;
    for (const QChar qc : modeLabel)
        labelCols += (qc == QLatin1Char(' ')) ? 2 : 4;
    if (labelCols > 0)
        labelCols -= 1;

    const int rightStart = m_cols - 2 - labelCols;
    if (rightStart > timeCols + 2) {
        const RGB col = (m_modeFlash > 0.05f) ? m_accentRgb : m_fgRgb;
        const float inten = 0.60f + 0.38f * m_modeFlash;
        drawMiniText3x5(rightStart, topRow, modeLabel, col, inten);
    }
}

// ============================================================================
// MODE 0: SPECTRUM — Hi-Fi Horizon Cascade + Mirrored Floor + Peak Embers
// ============================================================================
void DotMatrixDisplay::renderSpectrum(int y0, int h, float dt) {
    const int margin = m_compact ? 1 : 2;
    const int usableW = std::max(16, m_cols - margin * 2);
    const int horizonY = y0 + static_cast<int>(std::round(static_cast<float>(h) * (m_compact ? 0.82f : 0.72f)));
    const int upH = std::max(4, horizonY - y0 - 1);
    const int downH = std::max(2, (y0 + h) - horizonY - 1);

    // Subtle radial beat ripple across the background of the spectrum stage.
    const float cx = static_cast<float>(m_cols) * 0.5f;
    const float cy = static_cast<float>(horizonY);
    for (auto &sw : m_shockwaves) {
        if (sw.life <= 0.01f)
            continue;
        sw.radius += sw.speed * dt;
        sw.life = std::max(0.0f, sw.life - dt * 0.9f);
        if (m_compact)
            continue;
        const RGB swCol = samplePalette(sw.colorT);
        const int steps = std::min(140, static_cast<int>(sw.radius * 4.0f));
        for (int i = 0; i < steps; ++i) {
            const float a = (kPi * static_cast<float>(i)) / static_cast<float>(std::max(1, steps));
            const int px = static_cast<int>(std::round(cx + std::cos(a) * sw.radius * 1.4f));
            const int py = static_cast<int>(std::round(cy - std::sin(a) * sw.radius * 0.85f));
            if (py >= y0 && py < horizonY)
                plotDot(px, py, swCol, sw.life * 0.32f);
        }
    }

    // Horizon baseline glow.
    for (int c = margin; c < m_cols - margin; ++c) {
        const float xf = static_cast<float>(c - margin) / static_cast<float>(usableW);
        plotDot(c, horizonY, samplePalette(xf), 0.34f + 0.22f * m_beatPulse);
    }

    // 32 harmonic LED bar columns with 1-dot dark channels (on wide displays).
    const int bands = 32;
    const float colPerBand = static_cast<float>(usableW) / static_cast<float>(bands);
    const bool drawGaps = colPerBand >= 2.6f;

    for (int b = 0; b < bands; ++b) {
        const float val = m_smoothSpectrum[static_cast<size_t>(b)];
        const float peak = m_peakHold[static_cast<size_t>(b)];
        const int cStart = margin + static_cast<int>(std::floor(static_cast<float>(b) * colPerBand));
        int cEnd = margin + static_cast<int>(std::floor(static_cast<float>(b + 1) * colPerBand));
        if (drawGaps && cEnd - cStart >= 2)
            cEnd -= 1;
        cEnd = std::max(cStart + 1, std::min(m_cols - margin, cEnd));

        const int barH = std::max(1, static_cast<int>(std::round(val * static_cast<float>(upH))));
        const int peakRow = horizonY - std::max(1, static_cast<int>(std::round(peak * static_cast<float>(upH))));
        const int refH = std::max(0, static_cast<int>(std::round(val * static_cast<float>(downH) * 0.88f)));

        for (int c = cStart; c < cEnd; ++c) {
            // Upward luminous bar.
            for (int r = 0; r < barH; ++r) {
                const int py = horizonY - 1 - r;
                if (py < y0)
                    break;
                const float hf = static_cast<float>(r) / static_cast<float>(upH);
                const float colorT = std::clamp(0.12f + hf * 0.82f + static_cast<float>(b) / 128.0f, 0.0f, 1.0f);
                const float inten = 0.58f + 0.40f * hf + 0.10f * m_beatPulse;
                plotDot(c, py, samplePalette(colorT), inten);
            }

            // Floating hot peak ember.
            if (peak > 0.06f && peakRow >= y0 && peakRow < horizonY) {
                plotDot(c, peakRow, m_fgRgb, 0.96f);
            }

            // Soft mirrored floor reflection.
            for (int r = 1; r <= refH; ++r) {
                const int py = horizonY + r;
                if (py >= y0 + h)
                    break;
                const float rf = 1.0f - static_cast<float>(r) / static_cast<float>(std::max(1, downH));
                const float colorT = std::clamp(0.18f + (1.0f - rf) * 0.35f, 0.0f, 1.0f);
                plotDot(c, py, samplePalette(colorT), rf * 0.42f * (0.5f + val));
            }
        }
    }
}

// ============================================================================
// MODE 1: REACTOR — Rotating Polar Audio Turbine + Expanding Beat Shockwaves
// ============================================================================
void DotMatrixDisplay::renderReactor(int y0, int h, float dt) {
    const float cx = static_cast<float>(m_cols - 1) * 0.5f;
    const float cy = static_cast<float>(y0) + static_cast<float>(h - 1) * 0.5f;
    const float minR = std::min(static_cast<float>(m_cols) * 0.45f, static_cast<float>(h) * 0.46f);
    const float maxR = std::hypot(static_cast<float>(m_cols) * 0.52f, static_cast<float>(h) * 0.52f);

    // 1. Expanding Beat Shockwave Rings.
    for (auto &sw : m_shockwaves) {
        if (sw.life <= 0.01f)
            continue;
        sw.radius += sw.speed * dt;
        sw.life = std::max(0.0f, sw.life - dt * 0.72f);
        if (sw.radius > maxR) {
            sw.life = 0.0f;
            continue;
        }
        const RGB swCol = samplePalette(sw.colorT);
        const int steps = std::clamp(static_cast<int>(sw.radius * 6.5f), 24, 260);
        for (int i = 0; i < steps; ++i) {
            const float a = (kTwoPi * static_cast<float>(i)) / static_cast<float>(steps);
            const float px = cx + std::cos(a) * sw.radius;
            const float py = cy + std::sin(a) * sw.radius;
            if (py >= static_cast<float>(y0) && py < static_cast<float>(y0 + h))
                plotSoftDot(px, py, swCol, sw.life * 0.85f);
        }
    }

    // 2. Pulsing Sub-Bass Reactor Core.
    const float coreR = std::max(2.0f, minR * (0.20f + 0.14f * m_bass + 0.08f * m_beatPulse));
    const int rLim = static_cast<int>(std::ceil(coreR + 1.5f));
    for (int dy = -rLim; dy <= rLim; ++dy) {
        const int py = static_cast<int>(std::round(cy)) + dy;
        if (py < y0 || py >= y0 + h)
            continue;
        for (int dx = -rLim; dx <= rLim; ++dx) {
            const float d = std::hypot(static_cast<float>(dx), static_cast<float>(dy));
            if (d > coreR)
                continue;
            const float norm = d / coreR;
            const float ring = (norm > 0.72f) ? 0.95f : (0.30f + 0.45f * (1.0f - norm) * (0.5f + m_bass));
            const RGB col = (norm > 0.78f) ? m_fgRgb : samplePalette(0.45f + 0.45f * norm);
            plotDot(static_cast<int>(std::round(cx)) + dx, py, col, ring);
        }
    }

    // 3. 32-Band Rotating Radial Spectrum Corona (dual symmetry for hypnotic balance).
    const float spin = m_time * (0.42f + 0.55f * m_mid) + (m_smoothLeft - m_smoothRight) * 0.4f;
    const int spokes = 32;
    for (int i = 0; i < spokes; ++i) {
        // Mirror low->high->low around the ring so the turbine is balanced and lush.
        const int band = (i < 16) ? (i * 2) : ((31 - i) * 2 + 1);
        const float energy = m_smoothSpectrum[static_cast<size_t>(band)];
        const float angle = spin + (kTwoPi * static_cast<float>(i)) / static_cast<float>(spokes);
        const float rStart = coreR + 1.2f;
        const float rEnd = rStart + std::max(2.0f, (minR * 1.05f) * (0.18f + energy * 1.02f));
        const float ca = std::cos(angle);
        const float sa = std::sin(angle);
        const int steps = std::max(2, static_cast<int>(std::ceil(rEnd - rStart)));
        for (int s = 0; s <= steps; ++s) {
            const float frac = static_cast<float>(s) / static_cast<float>(steps);
            const float r = rStart + (rEnd - rStart) * frac;
            const float px = cx + ca * r;
            const float py = cy + sa * r;
            if (py < static_cast<float>(y0) || py >= static_cast<float>(y0 + h))
                continue;
            const RGB col = (s == steps && energy > 0.42f)
                ? m_fgRgb
                : samplePalette(std::clamp(0.15f + frac * 0.75f + static_cast<float>(band) / 80.0f, 0.0f, 1.0f));
            plotSoftDot(px, py, col, 0.55f + 0.45f * frac);
        }
    }

    // 4. Outer subtle orbital reticle ring + orbiting treble satellite sparks.
    if (!m_compact) {
        const float ringRx = minR * 1.48f;
        const float ringRy = minR * 0.96f;
        for (int i = 0; i < 64; ++i) {
            const float a = (kTwoPi * static_cast<float>(i)) / 64.0f + m_time * 0.12f;
            const float px = cx + std::cos(a) * ringRx;
            const float py = cy + std::sin(a) * ringRy;
            if (py >= static_cast<float>(y0) && py < static_cast<float>(y0 + h)) {
                const bool tick = (i % 8 == 0);
                plotDot(static_cast<int>(std::round(px)), static_cast<int>(std::round(py)),
                        tick ? m_accentRgb : m_ramp[0], tick ? (0.45f + 0.35f * m_beatPulse) : 0.18f);
            }
        }
    }
    const int sats = m_compact ? 6 : 12;
    for (int i = 0; i < sats; ++i) {
        const float fi = static_cast<float>(i) / static_cast<float>(sats);
        const float a = -m_time * (0.9f + 0.4f * fi) + fi * kTwoPi;
        const float rx = minR * (1.32f + 0.24f * m_treble);
        const float ry = minR * (0.86f + 0.18f * m_mid);
        const float px = cx + std::cos(a) * rx;
        const float py = cy + std::sin(a) * ry;
        if (py >= static_cast<float>(y0) && py < static_cast<float>(y0 + h))
            plotSoftDot(px, py, samplePalette(0.65f + 0.35f * fi), 0.76f + 0.24f * m_treble);
    }
}

// ============================================================================
// MODE 2: TERRAIN — 3D Scrolling Synthwave Audio Horizon + Pulsing Sun
// ============================================================================
void DotMatrixDisplay::renderTerrain(int y0, int h, float dt) {
    // Push a fresh live spectrum ridge slice periodically (faster on high energy).
    m_terrainAccum += dt * (1.0f + m_bass * 1.1f);
    constexpr float slicePeriod = 0.075f;
    while (m_terrainAccum >= slicePeriod) {
        m_terrainAccum -= slicePeriod;
        m_terrainHead = (m_terrainHead + 1) % TerrainDepth;
        auto &row = m_terrainHistory[static_cast<size_t>(m_terrainHead)];
        for (int b = 0; b < 32; ++b) {
            // Symmetrical valley-and-peaks profile: bass flanks + vocal center ridge!
            const int distFromCenter = std::abs(b - 15);
            const int mappedBand = std::clamp(distFromCenter * 2, 0, 31);
            const float raw = m_smoothSpectrum[static_cast<size_t>(mappedBand)];
            const float flankBoost = 0.55f + 0.70f * (static_cast<float>(distFromCenter) / 16.0f);
            row[static_cast<size_t>(b)] = std::clamp(raw * flankBoost, 0.02f, 1.0f);
        }
    }

    const float cx = static_cast<float>(m_cols - 1) * 0.5f;
    const float horizonY = static_cast<float>(y0) + static_cast<float>(h) * 0.34f;
    const float floorSpan = static_cast<float>(h) * 0.64f;

    // 1. Twinkling High-Frequency Stars above the horizon.
    if (!m_compact) {
        for (int i = 0; i < 24; ++i) {
            const float sx = std::fmod(static_cast<float>(i * 37 + 11), static_cast<float>(m_cols - 4)) + 2.0f;
            const float sy = static_cast<float>(y0) + std::fmod(static_cast<float>(i * 19 + 3), std::max(3.0f, horizonY - static_cast<float>(y0) - 2.0f));
            const float twinkle = 0.25f + 0.55f * (0.5f + 0.5f * std::sin(m_time * 3.1f + static_cast<float>(i) * 1.7f)) * (0.4f + m_treble);
            plotDot(static_cast<int>(sx), static_cast<int>(sy), m_fgRgb, twinkle);
        }
    }

    // 2. Retro Segmented Synthwave Dot-Matrix Sun behind the horizon.
    const float sunR = std::max(3.5f, static_cast<float>(h) * (0.27f + 0.04f * m_beatPulse));
    const float sunCy = horizonY - sunR * 0.12f;
    const int sunLim = static_cast<int>(std::ceil(sunR + 1.0f));
    for (int dy = -sunLim; dy <= sunLim; ++dy) {
        const int py = static_cast<int>(std::round(sunCy)) + dy;
        if (py < y0 || py > static_cast<int>(horizonY))
            continue;
        // Classic synthwave horizontal laser-slit cutouts across the lower half of the sun.
        const float relY = static_cast<float>(dy) / sunR; // -1 (top) .. +1 (bottom)
        if (relY > -0.22f && ((dy + 64) % 3 == 0))
            continue;
        for (int dx = -sunLim; dx <= sunLim; ++dx) {
            const float d = std::hypot(static_cast<float>(dx), static_cast<float>(dy));
            if (d > sunR)
                continue;
            const float vGrad = std::clamp(0.5f - static_cast<float>(dy) / (2.0f * sunR), 0.0f, 1.0f);
            const RGB sunCol = samplePalette(0.58f + 0.42f * vGrad);
            plotDot(static_cast<int>(std::round(cx)) + dx, py, sunCol, 0.78f + 0.22f * m_beatPulse);
        }
    }

    // 3. Perspective 3D Wireframe Audio Mountain Range (drawn back-to-front with occlusion!).
    const float subStep = m_terrainAccum / slicePeriod; // 0..1 smooth scroll between history slices

    for (int d = TerrainDepth - 1; d >= 0; --d) {
        // z runs from ~3.4 (far horizon) down to ~0.48 (near camera).
        const float depthPos = static_cast<float>(d) + (1.0f - subStep);
        const float z = 0.46f + depthPos * 0.135f;
        const float persp = 1.0f / z;
        const float depthFade = std::clamp(1.0f - (depthPos / static_cast<float>(TerrainDepth)) * 0.72f, 0.18f, 1.0f);

        const int sliceIdx = ((m_terrainHead - d) % TerrainDepth + TerrainDepth) % TerrainDepth;
        const auto &slice = m_terrainHistory[static_cast<size_t>(sliceIdx)];

        const float baseY = horizonY + floorSpan * 0.56f * persp;
        const float elevScale = static_cast<float>(h) * 0.58f * persp;

        int prevPx = -2;
        float prevPy = 0.0f;

        for (int c = 0; c < m_cols; ++c) {
            // Map screen column into perspective world X -> spectrum band [0..31].
            const float worldX = (static_cast<float>(c) - cx) / (static_cast<float>(m_cols) * 0.54f * persp);
            const float wrapped = std::clamp(worldX * 0.5f + 0.5f, 0.0f, 1.0f);
            const float bf = wrapped * 31.0f;
            const int b0 = static_cast<int>(bf);
            const int b1 = std::min(31, b0 + 1);
            const float frac = bf - static_cast<float>(b0);
            const float elev = slice[static_cast<size_t>(b0)] * (1.0f - frac)
                             + slice[static_cast<size_t>(b1)] * frac;

            const float py = baseY - elev * elevScale;
            const int iy = static_cast<int>(std::round(py));

            // Clear occluded dots directly beneath this nearer ridge for crisp 3D depth separation.
            for (int cyClear = std::max(y0, iy + 1); cyClear < y0 + h; ++cyClear) {
                auto &cell = m_cells[static_cast<size_t>(cyClear * m_cols + c)];
                cell.intensity *= 0.18f;
            }

            if (iy >= y0 && iy < y0 + h) {
                const float colorT = std::clamp(0.18f + elev * 0.72f + (1.0f - depthFade) * 0.25f, 0.0f, 1.0f);
                const RGB ridgeCol = (elev > 0.65f && depthFade > 0.6f) ? m_fgRgb : samplePalette(colorT);
                const float inten = depthFade * (0.52f + 0.48f * elev);
                plotDot(c, iy, ridgeCol, inten, false);
                if (prevPx == c - 1 && std::abs(py - prevPy) > 1.2f && std::abs(py - prevPy) < 12.0f) {
                    drawLine(static_cast<float>(prevPx), prevPy, static_cast<float>(c), py, ridgeCol, inten * 0.85f);
                }
            }
            prevPx = c;
            prevPy = py;
        }
    }
}

// ============================================================================
// MODE 3: PLASMA — Demoscene Audio-Warped Topographic Interference Field
// ============================================================================
void DotMatrixDisplay::renderPlasma(int y0, int h, float dt) {
    (void)dt;
    const float invW = 1.0f / static_cast<float>(std::max(1, m_cols));
    const float invH = 1.0f / static_cast<float>(std::max(1, h));
    const float t = m_time * (1.25f + 0.9f * m_bass);

    // Two orbiting focal emitters modulated by mids & treble.
    const float fx1 = 0.5f + 0.32f * std::sin(t * 0.73f) * (0.7f + 0.5f * m_mid);
    const float fy1 = 0.5f + 0.30f * std::cos(t * 0.59f) * (0.7f + 0.5f * m_bass);
    const float fx2 = 0.5f + 0.34f * std::cos(t * 0.61f + 1.4f);
    const float fy2 = 0.5f + 0.28f * std::sin(t * 0.83f + 0.7f);

    std::vector<float> colW1(static_cast<size_t>(m_cols));
    std::vector<float> colSpec(static_cast<size_t>(m_cols));
    std::vector<float> colDx1(static_cast<size_t>(m_cols));
    std::vector<float> colDx2(static_cast<size_t>(m_cols));
    for (int c = 0; c < m_cols; ++c) {
        const float nx = static_cast<float>(c) * invW;
        const int band = std::min(31, static_cast<int>(nx * 31.99f));
        const float spec = m_smoothSpectrum[static_cast<size_t>(band)];
        colSpec[static_cast<size_t>(c)] = spec;
        colW1[static_cast<size_t>(c)] = std::sin(nx * 9.5f + t + spec * 3.0f);
        colDx1[static_cast<size_t>(c)] = (nx - fx1) * 1.45f;
        colDx2[static_cast<size_t>(c)] = (nx - fx2) * 1.45f;
    }

    const float kMid = 13.0f + 5.0f * m_mid;
    const float kTreble = 11.0f + 6.0f * m_treble;

    for (int r = 0; r < h; ++r) {
        const float ny = static_cast<float>(r) * invH;
        const float dy1 = ny - fy1;
        const float dy2 = ny - fy2;
        const float dy1Sq = dy1 * dy1;
        const float dy2Sq = dy2 * dy2;
        const float w2 = std::sin(ny * 7.5f - t * 0.85f + m_bass * 2.4f);
        for (int c = 0; c < m_cols; ++c) {
            const float spec = colSpec[static_cast<size_t>(c)];
            const float dx1 = colDx1[static_cast<size_t>(c)];
            const float dx2 = colDx2[static_cast<size_t>(c)];
            const float d1 = std::sqrt(dx1 * dx1 + dy1Sq);
            const float d2 = std::sqrt(dx2 * dx2 + dy2Sq);

            const float w1 = colW1[static_cast<size_t>(c)];
            const float w3 = std::sin(d1 * kMid - t * 1.7f);
            const float w4 = std::cos(d2 * kTreble + t * 1.3f);

            const float field = (w1 + w2 + w3 + w4) * 0.25f; // [-1, 1]
            const float norm = 0.5f + 0.5f * field;

            // Create crisp luminous topographic contour bands so it pops on a dot matrix!
            const float contour = std::abs(std::sin(norm * kPi * 3.0f + m_beatPulse * 0.6f));
            const float crest = contour * std::sqrt(contour);
            const float inten = (0.14f + 0.74f * crest) * (0.62f + 0.48f * spec + 0.24f * m_beatPulse);

            if (inten > 0.14f) {
                const float colorT = std::fmod(norm * 0.95f + m_time * 0.05f + spec * 0.25f, 1.0f);
                plotDot(c, y0 + r, samplePalette(colorT), std::min(1.0f, inten), false);
            }
        }
    }
}

// ============================================================================
// MODE 4: GALAXY — 3D Beat-Warp Starfield + Rotating Spiral Audio Nebula
// ============================================================================
void DotMatrixDisplay::renderGalaxy(int y0, int h, float dt) {
    const float cx = static_cast<float>(m_cols - 1) * 0.5f
                     + std::sin(m_time * 0.55f) * static_cast<float>(m_cols) * 0.08f
                     + (m_smoothRight - m_smoothLeft) * static_cast<float>(m_cols) * 0.12f;
    const float cy = static_cast<float>(y0) + static_cast<float>(h - 1) * 0.5f
                     + std::cos(m_time * 0.43f) * static_cast<float>(h) * 0.07f;
    const float scale = std::min(static_cast<float>(m_cols), static_cast<float>(h)) * 0.55f;

    // 1. Rotating 3-Arm Spiral Audio Nebula at the galaxy core.
    const int arms = 3;
    const int armSteps = m_compact ? 22 : 42;
    const float swirl = m_time * (0.65f + 0.45f * m_mid);
    for (int arm = 0; arm < arms; ++arm) {
        const float armOffset = (kTwoPi * static_cast<float>(arm)) / static_cast<float>(arms);
        for (int s = 1; s <= armSteps; ++s) {
            const float sf = static_cast<float>(s) / static_cast<float>(armSteps);
            const int band = std::min(31, static_cast<int>(sf * 31.0f));
            const float energy = m_smoothSpectrum[static_cast<size_t>(band)];
            const float r = sf * scale * (0.72f + 0.45f * energy + 0.15f * m_beatPulse);
            const float theta = armOffset + sf * 3.8f + swirl;
            const float px = cx + std::cos(theta) * r * 1.25f;
            const float py = cy + std::sin(theta) * r * 0.78f;
            if (py >= static_cast<float>(y0) && py < static_cast<float>(y0 + h)) {
                const float inten = (1.0f - sf * 0.65f) * (0.35f + 0.65f * energy);
                plotSoftDot(px, py, samplePalette(std::clamp(0.18f + sf * 0.75f, 0.0f, 1.0f)), inten);
            }
        }
    }

    // 2. 3D Warp-Speed Starfield with Beat-Boosted Streaks.
    const float warpSpeed = (0.42f + m_bass * 1.35f + m_beatPulse * 1.75f);
    for (auto &star : m_stars) {
        const float oldPx = cx + (star.x / star.z) * scale;
        const float oldPy = cy + (star.y / star.z) * scale * 0.85f;

        star.z -= warpSpeed * dt;
        if (star.z <= 0.05f) {
            const float angle = randFloat() * kTwoPi;
            const float dist = 0.12f + randFloat() * 1.05f;
            star.x = std::cos(angle) * dist;
            star.y = std::sin(angle) * dist;
            star.z = 0.92f + randFloat() * 0.12f;
            star.colorT = randFloat();
            continue;
        }

        const float px = cx + (star.x / star.z) * scale;
        const float py = cy + (star.y / star.z) * scale * 0.85f;

        if (px < -4.0f || px > static_cast<float>(m_cols + 4)
            || py < static_cast<float>(y0 - 4) || py > static_cast<float>(y0 + h + 4)) {
            star.z = 0.04f; // Respawn next frame
            continue;
        }

        const float proximity = std::clamp(1.0f - star.z, 0.0f, 1.0f);
        const float bandBoost = m_smoothSpectrum[static_cast<size_t>(star.band)];
        const float inten = std::clamp(0.22f + proximity * 0.78f + bandBoost * 0.25f, 0.0f, 1.0f);
        const RGB col = (proximity > 0.78f) ? m_fgRgb : samplePalette(star.colorT);

        // Draw streak line when moving fast on bass/beats.
        const float streakDist = std::hypot(px - oldPx, py - oldPy);
        if (streakDist > 1.1f && streakDist < 16.0f) {
            const int steps = std::min(12, static_cast<int>(std::ceil(streakDist)));
            for (int k = 0; k <= steps; ++k) {
                const float f = static_cast<float>(k) / static_cast<float>(steps);
                const float lx = oldPx + (px - oldPx) * f;
                const float ly = oldPy + (py - oldPy) * f;
                if (ly >= static_cast<float>(y0) && ly < static_cast<float>(y0 + h))
                    plotSoftDot(lx, ly, col, inten * (0.30f + 0.70f * f));
            }
        } else if (py >= static_cast<float>(y0) && py < static_cast<float>(y0 + h)) {
            plotSoftDot(px, py, col, inten);
        }
    }
}

// ============================================================================
// MODE 5: WAVEFORM — 3-Layer Harmonic Audio Ribbons + Stereo Lissajous Orbit
// ============================================================================
void DotMatrixDisplay::renderWaveform(int y0, int h, float dt) {
    (void)dt;
    const float cy = static_cast<float>(y0) + static_cast<float>(h - 1) * 0.5f;
    const float ampMax = static_cast<float>(h) * 0.44f;

    // 3 phase-shifted harmonic audio ribbons constructed from live bass, mid, and treble bands.
    struct Layer {
        int bandStart;
        int bandEnd;
        float freqScale;
        float speed;
        float colorT;
        float alpha;
    };
    static constexpr Layer layers[3] = {
        {0, 6, 1.8f, 2.2f, 0.18f, 0.72f},   // Bass swell (cool blue/cyan)
        {6, 18, 3.6f, -3.1f, 0.52f, 0.94f}, // Melodic mid ribbon (accent)
        {18, 32, 6.8f, 4.7f, 0.84f, 0.78f}, // Treble shimmer (magenta/warm)
    };

    for (const auto &layer : layers) {
        const RGB col = samplePalette(layer.colorT);
        float prevY = cy;
        for (int c = 0; c < m_cols; ++c) {
            const float nx = static_cast<float>(c) / static_cast<float>(std::max(1, m_cols - 1));
            const float env = std::sin(nx * kPi); // Taper cleanly at screen edges.
            const float bFloat = static_cast<float>(layer.bandStart)
                                 + nx * static_cast<float>(layer.bandEnd - layer.bandStart - 1);
            const int b0 = std::clamp(static_cast<int>(bFloat), 0, 31);
            const int b1 = std::min(31, b0 + 1);
            const float frac = bFloat - static_cast<float>(b0);
            const float bandMag = m_smoothSpectrum[static_cast<size_t>(b0)] * (1.0f - frac)
                                + m_smoothSpectrum[static_cast<size_t>(b1)] * frac;

            const float wave = std::sin(nx * kTwoPi * layer.freqScale + m_time * layer.speed)
                             + 0.45f * std::sin(nx * kTwoPi * (layer.freqScale * 1.9f) - m_time * layer.speed * 1.3f);
            const float y = cy + wave * ampMax * (0.14f + bandMag * 0.86f) * (0.35f + 0.65f * env);

            // Soft glowing vertical fill toward centerline for lush audiophile depth.
            const int iy = std::clamp(static_cast<int>(std::round(y)), y0, y0 + h - 1);
            const int icy = static_cast<int>(std::round(cy));
            const int yMin = std::min(iy, icy);
            const int yMax = std::max(iy, icy);
            const float span = static_cast<float>(std::max(1, yMax - yMin));
            for (int ry = yMin; ry <= yMax; ++ry) {
                const float distFromWave = static_cast<float>(std::abs(ry - iy)) / span;
                const float fillInten = (1.0f - distFromWave) * 0.30f * layer.alpha;
                if (fillInten > 0.05f)
                    plotDot(c, ry, col, fillInten);
            }

            if (c > 0)
                drawLine(static_cast<float>(c - 1), prevY, static_cast<float>(c), y, col, layer.alpha);
            else
                plotDot(c, iy, col, layer.alpha);
            prevY = y;
        }
    }

    // Center Stereo Lissajous Orbit (dances with L/R stereo imaging & beat pulse).
    if (!m_compact) {
        const float cx = static_cast<float>(m_cols - 1) * 0.5f;
        const float rx = static_cast<float>(h) * (0.28f + 0.20f * m_smoothLeft + 0.10f * m_beatPulse);
        const float ry = static_cast<float>(h) * (0.24f + 0.20f * m_smoothRight + 0.10f * m_beatPulse);
        const float phase = m_time * 1.4f + (m_smoothLeft - m_smoothRight) * 2.2f;
        constexpr int lSteps = 96;
        for (int i = 0; i < lSteps; ++i) {
            const float a = (kTwoPi * static_cast<float>(i)) / static_cast<float>(lSteps);
            const float lx = cx + std::sin(a * 3.0f + phase) * rx;
            const float ly = cy + std::sin(a * 2.0f + m_time * 0.7f) * ry;
            if (ly >= static_cast<float>(y0) && ly < static_cast<float>(y0 + h)) {
                const float t = static_cast<float>(i) / static_cast<float>(lSteps);
                plotSoftDot(lx, ly, (m_beatPulse > 0.45f) ? m_fgRgb : samplePalette(t), 0.72f + 0.26f * m_beatPulse);
            }
        }
    }
}

// ============================================================================
// MODE 6: SPARKS — Physics Particle Fountains + Beat-Triggered Fireworks
// ============================================================================
void DotMatrixDisplay::renderSparks(int y0, int h, float dt) {
    const float floorY = static_cast<float>(y0 + h - 1);
    const float gravity = static_cast<float>(h) * 1.25f;

    // 1. Spawn column fountain sparks whenever any FFT band surges.
    for (int b = 0; b < 32; ++b) {
        const float cur = m_smoothSpectrum[static_cast<size_t>(b)];
        const float prev = m_prevSpectrum[static_cast<size_t>(b)];
        const float rise = cur - prev;
        if ((rise > 0.03f || (cur > 0.36f && randFloat() < cur * 0.45f)) && m_particles.size() < 240) {
            Particle p;
            p.x = (static_cast<float>(b) + 0.5f) / 32.0f * static_cast<float>(m_cols - 2) + 1.0f;
            p.y = floorY - 0.5f;
            p.vx = (randFloat() - 0.5f) * 14.0f;
            p.vy = -static_cast<float>(h) * (0.65f + cur * 0.95f + randFloat() * 0.25f);
            p.maxLife = 0.85f + randFloat() * 0.95f;
            p.life = p.maxLife;
            p.colorT = static_cast<float>(b) / 31.0f;
            m_particles.push_back(p);
        }
    }

    // 2. Detonate a radial firework burst on strong beat kicks!
    if (m_beatPulse > 0.78f && m_particles.size() < 210) {
        const float bx = static_cast<float>(m_cols) * (0.20f + randFloat() * 0.60f);
        const float by = static_cast<float>(y0) + static_cast<float>(h) * (0.22f + randFloat() * 0.35f);
        const float baseCol = randFloat();
        const int burstCount = m_compact ? 14 : 26;
        for (int k = 0; k < burstCount && m_particles.size() < 240; ++k) {
            const float a = (kTwoPi * static_cast<float>(k)) / static_cast<float>(burstCount) + randFloat() * 0.15f;
            const float spd = static_cast<float>(h) * (0.35f + randFloat() * 0.55f);
            Particle p;
            p.x = bx;
            p.y = by;
            p.vx = std::cos(a) * spd * 1.25f;
            p.vy = std::sin(a) * spd;
            p.maxLife = 0.75f + randFloat() * 0.75f;
            p.life = p.maxLife;
            p.colorT = std::fmod(baseCol + randFloat() * 0.28f, 1.0f);
            m_particles.push_back(p);
        }
    }

    // 3. Subtle glowing launch pad spectrum along the bottom floor.
    for (int c = 1; c < m_cols - 1; ++c) {
        const int band = std::min(31, (c * 32) / std::max(1, m_cols));
        const float val = m_smoothSpectrum[static_cast<size_t>(band)];
        plotDot(c, y0 + h - 1, samplePalette(static_cast<float>(band) / 31.0f), 0.20f + 0.70f * val);
    }

    // 4. Integrate physics & plot particles with glowing heads.
    size_t writeIdx = 0;
    for (size_t i = 0; i < m_particles.size(); ++i) {
        Particle p = m_particles[i];
        const float ox = p.x;
        const float oy = p.y;
        p.vy += gravity * dt;
        p.vx *= std::pow(0.985f, dt * 60.0f);
        p.x += p.vx * dt;
        p.y += p.vy * dt;
        p.life -= dt;

        // Soft floor bounce for lively sparks.
        if (p.y > floorY) {
            p.y = floorY;
            p.vy = -p.vy * 0.42f;
            p.vx *= 0.78f;
        }
        if (p.x < 1.0f || p.x > static_cast<float>(m_cols - 2)) {
            p.vx = -p.vx * 0.6f;
            p.x = std::clamp(p.x, 1.0f, static_cast<float>(m_cols - 2));
        }

        if (p.life > 0.02f) {
            const float frac = std::clamp(p.life / p.maxLife, 0.0f, 1.0f);
            const RGB col = (frac > 0.90f) ? m_fgRgb : samplePalette(p.colorT);
            if (p.y >= static_cast<float>(y0) && p.y <= floorY) {
                drawLine(ox, std::clamp(oy, static_cast<float>(y0), floorY), p.x, p.y, col, frac * 0.92f);
                plotSoftDot(p.x, p.y, col, std::min(1.0f, frac + 0.25f));
            }
            m_particles[writeIdx++] = p;
        }
    }
    m_particles.resize(writeIdx);
}

// ============================================================================
// MODE 7: CASCADE — FFT-Driven Digital Rain Waterfall + Beat Sonar Sweeps
// ============================================================================
void DotMatrixDisplay::renderCascade(int y0, int h, float dt) {
    if (static_cast<int>(m_rain.size()) != m_cols)
        return;

    // Advance beat-triggered horizontal sonar wave across the rain.
    if (m_sonarY >= 0.0f && m_sonarY < static_cast<float>(h + 4))
        m_sonarY += dt * static_cast<float>(h) * 1.65f;

    for (int c = 0; c < m_cols; ++c) {
        // Mirror frequency spectrum gracefully from center or left-to-right.
        const int band = std::min(31, (c * 32) / std::max(1, m_cols));
        const float energy = m_smoothSpectrum[static_cast<size_t>(band)];
        auto &drop = m_rain[static_cast<size_t>(c)];

        const float speed = drop.speed * (0.45f + energy * 1.9f + m_beatPulse * 0.6f);
        drop.y += speed * dt;
        const float tailLen = drop.length * (0.55f + energy * 1.15f);

        if (drop.y - tailLen > static_cast<float>(h)) {
            drop.y = -randFloat() * 6.0f;
            drop.speed = 9.0f + randFloat() * 14.0f;
            drop.length = 6.0f + randFloat() * 14.0f;
        }

        const int headR = static_cast<int>(std::floor(drop.y));
        const int maxTail = static_cast<int>(std::ceil(tailLen));

        for (int t = 0; t <= maxTail; ++t) {
            const int r = headR - t;
            if (r < 0 || r >= h)
                continue;
            const float tf = 1.0f - static_cast<float>(t) / static_cast<float>(std::max(1, maxTail));
            const float flicker = 0.82f + 0.18f * std::sin(m_time * 14.0f + drop.phase + static_cast<float>(r) * 2.1f);
            float inten = std::pow(tf, 1.35f) * (0.42f + 0.58f * energy) * flicker;

            // Sonar scanline ignites passing droplets!
            const float sonarDist = std::abs(static_cast<float>(r) - m_sonarY);
            const bool sonarHit = (m_sonarY >= 0.0f && m_sonarY < static_cast<float>(h) && sonarDist < 1.8f);
            if (sonarHit)
                inten = std::min(1.0f, inten + (1.0f - sonarDist / 1.8f) * 0.55f);

            const RGB col = (t == 0)
                ? m_fgRgb
                : sonarHit
                ? m_accentRgb
                : samplePalette(std::clamp(0.10f + tf * 0.52f + static_cast<float>(band) / 96.0f, 0.0f, 1.0f));
            plotDot(c, y0 + r, col, inten);
        }
    }
}

// ============================================================================
// GPU SCENE GRAPH RENDERER (1 Single Textured Quad — Works on GL, Vulkan & SW)
// ============================================================================
QSGNode *DotMatrixDisplay::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *) {
    m_framePending.store(false, std::memory_order_release);

    auto *node = static_cast<QSGSimpleTextureNode *>(oldNode);
    if (!node) {
        node = new QSGSimpleTextureNode();
        node->setOwnsTexture(true);
        node->setFiltering(QSGTexture::Linear);
        m_frameDirty = true;
    }

    if (!m_frameDirty && node->texture()) {
        node->setRect(boundingRect());
        return node;
    }

    m_frameDirty = false;
    renderFrameImage();
    if (!m_frameImage.isNull() && window()) {
        node->setTexture(window()->createTextureFromImage(m_frameImage, QQuickWindow::TextureIsOpaque));
        node->setRect(boundingRect());
    }
    return node;
}
