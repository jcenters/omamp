#include "balamdisplay.h"
#include "balam_banks.h"

#include <QQuickWindow>
#include <QSGSimpleTextureNode>
#include <QQmlEngine>
#include <algorithm>
#include <cmath>

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 2.0f * kPi;

const std::array<uint32_t, 65536> &colorLut() {
    static const std::array<uint32_t, 65536> lut = []() {
        std::array<uint32_t, 65536> table{};
        for (uint32_t ci = 0; ci < 65536; ++ci)
            table[ci] = balam::chromaToRgba(static_cast<uint16_t>(ci));
        return table;
    }();
    return lut;
}

inline uint8_t makeChroma(float cx, float cy) {
    const float wx = std::fmod(std::fmod(cx, 16.0f) + 16.0f, 16.0f);
    const float wy = std::fmod(std::fmod(cy, 16.0f) + 16.0f, 16.0f);
    const uint8_t c1 = static_cast<uint8_t>(std::clamp(static_cast<int>(wx), 0, 15));
    const uint8_t c2 = static_cast<uint8_t>(std::clamp(static_cast<int>(wy), 0, 15));
    return static_cast<uint8_t>((c1 << 4) | c2);
}

inline uint16_t packPixel(uint8_t chroma, uint8_t intensity) {
    return static_cast<uint16_t>((static_cast<uint16_t>(chroma) << 8) | intensity);
}

inline float nextRand(uint32_t &state) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return static_cast<float>(state & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
}

struct Vec3 {
    float x, y, z;
};

inline Vec3 rotate3D(Vec3 v, float ax, float ay, float az) {
    const float cx = std::cos(ax), sx = std::sin(ax);
    const float cy = std::cos(ay), sy = std::sin(ay);
    const float cz = std::cos(az), sz = std::sin(az);
    // Rotate X
    const float y1 = v.y * cx - v.z * sx;
    const float z1 = v.y * sx + v.z * cx;
    // Rotate Y
    const float x2 = v.x * cy + z1 * sy;
    const float z2 = -v.x * sy + z1 * cy;
    // Rotate Z
    return {x2 * cz - y1 * sz, x2 * sz + y1 * cz, z2};
}

} // namespace

BalamDisplay::BalamDisplay(QQuickItem *parent)
    : QQuickItem(parent)
    , m_fbFront(kWidth * kHeight, 0)
    , m_fbBack(kWidth * kHeight, 0)
    , m_image(kWidth, kHeight, QImage::Format_RGBA8888) {
    setFlag(ItemHasContents, true);
    if (!m_image.isNull())
        m_image.fill(Qt::black);

    initStarsAndParticles();

    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, &BalamDisplay::onTick);
    m_clock.start();

    stepFrame(1.0f / 60.0f);
}

BalamDisplay::~BalamDisplay() {
    m_timer.stop();
}

void BalamDisplay::registerQmlType() {
    qmlRegisterType<BalamDisplay>("Omamp", 1, 0, "BalamDisplay");
}

uint32_t BalamDisplay::chromaToRgba(uint16_t ci) {
    return colorLut()[ci];
}

void BalamDisplay::setActive(bool v) {
    if (m_active == v)
        return;
    m_active = v;
    emit activeChanged();
    updateTimerState();
}

void BalamDisplay::setCompact(bool v) {
    if (m_compact == v)
        return;
    m_compact = v;
    emit compactChanged();
    updateTimerState();
}

void BalamDisplay::setPlaying(bool v) {
    if (m_playing == v)
        return;
    m_playing = v;
    emit playingChanged();
}

void BalamDisplay::setSpectrum(const QVariantList &v) {
    m_spectrumList = v;
    const int n = std::min<int>(v.size(), static_cast<int>(m_spectrum.size()));
    for (int i = 0; i < n; ++i)
        m_spectrum[i] = std::clamp(static_cast<float>(v[i].toDouble()), 0.0f, 1.0f);
    for (int i = n; i < static_cast<int>(m_spectrum.size()); ++i)
        m_spectrum[i] = 0.0f;
    emit spectrumChanged();
}

void BalamDisplay::setLevelLeft(double v) {
    const double clamped = std::clamp(v, 0.0, 1.0);
    if (std::abs(m_levelLeft - clamped) < 1e-4)
        return;
    m_levelLeft = clamped;
    emit levelsChanged();
}

void BalamDisplay::setLevelRight(double v) {
    const double clamped = std::clamp(v, 0.0, 1.0);
    if (std::abs(m_levelRight - clamped) < 1e-4)
        return;
    m_levelRight = clamped;
    emit levelsChanged();
}

void BalamDisplay::setBank(int b) {
    const int clamped = ((b - 1) % balam::kBankCount + balam::kBankCount) % balam::kBankCount + 1;
    if (m_bank == clamped)
        return;
    m_bank = clamped;
    resetSceneBuffers();
    emit presetChanged();
    update();
}

void BalamDisplay::setEffect(int e) {
    const int clamped = ((e - 1) % balam::kEffectsPerBank + balam::kEffectsPerBank) % balam::kEffectsPerBank + 1;
    if (m_effect == clamped)
        return;
    m_effect = clamped;
    resetSceneBuffers();
    emit presetChanged();
    update();
}

QString BalamDisplay::presetCode() const {
    if (m_bank == 10)
        return QStringLiteral("SECRET 10-%1").arg(m_effect);
    return QStringLiteral("BANK %1-%2").arg(m_bank).arg(m_effect);
}

QString BalamDisplay::presetSummary() const {
    const auto &layers = balam::kBanks[m_bank - 1][m_effect - 1].layers;
    QStringList parts;
    auto addUnique = [&](const QString &name) {
        if (!parts.contains(name))
            parts.append(name);
    };
    for (const auto &s : layers) {
        switch (s.kind) {
        case balam::LayerFeedback:
            switch (s.variant) {
            case balam::FbKaleidoQuad: addUnique(QStringLiteral("KALEIDO")); break;
            case balam::FbLiquidFire: addUnique(QStringLiteral("MELT")); break;
            case balam::FbVortexSwirl: addUnique(QStringLiteral("VORTEX")); break;
            case balam::FbMirrorEcho: addUnique(QStringLiteral("MIRROR")); break;
            default: addUnique(QStringLiteral("DVF")); break;
            }
            break;
        case balam::LayerRing: addUnique(QStringLiteral("RINGS")); break;
        case balam::LayerStarfield: addUnique(QStringLiteral("STARS")); break;
        case balam::LayerSpectrum: addUnique(QStringLiteral("SPECTRUM")); break;
        case balam::LayerPlasma: addUnique(QStringLiteral("PLASMA")); break;
        case balam::LayerParticles: addUnique(QStringLiteral("PARTICLES")); break;
        case balam::LayerPolygon3D: addUnique(QStringLiteral("3D-POLY")); break;
        case balam::LayerWave: addUnique(QStringLiteral("WAVE")); break;
        case balam::LayerEmblem: addUnique(QStringLiteral("CREST")); break;
        case balam::LayerSpiralWeb: addUnique(QStringLiteral("SPIRAL")); break;
        case balam::LayerGrid3D: addUnique(QStringLiteral("GRID-3D")); break;
        case balam::LayerArcs: addUnique(QStringLiteral("ARCS")); break;
        default: break;
        }
    }
    return parts.isEmpty() ? QStringLiteral("BALAM") : parts.join(QStringLiteral(" + "));
}

