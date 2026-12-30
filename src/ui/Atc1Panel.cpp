/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-ATC1) */
#include "Atc1Panel.h"
#include "../suite/PanelDialog.h"
#include "../suite/PatchFolderIO.h"

#include <algorithm>
#include <cmath>

namespace atc1ui {

namespace {

constexpr float kTopBarH = 44.0f;
constexpr float kFaceY = 44.0f;
constexpr float kFaceH = 256.0f;
constexpr float kCartY = 300.0f;
constexpr float kCartH = 140.0f;
constexpr float kKeyDeckY = 440.0f;
constexpr float kKeyDeckH = 244.0f;
constexpr float kAccTrackOff = 58.0f;
constexpr float kAccTrackW = 94.0f;
constexpr atc1::ParamId kUnisonKnobParams[3] = {
    atc1::ParamId::UnisonVoices,
    atc1::ParamId::UnisonDetune,
    atc1::ParamId::UnisonSpread
};
// INVERT pad LED codes, indexed by (Env3Invert << 1) | Env1Invert (manual p. 8).
constexpr const char* kInvertLed[4] = { "OFF", "UCF", "En3", "F-3" };

// Uniform scale from measured 2U hardware mm (482.6 x 88.9 mm) centered in 1440 x 256 logical px.
constexpr float kPxPerMm = kFaceH / 88.9f;
constexpr float kFaceX = (Atc1Panel::kLogicalW - 482.6f * kPxPerMm) * 0.5f;
float mmToX(float mm) { return kFaceX + mm * kPxPerMm; }
float mmToY(float mm) { return kFaceY + mm * kPxPerMm; }
float mmToW(float mm) { return mm * kPxPerMm; }
float mmToH(float mm) { return mm * kPxPerMm; }

std::string formatPatchLed3(int activeBank, int activeSlot) {
    char buf[8]{};
    if (activeBank >= OpenAMAtc1Processor::kFactoryBankCount) {
        std::snprintf(buf, sizeof(buf), "U%02d", std::clamp(activeSlot + 1, 1, 99));
        return buf;
    }
    const int num = activeBank * 128 + activeSlot + 1;
    std::snprintf(buf, sizeof(buf), "%d", std::clamp(num, 1, 999));
    return buf;
}

juce::String formatTopBankLabel(int activeBank) {
    const int cartIdx = OpenAMAtc1Processor::cartridgeBankIndex(activeBank);
    if (cartIdx >= 0) {
        return "BANK " + juce::String(activeBank + 1) + ": "
             + juce::String(atc1::cartridgeShortLabel(cartIdx));
    }
    if (activeBank == OpenAMAtc1Processor::kAlanBankIndex) {
        return "ALAN M BANK A";
    }
    return "USER BANK";
}

// Clean 25-key 1:1 QWERTY piano map (C3..C5, MIDI 48..72). Explicitly excludes ','.
struct QwertyEntry {
    int keyCode;
    int midiNote;
};

constexpr std::array<QwertyEntry, 25> kQwertyMap = {{
    { 'Z', 48 }, { 'S', 49 }, { 'X', 50 }, { 'D', 51 }, { 'C', 52 }, { 'V', 53 },
    { 'G', 54 }, { 'B', 55 }, { 'H', 56 }, { 'N', 57 }, { 'J', 58 }, { 'M', 59 },
    { 'Q', 60 }, { '2', 61 }, { 'W', 62 }, { '3', 63 }, { 'E', 64 }, { 'R', 65 },
    { '5', 66 }, { 'T', 67 }, { '6', 68 }, { 'Y', 69 }, { '7', 70 }, { 'U', 71 },
    { 'I', 72 }
}};

// Authentic piano black-key asymmetrical horizontal offsets (OpenAM-SP pattern).
constexpr float kBlackShift[12] = {
    0.0f, -0.06f, 0.0f, +0.06f, 0.0f, 0.0f, -0.08f, 0.0f, 0.0f, 0.0f, +0.08f, 0.0f
};

bool isBlackNote(int midiNote) {
    const int pc = ((midiNote % 12) + 12) % 12;
    return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
}

bool isNoteHeldInMask(int midiNote, uint64_t lo, uint64_t hi) {
    if (midiNote >= 0 && midiNote < 64) return (lo & (uint64_t(1) << midiNote)) != 0;
    if (midiNote >= 64 && midiNote < 128) return (hi & (uint64_t(1) << (midiNote - 64))) != 0;
    return false;
}

} // namespace

Atc1Panel::Atc1Panel(OpenAMAtc1Processor& processor,
                     std::function<void(bool)> onExpandedChanged)
    : processor_(processor),
      onExpandedChanged_(std::move(onExpandedChanged)) {
    setLookAndFeel(&popupLook_);
    setWantsKeyboardFocus(true);
    expanded_ = processor_.isEditorExpanded();
    grainTile_ = makeAnodizedGrainTile(128, 0x5E0A7C1LL);
    buildGeometry();
    refreshSnapshot();
    startTimerHz(30);
}

Atc1Panel::~Atc1Panel() {
    stopTimer();
    releaseAllPerformanceInputs();
    endActiveParamGesture();
    juce::PopupMenu::dismissAllActiveMenus();
    setLookAndFeel(nullptr);
}

void Atc1Panel::setExpanded(bool expanded, bool notifyParent) {
    if (expanded_ == expanded) return;
    endActiveParamGesture();
    dragMode_ = DragMode::None;
    dragEditorSlot_ = -1;
    dragUnisonKnob_ = -1;
    expanded_ = expanded;
    processor_.setEditorExpanded(expanded);
    cachedBgScaleKey_ = -1;
    if (notifyParent && onExpandedChanged_) {
        onExpandedChanged_(expanded);
    }
    repaint();
}

void Atc1Panel::buildGeometry() {
    // Top slim utility bar (y = 0..44).
    bankBtnRect_      = { 154.0f, 8.0f, 162.0f, 28.0f };
    prevBtnRect_      = { 322.0f, 8.0f, 28.0f, 28.0f };
    patchBannerRect_  = { 354.0f, 8.0f, 266.0f, 28.0f };
    nextBtnRect_      = { 624.0f, 8.0f, 28.0f, 28.0f };
    browseBtnRect_    = { 658.0f, 8.0f, 72.0f, 28.0f };
    importBtnRect_    = { 736.0f, 8.0f, 96.0f, 28.0f };
    saveBtnRect_      = { 838.0f, 8.0f, 92.0f, 28.0f };
    panicBtnRect_     = { 936.0f, 8.0f, 94.0f, 28.0f };
    editorToggleRect_ = { 1038.0f, 8.0f, 102.0f, 28.0f };
    masterGainRect_   = { 1152.0f, 4.0f, 88.0f, 36.0f };
    meterRect_        = { 1252.0f, 10.0f, 170.0f, 24.0f };

    // Deck 1: 2U Faceplate geometry strictly from agent-backups/openam-atc1-ui/face_map.json
    // (row centers lifted 1.6 mm so bottom bezel wordmarks & edit/comp/chn breathe cleanly).
    ledBezelRect_ = {
        mmToX(194.25f - 19.3f), mmToY(20.0f - 6.5f),
        mmToW(38.6f), mmToH(13.0f)
    };
    const float encD = mmToW(28.4f);
    encoderRect_ = {
        mmToX(194.25f) - encD * 0.5f, mmToY(44.2f) - encD * 0.5f,
        encD, encD
    };

    struct PadDef {
        float cxMm;
        float cyMm;
        const char* label;
        atc1::SectionId sec;
        int waveIcon;
    };
    static constexpr float kRowY[3] = { 24.8f, 48.6f, 72.2f };
    static constexpr PadDef kPadDefs[atc1::kNumFrontPads] = {
        // MIDI-KYBD (0..8)
        {  40.5f, kRowY[0], "m.tune",     atc1::SectionId::Orange,    -1 },
        {  63.3f, kRowY[0], "volume",     atc1::SectionId::Blue,      -1 },
        {  86.1f, kRowY[0], "glide",      atc1::SectionId::Orange,    -1 },
        {  40.5f, kRowY[1], "dynamics",   atc1::SectionId::CoralRed,  -1 },
        {  63.3f, kRowY[1], "mod whl",    atc1::SectionId::CoralRed,  -1 },
        {  86.1f, kRowY[1], "midi clk",   atc1::SectionId::CoralRed,  -1 },
        {  40.5f, kRowY[2], "pressure",   atc1::SectionId::CoralRed,  -1 },
        {  63.3f, kRowY[2], "bender",     atc1::SectionId::CoralRed,  -1 },
        {  86.1f, kRowY[2], "m.trig",     atc1::SectionId::CoralRed,  -1 },
        // MODULATION (9..17)
        { 111.6f, kRowY[0], "rate",       atc1::SectionId::Yellow,    -1 },
        { 134.4f, kRowY[0], "depth",      atc1::SectionId::Yellow,    -1 },
        { 157.2f, kRowY[0], "target",     atc1::SectionId::Yellow,    -1 },
        { 111.6f, kRowY[1], "rate",       atc1::SectionId::Yellow,    -1 },
        { 134.4f, kRowY[1], "depth",      atc1::SectionId::Yellow,    -1 },
        { 157.2f, kRowY[1], "target",     atc1::SectionId::Yellow,    -1 },
        { 111.6f, kRowY[2], "x mod",      atc1::SectionId::Yellow,    -1 },
        { 134.4f, kRowY[2], "x amnt",     atc1::SectionId::Yellow,    -1 },
        { 157.2f, kRowY[2], "wave 1/2",   atc1::SectionId::Yellow,    -1 },
        // PROGRAM (18..19)
        { 182.9f, kRowY[2], "exit/bank",  atc1::SectionId::CoralRed,  -1 },
        { 205.7f, kRowY[2], "save",       atc1::SectionId::CoralRed,  -1 },
        // OSCILLATORS (20..31)
        { 231.2f, kRowY[0], "",           atc1::SectionId::Orange,     0 },
        { 254.0f, kRowY[0], "",           atc1::SectionId::Orange,     1 },
        { 276.8f, kRowY[0], "",           atc1::SectionId::Orange,     2 },
        { 299.6f, kRowY[0], "frequency",  atc1::SectionId::Orange,    -1 },
        { 231.2f, kRowY[1], "",           atc1::SectionId::Orange,     0 },
        { 254.0f, kRowY[1], "",           atc1::SectionId::Orange,     1 },
        { 276.8f, kRowY[1], "",           atc1::SectionId::Orange,     2 },
        { 299.6f, kRowY[1], "freq/tune",  atc1::SectionId::Orange,    -1 },
        { 231.2f, kRowY[2], "mix 1",      atc1::SectionId::Blue,      -1 },
        { 254.0f, kRowY[2], "mix 2",      atc1::SectionId::Blue,      -1 },
        { 276.8f, kRowY[2], "noise",      atc1::SectionId::Blue,      -1 },
        { 299.6f, kRowY[2], "mode 2",     atc1::SectionId::CoralRed,  -1 },
        // FILTER (32..37)
        { 325.4f, kRowY[0], "frequency",  atc1::SectionId::Blue,      -1 },
        { 348.2f, kRowY[0], "resonance",  atc1::SectionId::Blue,      -1 },
        { 325.4f, kRowY[1], "track",      atc1::SectionId::Blue,      -1 },
        { 348.2f, kRowY[1], "invert",     atc1::SectionId::CoralRed,  -1 },
        { 325.4f, kRowY[2], "env 1 amnt", atc1::SectionId::SageGreen, -1 },
        { 348.2f, kRowY[2], "env 3 amnt", atc1::SectionId::SageGreen, -1 },
        // ENVELOPES (38..49)
        { 373.8f, kRowY[0], "attack",     atc1::SectionId::SageGreen, -1 },
        { 396.6f, kRowY[0], "decay",      atc1::SectionId::SageGreen, -1 },
        { 419.4f, kRowY[0], "sustain",    atc1::SectionId::SageGreen, -1 },
        { 442.2f, kRowY[0], "release",    atc1::SectionId::SageGreen, -1 },
        { 373.8f, kRowY[1], "attack",     atc1::SectionId::SageGreen, -1 },
        { 396.6f, kRowY[1], "decay",      atc1::SectionId::SageGreen, -1 },
        { 419.4f, kRowY[1], "sustain",    atc1::SectionId::SageGreen, -1 },
        { 442.2f, kRowY[1], "release",    atc1::SectionId::SageGreen, -1 },
        { 373.8f, kRowY[2], "attack",     atc1::SectionId::SageGreen, -1 },
        { 396.6f, kRowY[2], "decay",      atc1::SectionId::SageGreen, -1 },
        { 419.4f, kRowY[2], "sustain",    atc1::SectionId::SageGreen, -1 },
        { 442.2f, kRowY[2], "target",     atc1::SectionId::CoralRed,  -1 }
    };

    const float padW = mmToW(14.8f);
    const float padH = mmToH(14.0f);
    for (int i = 0; i < atc1::kNumFrontPads; ++i) {
        const auto& d = kPadDefs[i];
        pads_[static_cast<size_t>(i)] = {
            juce::Rectangle<float>(mmToX(d.cxMm) - padW * 0.5f, mmToY(d.cyMm) - padH * 0.5f, padW, padH),
            d.label,
            d.sec,
            d.waveIcon
        };
    }

    // Deck 2: 1U Visual 4-Cartridge Switcher Bay + Hardware UNISON & POLY Section (y = 300..440).
    cartSlotRects_[0] = {  86.0f, kCartY + 15.0f, 192.0f, 73.0f };
    cartSlotRects_[1] = { 286.0f, kCartY + 15.0f, 192.0f, 73.0f };
    medallionRect_    = { 485.0f, kCartY + 15.0f,  62.0f, 62.0f };
    cartSlotRects_[2] = { 554.0f, kCartY + 15.0f, 192.0f, 73.0f };
    cartSlotRects_[3] = { 754.0f, kCartY + 15.0f, 192.0f, 73.0f };
    scopeRect_        = {  86.0f, kCartY + 96.0f, 192.0f, 32.0f };
    semModBarRect_    = { 286.0f, kCartY + 96.0f, 192.0f, 32.0f };
    accent303BarRect_ = { 554.0f, kCartY + 96.0f, 192.0f, 32.0f };

    unisonFrameRect_     = {  958.0f, kCartY +  9.0f, 394.0f, 122.0f };
    unisonBtnRect_       = {  968.0f, kCartY + 34.0f,  78.0f,  40.0f };
    polyBtnRect_         = { 1052.0f, kCartY + 34.0f,  78.0f,  40.0f };
    analogBtnRect_       = {  968.0f, kCartY + 80.0f, 162.0f,  40.0f };
    unisonKnobRects_[0]  = { 1140.0f, kCartY + 26.0f,  64.0f,  98.0f };
    unisonKnobRects_[1]  = { 1209.0f, kCartY + 26.0f,  64.0f,  98.0f };
    unisonKnobRects_[2]  = { 1278.0f, kCartY + 26.0f,  64.0f,  98.0f };

    // Deck 3: Keyboard & Wheels Deck (y = 440..684).
    wheelBayRect_   = { 44.0f, kKeyDeckY + 12.0f, 176.0f, 220.0f };
    pitchWheelRect_ = { 52.0f, kKeyDeckY + 20.0f, 78.0f, 204.0f };
    modWheelRect_   = { 134.0f, kKeyDeckY + 20.0f, 78.0f, 204.0f };
    keybedRect_     = { 230.0f, kKeyDeckY + 16.0f, 1164.0f, 214.0f };

    // Build 49-key (C2..C6) keybed geometry cleanly from kLowNote..kHighNote.
    whiteKeys_.clear();
    blackKeys_.clear();
    const auto keysInner = keybedRect_.reduced(4.0f, 0.0f).withTrimmedTop(10.0f).withTrimmedBottom(4.0f);
    const float whiteW = keysInner.getWidth() / static_cast<float>(kNumWhiteKeys);
    const float blackW = whiteW * 0.62f;
    const float blackH = keysInner.getHeight() * 0.61f;

    int whiteIdx = 0;
    for (int note = kLowNote; note <= kHighNote; ++note) {
        if (!isBlackNote(note)) {
            whiteKeys_.push_back({
                note,
                false,
                juce::Rectangle<float>(
                    keysInner.getX() + static_cast<float>(whiteIdx) * whiteW,
                    keysInner.getY(),
                    whiteW,
                    keysInner.getHeight())
            });
            ++whiteIdx;
            continue;
        }
        const int pc = ((note % 12) + 12) % 12;
        const float seamX = keysInner.getX() + static_cast<float>(whiteIdx) * whiteW;
        const float bx = seamX - blackW * 0.5f + kBlackShift[pc] * whiteW;
        blackKeys_.push_back({
            note,
            true,
            juce::Rectangle<float>(bx, keysInner.getY(), blackW, blackH)
        });
    }
}

float Atc1Panel::uiScale() const {
    return std::max(0.1f, static_cast<float>(getWidth()) / kLogicalW);
}

juce::Point<float> Atc1Panel::toLogical(juce::Point<float> p) const {
    const float sx = uiScale();
    const float sy = std::max(0.1f, static_cast<float>(getHeight()) / logicalHeight());
    return { p.x / sx, p.y / sy };
}

juce::Point<float> Atc1Panel::logicalToComponent(juce::Point<float> logicalPt) const {
    const float sx = uiScale();
    const float sy = std::max(0.1f, static_cast<float>(getHeight()) / logicalHeight());
    return { logicalPt.x * sx, logicalPt.y * sy };
}

juce::Rectangle<int> Atc1Panel::logicalToScreenRect(juce::Rectangle<float> logicalRect) const {
    const float sx = uiScale();
    const float sy = std::max(0.1f, static_cast<float>(getHeight()) / logicalHeight());
    const juce::Rectangle<int> localRect(
        juce::roundToInt(logicalRect.getX() * sx),
        juce::roundToInt(logicalRect.getY() * sy),
        std::max(1, juce::roundToInt(logicalRect.getWidth() * sx)),
        std::max(1, juce::roundToInt(logicalRect.getHeight() * sy)));
    return localAreaToGlobal(localRect);
}

bool Atc1Panel::isMenuTrigger(const juce::MouseEvent& e) {
    return e.mods.isPopupMenu() || e.mods.isAltDown();
}

juce::Rectangle<float> Atc1Panel::cartridgeSlotBounds(int index) const {
    return cartSlotRects_[static_cast<size_t>(std::clamp(index, 0, 3))];
}

juce::Rectangle<float> Atc1Panel::padBounds(int padIndex) const {
    return pads_[static_cast<size_t>(std::clamp(padIndex, 0, atc1::kNumFrontPads - 1))].rect;
}

juce::Rectangle<float> Atc1Panel::keyBoundsForMidi(int midiNote) const {
    for (const auto& k : blackKeys_) {
        if (k.midiNote == midiNote) return k.rect;
    }
    for (const auto& k : whiteKeys_) {
        if (k.midiNote == midiNote) return k.rect;
    }
    return {};
}

void Atc1Panel::ensureStaticBg(float physScale) {
    const int scaleKey = std::clamp(juce::roundToInt(physScale * 100.0f), 50, 400);
    if (cachedBg_.isValid() && cachedBgScaleKey_ == scaleKey && cachedBgExpanded_ == expanded_) {
        return;
    }

    const float s = static_cast<float>(scaleKey) * 0.01f;
    const int imgW = std::max(1, juce::roundToInt(kLogicalW * s));
    const int imgH = std::max(1, juce::roundToInt(logicalHeight() * s));
    cachedBg_ = juce::Image(juce::Image::ARGB, imgW, imgH, true);
    juce::Graphics bg(cachedBg_);
    bg.addTransform(juce::AffineTransform::scale(s));
    paintStaticLayer(bg);

    cachedBgScaleKey_ = scaleKey;
    cachedBgExpanded_ = expanded_;
}

void Atc1Panel::paintStaticLayer(juce::Graphics& g) const {
    const float totalH = logicalHeight();

    // Tiled fixed-seed anodized charcoal powder-coat background (zero runtime allocations in paint()).
    g.setTiledImageFill(grainTile_, 0, 0, 1.0f);
    g.fillRect(0.0f, 0.0f, kLogicalW, totalH);

    // Subtle top-left studio lighting wash across the entire stack.
    juce::ColourGradient studioWash(
        juce::Colour(0x16ffffff), 0.0f, 0.0f,
        juce::Colour(0x28000000), kLogicalW, totalH, false);
    g.setGradientFill(studioWash);
    g.fillRect(0.0f, 0.0f, kLogicalW, totalH);

    // =========================================================================
    // TOP UTILITY BAR CHROME (y = 0..44)
    // =========================================================================
    juce::ColourGradient barGrad(
        juce::Colour(0xff1e2129), 0.0f, 0.0f,
        juce::Colour(0xff111318), 0.0f, kTopBarH, false);
    g.setGradientFill(barGrad);
    g.fillRect(0.0f, 0.0f, kLogicalW, kTopBarH);
    g.setColour(juce::Colour(kColSeamDark));
    g.fillRect(0.0f, kTopBarH - 1.5f, kLogicalW, 1.5f);

    // OpenAM-ATC1 top-left badge.
    const juce::Rectangle<float> badge(14.0f, 8.0f, 132.0f, 28.0f);
    g.setColour(juce::Colour(0xff0d0f13));
    g.fillRoundedRectangle(badge, 4.0f);
    g.setColour(juce::Colour(kColWordmarkBlue).withAlpha(0.75f));
    g.drawRoundedRectangle(badge, 4.0f, 1.1f);
    g.setColour(juce::Colour(kColInkLight));
    g.setFont(fontHeader(14.0f));
    g.drawText("OpenAM-ATC1", badge, juce::Justification::centred, false);

    // =========================================================================
    // DECK 1: 2U BLACK CLASSIC ATC-1 FACEPLATE STATIC ARTWORK (y = 44..300)
    // =========================================================================
    const float earW = mmToW(27.8f);
    const float mx0 = mmToX(27.8f);
    const float mx1 = mmToX(454.8f);
    g.setColour(juce::Colour(kColRackEar));
    g.fillRect(0.0f, kFaceY, mx0, kFaceH);
    g.fillRect(mx1, kFaceY, kLogicalW - mx1, kFaceH);
    g.setColour(juce::Colour(0x1effffff));
    g.drawLine(mx0, kFaceY, mx0, kFaceY + kFaceH, 1.0f);
    g.drawLine(mx1, kFaceY, mx1, kFaceY + kFaceH, 1.0f);

    // Rack ears: milled oval slots (no middle rack screws on Black Classic 2U hardware).
    const float slotW = mmToW(10.2f);
    const float slotH = mmToH(6.4f);
    const float slotXs[2] = { mmToX(12.0f), mmToX(470.6f) };
    const float slotYs[2] = { mmToY(15.8f), mmToY(73.1f) };
    for (float sx : slotXs) {
        for (float sy : slotYs) {
            drawRackSlot(g, { sx - slotW * 0.5f, sy - slotH * 0.5f, slotW, slotH });
        }
    }

    // Crisp white hairline outer membrane frame & 6 vertical section dividers.
    const float my0 = mmToY(3.4f);
    const float my1 = mmToY(85.6f);
    g.setColour(juce::Colour(kColHairline).withAlpha(0.92f));
    g.drawRect(mx0, my0, mx1 - mx0, my1 - my0, 1.35f);

    const float divMm[5] = { 98.9f, 170.0f, 218.5f, 312.7f, 361.0f };
    for (float dx : divMm) {
        g.drawLine(mmToX(dx), my0, mmToX(dx), my1, 1.25f);
    }

    // 6 Section Headers cleanly centered at the top of each section.
    struct SecHdr {
        float x0Mm;
        float x1Mm;
        const char* title;
    };
    const SecHdr hdrs[6] = {
        {  27.8f,  98.9f, "MIDI-KYBD" },
        {  98.9f, 170.0f, "MODULATION" },
        { 170.0f, 218.5f, "PROGRAM" },
        { 218.5f, 312.7f, "OSCILLATORS" },
        { 312.7f, 361.0f, "FILTER" },
        { 361.0f, 454.8f, "ENVELOPES" }
    };
    g.setFont(fontHeader(12.8f));
    for (const auto& h : hdrs) {
        g.setColour(juce::Colour(kColInkLight));
        g.drawText(h.title,
                   juce::Rectangle<float>(mmToX(h.x0Mm), my0 + 2.0f, mmToW(h.x1Mm - h.x0Mm), 15.0f),
                   juce::Justification::centred, false);
    }

    // Authentic white silkscreen connecting routing lines & row numbers.
    g.setColour(juce::Colour(kColHairline).withAlpha(0.82f));
    // midi clk -> LFO 2 row line extending across the divider toward the LFO 2 rate pad.
    g.drawLine(mmToX(93.8f), mmToY(48.6f), mmToX(104.2f), mmToY(48.6f), 1.1f);

    // Authentic FILTER -> ENVELOPES silkscreen routing:
    // invert -> forked vertical trunk pointing to Row 1 (ENV 1 / VCF) and Row 3 (ENV 3).
    {
        const juce::PathStrokeType silkStroke(1.15f, juce::PathStrokeType::mitered, juce::PathStrokeType::butt);
        juce::Path invertFork;
        invertFork.startNewSubPath(mmToX(356.2f), mmToY(48.6f));
        invertFork.lineTo(mmToX(363.4f), mmToY(48.6f));
        invertFork.startNewSubPath(mmToX(365.6f), mmToY(24.8f));
        invertFork.lineTo(mmToX(363.4f), mmToY(24.8f));
        invertFork.lineTo(mmToX(363.4f), mmToY(69.2f));
        invertFork.lineTo(mmToX(365.6f), mmToY(69.2f));
        g.strokePath(invertFork, silkStroke);

        // env 3 amnt -> lower Row 3 (ENV 3) silkscreen routing jog.
        juce::Path env3Line;
        env3Line.startNewSubPath(mmToX(356.2f), mmToY(72.6f));
        env3Line.lineTo(mmToX(363.4f), mmToY(72.6f));
        env3Line.lineTo(mmToX(363.4f), mmToY(75.0f));
        env3Line.lineTo(mmToX(365.6f), mmToY(75.0f));
        g.strokePath(env3Line, silkStroke);
    }

    // edit / comp / chn bracket cleanly flanking text below exit/bank & save (zero strikethrough).
    const float brY = mmToY(82.4f);
    g.setColour(juce::Colour(kColHairline).withAlpha(0.65f));
    g.drawLine(mmToX(175.5f), brY - 2.5f, mmToX(175.5f), brY, 0.9f);
    g.drawLine(mmToX(175.5f), brY, mmToX(180.5f), brY, 0.9f);
    g.drawLine(mmToX(208.0f), brY, mmToX(213.0f), brY, 0.9f);
    g.drawLine(mmToX(213.0f), brY - 2.5f, mmToX(213.0f), brY, 0.9f);
    g.setFont(fontPad(8.6f));
    g.setColour(juce::Colour(kColInkLight).withAlpha(0.78f));
    g.drawText("edit  comp / chn",
               juce::Rectangle<float>(mmToX(178.0f), brY - 6.0f, mmToW(32.5f), 12.0f),
               juce::Justification::centred, false);

    // Row index numerals placed per Black Classic hardware photo (between LFO cols 1-2 & OSC cols 2-3).
    g.setFont(fontHeader(10.5f));
    g.setColour(juce::Colour(kColInkLight).withAlpha(0.84f));
    g.drawText("1", juce::Rectangle<float>(mmToX(123.0f) - 6.0f, mmToY(24.8f) - 6.5f, 12.0f, 13.0f), juce::Justification::centred, false);
    g.drawText("2", juce::Rectangle<float>(mmToX(123.0f) - 6.0f, mmToY(48.6f) - 6.5f, 12.0f, 13.0f), juce::Justification::centred, false);
    g.drawText("1", juce::Rectangle<float>(mmToX(265.4f) - 6.0f, mmToY(24.8f) - 6.5f, 12.0f, 13.0f), juce::Justification::centred, false);
    g.drawText("2", juce::Rectangle<float>(mmToX(265.4f) - 6.0f, mmToY(48.6f) - 6.5f, 12.0f, 13.0f), juce::Justification::centred, false);

    // Authentic white silkscreen ENVELOPES micro-labels: VCF (Row 1) and VCA (Row 2) between decay & sustain.
    g.setFont(fontHeader(8.8f));
    g.setColour(juce::Colour(kColInkLight).withAlpha(0.90f));
    g.drawText("VCF", juce::Rectangle<float>(mmToX(404.0f), mmToY(24.8f) - 6.0f, mmToW(8.0f), 12.0f), juce::Justification::centred, false);
    g.drawText("VCA", juce::Rectangle<float>(mmToX(404.0f), mmToY(48.6f) - 6.0f, mmToW(8.0f), 12.0f), juce::Justification::centred, false);

    // Bottom-left & bottom-right authentic wordmarks with clean breathing room above lower white border.
    g.setColour(juce::Colour(kColWordmarkBlue));
    g.setFont(fontHeader(11.4f));
    g.drawText(brandLeftText(),
               juce::Rectangle<float>(mx0 + 7.0f, my1 - 14.5f, 180.0f, 13.0f),
               juce::Justification::centredLeft, false);

    const juce::Rectangle<float> subBox(mx1 - 124.0f, my1 - 14.0f, 118.0f, 12.0f);
    g.setColour(juce::Colour(kColInkLight).withAlpha(0.78f));
    g.setFont(fontPad(8.6f));
    g.drawText(brandSubtitleText(), subBox, juce::Justification::centred, false);

    g.setColour(juce::Colour(kColWordmarkBlue));
    g.setFont(fontHeader(11.8f));
    g.drawText(brandRightText(),
               juce::Rectangle<float>(subBox.getX() - 102.0f, my1 - 14.5f, 96.0f, 13.0f),
               juce::Justification::centredRight, false);

    // =========================================================================
    // DECK 2: 1U VISUAL 4-CARTRIDGE SWITCHER BAY STATIC CHROME (y = 300..440)
    // =========================================================================
    g.setColour(juce::Colour(kColSeamDark));
    g.fillRect(0.0f, kCartY, kLogicalW, 2.5f);
    g.setColour(juce::Colour(kColSeamLight));
    g.fillRect(0.0f, kCartY + 2.5f, kLogicalW, 1.0f);

    g.setColour(juce::Colour(kColRackEar));
    g.fillRect(0.0f, kCartY + 3.0f, earW, kCartH - 3.0f);
    g.fillRect(kLogicalW - earW, kCartY + 3.0f, earW, kCartH - 3.0f);
    g.setColour(juce::Colour(0x1cffffff));
    g.drawLine(earW, kCartY + 3.0f, earW, kCartY + kCartH, 1.0f);
    g.drawLine(kLogicalW - earW, kCartY + 3.0f, kLogicalW - earW, kCartY + kCartH, 1.0f);

    drawRackScrew(g, earW * 0.5f, kCartY + 32.0f, 5.8f, 0.55f);
    drawRackScrew(g, earW * 0.5f, kCartY + 108.0f, 5.8f, 1.25f);
    drawRackScrew(g, kLogicalW - earW * 0.5f, kCartY + 32.0f, 5.8f, 0.15f);
    drawRackScrew(g, kLogicalW - earW * 0.5f, kCartY + 108.0f, 5.8f, 0.78f);

    // Central circular blue/yellow OPENAM-ATC1 SELECTOR medallion (clickable to cycle cartridges).
    const float medCx = medallionRect_.getCentreX();
    const float medCy = medallionRect_.getCentreY();
    const float medR = medallionRect_.getWidth() * 0.5f;
    g.setColour(juce::Colour(0xff090b0f));
    g.fillEllipse(medCx - medR - 3.0f, medCy - medR - 3.0f, (medR + 3.0f) * 2.0f, (medR + 3.0f) * 2.0f);
    juce::ColourGradient medGrad(
        juce::Colour(0xff1e4d7a), medCx - medR * 0.5f, medCy - medR * 0.5f,
        juce::Colour(0xff0e2238), medCx + medR * 0.7f, medCy + medR * 0.7f, true);
    g.setGradientFill(medGrad);
    g.fillEllipse(medCx - medR, medCy - medR, medR * 2.0f, medR * 2.0f);
    g.setColour(sectionColour(atc1::SectionId::Yellow).withAlpha(0.88f));
    g.drawEllipse(medCx - medR, medCy - medR, medR * 2.0f, medR * 2.0f, 1.8f);
    g.setColour(juce::Colour(0xff9ad2ff));
    g.setFont(fontPad(7.0f));
    g.drawText(selectorMedallionTop(),
               juce::Rectangle<float>(medCx - medR + 4.0f, medCy - 15.0f, (medR - 4.0f) * 2.0f, 11.0f),
               juce::Justification::centred, false);
    g.setColour(sectionColour(atc1::SectionId::Yellow));
    g.setFont(fontHeader(9.8f));
    g.drawText(selectorMedallionBottom(),
               juce::Rectangle<float>(medCx - medR + 4.0f, medCy - 3.0f, (medR - 4.0f) * 2.0f, 13.0f),
               juce::Justification::centred, false);
    g.setColour(juce::Colour(kColInkLight).withAlpha(0.75f));
    g.setFont(fontPad(7.4f));
    g.drawText("PRESS",
               juce::Rectangle<float>(medCx - medR + 6.0f, medCy + 11.0f, (medR - 6.0f) * 2.0f, 10.0f),
               juce::Justification::centred, false);

    // Etched spec plate under 2600 (slot 3).
    {
        const juce::Rectangle<float> r(754.0f, kCartY + 96.0f, 192.0f, 32.0f);
        g.setColour(juce::Colour(0xff101217));
        g.fillRoundedRectangle(r, 3.0f);
        g.setColour(cartridgeAccent(3).withAlpha(0.38f));
        g.drawRoundedRectangle(r, 3.0f, 0.9f);
        g.setColour(juce::Colour(kColInkDim));
        g.setFont(fontPad(9.6f));
        g.drawText(kTrademarkFree ? "24 dB 4-POLE  //  > 20 kHz" : "24 dB 4072  //  > 20 kHz",
                   r, juce::Justification::centred, false);
    }

    // Machined divider & static frame for the Front-Panel UNISON & POLY Hardware Section.
    g.setColour(juce::Colour(kColSeamDark));
    g.drawLine(952.0f, kCartY + 8.0f, 952.0f, kCartY + kCartH - 6.0f, 1.4f);
    g.setColour(juce::Colour(0x20ffffff));
    g.drawLine(953.4f, kCartY + 8.0f, 953.4f, kCartY + kCartH - 6.0f, 0.8f);

    g.setColour(juce::Colour(0xff12151b));
    g.fillRoundedRectangle(unisonFrameRect_, 4.0f);
    const auto uniHdr = unisonFrameRect_.withHeight(20.0f);
    g.setColour(sectionColour(atc1::SectionId::Yellow).withAlpha(0.14f));
    g.fillRoundedRectangle(uniHdr, 3.5f);
    g.setColour(juce::Colour(kColHairline).withAlpha(0.75f));
    g.drawRoundedRectangle(unisonFrameRect_, 4.0f, 1.15f);
    g.setColour(juce::Colour(kColHairline).withAlpha(0.28f));
    g.drawLine(unisonFrameRect_.getX() + 1.0f, uniHdr.getBottom(),
               unisonFrameRect_.getRight() - 1.0f, uniHdr.getBottom(), 0.9f);
    g.setColour(juce::Colour(kColInkLight));
    g.setFont(fontHeader(11.4f));
    g.drawText("UNISON", uniHdr.reduced(10.0f, 0.0f), juce::Justification::centredLeft, false);
    g.setColour(juce::Colour(kColInkDim));
    g.setFont(fontPad(8.8f));
    g.drawText("24-VOICE ANALOG STACK", uniHdr.reduced(10.0f, 0.0f), juce::Justification::centredRight, false);

    // =========================================================================
    // DECK 3: KEYBOARD & WHEELS CHASSIS + END CHEEKS (y = 440..684)
    // =========================================================================
    g.setColour(juce::Colour(kColSeamDark));
    g.fillRect(0.0f, kKeyDeckY, kLogicalW, 2.5f);
    g.setColour(juce::Colour(kColSeamLight));
    g.fillRect(0.0f, kKeyDeckY + 2.5f, kLogicalW, 1.0f);

    // Beveled charcoal end cheeks framing the Keyboard Edition performance deck.
    auto drawEndCheek = [&](float x, float w) {
        juce::ColourGradient cheekGrad(
            juce::Colour(0xff23262f), x, kKeyDeckY,
            juce::Colour(0xff0d0f13), x + w, kKeyDeckY + kKeyDeckH, false);
        g.setGradientFill(cheekGrad);
        g.fillRect(x, kKeyDeckY + 3.0f, w, kKeyDeckH - 3.0f);
        g.setColour(juce::Colour(0x22ffffff));
        g.drawRect(x + 0.5f, kKeyDeckY + 3.5f, w - 1.0f, kKeyDeckH - 4.0f, 0.9f);
    };
    drawEndCheek(0.0f, 38.0f);
    drawEndCheek(kLogicalW - 38.0f, 38.0f);

    // Left-hand recessed PITCH / MOD wheel bay framed with ATC-1 pastel silkscreen rule + top-left catchlight.
    g.setColour(juce::Colour(0xff0b0d11));
    g.fillRoundedRectangle(wheelBayRect_.expanded(1.0f), 5.0f);
    juce::ColourGradient bayGrad(
        juce::Colour(0xff14171e), wheelBayRect_.getX(), wheelBayRect_.getY(),
        juce::Colour(0xff0d0f14), wheelBayRect_.getRight(), wheelBayRect_.getBottom(), false);
    g.setGradientFill(bayGrad);
    g.fillRoundedRectangle(wheelBayRect_, 4.5f);
    g.setColour(juce::Colour(kColHairline).withAlpha(0.36f));
    g.drawRoundedRectangle(wheelBayRect_, 4.5f, 1.0f);
    g.setColour(juce::Colours::white.withAlpha(0.10f));
    g.drawLine(wheelBayRect_.getX() + 4.0f, wheelBayRect_.getY() + 1.2f,
               wheelBayRect_.getRight() - 4.0f, wheelBayRect_.getY() + 1.2f, 0.9f);

    // Recessed ebony keybed surround + signature deep crimson felt dust strip.
    g.setColour(juce::Colour(0xff08090c));
    g.fillRoundedRectangle(keybedRect_, 4.0f);
    g.setColour(juce::Colour(0x28ffffff));
    g.drawRoundedRectangle(keybedRect_, 4.0f, 1.0f);

    const auto feltRect = juce::Rectangle<float>(keybedRect_.getX() + 4.0f, keybedRect_.getY() + 3.0f,
                                                 keybedRect_.getWidth() - 8.0f, 8.0f);
    juce::ColourGradient feltGrad(
        juce::Colour(0xff3e0b10), feltRect.getX(), feltRect.getY(),
        juce::Colour(kColFeltCrimson), feltRect.getX(), feltRect.getBottom(), false);
    g.setGradientFill(feltGrad);
    g.fillRect(feltRect);
}

void Atc1Panel::paintTopBar(juce::Graphics& g) const {
    auto drawBarBtn = [&](juce::Rectangle<float> r, const juce::String& text,
                          juce::Colour accent, bool active) {
        g.setColour(active ? accent.withAlpha(0.28f) : juce::Colour(0xff161920));
        g.fillRoundedRectangle(r, 3.5f);
        g.setColour(active ? accent : accent.withAlpha(0.50f));
        g.drawRoundedRectangle(r, 3.5f, 1.0f);
        g.setColour(active ? juce::Colours::white : juce::Colour(kColInkLight));
        g.setFont(fontSemi(11.6f));
        g.drawText(text, r, juce::Justification::centred, false);
    };

    auto drawChevron = [&](float cx, float cy, bool up, juce::Colour col) {
        juce::Path p;
        const float w = 4.2f;
        const float h = 2.6f;
        if (up) {
            p.startNewSubPath(cx - w, cy + h);
            p.lineTo(cx, cy - h);
            p.lineTo(cx + w, cy + h);
        }
        if (!up) {
            p.startNewSubPath(cx - w, cy - h);
            p.lineTo(cx, cy + h);
            p.lineTo(cx + w, cy - h);
        }
        g.setColour(col);
        g.strokePath(p, juce::PathStrokeType(1.6f, juce::PathStrokeType::mitered, juce::PathStrokeType::rounded));
    };

    // Bank selector pill with crisp vector dropdown chevron.
    const juce::String bankShort = formatTopBankLabel(snap_.activeBank);
    const int topBankCartIdx = OpenAMAtc1Processor::cartridgeBankIndex(snap_.activeBank);
    const int topBankCart = (topBankCartIdx >= 0)
        ? topBankCartIdx
        : std::clamp(snap_.paramValue(atc1::ParamId::CartridgeType), 0, 3);
    drawBarBtn(bankBtnRect_, "", cartridgeAccent(topBankCart), false);
    g.setColour(juce::Colour(kColInkLight));
    g.setFont(fontSemi(11.6f));
    g.drawText(bankShort, bankBtnRect_.withTrimmedRight(20.0f).withTrimmedLeft(8.0f), juce::Justification::centredLeft, false);
    drawChevron(bankBtnRect_.getRight() - 12.0f, bankBtnRect_.getCentreY(), false, juce::Colour(kColInkLight).withAlpha(0.85f));

    // Prev / Next arrows (crisp vector chevrons).
    drawBarBtn(prevBtnRect_, "", juce::Colour(kColHairline), repeatStepDir_ < 0);
    drawBarBtn(nextBtnRect_, "", juce::Colour(kColHairline), repeatStepDir_ > 0);
    {
        auto drawHorizChev = [&](juce::Rectangle<float> r, bool left) {
            juce::Path p;
            const float cx = r.getCentreX();
            const float cy = r.getCentreY();
            const float dx = left ? -3.0f : 3.0f;
            p.startNewSubPath(cx - dx, cy - 4.2f);
            p.lineTo(cx + dx, cy);
            p.lineTo(cx - dx, cy + 4.2f);
            g.setColour(juce::Colour(kColInkLight));
            g.strokePath(p, juce::PathStrokeType(1.7f, juce::PathStrokeType::mitered, juce::PathStrokeType::rounded));
        };
        drawHorizChev(prevBtnRect_, true);
        drawHorizChev(nextBtnRect_, false);
    }

    // Patch Banner: [Bank:Num] Patch Name.
    g.setColour(juce::Colour(kColPillBg));
    g.fillRoundedRectangle(patchBannerRect_, 3.5f);
    g.setColour(juce::Colour(0xff353b48));
    g.drawRoundedRectangle(patchBannerRect_, 3.5f, 1.0f);

    const bool isFactory = snap_.activeBank < OpenAMAtc1Processor::kFactoryBankCount;
    const int dispNum = isFactory
        ? (snap_.activeBank * 128 + snap_.activeSlot + 1)
        : (snap_.activeSlot + 1);
    const juce::String numPrefix = isFactory
        ? ("[" + juce::String(snap_.activeBank + 1) + ":" + juce::String(dispNum).paddedLeft('0', 3) + "] ")
        : ("[U:" + juce::String(dispNum).paddedLeft('0', 3) + "] ");
    g.setColour(sectionColour(atc1::SectionId::Orange));
    g.setFont(fontMono(11.8f));
    g.drawText(numPrefix, patchBannerRect_.reduced(8.0f, 0.0f).withWidth(64.0f), juce::Justification::centredLeft, false);
    g.setColour(juce::Colour(kColInkLight));
    g.setFont(fontSemi(12.6f));
    g.drawText(snap_.patchName, patchBannerRect_.withTrimmedLeft(72.0f).withTrimmedRight(8.0f),
               juce::Justification::centredLeft, true);

    // Action pills: BROWSE | IMPORT | SAVE / SYX | MIDI PANIC | EDITOR + vector chevron.
    drawBarBtn(browseBtnRect_, "BROWSE", sectionColour(atc1::SectionId::Yellow),
               patchBrowser_ != nullptr && patchBrowser_->isVisible());
    drawBarBtn(importBtnRect_, "IMPORT", sectionColour(atc1::SectionId::Blue), false);
    drawBarBtn(saveBtnRect_, "SAVE / SYX", sectionColour(atc1::SectionId::SageGreen), false);
    drawBarBtn(panicBtnRect_, "MIDI PANIC", sectionColour(atc1::SectionId::CoralRed), false);
    drawBarBtn(editorToggleRect_, "", sectionColour(atc1::SectionId::Orange), expanded_);
    g.setColour(expanded_ ? juce::Colours::white : juce::Colour(kColInkLight));
    g.setFont(fontSemi(11.6f));
    g.drawText("EDITOR", editorToggleRect_.withTrimmedRight(18.0f).withTrimmedLeft(6.0f), juce::Justification::centred, false);
    drawChevron(editorToggleRect_.getRight() - 13.0f, editorToggleRect_.getCentreY(), expanded_,
                expanded_ ? juce::Colours::white : juce::Colour(kColInkLight));

    // Master Output Gain mini Se-knob.
    const float gainNorm = std::clamp(snap_.masterGain / 1.5f, 0.0f, 1.0f);
    drawEditorKnob(g, masterGainRect_.getX() + 19.0f, masterGainRect_.getCentreY(), 11.5f,
                   gainNorm, false, sectionColour(atc1::SectionId::Blue), false,
                   dragMode_ == DragMode::MasterGain);
    g.setColour(juce::Colour(kColInkDim));
    g.setFont(fontPad(8.6f));
    g.drawText("OUT", juce::Rectangle<float>(masterGainRect_.getX() + 36.0f, masterGainRect_.getY() + 3.0f, 48.0f, 11.0f),
               juce::Justification::centredLeft, false);
    g.setColour(juce::Colour(kColInkLight));
    g.setFont(fontMono(9.6f));
    const juce::String dbStr = snap_.masterGain <= 0.001f
        ? "-inf"
        : (juce::String(20.0f * std::log10(snap_.masterGain), 1) + "dB");
    g.drawText(dbStr, juce::Rectangle<float>(masterGainRect_.getX() + 36.0f, masterGainRect_.getY() + 16.0f, 52.0f, 14.0f),
               juce::Justification::centredLeft, false);

    // Stereo LED peak bar meter (strictly zeroed during deterministic snapshots).
    g.setColour(juce::Colour(kColPillBg));
    g.fillRoundedRectangle(meterRect_, 3.0f);
    g.setColour(juce::Colour(0xff2a2f3a));
    g.drawRoundedRectangle(meterRect_, 3.0f, 0.8f);

    const float pL = deterministicSnapshot_ ? 0.0f : std::clamp(snap_.peakL, 0.0f, 1.0f);
    const float pR = deterministicSnapshot_ ? 0.0f : std::clamp(snap_.peakR, 0.0f, 1.0f);
    constexpr int kSegs = 16;
    const auto innerM = meterRect_.reduced(4.0f, 4.0f).withTrimmedLeft(12.0f);
    g.setColour(juce::Colour(kColInkDim).withAlpha(0.75f));
    g.setFont(fontPad(7.8f));
    g.drawText("L", juce::Rectangle<float>(meterRect_.getX() + 3.0f, innerM.getY() - 1.0f, 10.0f, 8.0f), juce::Justification::centred, false);
    g.drawText("R", juce::Rectangle<float>(meterRect_.getX() + 3.0f, innerM.getBottom() - 7.0f, 10.0f, 8.0f), juce::Justification::centred, false);
    const float segW = (innerM.getWidth() - static_cast<float>(kSegs - 1) * 2.0f) / static_cast<float>(kSegs);
    const float barH = (innerM.getHeight() - 3.0f) * 0.5f;

    for (int ch = 0; ch < 2; ++ch) {
        const float lvl = (ch == 0) ? pL : pR;
        const float y = innerM.getY() + static_cast<float>(ch) * (barH + 3.0f);
        for (int s = 0; s < kSegs; ++s) {
            const float thresh = static_cast<float>(s + 1) / static_cast<float>(kSegs);
            const bool lit = lvl >= thresh * 0.85f && lvl > 0.004f;
            juce::Colour col = sectionColour(atc1::SectionId::SageGreen);
            if (s >= 11) col = sectionColour(atc1::SectionId::Yellow);
            if (s >= 14) col = juce::Colour(kColLedLit);
            g.setColour(lit ? col : col.withMultipliedBrightness(0.16f));
            g.fillRoundedRectangle(innerM.getX() + static_cast<float>(s) * (segW + 2.0f), y, segW, barH, 1.0f);
        }
    }
}

void Atc1Panel::paintFaceplateDynamic(juce::Graphics& g) const {
    // Central 3-character RED 7-segment LED display.
    std::string ledText;
    if (snap_.saveArmed) {
        const bool blinkOff = !deterministicSnapshot_ && ((blinkTick_ / 10) % 2 == 1);
        ledText = blinkOff ? "   " : formatPatchLed3(snap_.activeBank, snap_.activeSlot);
    }
    if (!snap_.saveArmed && !deterministicSnapshot_ && ledBannerTicks_ != 0 && !ledBannerText_.empty()) {
        ledText = ledBannerText_;
    }
    if (ledText.empty() && snap_.selectedPad == atc1::PadExitBank) {
        ledText = formatPatchLed3(snap_.activeBank, snap_.activeSlot);
    }
    if (ledText.empty() && snap_.selectedPad == atc1::PadInvert) {
        ledText = kInvertLed[(snap_.paramValue(atc1::ParamId::Env1Invert) != 0 ? 1 : 0)
                             | (snap_.paramValue(atc1::ParamId::Env3Invert) != 0 ? 2 : 0)];
    }
    if (ledText.empty()) {
        ledText = atc1::formatLed3(snap_.activeEditParam, snap_.paramValue(snap_.activeEditParam));
    }
    const bool editDots = (snap_.selectedPad != atc1::PadExitBank) || snap_.isEdited;
    drawSevenSegDisplay(g, ledBezelRect_, ledText, editDots, editDots,
                        deterministicSnapshot_ ? false : snap_.midiLedLit);

    // Central fluted rotary optical encoder (plain brushed-silver cap on production Black Classic units).
    const float encR = encoderRect_.getWidth() * 0.5f;
    drawSeEncoder(g, encoderRect_.getCentreX(), encoderRect_.getCentreY(),
                  encR, encR * 0.74f, encoderAngle_, false, dragMode_ == DragMode::Encoder);

    // All 50 pastel membrane switches.
    for (int i = 0; i < atc1::kNumFrontPads; ++i) {
        const auto& pv = pads_[static_cast<size_t>(i)];
        const bool isSel = (snap_.selectedPad == i);
        const bool isHov = (hoveredPad_ == i);
        const bool isPrs = (pressedPad_ == i);

        bool ledLit = isSel;
        if (i == atc1::PadSave && snap_.saveArmed) ledLit = true;
        if (i == atc1::PadExitBank && snap_.holdExitBank) ledLit = true;
        // Toggle waveform/invert/glide pads glow their corner LED whenever any sub-toggle is enabled.
        const int numSub = atc1::padSubPressCount(i);
        for (int sub = 0; sub < numSub; ++sub) {
            const auto pid = atc1::padToParam(i, sub);
            if (pid == atc1::ParamId::Count) continue;
            const auto& sp = atc1::spec(pid);
            if (sp.kind == atc1::ControlKind::Toggle && snap_.paramValue(pid) != 0) {
                ledLit = true;
                break;
            }
        }

        drawMembranePad(g, pv.rect, sectionColour(pv.colorSec), pv.label, isSel, ledLit, isPrs, isHov);

        if (pv.waveIcon >= 0) {
            const juce::Rectangle<float> iconRect(pv.rect.getCentreX() - 9.0f, pv.rect.getY() - 12.5f, 18.0f, 9.0f);
            drawWaveformIcon(g, iconRect, pv.waveIcon, juce::Colour(kColInkLight));
        }
    }
}

void Atc1Panel::paintCartridgeBayDynamic(juce::Graphics& g) const {
    const int activeCart = snap_.paramValue(atc1::ParamId::CartridgeType);
    static constexpr const char* kSlotLetters[4] = { "A", "B", "C", "D" };

    for (int i = 0; i < 4; ++i) {
        const auto& r = cartSlotRects_[static_cast<size_t>(i)];
        const bool isAct = (activeCart == i);
        drawCartridgeUnit(g, r, i, isAct, hoveredCart_ == i);

        // Centered top A/B/C/D slot letter + glowing red jewel LED on outer/left-right symmetric edge.
        g.setColour(isAct ? juce::Colours::white : juce::Colour(kColInkDim));
        g.setFont(fontHeader(9.4f));
        g.drawText(kSlotLetters[i],
                   juce::Rectangle<float>(r.getCentreX() - 10.0f, kCartY + 3.5f, 20.0f, 11.0f),
                   juce::Justification::centred, false);
        const float ledX = (i < 2) ? (r.getX() + 17.0f) : (r.getRight() - 17.0f);
        const float ledY = r.getY() + 14.0f;
        drawJewelLed(g, ledX, ledY, 3.4f, isAct);
    }

    // SEM miniature hardware SVF MOD toggle (LP / BP / HP / NTC) beneath S.E.M. cartridge.
    {
        const bool isSem = (activeCart == 1);
        const int mode = snap_.paramValue(atc1::ParamId::SemFilterMode);
        const auto accent = cartridgeAccent(1);
        const float alpha = isSem ? 1.0f : 0.45f;

        g.setColour(juce::Colour(0xff0f1116));
        g.fillRoundedRectangle(semModBarRect_, 3.0f);
        g.setColour(accent.withAlpha(0.55f * alpha));
        g.drawRoundedRectangle(semModBarRect_, 3.0f, 1.0f);

        g.setColour(juce::Colour(kColInkDim).withAlpha(alpha));
        g.setFont(fontPad(9.0f));
        g.drawText("SVF MOD", semModBarRect_.withWidth(46.0f), juce::Justification::centred, false);

        const auto segArea = semModBarRect_.withTrimmedLeft(48.0f).reduced(2.0f, 3.0f);
        const float sw = segArea.getWidth() * 0.25f;
        for (int m = 0; m < 4; ++m) {
            const juce::Rectangle<float> cell(segArea.getX() + static_cast<float>(m) * sw, segArea.getY(), sw, segArea.getHeight());
            const bool sel = (mode == m);
            if (sel) {
                g.setColour(accent.withAlpha(0.32f * alpha));
                g.fillRoundedRectangle(cell.reduced(1.0f), 2.0f);
                g.setColour(accent.withAlpha(0.95f * alpha));
                g.drawRoundedRectangle(cell.reduced(1.0f), 2.0f, 1.0f);
            }
            g.setColour((sel ? juce::Colours::white : juce::Colour(kColInkDim)).withAlpha(alpha));
            g.setFont(fontPad(9.8f));
            g.drawText(atc1::kSemModeShort[static_cast<size_t>(m)], cell, juce::Justification::centred, false);
        }
    }

    // 303 ACCENT (CC 119) hardware bar trim beneath 303 cartridge.
    {
        const bool is303 = (activeCart == 2);
        const int acc = snap_.paramValue(atc1::ParamId::Accent303);
        const float norm = static_cast<float>(acc) / 127.0f;
        const auto accent = cartridgeAccent(2);
        const float alpha = is303 ? 1.0f : 0.45f;

        g.setColour(juce::Colour(0xff0f1116));
        g.fillRoundedRectangle(accent303BarRect_, 3.0f);
        g.setColour(accent.withAlpha(0.55f * alpha));
        g.drawRoundedRectangle(accent303BarRect_, 3.0f, 1.0f);

        g.setColour(juce::Colour(kColInkLight).withAlpha(alpha));
        g.setFont(fontPad(9.0f));
        g.drawText("ACCENT", accent303BarRect_.withWidth(kAccTrackOff - 2.0f), juce::Justification::centred, false);

        const auto track = juce::Rectangle<float>(accent303BarRect_.getX() + kAccTrackOff,
                                                  accent303BarRect_.getCentreY() - 4.0f,
                                                  kAccTrackW, 8.0f);
        g.setColour(juce::Colour(0xff1e222b));
        g.fillRoundedRectangle(track, 3.0f);
        if (norm > 0.005f) {
            g.setColour(accent.withAlpha(alpha));
            g.fillRoundedRectangle(track.withWidth(track.getWidth() * norm), 3.0f);
        }
        g.setColour(juce::Colour(kColInkLight).withAlpha(alpha));
        g.setFont(fontMono(9.6f));
        g.drawText(juce::String(acc),
                   juce::Rectangle<float>(track.getRight() + 3.0f, accent303BarRect_.getY(),
                                          accent303BarRect_.getRight() - track.getRight() - 5.0f,
                                          accent303BarRect_.getHeight()),
                   juce::Justification::centred, false);
    }

    // Front-Panel UNISON & POLY Hardware Controls ([UNISON], [POLY], [ANALOG], VOICES, DETUNE, SPREAD).
    {
        auto drawUniToggle = [&](juce::Rectangle<float> r, const char* label, bool on,
                                 juce::Colour accent, bool hov) {
            g.setColour(on ? accent.withAlpha(0.24f) : juce::Colour(hov ? 0xff1e222b : 0xff161920));
            g.fillRoundedRectangle(r, 3.0f);
            g.setColour(on ? accent : accent.withAlpha(hov ? 0.72f : 0.44f));
            g.drawRoundedRectangle(r, 3.0f, on ? 1.3f : 0.95f);
            drawJewelLed(g, r.getX() + 11.0f, r.getCentreY(), 2.8f, on,
                         on ? accent.brighter(0.2f) : juce::Colour(kColLedLit));
            g.setColour(on ? juce::Colours::white : juce::Colour(kColInkLight).withAlpha(0.86f));
            g.setFont(fontPad(10.0f));
            g.drawText(label, r.withTrimmedLeft(20.0f).withTrimmedRight(4.0f),
                       juce::Justification::centred, false);
        };

        const bool uniOn = snap_.paramValue(atc1::ParamId::UnisonOn) != 0;
        const bool polyOn = snap_.paramValue(atc1::ParamId::UnisonPoly) != 0;
        const int modelVal = snap_.paramValue(atc1::ParamId::UnisonAnalog);
        const bool analogOn = (modelVal != 0);

        drawUniToggle(unisonBtnRect_, "UNISON", uniOn,
                      sectionColour(atc1::SectionId::Yellow), hoveredUnisonCtrl_ == 0);
        drawUniToggle(polyBtnRect_, "POLY", polyOn,
                      sectionColour(atc1::SectionId::CoralRed), hoveredUnisonCtrl_ == 1);

        // [ANALOG] mode button with glowing jewel LED + recessed mode readout pill (A60 / FULL / CLS).
        {
            const auto& r = analogBtnRect_;
            const auto accent = sectionColour(atc1::SectionId::SageGreen);
            const bool hov = (hoveredUnisonCtrl_ == 2);
            g.setColour(analogOn ? accent.withAlpha(0.20f) : juce::Colour(hov ? 0xff1e222b : 0xff161920));
            g.fillRoundedRectangle(r, 3.0f);
            g.setColour(analogOn ? accent : accent.withAlpha(hov ? 0.72f : 0.44f));
            g.drawRoundedRectangle(r, 3.0f, analogOn ? 1.3f : 0.95f);
            drawJewelLed(g, r.getX() + 12.0f, r.getCentreY(), 2.8f, analogOn,
                         analogOn ? accent.brighter(0.22f) : juce::Colour(kColLedLit));

            g.setColour(analogOn ? juce::Colours::white : juce::Colour(kColInkLight).withAlpha(0.84f));
            g.setFont(fontPad(10.0f));
            g.drawText("ANALOG", r.withTrimmedLeft(22.0f).withWidth(68.0f),
                       juce::Justification::centredLeft, false);

            const juce::Rectangle<float> modePill(r.getRight() - 64.0f, r.getCentreY() - 10.5f, 56.0f, 21.0f);
            g.setColour(juce::Colour(kColPillBg));
            g.fillRoundedRectangle(modePill, 2.5f);
            g.setColour(accent.withAlpha(analogOn ? 0.80f : 0.35f));
            g.drawRoundedRectangle(modePill, 2.5f, 0.85f);
            g.setColour(analogOn ? accent.brighter(0.32f) : juce::Colour(kColInkDim));
            g.setFont(fontMono(9.8f));
            g.drawText(atc1::formatValue(atc1::spec(atc1::ParamId::UnisonAnalog), modelVal),
                       modePill, juce::Justification::centred, false);
        }

        // VOICES, DETUNE, SPREAD knobs.
        for (int k = 0; k < 3; ++k) {
            const auto pid = kUnisonKnobParams[k];
            const auto& sp = atc1::spec(pid);
            const auto& r = unisonKnobRects_[static_cast<size_t>(k)];
            const int val = snap_.paramValue(pid);
            const float norm = atc1::paramToNorm(sp, val);
            const auto accent = sectionColour(sp.sectionId);
            const bool hov = (hoveredUnisonCtrl_ == 3 + k)
                          || (dragMode_ == DragMode::UnisonKnob && dragUnisonKnob_ == k);
            const bool dimmed = !uniOn;

            g.setColour(juce::Colour(kColInkLight).withAlpha(dimmed ? 0.62f : 0.94f));
            g.setFont(fontPad(9.6f));
            g.drawText(sp.shortLabel, juce::Rectangle<float>(r.getX(), r.getY(), r.getWidth(), 13.0f),
                       juce::Justification::centred, false);

            drawEditorKnob(g, r.getCentreX(), r.getY() + 45.0f, 16.5f,
                           norm, false, accent, dimmed, hov);

            const juce::Rectangle<float> pill(r.getX() + 4.0f, r.getBottom() - 18.0f, r.getWidth() - 8.0f, 15.0f);
            g.setColour(juce::Colour(kColPillBg));
            g.fillRoundedRectangle(pill, 2.5f);
            g.setColour(hov ? accent.withAlpha(0.82f) : juce::Colour(0xff282d38));
            g.drawRoundedRectangle(pill, 2.5f, 0.8f);
            g.setColour(juce::Colour(kColInkLight).withAlpha(dimmed ? 0.58f : 0.95f));
            g.setFont(fontMono(9.6f));
            g.drawText(atc1::formatValue(sp, val), pill, juce::Justification::centred, false);
        }
    }

    // Recessed smoked-glass mini oscilloscope strip (strictly frozen/flat in deterministic snapshots).
    g.setColour(juce::Colour(0xff070a0d));
    g.fillRoundedRectangle(scopeRect_, 3.0f);
    g.setColour(juce::Colour(0xff2c3340));
    g.drawRoundedRectangle(scopeRect_, 3.0f, 0.9f);

    const auto scIn = scopeRect_.reduced(4.0f, 4.0f);
    g.setColour(juce::Colour(0x1c8aa8c0));
    g.drawLine(scIn.getX(), scIn.getCentreY(), scIn.getRight(), scIn.getCentreY(), 0.7f);
    for (int gr = 1; gr <= 3; ++gr) {
        const float gx = scIn.getX() + scIn.getWidth() * (static_cast<float>(gr) * 0.25f);
        g.drawLine(gx, scIn.getY(), gx, scIn.getBottom(), 0.6f);
    }

    juce::Path trace;
    const float dx = scIn.getWidth() / static_cast<float>(OpenAMAtc1Processor::kScopePoints - 1);
    for (int i = 0; i < OpenAMAtc1Processor::kScopePoints; ++i) {
        const float sample = deterministicSnapshot_ ? 0.0f : std::clamp(snap_.scope[static_cast<size_t>(i)], -1.0f, 1.0f);
        const float px = scIn.getX() + static_cast<float>(i) * dx;
        const float py = scIn.getCentreY() - sample * (scIn.getHeight() * 0.44f);
        if (i == 0) trace.startNewSubPath(px, py);
        if (i > 0) trace.lineTo(px, py);
    }
    const auto traceCol = cartridgeAccent(activeCart).brighter(0.25f);
    g.setColour(traceCol.withAlpha(0.32f));
    g.strokePath(trace, juce::PathStrokeType(2.4f));
    g.setColour(traceCol);
    g.strokePath(trace, juce::PathStrokeType(1.2f));
}

void Atc1Panel::paintWheelsAndKeybedDynamic(juce::Graphics& g) const {
    // Pitch Bend & Mod Wheel drums with tapered calibration scales and ATC-1 red LED light-pipes.
    const float pitchDisp = (dragMode_ == DragMode::PitchWheel) ? wheelVisualPitch_ : snap_.pitchBend;
    drawAtcWheel(g, pitchWheelRect_, pitchDisp, true, dragMode_ == DragMode::PitchWheel, "PITCH");
    drawAtcWheel(g, modWheelRect_, wheelVisualMod_, false, dragMode_ == DragMode::ModWheel, "MOD");

    // Sculpted 49-key synth-action keybed (white keys first, then glossy piano-black sharps).
    for (const auto& k : whiteKeys_) {
        const bool held = isNoteHeldInMask(k.midiNote, snap_.heldNotesLo, snap_.heldNotesHi)
                       || (activeMouseKey_ == k.midiNote);
        const auto kr = k.rect.reduced(0.65f, 0.0f);

        juce::ColourGradient wGrad(
            juce::Colour(held ? 0xffd7d1c6 : 0xfff5f1e8), kr.getX(), kr.getY(),
            juce::Colour(held ? 0xffc6bfb2 : 0xffe0dacd), kr.getX(), kr.getBottom(), false);
        g.setGradientFill(wGrad);
        g.fillRoundedRectangle(kr, 2.2f);

        // Top cast shadow from crimson felt overhang.
        juce::ColourGradient topShad(
            juce::Colour(held ? 0x60000000 : 0x3c000000), kr.getX(), kr.getY(),
            juce::Colour(0x00000000), kr.getX(), kr.getY() + 14.0f, false);
        g.setGradientFill(topShad);
        g.fillRect(kr.withHeight(14.0f));

        // Bottom ivory lip bevel.
        g.setColour(juce::Colour(held ? 0xff9e988c : 0xffbdb7aa));
        g.fillRect(kr.getX() + 1.0f, kr.getBottom() - 4.0f, kr.getWidth() - 2.0f, 3.0f);

        // Key separator edge.
        g.setColour(juce::Colour(0xff23252a));
        g.drawRoundedRectangle(kr, 2.2f, 0.8f);

        // Crisp octave C label (C2..C6).
        if (k.midiNote % 12 == 0) {
            const int oct = (k.midiNote / 12) - 1;
            g.setColour(juce::Colour(0xff6b6860));
            g.setFont(fontPad(9.6f));
            g.drawText("C" + juce::String(oct),
                       juce::Rectangle<float>(kr.getX(), kr.getBottom() - 18.0f, kr.getWidth(), 12.0f),
                       juce::Justification::centred, false);
        }

        // Glowing ATC-1 red active indicator bar on held white keys.
        if (held) {
            const auto bar = juce::Rectangle<float>(kr.getX() + 5.0f, kr.getBottom() - 24.0f, kr.getWidth() - 10.0f, 4.0f);
            g.setColour(juce::Colour(kColLedLit));
            g.fillRoundedRectangle(bar, 1.5f);
            g.setColour(juce::Colour(kColLedCore).withAlpha(0.75f));
            g.fillRoundedRectangle(bar.reduced(2.0f, 1.0f), 1.0f);
        }
    }

    for (const auto& k : blackKeys_) {
        const bool held = isNoteHeldInMask(k.midiNote, snap_.heldNotesLo, snap_.heldNotesHi)
                       || (activeMouseKey_ == k.midiNote);
        const auto kr = k.rect;

        // Cast drop shadow down-right onto adjacent white keys.
        g.setColour(juce::Colour(0x62000000));
        g.fillRoundedRectangle(kr.translated(2.2f, 3.0f), 2.0f);

        // Piano-black body.
        juce::ColourGradient bGrad(
            juce::Colour(held ? 0xff282b33 : 0xff1f2229), kr.getX(), kr.getY(),
            juce::Colour(0xff090a0d), kr.getX(), kr.getBottom(), false);
        g.setGradientFill(bGrad);
        g.fillRoundedRectangle(kr, 2.0f);

        // Sculpted angled top keyface catching studio top-left specular sheen.
        const auto face = kr.reduced(2.4f, 0.0f).withTrimmedTop(2.0f).withTrimmedBottom(held ? 7.0f : 11.0f);
        juce::ColourGradient faceGrad(
            juce::Colour(held ? 0xff3b3f4a : 0xff323640), face.getX(), face.getY(),
            juce::Colour(0xff14161c), face.getRight(), face.getBottom(), false);
        g.setGradientFill(faceGrad);
        g.fillRoundedRectangle(face, 1.4f);

        // Specular ridge along top-left bevel.
        g.setColour(juce::Colour(0x30ffffff));
        g.drawLine(face.getX() + 1.0f, face.getY() + 1.0f, face.getX() + 1.0f, face.getBottom() - 2.0f, 0.9f);

        if (held) {
            const auto bar = juce::Rectangle<float>(face.getX() + 2.5f, face.getBottom() - 6.0f, face.getWidth() - 5.0f, 3.5f);
            g.setColour(juce::Colour(kColLedLit));
            g.fillRoundedRectangle(bar, 1.2f);
        }
    }
}

void Atc1Panel::paint(juce::Graphics& g) {
    // Cache static background per physical pixel scale ALONE (never multiply by getTransform()).
    const float physScale = std::max(1.0f, static_cast<float>(g.getInternalContext().getPhysicalPixelScaleFactor()));
    ensureStaticBg(physScale);

    const float sx = uiScale();
    const float sy = std::max(0.1f, static_cast<float>(getHeight()) / logicalHeight());
    g.saveState();
    g.addTransform(juce::AffineTransform::scale(sx, sy));

    g.drawImage(cachedBg_, 0.0f, 0.0f, kLogicalW, logicalHeight(),
                0, 0, cachedBg_.getWidth(), cachedBg_.getHeight());

    paintTopBar(g);
    paintFaceplateDynamic(g);
    paintCartridgeBayDynamic(g);
    paintWheelsAndKeybedDynamic(g);

    if (expanded_) {
        editorDeck_.paint(g, snap_, hoveredEditorSlot_, dragEditorSlot_, hoveredEditorAction_, hoveredBankPatch_);
    }

    g.restoreState();
}

void Atc1Panel::resized() {
    if (patchBrowser_ != nullptr) {
        const float sy = std::max(0.1f, static_cast<float>(getHeight()) / logicalHeight());
        const int topPx = juce::roundToInt(kTopBarH * sy);
        patchBrowser_->setBounds(getLocalBounds().withTrimmedTop(topPx));
    }
    repaint();
}

bool Atc1Panel::snapshotsDiffer(const OpenAMAtc1Processor::UiSnapshot& a,
                                const OpenAMAtc1Processor::UiSnapshot& b) const {
    if (a.params != b.params) return true;
    if (std::abs(a.masterGain - b.masterGain) > 1e-4f) return true;
    if (a.activeBank != b.activeBank || a.activeSlot != b.activeSlot || a.bankPatchCount != b.bankPatchCount) return true;
    if (a.patchName != b.patchName) return true;
    if (a.selectedPad != b.selectedPad || a.selectedSubPress != b.selectedSubPress || a.activeEditParam != b.activeEditParam) return true;
    if (a.holdExitBank != b.holdExitBank || a.holdSave != b.holdSave || a.saveArmed != b.saveArmed
        || a.isEdited != b.isEdited || a.compareActive != b.compareActive) return true;
    if (std::abs(a.pitchBend - b.pitchBend) > 1e-4f || std::abs(a.modWheel - b.modWheel) > 1e-4f) return true;
    if (a.heldNotesLo != b.heldNotesLo || a.heldNotesHi != b.heldNotesHi) return true;
    if (a.isLearningCc != b.isLearningCc || a.learningParamId != b.learningParamId
        || a.learningParamName != b.learningParamName) return true;
    if (a.editorExpanded != b.editorExpanded || a.stateRevision != b.stateRevision || a.ccRevision != b.ccRevision) return true;
    if (std::abs(a.unisonBody - b.unisonBody) > 1e-4f || std::abs(a.unisonVintage - b.unisonVintage) > 1e-4f) return true;
    if (deterministicSnapshot_) return false;
    if (a.midiLedLit != b.midiLedLit) return true;
    if (std::abs(a.peakL - b.peakL) > 0.005f || std::abs(a.peakR - b.peakR) > 0.005f) return true;
    for (size_t i = 0; i < a.scope.size(); ++i) {
        if (std::abs(a.scope[i] - b.scope[i]) > 0.008f) return true;
    }
    return false;
}

void Atc1Panel::refreshSnapshot(bool forceRepaint) {
    const auto next = processor_.getUiSnapshot();
    bool dirty = forceRepaint || snapshotsDiffer(snap_, next);
    if (next.stateRevision != lastSeenStateRev_) {
        lastSeenStateRev_ = next.stateRevision;
        dirty = true;
        if (next.editorExpanded != expanded_) {
            setExpanded(next.editorExpanded, true);
        }
    }
    if (dragMode_ != DragMode::ModWheel && std::abs(next.modWheel - snap_.modWheel) > 1e-4f) {
        wheelVisualMod_ = next.modWheel;
        dirty = true;
    }
    const bool learnUiChanged = (snap_.isLearningCc != next.isLearningCc
                                 || snap_.learningParamName != next.learningParamName);
    snap_ = next;
    if (dirty) {
        repaint();
    }
    if (learnUiChanged) {
        if (auto* parent = getParentComponent()) parent->repaint();
    }
}

void Atc1Panel::timerCallback() {
    bool needsRepaint = false;
    if (ledBannerTicks_ > 0) {
        --ledBannerTicks_;
        if (ledBannerTicks_ == 0) {
            ledBannerText_.clear();
            needsRepaint = true;
        }
    }
    if (snap_.saveArmed && !deterministicSnapshot_) {
        ++blinkTick_;
        if ((blinkTick_ % 10) == 0) needsRepaint = true;
    }
    if (!snap_.saveArmed) {
        blinkTick_ = 0;
    }
    if (repeatStepDir_ != 0) {
        ++repeatTicks_;
        if (repeatTicks_ > 12 && (repeatTicks_ % 3 == 0)) {
            processor_.uiStepProgram(repeatStepDir_);
        }
    }
    refreshSnapshot(needsRepaint);
}

void Atc1Panel::beginActiveParamGesture(const juce::String& apvtsId) {
    endActiveParamGesture();
    processor_.uiClearSaveArmed();
    processor_.midiCc().clearOverride(apvtsId);
    if (auto* param = dynamic_cast<juce::RangedAudioParameter*>(processor_.apvts().getParameter(apvtsId))) {
        param->beginChangeGesture();
        activeGestureParam_ = param;
    }
}

void Atc1Panel::setActiveParamNorm(float norm01) {
    if (activeGestureParam_ == nullptr) return;
    activeGestureParam_->setValueNotifyingHost(std::clamp(norm01, 0.0f, 1.0f));
}

void Atc1Panel::endActiveParamGesture() {
    if (activeGestureParam_ == nullptr) return;
    activeGestureParam_->endChangeGesture();
    activeGestureParam_ = nullptr;
}

void Atc1Panel::applyDiscreteEditorParam(atc1::ParamId id, int newVal) {
    const auto& s = atc1::spec(id);
    const int clamped = atc1::clampParam(s, newVal);
    const int cur = snap_.paramValue(id);
    if (clamped == cur) return;
    beginActiveParamGesture(s.apvtsId);
    setActiveParamNorm(atc1::paramToNorm(s, clamped));
    endActiveParamGesture();
    processor_.uiTransmitParamCc(id, clamped);
    refreshSnapshot();
}

void Atc1Panel::applyMasterGainDiscrete(float newGain) {
    const float clamped = std::clamp(newGain, 0.0f, 1.5f);
    if (std::abs(clamped - snap_.masterGain) < 1e-4f) return;
    beginActiveParamGesture("master_gain");
    setActiveParamNorm(clamped / 1.5f);
    endActiveParamGesture();
    refreshSnapshot();
}

void Atc1Panel::openUnifiedMenu(const juce::String& apvtsId, juce::Rectangle<float> logicalAnchor) {
    endActiveParamGesture();
    dragMode_ = DragMode::None;
    dragEditorSlot_ = -1;
    dragUnisonKnob_ = -1;
    processor_.midiCc().showMenuAt(apvtsId, logicalToScreenRect(logicalAnchor), *this);
}

void Atc1Panel::openUnisonModelMenu() {
    endActiveParamGesture();
    dragMode_ = DragMode::None;
    dragEditorSlot_ = -1;
    dragUnisonKnob_ = -1;

    const int curModel = snap_.paramValue(atc1::ParamId::UnisonAnalog);
    const int curBodyPct = juce::roundToInt(snap_.unisonBody * 100.0f);
    const int curVintPct = juce::roundToInt(snap_.unisonVintage * 100.0f);

    juce::PopupMenu menu;
    menu.addSectionHeader("UNISON MODEL");
    menu.addItem(10, "Analog (60% Detune)", true, curModel == 1);
    menu.addItem(11, "Analog (Full Detune)", true, curModel == 2);
    menu.addItem(12, "Classic", true, curModel == 0);
    menu.addSeparator();

    juce::PopupMenu bodySub;
    static constexpr int kPcts[5] = { 0, 25, 50, 75, 100 };
    for (int i = 0; i < 5; ++i) {
        bodySub.addItem(20 + i, juce::String(kPcts[i]) + "%", true, std::abs(curBodyPct - kPcts[i]) <= 12);
    }
    menu.addSubMenu("Unison Body", bodySub);

    juce::PopupMenu vintSub;
    for (int i = 0; i < 5; ++i) {
        vintSub.addItem(30 + i, juce::String(kPcts[i]) + "%", true, std::abs(curVintPct - kPcts[i]) <= 12);
    }
    menu.addSubMenu("Unison Vintage", vintSub);
    menu.addSeparator();
    const auto uniId = atc1::spec(atc1::ParamId::UnisonAnalog).apvtsId;
    const bool uniLearning = processor_.midiCc().isLearning(uniId);
    const int uniAssigned = processor_.midiCc().assignment(uniId);
    menu.addItem(41, uniLearning ? "Cancel MIDI Learn" : "MIDI Learn", true, uniLearning);
    if (uniAssigned >= 0) {
        menu.addItem(42, "MIDI Unlearn (CC " + juce::String(uniAssigned) + ")");
    }
    menu.addItem(40, "Lock / MIDI CC...");

    juce::Component::SafePointer<Atc1Panel> safe(this);
    menu.showMenuAsync(
        juce::PopupMenu::Options()
            .withTargetScreenArea(logicalToScreenRect(analogBtnRect_))
            .withDeletionCheck(*this),
        [safe, uniId](int res) {
            if (safe == nullptr || res <= 0) return;
            if (res == 10) { safe->applyDiscreteEditorParam(atc1::ParamId::UnisonAnalog, 1); return; }
            if (res == 11) { safe->applyDiscreteEditorParam(atc1::ParamId::UnisonAnalog, 2); return; }
            if (res == 12) { safe->applyDiscreteEditorParam(atc1::ParamId::UnisonAnalog, 0); return; }
            if (res >= 20 && res < 25) {
                static constexpr float kVals[5] = { 0.0f, 0.25f, 0.50f, 0.75f, 1.0f };
                safe->processor_.uiSetUnisonBody(kVals[res - 20]);
                safe->refreshSnapshot();
                return;
            }
            if (res >= 30 && res < 35) {
                static constexpr float kVals[5] = { 0.0f, 0.25f, 0.50f, 0.75f, 1.0f };
                safe->processor_.uiSetUnisonVintage(kVals[res - 30]);
                safe->refreshSnapshot();
                return;
            }
            if (res == 41) {
                if (safe->processor_.midiCc().isLearning(uniId)) {
                    safe->processor_.midiCc().cancelLearn();
                    safe->refreshSnapshot(true);
                    return;
                }
                safe->processor_.midiCc().startLearn(uniId, safe.getComponent());
                safe->refreshSnapshot(true);
                return;
            }
            if (res == 42) {
                if (safe->processor_.midiCc().assignment(uniId) != -1) {
                    safe->processor_.midiCc().assignCc(uniId, -1);
                    safe->processor_.updateHostDisplay(
                        juce::AudioProcessor::ChangeDetails{}.withNonParameterStateChanged(true));
                    safe->refreshSnapshot(true);
                }
                return;
            }
            if (res == 40) {
                safe->openUnifiedMenu(uniId, safe->analogBtnRect_);
            }
        });
}

void Atc1Panel::openEditorMenuSlot(int slotIndex) {
    if (slotIndex < 0 || slotIndex >= static_cast<int>(editorDeck_.slots().size())) return;
    const auto& slot = editorDeck_.slots()[static_cast<size_t>(slotIndex)];
    const auto& sp = atc1::spec(slot.id);
    const int curVal = snap_.paramValue(slot.id);

    juce::PopupMenu menu;
    for (int v = sp.minVal; v <= sp.maxVal; ++v) {
        menu.addItem(v - sp.minVal + 1, atc1::formatOption(sp, v), true, v == curVal);
    }

    const auto id = slot.id;
    const int minV = sp.minVal;
    juce::Component::SafePointer<Atc1Panel> safe(this);
    menu.showMenuAsync(
        juce::PopupMenu::Options()
            .withTargetScreenArea(logicalToScreenRect(slot.pillBounds))
            .withDeletionCheck(*this),
        [safe, id, minV](int res) {
            if (safe == nullptr || res <= 0) return;
            safe->applyDiscreteEditorParam(id, minV + res - 1);
        });
}

void Atc1Panel::openBankMenu() {
    juce::PopupMenu menu;
    for (int b = 0; b < OpenAMAtc1Processor::kTotalBanks; ++b) {
        const int count = processor_.getBankPatchCount(b);
        const bool enabled = (b < OpenAMAtc1Processor::kFactoryBankCount) || (count > 0);
        const juce::String label = processor_.getBankName(b) + " (" + juce::String(count) + ")";
        menu.addItem(b + 1, label, enabled, snap_.activeBank == b);
    }
    juce::Component::SafePointer<Atc1Panel> safe(this);
    menu.showMenuAsync(
        juce::PopupMenu::Options()
            .withTargetScreenArea(logicalToScreenRect(bankBtnRect_))
            .withDeletionCheck(*this),
        [safe](int res) {
            if (safe == nullptr || res <= 0) return;
            safe->processor_.uiSelectBank(res - 1);
            safe->refreshSnapshot();
        });
}

void Atc1Panel::openPatchMenu(juce::Rectangle<float> logicalAnchor) {
    juce::PopupMenu root;
    for (int b = 0; b < OpenAMAtc1Processor::kTotalBanks; ++b) {
        const int count = processor_.getBankPatchCount(b);
        if (count <= 0) continue;
        juce::PopupMenu sub;
        for (int i = 0; i < count; ++i) {
            const int num = (b < OpenAMAtc1Processor::kFactoryBankCount) ? (b * 128 + i + 1) : (i + 1);
            const juce::String label = juce::String(num).paddedLeft('0', 3) + "  " + processor_.getPatchName(b, i);
            const int itemId = (b << 16) | (i + 1);
            sub.addItem(itemId, label, true, snap_.activeBank == b && snap_.activeSlot == i);
        }
        root.addSubMenu(processor_.getBankName(b), sub);
    }
    juce::Component::SafePointer<Atc1Panel> safe(this);
    root.showMenuAsync(
        juce::PopupMenu::Options()
            .withTargetScreenArea(logicalToScreenRect(logicalAnchor))
            .withDeletionCheck(*this),
        [safe](int res) {
            if (safe == nullptr || res <= 0) return;
            const int bank = res >> 16;
            const int slot = (res & 0xFFFF) - 1;
            safe->processor_.uiSelectProgram(bank, slot);
            safe->refreshSnapshot();
        });
}

void Atc1Panel::triggerImportDialog() {
    auto home = juce::File::getSpecialLocation(juce::File::userHomeDirectory);
    auto start = home.getChildFile("Downloads").isDirectory() ? home.getChildFile("Downloads") : home;
    auto* fc = new juce::FileChooser(
        kTrademarkFree ? "Import OpenAM-ATC1 Patches (.atc1, .syx, .mid, .zip)"
                       : "Import ATC-1 Patches (.atc1, .syx, .mid, .zip)",
        start,
                                     "*.atc1;*.syx;*.mid;*.zip", true, false, &pfio::window(*this));
    juce::Component::SafePointer<Atc1Panel> safe(this);
    fc->launchAsync(
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
            | juce::FileBrowserComponent::canSelectMultipleItems,
        [fc, safe](const juce::FileChooser& chooser) {
            const auto files = chooser.getResults();
            if (safe != nullptr && !files.isEmpty()) {
                juce::String summary;
                safe->processor_.importSysexOrMidiFiles(files, summary);
                safe->refreshSnapshot();
                pdlg::message(*safe, "IMPORT PATCHES", summary);
            }
            juce::MessageManager::callAsync([fc] { delete fc; });
        });
}

void Atc1Panel::openSaveExportMenu() {
    juce::PopupMenu menu;
    menu.addItem(1, "Save Native Preset (.atc1) to User Bank...");
    menu.addSeparator();
    menu.addItem(2, "Export Single Patch (.syx)...");
    menu.addItem(3, "Export Current Bank (128 patches, .syx)...");
    menu.addSeparator();
    menu.addItem(4, "Open Patches Folder");

    juce::Component::SafePointer<Atc1Panel> safe(this);
    menu.showMenuAsync(
        juce::PopupMenu::Options()
            .withTargetScreenArea(logicalToScreenRect(saveBtnRect_))
            .withDeletionCheck(*this),
        [safe](int res) {
            if (safe == nullptr || res <= 0) return;
            if (res == 1) { safe->triggerSaveNativeDialog(); return; }
            if (res == 2) { safe->triggerExportDialog(); return; }
            if (res == 3) { safe->triggerExportBankDialog(); return; }
            if (res == 4) { pfio::open(safe->processor_.getStorageFolder()); }
        });
}

void Atc1Panel::stopBrowserAudition() {
    ++auditionGen_;
    if (auditionActive_) {
        auditionActive_ = false;
        processor_.uiNoteOff(60);
    }
}

bool Atc1Panel::isPatchBrowserVisible() const noexcept {
    return patchBrowser_ != nullptr && patchBrowser_->isVisible();
}

bool Atc1Panel::isTextEntryActive() const noexcept {
    if (dynamic_cast<juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent()) != nullptr) {
        return true;
    }
    if (juce::ModalComponentManager::getInstance()->getNumModalComponents() > 0) {
        return true;
    }
    return isPatchBrowserVisible();
}

