/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-ATC1) */
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "Atc1Look.h"
#include "Atc1Params.h"
#include "../PluginProcessor.h"

#include <vector>

namespace atc1ui {

struct EditorCard {
    juce::String title;
    atc1::SectionId section = atc1::SectionId::Blue;
    juce::Rectangle<float> bounds;
};

struct EditorSlot {
    atc1::ParamId id = atc1::ParamId::Osc1Freq;
    juce::Rectangle<float> bounds;
    juce::Rectangle<float> knobBounds;
    juce::Rectangle<float> pillBounds;
    int segmentCount = 0; // > 0 for ControlKind::Segmented
};

struct EditorActionButton {
    int actionId = 0; // 1 = INIT, 2 = RAND, 3 = SYX DUMP
    juce::String label;
    atc1::SectionId section = atc1::SectionId::CoralRed;
    juce::Rectangle<float> bounds;
};

class Atc1EditorDeck {
public:
    static constexpr float kDeckTopY = 684.0f;
    static constexpr float kDeckHeight = 500.0f;
    static constexpr float kLogicalWidth = 1440.0f;

    Atc1EditorDeck();

    void buildLayout();

    void paint(juce::Graphics& g,
               const OpenAMAtc1Processor::UiSnapshot& snap,
               int hoveredSlot,
               int activeSlot,
               int hoveredAction,
               bool hoveredBankPatch = false) const;

    int hitTestSlot(juce::Point<float> logicalPt) const;
    int hitTestSegment(int slotIndex, juce::Point<float> logicalPt) const;
    int hitTestAction(juce::Point<float> logicalPt) const;

    const std::vector<EditorCard>& cards() const { return cards_; }
    const std::vector<EditorSlot>& slots() const { return slots_; }
    const std::vector<EditorActionButton>& actionButtons() const { return actions_; }
    juce::Rectangle<float> bankPatchBounds() const { return bankPatchBounds_; }
    juce::Rectangle<float> bankPatchPillBounds() const { return bankPatchPillBounds_; }

    // Worst-case label / value fit helpers for automated verification.
    static juce::Font valuePillFont() { return fontMono(9.6f); }
    static juce::Font shortLabelFont() { return fontPad(9.8f); }
    static juce::Font segmentedFont() { return fontPad(9.4f); }
    static juce::Font actionButtonFont() { return fontPad(9.6f); }
    static juce::String bankPatchReadoutText(int activeBank, int activeSlot);

private:
    void addKnobSlot(atc1::ParamId id, juce::Rectangle<float> r);
    void addToggleSlot(atc1::ParamId id, juce::Rectangle<float> r);
    void addMenuSlot(atc1::ParamId id, juce::Rectangle<float> r);
    void addSegmentedSlot(atc1::ParamId id, juce::Rectangle<float> r, int segCount);

    void paintKnobSlot(juce::Graphics& g, const EditorSlot& slot,
                       const OpenAMAtc1Processor::UiSnapshot& snap,
                       bool hovered, bool active) const;
    void paintToggleSlot(juce::Graphics& g, const EditorSlot& slot,
                         const OpenAMAtc1Processor::UiSnapshot& snap,
                         bool hovered) const;
    void paintMenuSlot(juce::Graphics& g, const EditorSlot& slot,
                       const OpenAMAtc1Processor::UiSnapshot& snap,
                       bool hovered) const;
    void paintSegmentedSlot(juce::Graphics& g, const EditorSlot& slot,
                            const OpenAMAtc1Processor::UiSnapshot& snap,
                            bool hovered) const;

    juce::Rectangle<float> headerBounds_;
    juce::Rectangle<float> inspectStripBounds_;
    juce::Rectangle<float> bankPatchBounds_;
    juce::Rectangle<float> bankPatchPillBounds_;
    std::vector<EditorCard> cards_;
    std::vector<EditorSlot> slots_;
    std::vector<EditorActionButton> actions_;
};

} // namespace atc1ui