QString BalamDisplay::symmetryLabel() const {
    switch (m_symmetryOverride) {
    case -1: return QStringLiteral("AUTO");
    case 0: return QStringLiteral("OFF");
    case 1: return QStringLiteral("H-MIRROR");
    case 2: return QStringLiteral("V-MIRROR");
    case 3: return QStringLiteral("QUAD");
    case 4: return QStringLiteral("4-FOLD");
    case 6: return QStringLiteral("6-FOLD");
    case 8: return QStringLiteral("8-FOLD");
    case 12: return QStringLiteral("12-FOLD");
    default: return QStringLiteral("AUTO");
    }
}

void BalamDisplay::setFrozen(bool v) {
    if (m_frozen == v)
        return;
    m_frozen = v;
    emit frozenChanged();
}

void BalamDisplay::setPadX(double v) {
    const double c = std::clamp(v, -1.0, 1.0);
    if (std::abs(m_padX - c) < 1e-4)
        return;
    m_padX = c;
    emit controlsChanged();
}

void BalamDisplay::setPadY(double v) {
    const double c = std::clamp(v, -1.0, 1.0);
    if (std::abs(m_padY - c) < 1e-4)
        return;
    m_padY = c;
    emit controlsChanged();
}

void BalamDisplay::setRightX(double v) {
    const double c = std::clamp(v, -1.0, 1.0);
    if (std::abs(m_rightX - c) < 1e-4)
        return;
    m_rightX = c;
    emit controlsChanged();
}

void BalamDisplay::setRightY(double v) {
    const double c = std::clamp(v, -1.0, 1.0);
    if (std::abs(m_rightY - c) < 1e-4)
        return;
    m_rightY = c;
    emit controlsChanged();
}

void BalamDisplay::setButtonA(bool v) {
    if (m_buttonA == v)
        return;
    m_buttonA = v;
    emit controlsChanged();
}

void BalamDisplay::setButtonB(bool v) {
    if (m_buttonB == v)
        return;
    m_buttonB = v;
    emit controlsChanged();
}

void BalamDisplay::setButtonC(bool v) {
    if (m_buttonC == v)
        return;
    m_buttonC = v;
    emit controlsChanged();
}

void BalamDisplay::nextEffect() {
    if (m_effect < balam::kEffectsPerBank) {
        setEffect(m_effect + 1);
    } else {
        m_effect = 1;
        setBank(m_bank < balam::kBankCount ? m_bank + 1 : 1);
    }
}

void BalamDisplay::prevEffect() {
    if (m_effect > 1) {
        setEffect(m_effect - 1);
    } else {
        m_effect = balam::kEffectsPerBank;
        setBank(m_bank > 1 ? m_bank - 1 : balam::kBankCount);
    }
}

void BalamDisplay::nextBank() {
    setBank(m_bank < balam::kBankCount ? m_bank + 1 : 1);
}

void BalamDisplay::prevBank() {
    setBank(m_bank > 1 ? m_bank - 1 : balam::kBankCount);
}

void BalamDisplay::randomEffect() {
    const int nextB = 1 + static_cast<int>(nextRand(m_rngState) * balam::kBankCount) % balam::kBankCount;
    const int nextE = 1 + static_cast<int>(nextRand(m_rngState) * balam::kEffectsPerBank) % balam::kEffectsPerBank;
    m_bank = nextB;
    m_effect = nextE;
    resetSceneBuffers();
    emit presetChanged();
    update();
}

void BalamDisplay::cycleSymmetry() {
    static constexpr std::array<int, 9> kOrder = {-1, 0, 1, 2, 3, 4, 6, 8, 12};
    auto it = std::find(kOrder.begin(), kOrder.end(), m_symmetryOverride);
    const size_t idx = (it == kOrder.end()) ? 0 : static_cast<size_t>(std::distance(kOrder.begin(), it));
    m_symmetryOverride = kOrder[(idx + 1) % kOrder.size()];
    emit symmetryChanged();
}

void BalamDisplay::toggleFreeze() {
    setFrozen(!m_frozen);
}

void BalamDisplay::resetOverrides() {
    m_px = m_py = m_vx = m_vy = 0.0f;
    m_zoomBias = m_rotBias = 0.0f;
    m_symmetryOverride = -1;
    m_frozen = false;
    emit symmetryChanged();
    emit frozenChanged();
    emit controlsChanged();
}

void BalamDisplay::updateTimerState() {
    if (m_active) {
        m_timer.setInterval(m_compact ? 33 : 16);
        if (!m_timer.isActive()) {
            m_clock.restart();
            m_timer.start();
        }
    } else {
        m_timer.stop();
    }
}

void BalamDisplay::resetSceneBuffers() {
    for (uint16_t &px : m_fbFront) {
        const uint8_t i = static_cast<uint8_t>((px & 0xFFu) / 3u);
        px = static_cast<uint16_t>((px & 0xFF00u) | i);
    }
    m_fbBack = m_fbFront;
}

void BalamDisplay::initStarsAndParticles() {
    for (auto &s : m_stars) {
        s.x = (nextRand(m_rngState) - 0.5f) * 2.0f;
        s.y = (nextRand(m_rngState) - 0.5f) * 2.0f;
        s.z = 0.15f + nextRand(m_rngState) * 1.85f;
        s.chroma = makeChroma(nextRand(m_rngState) * 16.0f, nextRand(m_rngState) * 16.0f);
    }
    for (auto &p : m_particles) {
        const float a = nextRand(m_rngState) * kTwoPi;
        const float spd = 18.0f + nextRand(m_rngState) * 70.0f;
        p.x = 0.0f;
        p.y = 0.0f;
        p.vx = std::cos(a) * spd;
        p.vy = std::sin(a) * spd;
        p.life = nextRand(m_rngState);
        p.chroma = makeChroma(nextRand(m_rngState) * 16.0f, nextRand(m_rngState) * 16.0f);
    }
}

void BalamDisplay::onTick() {
    const qint64 elapsedMs = m_clock.restart();
    const float dt = std::clamp(static_cast<float>(elapsedMs) / 1000.0f, 0.004f, 0.05f);
    if (!m_frozen) {
        stepFrame(dt);
        update();
    }
}

void BalamDisplay::plotPixel(int x, int y, uint8_t chroma, uint8_t intensity) {
    if (x < 0 || x >= kWidth || y < 0 || y >= kHeight || intensity == 0)
        return;
    const size_t idx = static_cast<size_t>(y) * kWidth + static_cast<size_t>(x);
    const uint16_t existing = m_fbFront[idx];
    const uint8_t prevI = static_cast<uint8_t>(existing & 0xFFu);
    if (intensity >= prevI) {
        m_fbFront[idx] = packPixel(chroma, intensity);
    } else {
        const uint8_t blended = static_cast<uint8_t>(std::min<int>(255, prevI + intensity / 2));
        m_fbFront[idx] = packPixel(static_cast<uint8_t>(existing >> 8), blended);
    }
}

int BalamDisplay::effectiveSymmetry(int presetSym, int presetOrder, int &outOrder) const {
    if (m_symmetryOverride >= 0) {
        if (m_symmetryOverride <= 3) {
            outOrder = 1;
            return m_symmetryOverride;
        }
        outOrder = m_symmetryOverride;
        return 4;
    }
    const int clampedOrd = std::clamp(presetOrder, 1, 12);
    if (presetSym >= 4 || clampedOrd > 1) {
        outOrder = std::max(2, clampedOrd);
        return presetSym == 5 ? 5 : 4;
    }
    outOrder = 1;
    return std::clamp(presetSym, 0, 3);
}