void Atc1Panel::triggerBrowserAutoAuditionForTesting() {
    stopBrowserAudition();
    const uint64_t gen = auditionGen_;
    auditionActive_ = true;
    processor_.uiNoteOn(60, 100);
    juce::Timer::callAfterDelay(260, [safe = juce::Component::SafePointer<Atc1Panel>(this), gen]() {
        if (safe == nullptr || safe->auditionGen_ != gen) return;
        safe->auditionActive_ = false;
        safe->processor_.uiNoteOff(60);
    });
}

void Atc1Panel::togglePatchBrowser() {
    setPatchBrowserVisible(!isPatchBrowserVisible());
}

void Atc1Panel::setPatchBrowserVisible(bool show) {
    if (!show && patchBrowser_ == nullptr) {
        return;
    }
    if (patchBrowser_ == nullptr) {
        suite::PatchBrowserComponent::Callbacks cb;
        cb.onLoadPatch = [this](const suite::PatchRecord& r) {
            processor_.loadPatchRecord(r);
            refreshSnapshot();
        };
        cb.onAutoAudition = [this]() { triggerBrowserAutoAuditionForTesting(); };
        cb.onStopAudition = [this]() { stopBrowserAudition(); };
        cb.onSavePatch = [this](const juce::String& name, const juce::String&) {
            processor_.saveCurrentToUserBank(name);
            if (patchBrowser_ != nullptr) patchBrowser_->reload();
            refreshSnapshot();
        };
        cb.onSavePatchAs = cb.onSavePatch;
        cb.onInitPatch = [this]() {
            processor_.uiInitPatch();
            refreshSnapshot();
        };
        cb.onMutatePatch = [this](float amt) {
            if (amt >= 0.99f) {
                processor_.uiRandomizePatch(juce::Time::getMillisecondCounter());
            } else {
                suite::PatchBankManager::mutateApvtsParameters(
                    processor_.apvts(), std::clamp(amt, 0.05f, 1.0f),
                    [this](const juce::String& id) { return processor_.midiCc().isLocked(id); },
                    [](const juce::String& id) { return id == "master_gain"; },
                    juce::Time::getMillisecondCounter());
            }
            refreshSnapshot();
        };
        cb.onImportFiles = [this]() { triggerImportDialog(); };
        cb.onExportSyx = [this]() { triggerExportDialog(); };
        cb.onRescan = [this]() {
            processor_.reloadUserBank();
            refreshSnapshot();
        };
        cb.onClose = [this]() {
            stopBrowserAudition();
            repaint();
        };

        patchBrowser_ = std::make_unique<suite::PatchBrowserComponent>(processor_.patchManager(), std::move(cb));
        suite::ToolbarTheme th;
        th.accent = sectionColour(atc1::SectionId::Orange);
        patchBrowser_->setTheme(th);
        patchBrowser_->setImportBankCtaText("Import (.atc1/.syx/.zip)",
                                            "Import native .atc1 presets, .syx/.mid SysEx dumps, or .zip archives");
        addChildComponent(*patchBrowser_);
    }
    if (!show) {
        stopBrowserAudition();
    }
    if (show) {
        processor_.rebuildPatchManagerBanks();
        patchBrowser_->reload();
        const float sy = std::max(0.1f, static_cast<float>(getHeight()) / logicalHeight());
        const int topPx = juce::roundToInt(kTopBarH * sy);
        patchBrowser_->setBounds(getLocalBounds().withTrimmedTop(topPx));
    }
    patchBrowser_->setVisible(show);
    if (show) {
        patchBrowser_->toFront(true);
        patchBrowser_->focusSearchBox();
    }
    repaint();
}

