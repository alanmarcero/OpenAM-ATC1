/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-ATC1) */
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_devices/juce_audio_devices.h>

#include "../src/PluginProcessor.h"
#include "../src/PluginEditor.h"
#include "../src/suite/WindowSize.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr int kExpandedEditorH = static_cast<int>(atc1ui::Atc1Panel::kExpandedH) + OpenAMAtc1Editor::kFooterH;
constexpr int kCompactEditorH = static_cast<int>(atc1ui::Atc1Panel::kCompactH) + OpenAMAtc1Editor::kFooterH;

int gFails = 0;

void check(bool cond, const char* msg) {
    if (!cond) {
        std::printf("FAIL: %s\n", msg);
        ++gFails;
    }
}

void checkFmt(bool cond, const juce::String& msg) {
    if (!cond) {
        std::printf("FAIL: %s\n", msg.toRawUTF8());
        ++gFails;
    }
}

// Restores ~/Library/.../OpenAM-ATC1/window.txt cleanly on exit so headless tests never dirty user prefs.
struct WindowTxtGuard {
    juce::File file;
    bool existed = false;
    juce::MemoryBlock backup;

    WindowTxtGuard() : file(winsize::file("OpenAM-ATC1")) {
        if (file.existsAsFile()) {
            existed = true;
            file.loadFileAsData(backup);
        }
    }

    ~WindowTxtGuard() {
        if (existed) {
            file.getParentDirectory().createDirectory();
            file.replaceWithData(backup.getData(), backup.getSize());
            return;
        }
        file.deleteFile();
    }
};

// Strict 1:1 JUCE host automation gesture recorder attached to every APVTS parameter.
struct GestureRecorder final : juce::AudioProcessorParameter::Listener {
    std::vector<juce::AudioProcessorParameter*> params;
    std::vector<bool> inGesture;
    int beginCount = 0;
    int endCount = 0;
    int nestedBegins = 0;
    int unmatchedEnds = 0;
    int writesOutsideGesture = 0;
    bool trackOutsideWrites = false;

    explicit GestureRecorder(OpenAMAtc1Processor& proc) {
        for (auto* p : proc.getParameters()) {
            params.push_back(p);
            inGesture.push_back(false);
            p->addListener(this);
        }
    }

    ~GestureRecorder() override {
        for (auto* p : params) {
            p->removeListener(this);
        }
    }

    void reset() {
        beginCount = 0;
        endCount = 0;
        nestedBegins = 0;
        unmatchedEnds = 0;
        writesOutsideGesture = 0;
        std::fill(inGesture.begin(), inGesture.end(), false);
    }

    void parameterValueChanged(int idx, float) override {
        if (!trackOutsideWrites) return;
        if (idx >= 0 && idx < static_cast<int>(inGesture.size()) && !inGesture[static_cast<size_t>(idx)]) {
            ++writesOutsideGesture;
        }
    }

    void parameterGestureChanged(int idx, bool starting) override {
        if (idx < 0 || idx >= static_cast<int>(inGesture.size())) return;
        const size_t i = static_cast<size_t>(idx);
        if (starting) {
            if (inGesture[i]) ++nestedBegins;
            inGesture[i] = true;
            ++beginCount;
            return;
        }
        if (!inGesture[i]) ++unmatchedEnds;
        inGesture[i] = false;
        ++endCount;
    }

    bool anyOpenGesture() const {
        for (bool g : inGesture) {
            if (g) return true;
        }
        return false;
    }
};

juce::MouseEvent makeMouseEvent(juce::Component& comp, juce::Point<float> pos,
                                juce::ModifierKeys mods, int clicks = 1,
                                juce::Point<float> downPos = { -1.0f, -1.0f }) {
    auto src = juce::Desktop::getInstance().getMainMouseSource();
    const auto dp = (downPos.x < 0.0f) ? pos : downPos;
    const auto now = juce::Time::getCurrentTime();
    return juce::MouseEvent(src, pos, mods, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                            &comp, &comp, now, dp, now, clicks, false);
}

// Pumps real processBlock audio and returns peak amplitude & estimated zero-crossing frequency.
struct PumpStats {
    float peak = 0.0f;
    double rms = 0.0;
    double zeroCrossHz = 0.0;
    double hiFreqRatio = 0.0; // high-freq energy / total energy (brightness proxy)
};

PumpStats pumpAudio(OpenAMAtc1Processor& proc, int numBlocks, int blockSize = 256,
                    const juce::MidiBuffer* firstBlockMidi = nullptr) {
    juce::AudioBuffer<float> audio(2, blockSize);
    std::vector<float> mono;
    mono.reserve(static_cast<size_t>(numBlocks * blockSize));

    for (int b = 0; b < numBlocks; ++b) {
        audio.clear();
        juce::MidiBuffer midi;
        if (b == 0 && firstBlockMidi != nullptr) {
            midi.addEvents(*firstBlockMidi, 0, blockSize, 0);
        }
        proc.processBlock(audio, midi);
        const float* ch0 = audio.getReadPointer(0);
        for (int i = 0; i < blockSize; ++i) {
            mono.push_back(ch0[i]);
        }
    }

    PumpStats st;
    double sumSq = 0.0;
    double diffSq = 0.0;
    int crossings = 0;
    const size_t start = mono.size() / 4;
    for (size_t i = start; i < mono.size(); ++i) {
        const float x = mono[i];
        st.peak = std::max(st.peak, std::abs(x));
        sumSq += double(x) * double(x);
        if (i > start) {
            const float d = x - mono[i - 1];
            diffSq += double(d) * double(d);
            if (mono[i - 1] <= 0.0f && x > 0.0f) ++crossings;
        }
    }
    const size_t n = std::max<size_t>(1, mono.size() - start);
    st.rms = std::sqrt(sumSq / double(n));
    st.zeroCrossHz = double(crossings) / (double(n) / 48000.0);
    st.hiFreqRatio = (sumSq > 1e-10) ? std::sqrt(diffSq / sumSq) : 0.0;
    return st;
}

bool isBitSet(int note, uint64_t lo, uint64_t hi) {
    if (note >= 0 && note < 64) return (lo & (uint64_t(1) << note)) != 0;
    if (note >= 64 && note < 128) return (hi & (uint64_t(1) << (note - 64))) != 0;
    return false;
}

juce::Image renderPanelImage(OpenAMAtc1Editor& ed, int widthPx, int heightPx, float physScale = 1.0f) {
    ed.setBounds(0, 0, widthPx, heightPx);
    ed.panel().refreshSnapshot();

    const int imgW = juce::roundToInt(static_cast<float>(widthPx) * physScale);
    const int imgH = juce::roundToInt(static_cast<float>(heightPx) * physScale);
    juce::Image img(juce::Image::ARGB, imgW, imgH, true, juce::SoftwareImageType());
    juce::Graphics g(img);
    g.addTransform(juce::AffineTransform::scale(physScale));
    ed.paintEntireComponent(g, false);
    return img;
}

bool savePng(const juce::Image& img, const juce::File& file) {
    file.getParentDirectory().createDirectory();
    file.deleteFile();
    juce::FileOutputStream fos(file);
    if (!fos.openedOk()) return false;
    fos.setPosition(0);
    fos.truncate();
    juce::PNGImageFormat png;
    return png.writeImageToStream(img, fos);
}

bool imagesBitIdentical(const juce::Image& a, const juce::Image& b) {
    if (a.getWidth() != b.getWidth() || a.getHeight() != b.getHeight()) return false;
    juce::Image::BitmapData da(a, juce::Image::BitmapData::readOnly);
    juce::Image::BitmapData db(b, juce::Image::BitmapData::readOnly);
    for (int y = 0; y < a.getHeight(); ++y) {
        if (std::memcmp(da.getLinePointer(y), db.getLinePointer(y), static_cast<size_t>(a.getWidth()) * 4u) != 0) {
            return false;
        }
    }
    return true;
}

