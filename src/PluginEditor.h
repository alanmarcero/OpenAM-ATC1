/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-ATC1) */
#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include "PluginProcessor.h"
#include "ui/Atc1Panel.h"

#include <functional>

class OpenAMAtc1Editor final : public juce::AudioProcessorEditor {
public:
    static constexpr int kFooterH = 20;

    explicit OpenAMAtc1Editor(OpenAMAtc1Processor& proc);
    ~OpenAMAtc1Editor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void focusLost(FocusChangeType cause) override;
    bool keyPressed(const juce::KeyPress& key) override;
    bool keyStateChanged(bool isKeyDown) override;

    // Computes aspect-locked editor width clamped cleanly to the active display work area.
    static int computeFittedWidth(int desiredWidth, float logicalW, float logicalH,
                                  juce::Rectangle<int> workArea, int minWidth = 720, int maxWidth = 2160);

    // Direct accessors & test seams for headless verification.
    atc1ui::Atc1Panel& panel() { return panel_; }
    const atc1ui::Atc1Panel& panel() const { return panel_; }
    void syncQwertyKeys(const std::function<bool(int)>& isKeyDown, juce::ModifierKeys mods) {
        panel_.syncQwertyKeys(isKeyDown, mods);
    }
    void releaseAllPerformanceInputs() { panel_.releaseAllPerformanceInputs(); }
    void setDeterministicSnapshotMode(bool enabled) { panel_.setDeterministicSnapshotMode(enabled); }

private:
    void applyAspectAndSize(int desiredWidth, bool persistScale);
    juce::Rectangle<int> activeWorkArea() const;

    OpenAMAtc1Processor& processor_;
    atc1ui::Atc1Panel panel_;
    juce::TooltipWindow tooltipWindow_{ this, 550 };
    bool applyingSize_ = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OpenAMAtc1Editor)
};