void Atc1Panel::triggerSaveNativeDialog() {
    const auto dir = processor_.getStorageFolder();
    dir.createDirectory();
    auto stem = juce::File::createLegalFileName(snap_.patchName.trim()).trimCharactersAtStart(" .").trimCharactersAtEnd(" .");
    if (stem.isEmpty()) stem = "User_Patch";
    const auto suggested = dir.getChildFile(stem.substring(0, 64) + ".atc1");

    auto* fc = new juce::FileChooser("Save Native OpenAM-ATC1 Preset (.atc1)", suggested,
                                     "*.atc1", true, false, &pfio::window(*this));
    juce::Component::SafePointer<Atc1Panel> safe(this);
    fc->launchAsync(
        juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
            | juce::FileBrowserComponent::warnAboutOverwriting,
        [fc, safe](const juce::FileChooser& chooser) {
            const auto out = chooser.getResult();
            if (safe != nullptr && out != juce::File{}) {
                const bool ok = safe->processor_.saveNativePresetFile(out, out.getFileNameWithoutExtension());
                safe->processor_.reloadUserBank();
                safe->refreshSnapshot();
                if (!ok) {
                    pdlg::message(*safe, "SAVE FAILED", "Could not write native preset file to selected location.");
                }
            }
            juce::MessageManager::callAsync([fc] { delete fc; });
        });
}