void BalamDisplay::plotSymmetric(float x, float y, uint8_t chroma, uint8_t intensity,
                                 int symMode, int rotOrder, int pixRadius, bool spiralScale) {
    const float cx = kWidth * 0.5f + m_px * 72.0f;
    const float cy = kHeight * 0.5f + m_py * 48.0f;
    const float dx = x - cx;
    const float dy = y - cy;

    auto stamp = [&](float px, float py, uint8_t ch, uint8_t in) {
        const int ix = static_cast<int>(std::lround(px));
        const int iy = static_cast<int>(std::lround(py));
        if (pixRadius <= 0) {
            plotPixel(ix, iy, ch, in);
            return;
        }
        for (int oy = -pixRadius; oy <= pixRadius; ++oy) {
            for (int ox = -pixRadius; ox <= pixRadius; ++ox) {
                const int d2 = ox * ox + oy * oy;
                if (d2 <= pixRadius * pixRadius) {
                    const uint8_t falloff = static_cast<uint8_t>(
                        in * (1.0f - 0.35f * static_cast<float>(d2) / static_cast<float>(pixRadius * pixRadius + 1)));
                    plotPixel(ix + ox, iy + oy, ch, falloff);
                }
            }
        }
    };

    if (symMode == 0) {
        stamp(x, y, chroma, intensity);
    } else if (symMode == 1) {
        stamp(cx + dx, cy + dy, chroma, intensity);
        stamp(cx - dx, cy + dy, chroma, intensity);
    } else if (symMode == 2) {
        stamp(cx + dx, cy + dy, chroma, intensity);
        stamp(cx + dx, cy - dy, chroma, intensity);
    } else if (symMode == 3) {
        stamp(cx + dx, cy + dy, chroma, intensity);
        stamp(cx - dx, cy + dy, chroma, intensity);
        stamp(cx + dx, cy - dy, chroma, intensity);
        stamp(cx - dx, cy - dy, chroma, intensity);
    } else {
        const int n = std::clamp(rotOrder, 2, 12);
        const bool isSpiral = (symMode == 5) || spiralScale;
        const float step = kTwoPi / static_cast<float>(n);
        for (int k = 0; k < n; ++k) {
            const float a = step * static_cast<float>(k);
            const float ca = std::cos(a);
            const float sa = std::sin(a);
            const float sc = isSpiral ? (0.45f + 0.14f * static_cast<float>(k)) : 1.0f;
            const uint8_t kChroma = isSpiral
                ? static_cast<uint8_t>(((((chroma >> 4) + k) & 0xFu) << 4) | (chroma & 0xFu))
                : chroma;
            stamp(cx + (dx * ca - dy * sa) * sc, cy + (dx * sa + dy * ca) * sc, kChroma, intensity);
        }
    }
}

void BalamDisplay::drawLine(float x0, float y0, float x1, float y1,
                            uint8_t chroma, uint8_t intensity, int symMode, int rotOrder, bool spiralScale) {
    const float dx = x1 - x0;
    const float dy = y1 - y0;
    const int steps = std::clamp(static_cast<int>(std::max(std::abs(dx), std::abs(dy))), 1, 240);
    for (int i = 0; i <= steps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        plotSymmetric(x0 + dx * t, y0 + dy * t, chroma, intensity, symMode, rotOrder, 0, spiralScale);
    }
}

void BalamDisplay::renderFeedback(int subIdx, float dt, float bass, float mid, float energy) {
    const auto &sub = balam::kBanks[m_bank - 1][m_effect - 1].layers[subIdx];

    const float lfo1 = std::sin(m_time * (0.45f + sub.phaseA * 0.2f));
    const float lfo2 = std::cos(m_time * (0.35f + sub.phaseB * 0.18f));
    const float zoomLfo = (sub.modFlags & balam::ModZoomLfo) ? (lfo1 * 0.045f) : 0.0f;
    const float spinLfo = (sub.modFlags & balam::ModSpinLfo) ? (lfo2 * 0.045f) : 0.0f;
    const float beatKick = (sub.modFlags & balam::ModBeatKick) ? (m_beatEnv * 0.045f) : 0.0f;

    float zoomX = std::clamp(0.965f + sub.zoomX * 0.006f + zoomLfo - bass * 0.04f - beatKick - m_adsrC * 0.06f + m_zoomBias * 0.07f, 0.84f, 1.12f);
    float zoomY = std::clamp(0.965f + sub.zoomY * 0.006f + zoomLfo - bass * 0.04f - beatKick - m_adsrC * 0.06f + m_zoomBias * 0.07f, 0.84f, 1.12f);
    const float angle = sub.spin * 0.0055f + spinLfo + (mid - 0.25f) * 0.025f + m_adsrB * 0.085f + m_rotBias * 0.09f;

    const float ca = std::cos(angle);
    const float sa = std::sin(angle);
    const float cx = kWidth * 0.5f + m_px * 48.0f;
    const float cy = kHeight * 0.5f + m_py * 34.0f;

    const int decay = std::clamp(static_cast<int>(sub.decay + (1.0f - energy) * 6.0f - m_adsrA * 5.0f + dt * 20.0f), 4, 24);
    const int chromaShift = ((sub.modFlags & balam::ModChromaLfo) ? 1 : 0) + ((m_adsrC > 0.15f) ? static_cast<int>(m_adsrC * 2.0f) : 0);

    const uint8_t fbMode = sub.variant;

    for (int y = 0; y < kHeight; ++y) {
        const float dy = static_cast<float>(y) - cy;
        uint16_t *dstRow = m_fbFront.data() + static_cast<size_t>(y) * kWidth;
        for (int x = 0; x < kWidth; ++x) {
            const float dx = static_cast<float>(x) - cx;
            float sx = 0.0f;
            float sy = 0.0f;

            switch (fbMode) {
            case balam::FbKaleidoQuad: {
                // 4-quadrant mirrored kaleidoscope feedback
                const float adx = std::abs(dx);
                const float ady = std::abs(dy);
                sx = cx + (adx * ca - ady * sa) * zoomX;
                sy = cy + (adx * sa + ady * ca) * zoomY;
                break;
            }
            case balam::FbLiquidFire: {
                // Rising/melting thermal shimmer feedback
                const float wave = std::sin(static_cast<float>(y) * 0.08f + m_time * 3.5f) * (1.8f + bass * 3.0f);
                sx = cx + dx * (0.985f + zoomLfo * 0.5f) + wave;
                sy = static_cast<float>(y) + 1.6f + bass * 2.4f + m_py * 3.0f;
                break;
            }
            case balam::FbVortexSwirl: {
                // Distance-dependent spiral vortex twist
                const float dist = std::sqrt(dx * dx + dy * dy) * 0.004f;
                const float va = angle + dist * (0.14f + m_adsrB * 0.25f);
                const float vca = std::cos(va);
                const float vsa = std::sin(va);
                sx = cx + (dx * vca - dy * vsa) * zoomX;
                sy = cy + (dx * vsa + dy * vca) * zoomY;
                break;
            }
            case balam::FbMirrorEcho: {
                // Horizontal mirror echo with gentle vertical drift
                const float mx = (dx < 0.0f) ? -dx : dx;
                sx = cx + (mx * ca - dy * sa) * zoomX;
                sy = cy + (mx * sa + dy * ca) * zoomY;
                break;
            }
            default: {
                // Classic Jaguar affine tunnel zoom + rotate
                sx = cx + (dx * ca - dy * sa) * zoomX;
                sy = cy + (dx * sa + dy * ca) * zoomY;
                break;
            }
            }

            const int ix = static_cast<int>(sx);
            const int iy = static_cast<int>(sy);
            if (ix >= 1 && ix < kWidth - 1 && iy >= 1 && iy < kHeight - 1) {
                // 4-tap phosphor softening (classic melted-neon Jaguar blitter look)
                const size_t base = static_cast<size_t>(iy) * kWidth + static_cast<size_t>(ix);
                const uint16_t c0 = m_fbBack[base];
                const uint16_t c1 = m_fbBack[base + 1];
                const uint16_t c2 = m_fbBack[base + kWidth];
                const uint16_t c3 = m_fbBack[base - 1];
                const int avgI = ((c0 & 0xFFu) * 2 + (c1 & 0xFFu) + (c2 & 0xFFu) + (c3 & 0xFFu)) / 5;
                const int inten = avgI - decay;
                if (inten > 0) {
                    uint8_t chroma = static_cast<uint8_t>(c0 >> 8);
                    if ((c0 & 0xFFu) < (c1 & 0xFFu))
                        chroma = static_cast<uint8_t>(c1 >> 8);
                    if (chromaShift != 0 && ((x + y) & 3) == 0) {
                        const uint8_t c1n = static_cast<uint8_t>(((chroma >> 4) + chromaShift) & 0xFu);
                        const uint8_t c2n = static_cast<uint8_t>((chroma + chromaShift) & 0xFu);
                        chroma = static_cast<uint8_t>((c1n << 4) | c2n);
                    }
                    dstRow[x] = packPixel(chroma, static_cast<uint8_t>(inten));
                } else {
                    dstRow[x] = 0;
                }
            } else {
                dstRow[x] = 0;
            }
        }
    }
}

