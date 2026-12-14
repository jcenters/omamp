#pragma once

// Clean-room, original preset bank and analytic chroma-intensity color model for Balam,
// Omamp's interactive light-synth visualizer (inspired by classic 1990s console light machines).
// 10 banks x 9 effects x 6 layered sub-effects (Banks 1-9 plus Secret Bank 10).

#include <array>
#include <cstdint>

namespace balam {

inline constexpr int kBankCount = 10;      // Banks 1..9 + secret Bank 10
inline constexpr int kEffectsPerBank = 9;  // Effects 1..9 per bank
inline constexpr int kSubEffects = 6;      // Up to 6 layered sub-effects per preset

enum LayerKind : uint8_t {
    LayerEmpty = 0,
    LayerPolygon = 1,
    LayerStarfield = 2,
    LayerRing = 3,
    LayerFeedback = 4,
    LayerWave = 5,
    LayerEmblem = 6,
    LayerPlasma = 7,
    LayerParticles = 8,
    LayerSpectrum = 9,
};

struct SubEffect {
    uint8_t kind = LayerEmpty;
    uint8_t symMode = 0;       // 0=off, 1=H, 2=V, 3=Quad, 4=Rotational
    uint8_t rotOrder = 1;      // 1..12 rotational fold count
    uint8_t pixRadius = 0;     // 0..2 pixel stamp radius
    uint8_t colorX = 0;        // 0..15 chroma X seed
    uint8_t colorY = 0;        // 0..15 chroma Y seed
    uint8_t iter = 24;         // point/vertex count
    uint8_t radius = 48;       // base radius / scale
    int8_t spin = 0;           // feedback / geometry angular velocity (-12..12)
    int8_t zoom = -4;          // feedback zoom delta (-12..12, negative = zoom out/tunnel)
    uint8_t phaseA = 4;        // oscillator speed A
    uint8_t phaseB = 3;        // oscillator speed B
};

struct EffectPreset {
    std::array<SubEffect, kSubEffects> layers{};
};

// Pure-math 16-bit chroma-intensity (Cr1:4, Cr2:4, Intensity:8) -> RGBA8888 conversion.
inline constexpr uint32_t chromaToRgba(uint16_t ci) {
    const uint32_t intensity = ci & 0xFFu;
    const uint32_t u = (ci >> 12) & 0xFu; // 0..15 (blue -> red)
    const uint32_t v = (ci >> 8) & 0xFu;  // 0..15 (magenta/blue/red -> yellow/green/cyan)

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

// Deterministically builds all 10 banks x 9 effects with distinct, curated visual identities.
inline constexpr std::array<std::array<EffectPreset, kEffectsPerBank>, kBankCount> buildBanks() {
    std::array<std::array<EffectPreset, kEffectsPerBank>, kBankCount> banks{};

    for (int b = 0; b < kBankCount; ++b) {
        for (int e = 0; e < kEffectsPerBank; ++e) {
            EffectPreset p{};
            const uint8_t cx = static_cast<uint8_t>((b * 3 + e * 2) & 15);
            const uint8_t cy = static_cast<uint8_t>((b * 5 + e * 3 + 6) & 15);
            const int8_t spin = static_cast<int8_t>(((e % 5) - 2) * 3 + (b % 2 == 0 ? 1 : -1));
            const int8_t negSpin = static_cast<int8_t>(-spin);
            const int8_t zoom = static_cast<int8_t>(-6 + (e % 4) * 2);
            const uint8_t symOrd = static_cast<uint8_t>(2 + ((b + e) % 7));

            // Layer 0: Digital Video Feedback (present on almost every bank for lush neon trails)
            if (!(b == 6 && e == 0)) {
                p.layers[0] = SubEffect{
                    LayerFeedback, 0, 1, 0, cx, cy, 0, 0, spin, zoom,
                    static_cast<uint8_t>(2 + e % 5), static_cast<uint8_t>(3 + b % 4)};
            }

            switch (b) {
            case 0: // Bank 1: Neon Rings & Kaleidoscope Feedback
                p.layers[1] = {LayerRing, 4, symOrd, static_cast<uint8_t>(e % 2), cx, cy,
                               static_cast<uint8_t>(18 + e * 4), static_cast<uint8_t>(26 + e * 6),
                               spin, 0, static_cast<uint8_t>(3 + e), static_cast<uint8_t>(2 + e % 4)};
                if (e >= 3)
                    p.layers[2] = {LayerRing, 3, 1, 0, static_cast<uint8_t>((cx + 6) & 15), cy,
                                   static_cast<uint8_t>(16 + e * 2), static_cast<uint8_t>(54 - e * 3),
                                   static_cast<int8_t>(negSpin), 0, 5, 4};
                if (e >= 6)
                    p.layers[3] = {LayerSpectrum, 4, 4, 0, static_cast<uint8_t>((cx + 10) & 15), 12, 32, 40, 2, 0, 4, 3};
                break;

            case 1: // Bank 2: Hyperspace Starfields & Tunnel Warps
                p.layers[1] = {LayerStarfield, 0, 1, 1, cx, cy, 96, static_cast<uint8_t>(30 + e * 5), spin, -8, 4, 3};
                p.layers[2] = {LayerRing, static_cast<uint8_t>(e % 4), symOrd, 0,
                               static_cast<uint8_t>((cx + 5) & 15), 11, 24, static_cast<uint8_t>(22 + e * 5),
                               static_cast<int8_t>(negSpin), 0, 3, 5};
                if (e % 2 == 1)
                    p.layers[3] = {LayerPolygon, 4, 3, 0, static_cast<uint8_t>((cx + 9) & 15), 13,
                                   static_cast<uint8_t>(3 + e % 5), 42, spin, 0, 4, 2};
                break;

            case 2: // Bank 3: Spectrum Mandala & Radial Bursts
                p.layers[1] = {LayerSpectrum, 4, static_cast<uint8_t>(2 + (e % 5)), 0, cx, cy, 32,
                               static_cast<uint8_t>(28 + e * 5), spin, 0, static_cast<uint8_t>(3 + e % 4), 4};
                if (e >= 2)
                    p.layers[2] = {LayerRing, 4, static_cast<uint8_t>(4 + e % 5), 1,
                                   static_cast<uint8_t>((cx + 7) & 15), 14, 20, 36, negSpin, 0, 6, 3};
                if (e >= 5)
                    p.layers[3] = {LayerParticles, 3, 1, 1, static_cast<uint8_t>((cx + 4) & 15), 10, 64, 44, spin, 0, 4, 5};
                break;

            case 3: // Bank 4: Psychedelic Plasma & Liquid Trails
                p.layers[1] = {LayerPlasma, 0, 1, 0, cx, cy, 32, static_cast<uint8_t>(24 + e * 5),
                               spin, -3, static_cast<uint8_t>(2 + e), static_cast<uint8_t>(4 + e % 5)};
                p.layers[2] = {LayerRing, 3, 1, 1, static_cast<uint8_t>((cx + 8) & 15), 15,
                               static_cast<uint8_t>(16 + e * 3), static_cast<uint8_t>(30 + e * 4), negSpin, 0, 5, 3};
                if (e >= 4)
                    p.layers[3] = {LayerWave, 2, 1, 1, static_cast<uint8_t>((cx + 3) & 15), 12, 40, 38, 0, 0, 6, 4};
                break;

            case 4: // Bank 5: Particle Vortexes & Gravity Swirls
                p.layers[1] = {LayerParticles, 4, static_cast<uint8_t>(2 + (e % 5)), 1, cx, cy, 96,
                               static_cast<uint8_t>(32 + e * 5), spin, -5, static_cast<uint8_t>(4 + e % 4), 5};
                if (e % 3 != 0)
                    p.layers[2] = {LayerSpectrum, 3, 1, 0, static_cast<uint8_t>((cx + 6) & 15), 13, 32, 30, negSpin, 0, 3, 4};
                if (e >= 5)
                    p.layers[3] = {LayerStarfield, 0, 1, 0, static_cast<uint8_t>((cx + 11) & 15), 14, 96, 40, 2, 0, 5, 2};
                break;

            case 5: // Bank 6: Sacred Geometry Polygons & Prisms
                p.layers[1] = {LayerPolygon, 4, static_cast<uint8_t>(2 + (e % 4)), 0, cx, cy,
                               static_cast<uint8_t>(3 + e % 6), static_cast<uint8_t>(30 + e * 5), spin, -4, 4, 3};
                p.layers[2] = {LayerPolygon, 3, 1, 0, static_cast<uint8_t>((cx + 8) & 15), 14,
                               static_cast<uint8_t>(4 + (e + 2) % 5), static_cast<uint8_t>(52 - e * 3),
                               static_cast<int8_t>(negSpin), 0, 5, 4};
                if (e >= 4)
                    p.layers[3] = {LayerRing, 4, 6, 0, static_cast<uint8_t>((cx + 4) & 15), 11, 24, 28, spin, 0, 6, 3};
                break;

            case 6: // Bank 7: Harmonic Wave Ribbons & Oscilloscopes
                p.layers[1] = {LayerWave, 2, 1, 1, cx, cy, 48, static_cast<uint8_t>(26 + e * 5), spin, -3,
                               static_cast<uint8_t>(3 + e), static_cast<uint8_t>(2 + e % 4)};
                p.layers[2] = {LayerSpectrum, 1, 1, 0, static_cast<uint8_t>((cx + 5) & 15), 13, 32, 34, negSpin, 0, 4, 5};
                if (e >= 3)
                    p.layers[3] = {LayerParticles, 2, 1, 1, static_cast<uint8_t>((cx + 9) & 15), 12, 64, 40, spin, 0, 5, 3};
                break;

            case 7: // Bank 8: Celestial Emblems & Starbursts
                p.layers[1] = {LayerEmblem, 0, 1, 0, cx, cy, static_cast<uint8_t>(6 + e % 5),
                               static_cast<uint8_t>(28 + e * 5), spin, -5, 4, 3};
                p.layers[2] = {LayerRing, 4, static_cast<uint8_t>(4 + e % 5), 1,
                               static_cast<uint8_t>((cx + 6) & 15), 14, 20, 44, negSpin, 0, 5, 4};
                if (e >= 4)
                    p.layers[3] = {LayerStarfield, 0, 1, 1, static_cast<uint8_t>((cx + 10) & 15), 12, 96, 40, 2, 0, 3, 3};
                break;

            case 8: // Bank 9: Hyper-Layered Chaos Combos
                p.layers[1] = {LayerPlasma, 0, 1, 0, cx, cy, 32, 36, spin, -6, 5, 4};
                p.layers[2] = {LayerParticles, 4, static_cast<uint8_t>(3 + e % 4), 1,
                               static_cast<uint8_t>((cx + 4) & 15), 14, 96, 46, negSpin, 0, 6, 4};
                p.layers[3] = {LayerPolygon, 4, 3, 0, static_cast<uint8_t>((cx + 9) & 15), 15,
                               static_cast<uint8_t>(3 + e % 6), 40, spin, 0, 5, 5};
                p.layers[4] = {LayerSpectrum, 4, 4, 0, static_cast<uint8_t>((cx + 12) & 15), 11, 32, 42, negSpin, 0, 4, 3};
                break;

            case 9: // Bank 10 (Secret Balam Bank): Mayan Jaguar Solar-Eclipse & Deep-Space Combos
                p.layers[1] = {LayerStarfield, 0, 1, 1, 14, 12, 96, 44, spin, -7, 5, 4};
                p.layers[2] = {LayerEmblem, 0, 1, 0, static_cast<uint8_t>((12 + e) & 15), 14,
                               static_cast<uint8_t>(8 + e % 4), static_cast<uint8_t>(32 + e * 4), spin, 0, 4, 5};
                p.layers[3] = {LayerRing, 4, static_cast<uint8_t>(6 + (e % 4) * 2), 1,
                               static_cast<uint8_t>((2 + e * 2) & 15), 13, 28, 48, negSpin, 0, 6, 4};
                if (e % 2 == 0)
                    p.layers[4] = {LayerSpectrum, 4, 6, 0, static_cast<uint8_t>((cx + 7) & 15), 15, 32, 40, spin, 0, 5, 3};
                else
                    p.layers[4] = {LayerPlasma, 0, 1, 0, static_cast<uint8_t>((cx + 5) & 15), 12, 32, 34, negSpin, 0, 4, 6};
                break;
            }

            banks[b][e] = p;
        }
    }
    return banks;
}

inline constexpr auto kBanks = buildBanks();

} // namespace balam