void Atc1Panel::triggerExportDialog() {
    const auto dir = processor_.getStorageFolder();
    dir.createDirectory();
    auto stem = juce::File::createLegalFileName(snap_.patchName.trim()).trimCharactersAtStart(" .").trimCharactersAtEnd(" .");
    if (stem.isEmpty()) stem = "ATC1_Patch";
    const auto suggested = dir.getChildFile(stem.substring(0, 64) + ".syx");

    auto* fc = new juce::FileChooser(
        kTrademarkFree ? "Export OpenAM-ATC1 Single Patch (.syx)"
                       : "Export Authentic ATC-1 Single Patch (.syx)",
        suggested,
                                     "*.syx", true, false, &pfio::window(*this));
    juce::Component::SafePointer<Atc1Panel> safe(this);
    fc->launchAsync(
        juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
            | juce::FileBrowserComponent::warnAboutOverwriting,
        [fc, safe](const juce::FileChooser& chooser) {
            const auto out = chooser.getResult();
            if (safe != nullptr && out != juce::File{}) {
                juce::String caveat;
                const bool ok = safe->processor_.exportCurrentPatchSysex(out, caveat);
                if (!ok) {
                    pdlg::message(*safe, "EXPORT FAILED", "Could not write SysEx file to selected location.");
                }
                if (ok && caveat.isNotEmpty()) {
                    pdlg::message(*safe, "EXPORTED .SYX (HARDWARE NOTE)", caveat);
                }
            }
            juce::MessageManager::callAsync([fc] { delete fc; });
        });
}

