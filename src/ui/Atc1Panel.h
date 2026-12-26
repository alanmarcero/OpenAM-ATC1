/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-ATC1) */
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "../PluginProcessor.h"
#include "../suite/PatchBrowserComponent.h"
#include "Atc1Look.h"
#include "Atc1EditorDeck.h"

#include <array>
#include <functional>
#include <memory>

namespace atc1ui {

class Atc1Panel final : public juce::Component,
                        public juce::SettableTooltipClient,
                        private juce::Timer {
public:
    static constexpr float kLogicalW = 1440.0f;
    static constexpr float kCompactH = 684.0f;
    static constexpr float kExpandedH = 1184.0f;

    static constexpr int kLowNote = 36;   // C2
    static constexpr int kHighNote = 84;  // C6 (49-key synth action: 29 white, 20 black)
    static constexpr int kNumWhiteKeys = 29;

    explicit Atc1Panel(OpenAMAtc1Processor& processor,
                       std::function<void(bool)> onExpandedChanged);
    ~Atc1Panel() override;

    float logicalHeight() const { return expanded_ ? kExpandedH : kCompactH; }
    bool isExpanded() const { return expanded_; }
    void setExpanded(bool expanded, bool notifyParent);

    // Deterministic mode freezes oscilloscope & meter animation for bit-identical snapshots.
    void setDeterministicSnapshotMode(bool enabled) { deterministicSnapshot_ = enabled; }
    void refreshSnapshot(bool forceRepaint = true);

    // Performance safety & testable QWERTY / Patch Browser seams.
    void syncQwertyKeys(const std::function<bool(int)>& isKeyDown, juce::ModifierKeys mods);
    void releaseAllPerformanceInputs();
    void setPatchBrowserVisible(bool show);
    bool isPatchBrowserVisible() const noexcept;
    void triggerBrowserAutoAuditionForTesting();
    suite::PatchBrowserComponent* patchBrowserForTesting() noexcept { return patchBrowser_.get(); }

    // Geometry inspection helpers for headless verification tests.
    const Atc1EditorDeck& editorDeck() const { return editorDeck_; }
    juce::Rectangle<float> pitchWheelBounds() const { return pitchWheelRect_; }
    juce::Rectangle<float> modWheelBounds() const { return modWheelRect_; }
    juce::Rectangle<float> keybedBounds() const { return keybedRect_; }
    juce::Rectangle<float> editorToggleBounds() const { return editorToggleRect_; }
    juce::Rectangle<float> encoderBounds() const { return encoderRect_; }
    juce::Rectangle<float> cartridgeSlotBounds(int index) const;
    juce::Rectangle<float> padBounds(int padIndex) const;
    juce::Rectangle<float> keyBoundsForMidi(int midiNote) const;
    juce::Rectangle<float> masterGainBounds() const { return masterGainRect_; }
    juce::Rectangle<float> semModBarBounds() const { return semModBarRect_; }
    juce::Rectangle<float> accent303BarBounds() const { return accent303BarRect_; }
    juce::Rectangle<float> unisonBtnBounds() const { return unisonBtnRect_; }
    juce::Rectangle<float> polyBtnBounds() const { return polyBtnRect_; }
    juce::Rectangle<float> analogBtnBounds() const { return analogBtnRect_; }
    juce::Rectangle<float> unisonKnobBounds(int idx) const {
        return unisonKnobRects_[static_cast<size_t>(std::clamp(idx, 0, 2))];
    }
    juce::Point<float> logicalToComponent(juce::Point<float> logicalPt) const;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void mouseMove(const juce::MouseEvent& e) override;
    void mouseExit(const juce::MouseEvent& e) override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;
    void mouseDoubleClick(const juce::MouseEvent& e) override;
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override;
    void focusLost(FocusChangeType cause) override;
    bool keyPressed(const juce::KeyPress& key) override;
    bool keyStateChanged(bool isKeyDown) override;

private:
    enum class DragMode : uint8_t {
        None = 0,
        EditorKnob,
        UnisonKnob,
        Encoder,
        MasterGain,
        Accent303Bar,
        PitchWheel,
        ModWheel,
        Keybed,
        PadHoldExit,
        PadHoldSave
    };

    struct PadVisual {
        juce::Rectangle<float> rect;
        juce::String label;
        atc1::SectionId colorSec = atc1::SectionId::Blue;
        int waveIcon = -1; // 0=tri, 1=saw, 2=pul
    };

    struct KeyGeom {
        int midiNote = 0;
        bool isBlack = false;
        juce::Rectangle<float> rect;
    };

    void timerCallback() override;
    void buildGeometry();
    void ensureStaticBg(float physScale);
    void paintStaticLayer(juce::Graphics& g) const;
    void paintTopBar(juce::Graphics& g) const;
    void paintFaceplateDynamic(juce::Graphics& g) const;
    void paintCartridgeBayDynamic(juce::Graphics& g) const;
    void paintWheelsAndKeybedDynamic(juce::Graphics& g) const;

    float uiScale() const;
    juce::Point<float> toLogical(juce::Point<float> p) const;
    juce::Rectangle<int> logicalToScreenRect(juce::Rectangle<float> logicalRect) const;
    static bool isMenuTrigger(const juce::MouseEvent& e);

    // Strict 1:1 JUCE host automation gesture helpers.
    void beginActiveParamGesture(const juce::String& apvtsId);
    void setActiveParamNorm(float norm01);
    void endActiveParamGesture();
    void applyDiscreteEditorParam(atc1::ParamId id, int newVal);
    void applyMasterGainDiscrete(float newGain);

    void openUnifiedMenu(const juce::String& apvtsId, juce::Rectangle<float> logicalAnchor);
    void openUnisonModelMenu();
    void openEditorMenuSlot(int slotIndex);
    void openBankMenu();
    void openPatchMenu(juce::Rectangle<float> logicalAnchor);
    void openSaveExportMenu();
    void togglePatchBrowser();
    void stopBrowserAudition();
    bool isTextEntryActive() const noexcept;
    void triggerSaveNativeDialog();
    void triggerImportDialog();
    void triggerExportDialog();
    void triggerExportBankDialog();
    bool snapshotsDiffer(const OpenAMAtc1Processor::UiSnapshot& a,
                         const OpenAMAtc1Processor::UiSnapshot& b) const;
    juce::String tooltipForLogicalPoint(juce::Point<float> pt) const;

    int hitTestKeybed(juce::Point<float> logicalPt, int& outVelocity) const;

    OpenAMAtc1Processor& processor_;
    std::function<void(bool)> onExpandedChanged_;
    Atc1PopupLook popupLook_;
    Atc1EditorDeck editorDeck_;

    OpenAMAtc1Processor::UiSnapshot snap_;
    bool expanded_ = true;
    bool deterministicSnapshot_ = false;
    uint32_t lastSeenStateRev_ = 0;

    // Static background image cache keyed by (physScaleKey, expanded).
    juce::Image cachedBg_;
    int cachedBgScaleKey_ = -1;
    bool cachedBgExpanded_ = true;
    juce::Image grainTile_;

    // Pre-computed logical geometry.
    juce::Rectangle<float> bankBtnRect_;
    juce::Rectangle<float> prevBtnRect_;
    juce::Rectangle<float> patchBannerRect_;
    juce::Rectangle<float> nextBtnRect_;
    juce::Rectangle<float> browseBtnRect_;
    juce::Rectangle<float> importBtnRect_;
    juce::Rectangle<float> saveBtnRect_;
    juce::Rectangle<float> panicBtnRect_;
    juce::Rectangle<float> editorToggleRect_;
    juce::Rectangle<float> masterGainRect_;
    juce::Rectangle<float> meterRect_;

    juce::Rectangle<float> ledBezelRect_;
    juce::Rectangle<float> encoderRect_;
    std::array<PadVisual, atc1::kNumFrontPads> pads_{};

    std::array<juce::Rectangle<float>, 4> cartSlotRects_{};
    juce::Rectangle<float> medallionRect_;
    juce::Rectangle<float> semModBarRect_;
    juce::Rectangle<float> accent303BarRect_;
    juce::Rectangle<float> scopeRect_;
    juce::Rectangle<float> unisonFrameRect_;
    juce::Rectangle<float> unisonBtnRect_;
    juce::Rectangle<float> polyBtnRect_;
    juce::Rectangle<float> analogBtnRect_;
    std::array<juce::Rectangle<float>, 3> unisonKnobRects_{};

    juce::Rectangle<float> wheelBayRect_;
    juce::Rectangle<float> pitchWheelRect_;
    juce::Rectangle<float> modWheelRect_;
    juce::Rectangle<float> keybedRect_;
    std::vector<KeyGeom> whiteKeys_;
    std::vector<KeyGeom> blackKeys_;

    // Interactive state.
    DragMode dragMode_ = DragMode::None;
    int dragEditorSlot_ = -1;
    int hoveredEditorSlot_ = -1;
    int hoveredEditorAction_ = 0;
    bool hoveredBankPatch_ = false;
    int hoveredPad_ = -1;
    int pressedPad_ = -1;
    int hoveredCart_ = -1;
    int hoveredUnisonCtrl_ = -1; // 0=Unison, 1=Poly, 2=Analog, 3..5=Knobs
    int dragUnisonKnob_ = -1;
    float dragStartY_ = 0.0f;
    float dragStartX_ = 0.0f;
    float dragStartVal_ = 0.0f;
    float dragStartAngle_ = 0.35f;
    float encoderAngle_ = 0.35f;
    int activeMouseKey_ = -1;
    float wheelVisualPitch_ = 0.0f;
    float wheelVisualMod_ = 0.0f;

    // Hold-to-repeat on < / > patch step buttons & brief 3-digit LED pad banner.
    int repeatStepDir_ = 0;
    int repeatTicks_ = 0;
    int ledBannerTicks_ = 0;
    int blinkTick_ = 0;
    std::string ledBannerText_;

    // Active 1:1 JUCE parameter gesture guard.
    juce::RangedAudioParameter* activeGestureParam_ = nullptr;
    std::unique_ptr<suite::PatchBrowserComponent> patchBrowser_;
    uint64_t auditionGen_ = 0;
    bool auditionActive_ = false;

    // Clean 25-key 1:1 QWERTY state (C3..C5, MIDI 48..72, excluding ',').
    static constexpr size_t kQwertyCount = 25;
    std::array<bool, kQwertyCount> qwertyHeld_{};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Atc1Panel)
};

} // namespace atc1ui
