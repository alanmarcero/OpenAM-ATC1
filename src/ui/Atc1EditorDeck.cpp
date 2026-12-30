/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-ATC1) */
#include "Atc1EditorDeck.h"

#include <algorithm>
#include <cmath>

namespace atc1ui {

namespace {

bool isSlotDimmed(const atc1::ParamSpec& s, const OpenAMAtc1Processor::UiSnapshot& snap) {
    const int cart = snap.paramValue(atc1::ParamId::CartridgeType);
    const uint8_t bit = static_cast<uint8_t>(1u << std::clamp(cart, 0, 3));
    if ((s.cartridgeMask & bit) == 0) return true;
    if (s.id == atc1::ParamId::Lfo2Rate && snap.paramValue(atc1::ParamId::Lfo2ClockSync) > 0) {
        return true;
    }
    return false;
}

juce::String segmentLabelFor(atc1::ParamId id, int segIdx) {
    const auto& s = atc1::spec(id);
    return juce::String(atc1::formatValue(s, s.minVal + segIdx));
}

} // namespace

Atc1EditorDeck::Atc1EditorDeck() {
    buildLayout();
}

juce::String Atc1EditorDeck::bankPatchReadoutText(int activeBank, int activeSlot) {
    const int clampedBank = std::clamp(activeBank, 0, OpenAMAtc1Processor::kTotalBanks - 1);
    if (clampedBank < OpenAMAtc1Processor::kFactoryBankCount) {
        const int clampedSlot = std::clamp(activeSlot, 0, static_cast<int>(atc1::kBankPatchCount) - 1);
        const int num = clampedBank * static_cast<int>(atc1::kBankPatchCount) + clampedSlot + 1;
        const int cartIdx = OpenAMAtc1Processor::cartridgeBankIndex(clampedBank);
        const char* tag = (cartIdx >= 0)
            ? atc1::cartridgeShortLabel(cartIdx)
            : "ALAN";
        return "B" + juce::String(clampedBank + 1) + ":" + juce::String(num).paddedLeft('0', 3)
             + " " + juce::String(tag);
    }
    const int clampedSlot = std::max(0, activeSlot);
    return "USR:" + juce::String(clampedSlot + 1).paddedLeft('0', 3);
}

void Atc1EditorDeck::addKnobSlot(atc1::ParamId id, juce::Rectangle<float> r) {
    EditorSlot slot;
    slot.id = id;
    slot.bounds = r;
    const float knobY = r.getY() + 14.0f;
    const float knobH = std::max(28.0f, r.getHeight() - 33.0f);
    slot.knobBounds = juce::Rectangle<float>(r.getX() + 2.0f, knobY, r.getWidth() - 4.0f, knobH);
    slot.pillBounds = juce::Rectangle<float>(r.getX() + 2.0f, r.getBottom() - 17.0f, r.getWidth() - 4.0f, 15.0f);
    slots_.push_back(slot);
}

void Atc1EditorDeck::addToggleSlot(atc1::ParamId id, juce::Rectangle<float> r) {
    EditorSlot slot;
    slot.id = id;
    slot.bounds = r;
    slot.pillBounds = r.reduced(2.0f, 2.0f);
    slots_.push_back(slot);
}

void Atc1EditorDeck::addMenuSlot(atc1::ParamId id, juce::Rectangle<float> r) {
    EditorSlot slot;
    slot.id = id;
    slot.bounds = r;
    slot.pillBounds = juce::Rectangle<float>(r.getX() + 2.0f, r.getY() + 15.0f,
                                             r.getWidth() - 4.0f, std::min(28.0f, r.getHeight() - 18.0f));
    slots_.push_back(slot);
}

void Atc1EditorDeck::addSegmentedSlot(atc1::ParamId id, juce::Rectangle<float> r, int segCount) {
    EditorSlot slot;
    slot.id = id;
    slot.bounds = r;
    slot.segmentCount = std::max(2, segCount);
    slot.pillBounds = juce::Rectangle<float>(r.getX() + 2.0f, r.getY() + 13.0f,
                                             r.getWidth() - 4.0f, std::max(18.0f, r.getHeight() - 15.0f));
    slots_.push_back(slot);
}

void Atc1EditorDeck::buildLayout() {
    cards_.clear();
    slots_.clear();
    actions_.clear();

    headerBounds_ = juce::Rectangle<float>(28.0f, kDeckTopY + 5.0f, 1384.0f, 26.0f);
    inspectStripBounds_ = juce::Rectangle<float>(448.0f, kDeckTopY + 6.0f, 964.0f, 24.0f);

    constexpr float kRow1Y = kDeckTopY + 37.0f;
    constexpr float kRow1H = 224.0f;
    constexpr float kRow2Y = kRow1Y + kRow1H + 8.0f;
    constexpr float kRow2H = 222.0f;
    constexpr float kGap = 8.0f;
    constexpr float kCardHead = 23.0f;

    auto pushCard = [&](const juce::String& title, atc1::SectionId sec, float x, float y, float w, float h) {
        const juce::Rectangle<float> b(x, y, w, h);
        cards_.push_back({ title, sec, b });
        return b.withTrimmedTop(kCardHead).reduced(6.0f, 5.0f);
    };

    auto rowSlots = [](juce::Rectangle<float> row, int count, float gapPx) {
        std::vector<juce::Rectangle<float>> out;
        const float w = (row.getWidth() - gapPx * static_cast<float>(count - 1)) / static_cast<float>(count);
        for (int i = 0; i < count; ++i) {
            out.emplace_back(row.getX() + static_cast<float>(i) * (w + gapPx), row.getY(), w, row.getHeight());
        }
        return out;
    };

    // =========================================================================
    // ROW 1: VCO 1 | VCO 2 | MIXER & X-MOD | CARTRIDGE & VCF | UNISON & POLY | GLOBAL & SYSEX
    // =========================================================================
    constexpr float kGap1 = 6.0f;
    float cx = 28.0f;

    // Card 1: VCO 1 (5 params) - aligns horizontally with VCO 2 wave pads!
    {
        const auto body = pushCard("VCO 1", atc1::SectionId::Orange, cx, kRow1Y, 184.0f, kRow1H);
        const auto top = body.withHeight(94.0f);
        const auto mid = juce::Rectangle<float>(body.getX(), top.getBottom() + 5.0f, body.getWidth(), 42.0f);
        const auto k = rowSlots(top, 2, 6.0f);
        addKnobSlot(atc1::ParamId::Osc1Freq, k[0]);
        addKnobSlot(atc1::ParamId::Osc1Pw, k[1]);
        const auto t = rowSlots(mid, 3, 5.0f);
        addToggleSlot(atc1::ParamId::Osc1Tri, t[0]);
        addToggleSlot(atc1::ParamId::Osc1Saw, t[1]);
        addToggleSlot(atc1::ParamId::Osc1Pul, t[2]);
        cx += 184.0f + kGap1;
    }

    // Card 2: VCO 2 (7 params)
    {
        const auto body = pushCard("VCO 2", atc1::SectionId::Orange, cx, kRow1Y, 242.0f, kRow1H);
        const auto top = body.withHeight(94.0f);
        const auto mid = juce::Rectangle<float>(body.getX(), top.getBottom() + 5.0f, body.getWidth(), 42.0f);
        const auto bot = juce::Rectangle<float>(body.getX(), mid.getBottom() + 5.0f, body.getWidth(), 40.0f);
        const auto k = rowSlots(top, 3, 4.0f);
        addKnobSlot(atc1::ParamId::Osc2Freq, k[0]);
        addKnobSlot(atc1::ParamId::Osc2Fine, k[1]);
        addKnobSlot(atc1::ParamId::Osc2Pw, k[2]);
        const auto t = rowSlots(mid, 3, 5.0f);
        addToggleSlot(atc1::ParamId::Osc2Tri, t[0]);
        addToggleSlot(atc1::ParamId::Osc2Saw, t[1]);
        addToggleSlot(atc1::ParamId::Osc2Pul, t[2]);
        addSegmentedSlot(atc1::ParamId::Osc2Mode, bot, 4);
        cx += 242.0f + kGap1;
    }

    // Card 3: MIXER & X-MOD (7 params)
    {
        const auto body = pushCard("MIXER / EXT IN / X-MOD", atc1::SectionId::Blue, cx, kRow1Y, 256.0f, kRow1H);
        const auto top = body.withHeight(94.0f);
        const auto bot = juce::Rectangle<float>(body.getX(), top.getBottom() + 4.0f, body.getWidth(), 90.0f);
        const auto k = rowSlots(top, 4, 4.0f);
        addKnobSlot(atc1::ParamId::Mix1, k[0]);
        addKnobSlot(atc1::ParamId::Mix2, k[1]);
        addKnobSlot(atc1::ParamId::NoiseLevel, k[2]);
        addKnobSlot(atc1::ParamId::ExtInLevel, k[3]);

        const auto xAmtRect = juce::Rectangle<float>(bot.getX(), bot.getY(), 62.0f, 88.0f);
        addKnobSlot(atc1::ParamId::XModAmount, xAmtRect);
        const float rx = xAmtRect.getRight() + 6.0f;
        const float rw = bot.getRight() - rx;
        addSegmentedSlot(atc1::ParamId::XModDest, juce::Rectangle<float>(rx, bot.getY() + 2.0f, rw, 40.0f), 4);
        addToggleSlot(atc1::ParamId::ExtInThru, juce::Rectangle<float>(rx, bot.getY() + 48.0f, rw, 36.0f));
        cx += 256.0f + kGap1;
    }

    // Card 4: CARTRIDGE & VCF (6 params)
    {
        const auto body = pushCard("CARTRIDGE & VCF", atc1::SectionId::Blue, cx, kRow1Y, 266.0f, kRow1H);
        const auto top = body.withHeight(94.0f);
        const auto mid = juce::Rectangle<float>(body.getX(), top.getBottom() + 5.0f, body.getWidth(), 40.0f);
        const auto bot = juce::Rectangle<float>(body.getX(), mid.getBottom() + 5.0f, body.getWidth(), 40.0f);
        const auto k = rowSlots(top, 4, 4.0f);
        addKnobSlot(atc1::ParamId::VcfCutoff, k[0]);
        addKnobSlot(atc1::ParamId::VcfResonance, k[1]);
        addKnobSlot(atc1::ParamId::VcfKeytrack, k[2]);
        addKnobSlot(atc1::ParamId::Accent303, k[3]);
        addSegmentedSlot(atc1::ParamId::CartridgeType, mid, 4);
        addSegmentedSlot(atc1::ParamId::SemFilterMode, bot, 4);
        cx += 266.0f + kGap1;
    }

    // Card 5: UNISON & POLY (6 params)
    {
        const auto body = pushCard("UNISON & POLY", atc1::SectionId::Yellow, cx, kRow1Y, 212.0f, kRow1H);
        const auto top = body.withHeight(94.0f);
        const auto mid = juce::Rectangle<float>(body.getX(), top.getBottom() + 5.0f, body.getWidth(), 40.0f);
        const auto bot = juce::Rectangle<float>(body.getX(), mid.getBottom() + 5.0f, body.getWidth(), 40.0f);
        const auto k = rowSlots(top, 3, 4.0f);
        addKnobSlot(atc1::ParamId::UnisonVoices, k[0]);
        addKnobSlot(atc1::ParamId::UnisonDetune, k[1]);
        addKnobSlot(atc1::ParamId::UnisonSpread, k[2]);
        const auto t = rowSlots(mid, 2, 6.0f);
        addToggleSlot(atc1::ParamId::UnisonOn, t[0]);
        addToggleSlot(atc1::ParamId::UnisonPoly, t[1]);
        addSegmentedSlot(atc1::ParamId::UnisonAnalog, bot, 3);
        cx += 212.0f + kGap1;
    }

    // Card 6: GLOBAL & SYSEX (3 params + Bank/Patch readout + INIT / RAND / SYX DUMP utility pads)
    {
        const auto body = pushCard("GLOBAL & SYSEX", atc1::SectionId::CoralRed, cx, kRow1Y, 194.0f, kRow1H);
        const auto top = body.withHeight(94.0f);
        const auto mid = juce::Rectangle<float>(body.getX(), top.getBottom() + 5.0f, body.getWidth(), 40.0f);
        const auto bot = juce::Rectangle<float>(body.getX(), mid.getBottom() + 6.0f, body.getWidth(), 38.0f);
        addKnobSlot(atc1::ParamId::MasterTune, juce::Rectangle<float>(top.getX(), top.getY(), 72.0f, 94.0f));
        const float rx = top.getX() + 76.0f;
        const float rw = body.getWidth() - 76.0f;
        addMenuSlot(atc1::ParamId::MidiChannel, juce::Rectangle<float>(rx, top.getY(), rw, 44.0f));
        bankPatchBounds_ = juce::Rectangle<float>(rx, top.getY() + 48.0f, rw, 44.0f);
        bankPatchPillBounds_ = juce::Rectangle<float>(bankPatchBounds_.getX() + 2.0f, bankPatchBounds_.getY() + 15.0f,
                                                      bankPatchBounds_.getWidth() - 4.0f,
                                                      std::min(28.0f, bankPatchBounds_.getHeight() - 18.0f));
        addSegmentedSlot(atc1::ParamId::OctaveTranspose, mid, 3);
        const auto act = rowSlots(bot, 3, 4.0f);
        actions_.push_back({ 1, "INIT",     atc1::SectionId::Blue,      act[0] });
        actions_.push_back({ 2, "RAND",     atc1::SectionId::CoralRed,  act[1] });
        actions_.push_back({ 3, "SYX DUMP", atc1::SectionId::SageGreen, act[2] });
    }

    // =========================================================================
    // ROW 2: ENV 1 | ENV 2 | ENV 3 | LFO 1 & 2 | MOD / BEND / GLIDE
    // =========================================================================
    cx = 28.0f;

    // Card 6: ENV 1 (VCF) (7 params)
    {
        const auto body = pushCard("ENV 1 (VCF)", atc1::SectionId::SageGreen, cx, kRow2Y, 236.0f, kRow2H);
        const auto top = body.withHeight(92.0f);
        const auto bot = juce::Rectangle<float>(body.getX(), top.getBottom() + 4.0f, body.getWidth(), 92.0f);
        const auto kt = rowSlots(top, 4, 2.0f);
        addKnobSlot(atc1::ParamId::Env1Amount, kt[0]);
        addKnobSlot(atc1::ParamId::Env1Attack, kt[1]);
        addKnobSlot(atc1::ParamId::Env1Decay, kt[2]);
        addKnobSlot(atc1::ParamId::Env1Sustain, kt[3]);
        const auto kb = rowSlots(bot, 4, 2.0f);
        addKnobSlot(atc1::ParamId::Env1Release, kb[0]);
        addKnobSlot(atc1::ParamId::Env1VelSens, kb[1]);
        const auto invRect = juce::Rectangle<float>(kb[2].getX() + 4.0f, bot.getY() + 24.0f,
                                                    kb[3].getRight() - kb[2].getX() - 4.0f, 44.0f);
        addToggleSlot(atc1::ParamId::Env1Invert, invRect);
        cx += 236.0f + kGap;
    }

    // Card 7: ENV 2 (VCA) (6 params)
    {
        const auto body = pushCard("ENV 2 (VCA)", atc1::SectionId::SageGreen, cx, kRow2Y, 212.0f, kRow2H);
        const auto top = body.withHeight(92.0f);
        const auto bot = juce::Rectangle<float>(body.getX(), top.getBottom() + 4.0f, body.getWidth(), 92.0f);
        const auto kt = rowSlots(top, 3, 4.0f);
        addKnobSlot(atc1::ParamId::Env2Attack, kt[0]);
        addKnobSlot(atc1::ParamId::Env2Decay, kt[1]);
        addKnobSlot(atc1::ParamId::Env2Sustain, kt[2]);
        const auto kb = rowSlots(bot, 3, 4.0f);
        addKnobSlot(atc1::ParamId::Env2Release, kb[0]);
        addKnobSlot(atc1::ParamId::Env2VelSens, kb[1]);
        addKnobSlot(atc1::ParamId::PatchVolume, kb[2]);
        cx += 212.0f + kGap;
    }

    // Card 8: ENV 3 (MOD) (8 params)
    {
        const auto body = pushCard("ENV 3 (MOD)", atc1::SectionId::SageGreen, cx, kRow2Y, 266.0f, kRow2H);
        const auto top = body.withHeight(92.0f);
        const auto bot = juce::Rectangle<float>(body.getX(), top.getBottom() + 4.0f, body.getWidth(), 92.0f);
        const auto kt = rowSlots(top, 4, 3.0f);
        addKnobSlot(atc1::ParamId::Env3Amount, kt[0]);
        addKnobSlot(atc1::ParamId::Env3Attack, kt[1]);
        addKnobSlot(atc1::ParamId::Env3Decay, kt[2]);
        addKnobSlot(atc1::ParamId::Env3Sustain, kt[3]);
        addKnobSlot(atc1::ParamId::Env3Release, juce::Rectangle<float>(bot.getX(), bot.getY(), 58.0f, 92.0f));
        addKnobSlot(atc1::ParamId::Env3VelSens, juce::Rectangle<float>(bot.getX() + 60.0f, bot.getY(), 58.0f, 92.0f));
        addToggleSlot(atc1::ParamId::Env3Invert, juce::Rectangle<float>(bot.getX() + 122.0f, bot.getY() + 24.0f, 48.0f, 44.0f));
        addMenuSlot(atc1::ParamId::Env3Dest, juce::Rectangle<float>(bot.getX() + 174.0f, bot.getY() + 20.0f, bot.getWidth() - 174.0f, 48.0f));
        cx += 266.0f + kGap;
    }

    // Card 9: LFO 1 & LFO 2 (11 params)
    {
        const auto body = pushCard("LFO 1 & LFO 2", atc1::SectionId::Yellow, cx, kRow2Y, 314.0f, kRow2H);
        const auto top = body.withHeight(92.0f);
        const auto bot = juce::Rectangle<float>(body.getX(), top.getBottom() + 4.0f, body.getWidth(), 92.0f);

        // LFO 1 row: Rate, Depth, Wave, Dest, Sync
        float lx = top.getX();
        addKnobSlot(atc1::ParamId::Lfo1Rate, juce::Rectangle<float>(lx, top.getY(), 54.0f, 92.0f)); lx += 56.0f;
        addKnobSlot(atc1::ParamId::Lfo1Depth, juce::Rectangle<float>(lx, top.getY(), 54.0f, 92.0f)); lx += 56.0f;
        addMenuSlot(atc1::ParamId::Lfo1Wave, juce::Rectangle<float>(lx, top.getY() + 18.0f, 64.0f, 48.0f)); lx += 66.0f;
        addMenuSlot(atc1::ParamId::Lfo1Dest, juce::Rectangle<float>(lx, top.getY() + 18.0f, 64.0f, 48.0f)); lx += 66.0f;
        addToggleSlot(atc1::ParamId::Lfo1KeySync, juce::Rectangle<float>(lx, top.getY() + 22.0f, top.getRight() - lx, 42.0f));

        // LFO 2 row: Rate, Depth, Wave, Dest, Sync, MIDI Clk
        lx = bot.getX();
        addKnobSlot(atc1::ParamId::Lfo2Rate, juce::Rectangle<float>(lx, bot.getY(), 50.0f, 92.0f)); lx += 51.0f;
        addKnobSlot(atc1::ParamId::Lfo2Depth, juce::Rectangle<float>(lx, bot.getY(), 50.0f, 92.0f)); lx += 51.0f;
        addMenuSlot(atc1::ParamId::Lfo2Wave, juce::Rectangle<float>(lx, bot.getY() + 18.0f, 52.0f, 48.0f)); lx += 53.0f;
        addMenuSlot(atc1::ParamId::Lfo2Dest, juce::Rectangle<float>(lx, bot.getY() + 18.0f, 52.0f, 48.0f)); lx += 53.0f;
        addToggleSlot(atc1::ParamId::Lfo2KeySync, juce::Rectangle<float>(lx, bot.getY() + 22.0f, 44.0f, 42.0f)); lx += 46.0f;
        addMenuSlot(atc1::ParamId::Lfo2ClockSync, juce::Rectangle<float>(lx, bot.getY() + 18.0f, bot.getRight() - lx, 48.0f));
        cx += 314.0f + kGap;
    }

    // Card 10: MOD / BEND / GLIDE & TRIGGER (11 params)
    {
        const auto body = pushCard("MOD / BEND / GLIDE & TRIGGER", atc1::SectionId::CoralRed, cx, kRow2Y, 324.0f, kRow2H);
        const auto top = body.withHeight(92.0f);
        const auto bot = juce::Rectangle<float>(body.getX(), top.getBottom() + 4.0f, body.getWidth(), 92.0f);

        float mx = top.getX();
        addMenuSlot(atc1::ParamId::ModWheelDest, juce::Rectangle<float>(mx, top.getY() + 18.0f, 52.0f, 48.0f)); mx += 53.0f;
        addKnobSlot(atc1::ParamId::ModWheelDepth, juce::Rectangle<float>(mx, top.getY(), 50.0f, 92.0f)); mx += 51.0f;
        addMenuSlot(atc1::ParamId::AftertouchDest, juce::Rectangle<float>(mx, top.getY() + 18.0f, 52.0f, 48.0f)); mx += 53.0f;
        addKnobSlot(atc1::ParamId::AftertouchDepth, juce::Rectangle<float>(mx, top.getY(), 50.0f, 92.0f)); mx += 51.0f;
        addKnobSlot(atc1::ParamId::BendOscRange, juce::Rectangle<float>(mx, top.getY(), 50.0f, 92.0f)); mx += 51.0f;
        addKnobSlot(atc1::ParamId::BendVcfAmount, juce::Rectangle<float>(mx, top.getY(), top.getRight() - mx, 92.0f));

        mx = bot.getX();
        addToggleSlot(atc1::ParamId::GlideOn, juce::Rectangle<float>(mx, bot.getY() + 22.0f, 50.0f, 44.0f)); mx += 53.0f;
        addKnobSlot(atc1::ParamId::GlideTime, juce::Rectangle<float>(mx, bot.getY(), 54.0f, 92.0f)); mx += 56.0f;
        addKnobSlot(atc1::ParamId::AutoGlideInterval, juce::Rectangle<float>(mx, bot.getY(), 54.0f, 92.0f)); mx += 56.0f;
        addToggleSlot(atc1::ParamId::MultiTrig, juce::Rectangle<float>(mx, bot.getY() + 22.0f, 50.0f, 44.0f)); mx += 53.0f;
        addSegmentedSlot(atc1::ParamId::NotePriority, juce::Rectangle<float>(mx, bot.getY() + 18.0f, bot.getRight() - mx, 48.0f), 3);
    }
}

int Atc1EditorDeck::hitTestSlot(juce::Point<float> logicalPt) const {
    for (size_t i = 0; i < slots_.size(); ++i) {
        if (slots_[i].bounds.contains(logicalPt)) return static_cast<int>(i);
    }
    return -1;
}

int Atc1EditorDeck::hitTestSegment(int slotIndex, juce::Point<float> logicalPt) const {
    if (slotIndex < 0 || slotIndex >= static_cast<int>(slots_.size())) return -1;
    const auto& slot = slots_[static_cast<size_t>(slotIndex)];
    if (slot.segmentCount <= 0) return -1;
    const auto r = slot.pillBounds;
    if (!r.contains(logicalPt)) return -1;
    const float rel = (logicalPt.x - r.getX()) / std::max(1.0f, r.getWidth());
    return std::clamp(static_cast<int>(rel * static_cast<float>(slot.segmentCount)), 0, slot.segmentCount - 1);
}

int Atc1EditorDeck::hitTestAction(juce::Point<float> logicalPt) const {
    for (const auto& a : actions_) {
        if (a.bounds.contains(logicalPt)) return a.actionId;
    }
    return 0;
}

void Atc1EditorDeck::paint(juce::Graphics& g,
                           const OpenAMAtc1Processor::UiSnapshot& snap,
                           int hoveredSlot,
                           int activeSlot,
                           int hoveredAction,
                           bool hoveredBankPatch) const {
    // Machined top seam separating Keyboard Deck from Full Parameter Editor expansion module.
    g.setColour(juce::Colour(kColSeamDark));
    g.fillRect(0.0f, kDeckTopY, kLogicalWidth, 2.5f);
    g.setColour(juce::Colour(kColSeamLight));
    g.fillRect(0.0f, kDeckTopY + 2.5f, kLogicalWidth, 1.0f);

    // Continuous dark anodized side rails matching upper rack ears + recessed rack mounting screws.
    g.setColour(juce::Colour(kColRackEar));
    g.fillRect(0.0f, kDeckTopY + 3.0f, 22.0f, kDeckHeight - 3.0f);
    g.fillRect(kLogicalWidth - 22.0f, kDeckTopY + 3.0f, 22.0f, kDeckHeight - 3.0f);
    g.setColour(juce::Colour(0x20ffffff));
    g.drawLine(22.0f, kDeckTopY + 3.0f, 22.0f, kDeckTopY + kDeckHeight, 1.0f);
    g.drawLine(kLogicalWidth - 22.0f, kDeckTopY + 3.0f, kLogicalWidth - 22.0f, kDeckTopY + kDeckHeight, 1.0f);
    drawRackScrew(g, 11.0f, kDeckTopY + 54.0f, 5.2f, 0.42f);
    drawRackScrew(g, 11.0f, kDeckTopY + kDeckHeight - 44.0f, 5.2f, 1.08f);
    drawRackScrew(g, kLogicalWidth - 11.0f, kDeckTopY + 54.0f, 5.2f, 0.85f);
    drawRackScrew(g, kLogicalWidth - 11.0f, kDeckTopY + kDeckHeight - 44.0f, 5.2f, 0.18f);

    // Deck header & live parameter inspection strip.
    g.setColour(juce::Colour(kColInkLight));
    g.setFont(fontHeader(12.2f));
    g.drawText(kTrademarkFree
                   ? "FULL PARAMETER EDITOR  //  OPENAM-ATC1 EXPANSION"
                   : "FULL PARAMETER EDITOR  //  OPENAM-ATC1",
               headerBounds_.withWidth(410.0f), juce::Justification::centredLeft, false);

    // Recessed inspection readout pill.
    g.setColour(juce::Colour(kColPillBg));
    g.fillRoundedRectangle(inspectStripBounds_, 3.0f);
    g.setColour(juce::Colour(snap.isLearningCc ? kColLedLit : 0xff2e3440));
    g.drawRoundedRectangle(inspectStripBounds_, 3.0f, 1.0f);

    const int inspectIdx = (activeSlot >= 0) ? activeSlot : hoveredSlot;
    atc1::ParamId inspectId = snap.activeEditParam;
    if (inspectIdx >= 0 && inspectIdx < static_cast<int>(slots_.size())) {
        inspectId = slots_[static_cast<size_t>(inspectIdx)].id;
    }
    const auto& isp = atc1::spec(inspectId);
    const int iVal = snap.paramValue(inspectId);
    juce::String inspectText;
    if (snap.isLearningCc) {
        const auto display = snap.learningParamName.isNotEmpty() ? snap.learningParamName : snap.learningParamId;
        inspectText = "MIDI LEARN: " + display + " - move any MIDI CC (Esc or click banner to cancel)";
    }
    if (!snap.isLearningCc) {
        const int cc = snap.assignedCc[static_cast<size_t>(inspectId)];
        juce::String ccTag = "SYSEX";
        if (cc >= 0) {
            ccTag = "CC " + juce::String(cc);
        }
        if (cc < 0) {
            auto ccUsed = [&](int candidate) {
                for (int assigned : snap.assignedCc) {
                    if (assigned == candidate) return true;
                }
                return false;
            };
            if (inspectId == atc1::ParamId::GlideTime && !ccUsed(5)) ccTag = "CC 5";
            if (inspectId == atc1::ParamId::PatchVolume && !ccUsed(7)) ccTag = "CC 7";
            if (inspectId == atc1::ParamId::GlideOn && !ccUsed(65)) ccTag = "CC 65";
        }
        inspectText = juce::String(isp.fullName).toUpperCase()
                    + "  [" + ccTag + "]   =   "
                    + juce::String(atc1::formatOption(isp, iVal));
    }
    g.setColour(snap.isLearningCc ? juce::Colour(kColLedCore) : sectionColour(isp.sectionId).brighter(0.22f));
    g.setFont(fontMono(11.4f));
    g.drawText(inspectText, inspectStripBounds_.reduced(10.0f, 0.0f), juce::Justification::centredLeft, false);

    // Paint all 10 ATC-1-styled module cards.
    for (const auto& card : cards_) {
        const auto accent = sectionColour(card.section);

        // Subtle recessed matte card body.
        g.setColour(juce::Colour(0xff13151a));
        g.fillRoundedRectangle(card.bounds, 4.0f);

        // Card header strip tinted gently with pastel section accent.
        const auto hdr = card.bounds.withHeight(22.0f);
        g.setColour(accent.withAlpha(0.14f));
        g.fillRoundedRectangle(hdr, 3.5f);
        g.setColour(accent);
        g.fillRect(hdr.getX() + 1.0f, hdr.getY() + 1.0f, 3.5f, hdr.getHeight() - 2.0f);

        // Thin 1px pastel section border echoing the 2U white/pastel section frames.
        g.setColour(accent.withAlpha(0.55f));
        g.drawRoundedRectangle(card.bounds, 4.0f, 1.0f);
        g.setColour(accent.withAlpha(0.28f));
        g.drawLine(card.bounds.getX() + 1.0f, hdr.getBottom(), card.bounds.getRight() - 1.0f, hdr.getBottom(), 0.9f);

        g.setColour(juce::Colour(kColInkLight));
        g.setFont(fontHeader(11.2f));
        g.drawText(card.title, hdr.withTrimmedLeft(10.0f), juce::Justification::centredLeft, false);
    }

    // Subtle analog spec footer beneath VCO 1 wave pads balancing VCO 2's MODE 2 bar.
    if (!cards_.empty()) {
        const auto& vco1 = cards_[0].bounds;
        const juce::Rectangle<float> specStrip(vco1.getX() + 8.0f, vco1.getBottom() - 40.0f, vco1.getWidth() - 16.0f, 30.0f);
        g.setColour(juce::Colour(0xff0d0f14));
        g.fillRoundedRectangle(specStrip, 3.0f);
        g.setColour(sectionColour(atc1::SectionId::Orange).withAlpha(0.28f));
        g.drawRoundedRectangle(specStrip, 3.0f, 0.9f);
        g.setColour(juce::Colour(kColInkDim));
        g.setFont(fontPad(8.8f));
        g.drawText("VCO 1  //  SIMULTANEOUS WAVES", specStrip, juce::Justification::centred, false);
    }

    // Paint all 71 parameter controls.
    for (size_t i = 0; i < slots_.size(); ++i) {
        const auto& slot = slots_[i];
        const bool hov = (static_cast<int>(i) == hoveredSlot);
        const bool act = (static_cast<int>(i) == activeSlot);
        const auto kind = atc1::spec(slot.id).kind;

        if (kind == atc1::ControlKind::Knob) {
            paintKnobSlot(g, slot, snap, hov, act);
            continue;
        }
        if (kind == atc1::ControlKind::Toggle) {
            paintToggleSlot(g, slot, snap, hov);
            continue;
        }
        if (kind == atc1::ControlKind::Segmented) {
            paintSegmentedSlot(g, slot, snap, hov);
            continue;
        }
        paintMenuSlot(g, slot, snap, hov);
    }

    // Paint compact Bank / Patch readout inside GLOBAL & SYSEX card.
    if (!bankPatchBounds_.isEmpty()) {
        g.setColour(juce::Colour(kColInkLight).withAlpha(0.92f));
        g.setFont(shortLabelFont());
        g.drawText("BANK / PATCH",
                   juce::Rectangle<float>(bankPatchBounds_.getX(), bankPatchBounds_.getY(),
                                          bankPatchBounds_.getWidth(), 13.0f),
                   juce::Justification::centred, false);

        const int bpCart = OpenAMAtc1Processor::cartridgeBankIndex(snap.activeBank);
        const int bpCartIdx = (bpCart >= 0)
            ? bpCart
            : std::clamp(snap.paramValue(atc1::ParamId::CartridgeType), 0, 3);
        const auto bpAccent = cartridgeAccent(bpCartIdx);
        g.setColour(juce::Colour(hoveredBankPatch ? 0xff1a1e28 : kColPillBg));
        g.fillRoundedRectangle(bankPatchPillBounds_, 3.0f);
        g.setColour(bpAccent.withAlpha(hoveredBankPatch ? 0.92f : 0.62f));
        g.drawRoundedRectangle(bankPatchPillBounds_, 3.0f, 1.0f);

        g.setColour(juce::Colour(kColInkLight));
        g.setFont(valuePillFont());
        g.drawText(bankPatchReadoutText(snap.activeBank, snap.activeSlot),
                   bankPatchPillBounds_.reduced(2.0f, 0.0f), juce::Justification::centred, false);
    }

    // Paint Global utility action pads (INIT, RAND, SYX DUMP) with subtle top specular bevel.
    for (const auto& a : actions_) {
        const auto accent = sectionColour(a.section);
        const bool hov = (hoveredAction == a.actionId);
        juce::ColourGradient btnGrad(
            hov ? accent.withAlpha(0.32f) : juce::Colour(0xff232732), a.bounds.getX(), a.bounds.getY(),
            hov ? accent.withAlpha(0.18f) : juce::Colour(0xff14171e), a.bounds.getX(), a.bounds.getBottom(), false);
        g.setGradientFill(btnGrad);
        g.fillRoundedRectangle(a.bounds, 3.0f);
        g.setColour(accent.withAlpha(hov ? 0.95f : 0.62f));
        g.drawRoundedRectangle(a.bounds, 3.0f, 1.1f);
        g.setColour(juce::Colours::white.withAlpha(0.14f));
        g.drawLine(a.bounds.getX() + 3.0f, a.bounds.getY() + 1.0f, a.bounds.getRight() - 3.0f, a.bounds.getY() + 1.0f, 0.8f);
        g.setColour(juce::Colour(kColInkLight));
        g.setFont(actionButtonFont());
        g.drawText(a.label, a.bounds, juce::Justification::centred, false);
    }
}

void Atc1EditorDeck::paintKnobSlot(juce::Graphics& g, const EditorSlot& slot,
                                   const OpenAMAtc1Processor::UiSnapshot& snap,
                                   bool hovered, bool active) const {
    const auto& s = atc1::spec(slot.id);
    const int val = snap.paramValue(slot.id);
    const float norm = atc1::paramToNorm(s, val);
    const auto accent = sectionColour(s.sectionId);
    const bool dimmed = isSlotDimmed(s, snap);

    // Short label above knob (with crisp inline badge when clock-locked or cartridge-specific).
    juce::String topLbl = s.shortLabel;
    if (s.id == atc1::ParamId::Lfo2Rate && snap.paramValue(atc1::ParamId::Lfo2ClockSync) > 0) {
        topLbl = "L2 CLK";
    }
    if (s.id == atc1::ParamId::Accent303 && snap.paramValue(atc1::ParamId::CartridgeType) != 2) {
        topLbl = kTrademarkFree ? "DIODE ACC" : "303 ACC";
    }
    g.setColour(juce::Colour(kColInkLight).withAlpha(dimmed ? 0.52f : 0.94f));
    g.setFont(shortLabelFont());
    g.drawText(topLbl,
               juce::Rectangle<float>(slot.bounds.getX(), slot.bounds.getY(), slot.bounds.getWidth(), 13.0f),
               juce::Justification::centred, false);

    // Se-family studio rotary knob (centered slightly lower for generous detent-dot headroom).
    const float r = std::min(slot.knobBounds.getWidth(), slot.knobBounds.getHeight()) * 0.345f;
    drawEditorKnob(g, slot.knobBounds.getCentreX(), slot.knobBounds.getCentreY() + 2.5f,
                   std::clamp(r, 13.0f, 19.5f), norm, s.bipolar, accent, dimmed, hovered || active);

    // Recessed dark mono value pill below knob.
    g.setColour(juce::Colour(kColPillBg));
    g.fillRoundedRectangle(slot.pillBounds, 2.5f);
    g.setColour((hovered || active) ? accent.withAlpha(0.8f) : juce::Colour(0xff282d38));
    g.drawRoundedRectangle(slot.pillBounds, 2.5f, 0.8f);

    g.setColour(juce::Colour(kColInkLight).withAlpha(dimmed ? 0.45f : 0.95f));
    g.setFont(valuePillFont());
    g.drawText(atc1::formatValue(s, val), slot.pillBounds, juce::Justification::centred, false);
}

void Atc1EditorDeck::paintToggleSlot(juce::Graphics& g, const EditorSlot& slot,
                                     const OpenAMAtc1Processor::UiSnapshot& snap,
                                     bool hovered) const {
    const auto& s = atc1::spec(slot.id);
    const int val = snap.paramValue(slot.id);
    const bool on = val != 0;
    const auto accent = sectionColour(s.sectionId);
    const auto r = slot.pillBounds;

    // Tactile ATC-1 membrane pushpad with pastel outline and miniature jewel LED dot.
    g.setColour(on ? accent.withAlpha(0.22f) : juce::Colour(hovered ? 0xff1f232c : 0xff161920));
    g.fillRoundedRectangle(r, 3.0f);
    g.setColour(on ? accent : accent.withAlpha(hovered ? 0.65f : 0.38f));
    g.drawRoundedRectangle(r, 3.0f, on ? 1.3f : 0.95f);

    // Wide horizontal bar layout (EXT GATE, ENV 1 INV) places jewel LED left, label center, state right.
    // Threshold 2.5 keeps VCO 1 & VCO 2 TRI/SAW/PUL pads visually matched with centered top jewel LEDs.
    if (r.getWidth() > r.getHeight() * 2.5f) {
        drawJewelLed(g, r.getX() + 12.0f, r.getCentreY(), 2.6f, on,
                     on ? accent.brighter(0.2f) : juce::Colour(kColLedLit));
        g.setColour(on ? juce::Colours::white : juce::Colour(kColInkLight).withAlpha(0.82f));
        g.setFont(fontPad(9.8f));
        g.drawText(s.shortLabel, r.withTrimmedLeft(22.0f).withTrimmedRight(38.0f), juce::Justification::centredLeft, false);
        g.setColour(on ? accent.brighter(0.30f) : juce::Colour(kColInkDim).withAlpha(0.82f));
        g.setFont(valuePillFont());
        g.drawText(atc1::formatValue(s, val), r.withTrimmedRight(8.0f), juce::Justification::centredRight, false);
        return;
    }

    // Standard square/vertical membrane pad places miniature jewel LED cleanly centered at top.
    drawJewelLed(g, r.getCentreX(), r.getY() + 6.5f, 2.3f, on,
                 on ? accent.brighter(0.2f) : juce::Colour(kColLedLit));

    g.setColour(on ? juce::Colours::white : juce::Colour(kColInkLight).withAlpha(0.78f));
    g.setFont(fontPad(9.2f));
    g.drawText(s.shortLabel, r.withTrimmedTop(11.0f).withHeight((r.getHeight() - 11.0f) * 0.54f),
               juce::Justification::centred, false);

    g.setColour(on ? accent.brighter(0.30f) : juce::Colour(kColInkDim).withAlpha(0.78f));
    g.setFont(valuePillFont());
    g.drawText(atc1::formatValue(s, val), r.withTrimmedTop(r.getHeight() * 0.58f),
               juce::Justification::centred, false);
}

void Atc1EditorDeck::paintMenuSlot(juce::Graphics& g, const EditorSlot& slot,
                                   const OpenAMAtc1Processor::UiSnapshot& snap,
                                   bool hovered) const {
    const auto& s = atc1::spec(slot.id);
    const int val = snap.paramValue(slot.id);
    const auto accent = sectionColour(s.sectionId);

    g.setColour(juce::Colour(kColInkLight).withAlpha(0.92f));
    g.setFont(shortLabelFont());
    g.drawText(s.shortLabel,
               juce::Rectangle<float>(slot.bounds.getX(), slot.bounds.getY(), slot.bounds.getWidth(), 13.0f),
               juce::Justification::centred, false);

    g.setColour(juce::Colour(hovered ? 0xff1a1e28 : kColPillBg));
    g.fillRoundedRectangle(slot.pillBounds, 3.0f);
    g.setColour(accent.withAlpha(hovered ? 0.90f : 0.55f));
    g.drawRoundedRectangle(slot.pillBounds, 3.0f, 1.0f);

    g.setColour(juce::Colour(kColInkLight));
    g.setFont(valuePillFont());
    g.drawText(atc1::formatValue(s, val), slot.pillBounds.reduced(2.0f, 0.0f),
               juce::Justification::centred, false);
}

void Atc1EditorDeck::paintSegmentedSlot(juce::Graphics& g, const EditorSlot& slot,
                                        const OpenAMAtc1Processor::UiSnapshot& snap,
                                        bool hovered) const {
    const auto& s = atc1::spec(slot.id);
    const int val = snap.paramValue(slot.id);
    const int activeIdx = std::clamp(val - s.minVal, 0, slot.segmentCount - 1);
    const auto accent = sectionColour(s.sectionId);
    const bool dimmed = isSlotDimmed(s, snap);
    const float alpha = dimmed ? 0.42f : 1.0f;

    juce::String header = s.shortLabel;
    if (s.id == atc1::ParamId::SemFilterMode && snap.paramValue(atc1::ParamId::CartridgeType) != 1) {
        header = kTrademarkFree ? "SVF ONLY (MOD)" : "SEM ONLY (SVF MOD)";
    }

    g.setColour(juce::Colour(kColInkLight).withAlpha(dimmed ? 0.55f : 0.92f));
    g.setFont(shortLabelFont());
    g.drawText(header,
               juce::Rectangle<float>(slot.bounds.getX(), slot.bounds.getY(), slot.bounds.getWidth(), 12.0f),
               juce::Justification::centredLeft, false);

    const auto bar = slot.pillBounds;
    g.setColour(juce::Colour(kColPillBg));
    g.fillRoundedRectangle(bar, 3.0f);
    g.setColour(accent.withAlpha((hovered ? 0.78f : 0.45f) * alpha));
    g.drawRoundedRectangle(bar, 3.0f, 0.95f);

    const float segW = bar.getWidth() / static_cast<float>(slot.segmentCount);
    for (int i = 0; i < slot.segmentCount; ++i) {
        const auto cell = juce::Rectangle<float>(bar.getX() + static_cast<float>(i) * segW, bar.getY(), segW, bar.getHeight());
        const bool isAct = (i == activeIdx);
        const auto segCol = (s.id == atc1::ParamId::CartridgeType) ? cartridgeAccent(i) : accent;
        if (isAct) {
            g.setColour(segCol.withAlpha(0.32f * alpha));
            g.fillRoundedRectangle(cell.reduced(1.2f), 2.0f);
            g.setColour(segCol.withAlpha(0.95f * alpha));
            g.drawRoundedRectangle(cell.reduced(1.2f), 2.0f, 1.0f);
        }
        if (i > 0) {
            g.setColour(juce::Colour(0xff262b35));
            g.drawLine(cell.getX(), cell.getY() + 2.0f, cell.getX(), cell.getBottom() - 2.0f, 0.8f);
        }
        g.setColour((isAct ? juce::Colours::white : juce::Colour(kColInkDim)).withAlpha(alpha));
        g.setFont(segmentedFont());
        g.drawText(segmentLabelFor(slot.id, i), cell, juce::Justification::centred, false);
    }
}

} // namespace atc1ui