void Atc1Panel::triggerExportBankDialog() {
    const auto dir = processor_.getStorageFolder();
    dir.createDirectory();
    const int cartIdx = OpenAMAtc1Processor::cartridgeBankIndex(snap_.activeBank);
    juce::String bankFileName = "ATC1_Bank_" + juce::String(std::max(cartIdx, 0) + 1) + ".syx";
    if (snap_.activeBank == OpenAMAtc1Processor::kAlanBankIndex) {
        bankFileName = "Alan_M_ATC1_Bank_A.syx";
    }
    if (snap_.activeBank == OpenAMAtc1Processor::kUserBankIndex) {
        bankFileName = "ATC1_User_Bank.syx";
    }
    const auto suggested = dir.getChildFile(bankFileName);

    auto* fc = new juce::FileChooser(
        kTrademarkFree ? "Export OpenAM-ATC1 128-Patch Bank (.syx)"
                       : "Export Authentic ATC-1 128-Patch Bank (.syx)",
        suggested,
                                     "*.syx", true, false, &pfio::window(*this));
    juce::Component::SafePointer<Atc1Panel> safe(this);
    fc->launchAsync(
        juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
            | juce::FileBrowserComponent::warnAboutOverwriting,
        [fc, safe](const juce::FileChooser& chooser) {
            const auto out = chooser.getResult();
            if (safe != nullptr && out != juce::File{}) {
                juce::String caveat;
                const bool ok = safe->processor_.exportCurrentBankSysex(out, caveat);
                if (!ok) {
                    pdlg::message(*safe, "EXPORT FAILED", "Could not write Bank SysEx file to selected location.");
                }
                if (ok && caveat.isNotEmpty()) {
                    pdlg::message(*safe, "EXPORTED BANK .SYX (HARDWARE NOTE)", caveat);
                }
            }
            juce::MessageManager::callAsync([fc] { delete fc; });
        });
}