void runAllUiInvariants(const juce::File& tempStorage) {
    std::printf("Running OpenAMATC1Shot UI, Gesture, Menu, Wheel, Keybed & QWERTY invariants...\n");

    // Heap-allocate OpenAMAtc1Processor instances (~372 KB each) to stay within Windows' 1 MB default stack.
    auto procOwner = std::make_unique<OpenAMAtc1Processor>();
    auto& proc = *procOwner;
    proc.setTestStorageFolder(tempStorage);
    proc.prepareToPlay(48000.0, 256);

    auto ed = std::make_unique<OpenAMAtc1Editor>(proc);
    ed->setDeterministicSnapshotMode(true);
    ed->panel().setExpanded(true, false);
    ed->setBounds(0, 0, 1440, kExpandedEditorH);
    ed->panel().refreshSnapshot();

    auto& panel = ed->panel();
    const auto& deck = panel.editorDeck();
    const auto& slots = deck.slots();
    const auto& cards = deck.cards();

    check(panel.getBounds() == ed->getLocalBounds().withTrimmedBottom(OpenAMAtc1Editor::kFooterH),
          "Expanded editor reserves exact kFooterH bottom strip below panel");
    panel.setExpanded(false, true);
    check(panel.getBounds() == ed->getLocalBounds().withTrimmedBottom(OpenAMAtc1Editor::kFooterH)
          && ed->getHeight() < kExpandedEditorH,
          "Compact editor resizes cleanly and reserves exact kFooterH bottom strip below panel");
    panel.setExpanded(true, true);
    ed->setBounds(0, 0, 1440, kExpandedEditorH);
    panel.refreshSnapshot();

    // ATC1-c6: the patch browser tooltips show only through a TooltipWindow.
    const auto& editorChildren = ed->getChildren();
    check(std::any_of(editorChildren.begin(), editorChildren.end(),
                      [](juce::Component* c) { return dynamic_cast<juce::TooltipWindow*>(c) != nullptr; }),
          "The editor has a TooltipWindow for the patch browser tooltips");

    // ATC1-c8: each parameter parses back its own value text.
    {
        int textMismatches = 0;
        juce::String firstMismatch;
        for (auto* p : proc.getParameters()) {
            auto* ip = dynamic_cast<juce::AudioParameterInt*>(p);
            if (ip == nullptr) continue;
            for (int v = ip->getRange().getStart(); v <= ip->getRange().getEnd(); ++v) {
                const auto text = p->getText(ip->convertTo0to1(static_cast<float>(v)), 64);
                if (p->getText(p->getValueForText(text), 64) == text) continue;
                if (textMismatches++ == 0) firstMismatch = p->getName(64) + " \"" + text + "\"";
            }
        }
        std::printf("    Host text round trip: %d mismatches (first: %s)\n", textMismatches, firstMismatch.toRawUTF8());
        check(textMismatches == 0, "Every parameter reads back the value text a host shows");
    }

    // ATC1-c9: the master output parses back its own dB text.
    {
        auto* gain = proc.apvts().getParameter("master_gain");
        int gainMismatches = 0;
        for (int i = 0; i <= 1500; ++i) {
            const auto text = gain->getText(gain->convertTo0to1(static_cast<float>(i) * 0.001f), 64);
            if (gain->getText(gain->getValueForText(text), 64) != text) ++gainMismatches;
        }
        std::printf("    Master output text round trip: %d of 1501 mismatches\n", gainMismatches);
        check(gainMismatches == 0, "Master output reads back the dB text a host shows");
    }

    // ATC1-c10 / ATC1-c11 / MidiChannel held-notes regression checks.
    {
        auto& cc = proc.midiCc();
        check(cc.formattedValueText("master_gain").endsWith("dB"), "Enter Value prefills formatted dB text for master_gain");
        check(cc.applyTextValue("master_gain", "0") && std::abs(proc.getUiSnapshot().masterGain - 1.0f) < 0.005f,
              "Entering '0' for master_gain sets 0.0 dB unity (1.0), not mute");
        check(cc.applyTextValue("master_gain", "-0.9 dB") && std::abs(proc.getUiSnapshot().masterGain - 0.90f) < 0.01f,
              "master_gain restores -0.9 dB cleanly");
        check(cc.applyTextValue("osc2_fine", "10") && proc.getUiSnapshot().paramValue(atc1::ParamId::Osc2Fine) == 74,
              "Entering '10' for osc2_fine sets +10 (raw 74)");
        check(cc.applyTextValue("osc2_fine", "0") && proc.getUiSnapshot().paramValue(atc1::ParamId::Osc2Fine) == 64,
              "Entering '0' for osc2_fine sets center 0 (raw 64)");
        check(cc.applyTextValue("osc1_pw", "50") && proc.getUiSnapshot().paramValue(atc1::ParamId::Osc1Pw) == 60,
              "Entering '50' for osc1_pw sets 50% square (raw 60)");

        juce::PopupMenu fineMenu;
        std::vector<float> fineVals;
        cc.addValueMenuItems(fineMenu, "osc2_fine", fineVals);
        const auto* fineParam = proc.apvts().getParameter("osc2_fine");
        const bool hasZeroStop = fineParam != nullptr && std::any_of(fineVals.begin(), fineVals.end(),
            [fineParam](float n) { return fineParam->getText(n, 32) == "0"; });
        check(hasZeroStop, "Bipolar osc2_fine Value submenu includes exact '0' center preset");

        // Front-panel hover tooltips on painted controls (ATC1-c10).
        const auto hoverPad = panel.logicalToComponent(panel.padBounds(atc1::PadVcfFreq).getCentre());
        panel.mouseMove(makeMouseEvent(panel, hoverPad, juce::ModifierKeys()));
        check(panel.getTooltip().contains("VCF Cutoff"), "Front-panel membrane pad exposes hover tooltip");
        const auto hoverCart = panel.logicalToComponent(panel.cartridgeSlotBounds(1).getCentre());
        panel.mouseMove(makeMouseEvent(panel, hoverCart, juce::ModifierKeys()));
        check(panel.getTooltip().contains("Cartridge"), "Front-panel cartridge slot exposes hover tooltip");
        const auto hoverWheel = panel.logicalToComponent(panel.modWheelBounds().getCentre());
        panel.mouseMove(makeMouseEvent(panel, hoverWheel, juce::ModifierKeys()));
        check(panel.getTooltip().contains("Modulation Wheel"), "Front-panel Mod Wheel exposes hover tooltip");
        panel.mouseExit(makeMouseEvent(panel, { -5.0f, -5.0f }, juce::ModifierKeys()));
        check(panel.getTooltip().isEmpty(), "mouseExit clears front-panel tooltip");

        // MidiChannel change clears heldNotesLo_/heldNotesHi_ in the same audio block.
        proc.uiSetParam(atc1::ParamId::MidiChannel, 1);
        pumpAudio(proc, 1, 256);
        juce::MidiBuffer holdCh1;
        holdCh1.addEvent(juce::MidiMessage::noteOn(1, 60, juce::uint8(100)), 0);
        pumpAudio(proc, 1, 256, &holdCh1);
        check(isBitSet(60, proc.heldNotesLo(), proc.heldNotesHi()), "Ch 1 note 60 lit before MidiChannel change");
        proc.uiSetParam(atc1::ParamId::MidiChannel, 2);
        pumpAudio(proc, 1, 256);
        check(proc.heldNotesLo() == 0 && proc.heldNotesHi() == 0,
              "Changing MidiChannel clears heldNotes UI bitmask immediately");
        proc.uiSetParam(atc1::ParamId::MidiChannel, 1);
        pumpAudio(proc, 1, 256);

        // Wave 2: Patch Browser open blocks QWERTY note-play, Escape closes browser cleanly,
        // and closing browser or destroying editor mid-audition releases Note 60 immediately.
        panel.setPatchBrowserVisible(true);
        check(panel.isPatchBrowserVisible(), "Patch Browser opens cleanly");
        panel.keyPressed(juce::KeyPress('Q'));
        panel.keyStateChanged(true);
        pumpAudio(proc, 2, 256);
        check(proc.heldNotesLo() == 0 && proc.heldNotesHi() == 0,
              "Typing while Patch Browser is visible plays zero QWERTY notes");

        panel.triggerBrowserAutoAuditionForTesting();
        pumpAudio(proc, 2, 256);
        check(isBitSet(60, proc.heldNotesLo(), proc.heldNotesHi()),
              "Browser auto-audition triggers Note 60");
        panel.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));
        pumpAudio(proc, 2, 256);
        check(!panel.isPatchBrowserVisible() && proc.heldNotesLo() == 0 && proc.heldNotesHi() == 0,
              "Escape closes Patch Browser and stops in-flight Note 60 audition cleanly");

        {
            auto tmpEd = std::make_unique<OpenAMAtc1Editor>(proc);
            tmpEd->setBounds(0, 0, 1440, kExpandedEditorH);
            tmpEd->panel().setPatchBrowserVisible(true);
            tmpEd->panel().triggerBrowserAutoAuditionForTesting();
            pumpAudio(proc, 2, 256);
            check(isBitSet(60, proc.heldNotesLo(), proc.heldNotesHi()),
                  "Temp editor browser auto-audition triggers Note 60");
            tmpEd.reset();
            pumpAudio(proc, 2, 256);
            check(proc.heldNotesLo() == 0 && proc.heldNotesHi() == 0,
                  "Destroying editor mid-audition releases Note 60 without stranding held voice");
        }

        // Secondary right-button mouseUp during active PitchWheel drag preserves bend; real-OS left mouseUp snaps to 8192.
        const auto pwC = panel.logicalToComponent(panel.pitchWheelBounds().getCentre());
        panel.mouseDown(makeMouseEvent(panel, pwC, juce::ModifierKeys::leftButtonModifier));
        panel.mouseDrag(makeMouseEvent(panel, { pwC.x, pwC.y - 55.0f }, juce::ModifierKeys::leftButtonModifier, 1, pwC));
        pumpAudio(proc, 2, 256);
        check(proc.pitchBendNow() > 0.4f, "PitchWheel drag bends pitch upward");
        panel.mouseUp(makeMouseEvent(panel, { pwC.x, pwC.y - 55.0f }, juce::ModifierKeys::rightButtonModifier, 1, pwC));
        pumpAudio(proc, 2, 256);
        check(proc.pitchBendNow() > 0.4f, "Secondary right-button mouseUp does not snap active PitchWheel drag");
        panel.mouseUp(makeMouseEvent(panel, { pwC.x, pwC.y - 55.0f }, juce::ModifierKeys::leftButtonModifier, 1, pwC));
        pumpAudio(proc, 2, 256);
        check(std::abs(proc.pitchBendNow()) < 1e-4f, "Left-button mouseUp snaps PitchWheel cleanly back to center 8192");

        // Wave 3a: Exhaustive all-parameter getValueForText(getText(norm)) + bare unitless user input ("0", "-6", "+12", "50", "C")
        int quantRoundTripFails = 0;
        for (auto* p : proc.getParameters()) {
            auto* rp = dynamic_cast<juce::RangedAudioParameter*>(p);
            if (rp == nullptr) continue;
            const float norms[5] = { 0.0f, rp->getDefaultValue(), 0.5f, std::clamp(rp->getValueForText("0"), 0.0f, 1.0f), 1.0f };
            const auto range = rp->getNormalisableRange();
            // PulseWidth maps 128 raw steps onto 81 integer % strings (10%..90%), so 1% display step spans up to 2 raw steps.
            const float maxRawDelta = (rp->paramID == "osc1_pw" || rp->paramID == "osc2_pw") ? 2.0f
                : (dynamic_cast<juce::AudioParameterInt*>(p) != nullptr ? 1.0f : 0.025f * (range.end - range.start));
            for (float n : norms) {
                const auto txt = rp->getText(n, 64);
                const float parsedNorm = std::clamp(rp->getValueForText(txt), 0.0f, 1.0f);
                const float origRaw = rp->convertFrom0to1(n);
                const float backRaw = rp->convertFrom0to1(parsedNorm);
                if (rp->getText(parsedNorm, 64) != txt && std::abs(backRaw - origRaw) > maxRawDelta + 1e-3f) {
                    ++quantRoundTripFails;
                }
            }
        }
        check(quantRoundTripFails == 0, "All 78 parameters round-trip min/default/mid/zero/max within 1 quantized display step");

        check(cc.applyTextValue("master_gain", "-6") && std::abs(proc.getUiSnapshot().masterGain - std::pow(10.0f, -6.0f / 20.0f)) < 0.01f,
              "Bare '-6' sets master_gain to -6.0 dB");
        check(cc.applyTextValue("master_gain", "C") && std::abs(proc.getUiSnapshot().masterGain - 1.0f) < 0.005f,
              "Bare 'C' sets master_gain to 0.0 dB unity");
        check(cc.applyTextValue("osc2_fine", "-6") && proc.getUiSnapshot().paramValue(atc1::ParamId::Osc2Fine) == 58,
              "Bare '-6' sets bipolar osc2_fine to -6 (raw 58)");
        check(cc.applyTextValue("osc2_fine", "+12") && proc.getUiSnapshot().paramValue(atc1::ParamId::Osc2Fine) == 76,
              "Bare '+12' sets bipolar osc2_fine to +12 (raw 76)");
        check(cc.applyTextValue("osc2_fine", "C") && proc.getUiSnapshot().paramValue(atc1::ParamId::Osc2Fine) == 64,
              "Bare 'C' sets bipolar osc2_fine to center 0 (raw 64)");
        check(cc.applyTextValue("mw_depth", "-6") && proc.getUiSnapshot().paramValue(atc1::ParamId::ModWheelDepth) == -6,
              "Bare '-6' sets bipolar mw_depth to -6");
        check(cc.applyTextValue("mw_depth", "+12") && proc.getUiSnapshot().paramValue(atc1::ParamId::ModWheelDepth) == 12,
              "Bare '+12' sets bipolar mw_depth to +12");
        check(cc.applyTextValue("mw_depth", "C") && proc.getUiSnapshot().paramValue(atc1::ParamId::ModWheelDepth) == 0,
              "Bare 'C' sets bipolar mw_depth to center 0");
        check(cc.applyTextValue("master_tune", "C") && proc.getUiSnapshot().paramValue(atc1::ParamId::MasterTune) == 0,
              "Bare 'C' sets master_tune to 0 cents");
        check(cc.applyTextValue("osc1_pw", "C") && proc.getUiSnapshot().paramValue(atc1::ParamId::Osc1Pw) == 60,
              "Bare 'C' sets osc1_pw to 50% square (raw 60)");
        cc.resetParamToDefault("master_gain");

        // Wave 3b: Reset to Default clears active MIDI CC override EVEN WHEN APVTS parameter is ALREADY at default!
        {
            const int defCut = atc1::spec(atc1::ParamId::VcfCutoff).defaultVal;
            proc.uiSetParam(atc1::ParamId::VcfCutoff, defCut);
            pumpAudio(proc, 1, 256);
            check(proc.getUiSnapshot().paramValue(atc1::ParamId::VcfCutoff) == defCut,
                  "APVTS vcf_cutoff starts at default value before CC override");
            juce::MidiBuffer ccOv;
            ccOv.addEvent(juce::MidiMessage::controllerEvent(1, 105, 17), 0);
            pumpAudio(proc, 1, 256, &ccOv);
            check(proc.getUiSnapshot().paramValue(atc1::ParamId::VcfCutoff) == 17,
                  "CC 105 overrides vcf_cutoff to 17 while APVTS remains at default");
            check(cc.resetParamToDefault("vcf_cutoff"), "resetParamToDefault('vcf_cutoff') succeeds");
            pumpAudio(proc, 1, 256);
            check(proc.getUiSnapshot().paramValue(atc1::ParamId::VcfCutoff) == defCut,
                  "Reset to Default clears active MIDI CC override even when APVTS was already at default");
        }

        // Wave 3c: Adversarial patch names ("   ", 64-char, punctuation-only) & Patch Browser 0-results + Esc clear
        {
            check(proc.saveCurrentToUserBank("   "), "Whitespace-only patch name saves cleanly with fallback");
            const juce::String long64("Lead_Bass_Arp_Pad_1234567890_ABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789_EXTRA");
            check(proc.saveCurrentToUserBank(long64), "64+ char patch name saves cleanly");
            check(proc.saveCurrentToUserBank("Lead / Bass : * ? \"A>B\""), "Punctuation-heavy patch name saves cleanly");
            check(proc.saveCurrentToUserBank(": * ? / \\ \" < > | ..."), "All-illegal-chars patch name saves cleanly via fallback stem");

            panel.setPatchBrowserVisible(true);
            auto* browser = panel.patchBrowserForTesting();
            check(browser != nullptr, "PatchBrowser instance available");
            if (browser != nullptr) {
                const size_t fullCount = browser->filteredPatches().size();
                check(fullCount > 0, "PatchBrowser initially shows patches");
                browser->setSearchText("zzzz_nonexistent_patch_query_9999");
                check(browser->filteredPatches().empty(), "Unmatched search query yields 0 results cleanly");
                (void)renderPanelImage(*ed, 1440, kExpandedEditorH, 1.0f); // Exercises 0-results paintOverChildren hint
                panel.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));
                check(panel.isPatchBrowserVisible() && browser->searchText().isEmpty()
                      && browser->filteredPatches().size() == fullCount,
                      "First Escape clears non-empty search query and restores full patch list");
                panel.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));
                check(!panel.isPatchBrowserVisible(),
                      "Second Escape with empty search query closes Patch Browser");
            }
            tempStorage.deleteRecursively();
            tempStorage.createDirectory();
            proc.reloadUserBank();
        }

        // Wave 3d: Rapid resize + Deck 4 expand/collapse + 4 cartridges + Browser toggle + concurrent audio/MIDI CC stress
        {
            const float scales[5] = { 0.5f, 0.75f, 1.0f, 1.5f, 2.0f };
            for (int iter = 0; iter < 10; ++iter) {
                const bool exp = (iter % 2) == 0;
                panel.setExpanded(exp, false);
                const float sc = scales[static_cast<size_t>(iter % 5)];
                const int w = juce::roundToInt(1440.0f * sc);
                const int baseH = exp ? kExpandedEditorH : kCompactEditorH;
                const int h = juce::roundToInt(static_cast<float>(baseH) * sc);
                ed->setBounds(0, 0, w, h);
                proc.uiSetParam(atc1::ParamId::CartridgeType, iter % 4);
                panel.setPatchBrowserVisible((iter % 3) == 1);
                juce::MidiBuffer stressMidi;
                stressMidi.addEvent(juce::MidiMessage::noteOn(1, 48 + (iter % 12), juce::uint8(96)), 0);
                stressMidi.addEvent(juce::MidiMessage::controllerEvent(1, 105, (iter * 19) & 127), 32);
                stressMidi.addEvent(juce::MidiMessage::noteOff(1, 48 + (iter % 12)), 192);
                pumpAudio(proc, 1, 256, &stressMidi);
                panel.refreshSnapshot();
            }
            panel.setPatchBrowserVisible(false);
            panel.setExpanded(true, false);
            ed->setBounds(0, 0, 1440, kExpandedEditorH);
            proc.uiSelectProgram(0, 0);
            proc.uiPanic();
            pumpAudio(proc, 2, 256);
        }
    }

    // -------------------------------------------------------------------------
    // 1. Geometry, Uniqueness, Zero-Overlap & Worst-Case Text-Fit
    // -------------------------------------------------------------------------
    check(slots.size() == atc1::kParamCount, "All 77 ParamIds appear in Atc1EditorDeck");

    std::set<int> seenIds;
    for (size_t i = 0; i < slots.size(); ++i) {
        seenIds.insert(static_cast<int>(slots[i].id));
        const int hit = deck.hitTestSlot(slots[i].bounds.getCentre());
        checkFmt(hit == static_cast<int>(i), "hitTestSlot(center) matches slot " + juce::String(int(i)));
    }
    check(seenIds.size() == atc1::kParamCount, "Every ParamId appears exactly once (no duplicates/omissions)");

    int cardOverlaps = 0;
    for (size_t i = 0; i < cards.size(); ++i) {
        for (size_t j = i + 1; j < cards.size(); ++j) {
            if (cards[i].bounds.intersects(cards[j].bounds)) ++cardOverlaps;
        }
    }
    check(cardOverlaps == 0, "Zero pairwise overlap across all 11 editor cards");

    int slotOverlaps = 0;
    for (size_t i = 0; i < slots.size(); ++i) {
        for (size_t j = i + 1; j < slots.size(); ++j) {
            if (slots[i].bounds.reduced(0.5f).intersects(slots[j].bounds.reduced(0.5f))) ++slotOverlaps;
        }
    }
    check(slotOverlaps == 0, "Zero pairwise overlap across all 77 editor control slots");

    // Verify GLOBAL & SYSEX Bank/Patch readout + INIT / RAND / SYX DUMP action buttons have zero overlap & pass text-fit.
    {
        const auto& actions = deck.actionButtons();
        const auto bpRect = deck.bankPatchBounds();
        const auto bpPill = deck.bankPatchPillBounds();
        check(actions.size() == 3, "GLOBAL & SYSEX exposes 3 action buttons (INIT, RAND, SYX DUMP)");
        check(!bpRect.isEmpty() && !bpPill.isEmpty(), "GLOBAL & SYSEX exposes non-empty Bank/Patch readout bounds");

        int utilOverlaps = 0;
        for (const auto& sl : slots) {
            if (bpRect.reduced(0.5f).intersects(sl.bounds.reduced(0.5f))) ++utilOverlaps;
            for (const auto& a : actions) {
                if (a.bounds.reduced(0.5f).intersects(sl.bounds.reduced(0.5f))) ++utilOverlaps;
            }
        }
        for (size_t i = 0; i < actions.size(); ++i) {
            if (bpRect.reduced(0.5f).intersects(actions[i].bounds.reduced(0.5f))) ++utilOverlaps;
            for (size_t j = i + 1; j < actions.size(); ++j) {
                if (actions[i].bounds.reduced(0.5f).intersects(actions[j].bounds.reduced(0.5f))) ++utilOverlaps;
            }
        }
        check(utilOverlaps == 0, "Zero overlap between Bank/Patch readout, 3 GLOBAL action buttons, and 77 slots");

        int utilTextOverflows = 0;
        for (const auto& a : actions) {
            const float w = juce::GlyphArrangement::getStringWidth(atc1ui::Atc1EditorDeck::actionButtonFont(), a.label);
            if (w > a.bounds.getWidth() - 2.0f) {
                std::printf("  TEXT FIT WARN: action '%s' w=%.1f > btnW=%.1f\n", a.label.toRawUTF8(), w, a.bounds.getWidth());
                ++utilTextOverflows;
            }
        }
        for (int b = 0; b < OpenAMAtc1Processor::kTotalBanks; ++b) {
            const auto txt = atc1ui::Atc1EditorDeck::bankPatchReadoutText(b, 127);
            const float w = juce::GlyphArrangement::getStringWidth(atc1ui::Atc1EditorDeck::valuePillFont(), txt);
            if (w > bpPill.getWidth() - 2.0f) {
                std::printf("  TEXT FIT WARN: bankPatch '%s' w=%.1f > pillW=%.1f\n", txt.toRawUTF8(), w, bpPill.getWidth());
                ++utilTextOverflows;
            }
        }
        check(utilTextOverflows == 0, "GLOBAL & SYSEX action buttons and Bank/Patch readout pass text-fit");
    }

    // Worst-case GlyphArrangement text-fit across all 71 slots & 2U 3-digit LED.
    int textOverflows = 0;
    for (const auto& sl : slots) {
        const auto& sp = atc1::spec(sl.id);
        const float lblW = juce::GlyphArrangement::getStringWidth(atc1ui::Atc1EditorDeck::shortLabelFont(), sp.shortLabel);
        if (sp.kind != atc1::ControlKind::Segmented && lblW > sl.bounds.getWidth() + 3.0f) {
            std::printf("  TEXT FIT WARN: shortLabel '%s' w=%.1f > slotW=%.1f\n",
                        sp.shortLabel, lblW, sl.bounds.getWidth());
            ++textOverflows;
        }
        const int step = (sp.maxVal - sp.minVal > 20) ? std::max(1, (sp.maxVal - sp.minVal) / 16) : 1;
        for (int v = sp.minVal; v <= sp.maxVal; v += step) {
            const auto led3 = atc1::formatLed3(sl.id, v);
            if (led3.size() > 3) ++textOverflows;
            if (sp.kind == atc1::ControlKind::Segmented) {
                const float segW = sl.pillBounds.getWidth() / static_cast<float>(std::max(1, sl.segmentCount));
                const float vw = juce::GlyphArrangement::getStringWidth(atc1ui::Atc1EditorDeck::segmentedFont(), atc1::formatValue(sp, v));
                if (vw > segW + 1.5f) {
                    std::printf("  TEXT FIT WARN: seg '%s' val '%s' w=%.1f > segW=%.1f\n",
                                sp.apvtsId, atc1::formatValue(sp, v).c_str(), vw, segW);
                    ++textOverflows;
                }
                continue;
            }
            const float vw = juce::GlyphArrangement::getStringWidth(atc1ui::Atc1EditorDeck::valuePillFont(), atc1::formatValue(sp, v));
            if (vw > sl.pillBounds.getWidth() + 1.5f) {
                std::printf("  TEXT FIT WARN: pill '%s' val '%s' w=%.1f > pillW=%.1f\n",
                            sp.apvtsId, atc1::formatValue(sp, v).c_str(), vw, sl.pillBounds.getWidth());
                ++textOverflows;
            }
        }
    }
    check(textOverflows == 0, "Worst-case GlyphArrangement::getStringWidth passes for all 77 controls + 2U LED");

    // Verify EVERY character produced by formatLed3 and padSelectBannerLed3 has a visible 7-segment glyph!
    int missing7Seg = 0;
    for (const auto& sp : atc1::allParams()) {
        for (int v = sp.minVal; v <= sp.maxVal; ++v) {
            const auto led = atc1::formatLed3(sp.id, v);
            for (char ch : led) {
                const bool badGlyph = (ch == '+' || ch == 'W' || ch == 'w');
                if ((ch != ' ' && atc1ui::sevenSegMaskForChar(ch) == 0u) || badGlyph) {
                    std::printf("  MISSING/BAD 7-SEG GLYPH: '%c' in '%s' (%s)\n", ch, led.c_str(), sp.apvtsId);
                    ++missing7Seg;
                }
            }
        }
    }
    for (int pad = 0; pad < atc1::kNumFrontPads; ++pad) {
        for (int sub = 0; sub < atc1::padSubPressCount(pad); ++sub) {
            if (const char* b = atc1::padSelectBannerLed3(pad, sub)) {
                for (size_t k = 0; b[k] != '\0'; ++k) {
                    const char ch = b[k];
                    if ((ch != ' ' && atc1ui::sevenSegMaskForChar(ch) == 0u)
                        || ch == '+' || ch == 'W' || ch == 'w') {
                        ++missing7Seg;
                    }
                }
            }
        }
    }
    check(missing7Seg == 0, "Every character in formatLed3 & padSelectBannerLed3 is a valid 7-seg glyph (no +/W)");

    // -------------------------------------------------------------------------
    // 2. True EVERY-Control-Slot Mouse Sweep + Strict 1:1 GestureRecorder
    // -------------------------------------------------------------------------
    GestureRecorder rec(proc);
    rec.trackOutsideWrites = true;
    int movedSlots = 0;

    for (size_t i = 0; i < slots.size(); ++i) {
        const auto& sl = slots[i];
        const auto& sp = atc1::spec(sl.id);
        const int before = proc.getUiSnapshot().paramValue(sl.id);
        rec.reset();

        if (sp.kind == atc1::ControlKind::Knob) {
            const auto c = panel.logicalToComponent(sl.knobBounds.getCentre());
            const float dragDir = (before > (sp.minVal + sp.maxVal) / 2) ? 65.0f : -65.0f;
            panel.mouseDown(makeMouseEvent(panel, c, juce::ModifierKeys::leftButtonModifier));
            panel.mouseDrag(makeMouseEvent(panel, { c.x, c.y + dragDir }, juce::ModifierKeys::leftButtonModifier, 1, c));
            panel.mouseUp(makeMouseEvent(panel, { c.x, c.y + dragDir }, juce::ModifierKeys(), 1, c));

            const int after = proc.getUiSnapshot().paramValue(sl.id);
            checkFmt(after != before, "Knob drag moved " + juce::String(sp.apvtsId));
            checkFmt(rec.beginCount == 1 && rec.endCount == 1 && rec.nestedBegins == 0
                     && rec.unmatchedEnds == 0 && rec.writesOutsideGesture == 0,
                     "1:1 gesture on knob " + juce::String(sp.apvtsId));
            if (after != before) ++movedSlots;
            continue;
        }

        if (sp.kind == atc1::ControlKind::Toggle) {
            const auto c = panel.logicalToComponent(sl.pillBounds.getCentre());
            panel.mouseDown(makeMouseEvent(panel, c, juce::ModifierKeys::leftButtonModifier));
            panel.mouseUp(makeMouseEvent(panel, c, juce::ModifierKeys(), 1, c));
            const int after = proc.getUiSnapshot().paramValue(sl.id);
            checkFmt(after != before, "Toggle click flipped " + juce::String(sp.apvtsId));
            checkFmt(rec.beginCount == 1 && rec.endCount == 1 && rec.writesOutsideGesture == 0,
                     "1:1 gesture on toggle " + juce::String(sp.apvtsId));
            if (after != before) ++movedSlots;
            continue;
        }

        if (sp.kind == atc1::ControlKind::Segmented) {
            const int curIdx = before - sp.minVal;
            const int nextIdx = (curIdx + 1) % sl.segmentCount;
            const float segW = sl.pillBounds.getWidth() / static_cast<float>(sl.segmentCount);
            const juce::Point<float> logPt(sl.pillBounds.getX() + (static_cast<float>(nextIdx) + 0.5f) * segW,
                                           sl.pillBounds.getCentreY());
            const auto c = panel.logicalToComponent(logPt);
            panel.mouseDown(makeMouseEvent(panel, c, juce::ModifierKeys::leftButtonModifier));
            panel.mouseUp(makeMouseEvent(panel, c, juce::ModifierKeys(), 1, c));
            const int after = proc.getUiSnapshot().paramValue(sl.id);
            checkFmt(after == sp.minVal + nextIdx, "Segmented click moved " + juce::String(sp.apvtsId));
            checkFmt(rec.beginCount == 1 && rec.endCount == 1 && rec.writesOutsideGesture == 0,
                     "1:1 gesture on segmented " + juce::String(sp.apvtsId));
            if (after != before) ++movedSlots;
            continue;
        }

        // ControlKind::Menu -> test wheel step (1:1 gesture) + popup cancel emits 0 gestures!
        const auto c = panel.logicalToComponent(sl.pillBounds.getCentre());
        juce::MouseWheelDetails wd{};
        wd.deltaY = (before < sp.maxVal) ? 1.0f : -1.0f;
        panel.mouseWheelMove(makeMouseEvent(panel, c, juce::ModifierKeys()), wd);
        const int after = proc.getUiSnapshot().paramValue(sl.id);
        checkFmt(after != before, "Menu wheel step moved " + juce::String(sp.apvtsId));
        checkFmt(rec.beginCount == 1 && rec.endCount == 1 && rec.writesOutsideGesture == 0,
                 "1:1 gesture on menu wheel " + juce::String(sp.apvtsId));
        if (after != before) ++movedSlots;
    }
    check(movedSlots == static_cast<int>(atc1::kParamCount), "Every single one of the 77 editor slots moved via MouseEvent");
    // Restore MidiChannel to 1 and Unison/Poly to 0 after the 77-slot sweep so Ch 1 mono tests below start clean.
    proc.uiSetParam(atc1::ParamId::MidiChannel, 1);
    proc.uiSetParam(atc1::ParamId::UnisonOn, 0);
    proc.uiSetParam(atc1::ParamId::UnisonPoly, 0);
    proc.uiSetParam(atc1::ParamId::UnisonAnalog, 1);
    pumpAudio(proc, 1, 256);

    // Double-click reset + post-double-click drag jitter must NOT snap back.
    {
        size_t cutSlot = 0;
        for (size_t i = 0; i < slots.size(); ++i) {
            if (slots[i].id == atc1::ParamId::VcfCutoff) { cutSlot = i; break; }
        }
        proc.uiSetParam(atc1::ParamId::VcfCutoff, 22);
        panel.refreshSnapshot();
        rec.reset();
        const auto c = panel.logicalToComponent(slots[cutSlot].knobBounds.getCentre());
        panel.mouseDoubleClick(makeMouseEvent(panel, c, juce::ModifierKeys::leftButtonModifier, 2));
        panel.mouseDrag(makeMouseEvent(panel, { c.x, c.y + 40.0f }, juce::ModifierKeys::leftButtonModifier, 2, c));
        panel.mouseUp(makeMouseEvent(panel, { c.x, c.y + 40.0f }, juce::ModifierKeys(), 2, c));
        check(proc.getUiSnapshot().paramValue(atc1::ParamId::VcfCutoff) == atc1::spec(atc1::ParamId::VcfCutoff).defaultVal,
              "Double-click reset holds default even with post-double-click drag jitter");
        check(rec.beginCount == 1 && rec.endCount == 1, "Double-click reset emits exact 1:1 gesture");

        // Scroll wheel at max boundary emits 0 gestures.
        proc.uiSetParam(atc1::ParamId::VcfCutoff, 127);
        panel.refreshSnapshot();
        rec.reset();
        juce::MouseWheelDetails wd{};
        wd.deltaY = 1.0f;
        panel.mouseWheelMove(makeMouseEvent(panel, c, juce::ModifierKeys()), wd);
        check(rec.beginCount == 0 && rec.endCount == 0, "Scroll wheel at boundary is a clean 0-gesture no-op");

        // Mid-drag collapse cleanly closes gesture.
        rec.reset();
        panel.mouseDown(makeMouseEvent(panel, c, juce::ModifierKeys::leftButtonModifier));
        panel.setExpanded(false, false);
        check(rec.beginCount == 1 && rec.endCount == 1 && !rec.anyOpenGesture(),
              "Mid-drag editor collapse cleanly ends active automation gesture");
        panel.setExpanded(true, false);
    }

    // 2U pads + Q-Knob + 1U cartridge bay sweep.
    {
        rec.reset();
        const auto padPt = panel.logicalToComponent(panel.padBounds(atc1::PadVcfRes).getCentre());
        panel.mouseDown(makeMouseEvent(panel, padPt, juce::ModifierKeys::leftButtonModifier));
        panel.mouseUp(makeMouseEvent(panel, padPt, juce::ModifierKeys(), 1, padPt));
        check(proc.getUiSnapshot().activeEditParam == atc1::ParamId::VcfResonance,
              "2U membrane pad selects VCF Resonance for central encoder");

        const int resBefore = proc.getUiSnapshot().paramValue(atc1::ParamId::VcfResonance);
        const auto encPt = panel.logicalToComponent(panel.encoderBounds().getCentre());
        panel.mouseDown(makeMouseEvent(panel, encPt, juce::ModifierKeys::leftButtonModifier));
        panel.mouseDrag(makeMouseEvent(panel, { encPt.x, encPt.y - 50.0f }, juce::ModifierKeys::leftButtonModifier, 1, encPt));
        panel.mouseUp(makeMouseEvent(panel, { encPt.x, encPt.y - 50.0f }, juce::ModifierKeys(), 1, encPt));
        check(proc.getUiSnapshot().paramValue(atc1::ParamId::VcfResonance) != resBefore,
              "2U central Q-Knob drag moves active selected parameter");
        check(rec.beginCount == 1 && rec.endCount == 1, "2U central Q-Knob emits 1:1 gesture");

        // 1U Cartridge Bay clicks switch all 4 cartridges (reset to 0 first so 1->2->3->0 all change).
        proc.uiSetParam(atc1::ParamId::CartridgeType, 0);
        panel.refreshSnapshot();
        for (int cart : { 1, 2, 3, 0 }) {
            rec.reset();
            const auto cp = panel.logicalToComponent(panel.cartridgeSlotBounds(cart).getCentre());
            panel.mouseDown(makeMouseEvent(panel, cp, juce::ModifierKeys::leftButtonModifier));
            panel.mouseUp(makeMouseEvent(panel, cp, juce::ModifierKeys(), 1, cp));
            check(proc.getUiSnapshot().paramValue(atc1::ParamId::CartridgeType) == cart,
                  "1U cartridge slot click switches active cartridge");
            check(rec.beginCount == 1 && rec.endCount == 1, "1U cartridge click emits 1:1 gesture");
        }

        // Deck 2 Front-Panel UNISON Hardware Section: [UNISON], [POLY], [ANALOG] cycle, and VOICES/DETUNE/SPREAD knobs.
        {
            proc.uiSetParam(atc1::ParamId::UnisonOn, 0);
            proc.uiSetParam(atc1::ParamId::UnisonPoly, 0);
            proc.uiSetParam(atc1::ParamId::UnisonAnalog, 1);
            proc.uiSetParam(atc1::ParamId::UnisonVoices, 4);
            proc.uiSetParam(atc1::ParamId::UnisonDetune, 18);
            proc.uiSetParam(atc1::ParamId::UnisonSpread, 100);
            panel.refreshSnapshot();

            rec.reset();
            const auto uPt = panel.logicalToComponent(panel.unisonBtnBounds().getCentre());
            panel.mouseDown(makeMouseEvent(panel, uPt, juce::ModifierKeys::leftButtonModifier));
            panel.mouseUp(makeMouseEvent(panel, uPt, juce::ModifierKeys(), 1, uPt));
            check(proc.getUiSnapshot().paramValue(atc1::ParamId::UnisonOn) == 1
                  && rec.beginCount == 1 && rec.endCount == 1,
                  "Front-panel [UNISON] button toggles UnisonOn with 1:1 gesture");

            rec.reset();
            const auto pPt = panel.logicalToComponent(panel.polyBtnBounds().getCentre());
            panel.mouseDown(makeMouseEvent(panel, pPt, juce::ModifierKeys::leftButtonModifier));
            panel.mouseUp(makeMouseEvent(panel, pPt, juce::ModifierKeys(), 1, pPt));
            check(proc.getUiSnapshot().paramValue(atc1::ParamId::UnisonPoly) == 1
                  && rec.beginCount == 1 && rec.endCount == 1,
                  "Front-panel [POLY] button toggles UnisonPoly with 1:1 gesture");

            // [ANALOG] left-click cycles Analog 60% (1) -> Analog Full (2) -> Classic (0) -> Analog 60% (1).
            const auto aPt = panel.logicalToComponent(panel.analogBtnBounds().getCentre());
            const int kExpectedCycle[3] = { 2, 0, 1 };
            for (int step = 0; step < 3; ++step) {
                rec.reset();
                panel.mouseDown(makeMouseEvent(panel, aPt, juce::ModifierKeys::leftButtonModifier));
                panel.mouseUp(makeMouseEvent(panel, aPt, juce::ModifierKeys(), 1, aPt));
                check(proc.getUiSnapshot().paramValue(atc1::ParamId::UnisonAnalog) == kExpectedCycle[step]
                      && rec.beginCount == 1 && rec.endCount == 1,
                      "Front-panel [ANALOG] button cycles Analog 60% -> Analog Full -> Classic -> Analog 60%");
            }

            // Right-click on [ANALOG] opens Model/Body/Vintage popup menu without mutating UnisonAnalog.
            panel.mouseDown(makeMouseEvent(panel, aPt, juce::ModifierKeys::rightButtonModifier));
            juce::PopupMenu::dismissAllActiveMenus();
            check(proc.getUiSnapshot().paramValue(atc1::ParamId::UnisonAnalog) == 1,
                  "Right-click on front-panel [ANALOG] opens menu without changing model");

            // Drag all 3 front-panel UNISON knobs (VOICES, DETUNE, SPREAD) and verify 1:1 gesture.
            const atc1::ParamId kUniKnobs[3] = {
                atc1::ParamId::UnisonVoices, atc1::ParamId::UnisonDetune, atc1::ParamId::UnisonSpread
            };
            for (int k = 0; k < 3; ++k) {
                const int before = proc.getUiSnapshot().paramValue(kUniKnobs[k]);
                const auto& sp = atc1::spec(kUniKnobs[k]);
                const float dy = (before > (sp.minVal + sp.maxVal) / 2) ? 65.0f : -65.0f;
                const auto kp = panel.logicalToComponent(panel.unisonKnobBounds(k).getCentre());
                rec.reset();
                panel.mouseDown(makeMouseEvent(panel, kp, juce::ModifierKeys::leftButtonModifier));
                panel.mouseDrag(makeMouseEvent(panel, { kp.x, kp.y + dy }, juce::ModifierKeys::leftButtonModifier, 1, kp));
                panel.mouseUp(makeMouseEvent(panel, { kp.x, kp.y + dy }, juce::ModifierKeys(), 1, kp));
                check(proc.getUiSnapshot().paramValue(kUniKnobs[k]) != before
                      && rec.beginCount == 1 && rec.endCount == 1 && rec.writesOutsideGesture == 0,
                      "Front-panel UNISON knob drag moves value with 1:1 gesture");
            }

            proc.uiSetParam(atc1::ParamId::UnisonOn, 0);
            proc.uiSetParam(atc1::ParamId::UnisonPoly, 0);
            panel.refreshSnapshot();
        }
    }

    // -------------------------------------------------------------------------
    // 3. Unified Menu (Right-click + Alt-click), Lock Param, 34 CCs & State
    // -------------------------------------------------------------------------
    {
        rec.trackOutsideWrites = false;
        // EDITOR toggle ignores Right-click & Alt-click.
        const auto edPt = panel.logicalToComponent(panel.editorToggleBounds().getCentre());
        panel.mouseDown(makeMouseEvent(panel, edPt, juce::ModifierKeys::rightButtonModifier));
        check(panel.isExpanded(), "EDITOR toggle ignores Right-click");
        panel.mouseDown(makeMouseEvent(panel, edPt, juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::altModifier));
        check(panel.isExpanded(), "EDITOR toggle ignores Alt-click");
        check(OpenAMAtc1Editor::computeFittedWidth(1440, 1440.0f, static_cast<float>(kExpandedEditorH), { 0, 0, 1280, 720 }) <= 1248,
              "computeFittedWidth clamps expanded editor cleanly to display work area");

        // Right-click & Alt-click on toggle slot do NOT toggle value!
        size_t togSlot = 0;
        for (size_t i = 0; i < slots.size(); ++i) {
            if (slots[i].id == atc1::ParamId::Osc1Tri) { togSlot = i; break; }
        }
        const int triBefore = proc.getUiSnapshot().paramValue(atc1::ParamId::Osc1Tri);
        const auto tp = panel.logicalToComponent(slots[togSlot].pillBounds.getCentre());
        panel.mouseDown(makeMouseEvent(panel, tp, juce::ModifierKeys::rightButtonModifier));
        juce::PopupMenu::dismissAllActiveMenus();
        check(proc.getUiSnapshot().paramValue(atc1::ParamId::Osc1Tri) == triBefore,
              "Right-click opens unified menu without toggling control");
        panel.mouseDown(makeMouseEvent(panel, tp, juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::altModifier));
        juce::PopupMenu::dismissAllActiveMenus();
        check(proc.getUiSnapshot().paramValue(atc1::ParamId::Osc1Tri) == triBefore,
              "Alt-click opens unified menu without toggling control");

        // A pad with 2 functions opens its menu at the pad, not at the panel edge.
        auto& desktop = juce::Desktop::getInstance();
        const int windowsBefore = desktop.getNumComponents();
        const auto invBounds = panel.padBounds(atc1::PadInvert);
        panel.mouseDown(makeMouseEvent(panel, panel.logicalToComponent(invBounds.getCentre()), juce::ModifierKeys::rightButtonModifier));
        const int menuX = desktop.getNumComponents() > windowsBefore
            ? desktop.getComponent(desktop.getNumComponents() - 1)->getScreenX() : -1;
        juce::PopupMenu::dismissAllActiveMenus();
        const int padX = juce::roundToInt(panel.localPointToGlobal(panel.logicalToComponent(invBounds.getTopLeft())).x);
        std::printf("    INVERT pad menu x %d, pad x %d\n", menuX, padX);
        check(std::abs(menuX - padX) <= 2, "Pad menu with 2 functions opens at the pad");

        // ATC1-c7: in Patch Play Mode, the encoder steps programs and has no parameter menu.
        const auto encPt = panel.logicalToComponent(panel.encoderBounds().getCentre());
        proc.uiPressPad(atc1::PadExitBank);
        panel.refreshSnapshot();
        const int windowsBeforeProgram = desktop.getNumComponents();
        panel.mouseDown(makeMouseEvent(panel, encPt, juce::ModifierKeys::rightButtonModifier));
        panel.mouseDown(makeMouseEvent(panel, encPt, juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::altModifier));
        const int programSelectMenus = desktop.getNumComponents() - windowsBeforeProgram;
        juce::PopupMenu::dismissAllActiveMenus();
        proc.uiPressPad(atc1::PadVcfFreq);
        panel.refreshSnapshot();
        const int windowsBeforeParam = desktop.getNumComponents();
        panel.mouseDown(makeMouseEvent(panel, encPt, juce::ModifierKeys::rightButtonModifier));
        const int parameterMenus = desktop.getNumComponents() - windowsBeforeParam;
        juce::PopupMenu::dismissAllActiveMenus();
        std::printf("    Encoder menus: %d in Patch Play Mode, %d with VCF freq selected\n", programSelectMenus, parameterMenus);
        check(programSelectMenus == 0 && parameterMenus > 0, "Encoder opens a menu only when it edits a parameter");

        // Pre-seeded 35 native CCs check (1996 manual p. 16, including CC 74 X-Mod Amount).
        int seededCount = 0;
        for (const auto& s : atc1::allParams()) {
            if (s.nativeCc != atc1::kNoCc && proc.midiCc().assignment(s.apvtsId) == static_cast<int>(s.nativeCc)) {
                ++seededCount;
            }
        }
        check(seededCount == 35, "All 35 verified native ATC-1 CCs are pre-seeded in MidiCcMapping");

        // Lock Param preserves value across Program Change, Bank Change, SysEx load & Randomize,
        // while allowing direct UI edit & incoming MIDI CC.
        proc.uiSetParam(atc1::ParamId::VcfCutoff, 111);
        proc.midiCc().setLocked("vcf_cutoff", true);
        proc.uiSelectProgram(0, 12);
        check(proc.getUiSnapshot().paramValue(atc1::ParamId::VcfCutoff) == 111, "Lock Param survives Program Change");
        proc.uiSelectBank(2);
        check(proc.getUiSnapshot().paramValue(atc1::ParamId::VcfCutoff) == 111, "Lock Param survives Bank Change");
        const auto syx = atc1::encodeSingleSysex(atc1::makeInitPatch(0));
        proc.loadSysexBytes(syx.data(), syx.size(), true);
        check(proc.getUiSnapshot().paramValue(atc1::ParamId::VcfCutoff) == 111, "Lock Param survives SysEx load");
        proc.uiRandomizePatch(0x123456u);
        check(proc.getUiSnapshot().paramValue(atc1::ParamId::VcfCutoff) == 111, "Lock Param survives Randomize");
        proc.uiSetParam(atc1::ParamId::VcfCutoff, 93);
        check(proc.getUiSnapshot().paramValue(atc1::ParamId::VcfCutoff) == 93, "Locked Param still allows direct UI edit");

        // Incoming CC moves effective value & remapping avoids double-triggering.
        proc.midiCc().assignCc("vcf_cutoff", -1); // Explicitly Unassigned
        proc.midiCc().startLearn("vcf_res");
        check(proc.midiCc().isLearning("vcf_res")
              && proc.midiCc().learningDisplayName() == "VCF Resonance"
              && proc.getUiSnapshot().learningParamName == "VCF Resonance",
              "MIDI Learn arms vcf_res with friendly display name in UiSnapshot");
        {
            // Channel mode messages (CC 120/121/123) must NOT hijack armed MIDI Learn AND must still execute Panic/AllNotesOff!
            juce::MidiBuffer holdNote;
            holdNote.addEvent(juce::MidiMessage::noteOn(1, 60, juce::uint8(100)), 0);
            pumpAudio(proc, 1, 256, &holdNote);
            check(isBitSet(60, proc.heldNotesLo(), proc.heldNotesHi()), "Note 60 held while MIDI Learn is armed");

            juce::MidiBuffer modeCcs;
            modeCcs.addEvent(juce::MidiMessage::controllerEvent(1, 121, 0), 0);
            modeCcs.addEvent(juce::MidiMessage::controllerEvent(1, 123, 0), 4);
            modeCcs.addEvent(juce::MidiMessage::controllerEvent(1, 120, 0), 8);
            pumpAudio(proc, 1, 256, &modeCcs);
            check(proc.midiCc().isLearning("vcf_res") && proc.heldNotesLo() == 0 && proc.heldNotesHi() == 0,
                  "CC 120/121/123 execute panic/all-notes-off without hijacking armed MIDI Learn");

            juce::MidiBuffer ccMidi;
            ccMidi.addEvent(juce::MidiMessage::controllerEvent(1, 105, 90), 0);
            pumpAudio(proc, 1, 256, &ccMidi);
        }
        check(!proc.midiCc().isLearning() && proc.midiCc().assignment("vcf_res") == 105,
              "MIDI Learn binds CC 105 to vcf_res");
        check(proc.midiCc().flushHostNotification() && !proc.midiCc().flushHostNotification(),
              "flushHostNotification() fires once after MIDI Learn capture");
        check(proc.midiCc().assignment("vcf_cutoff") == -1, "Explicitly Unassigned vcf_cutoff stays unassigned");
        check(proc.getUiSnapshot().paramValue(atc1::ParamId::VcfCutoff) == 93,
              "Remapped CC 105 does NOT double-trigger vcf_cutoff");
        check(proc.getUiSnapshot().paramValue(atc1::ParamId::VcfResonance) == 90,
              "Remapped CC 105 visibly updates vcf_res effective value in UiSnapshot");

        // MIDI Learn also captures CC 64 and MIDI Unlearn restores APVTS value.
        {
            const int prevTrack = proc.getUiSnapshot().paramValue(atc1::ParamId::VcfKeytrack);
            proc.midiCc().startLearn("vcf_track");
            juce::MidiBuffer cc64Midi;
            cc64Midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 111), 0);
            pumpAudio(proc, 1, 256, &cc64Midi);
            check(!proc.midiCc().isLearning() && proc.midiCc().assignment("vcf_track") == 64
                  && proc.getUiSnapshot().paramValue(atc1::ParamId::VcfKeytrack) == 111
                  && proc.midiCc().flushHostNotification(),
                  "MIDI Learn captures and immediately applies CC 64 with host notification");
            proc.midiCc().assignCc("vcf_track", -1);
            pumpAudio(proc, 1, 256);
            check(proc.midiCc().assignment("vcf_track") == -1
                  && proc.getUiSnapshot().paramValue(atc1::ParamId::VcfKeytrack) == prevTrack,
                  "MIDI Unlearn clears CC 64 binding and restores APVTS value");

            // Editor-anchored MIDI Learn banner attaches to OpenAMAtc1Editor and Escape cancels cleanly.
            const int kidsBefore = ed->getNumChildComponents();
            proc.midiCc().startLearn("vcf_track", &panel);
            check(proc.midiCc().isLearning("vcf_track") && ed->getNumChildComponents() == kidsBefore + 1,
                  "MIDI Learn banner attaches to OpenAMAtc1Editor from Atc1Panel anchor");
            check(panel.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey))
                  && !proc.midiCc().isLearning()
                  && ed->getNumChildComponents() == kidsBefore,
                  "Escape cancels MIDI Learn and detaches banner cleanly");
        }

        // Clicking a MIDI-CC-overridden knob must NOT snap back to the stale APVTS value!
        {
            size_t resSlot = 0;
            for (size_t i = 0; i < slots.size(); ++i) {
                if (slots[i].id == atc1::ParamId::VcfResonance) { resSlot = i; break; }
            }
            panel.refreshSnapshot();
            const auto rc = panel.logicalToComponent(slots[resSlot].knobBounds.getCentre());
            panel.mouseDown(makeMouseEvent(panel, rc, juce::ModifierKeys::leftButtonModifier));
            panel.mouseUp(makeMouseEvent(panel, rc, juce::ModifierKeys(), 1, rc));
            check(proc.getUiSnapshot().paramValue(atc1::ParamId::VcfResonance) == 90,
                  "Clicking a MIDI-CC-overridden knob preserves CC value without snapping back");
        }

        // Hardened state round-trip: dirty APVTS flush (WITHOUT processBlock!), Unassigned CC, Learned CC, Lock, editorExpanded sync!
        proc.uiSetParam(atc1::ParamId::Osc1Pw, 77);
        proc.setEditorExpanded(false);
        juce::MemoryBlock stateBlob;
        proc.getStateInformation(stateBlob);

        auto proc2Owner = std::make_unique<OpenAMAtc1Processor>();
        auto& proc2 = *proc2Owner;
        proc2.setTestStorageFolder(tempStorage);
        proc2.prepareToPlay(48000.0, 256);
        auto ed2 = std::make_unique<OpenAMAtc1Editor>(proc2);
        ed2->panel().setExpanded(true, false);
        proc2.setStateInformation(stateBlob.getData(), static_cast<int>(stateBlob.getSize()));
        ed2->panel().refreshSnapshot();

        check(proc2.getUiSnapshot().paramValue(atc1::ParamId::Osc1Pw) == 77,
              "Dirty APVTS edit survives getStateInformation/setStateInformation without processBlock");
        check(proc2.midiCc().assignment("vcf_cutoff") == -1,
              "Explicitly Unassigned CC survives state round-trip (ccMapSeeded respected)");
        check(proc2.midiCc().assignment("vcf_res") == 105,
              "Learned CC binding survives state round-trip");
        check(proc2.midiCc().isLocked("vcf_cutoff"),
              "Lock Param state survives state round-trip");
        check(!ed2->panel().isExpanded(),
              "Open editor syncs editorExpanded from setStateInformation inside refreshSnapshot()");

        proc.midiCc().setLocked("vcf_cutoff", false);
        proc.midiCc().assignCc("vcf_cutoff", 105);
        proc.midiCc().assignCc("vcf_res", 106);
        proc.setEditorExpanded(true);
        panel.setExpanded(true, false);

        // 3b. Headless MIDI Program Change, Bank Select (CC 0 + CC 32), Post-PC CC preservation, Live SysEx & Bank SysEx Tx.
        {
            auto headlessOwner = std::make_unique<OpenAMAtc1Processor>();
            auto& headless = *headlessOwner;
            headless.setTestStorageFolder(tempStorage);
            headless.prepareToPlay(48000.0, 256);

            // NO editor open: CC 32 = 3 (Bank 4: 303), PC 5 -> getStateInformation -> restore!
            constexpr int kBank303 = OpenAMAtc1Processor::kFirstFactoryBankIndex + 2;
            juce::MidiBuffer pcBuf;
            pcBuf.addEvent(juce::MidiMessage::controllerEvent(1, 32, kBank303), 0);
            pcBuf.addEvent(juce::MidiMessage::programChange(1, 5), 4);
            pumpAudio(headless, 2, 256, &pcBuf);

            juce::MemoryBlock headlessBlob;
            headless.getStateInformation(headlessBlob);

            auto restoredOwner = std::make_unique<OpenAMAtc1Processor>();
            auto& restored = *restoredOwner;
            restored.setTestStorageFolder(tempStorage);
            restored.prepareToPlay(48000.0, 256);
            restored.setStateInformation(headlessBlob.getData(), static_cast<int>(headlessBlob.getSize()));
            const auto rSnap = restored.getUiSnapshot();
            check(rSnap.activeBank == kBank303 && rSnap.activeSlot == 5 && rSnap.paramValue(atc1::ParamId::CartridgeType) == 2,
                  "Headless MIDI Program Change (no editor open) survives getStateInformation/setStateInformation");

            // Strict ATC-1 Bank Select requires CC 0 == 0: CC 0 = 2 must NOT change bank!
            {
                juce::MidiBuffer toBank0;
                toBank0.addEvent(juce::MidiMessage::controllerEvent(1, 0, 0), 0);
                toBank0.addEvent(juce::MidiMessage::controllerEvent(1, 32, 0), 2);
                toBank0.addEvent(juce::MidiMessage::programChange(1, 1), 4);
                pumpAudio(headless, 1, 256, &toBank0);
                check(headless.getUiSnapshot().activeBank == 0, "CC 0 = 0, CC 32 = 0 selects Bank 1");

                juce::MidiBuffer badMsb;
                badMsb.addEvent(juce::MidiMessage::controllerEvent(1, 0, 2), 0);
                badMsb.addEvent(juce::MidiMessage::controllerEvent(1, 32, 2), 2);
                badMsb.addEvent(juce::MidiMessage::programChange(1, 3), 4);
                pumpAudio(headless, 1, 256, &badMsb);
                check(headless.getUiSnapshot().activeBank == 0 && headless.getUiSnapshot().activeSlot == 3,
                      "Strict Bank Select ignores non-zero CC 0 (does not select Bank 3)");

                // Intervening CC between CC 0 = 0 and CC 32 = 2 cancels the Bank Select pair.
                juce::MidiBuffer brokenPair;
                brokenPair.addEvent(juce::MidiMessage::controllerEvent(1, 0, 0), 0);
                brokenPair.addEvent(juce::MidiMessage::controllerEvent(1, 105, 64), 2);
                brokenPair.addEvent(juce::MidiMessage::controllerEvent(1, 32, 2), 4);
                brokenPair.addEvent(juce::MidiMessage::programChange(1, 4), 6);
                pumpAudio(headless, 1, 256, &brokenPair);
                check(headless.getUiSnapshot().activeBank == 0,
                      "Intervening CC between CC 0 and CC 32 cancels Bank Select");
            }

            // MIDI PC followed by CC 105 = 120 & CC 7 = 42 before getUiSnapshot() must preserve overrides
            // without baking them into APVTS, so CC 121 cleanly restores Patch #10's original values!
            const int pc10OrigCutoff = headless.getUiSnapshot().paramValue(atc1::ParamId::VcfCutoff);
            (void)pc10OrigCutoff;
            headless.uiSelectProgram(2, 10);
            const int expectedPc10Cut = headless.getUiSnapshot().paramValue(atc1::ParamId::VcfCutoff);
            const int expectedPc10Vol = headless.getUiSnapshot().paramValue(atc1::ParamId::PatchVolume);
            headless.uiSelectProgram(0, 0);
            pumpAudio(headless, 1, 256);

            juce::MidiBuffer pcThenCc;
            pcThenCc.addEvent(juce::MidiMessage::controllerEvent(1, 32, 2), 0);
            pcThenCc.addEvent(juce::MidiMessage::programChange(1, 10), 2);
            pcThenCc.addEvent(juce::MidiMessage::controllerEvent(1, 105, 120), 16);
            pcThenCc.addEvent(juce::MidiMessage::controllerEvent(1, 7, 42), 20);
            pumpAudio(headless, 2, 256, &pcThenCc);
            const auto postPcCcSnap = headless.getUiSnapshot();
            check(postPcCcSnap.paramValue(atc1::ParamId::VcfCutoff) == 120
                  && postPcCcSnap.paramValue(atc1::ParamId::PatchVolume) == 42
                  && headless.midiCc().hasOverride("vcf_cutoff")
                  && headless.midiCc().hasOverride("patch_vol"),
                  "MIDI CCs arriving after audio-thread Program Change remain runtime overrides on reconciliation");

            juce::MidiBuffer resetPostPcCc;
            resetPostPcCc.addEvent(juce::MidiMessage::controllerEvent(1, 121, 0), 0);
            pumpAudio(headless, 2, 256, &resetPostPcCc);
            const auto afterRstPcSnap = headless.getUiSnapshot();
            check(afterRstPcSnap.paramValue(atc1::ParamId::VcfCutoff) == 120
                  && afterRstPcSnap.paramValue(atc1::ParamId::PatchVolume) == 42
                  && headless.midiCc().hasOverride("vcf_cutoff")
                  && headless.midiCc().hasOverride("patch_vol"),
                  "CC 121 (MIDI 1.0 RP-015) preserves CC 105 / CC 7 overrides instead of wiping them");
            headless.midiCc().clearOverride("vcf_cutoff");
            headless.midiCc().clearOverride("patch_vol");
            pumpAudio(headless, 1, 256);
            check(headless.getUiSnapshot().paramValue(atc1::ParamId::VcfCutoff) == expectedPc10Cut
                  && headless.getUiSnapshot().paramValue(atc1::ParamId::PatchVolume) == expectedPc10Vol,
                  "Clearing runtime CC overrides restores PC patch APVTS values (never baked overrides)");

            // Headless audio-thread Live SysEx -> CC 102 override -> CC 121 BEFORE getUiSnapshot()
            // must restore to the Live SysEx patch's silent Mix1=0, NOT stale pre-SysEx APVTS Mix1=120!
            {
                headless.uiInitPatch();
                headless.uiSetParam(atc1::ParamId::Osc1Saw, 1);
                headless.uiSetParam(atc1::ParamId::Mix1, 120);
                headless.uiSetParam(atc1::ParamId::Mix2, 0);
                headless.uiSetParam(atc1::ParamId::NoiseLevel, 0);
                headless.uiSetParam(atc1::ParamId::VcfCutoff, 110);
                headless.uiSetParam(atc1::ParamId::Env2Attack, 0);
                headless.uiSetParam(atc1::ParamId::Env2Sustain, 127);
                headless.uiSetParam(atc1::ParamId::PatchVolume, 115);
                pumpAudio(headless, 2, 256);

                atc1::Patch silentSyx = atc1::makeInitPatch(0);
                silentSyx.set(atc1::ParamId::Mix1, 0);
                silentSyx.set(atc1::ParamId::Mix2, 0);
                silentSyx.set(atc1::ParamId::NoiseLevel, 0);
                silentSyx.set(atc1::ParamId::VcfCutoff, 110);
                silentSyx.set(atc1::ParamId::Env2Attack, 0);
                silentSyx.set(atc1::ParamId::Env2Sustain, 127);
                const auto silentSyxVec = atc1::encodeSingleSysex(silentSyx);

                juce::MidiBuffer syxThenCc;
                syxThenCc.addEvent(juce::MidiMessage::createSysExMessage(silentSyxVec.data() + 1, static_cast<int>(silentSyxVec.size() - 2)), 0);
                syxThenCc.addEvent(juce::MidiMessage::noteOn(1, 60, juce::uint8(110)), 2);
                syxThenCc.addEvent(juce::MidiMessage::controllerEvent(1, 102, 120), 4);
                const auto loudOverride = pumpAudio(headless, 6, 256, &syxThenCc);

                // Deliberately do NOT call getUiSnapshot() before checking CC 121 & clearing override!
                juce::MidiBuffer headlessRst;
                headlessRst.addEvent(juce::MidiMessage::controllerEvent(1, 121, 0), 0);
                const auto afterCc121 = pumpAudio(headless, 4, 256, &headlessRst);
                check(afterCc121.rms > 0.02, "Headless CC 121 (RP-015) preserves CC 102 override");

                headless.midiCc().clearOverride("mix_1");
                const auto silentRestored = pumpAudio(headless, 8, 256);
                check(loudOverride.rms > 0.02 && silentRestored.rms < 0.002,
                      "Clearing mix_1 override before UI poll restores audio-thread Live SysEx Mix1=0, not stale APVTS");
                headless.uiPanic();
                pumpAudio(headless, 2, 256);
            }

            // Live incoming official 00 00 00 01 single-patch MIDI SysEx updates UI & saved state!
            atc1::Patch liveSyx = atc1::makeInitPatch(3);
            liveSyx.set(atc1::ParamId::VcfCutoff, 117);
            liveSyx.set(atc1::ParamId::VcfResonance, 83);
            const auto syxVec = atc1::encodeSingleSysex(liveSyx);
            check(syxVec[5] == 0x00u && syxVec[8] == 0x01u,
                  "Live SysEx uses verified official 00 00 00 01 single-patch header");
            juce::MidiBuffer syxIn;
            syxIn.addEvent(juce::MidiMessage::createSysExMessage(syxVec.data() + 1, static_cast<int>(syxVec.size() - 2)), 0);
            pumpAudio(headless, 2, 256, &syxIn);
            const auto syxSnap = headless.getUiSnapshot();
            check(syxSnap.paramValue(atc1::ParamId::VcfCutoff) == 117
                  && syxSnap.paramValue(atc1::ParamId::VcfResonance) == 83
                  && syxSnap.paramValue(atc1::ParamId::CartridgeType) == 3
                  && syxSnap.patchName == "Live SysEx",
                  "Live incoming official 00 00 00 01 MIDI SysEx reconciles into APVTS & names patch 'Live SysEx'");

#if JUCE_MAC
            // Live macOS CoreMIDI virtual-endpoint SysEx loopback (74-byte single + 8,202-byte bank).
            {
                struct CoreMidiSink final : juce::MidiInputCallback {
                    juce::SpinLock lock;
                    std::vector<std::vector<uint8_t>> received;
                    void handleIncomingMidiMessage(juce::MidiInput*, const juce::MidiMessage& msg) override {
                        if (!msg.isSysEx()) return;
                        const juce::SpinLock::ScopedLockType g(lock);
                        received.emplace_back(msg.getRawData(), msg.getRawData() + msg.getRawDataSize());
                    }
                } sink;

                const juce::String devName = "OpenAM-ATC1-TestLoop-" + juce::String(juce::Time::currentTimeMillis() & 0xFFFF);
                auto vIn = juce::MidiInput::createNewDevice(devName, &sink);
                if (vIn != nullptr) {
                    vIn->start();
                    std::unique_ptr<juce::MidiOutput> vOut;
                    for (int attempt = 0; attempt < 25 && vOut == nullptr; ++attempt) {
                        for (const auto& info : juce::MidiOutput::getAvailableDevices()) {
                            if (info.name == devName) {
                                vOut = juce::MidiOutput::openDevice(info.identifier);
                                break;
                            }
                        }
                        if (vOut == nullptr) juce::Thread::sleep(20);
                    }
                    if (vOut != nullptr) {
                        atc1::Patch cmPatch = atc1::makeInitPatch(1);
                        cmPatch.set(atc1::ParamId::VcfCutoff, 91);
                        cmPatch.set(atc1::ParamId::SemFilterMode, 1); // BP via byte 56
                        const auto cmSingle = atc1::encodeSingleSysex(cmPatch);
                        vOut->sendMessageNow(juce::MidiMessage(cmSingle.data(), static_cast<int>(cmSingle.size())));

                        std::array<atc1::Patch, atc1::kBankPatchCount> cmBank{};
                        for (auto& bp : cmBank) bp = atc1::makeInitPatch(0);
                        cmBank[0] = cmPatch;
                        const auto cmBankBytes = atc1::encodeBankSysex(cmBank);
                        vOut->sendMessageNow(juce::MidiMessage(cmBankBytes.data(), static_cast<int>(cmBankBytes.size())));

                        bool gotSingle = false;
                        bool gotBank = false;
                        std::vector<uint8_t> rxSingle;
                        for (int wait = 0; wait < 75 && (!gotSingle || !gotBank); ++wait) {
                            juce::Thread::sleep(20);
                            const juce::SpinLock::ScopedLockType g(sink.lock);
                            for (const auto& m : sink.received) {
                                if (m.size() == cmSingle.size() && m == cmSingle) {
                                    gotSingle = true;
                                    rxSingle = m;
                                }
                                if (m.size() == cmBankBytes.size() && m == cmBankBytes) {
                                    gotBank = true;
                                }
                            }
                        }
                        check(gotSingle && gotBank,
                              "macOS CoreMIDI virtual loopback delivers 74B single + 8,202B bank SysEx bit-for-bit");
                        if (gotSingle) {
                            juce::MidiBuffer cmBuf;
                            cmBuf.addEvent(juce::MidiMessage::createSysExMessage(
                                rxSingle.data() + 1, static_cast<int>(rxSingle.size() - 2)), 0);
                            pumpAudio(headless, 2, 256, &cmBuf);
                            const auto cmSnap = headless.getUiSnapshot();
                            check(cmSnap.paramValue(atc1::ParamId::VcfCutoff) == 91
                                  && cmSnap.paramValue(atc1::ParamId::CartridgeType) == 1
                                  && cmSnap.paramValue(atc1::ParamId::SemFilterMode) == 1,
                                  "CoreMIDI loopback single-patch SysEx auditions cleanly in OpenAMAtc1Processor");
                        }
                    }
                    vIn->stop();
                }
            }
#endif

            // Native .atc1 preset save preserves ALL plugin extensions on User Bank reload!
            headless.uiSetParam(atc1::ParamId::CartridgeType, 1);
            headless.uiSetParam(atc1::ParamId::SemFilterMode, 2);
            headless.uiSetParam(atc1::ParamId::ExtInThru, 1);
            headless.uiSetParam(atc1::ParamId::Accent303, 88);
            headless.uiSetParam(atc1::ParamId::NotePriority, 2);
            headless.uiSetParam(atc1::ParamId::ModWheelDepth, -50);
            headless.uiSetParam(atc1::ParamId::Lfo1KeySync, 1);
            check(headless.saveCurrentToUserBank("Test Sem Ext"), "Native .atc1 saveCurrentToUserBank succeeds");
            headless.uiSelectProgram(OpenAMAtc1Processor::kUserBankIndex, 0);
            const auto uSnap = headless.getUiSnapshot();
            check(uSnap.paramValue(atc1::ParamId::CartridgeType) == 1
                  && uSnap.paramValue(atc1::ParamId::SemFilterMode) == 2
                  && uSnap.paramValue(atc1::ParamId::ExtInThru) == 1
                  && uSnap.paramValue(atc1::ParamId::Accent303) == 88
                  && uSnap.paramValue(atc1::ParamId::NotePriority) == 2
                  && uSnap.paramValue(atc1::ParamId::ModWheelDepth) == -50
                  && uSnap.paramValue(atc1::ParamId::Lfo1KeySync) == 1,
                  "Native .atc1 User Bank preset preserves cartridge, SEM mode, EXT IN, 303 Accent & extensions");

            // ZIP import with __MACOSX AppleDouble junk skips junk & loads valid patch cleanly!
            {
                const auto zipFile = tempStorage.getChildFile("test_macos_pack.zip");
                const auto junkFile = tempStorage.getChildFile("junk_tmp.syx");
                const auto realFile = tempStorage.getChildFile("real_tmp.syx");
                const uint8_t junkBytes[16] = { 0x00, 0x05, 0x16, 0x07, 1, 2, 3, 4 };
                junkFile.replaceWithData(junkBytes, sizeof(junkBytes));
                realFile.replaceWithData(syxVec.data(), syxVec.size());
                juce::ZipFile::Builder zb;
                zb.addFile(junkFile, 0, "__MACOSX/._real_tmp.syx");
                zb.addFile(realFile, 0, "nested/real_tmp.syx");
                {
                    juce::FileOutputStream zos(zipFile);
                    zb.writeToStream(zos, nullptr);
                }
                junkFile.deleteFile();
                realFile.deleteFile();

                juce::Array<juce::File> toImport;
                toImport.add(zipFile);
                juce::String sum;
                const bool impOk = headless.importSysexOrMidiFiles(toImport, sum);
                check(impOk && headless.getUiSnapshot().paramValue(atc1::ParamId::VcfCutoff) == 117,
                      "ZIP import skips __MACOSX AppleDouble entries and auditions nested valid .syx");
            }

            // Armed SAVE + EXIT/BANK only cancels SAVE; Hold SAVE + EXIT/BANK emits 8,202-byte bank SysEx.
            headless.uiPressPad(atc1::PadSave);
            headless.uiPressPad(atc1::PadExitBank);
            {
                juce::AudioBuffer<float> txAudio(2, 256);
                txAudio.clear();
                juce::MidiBuffer txMidi;
                headless.processBlock(txAudio, txMidi);
                bool gotUnexpected = false;
                for (const auto meta : txMidi) {
                    if (meta.getMessage().isSysEx()) gotUnexpected = true;
                }
                check(!gotUnexpected && !headless.getUiSnapshot().saveArmed,
                      "Armed SAVE + EXIT/BANK cancels SAVE without dumping bank SysEx");
            }
            headless.uiSetHoldSave(true);
            headless.uiPressPad(atc1::PadExitBank);
            headless.uiSetHoldSave(false);
            juce::AudioBuffer<float> txAudio(2, 256);
            txAudio.clear();
            juce::MidiBuffer txMidi;
            headless.processBlock(txAudio, txMidi);
            bool gotBankSyx = false;
            for (const auto meta : txMidi) {
                const auto m = meta.getMessage();
                if (m.isSysEx() && m.getRawDataSize() == static_cast<int>(atc1::kBankDumpBytes)
                    && m.getRawData()[1] == 0x00 && m.getRawData()[2] == 0x00 && m.getRawData()[3] == 0x4D
                    && m.getRawData()[4] == 0x02 && m.getRawData()[5] == 0x00) {
                    gotBankSyx = true;
                }
            }
            check(gotBankSyx, "Hold SAVE + EXIT/BANK emits authentic 8,202-byte 00 00 4D bank SysEx");

            // Deck 4 GLOBAL & SYSEX "SYX DUMP" button emits authentic 8,202-byte bank SysEx via MouseEvent!
            {
                juce::Rectangle<float> syxBtnRect;
                for (const auto& a : deck.actionButtons()) {
                    if (a.actionId == 3) {
                        syxBtnRect = a.bounds;
                        break;
                    }
                }
                check(!syxBtnRect.isEmpty(), "GLOBAL & SYSEX SYX DUMP button rect found");
                const auto spPt = panel.logicalToComponent(syxBtnRect.getCentre());
                panel.mouseDown(makeMouseEvent(panel, spPt, juce::ModifierKeys::leftButtonModifier));
                panel.mouseUp(makeMouseEvent(panel, spPt, juce::ModifierKeys(), 1, spPt));

                juce::AudioBuffer<float> uiTxAudio(2, 256);
                uiTxAudio.clear();
                juce::MidiBuffer uiTxMidi;
                proc.processBlock(uiTxAudio, uiTxMidi);
                bool gotUiSyx = false;
                for (const auto meta : uiTxMidi) {
                    const auto m = meta.getMessage();
                    if (m.isSysEx() && m.getRawDataSize() == static_cast<int>(atc1::kBankDumpBytes)
                        && m.getRawData()[1] == 0x00 && m.getRawData()[2] == 0x00 && m.getRawData()[3] == 0x4D
                        && m.getRawData()[4] == 0x02 && m.getRawData()[5] == 0x00) {
                        gotUiSyx = true;
                    }
                }
                check(gotUiSyx, "Deck 4 SYX DUMP button emits authentic 8,202-byte 00 00 4D bank SysEx");

                // Scroll wheel over Deck 4 BANK / PATCH pill steps programs cleanly.
                const int beforeBpSlot = proc.getUiSnapshot().activeSlot;
                const auto bpPt = panel.logicalToComponent(deck.bankPatchPillBounds().getCentre());
                juce::MouseWheelDetails bpWheel{};
                bpWheel.deltaY = -1.0f;
                panel.mouseWheelMove(makeMouseEvent(panel, bpPt, juce::ModifierKeys()), bpWheel);
                check(proc.getUiSnapshot().activeSlot != beforeBpSlot,
                      "Mouse wheel over Deck 4 BANK / PATCH pill steps program cleanly");
            }

            // User Bank SYX DUMP & exportCurrentBankSysex must dump User Bank patches (with current edits), not Factory Bank 4!
            {
                headless.uiInitPatch();
                headless.uiSetParam(atc1::ParamId::VcfCutoff, 99);
                headless.uiSetParam(atc1::ParamId::VcfResonance, 77);
                check(headless.saveCurrentToUserBank("User Dump Check"), "Save custom patch for User Bank SysEx dump");
                const int userCount = headless.getBankPatchCount(OpenAMAtc1Processor::kUserBankIndex);
                int userDumpSlot = -1;
                for (int u = 0; u < userCount; ++u) {
                    if (headless.getPatchName(OpenAMAtc1Processor::kUserBankIndex, u) == "User Dump Check") {
                        userDumpSlot = u;
                        break;
                    }
                }
                check(userDumpSlot >= 0, "Saved User Dump Check patch located in User Bank");
                if (userDumpSlot >= 0) {
                    headless.uiSelectProgram(OpenAMAtc1Processor::kUserBankIndex, userDumpSlot);
                    headless.uiSetParam(atc1::ParamId::VcfCutoff, 103); // Live edit on top of User Bank slot
                    headless.uiSendBankSysex();

                    juce::AudioBuffer<float> uTxAudio(2, 256);
                    uTxAudio.clear();
                    juce::MidiBuffer uTxMidi;
                    headless.processBlock(uTxAudio, uTxMidi);
                    std::vector<atc1::Patch> dumpedPatches;
                    for (const auto meta : uTxMidi) {
                        const auto m = meta.getMessage();
                        if (m.isSysEx() && m.getRawDataSize() == static_cast<int>(atc1::kBankDumpBytes)) {
                            atc1::parseSysexStream(m.getRawData(), static_cast<size_t>(m.getRawDataSize()), dumpedPatches);
                        }
                    }
                    check(dumpedPatches.size() == atc1::kBankPatchCount
                          && dumpedPatches[static_cast<size_t>(userDumpSlot)].get(atc1::ParamId::VcfCutoff) == 103
                          && dumpedPatches[static_cast<size_t>(userDumpSlot)].get(atc1::ParamId::VcfResonance) == 77,
                          "User Bank SYX DUMP transmits User Bank patches + live edit (not clamped Factory Bank 4)");

                    const auto userBankFile = tempStorage.getChildFile("test_user_bank_export.syx");
                    juce::String userCaveat;
                    check(headless.exportCurrentBankSysex(userBankFile, userCaveat),
                          "exportCurrentBankSysex succeeds on User Bank");
                    juce::MemoryBlock expMb;
                    std::vector<atc1::Patch> exportedPatches;
                    if (userBankFile.loadFileAsData(expMb)) {
                        atc1::parseSysexStream(static_cast<const uint8_t*>(expMb.getData()), expMb.getSize(), exportedPatches);
                    }
                    check(exportedPatches.size() == atc1::kBankPatchCount
                          && exportedPatches[static_cast<size_t>(userDumpSlot)].get(atc1::ParamId::VcfCutoff) == 103
                          && exportedPatches[static_cast<size_t>(userDumpSlot)].get(atc1::ParamId::VcfResonance) == 77,
                          "exportCurrentBankSysex exports User Bank patches + live edit cleanly");
                }
            }

            // 3c. Fallback CC 5 (Glide Time), CC 7 (Patch Volume), CC 65 (Glide On/Off) UI/Engine sync & CC 121 / UI edit reset.
            {
                headless.uiInitPatch();
                headless.uiSetParam(atc1::ParamId::GlideTime, 12);
                headless.uiSetParam(atc1::ParamId::PatchVolume, 110);
                headless.uiSetParam(atc1::ParamId::GlideOn, 0);
                headless.uiSetParam(atc1::ParamId::Env2Attack, 0);
                headless.uiSetParam(atc1::ParamId::Env2Sustain, 127);
                pumpAudio(headless, 2, 256);

                juce::MidiBuffer fbCc;
                fbCc.addEvent(juce::MidiMessage::controllerEvent(1, 5, 91), 0);
                fbCc.addEvent(juce::MidiMessage::controllerEvent(1, 7, 42), 2);
                fbCc.addEvent(juce::MidiMessage::controllerEvent(1, 65, 127), 4);
                pumpAudio(headless, 2, 256, &fbCc);
                const auto fbSnap = headless.getUiSnapshot();
                check(fbSnap.paramValue(atc1::ParamId::GlideTime) == 91
                      && fbSnap.paramValue(atc1::ParamId::PatchVolume) == 42
                      && fbSnap.paramValue(atc1::ParamId::GlideOn) == 1
                      && headless.midiCc().hasOverride("glide_time")
                      && headless.midiCc().hasOverride("patch_vol")
                      && headless.midiCc().hasOverride("glide_on"),
                      "Fallback CC 5, CC 7, CC 65 sync cleanly into MidiCcMapping overrides and UiSnapshot");

                // Audio engine honors CC 7 = 0 silence & CC 121 restores APVTS volume + Glide overrides.
                juce::MidiBuffer muteCc;
                muteCc.addEvent(juce::MidiMessage::noteOn(1, 60, juce::uint8(110)), 0);
                muteCc.addEvent(juce::MidiMessage::controllerEvent(1, 7, 0), 2);
                const auto mutedStats = pumpAudio(headless, 8, 256, &muteCc);
                check(mutedStats.rms < 0.002 && headless.getUiSnapshot().paramValue(atc1::ParamId::PatchVolume) == 0,
                      "Fallback CC 7 = 0 silences engine and shows 0 in UiSnapshot");

                juce::MidiBuffer rstCc;
                rstCc.addEvent(juce::MidiMessage::controllerEvent(1, 121, 0), 0);
                pumpAudio(headless, 4, 256, &rstCc);
                const auto rstSnap = headless.getUiSnapshot();
                check(rstSnap.paramValue(atc1::ParamId::GlideTime) == 91
                      && rstSnap.paramValue(atc1::ParamId::PatchVolume) == 0
                      && rstSnap.paramValue(atc1::ParamId::GlideOn) == 1
                      && headless.midiCc().hasOverride("glide_time")
                      && headless.midiCc().hasOverride("patch_vol")
                      && headless.midiCc().hasOverride("glide_on"),
                      "CC 121 (RP-015) preserves fallback CC 5/7/65 overrides");
                headless.midiCc().clearOverride("patch_vol");
                headless.midiCc().clearOverride("glide_on");
                pumpAudio(headless, 1, 256);

                // Direct UI edit clears fallback override cleanly without snap-back.
                juce::MidiBuffer cc5Only;
                cc5Only.addEvent(juce::MidiMessage::controllerEvent(1, 5, 77), 0);
                pumpAudio(headless, 1, 256, &cc5Only);
                check(headless.getUiSnapshot().paramValue(atc1::ParamId::GlideTime) == 77,
                      "Fallback CC 5 = 77 updates UiSnapshot before direct UI edit");
                headless.uiSetParam(atc1::ParamId::GlideTime, 33);
                pumpAudio(headless, 1, 256);
                check(headless.getUiSnapshot().paramValue(atc1::ParamId::GlideTime) == 33
                      && !headless.midiCc().hasOverride("glide_time"),
                      "Direct UI edit clears fallback CC 5 override cleanly");

                // Remapping CC 5 to vcf_cutoff suppresses fallback GlideTime.
                headless.midiCc().assignCc("vcf_cutoff", 5);
                juce::MidiBuffer remap5;
                remap5.addEvent(juce::MidiMessage::controllerEvent(1, 5, 99), 0);
                pumpAudio(headless, 1, 256, &remap5);
                check(headless.getUiSnapshot().paramValue(atc1::ParamId::VcfCutoff) == 99
                      && headless.getUiSnapshot().paramValue(atc1::ParamId::GlideTime) == 33,
                      "Mapped CC 5 overrides fallback without double-triggering GlideTime");
                headless.midiCc().assignCc("vcf_cutoff", 105);
                headless.uiPanic();
                pumpAudio(headless, 2, 256);
            }

            // 3d. Wait-free SPSC AudioPendingEvent queue: burst PC + Live SysEx & concurrent getStateInformation().
            {
                juce::MidiBuffer burst;
                burst.addEvent(juce::MidiMessage::controllerEvent(1, 32, 0), 0);
                burst.addEvent(juce::MidiMessage::programChange(1, 1), 2);
                burst.addEvent(juce::MidiMessage::controllerEvent(1, 32, 1), 4);
                burst.addEvent(juce::MidiMessage::programChange(1, 9), 6);
                burst.addEvent(juce::MidiMessage::controllerEvent(1, 32, 3), 8);
                burst.addEvent(juce::MidiMessage::programChange(1, 14), 10);
                burst.addEvent(juce::MidiMessage::createSysExMessage(syxVec.data() + 1, static_cast<int>(syxVec.size() - 2)), 12);
                pumpAudio(headless, 1, 256, &burst);

                const auto burstSnap = headless.getUiSnapshot();
                check(burstSnap.activeBank == 3 && burstSnap.activeSlot == 14
                      && burstSnap.paramValue(atc1::ParamId::VcfCutoff) == 117
                      && burstSnap.paramValue(atc1::ParamId::VcfResonance) == 83,
                      "SPSC AudioPendingEvent queue reconciles multi-PC burst + trailing live SysEx cleanly");

                // Concurrent getStateInformation() + getUiSnapshot() contention must NEVER race, go backward, or drop final PC!
                std::atomic<bool> stopStateLoop{ false };
                std::atomic<int> backwardDrops{ 0 };
                std::thread stateHammer([&]() {
                    juce::MemoryBlock mb;
                    while (!stopStateLoop.load(std::memory_order_acquire)) {
                        mb.reset();
                        headless.getStateInformation(mb);
                    }
                });
                std::thread uiHammer([&]() {
                    int maxSlotSeen = -1;
                    while (!stopStateLoop.load(std::memory_order_acquire)) {
                        const auto s = headless.getUiSnapshot();
                        if (s.activeBank == 0 && s.activeSlot < maxSlotSeen) {
                            backwardDrops.fetch_add(1, std::memory_order_relaxed);
                        }
                        if (s.activeBank == 0 && s.activeSlot > maxSlotSeen) {
                            maxSlotSeen = s.activeSlot;
                        }
                    }
                });
                for (int step = 0; step < 120; ++step) {
                    juce::MidiBuffer stepPc;
                    stepPc.addEvent(juce::MidiMessage::controllerEvent(1, 32, 0), 0);
                    stepPc.addEvent(juce::MidiMessage::programChange(1, step), 4);
                    pumpAudio(headless, 1, 256, &stepPc);
                }
                stopStateLoop.store(true, std::memory_order_release);
                stateHammer.join();
                uiHammer.join();

                const auto finalSnap = headless.getUiSnapshot();
                check(backwardDrops.load() == 0 && finalSnap.activeBank == 0 && finalSnap.activeSlot == 119,
                      "Wait-free SPSC queue stays strictly monotonic and never drops Program Change under dual contention");

                // Concurrent reconciliation of older Silent SysEx must NEVER clobber audio engine back from newer Loud SysEx!
                {
                    atc1::Patch silentP = atc1::makeInitPatch(0);
                    silentP.set(atc1::ParamId::Mix1, 0);
                    silentP.set(atc1::ParamId::Mix2, 0);
                    silentP.set(atc1::ParamId::NoiseLevel, 0);
                    silentP.set(atc1::ParamId::VcfCutoff, 110);
                    silentP.set(atc1::ParamId::Env2Attack, 0);
                    silentP.set(atc1::ParamId::Env2Sustain, 127);

                    atc1::Patch loudP = atc1::makeInitPatch(0);
                    loudP.set(atc1::ParamId::Osc1Saw, 1);
                    loudP.set(atc1::ParamId::Mix1, 120);
                    loudP.set(atc1::ParamId::Mix2, 0);
                    loudP.set(atc1::ParamId::NoiseLevel, 0);
                    loudP.set(atc1::ParamId::VcfCutoff, 110);
                    loudP.set(atc1::ParamId::Env2Attack, 0);
                    loudP.set(atc1::ParamId::Env2Sustain, 127);

                    const auto silentBytes = atc1::encodeSingleSysex(silentP);
                    const auto loudBytes = atc1::encodeSingleSysex(loudP);

                    std::atomic<bool> stopClobber{ false };
                    std::thread clobberReader([&]() {
                        while (!stopClobber.load(std::memory_order_acquire)) {
                            const auto s = headless.getUiSnapshot();
                            (void)s;
                        }
                    });
                    for (int k = 0; k < 40; ++k) {
                        juce::MidiBuffer pairBuf;
                        pairBuf.addEvent(juce::MidiMessage::createSysExMessage(silentBytes.data() + 1, static_cast<int>(silentBytes.size() - 2)), 0);
                        pairBuf.addEvent(juce::MidiMessage::createSysExMessage(loudBytes.data() + 1, static_cast<int>(loudBytes.size() - 2)), 16);
                        pumpAudio(headless, 1, 256, &pairBuf);
                    }
                    stopClobber.store(true, std::memory_order_release);
                    clobberReader.join();

                    juce::MidiBuffer playNote;
                    playNote.addEvent(juce::MidiMessage::noteOn(1, 60, juce::uint8(110)), 0);
                    const auto finalAudio = pumpAudio(headless, 6, 256, &playNote);
                    check(finalAudio.rms > 0.02 && headless.getUiSnapshot().paramValue(atc1::ParamId::Mix1) == 120,
                          "Concurrent reconciliation of older SysEx never clobbers audio engine back from newer SysEx");
                    headless.uiPanic();
                    pumpAudio(headless, 2, 256);
                }

                // 40 headless Program Changes with ZERO intermediate polls (> 16 FIFO capacity) must retain exact #40!
                for (int step = 0; step < 40; ++step) {
                    juce::MidiBuffer overPc;
                    overPc.addEvent(juce::MidiMessage::controllerEvent(1, 32, step % 4), 0);
                    overPc.addEvent(juce::MidiMessage::programChange(1, 40 + step), 4);
                    pumpAudio(headless, 1, 256, &overPc);
                }
                const auto overSnap = headless.getUiSnapshot();
                check(overSnap.activeBank == (39 % 4) && overSnap.activeSlot == 79,
                      "Overflow triple buffer preserves exact 40th headless Program Change beyond FIFO capacity");
            }

            // 3e. Startup mode, latency/tail, global params, CC 1 remap, CC 123 sustain, 0xF8 LED, Compare, User Bank PC, lossless 512.
            {
                auto freshOwner = std::make_unique<OpenAMAtc1Processor>();
                auto& fresh = *freshOwner;
                fresh.setTestStorageFolder(tempStorage);
                fresh.prepareToPlay(48000.0, 256);
                const auto freshSnap = fresh.getUiSnapshot();
                check(freshSnap.selectedPad == atc1::PadExitBank,
                      "Processor starts in Patch Play Mode (PadExitBank)");
                check(freshSnap.activeBank == 0 && freshSnap.activeSlot == 0
                      && freshSnap.patchName == "BA AlwaysMini"
                      && freshSnap.bankName == "Bank 1: Alan M Bank A (001-128)"
                      && fresh.getCurrentProgram() == 0
                      && fresh.getProgramName(0) == "BA AlwaysMini",
                      "Fresh startup loads Alan M Bank A slot 0 (BA AlwaysMini)");
                check(atc1ui::Atc1EditorDeck::bankPatchReadoutText(OpenAMAtc1Processor::kAlanBankIndex, 0) == "B1:001 ALAN"
                      && atc1ui::Atc1EditorDeck::bankPatchReadoutText(OpenAMAtc1Processor::kFirstFactoryBankIndex, 0)
                             == ("B2:129 " + juce::String(atc1::cartridgeShortLabel(0)))
                      && atc1ui::Atc1EditorDeck::bankPatchReadoutText(OpenAMAtc1Processor::kUserBankIndex, 0) == "USR:001",
                      "Bank/Patch readout labels reflect Alan M at Bank 1 and factory banks at Banks 2..5");
                fresh.uiStepProgram(1);
                const auto stepSnap = fresh.getUiSnapshot();
                check(stepSnap.activeBank == 0 && stepSnap.activeSlot == 1
                      && stepSnap.patchName == "BA Analog Saw",
                      "uiStepProgram(1) steps forward inside Alan M Bank A");
                fresh.uiStepProgram(-1);
                check(fresh.getUiSnapshot().activeBank == 0 && fresh.getUiSnapshot().activeSlot == 0
                      && fresh.getUiSnapshot().patchName == "BA AlwaysMini",
                      "uiStepProgram(-1) steps back to Alan M Bank A slot 0");
                check(fresh.getLatencySamples() > 0 && std::abs(fresh.getTailLengthSeconds() - 25.0) < 1e-6,
                      "Reports positive oversampler latency and 25.0 s tail length");

                // OctaveTranspose is per-patch; PatchVolume is global.
                fresh.uiSelectProgram(OpenAMAtc1Processor::kFirstFactoryBankIndex, 0);
                fresh.uiSetParam(atc1::ParamId::PatchVolume, 73);
                fresh.uiSetParam(atc1::ParamId::OctaveTranspose, -1);
                fresh.uiSelectProgram(OpenAMAtc1Processor::kFirstFactoryBankIndex, 1);
                const auto gSnap = fresh.getUiSnapshot();
                check(gSnap.paramValue(atc1::ParamId::PatchVolume) == 73
                      && gSnap.paramValue(atc1::ParamId::OctaveTranspose) != -1,
                      "PatchVolume is global while OctaveTranspose is per-patch");

                // Double-press SAVE returns to PadExitBank; Compare toggles edited vs base.
                fresh.uiPressPad(atc1::PadVcfFreq);
                const int origCut = fresh.getUiSnapshot().paramValue(atc1::ParamId::VcfCutoff);
                const int newCut = (origCut + 20) % 128;
                fresh.uiSetParam(atc1::ParamId::VcfCutoff, newCut);
                check(fresh.getUiSnapshot().isEdited, "Editing a non-global param sets isEdited");
                fresh.uiToggleCompareOrMidiCh();
                check(fresh.getUiSnapshot().compareActive
                      && fresh.getUiSnapshot().paramValue(atc1::ParamId::VcfCutoff) == origCut,
                      "Compare toggle restores base patch value");
                fresh.uiToggleCompareOrMidiCh();
                check(!fresh.getUiSnapshot().compareActive
                      && fresh.getUiSnapshot().paramValue(atc1::ParamId::VcfCutoff) == newCut,
                      "Second Compare toggle restores edited value");
                fresh.uiPressPad(atc1::PadSave);
                fresh.uiPressPad(atc1::PadSave);
                check(fresh.getUiSnapshot().selectedPad == atc1::PadExitBank && !fresh.getUiSnapshot().isEdited,
                      "Double-press SAVE saves to User Bank and returns to Patch Play Mode");

                // The encoder steps the INVERT pad through OFF, UCF, En3 and F-3, and stops at F-3.
                fresh.uiSetParam(atc1::ParamId::Env1Invert, 0);
                fresh.uiSetParam(atc1::ParamId::Env3Invert, 0);
                fresh.uiPressPad(atc1::PadInvert);
                const auto invertMask = [&fresh] {
                    const auto snap = fresh.getUiSnapshot();
                    return (snap.paramValue(atc1::ParamId::Env1Invert) != 0 ? 1 : 0)
                         | (snap.paramValue(atc1::ParamId::Env3Invert) != 0 ? 2 : 0);
                };
                fresh.uiStepEncoder(1);
                const int invertUcf = invertMask();
                fresh.uiStepEncoder(1);
                const int invertEn3 = invertMask();
                fresh.uiStepEncoder(1);
                const int invertF3 = invertMask();
                fresh.uiStepEncoder(1);
                const int invertLast = invertMask();
                std::printf("    INVERT mask after each encoder step: %d %d %d %d\n", invertUcf, invertEn3, invertF3, invertLast);
                check(invertUcf == 1 && invertEn3 == 2 && invertF3 == 3 && invertLast == 3,
                      "Encoder steps the INVERT pad through UCF, En3 and F-3");

                // Remapped CC 1 does not double-route into Mod Wheel.
                fresh.midiCc().assignCc("vcf_res", 1);
                juce::MidiBuffer cc1Buf;
                cc1Buf.addEvent(juce::MidiMessage::controllerEvent(1, 1, 100), 0);
                pumpAudio(fresh, 2, 256, &cc1Buf);
                check(fresh.getUiSnapshot().paramValue(atc1::ParamId::VcfResonance) == 100
                      && fresh.modWheelNow() < 0.01f,
                      "Remapped CC 1 updates target without double-routing to Mod Wheel");
                fresh.midiCc().assignCc("vcf_res", 106);

                // CC 123 respects sustain pedal; CC 120 kills audio.
                fresh.uiInitPatch();
                fresh.uiSetParam(atc1::ParamId::Env2Attack, 0);
                fresh.uiSetParam(atc1::ParamId::Env2Sustain, 127);
                fresh.uiSetParam(atc1::ParamId::Env2Release, 0);
                juce::MidiBuffer sus123;
                sus123.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 0);
                sus123.addEvent(juce::MidiMessage::noteOn(1, 60, juce::uint8(110)), 2);
                sus123.addEvent(juce::MidiMessage::controllerEvent(1, 123, 0), 8);
                const auto rms123 = pumpAudio(fresh, 6, 256, &sus123);
                check(fresh.heldNotesLo() == 0 && rms123.rms > 0.01,
                      "CC 123 clears held notes while keeping sustain-held audio sounding");
                juce::MidiBuffer kill120;
                kill120.addEvent(juce::MidiMessage::controllerEvent(1, 120, 0), 0);
                pumpAudio(fresh, 2, 256, &kill120);
                const auto rms120 = pumpAudio(fresh, 4, 256);
                check(rms120.rms < 0.002, "CC 120 silences audio even with sustain held");

                // 0xF8 MIDI clock does not light the MIDI LED.
                pumpAudio(fresh, 30, 256); // wait > 80 ms for LED countdown to expire
                juce::MidiBuffer clkBuf;
                clkBuf.addEvent(juce::MidiMessage::midiClock(), 0);
                pumpAudio(fresh, 1, 256, &clkBuf);
                check(!fresh.getUiSnapshot().midiLedLit, "0xF8 MIDI clock does not light MIDI LED");

                // User Bank Program Change (CC 0=0, CC 32=5, PC 0).
                const int uCount = fresh.getBankPatchCount(OpenAMAtc1Processor::kUserBankIndex);
                if (uCount > 0) {
                    pumpAudio(fresh, 1, 256); // sync pendingUserBank_
                    juce::MidiBuffer uPc;
                    uPc.addEvent(juce::MidiMessage::controllerEvent(1, 0, 0), 0);
                    uPc.addEvent(juce::MidiMessage::controllerEvent(1, 32, OpenAMAtc1Processor::kUserBankIndex), 2);
                    uPc.addEvent(juce::MidiMessage::programChange(1, 0), 4);
                    pumpAudio(fresh, 1, 256, &uPc);
                    check(fresh.getUiSnapshot().activeBank == OpenAMAtc1Processor::kUserBankIndex,
                          "Program Change with CC 32 = 5 addresses User Bank on audio thread");
                }

                // Bundled Alan M Bank A (index 0): names, per-patch cartridges, rescan persistence, and CC 32 = 0 PC.
                {
                    fresh.reloadUserBank();
                    check(fresh.getNumPrograms() == 640
                          && fresh.getBankPatchCount(OpenAMAtc1Processor::kAlanBankIndex) == 128
                          && fresh.getPatchName(OpenAMAtc1Processor::kAlanBankIndex, 0) == "BA AlwaysMini"
                          && fresh.getPatchName(OpenAMAtc1Processor::kAlanBankIndex, 127) == "LD JP08 48 Uni"
                          && fresh.getPatchName(OpenAMAtc1Processor::kFirstFactoryBankIndex, 6) == "Black Bubble",
                          "Alan M Bank A exposes 128 named patches, factory MINI starts at index 1, and reloadUserBank preserves it");
                    fresh.uiSelectProgram(OpenAMAtc1Processor::kAlanBankIndex, 0);
                    const int c0 = fresh.getUiSnapshot().paramValue(atc1::ParamId::CartridgeType);
                    fresh.uiSelectProgram(OpenAMAtc1Processor::kAlanBankIndex, 1);
                    const int c1 = fresh.getUiSnapshot().paramValue(atc1::ParamId::CartridgeType);
                    fresh.uiSelectProgram(OpenAMAtc1Processor::kAlanBankIndex, 6);
                    const int c6 = fresh.getUiSnapshot().paramValue(atc1::ParamId::CartridgeType);
                    check(c0 == 0 && c1 == 1 && c6 == 2,
                          "Alan M Bank A honors per-patch filter cartridges (MINI, SEM, 303)");
                    juce::MidiBuffer aPc;
                    aPc.addEvent(juce::MidiMessage::controllerEvent(1, 0, 0), 0);
                    aPc.addEvent(juce::MidiMessage::controllerEvent(1, 32, OpenAMAtc1Processor::kAlanBankIndex), 2);
                    aPc.addEvent(juce::MidiMessage::programChange(1, 1), 4);
                    pumpAudio(fresh, 1, 256, &aPc);
                    const auto aSnap = fresh.getUiSnapshot();
                    check(aSnap.activeBank == OpenAMAtc1Processor::kAlanBankIndex && aSnap.activeSlot == 1
                          && aSnap.patchName == "BA Analog Saw"
                          && aSnap.paramValue(atc1::ParamId::CartridgeType) == 1,
                          "Program Change with CC 32 = 0 addresses Alan M Bank A with name and cartridge");
                }

                // Lossless round-trip across ALL 640 individual embedded bundled patches (load + flush + state raw64).
                {
                    int losslessFails = 0;
                    int checkedCount = 0;
                    const std::array<const char*, OpenAMAtc1Processor::kFactoryBankCount> bankFiles = {{
                        "presets/Alan_M_ATC1_Bank_A.syx",
                        "presets/atc1_factory_1998_bank1.syx",
                        "presets/atc1_factory_1998_bank2.syx",
                        "presets/atc1_factory_1998_bank3.syx",
                        "presets/atc1_factory_1998_bank4.syx"
                    }};
                    const auto cwd = juce::File::getCurrentWorkingDirectory();
                    for (int b = 0; b < OpenAMAtc1Processor::kFactoryBankCount; ++b) {
                        const auto f = cwd.getChildFile(bankFiles[size_t(b)]);
                        if (!f.existsAsFile()) continue;
                        juce::MemoryBlock origMb;
                        f.loadFileAsData(origMb);
                        std::vector<atc1::Patch> origPatches;
                        atc1::parseSysexStream(static_cast<const uint8_t*>(origMb.getData()), origMb.getSize(), origPatches);
                        if (origPatches.size() != atc1::kBankPatchCount) continue;
                        for (int slot = 0; slot < static_cast<int>(atc1::kBankPatchCount); ++slot) {
                            fresh.uiSelectProgram(b, slot);
                            fresh.flushDirtyApvtsToPatch();
                            juce::MemoryBlock stMb;
                            fresh.getStateInformation(stMb);
                            auto xml = juce::AudioProcessor::getXmlFromBinary(stMb.getData(), static_cast<int>(stMb.getSize()));
                            if (xml == nullptr) { ++losslessFails; continue; }
                            const auto tree = juce::ValueTree::fromXml(*xml);
                            juce::MemoryBlock rawMb;
                            rawMb.fromBase64Encoding(tree.getProperty("raw64", "").toString());
                            if (rawMb.getSize() != atc1::kRawPatchBytes
                                || std::memcmp(rawMb.getData(), origPatches[size_t(slot)].raw.data(), atc1::kRawPatchBytes) != 0) {
                                ++losslessFails;
                            }
                            ++checkedCount;
                        }
                    }
                    check(checkedCount == 640 && losslessFails == 0,
                          "All 640 embedded bundled patches survive load + flush + getStateInformation bit-for-bit");
                }

                // UI CC TX, Hold SAVE + WAVE single-patch dump, 0xFA Start, MIDI learn guard, OS 2.x toggles & state.
                {
                    fresh.uiSetParam(atc1::ParamId::VcfCutoff, 55);
                    juce::AudioBuffer<float> txA(2, 128);
                    txA.clear();
                    juce::MidiBuffer txM;
                    fresh.processBlock(txA, txM);
                    bool gotCc105 = false;
                    for (const auto meta : txM) {
                        const auto m = meta.getMessage();
                        if (m.isController() && m.getControllerNumber() == 105 && m.getControllerValue() == 55) {
                            gotCc105 = true;
                        }
                    }
                    check(gotCc105, "uiSetParam transmits assigned CC 105 on MIDI Out");

                    fresh.uiSetHoldSave(true);
                    fresh.uiPressPad(atc1::PadWave12);
                    fresh.uiSetHoldSave(false);
                    txM.clear();
                    fresh.processBlock(txA, txM);
                    bool gotSingleSyx = false;
                    for (const auto meta : txM) {
                        if (meta.getMessage().isSysEx()
                            && meta.getMessage().getRawDataSize() == static_cast<int>(atc1::kSingleDumpBytes)) {
                            gotSingleSyx = true;
                        }
                    }
                    check(gotSingleSyx, "Hold SAVE + WAVE 1/2 transmits 74-byte single-patch SysEx");

                    // 0xFA MIDI Start does not light MIDI LED.
                    pumpAudio(fresh, 30, 256);
                    juce::MidiBuffer startBuf;
                    startBuf.addEvent(juce::MidiMessage::midiStart(), 0);
                    pumpAudio(fresh, 1, 256, &startBuf);
                    check(!fresh.getUiSnapshot().midiLedLit, "0xFA MIDI Start does not light MIDI LED");

                    // Internal uiPanic() does not hijack active MIDI learn.
                    fresh.midiCc().startLearn("vcf_res");
                    fresh.uiPanic();
                    pumpAudio(fresh, 1, 256);
                    check(fresh.midiCc().isLearning() && fresh.midiCc().assignment("vcf_res") == 106,
                          "Internal UI Panic does not hijack active hardware MIDI Learn");
                    fresh.midiCc().cancelLearn();

                    // Hold PRESSURE + EXIT (MW-to-pressure doubling) & Hold GLIDE + OSC 1 Freq persist in state.
                    fresh.uiSetHoldPressure(true);
                    fresh.uiPressPad(atc1::PadExitBank);
                    fresh.uiSetHoldPressure(false);
                    fresh.uiSetHoldGlide(true);
                    fresh.uiPressPad(atc1::PadOsc1Freq);
                    fresh.uiSetHoldGlide(false);
                    check(!fresh.getUiSnapshot().pressureEnabled && fresh.getUiSnapshot().glideDefeatMask == 0x01u,
                          "Hold PRESSURE + EXIT and Hold GLIDE + OSC 1 Freq toggle OS 2.x flags");
                    juce::MemoryBlock os2Blob;
                    fresh.getStateInformation(os2Blob);
                    auto fresh2Owner = std::make_unique<OpenAMAtc1Processor>();
                    auto& fresh2 = *fresh2Owner;
                    fresh2.setTestStorageFolder(tempStorage);
                    fresh2.setStateInformation(os2Blob.getData(), static_cast<int>(os2Blob.getSize()));
                    check(!fresh2.getUiSnapshot().pressureEnabled && fresh2.getUiSnapshot().glideDefeatMask == 0x01u,
                          "OS 2.x pressureEnabled and glideDefeatMask persist across state round-trip");
                }

                // setStateInformation overrides fresh startup and migrates v1/v2 bank indices to v3.
                {
                    constexpr int kBankSem = OpenAMAtc1Processor::kFirstFactoryBankIndex + 1;
                    fresh.uiSelectProgram(kBankSem, 7);
                    juce::MemoryBlock v3Blob;
                    fresh.getStateInformation(v3Blob);
                    auto v3Xml = juce::AudioProcessor::getXmlFromBinary(v3Blob.getData(), static_cast<int>(v3Blob.getSize()));
                    const int writtenVer = v3Xml != nullptr ? v3Xml->getIntAttribute("version", 0) : 0;
                    auto v3Proc = std::make_unique<OpenAMAtc1Processor>();
                    v3Proc->setTestStorageFolder(tempStorage);
                    v3Proc->setStateInformation(v3Blob.getData(), static_cast<int>(v3Blob.getSize()));
                    const auto v3Snap = v3Proc->getUiSnapshot();
                    check(writtenVer == 3 && v3Snap.activeBank == kBankSem && v3Snap.activeSlot == 7
                          && v3Snap.patchName == fresh.getPatchName(kBankSem, 7),
                          "getStateInformation writes v3 and setStateInformation overrides fresh startup patch");

                    if (v3Xml != nullptr) {
                        const auto baseTree = juce::ValueTree::fromXml(*v3Xml);
                        auto restoreBank = [&](int ver, int bank) {
                            auto tree = baseTree.createCopy();
                            tree.setProperty("version", ver, nullptr);
                            tree.setProperty("activeBank", bank, nullptr);
                            juce::MemoryBlock blob;
                            if (auto outXml = tree.createXml()) {
                                juce::AudioProcessor::copyXmlToBinary(*outXml, blob);
                            }
                            auto p = std::make_unique<OpenAMAtc1Processor>();
                            p->setTestStorageFolder(tempStorage);
                            p->setStateInformation(blob.getData(), static_cast<int>(blob.getSize()));
                            return p->getUiSnapshot().activeBank;
                        };
                        bool v1Ok = restoreBank(1, 4) == OpenAMAtc1Processor::kUserBankIndex;
                        bool v2Ok = restoreBank(2, 4) == OpenAMAtc1Processor::kAlanBankIndex
                                 && restoreBank(2, 5) == OpenAMAtc1Processor::kUserBankIndex;
                        for (int b = 0; b < 4; ++b) {
                            v1Ok = v1Ok && restoreBank(1, b) == b + 1;
                            v2Ok = v2Ok && restoreBank(2, b) == b + 1;
                        }
                        check(v1Ok, "setStateInformation migrates v1 banks (0..3 -> 1..4, 4 -> User)");
                        check(v2Ok, "setStateInformation migrates v2 banks (0..3 -> 1..4, 4 -> Alan M, 5 -> User)");
                        check(restoreBank(3, 0) == 0
                              && restoreBank(3, 5) == OpenAMAtc1Processor::kUserBankIndex
                              && restoreBank(3, -2) == 0
                              && restoreBank(3, 99) == OpenAMAtc1Processor::kTotalBanks - 1
                              && restoreBank(1, 99) == OpenAMAtc1Processor::kTotalBanks - 1,
                              "setStateInformation preserves v3 banks and clamps out-of-range indices to [0, kTotalBanks - 1]");
                    }
                }
            }
        }
    }

    // -------------------------------------------------------------------------
    // 4. ProcessBlock-Pumped Pitch Bend Wheel, Mod Wheel, Keybed & QWERTY DSP
    // -------------------------------------------------------------------------
    {
        // Configure clean deterministic test voice (single Triangle/Saw on OSC 1, no glide).
        proc.uiInitPatch();
        proc.uiSetParam(atc1::ParamId::Osc1Tri, 0);
        proc.uiSetParam(atc1::ParamId::Osc1Saw, 1);
        proc.uiSetParam(atc1::ParamId::Mix1, 120);
        proc.uiSetParam(atc1::ParamId::Mix2, 0);
        proc.uiSetParam(atc1::ParamId::VcfCutoff, 52);
        proc.uiSetParam(atc1::ParamId::VcfResonance, 16);
        proc.uiSetParam(atc1::ParamId::Env1Amount, 0);
        proc.uiSetParam(atc1::ParamId::Env2Attack, 0);
        proc.uiSetParam(atc1::ParamId::Env2Sustain, 127);
        proc.uiSetParam(atc1::ParamId::Env2VelSens, 0);
        proc.uiSetParam(atc1::ParamId::BendOscRange, 12);
        proc.uiSetParam(atc1::ParamId::BendVcfAmount, 0);
        panel.refreshSnapshot();

        // 4a. Pitch Bend Wheel: drag up -> pump -> pitchBendNow > 0.25 AND audible pitch increase (~2x at +12 ST).
        proc.uiNoteOn(48, 110);
        const auto baseTone = pumpAudio(proc, 12, 256);

        const auto pwC = panel.logicalToComponent(panel.pitchWheelBounds().getCentre());
        panel.mouseDown(makeMouseEvent(panel, pwC, juce::ModifierKeys::leftButtonModifier));
        panel.mouseDrag(makeMouseEvent(panel, { pwC.x, pwC.y - 90.0f }, juce::ModifierKeys::leftButtonModifier, 1, pwC));
        const auto bentTone = pumpAudio(proc, 16, 256);
        check(proc.pitchBendNow() > 0.25f, "Pitch Bend drag updates pitchBendNow > 0.25 after processBlock");
        check(bentTone.zeroCrossHz > baseTone.zeroCrossHz * 1.75,
              "Pitch Bend +12 ST produces audible ~2x pitch increase in processBlock audio");

        // Pitch Bend -> VCF Cutoff Bend target (BendVcfAmount = 127, BendOscRange = 0).
        proc.uiSetParam(atc1::ParamId::BendOscRange, 0);
        proc.uiSetParam(atc1::ParamId::BendVcfAmount, 127);
        panel.mouseUp(makeMouseEvent(panel, { pwC.x, pwC.y - 90.0f }, juce::ModifierKeys(), 1, pwC));
        const auto centerTone = pumpAudio(proc, 12, 256);
        check(std::abs(proc.pitchBendNow()) < 0.01f, "Pitch Bend spring-returns to 0.0 on mouseUp after processBlock");

        panel.mouseDown(makeMouseEvent(panel, pwC, juce::ModifierKeys::leftButtonModifier));
        panel.mouseDrag(makeMouseEvent(panel, { pwC.x, pwC.y - 90.0f }, juce::ModifierKeys::leftButtonModifier, 1, pwC));
        const auto vcfBentTone = pumpAudio(proc, 14, 256);
        check(vcfBentTone.hiFreqRatio > centerTone.hiFreqRatio * 1.20,
              "Pitch Bend VCF target produces audible cutoff brightness increase");

        // focusLost() snaps mid-drag Pitch Bend to 0.0.
        panel.focusLost(juce::Component::focusChangedDirectly);
        pumpAudio(proc, 4, 256);
        check(std::abs(proc.pitchBendNow()) < 0.01f, "focusLost() snaps mid-drag Pitch Bend to 0.0");

        // Scroll wheel over Pitch Bend never latches.
        juce::MouseWheelDetails pwScroll{};
        pwScroll.deltaY = 1.0f;
        panel.mouseWheelMove(makeMouseEvent(panel, pwC, juce::ModifierKeys()), pwScroll);
        pumpAudio(proc, 3, 256);
        check(std::abs(proc.pitchBendNow()) < 0.01f, "Scroll wheel over Pitch Bend never latches");

        // Host MIDI Pitch Wheel 16383 updates UI wheel, CC 121 resets to 0.0.
        {
            juce::MidiBuffer mb;
            mb.addEvent(juce::MidiMessage::pitchWheel(1, 16383), 0);
            pumpAudio(proc, 2, 256, &mb);
            check(proc.pitchBendNow() > 0.98f && proc.getUiSnapshot().pitchBend > 0.98f,
                  "Host MIDI pitch wheel 16383 updates audio & UI wheel");
            juce::MidiBuffer rst;
            rst.addEvent(juce::MidiMessage::controllerEvent(1, 121, 0), 0);
            pumpAudio(proc, 2, 256, &rst);
            check(std::abs(proc.pitchBendNow()) < 0.01f, "CC 121 resets Pitch Bend to 0.0");
        }

        // Mid-drag editor destruction snaps Pitch Bend to 0.0.
        {
            auto tmpEd = std::make_unique<OpenAMAtc1Editor>(proc);
            tmpEd->setBounds(0, 0, 1440, kExpandedEditorH);
            const auto c = tmpEd->panel().logicalToComponent(tmpEd->panel().pitchWheelBounds().getCentre());
            tmpEd->panel().mouseDown(makeMouseEvent(tmpEd->panel(), c, juce::ModifierKeys::leftButtonModifier));
            tmpEd->panel().mouseDrag(makeMouseEvent(tmpEd->panel(), { c.x, c.y - 80.0f }, juce::ModifierKeys::leftButtonModifier, 1, c));
            pumpAudio(proc, 2, 256);
            check(proc.pitchBendNow() > 0.25f, "Temp editor pitch drag engaged");
            tmpEd.reset();
            pumpAudio(proc, 3, 256);
            check(std::abs(proc.pitchBendNow()) < 0.01f, "Destroying editor mid-drag snaps Pitch Bend to 0.0");
        }

        // 4b. Mod Wheel (CC 1): latches on mouseUp + measurable audio/spectral delta on VCF Cutoff & XMOD.
        proc.uiSetParam(atc1::ParamId::VcfCutoff, 42);
        proc.uiSetParam(atc1::ParamId::ModWheelDest, 6); // VCF Cutoff
        proc.uiSetParam(atc1::ParamId::ModWheelDepth, 99);
        panel.refreshSnapshot();
        const auto mwBase = pumpAudio(proc, 10, 256);

        const auto mwC = panel.logicalToComponent(panel.modWheelBounds().getCentre());
        panel.mouseDown(makeMouseEvent(panel, mwC, juce::ModifierKeys::leftButtonModifier));
        panel.mouseDrag(makeMouseEvent(panel, { mwC.x, mwC.y - 100.0f }, juce::ModifierKeys::leftButtonModifier, 1, mwC));
        panel.mouseUp(makeMouseEvent(panel, { mwC.x, mwC.y - 100.0f }, juce::ModifierKeys(), 1, mwC));
        const auto mwHigh = pumpAudio(proc, 14, 256);
        check(proc.modWheelNow() > 0.25f, "Mod Wheel stays latched > 0.25 after mouseUp + processBlock");
        check(mwHigh.hiFreqRatio > mwBase.hiFreqRatio * 1.25,
              "Mod Wheel routed to VCF Cutoff produces measurable spectral brightness delta");

        // Double-click resets Mod Wheel < 0.01.
        panel.mouseDoubleClick(makeMouseEvent(panel, mwC, juce::ModifierKeys::leftButtonModifier, 2));
        pumpAudio(proc, 3, 256);
        check(proc.modWheelNow() < 0.01f, "Mod Wheel double-click resets to < 0.01");

        // 3 scroll ticks accumulate monotonically.
        panel.refreshSnapshot();
        float prevMw = proc.modWheelNow();
        bool monoInc = true;
        for (int t = 0; t < 3; ++t) {
            juce::MouseWheelDetails mwScroll{};
            mwScroll.deltaY = 1.0f;
            panel.mouseWheelMove(makeMouseEvent(panel, mwC, juce::ModifierKeys()), mwScroll);
            pumpAudio(proc, 2, 256);
            panel.refreshSnapshot();
            if (proc.modWheelNow() <= prevMw + 0.01f) monoInc = false;
            prevMw = proc.modWheelNow();
        }
        check(monoInc, "Mod Wheel 3 scroll ticks accumulate monotonically");

        // Scroll-then-drag continuity: scroll 3 ticks without processBlock/refreshSnapshot, then click-drag up must NOT jump back!
        {
            panel.mouseDoubleClick(makeMouseEvent(panel, mwC, juce::ModifierKeys::leftButtonModifier, 2));
            pumpAudio(proc, 3, 256);
            panel.refreshSnapshot();
            for (int t = 0; t < 3; ++t) {
                juce::MouseWheelDetails mwScroll{};
                mwScroll.deltaY = 1.0f;
                panel.mouseWheelMove(makeMouseEvent(panel, mwC, juce::ModifierKeys()), mwScroll);
            }
            // Deliberately do NOT call pumpAudio or refreshSnapshot before starting drag!
            panel.mouseDown(makeMouseEvent(panel, mwC, juce::ModifierKeys::leftButtonModifier));
            panel.mouseDrag(makeMouseEvent(panel, { mwC.x, mwC.y - 23.0f }, juce::ModifierKeys::leftButtonModifier, 1, mwC));
            panel.mouseUp(makeMouseEvent(panel, { mwC.x, mwC.y - 23.0f }, juce::ModifierKeys(), 1, mwC));
            pumpAudio(proc, 2, 256);
            check(proc.modWheelNow() > 0.30f,
                  "Mod Wheel scroll-then-drag seeds from wheelVisualMod_ without jumping back to stale snap_.modWheel");
        }

        // Host CC 1 = 100 updates UI wheel, CC 121 resets to 0.0.
        {
            juce::MidiBuffer mb;
            mb.addEvent(juce::MidiMessage::controllerEvent(1, 1, 100), 0);
            pumpAudio(proc, 2, 256, &mb);
            check(std::abs(proc.modWheelNow() - (100.0f / 127.0f)) < 0.02f, "Host CC 1 = 100 updates Mod Wheel");
            juce::MidiBuffer rst;
            rst.addEvent(juce::MidiMessage::controllerEvent(1, 121, 0), 0);
            pumpAudio(proc, 2, 256, &rst);
            check(proc.modWheelNow() < 0.01f, "CC 121 resets Mod Wheel to 0.0");
        }
        proc.uiNoteOff(48);
        pumpAudio(proc, 8, 256);

        // 4c. Onscreen Keyboard: white & black keys, Y-axis velocity, glissando + off-keybed release, host MIDI, right-click safety, teardown.
        proc.uiSetParam(atc1::ParamId::VcfCutoff, 110);
        proc.uiSetParam(atc1::ParamId::Env2VelSens, 127);
        proc.uiSetParam(atc1::ParamId::Env2Release, 0);
        panel.refreshSnapshot();

        for (int testNote : { 36, 49, 60, 66, 72, 84 }) {
            const auto kr = panel.keyBoundsForMidi(testNote);
            checkFmt(!kr.isEmpty(), "Keybed rect exists for MIDI " + juce::String(testNote));
            const auto kp = panel.logicalToComponent({ kr.getCentreX(), kr.getBottom() - 10.0f });
            panel.mouseDown(makeMouseEvent(panel, kp, juce::ModifierKeys::leftButtonModifier));
            const auto st = pumpAudio(proc, 6, 256);
            checkFmt(st.peak > 0.01f && isBitSet(testNote, proc.heldNotesLo(), proc.heldNotesHi()),
                     "Onscreen key click produces audio & sets heldNotes for MIDI " + juce::String(testNote));
            panel.mouseUp(makeMouseEvent(panel, kp, juce::ModifierKeys(), 1, kp));
            pumpAudio(proc, 3, 256);
            checkFmt(!isBitSet(testNote, proc.heldNotesLo(), proc.heldNotesHi()),
                     "Onscreen key release clears heldNotes for MIDI " + juce::String(testNote));
        }

        // Top vs Bottom Y velocity response.
        {
            const auto kr = panel.keyBoundsForMidi(60);
            const auto topPt = panel.logicalToComponent({ kr.getCentreX(), kr.getY() + 6.0f });
            const auto botPt = panel.logicalToComponent({ kr.getCentreX(), kr.getBottom() - 6.0f });
            panel.mouseDown(makeMouseEvent(panel, topPt, juce::ModifierKeys::leftButtonModifier));
            const auto stTop = pumpAudio(proc, 6, 256);
            panel.mouseUp(makeMouseEvent(panel, topPt, juce::ModifierKeys(), 1, topPt));
            pumpAudio(proc, 4, 256);

            panel.mouseDown(makeMouseEvent(panel, botPt, juce::ModifierKeys::leftButtonModifier));
            const auto stBot = pumpAudio(proc, 6, 256);
            panel.mouseUp(makeMouseEvent(panel, botPt, juce::ModifierKeys(), 1, botPt));
            pumpAudio(proc, 4, 256);
            check(stBot.rms > stTop.rms * 1.4, "Keybed vertical Y velocity produces higher amplitude at bottom vs top");
        }

        // Glissando + clean off-keybed release BEFORE mouseUp.
        {
            const auto c3 = panel.keyBoundsForMidi(48);
            const auto d3 = panel.keyBoundsForMidi(50);
            const auto pC3 = panel.logicalToComponent({ c3.getCentreX(), c3.getBottom() - 12.0f });
            const auto pD3 = panel.logicalToComponent({ d3.getCentreX(), d3.getBottom() - 12.0f });
            const auto pOff = panel.logicalToComponent({ c3.getCentreX(), panel.keybedBounds().getY() - 25.0f });

            panel.mouseDown(makeMouseEvent(panel, pC3, juce::ModifierKeys::leftButtonModifier));
            pumpAudio(proc, 2, 256);
            check(isBitSet(48, proc.heldNotesLo(), proc.heldNotesHi()), "Glissando starts on C3 (48)");

            panel.mouseDrag(makeMouseEvent(panel, pD3, juce::ModifierKeys::leftButtonModifier, 1, pC3));
            pumpAudio(proc, 2, 256);
            check(!isBitSet(48, proc.heldNotesLo(), proc.heldNotesHi()) && isBitSet(50, proc.heldNotesLo(), proc.heldNotesHi()),
                  "Glissando cleanly transitions from C3 to D3");

            panel.mouseDrag(makeMouseEvent(panel, pOff, juce::ModifierKeys::leftButtonModifier, 1, pC3));
            pumpAudio(proc, 2, 256);
            check(proc.heldNotesLo() == 0 && proc.heldNotesHi() == 0,
                  "Dragging off keybed releases note BEFORE mouseUp");
            panel.mouseUp(makeMouseEvent(panel, pOff, juce::ModifierKeys(), 1, pC3));
        }

        // Right-click plays zero notes & overlapping press releases prior note.
        {
            const auto c4 = panel.keyBoundsForMidi(60);
            const auto e4 = panel.keyBoundsForMidi(64);
            const auto pC4 = panel.logicalToComponent({ c4.getCentreX(), c4.getBottom() - 10.0f });
            const auto pE4 = panel.logicalToComponent({ e4.getCentreX(), e4.getBottom() - 10.0f });

            panel.mouseDown(makeMouseEvent(panel, pC4, juce::ModifierKeys::rightButtonModifier));
            pumpAudio(proc, 2, 256);
            check(proc.heldNotesLo() == 0 && proc.heldNotesHi() == 0, "Right-click on keybed plays zero notes");

            panel.mouseDown(makeMouseEvent(panel, pC4, juce::ModifierKeys::leftButtonModifier));
            pumpAudio(proc, 2, 256);
            // Right-click down+up while holding left keybed drag must NOT cancel held note!
            panel.mouseDown(makeMouseEvent(panel, pC4, juce::ModifierKeys::leftButtonModifier | juce::ModifierKeys::rightButtonModifier));
            panel.mouseUp(makeMouseEvent(panel, pC4, juce::ModifierKeys::rightButtonModifier, 1, pC4));
            pumpAudio(proc, 2, 256);
            check(isBitSet(60, proc.heldNotesLo(), proc.heldNotesHi()),
                  "Right-click press/release during active keybed drag never strands or cancels held note");
            panel.mouseDown(makeMouseEvent(panel, pE4, juce::ModifierKeys::leftButtonModifier));
            pumpAudio(proc, 2, 256);
            check(!isBitSet(60, proc.heldNotesLo(), proc.heldNotesHi()) && isBitSet(64, proc.heldNotesLo(), proc.heldNotesHi()),
                  "Overlapping left press releases prior note");
            panel.mouseUp(makeMouseEvent(panel, pE4, juce::ModifierKeys(), 1, pE4));
            pumpAudio(proc, 2, 256);
        }

        // Host MIDI noteOn / noteOff updates heldNotesLo/Hi.
        {
            juce::MidiBuffer onM, offM;
            onM.addEvent(juce::MidiMessage::noteOn(1, 67, juce::uint8(100)), 0);
            pumpAudio(proc, 2, 256, &onM);
            check(isBitSet(67, proc.heldNotesLo(), proc.heldNotesHi()), "Host MIDI noteOn sets heldNotesHi");
            offM.addEvent(juce::MidiMessage::noteOff(1, 67), 0);
            pumpAudio(proc, 2, 256, &offM);
            check(!isBitSet(67, proc.heldNotesLo(), proc.heldNotesHi()), "Host MIDI noteOff clears heldNotesHi");
        }

        // Bypass ends the held notes, so their keys go dark.
        {
            juce::MidiBuffer onM, offM;
            onM.addEvent(juce::MidiMessage::noteOn(1, 67, juce::uint8(100)), 0);
            pumpAudio(proc, 2, 256, &onM);
            const bool litBeforeBypass = isBitSet(67, proc.heldNotesLo(), proc.heldNotesHi());
            juce::AudioBuffer<float> bypassBuf(2, 256);
            juce::MidiBuffer bypassMidi;
            proc.processBlockBypassed(bypassBuf, bypassMidi);
            std::printf("    Held-note mask after bypass: lo 0x%llx hi 0x%llx\n",
                        static_cast<unsigned long long>(proc.heldNotesLo()), static_cast<unsigned long long>(proc.heldNotesHi()));
            check(litBeforeBypass && proc.heldNotesLo() == 0 && proc.heldNotesHi() == 0,
                  "Bypass clears the lit key of a held note");
            offM.addEvent(juce::MidiMessage::noteOff(1, 67), 0);
            pumpAudio(proc, 2, 256, &offM);
        }

        // The ENV 2 release falls 40 dB in its set time, so -60 dB takes 1.5 times as long.
        check(proc.getTailLengthSeconds() >= 1.5 * atc1::ExpAdsr::paramToSeconds(127),
              "Tail covers the longest ENV 2 release to -60 dB");

        // Editor destruction mid-press releases keybed note.
        {
            auto tmpEd = std::make_unique<OpenAMAtc1Editor>(proc);
            tmpEd->setBounds(0, 0, 1440, kExpandedEditorH);
            const auto kr = tmpEd->panel().keyBoundsForMidi(62);
            const auto kp = tmpEd->panel().logicalToComponent({ kr.getCentreX(), kr.getBottom() - 10.0f });
            tmpEd->panel().mouseDown(makeMouseEvent(tmpEd->panel(), kp, juce::ModifierKeys::leftButtonModifier));
            pumpAudio(proc, 2, 256);
            check(isBitSet(62, proc.heldNotesLo(), proc.heldNotesHi()), "Temp editor keybed press active");
            tmpEd.reset();
            pumpAudio(proc, 2, 256);
            check(proc.heldNotesLo() == 0 && proc.heldNotesHi() == 0,
                  "Destroying editor mid-press releases active keybed note");
        }

        // 4d. QWERTY & focusLost() via ed->syncQwertyKeys(pred, mods).
        {
            ed->syncQwertyKeys([](int c) { return c == 'Q'; }, juce::ModifierKeys());
            const auto stQ = pumpAudio(proc, 6, 256);
            check(isBitSet(60, proc.heldNotesLo(), proc.heldNotesHi()) && stQ.peak > 0.01f,
                  "QWERTY 'Q' triggers MIDI 60 and produces audio > 0.01");

            ed->focusLost(juce::Component::focusChangedDirectly);
            pumpAudio(proc, 2, 256);
            check(!isBitSet(60, proc.heldNotesLo(), proc.heldNotesHi()),
                  "focusLost() releases held QWERTY MIDI 60");

            // 'Z' + Esc releases + clean retrigger.
            ed->syncQwertyKeys([](int c) { return c == 'Z'; }, juce::ModifierKeys());
            pumpAudio(proc, 2, 256);
            check(isBitSet(48, proc.heldNotesLo(), proc.heldNotesHi()), "QWERTY 'Z' activates MIDI 48");
            ed->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));
            pumpAudio(proc, 2, 256);
            check(proc.heldNotesLo() == 0 && proc.heldNotesHi() == 0, "Esc releases QWERTY note and panics");
            ed->syncQwertyKeys([](int c) { return c == 'Z'; }, juce::ModifierKeys());
            pumpAudio(proc, 2, 256);
            check(isBitSet(48, proc.heldNotesLo(), proc.heldNotesHi()), "QWERTY 'Z' retriggers cleanly after Esc");
            ed->syncQwertyKeys([](int) { return false; }, juce::ModifierKeys());
            pumpAudio(proc, 2, 256);

            // Cmd+C triggers zero notes.
            ed->syncQwertyKeys([](int c) { return c == 'C'; }, juce::ModifierKeys::commandModifier);
            pumpAudio(proc, 2, 256);
            check(proc.heldNotesLo() == 0 && proc.heldNotesHi() == 0, "Cmd+C triggers zero QWERTY notes");

            // Releasing 'Q' while Cmd is held STILL releases MIDI 60!
            ed->syncQwertyKeys([](int c) { return c == 'Q'; }, juce::ModifierKeys());
            pumpAudio(proc, 2, 256);
            check(isBitSet(60, proc.heldNotesLo(), proc.heldNotesHi()), "QWERTY 'Q' held before Cmd release test");
            ed->syncQwertyKeys([](int) { return false; }, juce::ModifierKeys::commandModifier);
            pumpAudio(proc, 2, 256);
            check(!isBitSet(60, proc.heldNotesLo(), proc.heldNotesHi()),
                  "Releasing 'Q' while Cmd is held still releases MIDI 60");

            // Destroying editor while 'E' held releases MIDI 64.
            {
                auto tmpEd = std::make_unique<OpenAMAtc1Editor>(proc);
                tmpEd->syncQwertyKeys([](int c) { return c == 'E'; }, juce::ModifierKeys());
                pumpAudio(proc, 2, 256);
                check(isBitSet(64, proc.heldNotesLo(), proc.heldNotesHi()), "QWERTY 'E' holds MIDI 64");
                tmpEd.reset();
                pumpAudio(proc, 2, 256);
                check(!isBitSet(64, proc.heldNotesLo(), proc.heldNotesHi()),
                      "Destroying editor while QWERTY 'E' held releases MIDI 64");
            }

            // 4e. UI Keyboard, QWERTY, Wheels & Panic MUST work even when MidiChannel = 2!
            {
                proc.uiSetParam(atc1::ParamId::MidiChannel, 2);
                pumpAudio(proc, 1, 256);

                // External MIDI ch 1 is ignored; external ch 2 plays.
                juce::MidiBuffer ch1Msg, ch2Msg, ch2Off;
                ch1Msg.addEvent(juce::MidiMessage::noteOn(1, 60, juce::uint8(100)), 0);
                pumpAudio(proc, 2, 256, &ch1Msg);
                check(!isBitSet(60, proc.heldNotesLo(), proc.heldNotesHi()),
                      "External MIDI ch 1 filtered when MidiChannel = 2");
                ch2Msg.addEvent(juce::MidiMessage::noteOn(2, 60, juce::uint8(100)), 0);
                pumpAudio(proc, 2, 256, &ch2Msg);
                check(isBitSet(60, proc.heldNotesLo(), proc.heldNotesHi()),
                      "External MIDI ch 2 plays when MidiChannel = 2");
                ch2Off.addEvent(juce::MidiMessage::noteOff(2, 60), 0);
                pumpAudio(proc, 2, 256, &ch2Off);

                // Internal UI QWERTY, Pitch Wheel, Mod Wheel & MIDI Panic bypass channel filter!
                ed->syncQwertyKeys([](int c) { return c == 'Q'; }, juce::ModifierKeys());
                proc.uiSetPitchBend(0.6f);
                proc.uiSetModWheel(0.5f);
                const auto stCh2 = pumpAudio(proc, 4, 256);
                check(isBitSet(60, proc.heldNotesLo(), proc.heldNotesHi()) && stCh2.peak > 0.01f
                      && proc.pitchBendNow() > 0.4f && proc.modWheelNow() > 0.4f,
                      "UI QWERTY, Pitch Wheel & Mod Wheel work even when MidiChannel = 2");

                proc.uiPanic();
                proc.uiResetAllControllers();
                ed->syncQwertyKeys([](int) { return false; }, juce::ModifierKeys());
                pumpAudio(proc, 2, 256);
                check(proc.heldNotesLo() == 0 && proc.heldNotesHi() == 0
                      && std::abs(proc.pitchBendNow()) < 0.01f && proc.modWheelNow() < 0.01f,
                      "UI MIDI Panic & Reset All Controllers work even when MidiChannel = 2");

                proc.uiSetParam(atc1::ParamId::MidiChannel, 0);
                pumpAudio(proc, 1, 256);
            }
        }
    }

    // -------------------------------------------------------------------------
    // 5. Bit-Identical Render Determinism Check
    // -------------------------------------------------------------------------
    {
        proc.uiSelectProgram(OpenAMAtc1Processor::kFirstFactoryBankIndex, 6); // Bank 2: MINI #135 Black Bubble
        ed->panel().setExpanded(true, false);
        const auto imgA = renderPanelImage(*ed, 1440, kExpandedEditorH, 1.0f);
        const auto imgB = renderPanelImage(*ed, 1440, kExpandedEditorH, 1.0f);
        check(imagesBitIdentical(imgA, imgB), "Deterministic UI renders are 100% bit-identical");
    }

    std::printf("OpenAMATC1Shot UI invariants: %s (%d failures)\n", gFails == 0 ? "PASSED" : "FAILED", gFails);
}