void BalamDisplay::renderRing(int subIdx, float bass, float mid, float high, float energy) {
    const auto &sub = balam::kBanks[m_bank - 1][m_effect - 1].layers[subIdx];
    int rotOrder = 1;
    const int symMode = effectiveSymmetry(sub.symMode, sub.rotOrder, rotOrder);
    const bool spiral = (sub.modFlags & balam::ModSpiralScale) != 0;

    const float orbitX = (sub.modFlags & balam::ModOrbitLfo) ? std::sin(m_time * 0.9f + subIdx) * 34.0f : 0.0f;
    const float orbitY = (sub.modFlags & balam::ModOrbitLfo) ? std::cos(m_time * 0.7f + subIdx) * 22.0f : 0.0f;
    const float cx = kWidth * 0.5f + m_px * 72.0f + orbitX;
    const float cy = kHeight * 0.5f + m_py * 48.0f + orbitY;

    const float r = static_cast<float>(sub.radius) * (0.6f + bass * 0.9f + m_beatEnv * 0.45f + m_adsrA * 0.65f);
    const int count = std::clamp<int>(sub.iter, 16, 64);
    const float pSpeed1 = 0.5f + static_cast<float>(sub.phaseA) * 0.2f;
    const float pSpeed2 = 0.4f + static_cast<float>(sub.phaseB) * 0.25f;
    const float baseCx = static_cast<float>(sub.colorX) + m_time * (0.8f + m_adsrC * 3.5f) + subIdx * 2.1f;
    const float baseCy = static_cast<float>(sub.colorY) + m_time * (0.5f + high * 2.2f);
    const int pixRad = std::clamp<int>(sub.pixRadius + (m_adsrA > 0.3f || m_beatEnv > 0.5f ? 1 : 0), 0, 2);

    const float lx = 1.0f + static_cast<float>(sub.variant % 3);
    const float ly = 1.0f + static_cast<float>((sub.variant + 1) % 4);

    for (int i = 0; i < count; ++i) {
        const float frac = static_cast<float>(i) / static_cast<float>(count);
        const float a = frac * kTwoPi + m_time * pSpeed1 + subIdx * 0.7f;
        const float spec = m_smoothSpec[static_cast<size_t>(i * 32 / count) & 31u];
        const float wobble = std::sin(a * (2.0f + sub.variant) + m_time * pSpeed2) * (10.0f + mid * 26.0f);
        const float rad = r + wobble + spec * 36.0f;
        const float x = cx + std::cos(a * lx) * rad;
        const float y = cy + std::sin(a * ly + m_time * 0.4f) * rad * 0.82f;
        const uint8_t chroma = makeChroma(baseCx + frac * 6.0f, baseCy + spec * 5.0f);
        const uint8_t inten = static_cast<uint8_t>(std::clamp(120.0f + energy * 90.0f + spec * 120.0f + m_adsrA * 80.0f, 45.0f, 255.0f));
        plotSymmetric(x, y, chroma, inten, symMode, rotOrder, pixRad, spiral);
    }
}

void BalamDisplay::renderStarfield(int subIdx, float dt, float bass, float energy) {
    const auto &sub = balam::kBanks[m_bank - 1][m_effect - 1].layers[subIdx];
    const float speed = (0.5f + bass * 1.55f + m_beatEnv * 0.8f + m_adsrA * 1.1f) * dt;
    const float cx = kWidth * 0.5f + m_px * 72.0f;
    const float cy = kHeight * 0.5f + m_py * 48.0f;
    const float colorShift = static_cast<float>(sub.colorX) + m_time * 0.9f;
    const float twist = (sub.variant == 1) ? (m_time * 0.8f) : 0.0f;

    for (auto &s : m_stars) {
        s.z -= speed;
        if (s.z <= 0.06f) {
            s.x = (nextRand(m_rngState) - 0.5f) * 2.0f;
            s.y = (nextRand(m_rngState) - 0.5f) * 2.0f;
            s.z = 1.6f + nextRand(m_rngState) * 0.5f;
            s.chroma = makeChroma(colorShift + nextRand(m_rngState) * 6.0f, 8.0f + nextRand(m_rngState) * 7.0f);
        }
        const float invZ = 1.0f / s.z;
        const float rx = (twist != 0.0f) ? (s.x * std::cos(twist + s.z) - s.y * std::sin(twist + s.z)) : s.x;
        const float ry = (twist != 0.0f) ? (s.x * std::sin(twist + s.z) + s.y * std::cos(twist + s.z)) : s.y;
        const float sx = cx + rx * 135.0f * invZ;
        const float sy = cy + ry * 95.0f * invZ;
        const uint8_t inten = static_cast<uint8_t>(std::clamp((1.0f - s.z * 0.4f) * (195.0f + energy * 80.0f), 35.0f, 255.0f));
        const int rad = (s.z < 0.45f) ? 1 : 0;
        plotSymmetric(sx, sy, s.chroma, inten, (sub.variant == 2) ? 1 : 0, 1, rad);
    }
}

