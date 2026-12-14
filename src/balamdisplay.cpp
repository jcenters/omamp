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

// Precomputed 65,536-entry chroma-intensity -> RGBA8888 LUT for fast per-frame conversion.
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
        case balam::LayerPolygon: addUnique(QStringLiteral("POLY")); break;
        case balam::LayerStarfield: addUnique(QStringLiteral("STARS")); break;
        case balam::LayerRing: addUnique(QStringLiteral("RINGS")); break;
        case balam::LayerFeedback: addUnique(QStringLiteral("DVF")); break;
        case balam::LayerWave: addUnique(QStringLiteral("WAVE")); break;
        case balam::LayerEmblem: addUnique(QStringLiteral("CREST")); break;
        case balam::LayerPlasma: addUnique(QStringLiteral("PLASMA")); break;
        case balam::LayerParticles: addUnique(QStringLiteral("PARTICLES")); break;
        case balam::LayerSpectrum: addUnique(QStringLiteral("SPECTRUM")); break;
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
    if (presetSym == 4 || clampedOrd > 1) {
        outOrder = std::max(2, clampedOrd);
        return 4;
    }
    outOrder = 1;
    return std::clamp(presetSym, 0, 3);
}

void BalamDisplay::plotSymmetric(float x, float y, uint8_t chroma, uint8_t intensity,
                                 int symMode, int rotOrder, int pixRadius) {
    const float cx = kWidth * 0.5f + m_px * 72.0f;
    const float cy = kHeight * 0.5f + m_py * 48.0f;
    const float dx = x - cx;
    const float dy = y - cy;

    auto stamp = [&](float px, float py) {
        const int ix = static_cast<int>(std::lround(px));
        const int iy = static_cast<int>(std::lround(py));
        if (pixRadius <= 0) {
            plotPixel(ix, iy, chroma, intensity);
            return;
        }
        for (int oy = -pixRadius; oy <= pixRadius; ++oy) {
            for (int ox = -pixRadius; ox <= pixRadius; ++ox) {
                const int d2 = ox * ox + oy * oy;
                if (d2 <= pixRadius * pixRadius) {
                    const uint8_t falloff = static_cast<uint8_t>(
                        intensity * (1.0f - 0.35f * static_cast<float>(d2) / static_cast<float>(pixRadius * pixRadius + 1)));
                    plotPixel(ix + ox, iy + oy, chroma, falloff);
                }
            }
        }
    };

    if (symMode == 0) {
        stamp(x, y);
    } else if (symMode == 1) {
        stamp(cx + dx, cy + dy);
        stamp(cx - dx, cy + dy);
    } else if (symMode == 2) {
        stamp(cx + dx, cy + dy);
        stamp(cx + dx, cy - dy);
    } else if (symMode == 3) {
        stamp(cx + dx, cy + dy);
        stamp(cx - dx, cy + dy);
        stamp(cx + dx, cy - dy);
        stamp(cx - dx, cy - dy);
    } else {
        const int n = std::clamp(rotOrder, 2, 12);
        const float step = kTwoPi / static_cast<float>(n);
        for (int k = 0; k < n; ++k) {
            const float a = step * static_cast<float>(k);
            const float ca = std::cos(a);
            const float sa = std::sin(a);
            stamp(cx + dx * ca - dy * sa, cy + dx * sa + dy * ca);
        }
    }
}

void BalamDisplay::drawLine(float x0, float y0, float x1, float y1,
                            uint8_t chroma, uint8_t intensity, int symMode, int rotOrder) {
    const float dx = x1 - x0;
    const float dy = y1 - y0;
    const int steps = std::clamp(static_cast<int>(std::max(std::abs(dx), std::abs(dy))), 1, 240);
    for (int i = 0; i <= steps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        plotSymmetric(x0 + dx * t, y0 + dy * t, chroma, intensity, symMode, rotOrder, 0);
    }
}