int Atc1Panel::hitTestKeybed(juce::Point<float> logicalPt, int& outVelocity) const {
    if (!keybedRect_.contains(logicalPt)) return -1;

    // Black-keys-first hit test with vertical Y-axis velocity response (44..127).
    for (const auto& k : blackKeys_) {
        if (k.rect.contains(logicalPt)) {
            const float yNorm = std::clamp((logicalPt.y - k.rect.getY()) / std::max(1.0f, k.rect.getHeight()), 0.0f, 1.0f);
            outVelocity = std::clamp(44 + juce::roundToInt(yNorm * 83.0f), 44, 127);
            return k.midiNote;
        }
    }
    for (const auto& k : whiteKeys_) {
        if (k.rect.contains(logicalPt)) {
            const float yNorm = std::clamp((logicalPt.y - k.rect.getY()) / std::max(1.0f, k.rect.getHeight()), 0.0f, 1.0f);
            outVelocity = std::clamp(44 + juce::roundToInt(yNorm * 83.0f), 44, 127);
            return k.midiNote;
        }
    }
    return -1;
}

juce::String Atc1Panel::tooltipForLogicalPoint(juce::Point<float> pt) const {
    auto fmtParam = [&](atc1::ParamId pid) {
        const auto& sp = atc1::spec(pid);
        return juce::String(sp.fullName) + ": " + juce::String(atc1::formatOption(sp, snap_.paramValue(pid)));
    };

    if (pt.y < kTopBarH) {
        if (bankBtnRect_.contains(pt)) return "Select Active Bank (" + formatTopBankLabel(snap_.activeBank) + ")";
        if (prevBtnRect_.contains(pt)) return "Previous Patch (hold to repeat)";
        if (patchBannerRect_.contains(pt)) return "Select Patch (" + snap_.patchName + ")";
        if (nextBtnRect_.contains(pt)) return "Next Patch (hold to repeat)";
        if (browseBtnRect_.contains(pt)) return "Open Patch & Bank Browser";
        if (importBtnRect_.contains(pt)) return "Import Patches & Banks (.atc1, .syx, .mid, .zip)";
        if (saveBtnRect_.contains(pt)) return "Save Native Preset (.atc1) or Export SysEx (.syx)";
        if (panicBtnRect_.contains(pt)) return "MIDI Panic (All Notes & Sound Off)";
        if (editorToggleRect_.contains(pt)) return expanded_ ? "Collapse Full Parameter Editor" : "Expand Full Parameter Editor";
        if (masterGainRect_.contains(pt)) return "Master Output: " + processor_.midiCc().formattedValueText("master_gain");
        if (meterRect_.contains(pt)) return "Stereo Output Peak Meter";
        return {};
    }

    if (ledBezelRect_.contains(pt)) return "3-Digit 7-Segment Parameter & Patch Display";
    if (encoderRect_.contains(pt)) {
        return snap_.selectedPad == atc1::PadExitBank
            ? juce::String("Data Encoder (Patch Play Mode: steps patches)")
            : fmtParam(snap_.activeEditParam);
    }
    if (hoveredPad_ >= 0) {
        if (hoveredPad_ == atc1::PadExitBank) return "Exit / Bank: Return to Patch Play Mode (hold + pad selects bank)";
        if (hoveredPad_ == atc1::PadSave) return "Save: Hold to arm patch write; Shift+Click toggles Compare / MIDI Channel";
        const int numSub = atc1::padSubPressCount(hoveredPad_);
        juce::StringArray parts;
        for (int sub = 0; sub < numSub; ++sub) {
            const auto pid = atc1::padToParam(hoveredPad_, sub);
            if (pid != atc1::ParamId::Count) parts.add(fmtParam(pid));
        }
        return numSub > 1 ? (parts.joinIntoString(" | ") + " (press to cycle)") : parts.joinIntoString(" | ");
    }

    if (medallionRect_.contains(pt)) return fmtParam(atc1::ParamId::CartridgeType) + " (click to cycle)";
    if (hoveredCart_ >= 0) return "Filter Cartridge " + juce::String(hoveredCart_ + 1) + ": " + atc1::cartridgeLongLabel(hoveredCart_);
    if (semModBarRect_.contains(pt)) return fmtParam(atc1::ParamId::SemFilterMode);
    if (accent303BarRect_.contains(pt)) return fmtParam(atc1::ParamId::Accent303);
    if (scopeRect_.contains(pt)) return "Post-Filter Waveform Oscilloscope";
    if (hoveredUnisonCtrl_ == 0) return fmtParam(atc1::ParamId::UnisonOn);
    if (hoveredUnisonCtrl_ == 1) return fmtParam(atc1::ParamId::UnisonPoly);
    if (hoveredUnisonCtrl_ == 2) return fmtParam(atc1::ParamId::UnisonAnalog) + " (right-click for Body & Vintage)";
    if (hoveredUnisonCtrl_ >= 3 && hoveredUnisonCtrl_ < 6) return fmtParam(kUnisonKnobParams[hoveredUnisonCtrl_ - 3]);

    if (pitchWheelRect_.contains(pt)) return "Pitch Bend Wheel (spring-return vertical drag)";
    if (modWheelRect_.contains(pt)) {
        return "Modulation Wheel (CC 1): " + juce::String(juce::roundToInt(wheelVisualMod_ * 100.0f)) + "% (double-click to reset)";
    }
    if (keybedRect_.contains(pt)) return "49-Key Velocity-Sensitive Keyboard (C2-C6)";

    if (!expanded_) return {};
    if (hoveredBankPatch_) return "Select Bank & Patch";
    if (hoveredEditorAction_ == 1) return "Initialize Patch";
    if (hoveredEditorAction_ == 2) return "Randomize Unlocked Parameters";
    if (hoveredEditorAction_ == 3) return "Transmit SysEx Patch Dump";
    if (hoveredEditorSlot_ >= 0 && hoveredEditorSlot_ < static_cast<int>(editorDeck_.slots().size())) {
        return fmtParam(editorDeck_.slots()[static_cast<size_t>(hoveredEditorSlot_)].id);
    }
    return {};
}