void BalamDisplay::renderSpectrum(int subIdx, float energy) {
    const auto &sub = balam::kBanks[m_bank - 1][m_effect - 1].layers[subIdx];
    int rotOrder = 1;
    const int symMode = effectiveSymmetry(sub.symMode, sub.rotOrder, rotOrder);
    const float cx = kWidth * 0.5f + m_px * 60.0f;
    const float cy = kHeight * 0.5f + m_py * 40.0f;
    const float baseCx = static_cast<float>(sub.colorX) + m_time * 0.95f;
    const float baseCy = static_cast<float>(sub.colorY) + m_time * 0.55f;

    if (sub.variant == 1) {
        // Mirrored horizon spectrum bars
        for (int i = 0; i < 32; ++i) {
            const float v = m_smoothSpec[i];
            const float x = 32.0f + (static_cast<float>(i) / 31.0f) * (kWidth - 64.0f);
            const float h = 6.0f + v * (84.0f + m_adsrA * 34.0f);
            const uint8_t chroma = makeChroma(baseCx + i * 0.4f, baseCy + v * 7.0f);
            const uint8_t inten = static_cast<uint8_t>(std::clamp(110.0f + v * 145.0f, 45.0f, 255.0f));
            drawLine(x, cy - h, x, cy + h, chroma, inten, 0, 1);
        }
        return;
    }

    if (sub.variant == 2) {
        // Connected circular spectrum ring
        float prevX = 0.0f, prevY = 0.0f;
        for (int i = 0; i <= 32; ++i) {
            const int idx = i & 31;
            const float v = m_smoothSpec[idx];
            const float ang = (static_cast<float>(idx) / 32.0f) * kTwoPi + m_time * (0.5f + m_adsrB * 1.4f);
            const float rad = 28.0f + v * (72.0f + m_adsrA * 36.0f);
            const float x = cx + std::cos(ang) * rad;
            const float y = cy + std::sin(ang) * rad * 0.8f;
            if (i > 0) {
                const uint8_t chroma = makeChroma(baseCx + idx * 0.45f, baseCy + v * 6.0f);
                const uint8_t inten = static_cast<uint8_t>(std::clamp(120.0f + v * 135.0f, 50.0f, 255.0f));
                drawLine(prevX, prevY, x, y, chroma, inten, symMode, std::min(rotOrder, 4));
            }
            prevX = x;
            prevY = y;
        }
        return;
    }

    // Default radial mandala rays
    for (int i = 0; i < 32; ++i) {
        const float v = m_smoothSpec[i];
        const float barLen = 10.0f + v * (82.0f + m_adsrA * 40.0f);
        const float ang = (static_cast<float>(i) / 32.0f) * kTwoPi + m_time * (0.4f + m_adsrB * 1.4f);
        const float x0 = cx + std::cos(ang) * 16.0f;
        const float y0 = cy + std::sin(ang) * 12.0f;
        const float x1 = cx + std::cos(ang) * (16.0f + barLen);
        const float y1 = cy + std::sin(ang) * (12.0f + barLen * 0.78f);
        const uint8_t chroma = makeChroma(baseCx + i * 0.35f, baseCy + v * 7.0f);
        const uint8_t inten = static_cast<uint8_t>(std::clamp(100.0f + v * 155.0f + energy * 35.0f, 40.0f, 255.0f));
        drawLine(x0, y0, x1, y1, chroma, inten, symMode, std::min(rotOrder, 6));
    }
}

void BalamDisplay::renderPlasma(int subIdx, float mid, float high, float energy) {
    const auto &sub = balam::kBanks[m_bank - 1][m_effect - 1].layers[subIdx];
    const float freqX = 0.040f + static_cast<float>(sub.phaseA) * 0.005f;
    const float freqY = 0.048f + static_cast<float>(sub.phaseB) * 0.005f;
    const float t = m_time * (1.25f + mid * 1.6f + m_adsrB * 1.5f);
    const float cOff = m_time * (1.5f + m_adsrC * 4.0f) + m_bank * 1.7f;
    const int step = m_compact ? 4 : 3;
    const float maxInten = std::clamp(95.0f + energy * 120.0f + high * 60.0f + m_adsrA * 70.0f, 55.0f, 235.0f);

    for (int y = 0; y < kHeight; y += step) {
        const float fy = static_cast<float>(y) - kHeight * 0.5f - m_py * 40.0f;
        for (int x = 0; x < kWidth; x += step) {
            const float fx = static_cast<float>(x) - kWidth * 0.5f - m_px * 60.0f;
            float v = 0.0f;
            if (sub.variant % 2 == 0) {
                v = std::sin(fx * freqX + t)
                    + std::cos(fy * freqY - t * 0.8f)
                    + std::sin((fx + fy) * 0.03f + t * 0.6f);
            } else {
                const float r = std::sqrt(fx * fx + fy * fy) * 0.06f;
                v = std::sin(r - t * 1.6f) + std::cos(std::atan2(fy, fx) * (3.0f + sub.variant) + t) + std::sin(fx * 0.035f);
            }
            if (v > 0.72f) {
                const uint8_t chroma = makeChroma(cOff + v * 3.5f, 8.0f + std::sin(v * 1.6f) * 6.0f);
                const uint8_t inten = static_cast<uint8_t>(std::clamp((v - 0.72f) * 0.55f * maxInten, 24.0f, 255.0f));
                plotPixel(x, y, chroma, inten);
                plotPixel(x + 1, y, chroma, inten);
            }
        }
    }
}

void BalamDisplay::renderParticles(int subIdx, float dt, float bass, float energy) {
    const auto &sub = balam::kBanks[m_bank - 1][m_effect - 1].layers[subIdx];
    int rotOrder = 1;
    const int symMode = effectiveSymmetry(sub.symMode, sub.rotOrder, rotOrder);
    const bool spiral = (sub.modFlags & balam::ModSpiralScale) != 0;
    const float cx = kWidth * 0.5f + m_px * 72.0f;
    const float cy = kHeight * 0.5f + m_py * 48.0f;
    const float swirl = 1.4f + bass * 2.8f + m_adsrB * 3.2f;
    const float baseCx = static_cast<float>(sub.colorX) + m_time * (1.1f + m_adsrC * 3.5f);

    for (auto &p : m_particles) {
        p.life -= dt * (0.45f + energy * 0.5f);
        if (p.life <= 0.0f) {
            const float a = nextRand(m_rngState) * kTwoPi;
            const float spd = (24.0f + nextRand(m_rngState) * 80.0f) * (0.7f + bass * 1.1f + m_beatEnv * 0.6f + m_adsrA * 0.9f);
            p.x = (nextRand(m_rngState) - 0.5f) * 14.0f;
            p.y = (nextRand(m_rngState) - 0.5f) * 14.0f;
            if (sub.variant == 1) {
                // Upward gravity fountain
                p.vx = (nextRand(m_rngState) - 0.5f) * 90.0f;
                p.vy = -55.0f - nextRand(m_rngState) * 90.0f;
            } else {
                p.vx = std::cos(a) * spd;
                p.vy = std::sin(a) * spd;
            }
            p.life = 0.65f + nextRand(m_rngState) * 0.8f;
            p.chroma = makeChroma(baseCx + nextRand(m_rngState) * 5.0f, 4.0f + nextRand(m_rngState) * 10.0f);
        }
        if (sub.variant == 1) {
            p.vy += 120.0f * dt;
            p.x += p.vx * dt;
            p.y += p.vy * dt;
        } else {
            const float tx = -p.y * swirl * dt;
            const float ty = p.x * swirl * dt;
            p.x += p.vx * dt + tx;
            p.y += p.vy * dt + ty;
        }

        const uint8_t inten = static_cast<uint8_t>(std::clamp(p.life * (180.0f + energy * 75.0f + m_adsrA * 70.0f), 25.0f, 255.0f));
        plotSymmetric(cx + p.x, cy + p.y, p.chroma, inten, symMode, std::min(rotOrder, 6), 1, spiral);
    }
}