void BalamDisplay::renderFeedback(int subIdx, float dt, float bass, float mid, float energy) {
    const auto &sub = balam::kBanks[m_bank - 1][m_effect - 1].layers[subIdx];

    const float baseZoom = 0.965f + static_cast<float>(sub.zoom) * 0.006f;
    float zoomX = std::clamp(baseZoom - bass * 0.045f - m_adsrC * 0.055f + m_zoomBias * 0.06f, 0.86f, 1.09f);
    float zoomY = std::clamp(baseZoom - bass * 0.045f - m_adsrC * 0.055f + m_zoomBias * 0.06f, 0.86f, 1.09f);

    const float baseSpin = static_cast<float>(sub.spin) * 0.005f;
    const float angle = baseSpin + (mid - 0.25f) * 0.025f + m_adsrB * 0.075f + m_rotBias * 0.08f;

    const float ca = std::cos(angle);
    const float sa = std::sin(angle);
    const float cx = kWidth * 0.5f + m_px * 44.0f;
    const float cy = kHeight * 0.5f + m_py * 30.0f;

    const int decay = std::clamp(static_cast<int>(10.0f + (1.0f - energy) * 9.0f - m_adsrA * 5.0f + dt * 30.0f), 4, 24);
    const int chromaShift = (m_adsrC > 0.15f) ? static_cast<int>(m_adsrC * 2.0f) : 0;

    for (int y = 0; y < kHeight; ++y) {
        const float dy = static_cast<float>(y) - cy;
        uint16_t *dstRow = m_fbFront.data() + static_cast<size_t>(y) * kWidth;
        for (int x = 0; x < kWidth; ++x) {
            const float dx = static_cast<float>(x) - cx;
            const float sx = cx + (dx * ca - dy * sa) * zoomX;
            const float sy = cy + (dx * sa + dy * ca) * zoomY;
            const int ix = static_cast<int>(sx);
            const int iy = static_cast<int>(sy);
            if (ix >= 0 && ix < kWidth && iy >= 0 && iy < kHeight) {
                const uint16_t src = m_fbBack[static_cast<size_t>(iy) * kWidth + static_cast<size_t>(ix)];
                const int inten = static_cast<int>(src & 0xFFu) - decay;
                if (inten > 0) {
                    uint8_t chroma = static_cast<uint8_t>(src >> 8);
                    if (chromaShift != 0) {
                        const uint8_t c1 = static_cast<uint8_t>(((chroma >> 4) + chromaShift) & 0xFu);
                        const uint8_t c2 = static_cast<uint8_t>((chroma + chromaShift) & 0xFu);
                        chroma = static_cast<uint8_t>((c1 << 4) | c2);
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

    const float r = static_cast<float>(sub.radius) * (0.65f + bass * 0.95f + m_adsrA * 0.65f);
    const int count = std::clamp<int>(sub.iter, 14, 64);
    const float pSpeed1 = 0.5f + static_cast<float>(sub.phaseA) * 0.18f;
    const float pSpeed2 = 0.4f + static_cast<float>(sub.phaseB) * 0.22f;
    const float cx = kWidth * 0.5f + m_px * 72.0f;
    const float cy = kHeight * 0.5f + m_py * 48.0f;

    const float baseCx = static_cast<float>(sub.colorX) + m_time * (0.7f + m_adsrC * 3.0f) + subIdx * 2.1f;
    const float baseCy = static_cast<float>(sub.colorY) + m_time * (0.45f + high * 2.0f);
    const int pixRad = std::clamp<int>(sub.pixRadius + (m_adsrA > 0.3f ? 1 : 0), 0, 2);

    for (int i = 0; i < count; ++i) {
        const float frac = static_cast<float>(i) / static_cast<float>(count);
        const float a = frac * kTwoPi + m_time * pSpeed1 + subIdx * 0.7f;
        const float spec = m_smoothSpec[static_cast<size_t>(i * 32 / count) & 31u];
        const float wobble = std::sin(a * (2.0f + (subIdx % 3)) + m_time * pSpeed2) * (10.0f + mid * 24.0f);
        const float rad = r + wobble + spec * 34.0f;
        const float x = cx + std::cos(a) * rad;
        const float y = cy + std::sin(a) * rad * 0.82f;
        const uint8_t chroma = makeChroma(baseCx + frac * 6.0f, baseCy + spec * 5.0f);
        const uint8_t inten = static_cast<uint8_t>(std::clamp(115.0f + (energy * 90.0f + spec * 120.0f + m_adsrA * 80.0f), 40.0f, 255.0f));
        plotSymmetric(x, y, chroma, inten, symMode, rotOrder, pixRad);
    }
}

void BalamDisplay::renderStarfield(int subIdx, float dt, float bass, float energy) {
    const auto &sub = balam::kBanks[m_bank - 1][m_effect - 1].layers[subIdx];
    const float speed = (0.45f + bass * 1.45f + m_adsrA * 1.1f) * dt;
    const float cx = kWidth * 0.5f + m_px * 72.0f;
    const float cy = kHeight * 0.5f + m_py * 48.0f;
    const float colorShift = static_cast<float>(sub.colorX) + m_time * 0.8f;

    for (auto &s : m_stars) {
        s.z -= speed;
        if (s.z <= 0.06f) {
            s.x = (nextRand(m_rngState) - 0.5f) * 2.0f;
            s.y = (nextRand(m_rngState) - 0.5f) * 2.0f;
            s.z = 1.6f + nextRand(m_rngState) * 0.5f;
            s.chroma = makeChroma(colorShift + nextRand(m_rngState) * 6.0f, 8.0f + nextRand(m_rngState) * 7.0f);
        }
        const float invZ = 1.0f / s.z;
        const float sx = cx + s.x * 130.0f * invZ;
        const float sy = cy + s.y * 90.0f * invZ;
        const uint8_t inten = static_cast<uint8_t>(std::clamp((1.0f - s.z * 0.42f) * (190.0f + energy * 80.0f), 30.0f, 255.0f));
        const int rad = (s.z < 0.45f) ? 1 : 0;
        plotSymmetric(sx, sy, s.chroma, inten, 0, 1, rad);
    }
}

void BalamDisplay::renderSpectrum(int subIdx, float energy) {
    const auto &sub = balam::kBanks[m_bank - 1][m_effect - 1].layers[subIdx];
    int rotOrder = 1;
    const int symMode = effectiveSymmetry(sub.symMode, sub.rotOrder, rotOrder);
    const float cx = kWidth * 0.5f + m_px * 60.0f;
    const float cy = kHeight * 0.5f + m_py * 40.0f;
    const float baseCx = static_cast<float>(sub.colorX) + m_time * 0.9f;
    const float baseCy = static_cast<float>(sub.colorY) + m_time * 0.5f;

    for (int i = 0; i < 32; ++i) {
        const float v = m_smoothSpec[i];
        const float barLen = 10.0f + v * (78.0f + m_adsrA * 38.0f);
        const float ang = (static_cast<float>(i) / 32.0f) * kTwoPi + m_time * (0.4f + m_adsrB * 1.4f);
        const float x0 = cx + std::cos(ang) * 18.0f;
        const float y0 = cy + std::sin(ang) * 14.0f;
        const float x1 = cx + std::cos(ang) * (18.0f + barLen);
        const float y1 = cy + std::sin(ang) * (14.0f + barLen * 0.78f);
        const uint8_t chroma = makeChroma(baseCx + i * 0.35f, baseCy + v * 7.0f);
        const uint8_t inten = static_cast<uint8_t>(std::clamp(95.0f + v * 155.0f + energy * 40.0f, 35.0f, 255.0f));
        drawLine(x0, y0, x1, y1, chroma, inten, symMode, std::min(rotOrder, 6));
    }
}

void BalamDisplay::renderPlasma(int subIdx, float mid, float high, float energy) {
    const auto &sub = balam::kBanks[m_bank - 1][m_effect - 1].layers[subIdx];
    const float freqX = 0.042f + static_cast<float>(sub.phaseA) * 0.005f;
    const float freqY = 0.050f + static_cast<float>(sub.phaseB) * 0.005f;
    const float t = m_time * (1.2f + mid * 1.6f + m_adsrB * 1.5f);
    const float cOff = m_time * (1.4f + m_adsrC * 4.0f) + m_bank * 1.7f;
    const int step = m_compact ? 4 : 3;
    const float maxInten = std::clamp(90.0f + energy * 120.0f + high * 60.0f + m_adsrA * 70.0f, 55.0f, 235.0f);

    for (int y = 0; y < kHeight; y += step) {
        const float fy = static_cast<float>(y) - kHeight * 0.5f - m_py * 40.0f;
        for (int x = 0; x < kWidth; x += step) {
            const float fx = static_cast<float>(x) - kWidth * 0.5f - m_px * 60.0f;
            const float v = std::sin(fx * freqX + t)
                            + std::cos(fy * freqY - t * 0.8f)
                            + std::sin((fx + fy) * 0.03f + t * 0.6f);
            if (v > 0.75f) {
                const uint8_t chroma = makeChroma(cOff + v * 3.5f, 8.0f + std::sin(v * 1.6f) * 6.0f);
                const uint8_t inten = static_cast<uint8_t>(std::clamp((v - 0.75f) * 0.55f * maxInten, 24.0f, 255.0f));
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
    const float cx = kWidth * 0.5f + m_px * 72.0f;
    const float cy = kHeight * 0.5f + m_py * 48.0f;
    const float swirl = 1.4f + bass * 2.8f + m_adsrB * 3.2f;
    const float baseCx = static_cast<float>(sub.colorX) + m_time * (1.1f + m_adsrC * 3.5f);

    for (auto &p : m_particles) {
        p.life -= dt * (0.45f + energy * 0.5f);
        if (p.life <= 0.0f) {
            const float a = nextRand(m_rngState) * kTwoPi;
            const float spd = (24.0f + nextRand(m_rngState) * 75.0f) * (0.7f + bass * 1.1f + m_adsrA * 0.9f);
            p.x = (nextRand(m_rngState) - 0.5f) * 14.0f;
            p.y = (nextRand(m_rngState) - 0.5f) * 14.0f;
            p.vx = std::cos(a) * spd;
            p.vy = std::sin(a) * spd;
            p.life = 0.65f + nextRand(m_rngState) * 0.8f;
            p.chroma = makeChroma(baseCx + nextRand(m_rngState) * 5.0f, 4.0f + nextRand(m_rngState) * 10.0f);
        }
        const float tx = -p.y * swirl * dt;
        const float ty = p.x * swirl * dt;
        p.x += p.vx * dt + tx;
        p.y += p.vy * dt + ty;

        const uint8_t inten = static_cast<uint8_t>(std::clamp(p.life * (175.0f + energy * 80.0f + m_adsrA * 70.0f), 25.0f, 255.0f));
        plotSymmetric(cx + p.x, cy + p.y, p.chroma, inten, symMode, std::min(rotOrder, 6), 1);
    }
}

void BalamDisplay::renderPolygon(int subIdx, float bass, float mid, float energy) {
    const auto &sub = balam::kBanks[m_bank - 1][m_effect - 1].layers[subIdx];
    int rotOrder = 1;
    const int symMode = effectiveSymmetry(sub.symMode, sub.rotOrder, rotOrder);
    const int sides = std::clamp<int>(sub.iter, 3, 9);
    const float rad = static_cast<float>(sub.radius) * 0.75f + bass * 58.0f + m_adsrA * 34.0f;
    const float rot = m_time * (0.85f + mid * 1.3f + m_adsrB * 2.2f);
    const float cx = kWidth * 0.5f + m_px * 65.0f;
    const float cy = kHeight * 0.5f + m_py * 42.0f;
    const uint8_t chroma = makeChroma(m_time * (1.2f + m_adsrC * 3.0f) + sub.colorX, 10.0f + bass * 5.0f);
    const uint8_t inten = static_cast<uint8_t>(std::clamp(140.0f + energy * 110.0f + m_adsrA * 60.0f, 80.0f, 255.0f));

    for (int i = 0; i < sides; ++i) {
        const float a0 = rot + (static_cast<float>(i) / static_cast<float>(sides)) * kTwoPi;
        const float a1 = rot + (static_cast<float>((i + 1) % sides) / static_cast<float>(sides)) * kTwoPi;
        drawLine(cx + std::cos(a0) * rad, cy + std::sin(a0) * rad * 0.85f,
                 cx + std::cos(a1) * rad, cy + std::sin(a1) * rad * 0.85f,
                 chroma, inten, symMode, std::min(rotOrder, 4));
    }
}

void BalamDisplay::renderWaveSurface(int subIdx, float bass, float mid, float energy) {
    const auto &sub = balam::kBanks[m_bank - 1][m_effect - 1].layers[subIdx];
    const float cx = kWidth * 0.5f + m_px * 50.0f;
    const float cy = kHeight * 0.5f + m_py * 38.0f;
    const float amp = 22.0f + bass * 46.0f + m_adsrA * 30.0f;
    const float baseCx = m_time * (1.0f + m_adsrC * 3.0f) + sub.colorX;

    for (int x = 16; x < kWidth - 16; x += 2) {
        const float nx = (static_cast<float>(x) - cx) / (kWidth * 0.5f);
        const int band = static_cast<int>(std::clamp((nx + 1.0f) * 16.0f, 0.0f, 31.0f));
        const float spec = m_smoothSpec[band];
        const float y = cy + std::sin(nx * 5.5f + m_time * (2.2f + mid * 2.0f)) * amp * (0.4f + spec);
        const uint8_t chroma = makeChroma(baseCx + nx * 4.0f, 6.0f + spec * 9.0f);
        const uint8_t inten = static_cast<uint8_t>(std::clamp(110.0f + spec * 145.0f + energy * 40.0f, 50.0f, 255.0f));
        plotSymmetric(static_cast<float>(x), y, chroma, inten, 2, 1, 1);
    }
}

void BalamDisplay::renderEmblem(int subIdx, float bass, float energy) {
    const auto &sub = balam::kBanks[m_bank - 1][m_effect - 1].layers[subIdx];
    const float cx = kWidth * 0.5f + m_px * 55.0f;
    const float cy = kHeight * 0.5f + m_py * 35.0f;
    const int points = std::clamp<int>(sub.iter, 6, 12);
    const float r1 = 22.0f + bass * 42.0f + m_adsrA * 28.0f;
    const float r2 = r1 * 0.45f;
    const float rot = m_time * (0.65f + m_adsrB * 2.0f) + subIdx;
    const uint8_t chroma = makeChroma(m_time * 1.4f + sub.colorX, 12.0f);
    const uint8_t inten = static_cast<uint8_t>(std::clamp(135.0f + energy * 120.0f, 70.0f, 255.0f));

    for (int i = 0; i < points; ++i) {
        const float a0 = rot + static_cast<float>(i) * (kTwoPi / static_cast<float>(points));
        const float a1 = rot + (static_cast<float>(i) + 0.5f) * (kTwoPi / static_cast<float>(points));
        const float a2 = rot + (static_cast<float>(i) + 1.0f) * (kTwoPi / static_cast<float>(points));
        drawLine(cx + std::cos(a0) * r1, cy + std::sin(a0) * r1 * 0.85f,
                 cx + std::cos(a1) * r2, cy + std::sin(a1) * r2 * 0.85f,
                 chroma, inten, 0, 1);
        drawLine(cx + std::cos(a1) * r2, cy + std::sin(a1) * r2 * 0.85f,
                 cx + std::cos(a2) * r1, cy + std::sin(a2) * r1 * 0.85f,
                 chroma, inten, 0, 1);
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
        const float rate = target > m_smoothSpec[i] ? 0.52f : 0.16f;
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
        case balam::LayerPolygon:
            renderPolygon(i, bass, mid, energy);
            drewGenerator = true;
            break;
        case balam::LayerStarfield:
            renderStarfield(i, dt, bass, energy);
            drewGenerator = true;
            break;
        case balam::LayerRing:
            renderRing(i, bass, mid, high, energy);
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
        case balam::LayerPlasma:
            renderPlasma(i, mid, high, energy);
            drewGenerator = true;
            break;
        case balam::LayerParticles:
            renderParticles(i, dt, bass, energy);
            drewGenerator = true;
            break;
        case balam::LayerSpectrum:
            renderSpectrum(i, energy);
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