void Atc1Panel::mouseMove(const juce::MouseEvent& e) {
    const auto pt = toLogical(e.position);

    int nextPad = -1;
    for (int i = 0; i < atc1::kNumFrontPads; ++i) {
        if (pads_[static_cast<size_t>(i)].rect.contains(pt)) {
            nextPad = i;
            break;
        }
    }

    int nextCart = -1;
    for (int i = 0; i < 4; ++i) {
        if (cartSlotRects_[static_cast<size_t>(i)].contains(pt)) {
            nextCart = i;
            break;
        }
    }

    int nextUni = -1;
    if (unisonBtnRect_.contains(pt)) nextUni = 0;
    else if (polyBtnRect_.contains(pt)) nextUni = 1;
    else if (analogBtnRect_.contains(pt)) nextUni = 2;
    else {
        for (int k = 0; k < 3; ++k) {
            if (unisonKnobRects_[static_cast<size_t>(k)].contains(pt)) {
                nextUni = 3 + k;
                break;
            }
        }
    }

    const int nextSlot = expanded_ ? editorDeck_.hitTestSlot(pt) : -1;
    const int nextAct = expanded_ ? editorDeck_.hitTestAction(pt) : 0;
    const bool nextBp = expanded_ && editorDeck_.bankPatchPillBounds().contains(pt);

    if (nextPad != hoveredPad_ || nextCart != hoveredCart_ || nextUni != hoveredUnisonCtrl_
        || nextSlot != hoveredEditorSlot_ || nextAct != hoveredEditorAction_
        || nextBp != hoveredBankPatch_) {
        hoveredPad_ = nextPad;
        hoveredCart_ = nextCart;
        hoveredUnisonCtrl_ = nextUni;
        hoveredEditorSlot_ = nextSlot;
        hoveredEditorAction_ = nextAct;
        hoveredBankPatch_ = nextBp;
        repaint();
    }
    setTooltip(tooltipForLogicalPoint(pt));
}

void Atc1Panel::mouseExit(const juce::MouseEvent&) {
    setTooltip({});
    if (hoveredPad_ != -1 || hoveredCart_ != -1 || hoveredUnisonCtrl_ != -1
        || hoveredEditorSlot_ != -1 || hoveredEditorAction_ != 0 || hoveredBankPatch_) {
        hoveredPad_ = -1;
        hoveredCart_ = -1;
        hoveredUnisonCtrl_ = -1;
        hoveredEditorSlot_ = -1;
        hoveredEditorAction_ = 0;
        hoveredBankPatch_ = false;
        repaint();
    }
}

void Atc1Panel::mouseDown(const juce::MouseEvent& e) {
    const auto pt = toLogical(e.position);
    const bool menuTrig = isMenuTrigger(e);

    // Top bar EDITOR toggle explicitly ignores Right-click and Alt-click.
    if (editorToggleRect_.contains(pt)) {
        if (menuTrig) return;
        setExpanded(!expanded_, true);
        return;
    }

    // Master Output Gain knob (supports unified right/Alt menu + 1:1 drag).
    if (masterGainRect_.contains(pt)) {
        if (menuTrig) {
            openUnifiedMenu("master_gain", masterGainRect_);
            return;
        }
        dragMode_ = DragMode::MasterGain;
        dragStartY_ = pt.y;
        dragStartVal_ = snap_.masterGain;
        beginActiveParamGesture("master_gain");
        return;
    }

    // Top bar utility buttons (ignore right/Alt click).
    if (pt.y < kTopBarH) {
        if (menuTrig) return;
        if (bankBtnRect_.contains(pt)) { openBankMenu(); return; }
        if (patchBannerRect_.contains(pt)) { openPatchMenu(patchBannerRect_); return; }
        if (prevBtnRect_.contains(pt)) {
            repeatStepDir_ = -1;
            repeatTicks_ = 0;
            processor_.uiStepProgram(-1);
            refreshSnapshot();
            return;
        }
        if (nextBtnRect_.contains(pt)) {
            repeatStepDir_ = 1;
            repeatTicks_ = 0;
            processor_.uiStepProgram(1);
            refreshSnapshot();
            return;
        }
        if (browseBtnRect_.contains(pt)) { togglePatchBrowser(); return; }
        if (importBtnRect_.contains(pt)) { triggerImportDialog(); return; }
        if (saveBtnRect_.contains(pt)) { openSaveExportMenu(); return; }
        if (panicBtnRect_.contains(pt)) {
            releaseAllPerformanceInputs();
            processor_.uiPanic();
            refreshSnapshot();
            return;
        }
        return;
    }

    // Deck 1: Central Q-Knob encoder.
    if (encoderRect_.contains(pt)) {
        const auto& sp = atc1::spec(snap_.activeEditParam);
        if (menuTrig) {
            // The encoder edits no parameter in Patch Play Mode.
            if (snap_.selectedPad != atc1::PadExitBank) {
                openUnifiedMenu(sp.apvtsId, encoderRect_);
            }
            return;
        }
        dragMode_ = DragMode::Encoder;
        dragStartY_ = pt.y;
        dragStartAngle_ = encoderAngle_;
        ledBannerTicks_ = 0;
        ledBannerText_.clear();
        processor_.uiClearSaveArmed();
        if (snap_.selectedPad == atc1::PadExitBank) {
            dragStartVal_ = 0.0f;
            return;
        }
        dragStartVal_ = static_cast<float>(snap_.paramValue(snap_.activeEditParam));
        const bool hadCcOverride = processor_.midiCc().hasOverride(sp.apvtsId);
        beginActiveParamGesture(sp.apvtsId);
        if (hadCcOverride) {
            setActiveParamNorm(atc1::paramToNorm(sp, static_cast<int>(dragStartVal_)));
        }
        return;
    }

    // Deck 1: All 50 pastel membrane switches.
    for (int i = 0; i < atc1::kNumFrontPads; ++i) {
        if (!pads_[static_cast<size_t>(i)].rect.contains(pt)) continue;
        if (menuTrig) {
            const int numSub = atc1::padSubPressCount(i);
            std::vector<juce::String> ids;
            for (int sub = 0; sub < numSub; ++sub) {
                const auto pid = atc1::padToParam(i, sub);
                if (pid != atc1::ParamId::Count) {
                    ids.emplace_back(atc1::spec(pid).apvtsId);
                }
            }
            if (ids.size() == 1) {
                openUnifiedMenu(ids.front(), pads_[static_cast<size_t>(i)].rect);
            }
            if (ids.size() > 1) {
                endActiveParamGesture();
                dragMode_ = DragMode::None;
                dragEditorSlot_ = -1;
                processor_.midiCc().showMenu(std::move(ids), *this, logicalToScreenRect(pads_[static_cast<size_t>(i)].rect));
            }
            return;
        }
        pressedPad_ = i;
        ledBannerTicks_ = 0;
        ledBannerText_.clear();
        if (i == atc1::PadSave && e.mods.isShiftDown()) {
            processor_.uiToggleCompareOrMidiCh();
            refreshSnapshot();
            if (!deterministicSnapshot_) {
                const bool isMidiCh = (snap_.activeEditParam == atc1::ParamId::MidiChannel);
                ledBannerText_ = snap_.compareActive ? "CnP" : (isMidiCh ? "CHn" : "Edt");
                ledBannerTicks_ = isMidiCh ? -1 : 20;
                repaint();
            }
            return;
        }
        if (i == atc1::PadExitBank) {
            processor_.uiSetHoldExitBank(true);
            dragMode_ = DragMode::PadHoldExit;
        }
        if (i == atc1::PadSave) {
            processor_.uiSetHoldSave(true);
            dragMode_ = DragMode::PadHoldSave;
        }
        if (i == atc1::PadPressure) {
            processor_.uiSetHoldPressure(true);
        }
        if (i == atc1::PadGlide) {
            processor_.uiSetHoldGlide(true);
        }
        const bool wasHoldSave = snap_.holdSave;
        processor_.uiPressPad(i);
        refreshSnapshot();
        if (!deterministicSnapshot_) {
            if (wasHoldSave && i == atc1::PadWave12) {
                ledBannerText_ = "Snd";
                ledBannerTicks_ = 20;
                repaint();
                return;
            }
            if (i == atc1::PadInvert) {
                const int mask = (snap_.paramValue(atc1::ParamId::Env1Invert) != 0 ? 1 : 0)
                               | (snap_.paramValue(atc1::ParamId::Env3Invert) != 0 ? 2 : 0);
                ledBannerText_ = kInvertLed[mask];
                ledBannerTicks_ = -1;
                repaint();
            }
            if (i != atc1::PadInvert) {
                const char* banner = atc1::padSelectBannerLed3(i, snap_.selectedSubPress);
                if (banner != nullptr) {
                    ledBannerText_ = banner;
                    ledBannerTicks_ = -1; // Sticky until encoder turn or next pad press (manual p. 13).
                    repaint();
                }
            }
        }
        return;
    }

    // Deck 2: 1U Visual 4-Cartridge Switcher Bay.
    if (medallionRect_.contains(pt)) {
        if (menuTrig) {
            openUnifiedMenu(atc1::spec(atc1::ParamId::CartridgeType).apvtsId, medallionRect_);
            return;
        }
        applyDiscreteEditorParam(atc1::ParamId::CartridgeType,
                                 (snap_.paramValue(atc1::ParamId::CartridgeType) + 1) % 4);
        return;
    }
    for (int i = 0; i < 4; ++i) {
        if (!cartSlotRects_[static_cast<size_t>(i)].contains(pt)) continue;
        if (menuTrig) {
            openUnifiedMenu(atc1::spec(atc1::ParamId::CartridgeType).apvtsId, cartSlotRects_[static_cast<size_t>(i)]);
            return;
        }
        applyDiscreteEditorParam(atc1::ParamId::CartridgeType, i);
        return;
    }

    if (semModBarRect_.contains(pt)) {
        if (menuTrig) {
            openUnifiedMenu(atc1::spec(atc1::ParamId::SemFilterMode).apvtsId, semModBarRect_);
            return;
        }
        const auto segArea = semModBarRect_.withTrimmedLeft(48.0f).reduced(2.0f, 3.0f);
        if (segArea.contains(pt)) {
            const int seg = std::clamp(
                static_cast<int>(((pt.x - segArea.getX()) / std::max(1.0f, segArea.getWidth())) * 4.0f), 0, 3);
            applyDiscreteEditorParam(atc1::ParamId::SemFilterMode, seg);
        }
        return;
    }

    if (accent303BarRect_.contains(pt)) {
        if (menuTrig) {
            openUnifiedMenu(atc1::spec(atc1::ParamId::Accent303).apvtsId, accent303BarRect_);
            return;
        }
        dragMode_ = DragMode::Accent303Bar;
        dragStartX_ = pt.x;
        const float trackX = accent303BarRect_.getX() + kAccTrackOff;
        const float norm = std::clamp((pt.x - trackX) / kAccTrackW, 0.0f, 1.0f);
        const auto& sp = atc1::spec(atc1::ParamId::Accent303);
        const int target = atc1::clampParam(sp, static_cast<int>(std::lround(sp.minVal + norm * (sp.maxVal - sp.minVal))));
        beginActiveParamGesture(sp.apvtsId);
        setActiveParamNorm(norm);
        processor_.uiTransmitParamCc(atc1::ParamId::Accent303, target);
        refreshSnapshot();
        return;
    }

    // Deck 2: Front-Panel UNISON & POLY Hardware Controls.
    if (unisonBtnRect_.contains(pt)) {
        if (menuTrig) {
            openUnifiedMenu(atc1::spec(atc1::ParamId::UnisonOn).apvtsId, unisonBtnRect_);
            return;
        }
        applyDiscreteEditorParam(atc1::ParamId::UnisonOn,
                                 snap_.paramValue(atc1::ParamId::UnisonOn) == 0 ? 1 : 0);
        return;
    }
    if (polyBtnRect_.contains(pt)) {
        if (menuTrig) {
            openUnifiedMenu(atc1::spec(atc1::ParamId::UnisonPoly).apvtsId, polyBtnRect_);
            return;
        }
        applyDiscreteEditorParam(atc1::ParamId::UnisonPoly,
                                 snap_.paramValue(atc1::ParamId::UnisonPoly) == 0 ? 1 : 0);
        return;
    }
    if (analogBtnRect_.contains(pt)) {
        if (menuTrig) {
            openUnisonModelMenu();
            return;
        }
        // Cycle Analog 60% (1) -> Analog Full (2) -> Classic (0) -> Analog 60% (1).
        const int cur = snap_.paramValue(atc1::ParamId::UnisonAnalog);
        applyDiscreteEditorParam(atc1::ParamId::UnisonAnalog, (cur + 1) % 3);
        return;
    }
    for (int k = 0; k < 3; ++k) {
        const auto& r = unisonKnobRects_[static_cast<size_t>(k)];
        if (!r.contains(pt)) continue;
        const auto pid = kUnisonKnobParams[k];
        const auto& sp = atc1::spec(pid);
        if (menuTrig) {
            openUnifiedMenu(sp.apvtsId, r);
            return;
        }
        dragMode_ = DragMode::UnisonKnob;
        dragUnisonKnob_ = k;
        dragStartY_ = pt.y;
        dragStartVal_ = static_cast<float>(snap_.paramValue(pid));
        const bool hadCcOverride = processor_.midiCc().hasOverride(sp.apvtsId);
        beginActiveParamGesture(sp.apvtsId);
        if (hadCcOverride) {
            setActiveParamNorm(atc1::paramToNorm(sp, static_cast<int>(dragStartVal_)));
        }
        repaint();
        return;
    }

    // Deck 3: Spring-return Pitch Bend Wheel (relative vertical drag, never click-jump!).
    if (pitchWheelRect_.contains(pt)) {
        if (menuTrig) return;
        grabKeyboardFocus();
        dragMode_ = DragMode::PitchWheel;
        dragStartY_ = pt.y;
        dragStartVal_ = snap_.pitchBend;
        wheelVisualPitch_ = snap_.pitchBend;
        repaint();
        return;
    }

    // Deck 3: Latching Mod Wheel (relative vertical drag; seed from wheelVisualMod_ for scroll-then-drag continuity).
    if (modWheelRect_.contains(pt)) {
        if (menuTrig) return;
        grabKeyboardFocus();
        dragMode_ = DragMode::ModWheel;
        dragStartY_ = pt.y;
        dragStartVal_ = wheelVisualMod_;
        repaint();
        return;
    }

    // Deck 3: Playable 49-key synth-action keybed (ignore right/Alt click without stranding active note).
    if (keybedRect_.contains(pt)) {
        if (menuTrig) return;
        grabKeyboardFocus();
        int vel = 100;
        const int note = hitTestKeybed(pt, vel);
        if (note < 0) return;
        if (activeMouseKey_ >= 0 && activeMouseKey_ != note) {
            processor_.uiNoteOff(activeMouseKey_);
        }
        activeMouseKey_ = note;
        dragMode_ = DragMode::Keybed;
        processor_.uiNoteOn(note, vel);
        repaint();
        return;
    }

    // Deck 4: Collapsible Full Parameter Editor.
    if (!expanded_) return;

    if (editorDeck_.bankPatchPillBounds().contains(pt)) {
        if (menuTrig) return;
        openPatchMenu(editorDeck_.bankPatchPillBounds());
        return;
    }

    const int actId = editorDeck_.hitTestAction(pt);
    if (actId != 0) {
        if (menuTrig) return;
        if (actId == 1) processor_.uiInitPatch();
        if (actId == 2) {
            static uint32_t randSeed = 0xA7C10001u;
            randSeed = randSeed * 1664525u + 1013904223u;
            processor_.uiRandomizePatch(randSeed);
        }
        if (actId == 3) {
            processor_.uiSendBankSysex();
            if (!deterministicSnapshot_) {
                ledBannerText_ = "Snd";
                ledBannerTicks_ = 20;
            }
        }
        refreshSnapshot();
        return;
    }

    const int slotIdx = editorDeck_.hitTestSlot(pt);
    if (slotIdx < 0) return;

    const auto& slot = editorDeck_.slots()[static_cast<size_t>(slotIdx)];
    const auto& sp = atc1::spec(slot.id);

    if (menuTrig) {
        openUnifiedMenu(sp.apvtsId, slot.bounds);
        return;
    }

    if (sp.kind == atc1::ControlKind::Toggle) {
        const int cur = snap_.paramValue(slot.id);
        applyDiscreteEditorParam(slot.id, cur == 0 ? 1 : 0);
        return;
    }

    if (sp.kind == atc1::ControlKind::Segmented) {
        const int seg = editorDeck_.hitTestSegment(slotIdx, pt);
        if (seg >= 0) {
            applyDiscreteEditorParam(slot.id, sp.minVal + seg);
        }
        return;
    }

    if (sp.kind == atc1::ControlKind::Menu) {
        openEditorMenuSlot(slotIdx);
        return;
    }

    // ControlKind::Knob -> seed dragStartVal_ from effective value (MidiCcMapping aware), clear override, start 1:1 gesture!
    dragMode_ = DragMode::EditorKnob;
    dragEditorSlot_ = slotIdx;
    dragStartY_ = pt.y;
    dragStartVal_ = static_cast<float>(snap_.paramValue(slot.id));
    const bool hadCcOverride = processor_.midiCc().hasOverride(sp.apvtsId);
    beginActiveParamGesture(sp.apvtsId);
    if (hadCcOverride) {
        setActiveParamNorm(atc1::paramToNorm(sp, static_cast<int>(dragStartVal_)));
    }
    repaint();
}