void BalamDisplay::renderPolygon3D(int subIdx, float bass, float mid, float energy) {
    const auto &sub = balam::kBanks[m_bank - 1][m_effect - 1].layers[subIdx];
    int rotOrder = 1;
    const int symMode = effectiveSymmetry(sub.symMode, sub.rotOrder, rotOrder);
    const float cx = kWidth * 0.5f + m_px * 65.0f;
    const float cy = kHeight * 0.5f + m_py * 42.0f;
    const float scale = static_cast<float>(sub.radius) * 1.15f + bass * 48.0f + m_beatEnv * 28.0f + m_adsrA * 36.0f;
    const float ax = m_time * (0.7f + mid * 0.9f) + subIdx;
    const float ay = m_time * (0.95f + m_adsrB * 2.2f);
    const float az = m_time * 0.45f;
    const uint8_t chroma = makeChroma(m_time * (1.2f + m_adsrC * 3.0f) + sub.colorX, 10.0f + bass * 5.0f);
    const uint8_t inten = static_cast<uint8_t>(std::clamp(145.0f + energy * 105.0f + m_adsrA * 60.0f, 80.0f, 255.0f));

    auto projectAndDraw = [&](Vec3 a, Vec3 b) {
        const Vec3 ra = rotate3D(a, ax, ay, az);
        const Vec3 rb = rotate3D(b, ax, ay, az);
        const float za = 2.8f + ra.z;
        const float zb = 2.8f + rb.z;
        if (za < 0.3f || zb < 0.3f)
            return;
        const float pa = scale * 1.8f / za;
        const float pb = scale * 1.8f / zb;
        drawLine(cx + ra.x * pa, cy + ra.y * pa * 0.85f,
                 cx + rb.x * pb, cy + rb.y * pb * 0.85f,
                 chroma, inten, symMode, std::min(rotOrder, 4));
    };

    switch (sub.variant % 6) {
    case 0: { // 3D Cube
        static constexpr Vec3 v[8] = {
            {-1,-1,-1},{1,-1,-1},{1,1,-1},{-1,1,-1},
            {-1,-1, 1},{1,-1, 1},{1,1, 1},{-1,1, 1}
        };
        static constexpr int e[12][2] = {
            {0,1},{1,2},{2,3},{3,0},{4,5},{5,6},{6,7},{7,4},{0,4},{1,5},{2,6},{3,7}
        };
        for (const auto &edge : e)
            projectAndDraw(v[edge[0]], v[edge[1]]);
        break;
    }
    case 1: { // 3D Octahedron
        static constexpr Vec3 v[6] = {{0,1.25f,0},{0,-1.25f,0},{1,0,0},{-1,0,0},{0,0,1},{0,0,-1}};
        static constexpr int e[12][2] = {
            {0,2},{0,3},{0,4},{0,5},{1,2},{1,3},{1,4},{1,5},{2,4},{4,3},{3,5},{5,2}
        };
        for (const auto &edge : e)
            projectAndDraw(v[edge[0]], v[edge[1]]);
        break;
    }
    case 2: { // 3D Pyramid
        static constexpr Vec3 v[5] = {{0,-1.2f,0},{-1,0.9f,-1},{1,0.9f,-1},{1,0.9f,1},{-1,0.9f,1}};
        static constexpr int e[8][2] = {{0,1},{0,2},{0,3},{0,4},{1,2},{2,3},{3,4},{4,1}};
        for (const auto &edge : e)
            projectAndDraw(v[edge[0]], v[edge[1]]);
        break;
    }
    case 3: { // 3D Torus-Ring
        constexpr int N = 12;
        for (int i = 0; i < N; ++i) {
            const float a0 = (static_cast<float>(i) / N) * kTwoPi;
            const float a1 = (static_cast<float>((i + 1) % N) / N) * kTwoPi;
            projectAndDraw({std::cos(a0), std::sin(a0), 0.35f * std::sin(a0 * 3.0f)},
                           {std::cos(a1), std::sin(a1), 0.35f * std::sin(a1 * 3.0f)});
            projectAndDraw({std::cos(a0) * 0.55f, std::sin(a0) * 0.55f, -0.35f * std::cos(a0 * 3.0f)},
                           {std::cos(a1) * 0.55f, std::sin(a1) * 0.55f, -0.35f * std::cos(a1 * 3.0f)});
        }
        break;
    }
    case 4: { // 3D Double-Star
        constexpr int N = 6;
        for (int i = 0; i < N; ++i) {
            const float a = (static_cast<float>(i) / N) * kTwoPi;
            const Vec3 tip = {std::cos(a) * 1.25f, std::sin(a) * 1.25f, (i % 2 == 0) ? 0.6f : -0.6f};
            projectAndDraw({0, 0, 1.0f}, tip);
            projectAndDraw({0, 0, -1.0f}, tip);
        }
        break;
    }
    default: { // 3D Hexagonal Prism
        constexpr int N = 6;
        for (int i = 0; i < N; ++i) {
            const float a0 = (static_cast<float>(i) / N) * kTwoPi;
            const float a1 = (static_cast<float>((i + 1) % N) / N) * kTwoPi;
            projectAndDraw({std::cos(a0), std::sin(a0), -0.8f}, {std::cos(a1), std::sin(a1), -0.8f});
            projectAndDraw({std::cos(a0), std::sin(a0), 0.8f}, {std::cos(a1), std::sin(a1), 0.8f});
            projectAndDraw({std::cos(a0), std::sin(a0), -0.8f}, {std::cos(a0), std::sin(a0), 0.8f});
        }
        break;
    }
    }
}

void BalamDisplay::renderWaveSurface(int subIdx, float bass, float mid, float energy) {
    const auto &sub = balam::kBanks[m_bank - 1][m_effect - 1].layers[subIdx];
    const float cx = kWidth * 0.5f + m_px * 50.0f;
    const float cy = kHeight * 0.5f + m_py * 38.0f;
    const float amp = 22.0f + bass * 48.0f + m_beatEnv * 24.0f + m_adsrA * 32.0f;
    const float baseCx = m_time * (1.1f + m_adsrC * 3.0f) + sub.colorX;

    if (sub.variant >= 2) {
        // Closed Lissajous oscilloscope ribbon
        const float fx = 2.0f + static_cast<float>(sub.phaseA % 4);
        const float fy = 3.0f + static_cast<float>(sub.phaseB % 4);
        for (int i = 0; i < 96; ++i) {
            const float t = (static_cast<float>(i) / 96.0f) * kTwoPi;
            const float spec = m_smoothSpec[i & 31];
            const float x = cx + std::sin(t * fx + m_time * 1.4f) * (58.0f + amp * 0.7f + spec * 28.0f);
            const float y = cy + std::sin(t * fy - m_time * 1.1f) * (42.0f + amp * 0.6f + spec * 20.0f);
            const uint8_t chroma = makeChroma(baseCx + t * 1.8f, 7.0f + spec * 8.0f);
            const uint8_t inten = static_cast<uint8_t>(std::clamp(125.0f + spec * 130.0f + energy * 40.0f, 55.0f, 255.0f));
            plotSymmetric(x, y, chroma, inten, 3, 1, 1);
        }
        return;
    }

    for (int x = 16; x < kWidth - 16; x += 2) {
        const float nx = (static_cast<float>(x) - cx) / (kWidth * 0.5f);
        const int band = static_cast<int>(std::clamp((nx + 1.0f) * 16.0f, 0.0f, 31.0f));
        const float spec = m_smoothSpec[band];
        const float y = cy + std::sin(nx * (4.5f + sub.variant * 2.0f) + m_time * (2.2f + mid * 2.0f)) * amp * (0.4f + spec);
        const uint8_t chroma = makeChroma(baseCx + nx * 4.0f, 6.0f + spec * 9.0f);
        const uint8_t inten = static_cast<uint8_t>(std::clamp(115.0f + spec * 140.0f + energy * 40.0f, 50.0f, 255.0f));
        plotSymmetric(static_cast<float>(x), y, chroma, inten, 2, 1, 1);
    }
}

