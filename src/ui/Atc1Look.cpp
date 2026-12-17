/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-ATC1) */
#include "Atc1Look.h"
#include <BinaryData.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace atc1ui {

namespace {

constexpr float kPiF = 3.14159265358979323846f;

struct FontStore {
    juce::Typeface::Ptr headerTf;
    juce::Typeface::Ptr padTf;
    juce::Typeface::Ptr semiTf;
    juce::Typeface::Ptr monoTf;

    FontStore() {
        headerTf = juce::Typeface::createSystemTypefaceFor(
            BinaryData::JostSemiBold_ttf, static_cast<size_t>(BinaryData::JostSemiBold_ttfSize));
        padTf = juce::Typeface::createSystemTypefaceFor(
            BinaryData::ArchivoCondensedBold_ttf, static_cast<size_t>(BinaryData::ArchivoCondensedBold_ttfSize));
        semiTf = juce::Typeface::createSystemTypefaceFor(
            BinaryData::ArchivoSemiCondensedBold_ttf, static_cast<size_t>(BinaryData::ArchivoSemiCondensedBold_ttfSize));
        monoTf = juce::Typeface::createSystemTypefaceFor(
            BinaryData::JetBrainsMonoMedium_ttf, static_cast<size_t>(BinaryData::JetBrainsMonoMedium_ttfSize));
    }
};

FontStore& fonts() {
    static juce::SharedResourcePointer<FontStore> store;
    return *store;
}

// 7-segment bitmask: bit0=a(top), bit1=b(tr), bit2=c(br), bit3=d(bot), bit4=e(bl), bit5=f(tl), bit6=g(mid).
uint8_t charToSegMask(char c) {
    switch (c) {
        case '0': case 'O': return 0x3F;
        case '1': case 'I': return 0x06;
        case '2':           return 0x5B;
        case '3':           return 0x4F;
        case '4':           return 0x66;
        case '5': case 'S': case 's': return 0x6D;
        case '6':           return 0x7D;
        case '7':           return 0x07;
        case '8':           return 0x7F;
        case '9':           return 0x6F;
        case 'A': case 'a': return 0x77;
        case 'b': case 'B': return 0x7C;
        case 'C':           return 0x39;
        case 'c':           return 0x58;
        case 'd': case 'D': return 0x5E;
        case 'E': case 'e': return 0x79;
        case 'F': case 'f': return 0x71;
        case 'G': case 'g': return 0x3D;
        case 'H':           return 0x76;
        case 'h':           return 0x74;
        case 'i':           return 0x04;
        case 'K': case 'k': return 0x75;
        case 'L': case 'l': return 0x38;
        case 'n': case 'N': return 0x54;
        case 'o':           return 0x5C;
        case 'P': case 'p': return 0x73;
        case 'r': case 'R': return 0x50;
        case 't': case 'T': return 0x78;
        case 'U': case 'V': case 'v': return 0x3E;
        case 'u':           return 0x1C;
        case 'W': case 'w': return 0x2A;
        case 'Y': case 'y': return 0x6E;
        case '-':           return 0x40;
        case '+':           return 0x00;
        case '_':           return 0x08;
        default:            return 0x00;
    }
}

void addHorizSeg(juce::Path& p, float x0, float x1, float cy, float t) {
    const float ht = t * 0.5f;
    const float tip = ht * 0.92f;
    p.startNewSubPath(x0, cy);
    p.lineTo(x0 + tip, cy - ht);
    p.lineTo(x1 - tip, cy - ht);
    p.lineTo(x1, cy);
    p.lineTo(x1 - tip, cy + ht);
    p.lineTo(x0 + tip, cy + ht);
    p.closeSubPath();
}

void addVertSeg(juce::Path& p, float cx, float y0, float y1, float t) {
    const float ht = t * 0.5f;
    const float tip = ht * 0.92f;
    p.startNewSubPath(cx, y0);
    p.lineTo(cx + ht, y0 + tip);
    p.lineTo(cx + ht, y1 - tip);
    p.lineTo(cx, y1);
    p.lineTo(cx - ht, y1 - tip);
    p.lineTo(cx - ht, y0 + tip);
    p.closeSubPath();
}

void drawSevenSegChar(juce::Graphics& g, juce::Rectangle<float> box, uint8_t mask, bool dotLit) {
    const float slant = box.getHeight() * 0.065f;
    const float t = std::max(1.8f, box.getHeight() * 0.115f);
    const float pad = t * 0.55f;
    const float xL = box.getX() + pad;
    const float xR = box.getRight() - pad - slant;
    const float yT = box.getY() + pad;
    const float yM = box.getCentreY();
    const float yB = box.getBottom() - pad;

    auto skewTransform = juce::AffineTransform::shear(-slant / std::max(1.0f, box.getHeight()), 0.0f)
                             .translated(slant * 0.65f, 0.0f);

    juce::Path unlit;
    juce::Path lit;
    auto pushSeg = [&](int bit, auto buildFn) {
        juce::Path seg;
        buildFn(seg);
        seg.applyTransform(skewTransform);
        if ((mask & (1u << bit)) != 0) {
            lit.addPath(seg);
            return;
        }
        unlit.addPath(seg);
    };

    const float gap = t * 0.34f;
    pushSeg(0, [&](juce::Path& p) { addHorizSeg(p, xL + gap, xR - gap, yT, t); });
    pushSeg(1, [&](juce::Path& p) { addVertSeg(p, xR, yT + gap, yM - gap, t); });
    pushSeg(2, [&](juce::Path& p) { addVertSeg(p, xR, yM + gap, yB - gap, t); });
    pushSeg(3, [&](juce::Path& p) { addHorizSeg(p, xL + gap, xR - gap, yB, t); });
    pushSeg(4, [&](juce::Path& p) { addVertSeg(p, xL, yM + gap, yB - gap, t); });
    pushSeg(5, [&](juce::Path& p) { addVertSeg(p, xL, yT + gap, yM - gap, t); });
    pushSeg(6, [&](juce::Path& p) { addHorizSeg(p, xL + gap, xR - gap, yM, t); });

    g.setColour(juce::Colour(kColLedUnlit));
    g.fillPath(unlit);

    if (!lit.isEmpty()) {
        g.setColour(juce::Colour(kColLedLit).withAlpha(0.26f));
        g.strokePath(lit, juce::PathStrokeType(t * 1.15f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour(juce::Colour(kColLedLit));
        g.fillPath(lit);
        g.setColour(juce::Colour(kColLedCore).withAlpha(0.55f));
        g.strokePath(lit, juce::PathStrokeType(0.65f));
    }

    const float dotR = std::max(1.2f, t * 0.42f);
    const float dotCx = box.getRight() - dotR * 0.9f;
    const float dotCy = box.getBottom() - dotR * 1.1f;
    g.setColour(dotLit ? juce::Colour(kColLedLit) : juce::Colour(kColLedUnlit));
    g.fillEllipse(dotCx - dotR, dotCy - dotR, dotR * 2.0f, dotR * 2.0f);
    if (dotLit) {
        g.setColour(juce::Colour(kColLedLit).withAlpha(0.32f));
        g.fillEllipse(dotCx - dotR * 2.2f, dotCy - dotR * 2.2f, dotR * 4.4f, dotR * 4.4f);
        g.setColour(juce::Colour(kColLedCore));
        g.fillEllipse(dotCx - dotR * 0.45f, dotCy - dotR * 0.45f, dotR * 0.9f, dotR * 0.9f);
    }
}

} // namespace

juce::Colour sectionColour(atc1::SectionId sec) {
    switch (sec) {
        case atc1::SectionId::Orange:    return juce::Colour(0xffe49d45);
        case atc1::SectionId::Yellow:    return juce::Colour(0xffe6dc58);
        case atc1::SectionId::Blue:      return juce::Colour(0xff3489c4);
        case atc1::SectionId::CoralRed:  return juce::Colour(0xffd84a52);
        case atc1::SectionId::SageGreen: return juce::Colour(0xffaec088);
    }
    return juce::Colour(0xff3489c4);
}

juce::Colour cartridgeAccent(int cartIndex) {
    switch (cartIndex) {
        case 0: return sectionColour(atc1::SectionId::Orange);
        case 1: return sectionColour(atc1::SectionId::Blue);
        case 2: return sectionColour(atc1::SectionId::CoralRed);
        case 3: return sectionColour(atc1::SectionId::SageGreen);
        default: return sectionColour(atc1::SectionId::Blue);
    }
}

juce::Font fontHeader(float px) {
    return juce::Font(juce::FontOptions(fonts().headerTf).withHeight(px));
}

juce::Font fontPad(float px) {
    return juce::Font(juce::FontOptions(fonts().padTf).withHeight(px));
}

juce::Font fontSemi(float px) {
    return juce::Font(juce::FontOptions(fonts().semiTf).withHeight(px));
}

juce::Font fontMono(float px) {
    return juce::Font(juce::FontOptions(fonts().monoTf).withHeight(px));
}

const char* brandLeftText() {
    return kTrademarkFree ? "OPENAM INSTRUMENTS" : "STUDIO ELECTRONICS";
}

const char* brandRightText() {
    return kTrademarkFree ? "OpenAM-ATC1" : "ATC-1";
}

const char* brandSubtitleText() {
    return kTrademarkFree ? "QUAD-FILTER MONOSYNTH" : "TONE CHAMELEON";
}

const char* selectorMedallionTop() {
    return kTrademarkFree ? "OPENAM-ATC1" : "STUDIO ELECTRONICS";
}

const char* selectorMedallionBottom() {
    return kTrademarkFree ? "FILTER BAY" : "SELECTOR";
}

const char* cartridgeBadgeTitle(int cartIndex) {
    static constexpr const char* kAuth[4] = { "TYPE: MINI", "TYPE: S.E.M.", "TYPE: 303", "TYPE: 2600" };
    static constexpr const char* kFree[4] = { "24dB LADDER", "12dB SVF", "18dB DIODE", "24dB OTA" };
    const int i = std::clamp(cartIndex, 0, 3);
    return kTrademarkFree ? kFree[i] : kAuth[i];
}

const char* cartridgeBadgeSub(int cartIndex) {
    static constexpr const char* kAuth[4] = {
        "24 dB TRANSISTOR LADDER",
        "12 dB STATE VARIABLE",
        "18 dB DIODE + ACCENT",
        "24 dB 4075 RESONATOR"
    };
    static constexpr const char* kFree[4] = {
        "24 dB TRANSISTOR LADDER",
        "12 dB STATE VARIABLE",
        "18 dB DIODE + ACCENT",
        "24 dB OTA RESONATOR"
    };
    const int i = std::clamp(cartIndex, 0, 3);
    return kTrademarkFree ? kFree[i] : kAuth[i];
}

juce::Image makeAnodizedGrainTile(int sizePx, int64_t seed) {
    juce::Image img(juce::Image::ARGB, sizePx, sizePx, true);
    juce::Image::BitmapData bd(img, juce::Image::BitmapData::writeOnly);
    juce::Random rng(seed);

    for (int y = 0; y < sizePx; ++y) {
        // Very subtle horizontal micro-brushing + fine powder-coat stipple.
        const int rowBias = rng.nextInt(5) - 2;
        for (int x = 0; x < sizePx; ++x) {
            const int jitter = rng.nextInt(11) - 5;
            const int delta = std::clamp((jitter * 3 + rowBias) / 3, -5, 5);
            const uint8_t r = static_cast<uint8_t>(std::clamp(23 + delta, 0, 255));
            const uint8_t gr = static_cast<uint8_t>(std::clamp(25 + delta, 0, 255));
            const uint8_t b = static_cast<uint8_t>(std::clamp(30 + delta, 0, 255));
            bd.setPixelColour(x, y, juce::Colour::fromRGB(r, gr, b));
        }
    }
    return img;
}

void drawRackSlot(juce::Graphics& g, juce::Rectangle<float> bounds) {
    const float r = bounds.getHeight() * 0.5f;
    g.setColour(juce::Colour(0xff060709));
    g.fillRoundedRectangle(bounds, r);
    g.setColour(juce::Colour(0x38ffffff));
    g.drawRoundedRectangle(bounds.translated(0.0f, 0.7f), r, 0.8f);
    g.setColour(juce::Colour(0xff020203));
    g.drawRoundedRectangle(bounds, r, 1.0f);
}

void drawRackScrew(juce::Graphics& g, float cx, float cy, float radius, float angleRad) {
    // Soft cast shadow down-right (top-left light source).
    g.setColour(juce::Colour(0x88000000));
    g.fillEllipse(cx - radius + 1.0f, cy - radius + 1.4f, radius * 2.0f, radius * 2.0f);

    // Recessed collar.
    g.setColour(juce::Colour(0xff090a0d));
    g.fillEllipse(cx - radius - 1.0f, cy - radius - 1.0f, (radius + 1.0f) * 2.0f, (radius + 1.0f) * 2.0f);

    // Machined gunmetal dome.
    juce::ColourGradient grad(
        juce::Colour(0xff4a4f5a), cx - radius * 0.45f, cy - radius * 0.45f,
        juce::Colour(0xff14161b), cx + radius * 0.65f, cy + radius * 0.65f, true);
    g.setGradientFill(grad);
    g.fillEllipse(cx - radius, cy - radius, radius * 2.0f, radius * 2.0f);

    // Top-left rim catchlight.
    g.setColour(juce::Colour(0x30ffffff));
    g.drawEllipse(cx - radius + 0.5f, cy - radius + 0.5f, radius * 2.0f - 1.0f, radius * 2.0f - 1.0f, 0.8f);

    // Rotated Phillips cross slot.
    const float len = radius * 0.56f;
    const float c = std::cos(angleRad);
    const float s = std::sin(angleRad);
    g.setColour(juce::Colour(0xff08090c));
    g.drawLine(cx - c * len, cy - s * len, cx + c * len, cy + s * len, std::max(1.2f, radius * 0.24f));
    g.drawLine(cx + s * len, cy - c * len, cx - s * len, cy + c * len, std::max(1.2f, radius * 0.24f));
}

void drawJewelLed(juce::Graphics& g, float cx, float cy, float radius, bool lit, juce::Colour litColour) {
    // Recessed bezel ring.
    g.setColour(juce::Colour(0xff090a0d));
    g.fillEllipse(cx - radius - 1.0f, cy - radius - 1.0f, (radius + 1.0f) * 2.0f, (radius + 1.0f) * 2.0f);

    if (!lit) {
        juce::ColourGradient offGrad(
            litColour.withMultipliedBrightness(0.26f), cx - radius * 0.3f, cy - radius * 0.3f,
            juce::Colour(0xff18090b), cx + radius * 0.5f, cy + radius * 0.5f, true);
        g.setGradientFill(offGrad);
        g.fillEllipse(cx - radius, cy - radius, radius * 2.0f, radius * 2.0f);
        g.setColour(juce::Colour(0x35ffffff));
        g.fillEllipse(cx - radius * 0.45f, cy - radius * 0.45f, radius * 0.45f, radius * 0.45f);
        return;
    }

    // Soft radial LED bloom.
    const float glowR = radius * 3.1f;
    juce::ColourGradient glow(
        litColour.withAlpha(0.50f), cx, cy,
        litColour.withAlpha(0.0f), cx + glowR, cy, true);
    g.setGradientFill(glow);
    g.fillEllipse(cx - glowR, cy - glowR, glowR * 2.0f, glowR * 2.0f);

    // Hot jewel lens.
    juce::ColourGradient dome(
        juce::Colour(0xffffc8cc), cx - radius * 0.25f, cy - radius * 0.25f,
        litColour.darker(0.25f), cx + radius * 0.7f, cy + radius * 0.7f, true);
    g.setGradientFill(dome);
    g.fillEllipse(cx - radius, cy - radius, radius * 2.0f, radius * 2.0f);

    // Crisp specular pinpoint.
    g.setColour(juce::Colours::white.withAlpha(0.85f));
    g.fillEllipse(cx - radius * 0.45f, cy - radius * 0.45f, radius * 0.48f, radius * 0.48f);
}

uint8_t sevenSegMaskForChar(char c) {
    return charToSegMask(c);
}

void drawSevenSegDisplay(juce::Graphics& g, juce::Rectangle<float> bezel,
                         const std::string& text3,
                         bool editDot0, bool editDot1, bool midiDot) {
    // Outer recessed bezel.
    g.setColour(juce::Colour(0xff08090c));
    g.fillRoundedRectangle(bezel, 3.5f);
    g.setColour(juce::Colour(0x28ffffff));
    g.drawRoundedRectangle(bezel.reduced(0.5f), 3.2f, 0.8f);

    // Dark smoked acrylic glass well.
    const auto glass = bezel.reduced(3.0f, 2.5f);
    juce::ColourGradient glassBg(
        juce::Colour(0xff140608), glass.getX(), glass.getY(),
        juce::Colour(0xff090304), glass.getX(), glass.getBottom(), false);
    g.setGradientFill(glassBg);
    g.fillRoundedRectangle(glass, 2.0f);

    // Right-align <= 3 characters cleanly inside the 3-digit window.
    std::string padded = text3;
    if (padded.size() > 3) padded = padded.substr(0, 3);
    while (padded.size() < 3) padded.insert(padded.begin(), ' ');

    const auto inner = glass.reduced(5.0f, 3.0f);
    const float cellW = inner.getWidth() / 3.0f;
    const bool dots[3] = { editDot0, editDot1, midiDot };
    for (int i = 0; i < 3; ++i) {
        const auto cell = juce::Rectangle<float>(
            inner.getX() + static_cast<float>(i) * cellW + 1.5f,
            inner.getY(),
            cellW - 3.0f,
            inner.getHeight());
        drawSevenSegChar(g, cell, charToSegMask(padded[static_cast<size_t>(i)]), dots[i]);
    }

    // Subtle top-left glass specular diagonal sheen.
    juce::Path sheen;
    sheen.startNewSubPath(glass.getX(), glass.getY());
    sheen.lineTo(glass.getX() + glass.getWidth() * 0.62f, glass.getY());
    sheen.lineTo(glass.getX() + glass.getWidth() * 0.24f, glass.getBottom());
    sheen.lineTo(glass.getX(), glass.getBottom());
    sheen.closeSubPath();
    juce::ColourGradient sheenGrad(
        juce::Colour(0x16ffffff), glass.getX(), glass.getY(),
        juce::Colour(0x00ffffff), glass.getX() + glass.getWidth() * 0.45f, glass.getBottom(), false);
    g.setGradientFill(sheenGrad);
    g.fillPath(sheen);

    // Inner bezel lip shadow.
    g.setColour(juce::Colour(0x90000000));
    g.drawRoundedRectangle(glass.reduced(0.4f), 2.0f, 1.2f);
}

void drawSeEncoder(juce::Graphics& g, float cx, float cy, float skirtR, float capR,
                   float angleRad, bool showCapMark, bool pressed) {
    const float pressShift = pressed ? 0.8f : 0.0f;
    const float x = cx + pressShift;
    const float y = cy + pressShift;

    // Grounded drop shadow cast down-right.
    for (int s = 3; s >= 1; --s) {
        const float off = static_cast<float>(s) * 1.8f;
        const float sr = skirtR + static_cast<float>(s) * 0.9f;
        g.setColour(juce::Colour(0xff000000).withAlpha(0.18f));
        g.fillEllipse(x - sr + off * 0.7f, y - sr + off, sr * 2.0f, sr * 2.0f);
    }

    // Dark recessed collar well.
    g.setColour(juce::Colour(0xff08090c));
    g.fillEllipse(x - skirtR - 2.0f, y - skirtR - 2.0f, (skirtR + 2.0f) * 2.0f, (skirtR + 2.0f) * 2.0f);

    // Fluted charcoal-black optical encoder skirt (20 machined flutes).
    constexpr int kFlutes = 20;
    juce::Path skirtPath;
    for (int i = 0; i < kFlutes * 2; ++i) {
        const float a = angleRad + static_cast<float>(i) * (kPiF / static_cast<float>(kFlutes));
        const float r = (i % 2 == 0) ? skirtR : (skirtR * 0.935f);
        const float px = x + std::cos(a) * r;
        const float py = y + std::sin(a) * r;
        if (i == 0) skirtPath.startNewSubPath(px, py);
        if (i > 0) skirtPath.lineTo(px, py);
    }
    skirtPath.closeSubPath();

    juce::ColourGradient skirtGrad(
        juce::Colour(0xff383c46), x - skirtR * 0.55f, y - skirtR * 0.55f,
        juce::Colour(0xff0d0f13), x + skirtR * 0.65f, y + skirtR * 0.65f, true);
    g.setGradientFill(skirtGrad);
    g.fillPath(skirtPath);
    g.setColour(juce::Colour(0x28ffffff));
    g.strokePath(skirtPath, juce::PathStrokeType(0.8f));

    // Chamfered metallic bevel between skirt and satin cap.
    juce::ColourGradient bevelGrad(
        juce::Colour(0xff5a606e), x - capR * 0.6f, y - capR * 0.6f,
        juce::Colour(0xff101216), x + capR * 0.7f, y + capR * 0.7f, false);
    g.setGradientFill(bevelGrad);
    g.fillEllipse(x - capR - 1.6f, y - capR - 1.6f, (capR + 1.6f) * 2.0f, (capR + 1.6f) * 2.0f);

    // Satin-black conical top cap.
    juce::ColourGradient capGrad(
        juce::Colour(0xff2c3039), x - capR * 0.45f, y - capR * 0.45f,
        juce::Colour(0xff13151a), x + capR * 0.75f, y + capR * 0.75f, true);
    g.setGradientFill(capGrad);
    g.fillEllipse(x - capR, y - capR, capR * 2.0f, capR * 2.0f);

    // Subtle concentric spun-cap sheen ring.
    g.setColour(juce::Colour(0x22ffffff));
    g.drawEllipse(x - capR + 1.2f, y - capR + 1.2f, (capR - 1.2f) * 2.0f, (capR - 1.2f) * 2.0f, 0.8f);

    // Dimpled finger-spin index pit orbiting with encoder angle.
    const float dimpleR = capR * 0.22f;
    const float dimpleDist = capR * 0.56f;
    const float dx = x + std::cos(angleRad - kPiF * 0.5f) * dimpleDist;
    const float dy = y + std::sin(angleRad - kPiF * 0.5f) * dimpleDist;
    juce::ColourGradient dimpleGrad(
        juce::Colour(0xff0b0c10), dx - dimpleR * 0.3f, dy - dimpleR * 0.3f,
        juce::Colour(0xff353944), dx + dimpleR * 0.5f, dy + dimpleR * 0.5f, true);
    g.setGradientFill(dimpleGrad);
    g.fillEllipse(dx - dimpleR, dy - dimpleR, dimpleR * 2.0f, dimpleR * 2.0f);

    if (showCapMark && !kTrademarkFree) {
        g.setColour(juce::Colour(0x68e4e8f0));
        g.setFont(fontHeader(capR * 0.72f));
        g.drawText("Se", juce::Rectangle<float>(x - capR, y - capR, capR * 2.0f, capR * 2.0f),
                   juce::Justification::centred, false);
    }
}

void drawEditorKnob(juce::Graphics& g, float cx, float cy, float radius,
                    float norm01, bool bipolar, juce::Colour accent,
                    bool dimmed, bool hovered) {
    const float alpha = dimmed ? 0.38f : 1.0f;
    const float arcR = radius + 4.2f;
    constexpr float kStartAngle = kPiF * 1.25f;  // 7:30 o'clock (in JUCE addCentredArc radians where 0 = 12 o'clock)
    constexpr float kEndAngle   = kPiF * 2.75f;  // 4:30 o'clock
    const float curAngle = kStartAngle + std::clamp(norm01, 0.0f, 1.0f) * (kEndAngle - kStartAngle);

    // Recessed track arc.
    juce::Path bgArc;
    bgArc.addCentredArc(cx, cy, arcR, arcR, 0.0f, kStartAngle, kEndAngle, true);
    g.setColour(juce::Colour(0xff2a2e38).withAlpha(alpha));
    g.strokePath(bgArc, juce::PathStrokeType(2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Active pastel section value arc (bipolar sweeps from 12 o'clock center detent).
    const float zeroAngle = bipolar ? (kPiF * 2.0f) : kStartAngle;
    const float a0 = std::min(zeroAngle, curAngle);
    const float a1 = std::max(zeroAngle, curAngle);
    if (a1 - a0 > 0.015f) {
        juce::Path valArc;
        valArc.addCentredArc(cx, cy, arcR, arcR, 0.0f, a0, a1, true);
        g.setColour(accent.withAlpha(alpha));
        g.strokePath(valArc, juce::PathStrokeType(2.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    // Center detent dot for bipolar controls (positioned cleanly above arc without crowding label).
    if (bipolar) {
        g.setColour(juce::Colour(kColInkLight).withAlpha(0.82f * alpha));
        g.fillEllipse(cx - 1.25f, cy - arcR - 2.3f, 2.5f, 2.5f);
    }

    // Cast shadow down-right (studio top-left light source).
    g.setColour(juce::Colour(0x80000000).withAlpha(alpha));
    g.fillEllipse(cx - radius + 1.5f, cy - radius + 2.2f, radius * 2.0f, radius * 2.0f);

    // Fluted Se-family charcoal skirt (14 subtle flutes echoing the 2U central optical encoder).
    constexpr int kFlutes = 14;
    juce::Path skirt;
    for (int i = 0; i < kFlutes * 2; ++i) {
        const float a = static_cast<float>(i) * (kPiF / static_cast<float>(kFlutes));
        const float rf = (i % 2 == 0) ? radius : (radius * 0.945f);
        const float px = cx + std::cos(a) * rf;
        const float py = cy + std::sin(a) * rf;
        if (i == 0) skirt.startNewSubPath(px, py);
        if (i > 0) skirt.lineTo(px, py);
    }
    skirt.closeSubPath();

    juce::ColourGradient bodyGrad(
        juce::Colour(hovered ? 0xff424856 : 0xff343945).withAlpha(alpha),
        cx - radius * 0.55f, cy - radius * 0.55f,
        juce::Colour(0xff0d0f14).withAlpha(alpha),
        cx + radius * 0.65f, cy + radius * 0.65f, true);
    g.setGradientFill(bodyGrad);
    g.fillPath(skirt);

    // Subtle metallic chamfer rim between fluted skirt and satin cap.
    const float capR = radius * 0.74f;
    juce::ColourGradient bevelGrad(
        juce::Colour(hovered ? 0xff62697a : 0xff4c5260).withAlpha(alpha),
        cx - capR * 0.6f, cy - capR * 0.6f,
        juce::Colour(0xff0d0f14).withAlpha(alpha),
        cx + capR * 0.7f, cy + capR * 0.7f, false);
    g.setGradientFill(bevelGrad);
    g.fillEllipse(cx - capR - 1.1f, cy - capR - 1.1f, (capR + 1.1f) * 2.0f, (capR + 1.1f) * 2.0f);

    // Inner satin cap.
    juce::ColourGradient capGrad(
        juce::Colour(0xff292d37).withAlpha(alpha), cx - capR * 0.45f, cy - capR * 0.45f,
        juce::Colour(0xff12141a).withAlpha(alpha), cx + capR * 0.65f, cy + capR * 0.65f, true);
    g.setGradientFill(capGrad);
    g.fillEllipse(cx - capR, cy - capR, capR * 2.0f, capR * 2.0f);

    // Crisp white pointer notch with subtle drop shadow.
    const float px0 = cx + std::sin(curAngle) * (capR * 0.24f);
    const float py0 = cy - std::cos(curAngle) * (capR * 0.24f);
    const float px1 = cx + std::sin(curAngle) * (radius * 0.88f);
    const float py1 = cy - std::cos(curAngle) * (radius * 0.88f);
    g.setColour(juce::Colours::black.withAlpha(0.55f * alpha));
    g.drawLine(px0 + 0.6f, py0 + 0.8f, px1 + 0.6f, py1 + 0.8f, 2.2f);
    g.setColour(juce::Colour(0xfff4f6fa).withAlpha(alpha));
    g.drawLine(px0, py0, px1, py1, 1.9f);
}

void drawMembranePad(juce::Graphics& g, juce::Rectangle<float> rect,
                     juce::Colour fill, const juce::String& label,
                     bool selected, bool activeLed, bool pressed, bool hovered) {
    // Dark membrane surround recess.
    g.setColour(juce::Colour(0xff090a0d));
    g.fillRoundedRectangle(rect.expanded(1.1f), 2.8f);

    const auto pad = pressed ? rect.translated(0.6f, 0.8f) : rect;

    // Flat semi-matte pastel polycarbonate membrane surface with top-left light bevel.
    const auto base = hovered ? fill.brighter(0.08f) : fill;
    juce::ColourGradient faceGrad(
        base.brighter(pressed ? 0.0f : 0.10f), pad.getX(), pad.getY(),
        base.darker(pressed ? 0.18f : 0.12f), pad.getRight(), pad.getBottom(), false);
    g.setGradientFill(faceGrad);
    g.fillRoundedRectangle(pad, 2.2f);

    // Top-left specular rim + bottom-right bevel shade.
    g.setColour(juce::Colours::white.withAlpha(pressed ? 0.12f : 0.30f));
    g.drawLine(pad.getX() + 1.5f, pad.getY() + 0.8f, pad.getRight() - 1.5f, pad.getY() + 0.8f, 1.0f);
    g.drawLine(pad.getX() + 0.8f, pad.getY() + 1.5f, pad.getX() + 0.8f, pad.getBottom() - 1.5f, 1.0f);
    g.setColour(juce::Colours::black.withAlpha(0.35f));
    g.drawRoundedRectangle(pad, 2.2f, 0.9f);

    // Signature Black Classic ATC-1 central recessed tactile dome circle (~52% pad width).
    const float domeD = std::min(pad.getWidth(), pad.getHeight()) * 0.54f;
    const auto dome = juce::Rectangle<float>(
        pad.getCentreX() - domeD * 0.5f,
        pad.getCentreY() - domeD * 0.5f,
        domeD, domeD);
    juce::ColourGradient domeGrad(
        base.brighter(0.14f), dome.getX(), dome.getY(),
        base.darker(0.16f), dome.getRight(), dome.getBottom(), true);
    g.setGradientFill(domeGrad);
    g.fillEllipse(dome);
    g.setColour(juce::Colour(0x8814161b));
    g.drawEllipse(dome, 1.15f);

    // Selected border highlight.
    if (selected) {
        g.setColour(juce::Colours::white.withAlpha(0.85f));
        g.drawRoundedRectangle(pad.reduced(0.5f), 2.0f, 1.3f);
    }

    // Pinpoint red jewel LED indicator on upper-right corner of active/selected pad.
    if (activeLed || selected) {
        drawJewelLed(g, pad.getRight() - 5.2f, pad.getY() + 5.2f, 2.3f, true);
    }
    if (!activeLed && !selected) {
        g.setColour(juce::Colour(0x45121418));
        g.fillEllipse(pad.getRight() - 6.8f, pad.getY() + 3.6f, 3.2f, 3.2f);
    }

    // Crisp silkscreen label printed cleanly right above the pad.
    if (label.isNotEmpty()) {
        g.setColour(juce::Colour(kColInkLight));
        g.setFont(fontPad(10.8f));
        const auto labelRect = juce::Rectangle<float>(rect.getX() - 9.0f, rect.getY() - 14.5f,
                                                      rect.getWidth() + 18.0f, 13.0f);
        g.drawText(label, labelRect, juce::Justification::centredBottom, false);
    }
}

void drawWaveformIcon(juce::Graphics& g, juce::Rectangle<float> bounds, int waveType, juce::Colour ink) {
    juce::Path p;
    const float x0 = bounds.getX();
    const float x1 = bounds.getRight();
    const float y0 = bounds.getY();
    const float y1 = bounds.getBottom();
    const float xm = bounds.getCentreX();

    if (waveType == 0) {
        // Triangle ^
        p.startNewSubPath(x0, y1);
        p.lineTo(xm, y0);
        p.lineTo(x1, y1);
    }
    if (waveType == 1) {
        // Falling sawtooth |\ (matches Studio Electronics _soc demos & engine polarity)
        p.startNewSubPath(x0, y1);
        p.lineTo(x0, y0);
        p.lineTo(x1, y1);
    }
    if (waveType == 2) {
        // Variable pulse _|~|_
        const float q1 = x0 + bounds.getWidth() * 0.25f;
        const float q3 = x0 + bounds.getWidth() * 0.75f;
        p.startNewSubPath(x0, y1);
        p.lineTo(q1, y1);
        p.lineTo(q1, y0);
        p.lineTo(q3, y0);
        p.lineTo(q3, y1);
        p.lineTo(x1, y1);
    }
    g.setColour(ink);
    g.strokePath(p, juce::PathStrokeType(1.65f, juce::PathStrokeType::mitered, juce::PathStrokeType::square));
}

void drawCartridgeUnit(juce::Graphics& g, juce::Rectangle<float> slotRect,
                       int cartIndex, bool active, bool hovered) {
    const auto accent = cartridgeAccent(cartIndex);

    // Recessed dark metal guide bay.
    g.setColour(juce::Colour(0xff08090c));
    g.fillRoundedRectangle(slotRect, 4.0f);
    g.setColour(juce::Colour(active ? 0x55ffffff : 0x22ffffff));
    g.drawRoundedRectangle(slotRect, 4.0f, 1.0f);

    // Guide rails on left and right inner walls.
    g.setColour(juce::Colour(0xff232730));
    g.fillRect(slotRect.getX() + 3.0f, slotRect.getY() + 6.0f, 3.0f, slotRect.getHeight() - 12.0f);
    g.fillRect(slotRect.getRight() - 6.0f, slotRect.getY() + 6.0f, 3.0f, slotRect.getHeight() - 12.0f);

    // Molded ABS cartridge body (slides subtly deeper/crisper when seated active).
    const float inset = active ? 5.5f : 7.0f;
    const auto body = slotRect.reduced(inset, active ? 5.0f : 6.0f)
                              .translated(0.0f, active ? 1.0f : -1.0f);

    // Seated depth shadow.
    g.setColour(juce::Colour(0x90000000));
    g.fillRoundedRectangle(body.translated(1.5f, 2.2f), 3.0f);

    // Matte black molded housing with studio top-left sheen.
    juce::ColourGradient bodyGrad(
        juce::Colour(active ? 0xff282c36 : (hovered ? 0xff252932 : 0xff1e2129)),
        body.getX(), body.getY(),
        juce::Colour(0xff101216),
        body.getX(), body.getBottom(), false);
    g.setGradientFill(bodyGrad);
    g.fillRoundedRectangle(body, 3.0f);

    // Top-left molded chamfer edge.
    g.setColour(active ? accent.withAlpha(0.85f) : juce::Colour(0x28ffffff));
    g.drawRoundedRectangle(body, 3.0f, active ? 1.5f : 0.9f);

    // Horizontal color-coded pastel accent bar at top of cartridge faceplate (inset clear of side LEDs).
    const float barTrimL = (cartIndex >= 2) ? 24.0f : 10.0f;
    const float barTrimR = (cartIndex < 2) ? 24.0f : 10.0f;
    const auto bar = juce::Rectangle<float>(body.getX() + barTrimL, body.getY() + 6.0f,
                                            body.getWidth() - barTrimL - barTrimR, 3.6f);
    g.setColour(accent.withAlpha(active ? 1.0f : 0.48f));
    g.fillRoundedRectangle(bar, 1.5f);

    // Subtle warm active reflection glow along top interior of active cartridge.
    if (active) {
        juce::ColourGradient glowGrad(
            accent.withAlpha(0.16f), body.getCentreX(), body.getY() + 6.0f,
            accent.withAlpha(0.0f), body.getCentreX(), body.getY() + 34.0f, false);
        g.setGradientFill(glowGrad);
        g.fillRoundedRectangle(body.reduced(1.5f), 2.5f);
    }

    // Molded side grip ribs on the cartridge pull-tab edges.
    g.setColour(juce::Colour(0x26ffffff));
    for (int r = 0; r < 3; ++r) {
        const float ry = body.getCentreY() - 6.0f + static_cast<float>(r) * 5.0f;
        g.fillRect(body.getX() + 4.0f, ry, 8.0f, 1.5f);
        g.fillRect(body.getRight() - 12.0f, ry, 8.0f, 1.5f);
    }

    // Cartridge silkscreen micro-header & iconic TYPE title.
    g.setColour(juce::Colour(kColInkDim).withAlpha(active ? 0.95f : 0.72f));
    g.setFont(fontPad(8.8f));
    g.drawText(kTrademarkFree ? "FILTER CARTRIDGE" : "CARTRIDGE FILTER SYSTEM",
               juce::Rectangle<float>(body.getX() + 14.0f, body.getY() + 11.0f, body.getWidth() - 28.0f, 11.0f),
               juce::Justification::centred, false);

    g.setColour(active ? juce::Colours::white : juce::Colour(0xffccd2dc));
    g.setFont(fontHeader(17.5f));
    g.drawText(cartridgeBadgeTitle(cartIndex),
               juce::Rectangle<float>(body.getX() + 12.0f, body.getY() + 22.0f, body.getWidth() - 24.0f, 22.0f),
               juce::Justification::centred, false);

    g.setColour(accent.brighter(0.15f).withAlpha(active ? 0.95f : 0.65f));
    g.setFont(fontPad(9.6f));
    g.drawText(cartridgeBadgeSub(cartIndex),
               juce::Rectangle<float>(body.getX() + 10.0f, body.getBottom() - 17.0f, body.getWidth() - 20.0f, 13.0f),
               juce::Justification::centred, false);
}

void drawAtcWheel(juce::Graphics& g, juce::Rectangle<float> bayRect,
                  float valueNorm, bool bipolar, bool dragging, const juce::String& title) {
    // Title above wheel.
    g.setColour(juce::Colour(kColInkLight));
    g.setFont(fontHeader(10.5f));
    g.drawText(title, juce::Rectangle<float>(bayRect.getX(), bayRect.getY(), bayRect.getWidth(), 14.0f),
               juce::Justification::centred, false);

    // Wheel trough occupies right ~66% of column; tapered calibration scale sits to its left.
    const auto body = bayRect.withTrimmedTop(17.0f).withTrimmedBottom(6.0f);
    const float scaleW = 14.0f;
    const auto scaleRect = juce::Rectangle<float>(body.getX() + 1.0f, body.getY() + 8.0f,
                                                  scaleW, body.getHeight() - 16.0f);
    const auto trough = juce::Rectangle<float>(body.getX() + scaleW + 4.0f, body.getY(),
                                               body.getWidth() - scaleW - 7.0f, body.getHeight());

    // Tapered calibration scale (bipolar twin-taper for PITCH, unipolar rising wedge for MOD).
    g.setColour(juce::Colour(0xffb4bcc8).withAlpha(0.75f));
    if (bipolar) {
        const float cy = scaleRect.getCentreY();
        juce::Path topWedge;
        topWedge.startNewSubPath(scaleRect.getRight() - 2.0f, scaleRect.getY());
        topWedge.lineTo(scaleRect.getX() + 2.0f, scaleRect.getY());
        topWedge.lineTo(scaleRect.getRight() - 2.0f, cy - 4.0f);
        topWedge.closeSubPath();
        g.fillPath(topWedge);

        juce::Path botWedge;
        botWedge.startNewSubPath(scaleRect.getRight() - 2.0f, scaleRect.getBottom());
        botWedge.lineTo(scaleRect.getX() + 2.0f, scaleRect.getBottom());
        botWedge.lineTo(scaleRect.getRight() - 2.0f, cy + 4.0f);
        botWedge.closeSubPath();
        g.fillPath(botWedge);

        // Crisp center zero-detent tick.
        g.setColour(juce::Colour(kColLedLit).withAlpha(0.9f));
        g.fillRect(scaleRect.getX() + 2.0f, cy - 1.0f, scaleRect.getWidth() - 3.0f, 2.0f);
    }
    if (!bipolar) {
        juce::Path wedge;
        wedge.startNewSubPath(scaleRect.getRight() - 2.0f, scaleRect.getY());
        wedge.lineTo(scaleRect.getX() + 2.0f, scaleRect.getY());
        wedge.lineTo(scaleRect.getRight() - 2.0f, scaleRect.getBottom());
        wedge.closeSubPath();
        g.fillPath(wedge);
    }

    // Deep recessed matte wheel trough.
    g.setColour(juce::Colour(0xff050608));
    g.fillRoundedRectangle(trough, 4.5f);
    g.setColour(juce::Colour(0x22ffffff));
    g.drawRoundedRectangle(trough, 4.5f, 0.9f);

    const auto drum = trough.reduced(4.0f, 4.5f);
    // Cylindrical black wheel drum shaded top-to-bottom.
    juce::ColourGradient drumGrad(
        juce::Colour(0xff101216), drum.getX(), drum.getY(),
        juce::Colour(0xff0c0d10), drum.getX(), drum.getBottom(), false);
    drumGrad.addColour(0.32, juce::Colour(0xff343844));
    drumGrad.addColour(0.54, juce::Colour(0xff20232b));
    drumGrad.addColour(0.78, juce::Colour(0xff13151b));
    g.setGradientFill(drumGrad);
    g.fillRoundedRectangle(drum, 3.0f);

    // Side cylindrical specular shading.
    juce::ColourGradient sideGrad(
        juce::Colour(0x45000000), drum.getX(), drum.getCentreY(),
        juce::Colour(0x55000000), drum.getRight(), drum.getCentreY(), false);
    sideGrad.addColour(0.35, juce::Colour(0x18ffffff));
    sideGrad.addColour(0.65, juce::Colour(0x00000000));
    g.setGradientFill(sideGrad);
    g.fillRoundedRectangle(drum, 3.0f);

    // Perspective-rotated horizontal knurled ribs around the cylinder (OpenAM-08 drawJp08Wheel craft).
    const float norm = bipolar ? std::clamp(valueNorm, -1.0f, 1.0f) : std::clamp(valueNorm, 0.0f, 1.0f);
    const float wheelAngle = bipolar ? (-norm * 0.72f) : ((0.5f - norm) * 1.44f);
    const float halfH = drum.getHeight() * 0.5f;
    const float cyDrum = drum.getCentreY();

    g.saveState();
    g.reduceClipRegion(drum.toNearestInt());

    constexpr int kRibCount = 26;
    for (int i = -kRibCount; i <= kRibCount; ++i) {
        const float a = wheelAngle + static_cast<float>(i) * 0.145f;
        if (a < -1.42f || a > 1.42f) continue;
        const float ry = cyDrum + std::sin(a) * halfH * 0.98f;
        const float cosA = std::cos(a);
        const float ribH = std::max(0.8f, 1.7f * cosA);
        g.setColour(juce::Colour(0xff06070a).withAlpha(0.70f * cosA));
        g.fillRect(drum.getX() + 1.5f, ry, drum.getWidth() - 3.0f, ribH);
        g.setColour(juce::Colours::white.withAlpha(0.11f * cosA));
        g.fillRect(drum.getX() + 1.5f, ry - 0.8f, drum.getWidth() - 3.0f, 0.7f);
    }

    // Concave thumb scoop + glowing ATC-1 red LED light-pipe bar!
    const float indicatorPos = bipolar
        ? (0.5f - norm * 0.36f)
        : (0.84f - norm * 0.68f);
    const float scoopY = drum.getY() + drum.getHeight() * indicatorPos;
    const auto scoopRect = juce::Rectangle<float>(drum.getX() + 1.0f, scoopY - 6.0f,
                                                  drum.getWidth() - 2.0f, 12.0f);
    juce::ColourGradient scoopGrad(
        juce::Colour(0xff08090c), scoopRect.getX(), scoopRect.getY(),
        juce::Colour(0xff2c303a), scoopRect.getX(), scoopRect.getBottom(), false);
    g.setGradientFill(scoopGrad);
    g.fillRoundedRectangle(scoopRect, 2.0f);

    const float deflection = std::abs(norm);
    const float ledBoost = dragging ? 1.0f : (0.68f + 0.32f * deflection);
    const auto pipeRect = juce::Rectangle<float>(drum.getX() + 4.5f, scoopY - 1.8f,
                                                 drum.getWidth() - 9.0f, 3.6f);

    // Soft radial red light-pipe halo.
    juce::ColourGradient halo(
        juce::Colour(kColLedLit).withAlpha(0.55f * ledBoost), drum.getCentreX(), scoopY,
        juce::Colour(kColLedLit).withAlpha(0.0f), drum.getCentreX(), scoopY - 14.0f, true);
    g.setGradientFill(halo);
    g.fillEllipse(drum.getCentreX() - 22.0f, scoopY - 13.0f, 44.0f, 26.0f);

    // Bright red light-pipe bar + hot inner filament.
    g.setColour(juce::Colour(kColLedLit).withAlpha(0.95f * ledBoost));
    g.fillRoundedRectangle(pipeRect, 1.5f);
    g.setColour(juce::Colour(kColLedCore).withAlpha(0.80f * ledBoost));
    g.fillRoundedRectangle(pipeRect.reduced(1.5f, 1.0f), 1.0f);

    g.restoreState();

    // Inner trough shadow for deep recess illusion.
    g.setColour(juce::Colour(0x90000000));
    g.drawRoundedRectangle(drum, 3.0f, 1.4f);
}

Atc1PopupLook::Atc1PopupLook() {
    setColour(juce::PopupMenu::backgroundColourId, juce::Colour(0xff181b22));
    setColour(juce::PopupMenu::textColourId, juce::Colour(kColInkLight));
    setColour(juce::PopupMenu::highlightedBackgroundColourId, juce::Colour(0xff2e5e8a));
    setColour(juce::PopupMenu::highlightedTextColourId, juce::Colours::white);
    setColour(juce::AlertWindow::backgroundColourId, juce::Colour(0xff181b22));
    setColour(juce::AlertWindow::textColourId, juce::Colour(kColInkLight));
    setColour(juce::AlertWindow::outlineColourId, juce::Colour(0xff3a404d));
    setColour(juce::TextButton::buttonColourId, juce::Colour(0xff272b35));
    setColour(juce::TextButton::textColourOffId, juce::Colour(kColInkLight));
}

juce::Font Atc1PopupLook::getPopupMenuFont() {
    return fontSemi(13.5f);
}

void Atc1PopupLook::drawPopupMenuBackground(juce::Graphics& g, int width, int height) {
    g.fillAll(juce::Colour(0xff171a21));
    g.setColour(juce::Colour(0xff3a404f));
    g.drawRect(0, 0, width, height, 1);
}

} // namespace atc1ui
