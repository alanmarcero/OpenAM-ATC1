/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-ATC1) */
#include "PluginEditor.h"
#include "suite/WindowSize.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr const char* kWinSizeKey = "OpenAM-ATC1";
constexpr int kMinEditorW = 720;
constexpr int kMaxEditorW = 2160;
constexpr int kDefaultEditorW = 1152; // 0.80x of 1440 logical (fits 1440p & 1080p laptops cleanly)

} // namespace

int OpenAMAtc1Editor::computeFittedWidth(int desiredWidth, float logicalW, float logicalH,
                                         juce::Rectangle<int> workArea, int minWidth, int maxWidth) {
    int w = std::clamp(desiredWidth, minWidth, maxWidth);
    if (!workArea.isEmpty() && logicalW > 1.0f && logicalH > 1.0f) {
        const float aspect = logicalW / logicalH;
        const int maxWFromArea = std::max(minWidth, workArea.getWidth() - 32);
        const int maxHFromArea = std::max(360, workArea.getHeight() - 56);
        const int maxWFromH = std::max(minWidth, static_cast<int>(std::floor(static_cast<float>(maxHFromArea) * aspect)));
        w = std::min(w, std::min(maxWFromArea, maxWFromH));
    }
    return std::max(minWidth, w);
}

OpenAMAtc1Editor::OpenAMAtc1Editor(OpenAMAtc1Processor& proc)
    : juce::AudioProcessorEditor(&proc),
      processor_(proc),
      panel_(proc, [this](bool) {
          applyAspectAndSize(getWidth() > 0 ? getWidth() : kDefaultEditorW, true);
      }) {
    setWantsKeyboardFocus(true);
    addAndMakeVisible(panel_);

    const double savedLast = winsize::last(kWinSizeKey, processor_.getSavedUiScale());
    const int initialW = (savedLast > 0.25 && savedLast < 2.5)
        ? juce::roundToInt(static_cast<double>(atc1ui::Atc1Panel::kLogicalW) * savedLast)
        : kDefaultEditorW;

    setResizable(true, true);
    applyAspectAndSize(initialW, false);
}

OpenAMAtc1Editor::~OpenAMAtc1Editor() {
    panel_.releaseAllPerformanceInputs();
    juce::PopupMenu::dismissAllActiveMenus();
}

juce::Rectangle<int> OpenAMAtc1Editor::activeWorkArea() const {
    const auto& displays = juce::Desktop::getInstance().getDisplays();
    if (const auto* d = displays.getDisplayForRect(getScreenBounds())) {
        if (!d->userArea.isEmpty()) return d->userArea;
    }
    if (const auto* primary = displays.getPrimaryDisplay()) {
        return primary->userArea;
    }
    return { 0, 0, 1920, 1080 };
}

void OpenAMAtc1Editor::applyAspectAndSize(int desiredWidth, bool persistScale) {
    const float logW = atc1ui::Atc1Panel::kLogicalW;
    const float logH = panel_.logicalHeight() + static_cast<float>(kFooterH);
    const double aspect = static_cast<double>(logW) / static_cast<double>(logH);

    const int fittedW = computeFittedWidth(desiredWidth, logW, logH, activeWorkArea(), kMinEditorW, kMaxEditorW);
    const int fittedH = std::max(320 + kFooterH, juce::roundToInt(static_cast<double>(fittedW) / aspect));

    applyingSize_ = true;
    if (auto* boundsConstrainer = getConstrainer()) {
        boundsConstrainer->setFixedAspectRatio(aspect);
        boundsConstrainer->setSizeLimits(kMinEditorW,
                                         std::max(300 + kFooterH, juce::roundToInt(static_cast<double>(kMinEditorW) / aspect)),
                                         kMaxEditorW,
                                         juce::roundToInt(static_cast<double>(kMaxEditorW) / aspect));
    }
    setSize(fittedW, fittedH);
    panel_.setBounds(getLocalBounds().withTrimmedBottom(kFooterH));
    applyingSize_ = false;

    if (persistScale) {
        const double sc = static_cast<double>(fittedW) / static_cast<double>(logW);
        processor_.setSavedUiScale(sc);
        winsize::remember(kWinSizeKey, sc);
    }
}

void OpenAMAtc1Editor::paint(juce::Graphics& g) {
    g.fillAll(juce::Colour(atc1ui::kColChassis));
    const auto footer = getLocalBounds().removeFromBottom(kFooterH);
    g.setColour(juce::Colour(atc1ui::kColChassisLo));
    g.fillRect(footer);
    g.setColour(juce::Colour(atc1ui::kColSeamLight));
    g.fillRect(footer.getX(), footer.getY(), footer.getWidth(), 1);
    g.setFont(atc1ui::fontMono(11.0f));
    if (processor_.midiCc().isLearning()) {
        const auto learnName = processor_.midiCc().learningDisplayName();
        const auto display = learnName.isNotEmpty() ? learnName : juce::String("Parameter");
        g.setColour(juce::Colour(atc1ui::kColLedCore));
        g.drawText("MIDI LEARN: " + display + " - move any MIDI CC (Esc to cancel)",
                   footer.reduced(8, 1).withTrimmedRight(80),
                   juce::Justification::centredLeft, true);
    }
    g.setColour(juce::Colour(atc1ui::kColInkDim));
    g.drawText("v" JucePlugin_VersionString,
               footer.reduced(8, 1).withTrimmedRight(18),
               juce::Justification::centredRight, false);
}

void OpenAMAtc1Editor::resized() {
    panel_.setBounds(getLocalBounds().withTrimmedBottom(kFooterH));
    if (!applyingSize_ && getWidth() >= kMinEditorW) {
        const double sc = static_cast<double>(getWidth()) / static_cast<double>(atc1ui::Atc1Panel::kLogicalW);
        processor_.setSavedUiScale(sc);
        winsize::remember(kWinSizeKey, sc);
    }
}

void OpenAMAtc1Editor::focusLost(FocusChangeType cause) {
    panel_.focusLost(cause);
}

bool OpenAMAtc1Editor::keyPressed(const juce::KeyPress& key) {
    return panel_.keyPressed(key);
}

bool OpenAMAtc1Editor::keyStateChanged(bool isKeyDown) {
    return panel_.keyStateChanged(isKeyDown);
}
