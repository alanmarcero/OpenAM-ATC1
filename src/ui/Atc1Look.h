/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-ATC1) */
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "Atc1Params.h"

#include <string>

namespace atc1ui {

#if defined(OPENAM_ATC1_TRADEMARK_FREE) && (OPENAM_ATC1_TRADEMARK_FREE != 0)
inline constexpr bool kTrademarkFree = true;
#endif
#if !defined(OPENAM_ATC1_TRADEMARK_FREE) || (OPENAM_ATC1_TRADEMARK_FREE == 0)
inline constexpr bool kTrademarkFree = false;
#endif

// Render palette measured from Black Classic Studio Electronics ATC-1 reference photos.
inline constexpr uint32_t kColChassis      = 0xff17191e;
inline constexpr uint32_t kColChassisHi    = 0xff22252d;
inline constexpr uint32_t kColChassisLo    = 0xff101216;
inline constexpr uint32_t kColRackEar      = 0xff121419;
inline constexpr uint32_t kColSeamDark     = 0xff08090c;
inline constexpr uint32_t kColSeamLight    = 0xff2b303a;
inline constexpr uint32_t kColHairline     = 0xffe2e6ec;
inline constexpr uint32_t kColInkLight     = 0xffe8ecf2;
inline constexpr uint32_t kColInkDim       = 0xff9aa3b2;
inline constexpr uint32_t kColInkDark      = 0xff14161a;
inline constexpr uint32_t kColWordmarkBlue = 0xff3898dc;
inline constexpr uint32_t kColLedLit       = 0xffff2834;
inline constexpr uint32_t kColLedCore      = 0xffff9ea4;
inline constexpr uint32_t kColLedUnlit     = 0xff280c0e;
inline constexpr uint32_t kColFeltCrimson  = 0xff5b1218;
inline constexpr uint32_t kColPillBg       = 0xff0c0e12;

juce::Colour sectionColour(atc1::SectionId sec);
juce::Colour cartridgeAccent(int cartIndex);

// Embedded SIL OFL font getters (cached once from BinaryData).
juce::Font fontHeader(float px);
juce::Font fontPad(float px);
juce::Font fontSemi(float px);
juce::Font fontMono(float px);

// Brand strings honoring optional -DOPENAM_ATC1_TRADEMARK_FREE=ON switch.
const char* brandLeftText();
const char* brandRightText();
const char* brandSubtitleText();
const char* selectorMedallionTop();
const char* selectorMedallionBottom();
const char* cartridgeBadgeTitle(int cartIndex);
const char* cartridgeBadgeSub(int cartIndex);

// Deterministic fixed-seed anodized dark powder-coat texture tile.
juce::Image makeAnodizedGrainTile(int sizePx, int64_t seed = 0x5E0A7C1LL);

// Studio-lit hardware drawing primitives (single top-left light source).
void drawRackSlot(juce::Graphics& g, juce::Rectangle<float> bounds);
void drawRackScrew(juce::Graphics& g, float cx, float cy, float radius, float angleRad);
void drawJewelLed(juce::Graphics& g, float cx, float cy, float radius, bool lit,
                  juce::Colour litColour = juce::Colour(kColLedLit));

void drawSevenSegDisplay(juce::Graphics& g, juce::Rectangle<float> bezel,
                         const std::string& text3,
                         bool editDot0, bool editDot1, bool midiDot);

void drawSeEncoder(juce::Graphics& g, float cx, float cy, float skirtR, float capR,
                   float angleRad, bool showCapMark, bool pressed);

void drawEditorKnob(juce::Graphics& g, float cx, float cy, float radius,
                    float norm01, bool bipolar, juce::Colour accent,
                    bool dimmed, bool hovered);

void drawMembranePad(juce::Graphics& g, juce::Rectangle<float> rect,
                     juce::Colour fill, const juce::String& label,
                     bool selected, bool activeLed, bool pressed, bool hovered);

void drawWaveformIcon(juce::Graphics& g, juce::Rectangle<float> bounds, int waveType, juce::Colour ink);

void drawCartridgeUnit(juce::Graphics& g, juce::Rectangle<float> slotRect,
                       int cartIndex, bool active, bool hovered);

void drawAtcWheel(juce::Graphics& g, juce::Rectangle<float> bayRect,
                  float valueNorm, bool bipolar, bool dragging, const juce::String& title);

// Cohesive dark anodized LookAndFeel for PopupMenus and AlertWindows.
class Atc1PopupLook final : public juce::LookAndFeel_V4 {
public:
    Atc1PopupLook();
    juce::Font getPopupMenuFont() override;
    void drawPopupMenuBackground(juce::Graphics& g, int width, int height) override;
};

} // namespace atc1ui