void BalamDisplay::renderEmblem(int subIdx, float bass, float energy) {
    const auto &sub = balam::kBanks[m_bank - 1][m_effect - 1].layers[subIdx];
    int rotOrder = 1;
    const int symMode = effectiveSymmetry(sub.symMode, sub.rotOrder, rotOrder);
    const float cx = kWidth * 0.5f + m_px * 55.0f;
    const float cy = kHeight * 0.5f + m_py * 35.0f;
    const int points = std::clamp<int>(sub.iter, 6, 12);
    const float r1 = 24.0f + bass * 44.0f + m_beatEnv * 22.0f + m_adsrA * 28.0f;
    const float r2 = r1 * (0.38f + 0.08f * (sub.variant % 3));
    const float rot = m_time * (0.65f + m_adsrB * 2.0f) + subIdx;
    const uint8_t chroma = makeChroma(m_time * 1.4f + sub.colorX, 12.0f);
    const uint8_t inten = static_cast<uint8_t>(std::clamp(140.0f + energy * 115.0f, 75.0f, 255.0f));

    for (int i = 0; i < points; ++i) {
        const float a0 = rot + static_cast<float>(i) * (kTwoPi / static_cast<float>(points));
        const float a1 = rot + (static_cast<float>(i) + 0.5f) * (kTwoPi / static_cast<float>(points));
        const float a2 = rot + (static_cast<float>(i) + 1.0f) * (kTwoPi / static_cast<float>(points));
        drawLine(cx + std::cos(a0) * r1, cy + std::sin(a0) * r1 * 0.85f,
                 cx + std::cos(a1) * r2, cy + std::sin(a1) * r2 * 0.85f,
                 chroma, inten, symMode == 5 ? 0 : symMode, std::min(rotOrder, 3));
        drawLine(cx + std::cos(a1) * r2, cy + std::sin(a1) * r2 * 0.85f,
                 cx + std::cos(a2) * r1, cy + std::sin(a2) * r1 * 0.85f,
                 chroma, inten, symMode == 5 ? 0 : symMode, std::min(rotOrder, 3));
    }
}

void BalamDisplay::renderSpiralWeb(int subIdx, float bass, float mid, float energy) {
    const auto &sub = balam::kBanks[m_bank - 1][m_effect - 1].layers[subIdx];
    int rotOrder = 1;
    const int symMode = effectiveSymmetry(sub.symMode, sub.rotOrder, rotOrder);
    const float cx = kWidth * 0.5f + m_px * 64.0f;
    const float cy = kHeight * 0.5f + m_py * 42.0f;
    const int count = std::clamp<int>(sub.iter, 20, 64);
    const float golden = (sub.variant == 0) ? 2.3999632f : (0.45f + sub.variant * 0.35f);
    const float baseCx = static_cast<float>(sub.colorX) + m_time * (1.2f + m_adsrC * 3.0f);

    for (int i = 1; i <= count; ++i) {
        const float fi = static_cast<float>(i);
        const float spec = m_smoothSpec[i & 31];
        const float a = fi * golden + m_time * (1.1f + mid * 1.4f + m_adsrB * 2.0f);
        const float r = std::sqrt(fi) * (6.5f + bass * 8.0f + spec * 5.0f + m_adsrA * 5.0f);
        const float x = cx + std::cos(a) * r;
        const float y = cy + std::sin(a) * r * 0.8f;
        const uint8_t chroma = makeChroma(baseCx + fi * 0.22f, 9.0f + spec * 6.0f);
        const uint8_t inten = static_cast<uint8_t>(std::clamp(115.0f + energy * 100.0f + spec * 90.0f, 45.0f, 255.0f));
        plotSymmetric(x, y, chroma, inten, symMode, std::min(rotOrder, 6), 1, (sub.modFlags & balam::ModSpiralScale) != 0);
    }
}

void BalamDisplay::renderGrid3D(int subIdx, float bass, float mid, float energy) {
    const auto &sub = balam::kBanks[m_bank - 1][m_effect - 1].layers[subIdx];
    const float horizonY = kHeight * 0.5f + m_py * 34.0f;
    const float vpX = kWidth * 0.5f + m_px * 64.0f;
    const float scroll = std::fmod(m_time * (1.6f + bass * 2.2f + m_adsrA * 1.5f), 1.0f);
    const uint8_t chroma = makeChroma(static_cast<float>(sub.colorX) + m_time * 0.8f, 10.0f + mid * 5.0f);
    const uint8_t inten = static_cast<uint8_t>(std::clamp(115.0f + energy * 110.0f + m_beatEnv * 50.0f, 50.0f, 255.0f));

    // Perspective horizontal scanlines (floor + optional ceiling)
    for (int i = 1; i <= 8; ++i) {
        const float z = static_cast<float>(i) - scroll;
        if (z <= 0.12f)
            continue;
        const float dy = (88.0f + bass * 18.0f) / z;
        if (horizonY + dy < kHeight)
            drawLine(0.0f, horizonY + dy, static_cast<float>(kWidth - 1), horizonY + dy, chroma, inten, 0, 1);
        if (sub.variant >= 1 && horizonY - dy >= 0.0f)
            drawLine(0.0f, horizonY - dy, static_cast<float>(kWidth - 1), horizonY - dy, chroma, inten, 0, 1);
    }

    // Converging perspective rays
    for (int i = -6; i <= 6; ++i) {
        const float bx = vpX + static_cast<float>(i) * 58.0f;
        drawLine(vpX, horizonY, bx, static_cast<float>(kHeight - 1), chroma, inten, 0, 1);
        if (sub.variant >= 1)
            drawLine(vpX, horizonY, bx, 0.0f, chroma, inten, 0, 1);
    }
}