void Atc1Panel::mouseDrag(const juce::MouseEvent& e) {
    if (isMenuTrigger(e)) return;
    if (dragMode_ == DragMode::None) return;
    const auto pt = toLogical(e.position);
    const bool fine = e.mods.isShiftDown();

    if (dragMode_ == DragMode::EditorKnob) {
        if (dragEditorSlot_ < 0 || dragEditorSlot_ >= static_cast<int>(editorDeck_.slots().size())) return;
        const auto& slot = editorDeck_.slots()[static_cast<size_t>(dragEditorSlot_)];
        const auto& sp = atc1::spec(slot.id);
        const float span = static_cast<float>(std::max(1, sp.maxVal - sp.minVal));
        const float pxPerFull = fine ? 520.0f : 155.0f;
        const float deltaVal = ((dragStartY_ - pt.y) / pxPerFull) * span;
        const int target = atc1::clampParam(sp, juce::roundToInt(dragStartVal_ + deltaVal));
        const int prev = snap_.paramValue(slot.id);
        setActiveParamNorm(atc1::paramToNorm(sp, target));
        if (target != prev) processor_.uiTransmitParamCc(slot.id, target);
        refreshSnapshot();
        return;
    }

    if (dragMode_ == DragMode::Encoder) {
        ledBannerTicks_ = 0;
        ledBannerText_.clear();
        processor_.uiClearSaveArmed();
        const float dy = dragStartY_ - pt.y;
        encoderAngle_ = dragStartAngle_ + dy * 0.03f;
        if (snap_.selectedPad == atc1::PadExitBank) {
            const int step = juce::roundToInt(dy / 20.0f);
            const int prevStep = juce::roundToInt(dragStartVal_);
            if (step != prevStep) {
                dragStartVal_ = static_cast<float>(step);
                processor_.uiStepEncoder(step - prevStep);
                refreshSnapshot();
            }
            return;
        }
        const auto& sp = atc1::spec(snap_.activeEditParam);
        const float span = static_cast<float>(std::max(1, sp.maxVal - sp.minVal));
        const float pxPerFull = fine ? 520.0f : 160.0f;
        const int target = atc1::clampParam(sp, juce::roundToInt(dragStartVal_ + (dy / pxPerFull) * span));
        const int prev = snap_.paramValue(snap_.activeEditParam);
        setActiveParamNorm(atc1::paramToNorm(sp, target));
        if (target != prev) processor_.uiTransmitParamCc(snap_.activeEditParam, target);
        refreshSnapshot();
        return;
    }

    if (dragMode_ == DragMode::MasterGain) {
        const float pxPerFull = fine ? 480.0f : 140.0f;
        const float next = std::clamp(dragStartVal_ + ((dragStartY_ - pt.y) / pxPerFull) * 1.5f, 0.0f, 1.5f);
        setActiveParamNorm(next / 1.5f);
        refreshSnapshot();
        return;
    }

    if (dragMode_ == DragMode::UnisonKnob) {
        if (dragUnisonKnob_ < 0 || dragUnisonKnob_ >= 3) return;
        const auto pid = kUnisonKnobParams[dragUnisonKnob_];
        const auto& sp = atc1::spec(pid);
        const float span = static_cast<float>(std::max(1, sp.maxVal - sp.minVal));
        const float pxPerFull = fine ? 520.0f : 155.0f;
        const float deltaVal = ((dragStartY_ - pt.y) / pxPerFull) * span;
        const int target = atc1::clampParam(sp, juce::roundToInt(dragStartVal_ + deltaVal));
        const int prev = snap_.paramValue(pid);
        setActiveParamNorm(atc1::paramToNorm(sp, target));
        if (target != prev) processor_.uiTransmitParamCc(pid, target);
        refreshSnapshot();
        return;
    }

    if (dragMode_ == DragMode::Accent303Bar) {
        const float trackX = accent303BarRect_.getX() + kAccTrackOff;
        const float norm = std::clamp((pt.x - trackX) / kAccTrackW, 0.0f, 1.0f);
        const auto& sp = atc1::spec(atc1::ParamId::Accent303);
        const int prev = snap_.paramValue(atc1::ParamId::Accent303);
        const int target = atc1::clampParam(sp, static_cast<int>(std::lround(sp.minVal + norm * (sp.maxVal - sp.minVal))));
        setActiveParamNorm(norm);
        if (target != prev) processor_.uiTransmitParamCc(atc1::ParamId::Accent303, target);
        refreshSnapshot();
        return;
    }

    if (dragMode_ == DragMode::PitchWheel) {
        const float pxPerHalf = fine ? 240.0f : 72.0f;
        const float val = std::clamp(dragStartVal_ + (dragStartY_ - pt.y) / pxPerHalf, -1.0f, 1.0f);
        wheelVisualPitch_ = val;
        processor_.uiSetPitchBend(val);
        repaint();
        return;
    }

    if (dragMode_ == DragMode::ModWheel) {
        const float pxPerFull = fine ? 340.0f : 115.0f;
        const float val = std::clamp(dragStartVal_ + (dragStartY_ - pt.y) / pxPerFull, 0.0f, 1.0f);
        wheelVisualMod_ = val;
        processor_.uiSetModWheel(val);
        repaint();
        return;
    }

    if (dragMode_ == DragMode::Keybed) {
        int vel = 100;
        const int note = hitTestKeybed(pt, vel);
        // Clean off-keybed glissando release BEFORE mouseUp (fixes sibling off-keybed bug).
        if (note < 0) {
            if (activeMouseKey_ >= 0) {
                processor_.uiNoteOff(activeMouseKey_);
                activeMouseKey_ = -1;
                repaint();
            }
            return;
        }
        if (note != activeMouseKey_) {
            const int prevKey = activeMouseKey_;
            activeMouseKey_ = note;
            processor_.uiNoteOn(note, vel);
            if (prevKey >= 0) {
                processor_.uiNoteOff(prevKey);
            }
            repaint();
        }
    }
}

void Atc1Panel::mouseUp(const juce::MouseEvent& e) {
    // Releasing secondary/right-click must not cancel an active left-button drag.
    if (dragMode_ != DragMode::None && e.mods.isRightButtonDown() && !e.mods.isLeftButtonDown()) {
        return;
    }

    repeatStepDir_ = 0;
    repeatTicks_ = 0;

    if (pressedPad_ >= 0) {
        if (pressedPad_ == atc1::PadExitBank) {
            processor_.uiSetHoldExitBank(false);
        }
        if (pressedPad_ == atc1::PadSave) {
            processor_.uiSetHoldSave(false);
        }
        if (pressedPad_ == atc1::PadPressure) {
            processor_.uiSetHoldPressure(false);
        }
        if (pressedPad_ == atc1::PadGlide) {
            processor_.uiSetHoldGlide(false);
        }
        pressedPad_ = -1;
    }

    if (dragMode_ == DragMode::PitchWheel) {
        // Spring-return Pitch Bend snaps cleanly to exact center 8192 (0.0f).
        wheelVisualPitch_ = 0.0f;
        processor_.uiSetPitchWheel14(8192);
    }

    if (dragMode_ == DragMode::Keybed && activeMouseKey_ >= 0) {
        processor_.uiNoteOff(activeMouseKey_);
        activeMouseKey_ = -1;
    }

    endActiveParamGesture();
    dragMode_ = DragMode::None;
    dragEditorSlot_ = -1;
    dragUnisonKnob_ = -1;
    repaint();
}

void Atc1Panel::mouseDoubleClick(const juce::MouseEvent& e) {
    if (isMenuTrigger(e)) return;
    const auto pt = toLogical(e.position);

    // Clear drag state first so post-double-click drag jitter never snaps the value back.
    endActiveParamGesture();
    dragMode_ = DragMode::None;
    dragEditorSlot_ = -1;
    dragUnisonKnob_ = -1;

    if (pitchWheelRect_.contains(pt)) {
        wheelVisualPitch_ = 0.0f;
        processor_.uiSetPitchWheel14(8192);
        repaint();
        return;
    }

    if (modWheelRect_.contains(pt)) {
        wheelVisualMod_ = 0.0f;
        processor_.uiSetModWheelCc1(0);
        repaint();
        return;
    }

    if (masterGainRect_.contains(pt)) {
        applyMasterGainDiscrete(0.90f);
        return;
    }

    if (encoderRect_.contains(pt) && snap_.selectedPad != atc1::PadExitBank) {
        const auto& sp = atc1::spec(snap_.activeEditParam);
        applyDiscreteEditorParam(snap_.activeEditParam, sp.defaultVal);
        return;
    }

    if (accent303BarRect_.contains(pt)) {
        applyDiscreteEditorParam(atc1::ParamId::Accent303, 0);
        return;
    }

    for (int k = 0; k < 3; ++k) {
        if (unisonKnobRects_[static_cast<size_t>(k)].contains(pt)) {
            const auto pid = kUnisonKnobParams[k];
            applyDiscreteEditorParam(pid, atc1::spec(pid).defaultVal);
            return;
        }
    }

    if (!expanded_) return;
    const int slotIdx = editorDeck_.hitTestSlot(pt);
    if (slotIdx < 0) return;
    const auto& slot = editorDeck_.slots()[static_cast<size_t>(slotIdx)];
    const auto& sp = atc1::spec(slot.id);
    if (sp.kind == atc1::ControlKind::Knob) {
        applyDiscreteEditorParam(slot.id, sp.defaultVal);
    }
}

void Atc1Panel::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) {
    if (std::abs(wheel.deltaY) < 1e-4f) return;
    const auto pt = toLogical(e.position);
    const int dir = wheel.deltaY > 0.0f ? 1 : -1;
    const bool fine = e.mods.isShiftDown();

    // Spring-return Pitch Bend Wheel explicitly ignores scroll wheel (never latches!).
    if (pitchWheelRect_.contains(pt)) {
        return;
    }

    // Latching Mod Wheel steps cleanly on scroll wheel (+/-0.05, Shift +/-0.01).
    if (modWheelRect_.contains(pt)) {
        const float step = fine ? 0.01f : 0.05f;
        const float cur = std::clamp(wheelVisualMod_, 0.0f, 1.0f);
        const float next = std::clamp(cur + static_cast<float>(dir) * step, 0.0f, 1.0f);
        wheelVisualMod_ = next;
        processor_.uiSetModWheel(next);
        repaint();
        return;
    }

    // Patch banner wheel-to-step.
    if (patchBannerRect_.contains(pt)) {
        processor_.uiStepProgram(-dir);
        refreshSnapshot();
        return;
    }

    // Master Output Gain wheel.
    if (masterGainRect_.contains(pt)) {
        const float step = fine ? 0.01f : 0.05f;
        applyMasterGainDiscrete(snap_.masterGain + static_cast<float>(dir) * step);
        return;
    }

    // Single-mouse Hold EXIT/BANK + scroll wheel jumps +/-128 banks like hardware.
    if (dragMode_ == DragMode::PadHoldExit) {
        encoderAngle_ += static_cast<float>(dir) * 0.22f;
        processor_.uiStepEncoder(dir);
        refreshSnapshot();
        return;
    }

    // Central Q-Knob encoder wheel.
    if (encoderRect_.contains(pt)) {
        ledBannerTicks_ = 0;
        ledBannerText_.clear();
        processor_.uiClearSaveArmed();
        encoderAngle_ += static_cast<float>(dir) * 0.22f;
        if (snap_.selectedPad == atc1::PadExitBank || snap_.holdExitBank) {
            processor_.uiStepEncoder(dir);
            refreshSnapshot();
            return;
        }
        const auto& sp = atc1::spec(snap_.activeEditParam);
        const int step = fine ? 1 : std::max(1, (sp.maxVal - sp.minVal) / 32);
        applyDiscreteEditorParam(snap_.activeEditParam, snap_.paramValue(snap_.activeEditParam) + dir * step);
        return;
    }

    // 303 Accent bar wheel.
    if (accent303BarRect_.contains(pt)) {
        const int step = fine ? 1 : 4;
        applyDiscreteEditorParam(atc1::ParamId::Accent303, snap_.paramValue(atc1::ParamId::Accent303) + dir * step);
        return;
    }

    // Front-panel UNISON knobs wheel.
    for (int k = 0; k < 3; ++k) {
        if (unisonKnobRects_[static_cast<size_t>(k)].contains(pt)) {
            const auto pid = kUnisonKnobParams[k];
            const auto& sp = atc1::spec(pid);
            const int span = sp.maxVal - sp.minVal;
            const int step = (!fine && span > 32) ? std::max(1, span / 32) : 1;
            applyDiscreteEditorParam(pid, snap_.paramValue(pid) + dir * step);
            return;
        }
    }

    // Full Editor slot wheel (boundary no-op handled by applyDiscreteEditorParam).
    if (!expanded_) return;
    if (editorDeck_.bankPatchPillBounds().contains(pt)) {
        processor_.uiStepProgram(-dir);
        refreshSnapshot();
        return;
    }
    const int slotIdx = editorDeck_.hitTestSlot(pt);
    if (slotIdx < 0) return;
    const auto& slot = editorDeck_.slots()[static_cast<size_t>(slotIdx)];
    const auto& sp = atc1::spec(slot.id);
    const int cur = snap_.paramValue(slot.id);
    const int span = sp.maxVal - sp.minVal;
    const int step = (sp.kind == atc1::ControlKind::Knob && !fine && span > 32) ? std::max(1, span / 32) : 1;
    applyDiscreteEditorParam(slot.id, cur + dir * step);
}

void Atc1Panel::syncQwertyKeys(const std::function<bool(int)>& isKeyDown, juce::ModifierKeys mods) {
    const bool blockNewNotes = mods.isCommandDown() || mods.isCtrlDown() || mods.isAltDown();
    bool changed = false;

    for (size_t i = 0; i < kQwertyCount; ++i) {
        const auto& entry = kQwertyMap[i];
        const bool down = isKeyDown(entry.keyCode);

        // Always process noteOff transitions even when Cmd/Ctrl/Alt is held (prevents stuck notes!).
        if (qwertyHeld_[i] && !down) {
            qwertyHeld_[i] = false;
            processor_.uiNoteOff(entry.midiNote);
            changed = true;
            continue;
        }

        if (!qwertyHeld_[i] && down && !blockNewNotes) {
            qwertyHeld_[i] = true;
            processor_.uiNoteOn(entry.midiNote, 108);
            changed = true;
        }
    }

    if (changed) {
        repaint();
    }
}

void Atc1Panel::releaseAllPerformanceInputs() {
    stopBrowserAudition();
    for (size_t i = 0; i < kQwertyCount; ++i) {
        if (qwertyHeld_[i]) {
            qwertyHeld_[i] = false;
            processor_.uiNoteOff(kQwertyMap[i].midiNote);
        }
    }

    if (activeMouseKey_ >= 0) {
        processor_.uiNoteOff(activeMouseKey_);
        activeMouseKey_ = -1;
    }

    if (dragMode_ == DragMode::PitchWheel || wheelVisualPitch_ != 0.0f) {
        wheelVisualPitch_ = 0.0f;
        processor_.uiSetPitchWheel14(8192);
        if (dragMode_ == DragMode::PitchWheel) {
            dragMode_ = DragMode::None;
        }
    }

    if (dragMode_ == DragMode::PadHoldExit) {
        processor_.uiSetHoldExitBank(false);
        dragMode_ = DragMode::None;
    }

    if (dragMode_ == DragMode::PadHoldSave) {
        processor_.uiSetHoldSave(false);
        dragMode_ = DragMode::None;
    }
    processor_.uiSetHoldPressure(false);
    processor_.uiSetHoldGlide(false);

    repeatStepDir_ = 0;
    repeatTicks_ = 0;
    pressedPad_ = -1;
}

void Atc1Panel::focusLost(FocusChangeType) {
    releaseAllPerformanceInputs();
    endActiveParamGesture();
    dragMode_ = DragMode::None;
    dragEditorSlot_ = -1;
    dragUnisonKnob_ = -1;
    repaint();
}

bool Atc1Panel::keyPressed(const juce::KeyPress& key) {
    if (key == juce::KeyPress::escapeKey) {
        if (isPatchBrowserVisible()) {
            if (patchBrowser_ != nullptr && patchBrowser_->searchText().isNotEmpty()) {
                patchBrowser_->setSearchText({});
                return true;
            }
            setPatchBrowserVisible(false);
            return true;
        }
        if (processor_.midiCc().isLearning()) {
            processor_.midiCc().cancelLearn();
            refreshSnapshot(true);
            return true;
        }
        releaseAllPerformanceInputs();
        processor_.uiPanic();
        repaint();
        return true;
    }
    if (isTextEntryActive()) {
        syncQwertyKeys([](int) { return false; }, key.getModifiers());
        return false;
    }
    syncQwertyKeys(
        [](int code) { return juce::KeyPress::isKeyCurrentlyDown(code); },
        key.getModifiers());
    return false;
}

bool Atc1Panel::keyStateChanged(bool) {
    if (isTextEntryActive()) {
        syncQwertyKeys([](int) { return false; }, juce::ModifierKeys::getCurrentModifiers());
        return false;
    }
    syncQwertyKeys(
        [](int code) { return juce::KeyPress::isKeyCurrentlyDown(code); },
        juce::ModifierKeys::getCurrentModifiers());
    return false;
}

} // namespace atc1ui