void renderScreenshots(const juce::File& outDir, const juce::File& tempStorage) {
    outDir.createDirectory();
    auto procOwner = std::make_unique<OpenAMAtc1Processor>();
    auto& proc = *procOwner;
    proc.setTestStorageFolder(tempStorage);
    proc.prepareToPlay(48000.0, 256);

    auto ed = std::make_unique<OpenAMAtc1Editor>(proc);
    ed->setDeterministicSnapshotMode(true);

    // 1. Expanded default view (1x = 1440x1204 & 2x = 2880x2408 for crisp crops): Bank 1 #007 Black Bubble (MINI).
    proc.uiSelectProgram(0, 6);
    ed->panel().setExpanded(true, false);
    const auto preview1x = renderPanelImage(*ed, 1440, kExpandedEditorH, 1.0f);
    savePng(preview1x, outDir.getChildFile("preview.png"));
    savePng(renderPanelImage(*ed, 1440, kExpandedEditorH, 2.0f), outDir.getChildFile("preview_2x.png"));

    // 2. 0.75x scale view (1080x903).
    savePng(renderPanelImage(*ed, 1080, juce::roundToInt(static_cast<float>(kExpandedEditorH) * 0.75f), 1.0f),
            outDir.getChildFile("scale_075.png"));

    // 3. Compact 3-deck view (1440x704).
    ed->panel().setExpanded(false, false);
    savePng(renderPanelImage(*ed, 1440, kCompactEditorH, 1.0f), outDir.getChildFile("compact.png"));

    // 4. Lit performance state (expanded, SEM active in BP mode, Analog Unison + Poly active, Mod Wheel 0.72, held C3+E3+G3 chord, live DSP scope & meter).
    ed->panel().setExpanded(true, false);
    proc.uiSelectProgram(1, 0); // Bank 2 SEM
    proc.uiSetParam(atc1::ParamId::CartridgeType, 1);
    proc.uiSetParam(atc1::ParamId::SemFilterMode, 1); // BP
    proc.uiSetParam(atc1::ParamId::VcfCutoff, 72);    // Audible singing midrange BP peak for visible scope & meter
    proc.uiSetParam(atc1::ParamId::Env2Attack, 0);
    proc.uiSetParam(atc1::ParamId::Env2Sustain, 127);
    proc.uiSetParam(atc1::ParamId::UnisonOn, 1);
    proc.uiSetParam(atc1::ParamId::UnisonPoly, 1);
    proc.uiSetParam(atc1::ParamId::UnisonVoices, 4);
    proc.uiSetModWheel(0.72f);
    proc.uiNoteOn(48, 110);
    proc.uiNoteOn(52, 105);
    proc.uiNoteOn(55, 100);
    pumpAudio(proc, 10, 256);
    ed->setDeterministicSnapshotMode(false);
    savePng(renderPanelImage(*ed, 1440, kExpandedEditorH, 1.0f), outDir.getChildFile("lit.png"));
    ed->setDeterministicSnapshotMode(true);
    proc.uiPanic();
    proc.uiSetModWheel(0.0f);
    pumpAudio(proc, 2, 256);

    // 5. All 4 Cartridge views (compact 3-deck showing each cartridge seated & active).
    ed->panel().setExpanded(false, false);
    const char* cartNames[4] = { "cart_mini.png", "cart_sem.png", "cart_303.png", "cart_2600.png" };
    for (int c = 0; c < 4; ++c) {
        proc.uiSelectProgram(c, 0);
        proc.uiSetParam(atc1::ParamId::CartridgeType, c);
        if (c == 2) proc.uiSetParam(atc1::ParamId::Accent303, 96);
        savePng(renderPanelImage(*ed, 1440, kCompactEditorH, 1.0f), outDir.getChildFile(cartNames[c]));
    }

    // 6. Patch Browser view (expanded 1440x1204 with PatchBrowserComponent open).
    proc.uiSelectProgram(0, 6);
    ed->panel().setExpanded(true, false);
    ed->setBounds(0, 0, 1440, kExpandedEditorH);
    ed->panel().setPatchBrowserVisible(true);
    savePng(renderPanelImage(*ed, 1440, kExpandedEditorH, 1.0f), outDir.getChildFile("browser.png"));
    ed->panel().setPatchBrowserVisible(false);

    std::printf("Rendered screenshots to %s\n", outDir.getFullPathName().toRawUTF8());
}

} // namespace

int main(int argc, char** argv) {
    juce::ScopedJuceInitialiser_GUI juceInit;
    WindowTxtGuard winGuard;

    const auto tempStorage = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                 .getChildFile("openam_atc1_shot_" + juce::String(juce::Time::currentTimeMillis()));
    tempStorage.createDirectory();

    bool runTests = false;
    juce::File renderDir;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--test-ui") {
            runTests = true;
            continue;
        }
        if (arg == "--render" && i + 1 < argc) {
            renderDir = juce::File::getCurrentWorkingDirectory().getChildFile(argv[++i]);
        }
    }
    if (!runTests && renderDir == juce::File{}) {
        runTests = true;
    }

    if (runTests) {
        runAllUiInvariants(tempStorage);
    }
    if (renderDir != juce::File{}) {
        renderScreenshots(renderDir, tempStorage);
    }

    tempStorage.deleteRecursively();
    return gFails == 0 ? 0 : 1;
}