void BalamDisplay::renderArcs(int subIdx, float bass, float high, float energy) {
    const auto &sub = balam::kBanks[m_bank - 1][m_effect - 1].layers[subIdx];
    int rotOrder = 1;
    const int symMode = effectiveSymmetry(sub.symMode, sub.rotOrder, rotOrder);
    const float cx = kWidth * 0.5f + m_px * 60.0f;
    const float cy = kHeight * 0.5f + m_py * 40.0f;
    const float reach = 38.0f + bass * 64.0f + m_beatEnv * 36.0f + m_adsrA * 40.0f;
    const float baseAng = m_time * (1.2f + m_adsrB * 2.5f) + subIdx;
    const uint8_t chroma = makeChroma(static_cast<float>(sub.colorX) + m_time * 1.8f, 13.0f + high * 2.0f);
    const uint8_t inten = static_cast<uint8_t>(std::clamp(145.0f + energy * 100.0f + m_beatEnv * 60.0f, 70.0f, 255.0f));

    float px = cx;
    float py = cy;
    const int segs = 6;
    for (int s = 1; s <= segs; ++s) {
        const float frac = static_cast<float>(s) / static_cast<float>(segs);
        const float jitter = (nextRand(m_rngState) - 0.5f) * (18.0f + high * 28.0f);
        const float nx = cx + std::cos(baseAng) * reach * frac - std::sin(baseAng) * jitter;
        const float ny = cy + std::sin(baseAng) * reach * frac * 0.85f + std::cos(baseAng) * jitter;
        drawLine(px, py, nx, ny, chroma, inten, symMode, std::min(rotOrder, 6));
        px = nx;
        py = ny;
    }
}

void BalamDisplay::convertToRgba() {
    if (m_image.isNull() || m_image.width() != kWidth || m_image.height() != kHeight) {
        m_image = QImage(kWidth, kHeight, QImage::Format_RGBA8888);
    }
    uint8_t *raw = m_image.bits();
    if (!raw || m_image.isNull())
        return;

    const auto &lut = colorLut();
    const int stride = m_image.bytesPerLine();
    for (int y = 0; y < kHeight; ++y) {
        auto *dst = reinterpret_cast<uint32_t *>(raw + static_cast<size_t>(y) * stride);
        const uint16_t *src = m_fbFront.data() + static_cast<size_t>(y) * kWidth;
        for (int x = 0; x < kWidth; ++x)
            dst[x] = lut[src[x]];
    }
    m_textureDirty = true;
}

void BalamDisplay::stepFrame(float dt) {
    m_time += dt;

    float bass = 0.0f;
    float mid = 0.0f;
    float high = 0.0f;
    for (int i = 0; i < 32; ++i) {
        float target = m_playing ? m_spectrum[i]
                                 : (0.18f + 0.14f * std::sin(m_time * 1.9f + i * 0.35f) * std::cos(m_time * 0.7f + m_bank));
        target = std::clamp(target, 0.0f, 1.0f);
        const float rate = target > m_smoothSpec[i] ? 0.55f : 0.16f;
        m_smoothSpec[i] += (target - m_smoothSpec[i]) * rate;
        if (i < 6)
            bass += m_smoothSpec[i];
        else if (i < 18)
            mid += m_smoothSpec[i];
        else
            high += m_smoothSpec[i];
    }
    bass /= 6.0f;
    mid /= 12.0f;
    high /= 14.0f;
    const float vu = static_cast<float>(0.5 * (m_levelLeft + m_levelRight));
    const float energy = std::clamp(std::max(vu, (bass + mid + high) / 3.0f), 0.08f, 1.0f);

    // Beat / transient detector for _mtrig-style bursts.
    const float bassRise = bass - m_prevBass;
    m_prevBass = bass;
    if (bassRise > 0.08f && bass > 0.25f)
        m_beatEnv = std::min(1.0f, m_beatEnv + 0.75f);
    else
        m_beatEnv = std::max(0.0f, m_beatEnv - dt * 3.8f);

    // Inertial XY steering with smooth spring return when released.
    const float accel = 4.5f;
    m_vx += (static_cast<float>(m_padX) * accel - m_vx * 4.2f - m_px * 1.8f) * dt;
    m_vy += (static_cast<float>(m_padY) * accel - m_vy * 4.2f - m_py * 1.8f) * dt;
    m_px = std::clamp(m_px + m_vx * dt, -1.0f, 1.0f);
    m_py = std::clamp(m_py + m_vy * dt, -1.0f, 1.0f);

    // Right stick live zoom/rotation modulation with smooth damping.
    m_rotBias += (static_cast<float>(m_rightX) - m_rotBias) * std::min(1.0f, dt * 8.0f);
    m_zoomBias += (static_cast<float>(m_rightY) - m_zoomBias) * std::min(1.0f, dt * 8.0f);

    // A / B / C ADSR envelopes.
    auto stepAdsr = [dt](float &env, bool held) {
        if (held)
            env = std::min(1.0f, env + dt * 5.5f);
        else
            env = std::max(0.0f, env - dt * 2.2f);
    };
    stepAdsr(m_adsrA, m_buttonA);
    stepAdsr(m_adsrB, m_buttonB);
    stepAdsr(m_adsrC, m_buttonC);

    std::swap(m_fbFront, m_fbBack);

    const auto &layers = balam::kBanks[m_bank - 1][m_effect - 1].layers;
    bool hasFeedback = false;
    for (int i = 0; i < balam::kSubEffects; ++i) {
        if (layers[i].kind == balam::LayerFeedback) {
            renderFeedback(i, dt, bass, mid, energy);
            hasFeedback = true;
            break;
        }
    }
    if (!hasFeedback) {
        for (size_t i = 0; i < m_fbFront.size(); ++i) {
            const uint16_t src = m_fbBack[i];
            const int inten = static_cast<int>(src & 0xFFu) - 18;
            m_fbFront[i] = inten > 0 ? packPixel(static_cast<uint8_t>(src >> 8), static_cast<uint8_t>(inten)) : 0;
        }
    }

    bool drewGenerator = false;
    for (int i = 0; i < balam::kSubEffects; ++i) {
        switch (layers[i].kind) {
        case balam::LayerEmpty:
        case balam::LayerFeedback:
            break;
        case balam::LayerRing:
            renderRing(i, bass, mid, high, energy);
            drewGenerator = true;
            break;
        case balam::LayerStarfield:
            renderStarfield(i, dt, bass, energy);
            drewGenerator = true;
            break;
        case balam::LayerSpectrum:
            renderSpectrum(i, energy);
            drewGenerator = true;
            break;
        case balam::LayerPlasma:
            renderPlasma(i, mid, high, energy);
            drewGenerator = true;
            break;
        case balam::LayerParticles:
            renderParticles(i, dt, bass, energy);
            drewGenerator = true;
            break;
        case balam::LayerPolygon3D:
            renderPolygon3D(i, bass, mid, energy);
            drewGenerator = true;
            break;
        case balam::LayerWave:
            renderWaveSurface(i, bass, mid, energy);
            drewGenerator = true;
            break;
        case balam::LayerEmblem:
            renderEmblem(i, bass, energy);
            drewGenerator = true;
            break;
        case balam::LayerSpiralWeb:
            renderSpiralWeb(i, bass, mid, energy);
            drewGenerator = true;
            break;
        case balam::LayerGrid3D:
            renderGrid3D(i, bass, mid, energy);
            drewGenerator = true;
            break;
        case balam::LayerArcs:
            renderArcs(i, bass, high, energy);
            drewGenerator = true;
            break;
        }
    }
    if (!drewGenerator)
        renderRing(0, bass, mid, high, energy);

    convertToRgba();
}

QSGNode *BalamDisplay::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *) {
    auto *node = static_cast<QSGSimpleTextureNode *>(oldNode);
    if (!node) {
        node = new QSGSimpleTextureNode();
        node->setOwnsTexture(true);
        node->setFiltering(QSGTexture::Linear);
    }
    if (m_textureDirty && window() && !m_image.isNull()) {
        node->setTexture(window()->createTextureFromImage(m_image));
        m_textureDirty = false;
    }
    node->setRect(boundingRect());
    return node;
}
