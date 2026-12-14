#pragma once

// Clean-room, original VLM-class light-synth preset engine for Balam.
// Architecture modeled on classic 1990s console light machines:
//   - 10 banks x 9 effects = 90 distinct presets (Banks 1-9 + Secret Bank 10)
//   - 6 layered sub-effects per preset
//   - Per-preset LFO oscillator modulation routing (zoom, spin, orbit, spiral, chroma)
//   - 5 Digital Video Feedback modes (tunnel, quad-kaleidoscope, liquid-fire, vortex, mirror-echo)
//   - Rotational spiral symmetry (angle step + radial scale + intensity/chroma shift)
//   - Beat-triggered bursts + inertial XY steering + A/B/C ADSR envelopes

#include <array>
#include <cstdint>

namespace balam {

inline constexpr int kBankCount = 10;      // Banks 1..9 + Secret Bank 10
inline constexpr int kEffectsPerBank = 9;  // Effects 1..9 per bank
inline constexpr int kSubEffects = 6;      // Up to 6 layered sub-effects per preset

enum LayerKind : uint8_t {
    LayerEmpty = 0,
    LayerFeedback = 1,    // Digital Video Feedback (5 modes via variant)
    LayerRing = 2,        // Multi-harmonic Lissajous / spirograph rings
    LayerStarfield = 3,   // 3D perspective warp starfield
    LayerSpectrum = 4,    // Audio spectrum (radial, horizontal mirror, circular wave, burst)
    LayerPlasma = 5,      // 4-wave interference chroma plasma
    LayerParticles = 6,   // Physics particles (fountain, vortex, gravity, burst)
    LayerPolygon3D = 7,   // True 3D projected wireframe (cube, octahedron, pyramid, torus, star, prism)
    LayerWave = 8,        // Harmonic oscilloscope & Lissajous ribbons
    LayerEmblem = 9,      // Rotating star-crest / mandala
    LayerSpiralWeb = 10,  // Phyllotaxis / spiral fractal bursts
    LayerGrid3D = 11,     // 3D perspective floor/ceiling synth grid
    LayerArcs = 12,       // Audio-reactive branching energy arcs
};

enum FeedbackMode : uint8_t {
    FbTunnel = 0,         // Classic affine zoom + rotate + phosphor blur
    FbKaleidoQuad = 1,    // 4-quadrant mirrored kaleidoscope feedback
    FbLiquidFire = 2,     // Upward/outward thermal melt & shimmer
    FbVortexSwirl = 3,    // Shear-twisted spiral vortex feedback
    FbMirrorEcho = 4,     // Horizontal/vertical mirror echo with chroma drift
};

// Modulation flags (mirrors classic console light-machine oscillator links)
enum ModFlags : uint8_t {
    ModNone = 0,
    ModZoomLfo = 1 << 0,      // LFO modulates feedback zoom
    ModSpinLfo = 1 << 1,      // LFO modulates feedback/geometry rotation
    ModOrbitLfo = 1 << 2,     // LFO orbits center X/Y
    ModChromaLfo = 1 << 3,    // Fast chroma cycling
    ModBeatKick = 1 << 4,     // Bass transient triggers burst/zoom kick
    ModSpiralScale = 1 << 5,  // Rotational copies spiral outward/inward
};

struct SubEffect {
    uint8_t kind = LayerEmpty;
    uint8_t variant = 0;       // Generator sub-mode (FeedbackMode, 3D shape, spectrum style, etc.)
    uint8_t symMode = 0;       // 0=off, 1=H, 2=V, 3=Quad, 4=Rotational, 5=Spiral-Rotational
    uint8_t rotOrder = 1;      // 1..12 rotational fold count
    uint8_t pixRadius = 0;     // 0..2 pixel stamp radius
    uint8_t colorX = 0;        // 0..15 chroma X seed
    uint8_t colorY = 0;        // 0..15 chroma Y seed
    uint8_t iter = 24;         // point/vertex count
    uint8_t radius = 48;       // base radius / scale
    int8_t spin = 0;           // angular velocity (-12..12)
    int8_t zoomX = -4;         // feedback X zoom (-12..12)
    int8_t zoomY = -4;         // feedback Y zoom (-12..12)
    uint8_t phaseA = 3;        // harmonic / LFO speed A
    uint8_t phaseB = 2;        // harmonic / LFO speed B
    uint8_t modFlags = 0;      // ModFlags bitmask
    uint8_t decay = 10;        // feedback intensity decay (4..24)
};

struct EffectPreset {
    std::array<SubEffect, kSubEffects> layers{};
};

// Pure-math 16-bit chroma-intensity (Cr1:4, Cr2:4, Intensity:8) -> RGBA8888 conversion.
inline constexpr uint32_t chromaToRgba(uint16_t ci) {
    const uint32_t intensity = ci & 0xFFu;
    const uint32_t u = (ci >> 12) & 0xFu; // 0..15 (blue -> red)
    const uint32_t v = (ci >> 8) & 0xFu;  // 0..15 (violet/red/blue -> cyan/green/yellow)

    const uint32_t rRaw = (u >= 8u) ? 255u : (u * 34u);
    const uint32_t bRaw = (u <= 7u) ? 255u : ((15u - u) * 34u);
    const uint32_t gRaw = (v >= 8u) ? 255u : (v * 34u);

    const uint32_t r = (rRaw * intensity + 127u) / 255u;
    const uint32_t g = (gRaw * intensity + 127u) / 255u;
    const uint32_t b = (bRaw * intensity + 127u) / 255u;
    return (r > 255u ? 255u : r)
           | ((g > 255u ? 255u : g) << 8)
           | ((b > 255u ? 255u : b) << 16)
           | (0xFFu << 24);
}

inline constexpr std::array<std::array<EffectPreset, kEffectsPerBank>, kBankCount> buildBanks() {
    std::array<std::array<EffectPreset, kEffectsPerBank>, kBankCount> banks{};

    constexpr uint8_t kFbModes[10][9] = {
        {0, 0, 1, 3, 0, 4, 1, 3, 2}, // Bank 1: Lissajous Rings & Kaleidoscope Spirals
        {0, 3, 0, 1, 0, 4, 3, 0, 1}, // Bank 2: Hyperspace & 3D Tunnels
        {1, 0, 4, 2, 3, 0, 1, 4, 3}, // Bank 3: Audio Spectrum Mandalas
        {2, 3, 1, 2, 0, 4, 2, 3, 1}, // Bank 4: Liquid Plasma & Solar Fire
        {3, 0, 2, 1, 3, 4, 0, 2, 3}, // Bank 5: Particle Vortexes & Fountains
        {0, 1, 3, 4, 0, 1, 3, 2, 0}, // Bank 6: 3D Sacred Geometry
        {4, 0, 2, 3, 1, 4, 0, 2, 3}, // Bank 7: Harmonic Oscilloscopes & Grids
        {1, 3, 0, 4, 2, 1, 3, 0, 4}, // Bank 8: Celestial Crests & Plasma Arcs
        {3, 1, 2, 4, 0, 3, 1, 2, 4}, // Bank 9: Hyper-Layered Chaos
        {1, 3, 0, 2, 1, 4, 3, 0, 1}, // Bank 10: Secret Balam Sanctuary
    };

    for (int b = 0; b < kBankCount; ++b) {
        for (int e = 0; e < kEffectsPerBank; ++e) {
            EffectPreset p{};
            const uint8_t h = static_cast<uint8_t>((b * 11 + e * 7 + 3) & 15);
            const uint8_t h2 = static_cast<uint8_t>((h + 5 + (e % 4) * 2) & 15);
            const uint8_t cy = static_cast<uint8_t>((b * 3 + e * 5 + 4) & 15);
            const int8_t spin = static_cast<int8_t>((((e * 3 + b) % 9) - 4) * 2);
            const int8_t negSpin = static_cast<int8_t>(-spin);
            const int8_t zx = static_cast<int8_t>(-8 + ((e * 3 + b) % 7) * 2);
            const int8_t zy = static_cast<int8_t>((e % 3 == 0) ? zx : (zx + ((e % 2 == 0) ? 3 : -3)));
            const uint8_t symOrd = static_cast<uint8_t>(3 + ((b * 2 + e) % 8));
            const uint8_t fbMode = kFbModes[b][e];
            const uint8_t fbMod = static_cast<uint8_t>(
                ((e % 2 == 0) ? ModZoomLfo : 0)
                | ((e % 3 == 0) ? ModSpinLfo : 0)
                | (((b + e) % 2 == 0) ? ModBeatKick : 0)
                | (((e % 4) == 3) ? ModChromaLfo : 0));
            const uint8_t decay = static_cast<uint8_t>(7 + ((b + e * 2) % 9));

            p.layers[0] = SubEffect{
                LayerFeedback, fbMode, 0, 1, 0, h, cy, 0, 0, spin, zx, zy,
                static_cast<uint8_t>(2 + (e % 6)), static_cast<uint8_t>(3 + (b % 5)), fbMod, decay};

            const uint8_t genMod = static_cast<uint8_t>(
                ModBeatKick
                | ((e % 2 == 1) ? ModOrbitLfo : 0)
                | ((e % 3 == 2) ? ModSpiralScale : 0)
                | ((b % 2 == 1) ? ModChromaLfo : 0));

            switch (b) {
            case 0: // Bank 1: Lissajous Rings & Kaleidoscope Spirals
                p.layers[1] = {LayerRing, static_cast<uint8_t>(e % 4),
                               static_cast<uint8_t>(e % 3 == 0 ? 5 : 4), symOrd,
                               static_cast<uint8_t>(e % 2), h, cy,
                               static_cast<uint8_t>(18 + e * 4), static_cast<uint8_t>(24 + e * 6),
                               spin, 0, 0, static_cast<uint8_t>(2 + e % 6), static_cast<uint8_t>(3 + (e * 2) % 7), genMod, 0};
                if (e >= 2)
                    p.layers[2] = {LayerSpiralWeb, static_cast<uint8_t>(e % 3), 4, static_cast<uint8_t>(3 + e % 5),
                                   0, h2, 14, static_cast<uint8_t>(28 + e * 4), static_cast<uint8_t>(38 + e * 4),
                                   negSpin, 0, 0, 4, 5, static_cast<uint8_t>(ModBeatKick | ModChromaLfo), 0};
                if (e >= 5)
                    p.layers[3] = {LayerArcs, static_cast<uint8_t>(e % 3), 3, 1, 0, static_cast<uint8_t>((h + 8) & 15), 15,
                                   12, 50, spin, 0, 0, 5, 3, ModBeatKick, 0};
                break;

            case 1: // Bank 2: Hyperspace Starfields & 3D Tunnels
                p.layers[1] = {LayerStarfield, static_cast<uint8_t>(e % 3), 0, 1, 1, h, cy, 96,
                               static_cast<uint8_t>(32 + e * 5), spin, -8, -8, 4, 3, static_cast<uint8_t>(ModBeatKick | ModOrbitLfo), 0};
                p.layers[2] = {LayerGrid3D, static_cast<uint8_t>(e % 3), 0, 1, 0, h2, 13, 16,
                               static_cast<uint8_t>(30 + e * 4), negSpin, 0, 0, 3, 4, ModBeatKick, 0};
                if (e % 2 == 1)
                    p.layers[3] = {LayerPolygon3D, static_cast<uint8_t>(e % 6), 4, 2, 0, static_cast<uint8_t>((h + 9) & 15), 14,
                                   6, static_cast<uint8_t>(36 + e * 4), spin, 0, 0, 4, 5, genMod, 0};
                break;

            case 2: // Bank 3: Audio Spectrum Mandalas
                p.layers[1] = {LayerSpectrum, static_cast<uint8_t>(e % 4),
                               static_cast<uint8_t>(e % 2 == 0 ? 4 : 3), static_cast<uint8_t>(2 + e % 6), 0,
                               h, cy, 32, static_cast<uint8_t>(26 + e * 5), spin, 0, 0,
                               static_cast<uint8_t>(2 + e % 5), 4, genMod, 0};
                if (e >= 2)
                    p.layers[2] = {LayerRing, static_cast<uint8_t>((e + 1) % 4), 5, static_cast<uint8_t>(4 + e % 5), 1,
                                   h2, 14, 24, 36, negSpin, 0, 0, 6, 3, static_cast<uint8_t>(ModSpiralScale | ModBeatKick), 0};
                if (e >= 5)
                    p.layers[3] = {LayerParticles, static_cast<uint8_t>(e % 4), 4, 4, 1,
                                   static_cast<uint8_t>((h + 4) & 15), 12, 80, 44, spin, 0, 0, 4, 5, ModBeatKick, 0};
                break;

            case 3: // Bank 4: Liquid Plasma & Solar Fire
                p.layers[1] = {LayerPlasma, static_cast<uint8_t>(e % 4), 0, 1, 0, h, cy, 32,
                               static_cast<uint8_t>(24 + e * 5), spin, -3, -3,
                               static_cast<uint8_t>(2 + e % 6), static_cast<uint8_t>(3 + e % 5),
                               static_cast<uint8_t>(ModChromaLfo | ModOrbitLfo), 0};
                p.layers[2] = {LayerWave, static_cast<uint8_t>(e % 4), 2, 1, 1, h2, 15, 48,
                               static_cast<uint8_t>(28 + e * 4), negSpin, 0, 0, 5, 3, genMod, 0};
                if (e >= 4)
                    p.layers[3] = {LayerArcs, static_cast<uint8_t>(e % 3), 4, 4, 0,
                                   static_cast<uint8_t>((h + 6) & 15), 15, 10, 46, spin, 0, 0, 6, 4, ModBeatKick, 0};
                break;

            case 4: // Bank 5: Particle Vortexes & Gravity Fountains
                p.layers[1] = {LayerParticles, static_cast<uint8_t>(e % 4),
                               static_cast<uint8_t>(e % 3 == 0 ? 5 : 4), static_cast<uint8_t>(2 + e % 6), 1,
                               h, cy, 96, static_cast<uint8_t>(32 + e * 5), spin, -5, -5,
                               static_cast<uint8_t>(3 + e % 5), 5, genMod, 0};
                if (e % 2 == 0)
                    p.layers[2] = {LayerSpiralWeb, static_cast<uint8_t>(e % 3), 4, 3, 0, h2, 13, 36, 34, negSpin, 0, 0, 4, 5, ModBeatKick, 0};
                else
                    p.layers[2] = {LayerSpectrum, static_cast<uint8_t>(e % 4), 3, 1, 0, h2, 14, 32, 32, negSpin, 0, 0, 3, 4, ModBeatKick, 0};
                if (e >= 5)
                    p.layers[3] = {LayerStarfield, 1, 0, 1, 0, static_cast<uint8_t>((h + 10) & 15), 14, 96, 40, 2, 0, 0, 5, 2, ModBeatKick, 0};
                break;

            case 5: // Bank 6: 3D Sacred Geometry Polygons & Prisms
                p.layers[1] = {LayerPolygon3D, static_cast<uint8_t>(e % 6),
                               static_cast<uint8_t>(e % 3 == 0 ? 0 : 4), static_cast<uint8_t>(1 + e % 4), 0,
                               h, cy, static_cast<uint8_t>(3 + e % 6), static_cast<uint8_t>(34 + e * 4),
                               spin, -4, -4, 4, 3, genMod, 0};
                p.layers[2] = {LayerPolygon3D, static_cast<uint8_t>((e + 3) % 6), 3, 1, 0,
                               h2, 14, static_cast<uint8_t>(4 + (e + 2) % 5), static_cast<uint8_t>(50 - e * 2),
                               negSpin, 0, 0, 5, 4, static_cast<uint8_t>(ModSpinLfo | ModBeatKick), 0};
                if (e >= 3)
                    p.layers[3] = {LayerRing, static_cast<uint8_t>(e % 4), 5, 6, 0,
                                   static_cast<uint8_t>((h + 4) & 15), 11, 24, 28, spin, 0, 0, 6, 3, ModSpiralScale, 0};
                break;

            case 6: // Bank 7: Harmonic Oscilloscopes & Synthwave Grids
                p.layers[1] = {LayerWave, static_cast<uint8_t>(e % 4),
                               static_cast<uint8_t>(e % 2 == 0 ? 2 : 3), 1, 1, h, cy, 64,
                               static_cast<uint8_t>(28 + e * 5), spin, -3, -3,
                               static_cast<uint8_t>(3 + e % 6), static_cast<uint8_t>(2 + e % 5), genMod, 0};
                p.layers[2] = {LayerGrid3D, static_cast<uint8_t>(e % 3), 0, 1, 0, h2, 12, 18, 36, negSpin, 0, 0, 4, 5, ModBeatKick, 0};
                if (e >= 3)
                    p.layers[3] = {LayerSpectrum, static_cast<uint8_t>((e + 2) % 4), 1, 1, 0,
                                   static_cast<uint8_t>((h + 7) & 15), 14, 32, 34, spin, 0, 0, 5, 3, ModBeatKick, 0};
                break;

            case 7: // Bank 8: Celestial Crests & Plasma Arcs
                p.layers[1] = {LayerEmblem, static_cast<uint8_t>(e % 4),
                               static_cast<uint8_t>(e % 2 == 0 ? 0 : 4), static_cast<uint8_t>(2 + e % 4), 0,
                               h, cy, static_cast<uint8_t>(6 + e % 6), static_cast<uint8_t>(30 + e * 4),
                               spin, -5, -5, 4, 3, genMod, 0};
                p.layers[2] = {LayerArcs, static_cast<uint8_t>(e % 3), 4, static_cast<uint8_t>(4 + e % 5), 0,
                               h2, 15, 14, 48, negSpin, 0, 0, 5, 4, static_cast<uint8_t>(ModBeatKick | ModChromaLfo), 0};
                if (e >= 4)
                    p.layers[3] = {LayerSpiralWeb, static_cast<uint8_t>(e % 3), 5, 6, 1,
                                   static_cast<uint8_t>((h + 10) & 15), 13, 32, 42, spin, 0, 0, 3, 5, ModSpiralScale, 0};
                break;

            case 8: // Bank 9: Hyper-Layered Chaos Combos
                p.layers[1] = {LayerPlasma, static_cast<uint8_t>(e % 4), 0, 1, 0, h, cy, 32, 36, spin, -6, -6, 5, 4, ModChromaLfo, 0};
                p.layers[2] = {LayerParticles, static_cast<uint8_t>(e % 4), 5, static_cast<uint8_t>(3 + e % 4), 1,
                               h2, 14, 96, 46, negSpin, 0, 0, 6, 4, genMod, 0};
                p.layers[3] = {LayerPolygon3D, static_cast<uint8_t>(e % 6), 4, 3, 0,
                               static_cast<uint8_t>((h + 9) & 15), 15, 6, 40, spin, 0, 0, 5, 5, ModBeatKick, 0};
                p.layers[4] = {LayerSpectrum, static_cast<uint8_t>(e % 4), 4, 4, 0,
                               static_cast<uint8_t>((h + 12) & 15), 11, 32, 42, negSpin, 0, 0, 4, 3, ModBeatKick, 0};
                break;

            case 9: // Bank 10 (Secret Balam Bank): Mayan Jaguar Solar-Eclipse & Deep-Space Combos
                p.layers[1] = {LayerStarfield, static_cast<uint8_t>(e % 3), 0, 1, 1, 14, 12, 96, 44, spin, -7, -7, 5, 4, ModBeatKick, 0};
                p.layers[2] = {LayerEmblem, static_cast<uint8_t>(e % 4), 5, static_cast<uint8_t>(4 + e % 5), 0,
                               static_cast<uint8_t>((12 + e) & 15), 14,
                               static_cast<uint8_t>(8 + e % 4), static_cast<uint8_t>(32 + e * 4), spin, 0, 0, 4, 5, genMod, 0};
                p.layers[3] = {LayerSpiralWeb, static_cast<uint8_t>(e % 3), 5, static_cast<uint8_t>(6 + (e % 4) * 2), 1,
                               static_cast<uint8_t>((2 + e * 2) & 15), 13, 32, 48, negSpin, 0, 0, 6, 4,
                               static_cast<uint8_t>(ModSpiralScale | ModChromaLfo), 0};
                if (e % 2 == 0)
                    p.layers[4] = {LayerPolygon3D, static_cast<uint8_t>(e % 6), 4, 4, 0,
                                   static_cast<uint8_t>((h + 7) & 15), 15, 6, 40, spin, 0, 0, 5, 3, ModBeatKick, 0};
                else
                    p.layers[4] = {LayerArcs, static_cast<uint8_t>(e % 3), 4, 6, 0,
                                   static_cast<uint8_t>((h + 5) & 15), 15, 16, 44, negSpin, 0, 0, 4, 6, ModBeatKick, 0};
                break;
            }

            banks[b][e] = p;
        }
    }
    return banks;
}

inline constexpr auto kBanks = buildBanks();

} // namespace balam
