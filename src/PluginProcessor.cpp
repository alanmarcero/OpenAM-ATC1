/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-ATC1) */
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "Atc1FactoryNames.h"
#include "suite/PanelDialog.h"
#include "suite/PatchFolderIO.h"

#include <BinaryData.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace {

constexpr const char* kBankDisplayNamesAuth[OpenAMAtc1Processor::kTotalBanks] = {
    "Bank 1: Alan M Bank A (001-128)",
    "Bank 2: MINI (129-256)",
    "Bank 3: SEM (257-384)",
    "Bank 4: 303 (385-512)",
    "Bank 5: 2600 (513-640)",
    "User Bank"
};

constexpr const char* kBankDisplayNamesFree[OpenAMAtc1Processor::kTotalBanks] = {
    "Bank 1: Alan M Bank A (001-128)",
    "Bank 2: 24dB Ladder (129-256)",
    "Bank 3: 12dB SVF (257-384)",
    "Bank 4: 24dB Diode (385-512)",
    "Bank 5: 24dB 4-Pole (513-640)",
    "User Bank"
};

std::array<std::string, atc1::kBankPatchCount> parsePatchNameLines(const char* data, int size) {
    std::array<std::string, atc1::kBankPatchCount> names{};
    if (data == nullptr || size <= 0) return names;
    const auto lines = juce::StringArray::fromLines(juce::String::fromUTF8(data, size));
    const size_t count = std::min(static_cast<size_t>(lines.size()), atc1::kBankPatchCount);
    for (size_t i = 0; i < count; ++i) {
        names[i] = lines[static_cast<int>(i)].trim().toStdString();
    }
    return names;
}

bool loadNativePresetXml(const juce::String& xmlText, const juce::String& fallbackName, atc1::Patch& outPatch) {
    auto xml = juce::XmlDocument::parse(xmlText);
    if (xml == nullptr) return false;
    const auto tree = juce::ValueTree::fromXml(*xml);
    if (!tree.isValid() || !tree.hasType("OpenAMAtc1Preset")) return false;

    outPatch = atc1::makeInitPatch(0);
    const auto rawB64 = tree.getProperty("raw64", "").toString();
    if (rawB64.isNotEmpty()) {
        juce::MemoryBlock mb;
        if (mb.fromBase64Encoding(rawB64) && mb.getSize() == atc1::kRawPatchBytes) {
            atc1::decodePatchRaw(static_cast<const uint8_t*>(mb.getData()), atc1::kRawPatchBytes, outPatch, 0, 0);
        }
    }
    for (const auto& s : atc1::allParams()) {
        if (!tree.hasProperty(s.apvtsId)) continue;
        const int v = atc1::clampParam(s, static_cast<int>(tree.getProperty(s.apvtsId, s.defaultVal)));
        if (v != outPatch.get(s.id)) {
            outPatch.set(s.id, v);
        }
    }
    const auto nm = tree.getProperty("name", fallbackName).toString().trim();
    outPatch.name = (nm.isNotEmpty() ? nm : fallbackName).toStdString();
    return true;
}

bool isToggleControl(atc1::ControlKind kind) {
    return kind == atc1::ControlKind::Toggle;
}

uint32_t nextLcg(uint32_t& state) {
    state = state * 1664525u + 1013904223u;
    return state;
}

int randRange(uint32_t& state, int lo, int hi) {
    if (hi <= lo) return lo;
    const uint32_t span = static_cast<uint32_t>(hi - lo + 1);
    return lo + static_cast<int>((nextLcg(state) >> 8) % span);
}

void stripSuiteChildren(juce::ValueTree& tree) {
    if (auto c = tree.getChildWithName("MidiCcMappings"); c.isValid()) {
        tree.removeChild(c, nullptr);
    }
    if (auto c = tree.getChildWithName("LockedParams"); c.isValid()) {
        tree.removeChild(c, nullptr);
    }
}

} // namespace

juce::AudioProcessorValueTreeState::ParameterLayout OpenAMAtc1Processor::createParamLayout() {
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    for (size_t g = 0; g < atc1::kGroupCount; ++g) {
        const auto grpId = static_cast<atc1::GroupId>(g);
        auto group = std::make_unique<juce::AudioProcessorParameterGroup>(
            "grp_" + juce::String(static_cast<int>(g)),
            atc1::groupName(grpId),
            " | ");

        for (const auto& s : atc1::allParams()) {
            if (s.groupId != grpId) continue;
            auto attrs = juce::AudioParameterIntAttributes().withStringFromValueFunction(
                [id = s.id](int value, int) {
                    return juce::String(atc1::formatOption(atc1::spec(id), value));
                }).withValueFromStringFunction(
                [id = s.id](const juce::String& text) {
                    const auto& sp = atc1::spec(id);
                    const auto trimmed = text.trim();
                    for (int v = sp.minVal; v <= sp.maxVal; ++v) {
                        if (trimmed.equalsIgnoreCase(juce::String(atc1::formatOption(sp, v)))
                            || trimmed.equalsIgnoreCase(juce::String(atc1::formatValue(sp, v))))
                            return v;
                    }
                    if (sp.fmt == atc1::ParamFormat::Env3Dest) {
                        if (trimmed.equalsIgnoreCase("Main Pitch")) return 0;
                        if (trimmed.equalsIgnoreCase("X-Mod Level")) return 5;
                        if (trimmed.equalsIgnoreCase("Filter Res")) return 7;
                    }
                    if (sp.fmt == atc1::ParamFormat::ModDest && trimmed.equalsIgnoreCase("X-Mod Level")) {
                        return 4;
                    }
                    const bool isCenterAlias = trimmed.equalsIgnoreCase("c") || trimmed.equalsIgnoreCase("center");
                    if (sp.fmt == atc1::ParamFormat::PulseWidth) {
                        if (isCenterAlias) return 60;
                        const auto pctText = juce::String(std::clamp(trimmed.getIntValue(), 10, 90)) + "%";
                        for (int v = sp.minVal; v <= sp.maxVal; ++v) {
                            if (pctText == juce::String(atc1::formatOption(sp, v)))
                                return v;
                        }
                    }
                    if (sp.fmt == atc1::ParamFormat::Bipolar64) {
                        if (isCenterAlias) return 64;
                        return atc1::clampParam(sp, 64 + trimmed.getIntValue());
                    }
                    if (isCenterAlias && sp.bipolar) {
                        return atc1::clampParam(sp, 0);
                    }
                    return atc1::clampParam(sp, trimmed.getIntValue());
                });
            group->addChild(std::make_unique<juce::AudioParameterInt>(
                juce::ParameterID{ s.apvtsId, 1 },
                s.fullName,
                s.minVal,
                s.maxVal,
                s.defaultVal,
                attrs));
        }

        if (grpId == atc1::GroupId::Global) {
            auto gainAttrs = juce::AudioParameterFloatAttributes().withStringFromValueFunction(
                [](float value, int) {
                    if (value <= 0.0005f) return juce::String("-inf dB");
                    const float db = 20.0f * std::log10(value);
                    // Show -0.0 dB as 0.0 dB.
                    return juce::String(std::abs(db) < 0.05f ? 0.0f : db, 1) + " dB";
                }).withValueFromStringFunction(
                [](const juce::String& text) {
                    const auto t = text.trim();
                    if (t.containsIgnoreCase("inf")) return 0.0f;
                    if (t.equalsIgnoreCase("c") || t.equalsIgnoreCase("center")) return 1.0f;
                    return std::clamp(std::pow(10.0f, t.getFloatValue() / 20.0f), 0.0f, 1.5f);
                });
            group->addChild(std::make_unique<juce::AudioParameterFloat>(
                juce::ParameterID{ "master_gain", 1 },
                "Master Output",
                juce::NormalisableRange<float>(0.0f, 1.5f, 0.001f),
                0.90f,
                gainAttrs));
        }

        layout.add(std::move(group));
    }

    return layout;
}

OpenAMAtc1Processor::OpenAMAtc1Processor()
    : AudioProcessor(BusesProperties()
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)
                         .withInput("Ext In", juce::AudioChannelSet::stereo(), false)),
      apvts_(*this, nullptr, "PARAMS", createParamLayout()),
      midiCc_(apvts_) {
    for (const auto& s : atc1::allParams()) {
        const size_t idx = static_cast<size_t>(s.id);
        rawParams_[idx] = apvts_.getRawParameterValue(s.apvtsId);
        ccEntries_[idx] = midiCc_.findEntry(s.apvtsId);
        audioBaseParams_[idx] = s.defaultVal;
        lastAudioParams_[idx] = s.defaultVal;
    }
    masterGainParam_ = apvts_.getRawParameterValue("master_gain");
    ccMasterGain_ = midiCc_.findEntry("master_gain");

    for (auto& pt : scopeAtomic_) {
        pt.store(0.0f, std::memory_order_relaxed);
    }

    seedNativeCcMappings();
    loadEmbeddedFactoryBanks();
    reloadUserBank();
    audioUserBank_ = pendingUserBank_;
    audioUserBankCount_ = pendingUserBankCount_;
    hasPendingUserBank_.store(false, std::memory_order_release);

    // Load Bank 1, Patch 001 (Alan M Bank A) immediately on startup.
    const auto& firstPatch = factoryBanks_[0][0];
    applyPatchToState(firstPatch, 0, 0, juce::String(firstPatch.name), false, true);
    engine_.loadPatch(currentPatch_, true);
    audioBaseParams_ = currentPatch_.params;
    lastAudioParams_ = currentPatch_.params;
    audioObservedUiEpoch_ = uiPatchEpoch_;
    hasPendingPatch_.store(false, std::memory_order_release);
}

OpenAMAtc1Processor::~OpenAMAtc1Processor() = default;

void OpenAMAtc1Processor::seedNativeCcMappings() {
    for (const auto& s : atc1::allParams()) {
        if (s.nativeCc == atc1::kNoCc) continue;
        midiCc_.assignCc(s.apvtsId, static_cast<int>(s.nativeCc));
    }
    midiCc_.markSeeded(true);
}

void OpenAMAtc1Processor::loadEmbeddedFactoryBanks() {
    struct BankBlob {
        const char* data;
        int size;
        const char* namesData;
        int namesSize;
    };
    const BankBlob blobs[kFactoryBankCount] = {
        { BinaryData::Alan_M_ATC1_Bank_A_syx, BinaryData::Alan_M_ATC1_Bank_A_syxSize,
          BinaryData::Alan_M_ATC1_Bank_A_names_txt, BinaryData::Alan_M_ATC1_Bank_A_names_txtSize },
        { BinaryData::atc1_factory_1998_bank1_syx, BinaryData::atc1_factory_1998_bank1_syxSize, nullptr, 0 },
        { BinaryData::atc1_factory_1998_bank2_syx, BinaryData::atc1_factory_1998_bank2_syxSize, nullptr, 0 },
        { BinaryData::atc1_factory_1998_bank3_syx, BinaryData::atc1_factory_1998_bank3_syxSize, nullptr, 0 },
        { BinaryData::atc1_factory_1998_bank4_syx, BinaryData::atc1_factory_1998_bank4_syxSize, nullptr, 0 }
    };

    for (int b = 0; b < kFactoryBankCount; ++b) {
        const int cartIdx = cartridgeBankIndex(b);
        const int fallbackCart = (cartIdx >= 0) ? cartIdx : 0;
        const auto customNames = parsePatchNameLines(blobs[b].namesData, blobs[b].namesSize);
        std::vector<atc1::Patch> parsed;
        atc1::parseSysexStream(
            reinterpret_cast<const uint8_t*>(blobs[b].data),
            static_cast<size_t>(blobs[b].size),
            parsed);

        for (int i = 0; i < static_cast<int>(atc1::kBankPatchCount); ++i) {
            const size_t slot = static_cast<size_t>(i);
            atc1::Patch patch = (slot < parsed.size())
                ? parsed[slot]
                : atc1::makeInitPatch(fallbackCart);
            patch.sourceBank = b;
            patch.sourceSlot = i;
            if (slot < parsed.size() && patch.raw[55] > 3u) {
                patch.params[static_cast<size_t>(atc1::ParamId::CartridgeType)] = fallbackCart;
            }
            patch.name = (cartIdx >= 0) ? atc1::factoryPatchName(cartIdx, i) : customNames[slot];
            if (patch.name.empty()) {
                patch.name = "Alan M #" + std::to_string(i + 1);
            }
            factoryBanks_[static_cast<size_t>(b)][slot] = patch;
        }
    }
}

void OpenAMAtc1Processor::prepareToPlay(double sampleRate, int samplesPerBlock) {
    sampleRate_ = std::max(8000.0, sampleRate);
    const size_t scratchCap = static_cast<size_t>(std::max(samplesPerBlock, 4096));
    extInScratch_.assign(scratchCap, 0.0f);
    outgoingMidi_.ensureSize(atc1::kBankDumpBytes + 128);
    engine_.prepare(sampleRate_);
    setLatencySamples(engine_.latencySamples());
    syncEffectiveParamsToEngine();
}

void OpenAMAtc1Processor::releaseResources() {}

void OpenAMAtc1Processor::reset() {
    engine_.reset();
    modWheelMsb_ = 0;
    modWheelLsb_ = 0;
    bankSelectMsb_ = 0;
    sawBankMsbSincePc_ = false;
    bankSelectArmed_ = false;
    pitchBendNow_.store(0.0f, std::memory_order_relaxed);
    modWheelNow_.store(0.0f, std::memory_order_relaxed);
    heldNotesLo_.store(0, std::memory_order_relaxed);
    heldNotesHi_.store(0, std::memory_order_relaxed);
    syncEffectiveParamsToEngine();
}

bool OpenAMAtc1Processor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo()) {
        return false;
    }
    const auto& mainIn = layouts.getMainInputChannelSet();
    if (mainIn.isDisabled()) return true;
    if (mainIn == juce::AudioChannelSet::mono()) return true;
    if (mainIn == juce::AudioChannelSet::stereo()) return true;
    return false;
}

bool OpenAMAtc1Processor::isGlobalParam(atc1::ParamId id) const {
    return id == atc1::ParamId::MidiChannel
        || id == atc1::ParamId::MasterTune
        || id == atc1::ParamId::PatchVolume;
}

void OpenAMAtc1Processor::pushCommand(UiCommand cmd) {
    const auto scope = cmdFifo_.write(1);
    if (scope.blockSize1 > 0) {
        cmdBuffer_[static_cast<size_t>(scope.startIndex1)] = cmd;
        return;
    }
    if (scope.blockSize2 > 0) {
        cmdBuffer_[static_cast<size_t>(scope.startIndex2)] = cmd;
        return;
    }
    // Queue full: flag audio thread to panic so a dropped note-off never leaves a stuck note.
    cmdDropped_.store(true, std::memory_order_release);
}

void OpenAMAtc1Processor::enqueueAudioPatch(const atc1::Patch& patch, bool resetEnvs, uint64_t uiEpoch) {
    const juce::SpinLock::ScopedLockType guard(pendingPatchLock_);
    pendingPatch_ = patch;
    pendingResetEnvs_ = resetEnvs;
    pendingPatchEpoch_ = uiEpoch;
    hasPendingPatch_.store(true, std::memory_order_release);
}

std::array<atc1::Patch, atc1::kBankPatchCount> OpenAMAtc1Processor::buildCurrentBankForSysex() const {
    const int curBank = std::clamp(activeBank_.load(std::memory_order_relaxed), 0, kTotalBanks - 1);
    const int curSlot = std::max(0, activeSlot_.load(std::memory_order_relaxed));
    std::array<atc1::Patch, atc1::kBankPatchCount> patches{};
    if (curBank == kUserBankIndex) {
        for (auto& p : patches) {
            p = atc1::makeInitPatch(0);
        }
        const juce::ScopedLock sl(bankMutex_);
        const size_t copyCount = std::min(userBank_.size(), atc1::kBankPatchCount);
        for (size_t i = 0; i < copyCount; ++i) {
            patches[i] = userBank_[i];
        }
        if (curSlot < static_cast<int>(atc1::kBankPatchCount)) {
            patches[static_cast<size_t>(curSlot)] = currentPatch_;
        }
        return patches;
    }
    patches = factoryBanks_[static_cast<size_t>(curBank)];
    const int clampedSlot = std::clamp(curSlot, 0, static_cast<int>(atc1::kBankPatchCount) - 1);
    const juce::ScopedLock sl(bankMutex_);
    patches[static_cast<size_t>(clampedSlot)] = currentPatch_;
    return patches;
}

void OpenAMAtc1Processor::enqueueSysexBytes(const std::vector<uint8_t>& syx) {
    if (syx.empty() || syx.size() > txSysexBuf_.size()) return;
    const juce::SpinLock::ScopedLockType guard(txSysexLock_);
    std::memcpy(txSysexBuf_.data(), syx.data(), syx.size());
    txSysexLen_ = syx.size();
    hasTxSysex_.store(true, std::memory_order_release);
}

void OpenAMAtc1Processor::enqueueBankSysexTransmit() {
    std::array<atc1::Patch, atc1::kBankPatchCount> patches{};
    {
        const juce::ScopedLock readGuard(audioPendingReadMutex_);
        reconcilePendingAudioChangesLocked();
        flushDirtyApvtsToPatch();
        patches = buildCurrentBankForSysex();
    }
    enqueueSysexBytes(atc1::encodeBankSysex(patches));
}

void OpenAMAtc1Processor::enqueueSingleSysexTransmit() {
    std::vector<uint8_t> syx;
    {
        const juce::ScopedLock readGuard(audioPendingReadMutex_);
        reconcilePendingAudioChangesLocked();
        flushDirtyApvtsToPatch();
        const juce::ScopedLock sl(bankMutex_);
        syx = atc1::encodeSingleSysex(currentPatch_);
    }
    enqueueSysexBytes(syx);
}

void OpenAMAtc1Processor::pushAudioPendingEvent(const AudioPendingEvent& ev) noexcept {
    const auto scope = audioPendingFifo_.write(1);
    if (scope.blockSize1 > 0) {
        audioPendingRing_[static_cast<size_t>(scope.startIndex1)] = ev;
        return;
    }
    if (scope.blockSize2 > 0) {
        audioPendingRing_[static_cast<size_t>(scope.startIndex2)] = ev;
        return;
    }
    // Queue full (e.g., headless host firing >16 PCs without polling): publish into wait-free 3-slot triple buffer.
    audioOverflowSlots_[static_cast<size_t>(audioOverflowWriteIdx_)] = ev;
    const int prev = audioOverflowExchange_.exchange(audioOverflowWriteIdx_ | 0x04, std::memory_order_acq_rel);
    audioOverflowWriteIdx_ = prev & 0x03;
}

void OpenAMAtc1Processor::discardPendingAudioChangesLocked() const {
    auto* self = const_cast<OpenAMAtc1Processor*>(this);
    uint64_t maxSeq = self->reconciledAudioSeq_.load(std::memory_order_relaxed);
    auto trackSeq = [&](const AudioPendingEvent& ev) {
        if (ev.seq > maxSeq) {
            maxSeq = ev.seq;
        }
        if (ev.seq > self->lastAppliedEventSeq_) {
            self->lastAppliedEventSeq_ = ev.seq;
        }
        if (ev.bankSlotSeq > self->lastAppliedBankSlotSeq_) {
            self->lastAppliedBankSlotSeq_ = ev.bankSlotSeq;
        }
    };
    const int ready = self->audioPendingFifo_.getNumReady();
    if (ready > 0) {
        const auto scope = self->audioPendingFifo_.read(ready);
        for (int i = 0; i < scope.blockSize1; ++i) {
            trackSeq(self->audioPendingRing_[static_cast<size_t>(scope.startIndex1 + i)]);
        }
        for (int i = 0; i < scope.blockSize2; ++i) {
            trackSeq(self->audioPendingRing_[static_cast<size_t>(scope.startIndex2 + i)]);
        }
    }
    if ((self->audioOverflowExchange_.load(std::memory_order_acquire) & 0x04) != 0) {
        const int prev = self->audioOverflowExchange_.exchange(self->audioOverflowReadIdx_, std::memory_order_acq_rel);
        self->audioOverflowReadIdx_ = prev & 0x03;
        trackSeq(self->audioOverflowSlots_[static_cast<size_t>(self->audioOverflowReadIdx_)]);
    }
    self->reconciledAudioSeq_.store(maxSeq, std::memory_order_release);
}

void OpenAMAtc1Processor::publishAudioUserBank(const std::vector<atc1::Patch>& loaded) {
    const juce::SpinLock::ScopedLockType guard(pendingUserBankLock_);
    const size_t count = std::min(loaded.size(), atc1::kBankPatchCount);
    for (size_t i = 0; i < count; ++i) {
        pendingUserBank_[i].raw = loaded[i].raw;
        pendingUserBank_[i].params = loaded[i].params;
    }
    pendingUserBankCount_ = static_cast<int>(count);
    hasPendingUserBank_.store(true, std::memory_order_release);
}

void OpenAMAtc1Processor::applyDecodedAudioPatch(atc1::Patch& decoded, int bankHint, int slotHint, bool isSysex) {
    for (const auto& s : atc1::allParams()) {
        if (isGlobalParam(s.id) || midiCc_.isLocked(s.apvtsId)) {
            const int cur = engine_.getParam(s.id);
            if (cur != decoded.get(s.id)) {
                decoded.set(s.id, cur);
            }
            continue;
        }
        midiCc_.clearOverride(s.apvtsId);
    }
    engine_.loadPatch(decoded, false);
    audioBaseParams_ = decoded.params;
    lastAudioParams_ = decoded.params;
    ++audioEventSeq_;
    if (!isSysex) {
        audioLastPcSeq_ = audioEventSeq_;
        audioLastPcBank_ = bankHint;
        audioLastPcSlot_ = slotHint;
    }
    pushAudioPendingEvent({ decoded.raw, decoded.params, audioEventSeq_, audioLastPcSeq_,
                            audioObservedUiEpoch_, audioLastPcBank_, audioLastPcSlot_, bankHint, slotHint, isSysex });
}

void OpenAMAtc1Processor::drainUiCommands() {
    const int ready = cmdFifo_.getNumReady();
    if (ready <= 0) return;

    const auto scope = cmdFifo_.read(ready);
    auto processOne = [&](const UiCommand& c) {
        switch (c.kind) {
            case CmdKind::NoteOn: {
                if (!localControl_.load(std::memory_order_relaxed)) return;
                const auto msg = juce::MidiMessage::noteOn(
                    1, std::clamp(c.arg1, 0, 127), static_cast<juce::uint8>(std::clamp(c.arg2, 1, 127)));
                handleMidiMessage(msg, true);
                return;
            }
            case CmdKind::NoteOff: {
                const auto msg = juce::MidiMessage::noteOff(1, std::clamp(c.arg1, 0, 127));
                handleMidiMessage(msg, true);
                return;
            }
            case CmdKind::PitchWheel14: {
                const auto msg = juce::MidiMessage::pitchWheel(1, std::clamp(c.arg1, 0, 16383));
                handleMidiMessage(msg, true);
                return;
            }
            case CmdKind::ModWheelCc1: {
                const auto msg = juce::MidiMessage::controllerEvent(1, 1, std::clamp(c.arg1, 0, 127));
                handleMidiMessage(msg, true);
                return;
            }
            case CmdKind::Panic: {
                const auto msg = juce::MidiMessage::allSoundOff(1);
                handleMidiMessage(msg, true);
                return;
            }
            case CmdKind::ResetAllControllers: {
                const auto msg = juce::MidiMessage::controllerEvent(1, 121, 0);
                handleMidiMessage(msg, true);
                return;
            }
            case CmdKind::TxCc: {
                const int ch = engine_.getParam(atc1::ParamId::MidiChannel);
                const int txCh = ch > 0 ? ch : 1;
                outgoingMidi_.addEvent(
                    juce::MidiMessage::controllerEvent(txCh, std::clamp(c.arg1, 0, 127), std::clamp(c.arg2, 0, 127)),
                    0);
                return;
            }
        }
    };

    for (int i = 0; i < scope.blockSize1; ++i) {
        processOne(cmdBuffer_[static_cast<size_t>(scope.startIndex1 + i)]);
    }
    for (int i = 0; i < scope.blockSize2; ++i) {
        processOne(cmdBuffer_[static_cast<size_t>(scope.startIndex2 + i)]);
    }
}

void OpenAMAtc1Processor::handleMidiMessage(const juce::MidiMessage& msg, bool bypassChannelFilter) {
    if (msg.isMidiClock()) {
        engine_.onMidiClockTick();
        return;
    }
    if (msg.isMidiStart()) {
        engine_.onMidiClockStart();
        return;
    }

    // Filter external channel voice messages when MidiChannel > 0 (0 = OMNI).
    const int midiChParam = engine_.getParam(atc1::ParamId::MidiChannel);
    if (!bypassChannelFilter && midiChParam > 0 && msg.getChannel() > 0 && msg.getChannel() != midiChParam) {
        return;
    }

    const bool isRealtime = msg.getRawDataSize() == 1 && msg.getRawData()[0] >= 0xF8u;
    if (!isRealtime) {
        midiLedCountdown_.store(static_cast<int>(sampleRate_ * 0.08), std::memory_order_relaxed);
    }

    if (msg.isNoteOn()) {
        engine_.noteOn(msg.getNoteNumber(), msg.getVelocity());
        heldNotesLo_.store(engine_.heldNotesMaskLo(), std::memory_order_relaxed);
        heldNotesHi_.store(engine_.heldNotesMaskHi(), std::memory_order_relaxed);
        return;
    }

    if (msg.isNoteOff()) {
        engine_.noteOff(msg.getNoteNumber());
        heldNotesLo_.store(engine_.heldNotesMaskLo(), std::memory_order_relaxed);
        heldNotesHi_.store(engine_.heldNotesMaskHi(), std::memory_order_relaxed);
        return;
    }

    if (msg.isPitchWheel()) {
        const int raw = msg.getPitchWheelValue();
        const double norm = (raw == 8192)
            ? 0.0
            : std::clamp(static_cast<double>(raw - 8192) / 8191.0, -1.0, 1.0);
        engine_.setPitchBend(norm);
        pitchBendNow_.store(static_cast<float>(norm), std::memory_order_relaxed);
        return;
    }

    if (msg.isChannelPressure()) {
        engine_.setAftertouch(static_cast<double>(msg.getChannelPressureValue()) / 127.0);
        return;
    }

    if (msg.isAftertouch()) {
        engine_.setAftertouch(static_cast<double>(msg.getAfterTouchValue()) / 127.0);
        return;
    }

    if (msg.isProgramChange()) {
        const int prog = std::clamp(msg.getProgramChangeNumber(), 0, static_cast<int>(atc1::kBankPatchCount) - 1);
        const int bank = std::clamp(pendingBankSelect_, 0, kTotalBanks - 1);
        sawBankMsbSincePc_ = false;
        bankSelectArmed_ = false;
        bankSelectMsb_ = 0;

        atc1::Patch filtered;
        int slot = prog;
        if (bank == kUserBankIndex) {
            if (audioUserBankCount_ <= 0) return;
            slot = std::clamp(prog, 0, audioUserBankCount_ - 1);
            filtered.raw = audioUserBank_[static_cast<size_t>(slot)].raw;
            filtered.params = audioUserBank_[static_cast<size_t>(slot)].params;
        }
        if (bank < kFactoryBankCount) {
            const auto& src = factoryBanks_[static_cast<size_t>(bank)][static_cast<size_t>(slot)];
            filtered.raw = src.raw;
            filtered.params = src.params;
        }
        applyDecodedAudioPatch(filtered, bank, slot, false);
        return;
    }

    if (msg.isSysEx()) {
        const uint8_t* rawData = msg.getSysExData();
        const int rawSize = msg.getSysExDataSize();
        const bool isMfgHdr = rawData != nullptr && rawSize >= 8
            && rawData[0] == 0x00 && rawData[1] == 0x00 && rawData[2] == 0x4D
            && rawData[3] == atc1::kAtcModelId;
        if (!isMfgHdr) return;

        // Live 8,202-byte full bank dump (8,200 bytes inside F0..F7): audition active slot zero-alloc.
        if (rawSize == static_cast<int>(atc1::kBankDumpBytes - 2)
            && rawData[4] == atc1::kCmdBankDump && rawData[7] == atc1::kCountBankDump) {
            const int slot = std::clamp(audioLastPcSlot_, 0, static_cast<int>(atc1::kBankPatchCount) - 1);
            const uint8_t* payload = rawData + 8 + static_cast<size_t>(slot) * atc1::kRawPatchBytes;
            const int bHint = payload[55] <= 3u ? int(payload[55]) : 0;
            atc1::Patch decoded;
            if (atc1::decodePatchRaw(payload, atc1::kRawPatchBytes, decoded, bHint, slot, false)) {
                applyDecodedAudioPatch(decoded, bHint, slot, true);
            }
            return;
        }

        // Official 74-byte single-patch dump inside F0..F7 (72 bytes), plus legacy 72/71-byte variants.
        const bool isOfficialSingle = rawSize == 72
            && rawData[4] == atc1::kCmdBankDump && rawData[7] == atc1::kCountSingleDump;
        const bool isLegacySingle = (rawSize == 72 || rawSize == 71) && rawData[4] == atc1::kCmdSingleDump;
        if (!isOfficialSingle && !isLegacySingle) return;

        const bool isStdSingle = (rawSize == 72);
        const uint8_t* payload = rawData + (isStdSingle ? 8 : 7);
        const int bHint = isOfficialSingle
            ? (payload[55] <= 3u ? int(payload[55]) : 0)
            : (isStdSingle && rawData[5] <= 3u ? int(rawData[5]) : (payload[55] <= 3u ? int(payload[55]) : 0));
        const int sHint = isStdSingle ? (rawData[6] <= 127u ? int(rawData[6]) : 0) : (rawData[5] <= 127u ? int(rawData[5]) : 0);
        atc1::Patch decoded;
        if (atc1::decodePatchRaw(payload, atc1::kRawPatchBytes, decoded, bHint, sHint, false)) {
            applyDecodedAudioPatch(decoded, bHint, sHint, true);
        }
        return;
    }

    if (!msg.isController()) return;

    const int cc = msg.getControllerNumber();
    const int val = msg.getControllerValue();

    // MIDI Learn captures external incoming CCs 0-119 first (never internal UI events or channel mode CCs 120-127).
    if (!bypassChannelFilter && cc < 120 && midiCc_.isLearning()) {
        midiCc_.applyCc(cc, val);
        return;
    }

    if (cc != 0 && cc != 32) {
        bankSelectArmed_ = false;
    }

    // Apply mapped CCs (35 native + custom) before built-in handlers for external MIDI only,
    // so remapped external CCs never double-route and internal UI Panic/Mod Wheel cannot consume learnIndex_.
    if (!bypassChannelFilter && midiCc_.applyCc(cc, val)) {
        return;
    }

    // Standard performance & transport CCs (handled directly when unmapped).
    if (cc == 121) {
        // MIDI 1.0 RP-015: reset expressive controllers only; preserve parameter CC overrides (e.g. CC 7/105).
        modWheelMsb_ = 0;
        modWheelLsb_ = 0;
        engine_.resetAllControllers();
        pitchBendNow_.store(0.0f, std::memory_order_relaxed);
        modWheelNow_.store(0.0f, std::memory_order_relaxed);
        return;
    }

    if (cc == 120) {
        engine_.panic();
        heldNotesLo_.store(0, std::memory_order_relaxed);
        heldNotesHi_.store(0, std::memory_order_relaxed);
        return;
    }

    if (cc == 122) {
        localControl_.store(val >= 64, std::memory_order_relaxed);
        return;
    }

    if (cc == 123) {
        engine_.allNotesOff();
        heldNotesLo_.store(engine_.heldNotesMaskLo(), std::memory_order_relaxed);
        heldNotesHi_.store(engine_.heldNotesMaskHi(), std::memory_order_relaxed);
        return;
    }

    if (cc == 0) {
        bankSelectMsb_ = val;
        sawBankMsbSincePc_ = true;
        bankSelectArmed_ = (val == 0);
        return;
    }

    if (cc == 32) {
        const bool allowed = sawBankMsbSincePc_
            ? (bankSelectArmed_ && bankSelectMsb_ == 0)
            : (bankSelectMsb_ == 0);
        if (allowed) {
            pendingBankSelect_ = std::clamp(val, 0, kTotalBanks - 1);
        }
        bankSelectArmed_ = false;
        return;
    }

    if (cc == 64) {
        engine_.setSustainPedal(val >= 64);
        return;
    }

    if (cc == 1) {
        modWheelMsb_ = std::clamp(val, 0, 127);
        modWheelLsb_ = 0;
        const double norm = static_cast<double>(modWheelMsb_) / 127.0;
        engine_.setModWheel(norm);
        modWheelNow_.store(static_cast<float>(norm), std::memory_order_relaxed);
        return;
    }

    if (cc == 33) {
        modWheelLsb_ = std::clamp(val, 0, 127);
        const double norm = std::clamp(
            static_cast<double>(modWheelMsb_ * 128 + modWheelLsb_) / 16383.0, 0.0, 1.0);
        engine_.setModWheel(norm);
        modWheelNow_.store(static_cast<float>(norm), std::memory_order_relaxed);
        return;
    }

    // Standard unmapped fallback CCs routed through MidiCcMapping runtime overrides so
    // engine_ (via syncEffectiveParamsToEngine) and UiSnapshot stay synchronized & reset on CC 121.
    if (cc == 5) {
        midiCc_.setRuntimeOverride(atc1::spec(atc1::ParamId::GlideTime).apvtsId,
                                   static_cast<float>(std::clamp(val, 0, 127)));
        return;
    }
    if (cc == 7) {
        midiCc_.setRuntimeOverride(atc1::spec(atc1::ParamId::PatchVolume).apvtsId,
                                   static_cast<float>(std::clamp(val, 0, 127)));
        return;
    }
    if (cc == 65) {
        midiCc_.setRuntimeOverride(atc1::spec(atc1::ParamId::GlideOn).apvtsId,
                                   val >= 64 ? 1.0f : 0.0f);
    }
}

void OpenAMAtc1Processor::syncEffectiveParamsToEngine() {
    engine_.setPressureEnabled(pressureEnabled_.load(std::memory_order_relaxed));
    engine_.setGlideDefeatMask(glideDefeatMask_.load(std::memory_order_relaxed));
    engine_.setUnisonBody(unisonBody_.load(std::memory_order_relaxed));
    engine_.setUnisonVintage(unisonVintage_.load(std::memory_order_relaxed));
    const bool apvtsSynced = !reconcilingApvts_.load(std::memory_order_acquire)
        && reconciledAudioSeq_.load(std::memory_order_acquire) >= audioEventSeq_;

    for (size_t i = 0; i < atc1::kParamCount; ++i) {
        const auto* raw = rawParams_[i];
        if (raw == nullptr) continue;
        const auto id = static_cast<atc1::ParamId>(i);
        const auto& sp = atc1::allParams()[i];
        if (apvtsSynced) {
            audioBaseParams_[i] = atc1::clampParam(
                sp, static_cast<int>(std::lround(raw->load(std::memory_order_relaxed))));
        }
        int eff = audioBaseParams_[i];
        float overrideVal = 0.0f;
        if (MidiCcMapping::tryGetOverrideEntry(ccEntries_[i], overrideVal)) {
            eff = atc1::clampParam(sp, static_cast<int>(std::lround(overrideVal)));
        }
        if (eff != lastAudioParams_[i]) {
            lastAudioParams_[i] = eff;
            engine_.setParam(id, eff);
        }
    }
}

void OpenAMAtc1Processor::processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) {
    if (!bypassed_) {
        engine_.resetAllControllers();
        engine_.allNotesOff();
        heldNotesLo_.store(engine_.heldNotesMaskLo(), std::memory_order_relaxed);
        heldNotesHi_.store(engine_.heldNotesMaskHi(), std::memory_order_relaxed);
        bypassed_ = true;
    }
    buffer.clear();
}

void OpenAMAtc1Processor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) {
    juce::ScopedNoDenormals noDenormals;
    bypassed_ = false;
    if (cmdDropped_.exchange(false, std::memory_order_acq_rel)) {
        engine_.panic();
        heldNotesLo_.store(engine_.heldNotesMaskLo(), std::memory_order_relaxed);
        heldNotesHi_.store(engine_.heldNotesMaskHi(), std::memory_order_relaxed);
    }

    const int numSamples = buffer.getNumSamples();
    const int numOutCh = getTotalNumOutputChannels();
    const int numInCh = getTotalNumInputChannels();
    for (int ch = 2; ch < numOutCh; ++ch) {
        buffer.clear(ch, 0, numSamples);
    }

    // Forward host transport (playing, PPQ, BPM) into LFO 2 MIDI Clock Sync (zero alloc).
    if (auto* ph = getPlayHead()) {
        if (auto pos = ph->getPosition()) {
            const double bpm = pos->getBpm().orFallback(0.0);
            const double ppq = pos->getPpqPosition().orFallback(std::numeric_limits<double>::quiet_NaN());
            engine_.setHostTransport(pos->getIsPlaying(), ppq, bpm);
        }
    }

    // Non-blocking User Bank mirror swap for audio-thread Program Change.
    if (hasPendingUserBank_.load(std::memory_order_acquire)) {
        const juce::SpinLock::ScopedTryLockType guard(pendingUserBankLock_);
        if (guard.isLocked()) {
            audioUserBank_ = pendingUserBank_;
            audioUserBankCount_ = pendingUserBankCount_;
            hasPendingUserBank_.store(false, std::memory_order_release);
        }
    }

    // Non-blocking full patch swap from UI / state thread.
    if (hasPendingPatch_.load(std::memory_order_acquire)) {
        const juce::SpinLock::ScopedTryLockType guard(pendingPatchLock_);
        if (guard.isLocked()) {
            engine_.loadPatch(pendingPatch_, pendingResetEnvs_);
            audioObservedUiEpoch_ = pendingPatchEpoch_;
            audioBaseParams_ = pendingPatch_.params;
            lastAudioParams_ = pendingPatch_.params;
            hasPendingPatch_.store(false, std::memory_order_release);
        }
    }

    // Sync parameters before checking channel changes so held keys clear in the same block.
    syncEffectiveParamsToEngine();
    const int curMidiCh = engine_.getParam(atc1::ParamId::MidiChannel);
    if (curMidiCh != lastMidiChannel_) {
        lastMidiChannel_ = curMidiCh;
        engine_.allNotesOff();
        heldNotesLo_.store(engine_.heldNotesMaskLo(), std::memory_order_relaxed);
        heldNotesHi_.store(engine_.heldNotesMaskHi(), std::memory_order_relaxed);
    }

    // Drain UI commands through the exact same handleMidiMessage path as host MIDI.
    outgoingMidi_.clear();
    drainUiCommands();
    syncEffectiveParamsToEngine();

    // Emit any pre-prepared authentic 00 00 4D SysEx dump lock-free via pre-reserved buffer.
    if (hasTxSysex_.load(std::memory_order_acquire)) {
        const juce::SpinLock::ScopedTryLockType guard(txSysexLock_);
        if (guard.isLocked()) {
            if (txSysexLen_ > 0 && txSysexLen_ <= txSysexBuf_.size()) {
                outgoingMidi_.addEvent(txSysexBuf_.data(), static_cast<int>(txSysexLen_), 0);
            }
            hasTxSysex_.store(false, std::memory_order_release);
        }
    }

    // Capture mono-summed external audio input into pre-allocated scratch buffer before overwriting output.
    const bool hasExtIn = numInCh > 0 && !extInScratch_.empty();
    const float* inL = (hasExtIn && buffer.getNumChannels() > 0) ? buffer.getReadPointer(0) : nullptr;
    const float* inR = (hasExtIn && numInCh > 1 && buffer.getNumChannels() > 1) ? buffer.getReadPointer(1) : nullptr;
    const float masterGain = ccMasterGain_ != nullptr
        ? MidiCcMapping::valueForEntry(ccMasterGain_)
        : (masterGainParam_ != nullptr ? masterGainParam_->load(std::memory_order_relaxed) : 0.90f);

    float* outL = (buffer.getNumChannels() > 0) ? buffer.getWritePointer(0) : nullptr;
    float* outR = (buffer.getNumChannels() > 1) ? buffer.getWritePointer(1) : nullptr;

    // Sample-accurate MIDI event rendering in sub-blocks with zero heap allocation.
    int cursor = 0;
    const int scratchMax = static_cast<int>(extInScratch_.size());

    auto renderSpan = [&](int start, int count) {
        int offset = start;
        int remain = count;
        while (remain > 0) {
            const int chunk = std::min(remain, std::max(1, scratchMax));
            const float* extPtr = nullptr;
            if (hasExtIn && inL != nullptr) {
                for (int i = 0; i < chunk; ++i) {
                    const float l = std::isfinite(inL[offset + i]) ? inL[offset + i] : 0.0f;
                    const float rRaw = (inR != nullptr) ? inR[offset + i] : l;
                    const float r = std::isfinite(rRaw) ? rRaw : 0.0f;
                    extInScratch_[static_cast<size_t>(i)] = 0.5f * (l + r);
                }
                extPtr = extInScratch_.data();
            }
            engine_.processBlock(
                outL != nullptr ? (outL + offset) : nullptr,
                outR != nullptr ? (outR + offset) : nullptr,
                extPtr,
                chunk,
                masterGain);
            offset += chunk;
            remain -= chunk;
        }
    };

    for (const auto meta : midiMessages) {
        const int evtPos = std::clamp(meta.samplePosition, cursor, numSamples);
        if (evtPos > cursor) {
            renderSpan(cursor, evtPos - cursor);
            cursor = evtPos;
        }
        handleMidiMessage(meta.getMessage());
        syncEffectiveParamsToEngine();
    }
    if (cursor < numSamples) {
        renderSpan(cursor, numSamples - cursor);
    }

    // Update atomic output peak meters & MIDI LED countdown.
    float pL = 0.0f;
    float pR = 0.0f;
    for (int i = 0; i < numSamples; ++i) {
        if (outL != nullptr) pL = std::max(pL, std::abs(outL[i]));
        if (outR != nullptr) pR = std::max(pR, std::abs(outR[i]));
    }
    peakL_.store(pL, std::memory_order_relaxed);
    peakR_.store(pR, std::memory_order_relaxed);

    const int ledPrev = midiLedCountdown_.load(std::memory_order_relaxed);
    if (ledPrev > 0) {
        midiLedCountdown_.store(std::max(0, ledPrev - numSamples), std::memory_order_relaxed);
    }

    // Publish downsampled oscilloscope snapshot lock-free into atomics.
    const auto& engScope = engine_.scopeBuffer();
    const size_t wIdx = engine_.scopeWriteIndex();
    const size_t stride = atc1::Atc1Engine::kScopeSize / static_cast<size_t>(kScopePoints);
    for (int i = 0; i < kScopePoints; ++i) {
        const size_t srcIdx = (wIdx + static_cast<size_t>(i) * stride) % atc1::Atc1Engine::kScopeSize;
        scopeAtomic_[static_cast<size_t>(i)].store(engScope[srcIdx], std::memory_order_relaxed);
    }

    midiMessages.swapWith(outgoingMidi_);
}

void OpenAMAtc1Processor::applyPatchToState(const atc1::Patch& patch, int bankIndex, int slotIndex,
                                            const juce::String& name, bool respectLocks, bool resetEnvs) {
    const juce::ScopedLock readGuard(audioPendingReadMutex_);
    ++uiPatchEpoch_;
    discardPendingAudioChangesLocked();
    reconcilingApvts_.store(true, std::memory_order_release);

    atc1::Patch merged = patch;
    {
        const juce::ScopedLock sl(bankMutex_);
        for (const auto& s : atc1::allParams()) {
            const bool keepCurrent = isGlobalParam(s.id) || (respectLocks && midiCc_.isLocked(s.apvtsId));
            if (keepCurrent) {
                const int curVal = atc1::clampParam(
                    s, static_cast<int>(std::lround(midiCc_.valueFor(rawParams_[static_cast<size_t>(s.id)]))));
                if (curVal != merged.get(s.id)) {
                    merged.set(s.id, curVal);
                }
                continue;
            }
            midiCc_.clearOverride(s.apvtsId);
            if (auto* param = dynamic_cast<juce::RangedAudioParameter*>(apvts_.getParameter(s.apvtsId))) {
                const float norm = param->convertTo0to1(static_cast<float>(merged.get(s.id)));
                param->setValueNotifyingHost(norm);
            }
        }
        currentPatch_ = merged;
        editBaseParams_ = merged.params;
        currentPatchName_ = name;
    }

    activeBank_.store(std::clamp(bankIndex, 0, kTotalBanks - 1), std::memory_order_relaxed);
    activeSlot_.store(std::max(0, slotIndex), std::memory_order_relaxed);
    saveArmed_.store(false, std::memory_order_relaxed);
    compareActive_.store(false, std::memory_order_relaxed);

    enqueueAudioPatch(merged, resetEnvs, uiPatchEpoch_);
    reconcilingApvts_.store(false, std::memory_order_release);
}

void OpenAMAtc1Processor::flushDirtyApvtsToPatch() {
    const juce::ScopedLock sl(bankMutex_);
    for (const auto& s : atc1::allParams()) {
        const auto* raw = rawParams_[static_cast<size_t>(s.id)];
        if (raw == nullptr) continue;
        const int val = atc1::clampParam(s, static_cast<int>(std::lround(midiCc_.valueFor(raw))));
        if (val != currentPatch_.get(s.id)) {
            currentPatch_.set(s.id, val);
        }
    }
}

void OpenAMAtc1Processor::writeParamsToApvts(const std::array<int, atc1::kParamCount>& values) {
    for (size_t i = 0; i < atc1::kParamCount; ++i) {
        const auto& s = atc1::allParams()[i];
        midiCc_.clearOverride(s.apvtsId);
        if (auto* param = dynamic_cast<juce::RangedAudioParameter*>(apvts_.getParameter(s.apvtsId))) {
            param->setValueNotifyingHost(param->convertTo0to1(static_cast<float>(values[i])));
        }
    }
}

int OpenAMAtc1Processor::getNumPrograms() {
    return kFactoryBankCount * static_cast<int>(atc1::kBankPatchCount);
}

int OpenAMAtc1Processor::getCurrentProgram() {
    const int b = activeBank_.load(std::memory_order_relaxed);
    const int s = activeSlot_.load(std::memory_order_relaxed);
    if (b >= kFactoryBankCount) return 0;
    return std::clamp(b * static_cast<int>(atc1::kBankPatchCount) + s, 0, getNumPrograms() - 1);
}

void OpenAMAtc1Processor::setCurrentProgram(int index) {
    const int clamped = std::clamp(index, 0, getNumPrograms() - 1);
    uiSelectProgram(clamped / static_cast<int>(atc1::kBankPatchCount),
                    clamped % static_cast<int>(atc1::kBankPatchCount));
}

const juce::String OpenAMAtc1Processor::getProgramName(int index) {
    const int clamped = std::clamp(index, 0, getNumPrograms() - 1);
    const int b = clamped / static_cast<int>(atc1::kBankPatchCount);
    const int s = clamped % static_cast<int>(atc1::kBankPatchCount);
    return getPatchName(b, s);
}

int OpenAMAtc1Processor::getBankPatchCount(int bankIndex) const {
    if (bankIndex >= 0 && bankIndex < kFactoryBankCount) return static_cast<int>(atc1::kBankPatchCount);
    if (bankIndex == kUserBankIndex) {
        const juce::ScopedLock sl(bankMutex_);
        return static_cast<int>(userBank_.size());
    }
    return 0;
}

juce::String OpenAMAtc1Processor::getBankName(int bankIndex) const {
    if (bankIndex >= 0 && bankIndex < kTotalBanks) {
        return atc1::kTrademarkFree ? kBankDisplayNamesFree[bankIndex] : kBankDisplayNamesAuth[bankIndex];
    }
    return "Bank 1";
}

juce::String OpenAMAtc1Processor::getPatchName(int bankIndex, int slotIndex) const {
    if (bankIndex >= 0 && bankIndex < kFactoryBankCount) {
        const int s = std::clamp(slotIndex, 0, static_cast<int>(atc1::kBankPatchCount) - 1);
        return juce::String(factoryBanks_[static_cast<size_t>(bankIndex)][static_cast<size_t>(s)].name);
    }
    if (bankIndex == kUserBankIndex) {
        const juce::ScopedLock sl(bankMutex_);
        if (slotIndex >= 0 && slotIndex < static_cast<int>(userBank_.size())) {
            return juce::String(userBank_[static_cast<size_t>(slotIndex)].name);
        }
    }
    return "Empty";
}

void OpenAMAtc1Processor::reconcilePendingAudioChanges() const {
    const juce::ScopedLock readGuard(audioPendingReadMutex_);
    reconcilePendingAudioChangesLocked();
}

void OpenAMAtc1Processor::reconcilePendingAudioChangesLocked() const {
    if (audioPendingFifo_.getNumReady() <= 0
        && (audioOverflowExchange_.load(std::memory_order_acquire) & 0x04) == 0) {
        return;
    }

    auto* self = const_cast<OpenAMAtc1Processor*>(this);
    AudioPendingEvent latest{};
    bool hasAny = false;
    bool hasBankSlotUpdate = false;
    int latestBank = 0;
    int latestSlot = 0;
    uint64_t maxSeenSeq = self->reconciledAudioSeq_.load(std::memory_order_relaxed);

    auto consume = [&](const AudioPendingEvent& ev) {
        if (ev.seq > maxSeenSeq) {
            maxSeenSeq = ev.seq;
        }
        // Ignore older FIFO events drained after a newer overflow event, or stale pre-UI-patch events.
        if (ev.seq <= self->lastAppliedEventSeq_ || ev.uiEpoch < self->uiPatchEpoch_) {
            if (ev.bankSlotSeq > self->lastAppliedBankSlotSeq_) {
                self->lastAppliedBankSlotSeq_ = ev.bankSlotSeq;
            }
            return;
        }
        if (!hasAny || ev.seq >= latest.seq) {
            latest = ev;
            hasAny = true;
        }
        if (ev.bankSlotSeq > self->lastAppliedBankSlotSeq_) {
            self->lastAppliedBankSlotSeq_ = ev.bankSlotSeq;
            hasBankSlotUpdate = true;
            latestBank = ev.bank;
            latestSlot = ev.slot;
        }
    };

    const int ready = self->audioPendingFifo_.getNumReady();
    if (ready > 0) {
        const auto scope = self->audioPendingFifo_.read(ready);
        for (int i = 0; i < scope.blockSize1; ++i) {
            consume(self->audioPendingRing_[static_cast<size_t>(scope.startIndex1 + i)]);
        }
        for (int i = 0; i < scope.blockSize2; ++i) {
            consume(self->audioPendingRing_[static_cast<size_t>(scope.startIndex2 + i)]);
        }
    }
    if ((self->audioOverflowExchange_.load(std::memory_order_acquire) & 0x04) != 0) {
        const int prev = self->audioOverflowExchange_.exchange(self->audioOverflowReadIdx_, std::memory_order_acq_rel);
        self->audioOverflowReadIdx_ = prev & 0x03;
        consume(self->audioOverflowSlots_[static_cast<size_t>(self->audioOverflowReadIdx_)]);
    }
    if (!hasAny) {
        self->reconciledAudioSeq_.store(maxSeenSeq, std::memory_order_release);
        return;
    }
    if (latest.seq > self->lastAppliedEventSeq_) {
        self->lastAppliedEventSeq_ = latest.seq;
    }

    atc1::Patch pending{};
    pending.raw = latest.raw;
    pending.params = latest.params;
    const int safeBank = std::clamp(latest.isSysex ? latest.sysexBank : latest.bank, 0, kTotalBanks - 1);
    const int safeSlot = std::clamp(latest.isSysex ? latest.sysexSlot : latest.slot, 0, static_cast<int>(atc1::kBankPatchCount) - 1);
    pending.sourceBank = safeBank;
    pending.sourceSlot = safeSlot;
    if (latest.isSysex) {
        pending.name = "Live SysEx";
    }
    if (!latest.isSysex && safeBank < kFactoryBankCount) {
        pending.name = self->factoryBanks_[static_cast<size_t>(safeBank)][static_cast<size_t>(safeSlot)].name;
    }

    self->reconcilingApvts_.store(true, std::memory_order_release);
    {
        // Keep any post-PC/SysEx MIDI CC overrides intact on top of the reconciled host patch value,
        // so concurrent CCs are never wiped.
        const MidiCcMapping::ScopedSuppressAutoClear suppressCcClear(self->midiCc_);
        const juce::ScopedLock sl(self->bankMutex_);
        if (!latest.isSysex && safeBank == kUserBankIndex) {
            pending.name = (safeSlot >= 0 && safeSlot < static_cast<int>(self->userBank_.size()))
                ? self->userBank_[static_cast<size_t>(safeSlot)].name
                : std::string("User Patch");
        }
        for (const auto& s : atc1::allParams()) {
            const auto* raw = self->rawParams_[static_cast<size_t>(s.id)];
            const bool keepCurrent = self->isGlobalParam(s.id) || self->midiCc_.isLocked(s.apvtsId);
            if (keepCurrent) {
                const int curVal = raw != nullptr
                    ? atc1::clampParam(s, static_cast<int>(std::lround(self->midiCc_.valueFor(raw))))
                    : s.defaultVal;
                if (curVal != pending.get(s.id)) {
                    pending.set(s.id, curVal);
                }
                continue;
            }
            const int targetVal = pending.get(s.id);
            if (auto* param = dynamic_cast<juce::RangedAudioParameter*>(self->apvts_.getParameter(s.apvtsId))) {
                param->setValueNotifyingHost(param->convertTo0to1(static_cast<float>(targetVal)));
            }
        }
        self->currentPatch_ = pending;
        self->editBaseParams_ = pending.params;
        self->currentPatchName_ = juce::String(pending.name.empty() ? "Live SysEx" : pending.name);
    }

    if (hasBankSlotUpdate) {
        self->activeBank_.store(std::clamp(latestBank, 0, kTotalBanks - 1), std::memory_order_relaxed);
        self->activeSlot_.store(std::max(0, latestSlot), std::memory_order_relaxed);
    }
    self->saveArmed_.store(false, std::memory_order_relaxed);
    self->compareActive_.store(false, std::memory_order_relaxed);
    self->reconciledAudioSeq_.store(maxSeenSeq, std::memory_order_release);
    self->reconcilingApvts_.store(false, std::memory_order_release);
    self->stateRevision_.fetch_add(1, std::memory_order_relaxed);
}

OpenAMAtc1Processor::UiSnapshot OpenAMAtc1Processor::getUiSnapshot() const {
    // Reconcile & snapshot atomically under audioPendingReadMutex_ so concurrent UI/state readers stay monotonic.
    const juce::ScopedLock readGuard(audioPendingReadMutex_);
    reconcilePendingAudioChangesLocked();

    UiSnapshot snap;
    for (size_t i = 0; i < atc1::kParamCount; ++i) {
        const auto& sp = atc1::allParams()[i];
        const float eff = ccEntries_[i] != nullptr ? MidiCcMapping::valueForEntry(ccEntries_[i]) : static_cast<float>(sp.defaultVal);
        snap.params[i] = atc1::clampParam(sp, static_cast<int>(std::lround(eff)));
        snap.assignedCc[i] = ccEntries_[i] != nullptr ? ccEntries_[i]->binding.load().cc : -1;
    }
    snap.masterGain = ccMasterGain_ != nullptr
        ? MidiCcMapping::valueForEntry(ccMasterGain_)
        : (masterGainParam_ != nullptr ? masterGainParam_->load(std::memory_order_relaxed) : 0.90f);
    snap.activeBank = activeBank_.load(std::memory_order_relaxed);
    snap.activeSlot = activeSlot_.load(std::memory_order_relaxed);
    snap.bankPatchCount = getBankPatchCount(snap.activeBank);
    snap.bankName = getBankName(snap.activeBank);
    {
        const juce::ScopedLock sl(bankMutex_);
        snap.patchName = currentPatchName_;
        for (size_t i = 0; i < atc1::kParamCount; ++i) {
            if (!isGlobalParam(static_cast<atc1::ParamId>(i)) && snap.params[i] != editBaseParams_[i]) {
                snap.isEdited = true;
                break;
            }
        }
    }
    snap.selectedPad = selectedPad_.load(std::memory_order_relaxed);
    snap.selectedSubPress = selectedSubPress_.load(std::memory_order_relaxed);
    snap.activeEditParam = static_cast<atc1::ParamId>(
        std::clamp(activeEditParam_.load(std::memory_order_relaxed), 0, static_cast<int>(atc1::kParamCount) - 1));
    snap.holdExitBank = holdExitBank_.load(std::memory_order_relaxed);
    snap.holdSave = holdSave_.load(std::memory_order_relaxed);
    snap.saveArmed = saveArmed_.load(std::memory_order_relaxed);
    snap.compareActive = compareActive_.load(std::memory_order_relaxed);
    snap.pressureEnabled = pressureEnabled_.load(std::memory_order_relaxed);
    snap.glideDefeatMask = glideDefeatMask_.load(std::memory_order_relaxed);
    snap.unisonBody = unisonBody_.load(std::memory_order_relaxed);
    snap.unisonVintage = unisonVintage_.load(std::memory_order_relaxed);
    snap.pitchBend = pitchBendNow_.load(std::memory_order_relaxed);
    snap.modWheel = modWheelNow_.load(std::memory_order_relaxed);
    snap.heldNotesLo = heldNotesLo_.load(std::memory_order_relaxed);
    snap.heldNotesHi = heldNotesHi_.load(std::memory_order_relaxed);
    snap.peakL = peakL_.load(std::memory_order_relaxed);
    snap.peakR = peakR_.load(std::memory_order_relaxed);
    snap.midiLedLit = midiLedCountdown_.load(std::memory_order_relaxed) > 0;
    snap.isLearningCc = midiCc_.isLearning();
    snap.learningParamId = midiCc_.learningParamId();
    snap.learningParamName = midiCc_.learningDisplayName();
    snap.editorExpanded = editorExpanded_.load(std::memory_order_relaxed);
    snap.stateRevision = stateRevision_.load(std::memory_order_relaxed);
    snap.ccRevision = midiCc_.revision();
    for (int i = 0; i < kScopePoints; ++i) {
        snap.scope[static_cast<size_t>(i)] = scopeAtomic_[static_cast<size_t>(i)].load(std::memory_order_relaxed);
    }
    return snap;
}

void OpenAMAtc1Processor::uiTransmitParamCc(atc1::ParamId id, int rawValue) {
    const auto& s = atc1::spec(id);
    const int cc = midiCc_.assignment(s.apvtsId);
    if (cc < 0 || cc > 127) return;
    const int ccVal = std::clamp(static_cast<int>(std::lround(atc1::paramToNorm(s, rawValue) * 127.0f)), 0, 127);
    pushCommand({ CmdKind::TxCc, cc, ccVal });
}

void OpenAMAtc1Processor::uiSetParam(atc1::ParamId id, int rawValue) {
    reconcilePendingAudioChanges();
    saveArmed_.store(false, std::memory_order_relaxed);
    compareActive_.store(false, std::memory_order_relaxed);
    const auto& s = atc1::spec(id);
    const int clamped = atc1::clampParam(s, rawValue);
    midiCc_.clearOverride(s.apvtsId);
    if (auto* param = dynamic_cast<juce::RangedAudioParameter*>(apvts_.getParameter(s.apvtsId))) {
        param->beginChangeGesture();
        param->setValueNotifyingHost(param->convertTo0to1(static_cast<float>(clamped)));
        param->endChangeGesture();
    }
    activeEditParam_.store(static_cast<int>(id), std::memory_order_relaxed);
    uiTransmitParamCc(id, clamped);
}

void OpenAMAtc1Processor::uiSetHoldExitBank(bool held) {
    holdExitBank_.store(held, std::memory_order_relaxed);
}

void OpenAMAtc1Processor::uiSetHoldSave(bool held) {
    holdSave_.store(held, std::memory_order_relaxed);
}

void OpenAMAtc1Processor::uiSetHoldPressure(bool held) {
    holdPressure_.store(held, std::memory_order_relaxed);
}

void OpenAMAtc1Processor::uiSetHoldGlide(bool held) {
    holdGlide_.store(held, std::memory_order_relaxed);
}

void OpenAMAtc1Processor::uiSetUnisonBody(float body) {
    unisonBody_.store(std::clamp(body, 0.0f, 1.0f), std::memory_order_relaxed);
    stateRevision_.fetch_add(1, std::memory_order_relaxed);
}

void OpenAMAtc1Processor::uiSetUnisonVintage(float vintage) {
    unisonVintage_.store(std::clamp(vintage, 0.0f, 1.0f), std::memory_order_relaxed);
    stateRevision_.fetch_add(1, std::memory_order_relaxed);
}

void OpenAMAtc1Processor::uiClearSaveArmed() {
    saveArmed_.store(false, std::memory_order_relaxed);
}

void OpenAMAtc1Processor::uiToggleCompareOrMidiCh() {
    reconcilePendingAudioChanges();
    saveArmed_.store(false, std::memory_order_relaxed);
    std::array<int, atc1::kParamCount> cur{};
    for (size_t i = 0; i < atc1::kParamCount; ++i) {
        const auto& sp = atc1::allParams()[i];
        const auto* raw = rawParams_[i];
        const float eff = raw != nullptr ? midiCc_.valueFor(raw) : static_cast<float>(sp.defaultVal);
        cur[i] = atc1::clampParam(sp, static_cast<int>(std::lround(eff)));
    }
    bool edited = false;
    std::array<int, atc1::kParamCount> target{};
    const bool wasCompare = compareActive_.load(std::memory_order_relaxed);
    {
        const juce::ScopedLock sl(bankMutex_);
        if (wasCompare) {
            target = compareBackup_;
        }
        if (!wasCompare) {
            for (size_t i = 0; i < atc1::kParamCount; ++i) {
                if (!isGlobalParam(static_cast<atc1::ParamId>(i)) && cur[i] != editBaseParams_[i]) {
                    edited = true;
                    break;
                }
            }
            if (edited) {
                compareBackup_ = cur;
                target = editBaseParams_;
            }
        }
    }
    if (!wasCompare && !edited) {
        selectedPad_.store(atc1::PadSave, std::memory_order_relaxed);
        selectedSubPress_.store(0, std::memory_order_relaxed);
        activeEditParam_.store(static_cast<int>(atc1::ParamId::MidiChannel), std::memory_order_relaxed);
        return;
    }
    for (size_t i = 0; i < atc1::kParamCount; ++i) {
        if (isGlobalParam(static_cast<atc1::ParamId>(i))) {
            target[i] = cur[i];
        }
    }
    writeParamsToApvts(target);
    compareActive_.store(!wasCompare, std::memory_order_relaxed);
    stateRevision_.fetch_add(1, std::memory_order_relaxed);
}

void OpenAMAtc1Processor::uiPressPad(int padIndex) {
    if (padIndex < 0 || padIndex >= atc1::kNumFrontPads) return;

    // PadSave (19): double-press commits to User bank and returns to Patch Play Mode;
    // Hold EXIT/BANK + SAVE toggles Compare when edited or enters MIDI Channel setup.
    if (padIndex == atc1::PadSave) {
        if (holdExitBank_.load(std::memory_order_relaxed)) {
            uiToggleCompareOrMidiCh();
            return;
        }
        if (saveArmed_.load(std::memory_order_relaxed)) {
            juce::String patchName;
            {
                const juce::ScopedLock sl(bankMutex_);
                patchName = currentPatchName_;
            }
            saveCurrentToUserBank(patchName);
            saveArmed_.store(false, std::memory_order_relaxed);
            selectedPad_.store(atc1::PadExitBank, std::memory_order_relaxed);
            selectedSubPress_.store(0, std::memory_order_relaxed);
            return;
        }
        saveArmed_.store(true, std::memory_order_relaxed);
        return;
    }

    // PadExitBank (18): Hold PRESSURE + EXIT toggles MW-to-pressure doubling (OS 2.x);
    // Hold SAVE + EXIT/BANK transmits a bank dump; armed SAVE + EXIT/BANK only cancels SAVE.
    if (padIndex == atc1::PadExitBank) {
        if (holdPressure_.load(std::memory_order_relaxed)) {
            pressureEnabled_.store(!pressureEnabled_.load(std::memory_order_relaxed), std::memory_order_relaxed);
            stateRevision_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        if (holdSave_.load(std::memory_order_relaxed)) {
            enqueueBankSysexTransmit();
        }
        saveArmed_.store(false, std::memory_order_relaxed);
        selectedPad_.store(atc1::PadExitBank, std::memory_order_relaxed);
        selectedSubPress_.store(0, std::memory_order_relaxed);
        return;
    }

    // Hold SAVE + WAVE 1/2 transmits a 74-byte single-patch SysEx dump ([MANX] p. 23).
    if (padIndex == atc1::PadWave12 && holdSave_.load(std::memory_order_relaxed)) {
        enqueueSingleSysexTransmit();
        saveArmed_.store(false, std::memory_order_relaxed);
        return;
    }

    // Hold GLIDE + OSC 1 freq / OSC 2 freq / VCF freq toggles selective glide defeat (OS 2.x).
    if (holdGlide_.load(std::memory_order_relaxed)) {
        uint8_t bit = 0u;
        if (padIndex == atc1::PadOsc1Freq) bit = 0x01u;
        if (padIndex == atc1::PadOsc2FreqTune) bit = 0x02u;
        if (padIndex == atc1::PadVcfFreq) bit = 0x04u;
        if (bit != 0u) {
            glideDefeatMask_.fetch_xor(bit, std::memory_order_relaxed);
            stateRevision_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
    }

    saveArmed_.store(false, std::memory_order_relaxed);
    const int prevPad = selectedPad_.load(std::memory_order_relaxed);
    const int prevSub = selectedSubPress_.load(std::memory_order_relaxed);
    auto readParam = [&](atc1::ParamId p) {
        return static_cast<int>(std::lround(midiCc_.valueFor(rawParams_[static_cast<size_t>(p)])));
    };

    // PadInvert cycles the 2-bit (Env1Invert, Env3Invert) state: OFF -> VCF -> En3 -> F-3.
    if (padIndex == atc1::PadInvert) {
        int mask = (readParam(atc1::ParamId::Env1Invert) != 0 ? 1 : 0)
                 | (readParam(atc1::ParamId::Env3Invert) != 0 ? 2 : 0);
        if (prevPad == atc1::PadInvert) {
            mask = (mask + 1) & 3;
            uiSetParam(atc1::ParamId::Env1Invert, (mask & 1) != 0 ? 1 : 0);
            uiSetParam(atc1::ParamId::Env3Invert, (mask & 2) != 0 ? 1 : 0);
        }
        selectedPad_.store(atc1::PadInvert, std::memory_order_relaxed);
        selectedSubPress_.store(mask, std::memory_order_relaxed);
        activeEditParam_.store(
            static_cast<int>((mask & 2) != 0 ? atc1::ParamId::Env3Invert : atc1::ParamId::Env1Invert),
            std::memory_order_relaxed);
        return;
    }

    const int numSub = atc1::padSubPressCount(padIndex);
    int nextSub = 0;
    if (prevPad == padIndex && numSub > 1) {
        nextSub = (prevSub + 1) % numSub;
    }
    if (prevPad != padIndex) {
        if (padIndex == atc1::PadGlide && readParam(atc1::ParamId::GlideOn) != 0) nextSub = 1;
        if (padIndex == atc1::PadOsc1Pul && readParam(atc1::ParamId::Osc1Pul) != 0) nextSub = 1;
        if (padIndex == atc1::PadOsc2Pul && readParam(atc1::ParamId::Osc2Pul) != 0) nextSub = 1;
    }

    selectedPad_.store(padIndex, std::memory_order_relaxed);
    selectedSubPress_.store(nextSub, std::memory_order_relaxed);
    const auto pid = atc1::padToParam(padIndex, nextSub);
    if (pid == atc1::ParamId::Count) return;
    activeEditParam_.store(static_cast<int>(pid), std::memory_order_relaxed);

    // Clicking an already-selected single-function toggle pad flips it directly.
    const auto& s = atc1::spec(pid);
    if (prevPad == padIndex && numSub == 1 && isToggleControl(s.kind)) {
        uiSetParam(pid, readParam(pid) == 0 ? 1 : 0);
    }
}

void OpenAMAtc1Processor::uiStepEncoder(int deltaSteps) {
    if (deltaSteps == 0) return;
    saveArmed_.store(false, std::memory_order_relaxed);

    // Hold EXIT/BANK + encoder jumps +/-128 (bank jump) across available banks including User Bank.
    if (holdExitBank_.load(std::memory_order_relaxed)) {
        const int curBank = activeBank_.load(std::memory_order_relaxed);
        const int userCount = getBankPatchCount(kUserBankIndex);
        const int numBanks = userCount > 0 ? kTotalBanks : kFactoryBankCount;
        const int step = deltaSteps > 0 ? 1 : -1;
        const int nextBank = ((curBank + step) % numBanks + numBanks) % numBanks;
        const int count = std::max(1, getBankPatchCount(nextBank));
        uiSelectProgram(nextBank, std::clamp(activeSlot_.load(std::memory_order_relaxed), 0, count - 1));
        return;
    }

    // When EXIT/BANK pad is active (normal play mode), encoder steps programs 001..640.
    if (selectedPad_.load(std::memory_order_relaxed) == atc1::PadExitBank) {
        uiStepProgram(deltaSteps);
        return;
    }

    // The encoder steps the INVERT pad through its 4 states: OFF, UCF, En3, F-3 (manual p. 8).
    if (selectedPad_.load(std::memory_order_relaxed) == atc1::PadInvert) {
        auto readBit = [&](atc1::ParamId p) {
            return std::lround(midiCc_.valueFor(rawParams_[static_cast<size_t>(p)])) != 0 ? 1 : 0;
        };
        const int mask = readBit(atc1::ParamId::Env1Invert) | (readBit(atc1::ParamId::Env3Invert) << 1);
        const int nextMask = std::clamp(mask + deltaSteps, 0, 3);
        if (nextMask == mask) return;
        uiSetParam(atc1::ParamId::Env1Invert, nextMask & 1);
        uiSetParam(atc1::ParamId::Env3Invert, nextMask >> 1);
        selectedSubPress_.store(nextMask, std::memory_order_relaxed);
        activeEditParam_.store(
            static_cast<int>((nextMask & 2) != 0 ? atc1::ParamId::Env3Invert : atc1::ParamId::Env1Invert),
            std::memory_order_relaxed);
        return;
    }

    const auto pid = static_cast<atc1::ParamId>(
        std::clamp(activeEditParam_.load(std::memory_order_relaxed), 0, static_cast<int>(atc1::kParamCount) - 1));
    const auto& s = atc1::spec(pid);
    const int cur = static_cast<int>(std::lround(midiCc_.valueFor(rawParams_[static_cast<size_t>(pid)])));
    const int next = atc1::clampParam(s, cur + deltaSteps);
    if (next != cur) {
        uiSetParam(pid, next);
    }
}

void OpenAMAtc1Processor::uiSelectProgram(int bankIndex, int slotIndex) {
    const int bank = std::clamp(bankIndex, 0, kTotalBanks - 1);
    constexpr int kPerBank = static_cast<int>(atc1::kBankPatchCount);
    if (bank < kFactoryBankCount) {
        const int slot = ((slotIndex % kPerBank) + kPerBank) % kPerBank;
        const auto& p = factoryBanks_[static_cast<size_t>(bank)][static_cast<size_t>(slot)];
        applyPatchToState(p, bank, slot, juce::String(p.name), true, false);
        return;
    }

    atc1::Patch chosen;
    juce::String chosenName;
    int chosenSlot = 0;
    {
        const juce::ScopedLock sl(bankMutex_);
        if (userBank_.empty()) return;
        const int count = static_cast<int>(userBank_.size());
        chosenSlot = ((slotIndex % count) + count) % count;
        chosen = userBank_[static_cast<size_t>(chosenSlot)];
        chosenName = juce::String(chosen.name);
    }
    applyPatchToState(chosen, kUserBankIndex, chosenSlot, chosenName, true, false);
}

void OpenAMAtc1Processor::uiSelectBank(int bankIndex) {
    const int bank = std::clamp(bankIndex, 0, kTotalBanks - 1);
    if (bank == kUserBankIndex && getBankPatchCount(kUserBankIndex) == 0) {
        return;
    }
    const int count = std::max(1, getBankPatchCount(bank));
    const int slot = std::clamp(activeSlot_.load(std::memory_order_relaxed), 0, count - 1);
    uiSelectProgram(bank, slot);
}

void OpenAMAtc1Processor::uiStepProgram(int delta) {
    if (delta == 0) return;
    const int bank = activeBank_.load(std::memory_order_relaxed);
    const int slot = activeSlot_.load(std::memory_order_relaxed);
    constexpr int kPerBank = static_cast<int>(atc1::kBankPatchCount);

    if (bank < kFactoryBankCount) {
        const int total = kFactoryBankCount * kPerBank;
        const int curGlobal = bank * kPerBank + slot;
        const int nextGlobal = ((curGlobal + delta) % total + total) % total;
        uiSelectProgram(nextGlobal / kPerBank, nextGlobal % kPerBank);
        return;
    }

    const int userCount = getBankPatchCount(kUserBankIndex);
    if (userCount <= 0) return;
    uiSelectProgram(kUserBankIndex, ((slot + delta) % userCount + userCount) % userCount);
}

void OpenAMAtc1Processor::uiNoteOn(int midiNote, int velocity) {
    pushCommand({ CmdKind::NoteOn, std::clamp(midiNote, 0, 127), std::clamp(velocity, 1, 127) });
}

void OpenAMAtc1Processor::uiNoteOff(int midiNote) {
    pushCommand({ CmdKind::NoteOff, std::clamp(midiNote, 0, 127), 0 });
}

void OpenAMAtc1Processor::uiSetPitchWheel14(int raw0to16383) {
    pushCommand({ CmdKind::PitchWheel14, std::clamp(raw0to16383, 0, 16383), 0 });
}

void OpenAMAtc1Processor::uiSetPitchBend(float bipolarMinus1To1) {
    const float c = std::clamp(bipolarMinus1To1, -1.0f, 1.0f);
    const int raw = (std::abs(c) < 1e-5f)
        ? 8192
        : std::clamp(8192 + static_cast<int>(std::lround(c * 8191.0f)), 0, 16383);
    uiSetPitchWheel14(raw);
}

void OpenAMAtc1Processor::uiSetModWheelCc1(int val0to127) {
    pushCommand({ CmdKind::ModWheelCc1, std::clamp(val0to127, 0, 127), 0 });
}

void OpenAMAtc1Processor::uiSetModWheel(float norm0To1) {
    const int v = std::clamp(static_cast<int>(std::lround(std::clamp(norm0To1, 0.0f, 1.0f) * 127.0f)), 0, 127);
    uiSetModWheelCc1(v);
}

void OpenAMAtc1Processor::uiPanic() {
    pushCommand({ CmdKind::Panic, 0, 0 });
}

void OpenAMAtc1Processor::uiResetAllControllers() {
    pushCommand({ CmdKind::ResetAllControllers, 0, 0 });
}

void OpenAMAtc1Processor::uiInitPatch() {
    const int cart = static_cast<int>(std::lround(
        midiCc_.valueFor(rawParams_[static_cast<size_t>(atc1::ParamId::CartridgeType)])));
    atc1::Patch p = atc1::makeInitPatch(cart);
    applyPatchToState(p, activeBank_.load(), activeSlot_.load(), "Init Patch", true, true);
}

void OpenAMAtc1Processor::uiSendBankSysex() {
    enqueueBankSysexTransmit();
}

void OpenAMAtc1Processor::uiSendSingleSysex() {
    enqueueSingleSysexTransmit();
}

void OpenAMAtc1Processor::uiRandomizePatch(uint32_t seed) {
    uint32_t rng = seed == 0 ? 0xA7C12026u : seed;
    atc1::Patch p = atc1::makeInitPatch(randRange(rng, 0, 3));
    static constexpr int kOsc1Octaves[3] = { 0, 12, 24 };
    static constexpr int kOsc2Intervals[7] = { 0, 7, 12, 19, 24, 5, 12 };
    p.set(atc1::ParamId::Osc1Freq, kOsc1Octaves[static_cast<size_t>(randRange(rng, 0, 2))]);
    p.set(atc1::ParamId::Osc1Tri, randRange(rng, 0, 1));
    p.set(atc1::ParamId::Osc1Saw, 1);
    p.set(atc1::ParamId::Osc1Pul, randRange(rng, 0, 1));
    p.set(atc1::ParamId::Osc1Pw, randRange(rng, 18, 108));
    p.set(atc1::ParamId::Osc2Freq, kOsc2Intervals[static_cast<size_t>(randRange(rng, 0, 6))]);
    p.set(atc1::ParamId::Osc2Fine, randRange(rng, 48, 80));
    p.set(atc1::ParamId::Osc2Saw, randRange(rng, 0, 1));
    p.set(atc1::ParamId::Osc2Pul, 1);
    p.set(atc1::ParamId::Osc2Pw, randRange(rng, 18, 108));
    p.set(atc1::ParamId::Mix1, randRange(rng, 70, 120));
    p.set(atc1::ParamId::Mix2, randRange(rng, 40, 115));
    p.set(atc1::ParamId::NoiseLevel, randRange(rng, 0, 35));
    p.set(atc1::ParamId::VcfCutoff, randRange(rng, 28, 105));
    p.set(atc1::ParamId::VcfResonance, randRange(rng, 10, 96));
    p.set(atc1::ParamId::VcfKeytrack, randRange(rng, 0, 100));
    p.set(atc1::ParamId::Env1Amount, randRange(rng, 25, 110));
    p.set(atc1::ParamId::Env1Decay, randRange(rng, 20, 88));
    p.set(atc1::ParamId::Env1Sustain, randRange(rng, 0, 70));
    p.set(atc1::ParamId::Env2Decay, randRange(rng, 35, 95));
    p.set(atc1::ParamId::Env2Sustain, randRange(rng, 35, 110));
    p.set(atc1::ParamId::Env2Release, randRange(rng, 12, 65));
    p.set(atc1::ParamId::Lfo1Rate, randRange(rng, 18, 90));
    p.set(atc1::ParamId::Lfo1Depth, randRange(rng, 0, 55));
    p.set(atc1::ParamId::Lfo1Dest, randRange(rng, 0, 10));
    applyPatchToState(p, activeBank_.load(), activeSlot_.load(), "Random Patch", true, false);
}

juce::File OpenAMAtc1Processor::getStorageFolder() const {
    const juce::ScopedLock sl(bankMutex_);
    if (testStorageFolder_ != juce::File{}) {
        return testStorageFolder_;
    }
    return pdlg::docsOrAppData().getChildFile("OpenAM-ATC1");
}

void OpenAMAtc1Processor::setTestStorageFolder(const juce::File& folder) {
    {
        const juce::ScopedLock sl(bankMutex_);
        testStorageFolder_ = folder;
    }
    patchManager_.setDatabaseFile(folder.getChildFile("patch-db.json"));
    reloadUserBank();
}

void OpenAMAtc1Processor::reloadUserBank() {
    const auto dir = getStorageFolder();
    std::vector<atc1::Patch> loaded;

    if (dir.isDirectory()) {
        const auto files = suite::PatchBankManager::collectPatchFiles(
            dir, ".atc1;.syx;.mid", patchManager_.zipCacheDirectory(), true);

        for (const auto& f : files) {
            const auto baseName = f.getFileNameWithoutExtension();
            if (f.hasFileExtension(".atc1")) {
                atc1::Patch nativePatch;
                if (loadNativePresetXml(f.loadFileAsString(), baseName, nativePatch)) {
                    nativePatch.sourceBank = kUserBankIndex;
                    nativePatch.sourceSlot = static_cast<int>(loaded.size());
                    loaded.push_back(std::move(nativePatch));
                }
                continue;
            }
            juce::MemoryBlock mb;
            if (!f.loadFileAsData(mb) || mb.isEmpty()) continue;
            std::vector<atc1::Patch> patches;
            const auto* bytes = static_cast<const uint8_t*>(mb.getData());
            atc1::loadSyxOrMidBuffer(bytes, mb.getSize(), patches);
            const auto stdBase = baseName.toStdString();
            for (size_t i = 0; i < patches.size(); ++i) {
                patches[i].sourceBank = kUserBankIndex;
                patches[i].sourceSlot = static_cast<int>(loaded.size());
                patches[i].name = (patches.size() == 1)
                    ? stdBase
                    : (stdBase + " #" + std::to_string(i + 1));
                loaded.push_back(patches[i]);
            }
        }
    }

    publishAudioUserBank(loaded);
    {
        const juce::ScopedLock sl(bankMutex_);
        userBank_ = std::move(loaded);
    }
    rebuildPatchManagerBanks();
}

void OpenAMAtc1Processor::rebuildPatchManagerBanks() {
    std::vector<suite::BankRecord> recs;
    std::map<juce::String, std::vector<atc1::Patch>> extPatches;
    const auto storageDir = getStorageFolder();
    const auto zipCache = patchManager_.zipCacheDirectory();

    {
        const juce::ScopedLock sl(bankMutex_);
        for (int b = 0; b < kFactoryBankCount; ++b) {
            suite::BankRecord br;
            br.id = "atc1_factory_" + juce::String(b);
            br.name = getBankName(b);
            br.kind = suite::BankKind::Factory;
            br.readOnly = true;
            br.originalIndex = b;
            br.patches.reserve(atc1::kBankPatchCount);
            for (size_t s = 0; s < atc1::kBankPatchCount; ++s) {
                const auto& p = factoryBanks_[static_cast<size_t>(b)][s];
                suite::PatchRecord pr;
                pr.uri = br.id + "::" + juce::String(static_cast<int>(s));
                pr.bankId = br.id;
                pr.bankIndex = b;
                pr.slotIndex = static_cast<int>(s);
                pr.name = juce::String(p.name).trim();
                if (pr.name.isEmpty())
                    pr.name = "Patch " + juce::String(static_cast<int>(s) + 1).paddedLeft('0', 3);
                pr.stdCategory = suite::mapNativeCategoryToStandard({}, pr.name);
                pr.contentHash = suite::fnv1a64(p.raw.data(), p.raw.size());
                pr.readOnly = true;
                br.patches.push_back(std::move(pr));
            }
            recs.push_back(std::move(br));
        }

        suite::BankRecord ub;
        ub.id = "atc1_user";
        ub.name = "User Bank";
        ub.kind = suite::BankKind::User;
        ub.readOnly = false;
        ub.originalIndex = kUserBankIndex;
        ub.folderPath = storageDir;
        ub.patches.reserve(userBank_.size());
        for (size_t s = 0; s < userBank_.size(); ++s) {
            const auto& p = userBank_[s];
            suite::PatchRecord pr;
            pr.uri = ub.id + "::" + juce::String(static_cast<int>(s));
            pr.bankId = ub.id;
            pr.bankIndex = kUserBankIndex;
            pr.slotIndex = static_cast<int>(s);
            pr.name = juce::String(p.name).trim();
            if (pr.name.isEmpty())
                pr.name = "User " + juce::String(static_cast<int>(s) + 1).paddedLeft('0', 3);
            pr.stdCategory = suite::mapNativeCategoryToStandard({}, pr.name);
            pr.contentHash = suite::fnv1a64(p.raw.data(), p.raw.size());
            pr.readOnly = false;
            ub.patches.push_back(std::move(pr));
        }
        recs.push_back(std::move(ub));
    }

    int nextIdx = kTotalBanks;
    for (const auto& src : patchManager_.externalSources()) {
        if (!src.enabled) continue;
        const juce::File target(src.path);
        if (!target.exists()) continue;
        const auto files = suite::PatchBankManager::collectPatchFiles(target, ".atc1;.syx;.mid", zipCache, true);
        suite::BankRecord br;
        br.id = "ext_" + src.id;
        br.name = target.getFileNameWithoutExtension();
        br.kind = suite::BankKind::User;
        br.readOnly = true;
        br.originalIndex = nextIdx;
        br.folderPath = target;
        std::vector<atc1::Patch> loaded;
        for (const auto& f : files) {
            const auto baseName = f.getFileNameWithoutExtension();
            if (f.hasFileExtension(".atc1")) {
                atc1::Patch nativePatch;
                if (loadNativePresetXml(f.loadFileAsString(), baseName, nativePatch)) {
                    const int slot = static_cast<int>(loaded.size());
                    suite::PatchRecord pr;
                    pr.uri = br.id + "::" + juce::String(slot);
                    pr.bankId = br.id;
                    pr.bankIndex = nextIdx;
                    pr.slotIndex = slot;
                    pr.name = juce::String(nativePatch.name).trim();
                    pr.stdCategory = suite::mapNativeCategoryToStandard({}, pr.name);
                    pr.contentHash = suite::fnv1a64(nativePatch.raw.data(), nativePatch.raw.size());
                    pr.readOnly = true;
                    pr.sourceFile = f;
                    loaded.push_back(std::move(nativePatch));
                    br.patches.push_back(std::move(pr));
                }
                continue;
            }
            juce::MemoryBlock mb;
            if (!f.loadFileAsData(mb) || mb.isEmpty()) continue;
            std::vector<atc1::Patch> patches;
            atc1::loadSyxOrMidBuffer(static_cast<const uint8_t*>(mb.getData()), mb.getSize(), patches);
            for (size_t i = 0; i < patches.size(); ++i) {
                const int slot = static_cast<int>(loaded.size());
                patches[i].name = (patches.size() == 1)
                    ? baseName.toStdString()
                    : (baseName.toStdString() + " #" + std::to_string(i + 1));
                suite::PatchRecord pr;
                pr.uri = br.id + "::" + juce::String(slot);
                pr.bankId = br.id;
                pr.bankIndex = nextIdx;
                pr.slotIndex = slot;
                pr.name = juce::String(patches[i].name);
                pr.stdCategory = suite::mapNativeCategoryToStandard({}, pr.name);
                pr.contentHash = suite::fnv1a64(patches[i].raw.data(), patches[i].raw.size());
                pr.readOnly = true;
                pr.sourceFile = f;
                loaded.push_back(std::move(patches[i]));
                br.patches.push_back(std::move(pr));
            }
        }
        extPatches[br.id] = std::move(loaded);
        recs.push_back(std::move(br));
        ++nextIdx;
    }

    {
        const juce::ScopedLock sl(bankMutex_);
        externalBankPatches_ = std::move(extPatches);
    }
    patchManager_.setBanks(std::move(recs));
}

bool OpenAMAtc1Processor::loadPatchRecord(const suite::PatchRecord& rec) {
    if (rec.bankIndex >= 0 && rec.bankIndex < kTotalBanks && rec.slotIndex >= 0) {
        uiSelectProgram(rec.bankIndex, rec.slotIndex);
        return true;
    }
    atc1::Patch chosen;
    bool found = false;
    {
        const juce::ScopedLock sl(bankMutex_);
        const auto it = externalBankPatches_.find(rec.bankId);
        if (it != externalBankPatches_.end()
            && rec.slotIndex >= 0
            && static_cast<size_t>(rec.slotIndex) < it->second.size()) {
            chosen = it->second[static_cast<size_t>(rec.slotIndex)];
            found = true;
        }
    }
    if (!found) return false;
    applyPatchToState(chosen, activeBank_.load(std::memory_order_relaxed),
                      activeSlot_.load(std::memory_order_relaxed),
                      juce::String(chosen.name), true, false);
    return true;
}

bool OpenAMAtc1Processor::loadSysexBytes(const uint8_t* data, size_t len, bool respectLocks) {
    if (data == nullptr || len == 0) return false;
    std::vector<atc1::Patch> patches;
    atc1::loadSyxOrMidBuffer(data, len, patches);
    if (patches.empty()) return false;
    applyPatchToState(patches.front(), activeBank_.load(), activeSlot_.load(),
                      juce::String(patches.front().name), respectLocks, false);
    return true;
}

bool OpenAMAtc1Processor::saveNativePresetFile(const juce::File& file, const juce::String& nameOverride) {
    reconcilePendingAudioChanges();
    flushDirtyApvtsToPatch();
    juce::ValueTree tree("OpenAMAtc1Preset");
    tree.setProperty("version", 1, nullptr);
    {
        const juce::ScopedLock sl(bankMutex_);
        const auto trimmed = nameOverride.trim().substring(0, 64);
        const auto nm = trimmed.isNotEmpty() ? trimmed : (currentPatchName_.trim().isNotEmpty() ? currentPatchName_.trim() : juce::String("User Patch"));
        tree.setProperty("name", nm, nullptr);
        const juce::MemoryBlock rawMb(currentPatch_.raw.data(), currentPatch_.raw.size());
        tree.setProperty("raw64", rawMb.toBase64Encoding(), nullptr);
        for (const auto& s : atc1::allParams()) {
            tree.setProperty(s.apvtsId, currentPatch_.get(s.id), nullptr);
        }
    }
    auto xml = tree.createXml();
    if (xml == nullptr) return false;
    file.getParentDirectory().createDirectory();
    return xml->writeTo(file);
}

bool OpenAMAtc1Processor::saveCurrentToUserBank(const juce::String& name) {
    const auto dir = getStorageFolder();
    dir.createDirectory();
    const auto trimmed = name.trim().substring(0, 64);
    const auto displayName = trimmed.isEmpty() ? juce::String("User Patch") : trimmed;
    auto safeName = juce::File::createLegalFileName(displayName).trimCharactersAtStart(" .").trimCharactersAtEnd(" .");
    if (safeName.length() > 64) {
        safeName = safeName.substring(0, 64).trimCharactersAtEnd(" .");
    }
    if (safeName.isEmpty()) {
        safeName = "User_Patch";
    }
    const auto target = dir.getNonexistentChildFile(safeName, ".atc1", true);
    if (!saveNativePresetFile(target, displayName)) return false;
    {
        const juce::ScopedLock sl(bankMutex_);
        editBaseParams_ = currentPatch_.params;
    }
    compareActive_.store(false, std::memory_order_relaxed);
    reloadUserBank();
    return true;
}

bool OpenAMAtc1Processor::importSysexOrMidiFiles(const juce::Array<juce::File>& files, juce::String& outSummary) {
    const auto dir = getStorageFolder();
    const auto res = pfio::importFiles(files, dir, ".atc1;.syx;.mid", false);
    outSummary = pfio::summary(res, "patch");
    reloadUserBank();

    // Load the first imported valid patch immediately so the user hears it right away.
    for (const auto& f : files) {
        if (f.hasFileExtension(".zip")) {
            juce::ZipFile zip(f);
            for (int i = 0; i < zip.getNumEntries(); ++i) {
                auto* entry = zip.getEntry(i);
                if (entry == nullptr || entry->isSymbolicLink || entry->filename.contains("__MACOSX")) continue;
                const auto name = entry->filename.replaceCharacter('\\', '/').fromLastOccurrenceOf("/", false, false);
                if (!pfio::matchesAnyExt(name, ".atc1;.syx;.mid")) continue;
                std::unique_ptr<juce::InputStream> in(zip.createStreamForEntry(i));
                juce::MemoryBlock mb;
                if (in == nullptr || in->readIntoMemoryBlock(mb, 4 << 20) == 0) continue;
                if (name.endsWithIgnoreCase(".atc1")) {
                    atc1::Patch p;
                    if (loadNativePresetXml(mb.toString(), juce::File(name).getFileNameWithoutExtension(), p)) {
                        applyPatchToState(p, activeBank_.load(), activeSlot_.load(), juce::String(p.name), true, false);
                        return true;
                    }
                    continue;
                }
                const auto* bytes = static_cast<const uint8_t*>(mb.getData());
                if (loadSysexBytes(bytes, mb.getSize(), true)) return true;
            }
            continue;
        }
        if (f.hasFileExtension(".atc1")) {
            atc1::Patch p;
            if (loadNativePresetXml(f.loadFileAsString(), f.getFileNameWithoutExtension(), p)) {
                applyPatchToState(p, activeBank_.load(), activeSlot_.load(), juce::String(p.name), true, false);
                return true;
            }
            continue;
        }
        juce::MemoryBlock mb;
        if (!f.loadFileAsData(mb) || mb.isEmpty()) continue;
        const auto* bytes = static_cast<const uint8_t*>(mb.getData());
        if (loadSysexBytes(bytes, mb.getSize(), true)) return true;
    }
    return res.added > 0 || res.same > 0;
}

bool OpenAMAtc1Processor::hasHardwareSysexCaveats(juce::String& outNote) const {
    reconcilePendingAudioChanges();
    atc1::Patch snapPatch;
    {
        const juce::ScopedLock sl(bankMutex_);
        snapPatch = currentPatch_;
    }
    const auto snap = getUiSnapshot();
    for (const auto& s : atc1::allParams()) {
        snapPatch.params[static_cast<size_t>(s.id)] = snap.paramValue(s.id);
    }
    std::string details;
    if (!atc1::hasHardwareExportCaveats(snapPatch, details)) {
        outNote.clear();
        return false;
    }
    const juce::String modelLabel = atc1::kTrademarkFree ? "OpenAM-ATC1" : "1996 ATC-1";
    outNote = "Hardware " + modelLabel + " .syx format does not store plugin extensions (" + juce::String(details)
            + "). Save a native .atc1 preset or DAW state to preserve all settings; exported .syx carries authentic 64-byte voice parameters.";
    return true;
}

bool OpenAMAtc1Processor::exportCurrentPatchSysex(const juce::File& file, juce::String& outCaveat) {
    reconcilePendingAudioChanges();
    flushDirtyApvtsToPatch();
    hasHardwareSysexCaveats(outCaveat);
    std::vector<uint8_t> syx;
    {
        const juce::ScopedLock sl(bankMutex_);
        syx = atc1::encodeSingleSysex(currentPatch_);
    }
    file.getParentDirectory().createDirectory();
    return file.replaceWithData(syx.data(), syx.size());
}

bool OpenAMAtc1Processor::exportCurrentBankSysex(const juce::File& file, juce::String& outCaveat) {
    std::array<atc1::Patch, atc1::kBankPatchCount> patches{};
    {
        const juce::ScopedLock readGuard(audioPendingReadMutex_);
        reconcilePendingAudioChangesLocked();
        flushDirtyApvtsToPatch();
        patches = buildCurrentBankForSysex();
    }
    hasHardwareSysexCaveats(outCaveat);
    const auto syx = atc1::encodeBankSysex(patches);
    file.getParentDirectory().createDirectory();
    return file.replaceWithData(syx.data(), syx.size());
}

void OpenAMAtc1Processor::setEditorExpanded(bool expanded) {
    editorExpanded_.store(expanded, std::memory_order_relaxed);
    stateRevision_.fetch_add(1, std::memory_order_relaxed);
}

void OpenAMAtc1Processor::getStateInformation(juce::MemoryBlock& destData) {
    // Reconcile & capture consistent state atomically under audioPendingReadMutex_.
    juce::ValueTree root("OpenAMAtc1State");
    {
        const juce::ScopedLock readGuard(audioPendingReadMutex_);
        reconcilePendingAudioChangesLocked();
        flushDirtyApvtsToPatch();

        root.setProperty("version", 3, nullptr);
        root.setProperty("activeBank", activeBank_.load(std::memory_order_relaxed), nullptr);
        root.setProperty("activeSlot", activeSlot_.load(std::memory_order_relaxed), nullptr);
        root.setProperty("editorExpanded", editorExpanded_.load(std::memory_order_relaxed), nullptr);
        root.setProperty("uiScale", uiScale_.load(std::memory_order_relaxed), nullptr);
        root.setProperty("pressureEnabled", pressureEnabled_.load(std::memory_order_relaxed), nullptr);
        root.setProperty("glideDefeatMask", static_cast<int>(glideDefeatMask_.load(std::memory_order_relaxed)), nullptr);
        root.setProperty("unisonBody", static_cast<double>(unisonBody_.load(std::memory_order_relaxed)), nullptr);
        root.setProperty("unisonVintage", static_cast<double>(unisonVintage_.load(std::memory_order_relaxed)), nullptr);

        {
            const juce::ScopedLock sl(bankMutex_);
            root.setProperty("patchName", currentPatchName_, nullptr);
            root.setProperty("cartridge", currentPatch_.get(atc1::ParamId::CartridgeType), nullptr);
            root.setProperty("semMode", currentPatch_.get(atc1::ParamId::SemFilterMode), nullptr);
            const juce::MemoryBlock rawMb(currentPatch_.raw.data(), currentPatch_.raw.size());
            root.setProperty("raw64", rawMb.toBase64Encoding(), nullptr);
        }

        auto paramsTree = apvts_.copyState();
        stripSuiteChildren(paramsTree);
        juce::ValueTree paramsWrap("Params");
        paramsWrap.appendChild(paramsTree, nullptr);
        root.appendChild(paramsWrap, nullptr);

        midiCc_.writeState(root);
    }

    if (auto xml = root.createXml()) {
        copyXmlToBinary(*xml, destData);
    }
}

void OpenAMAtc1Processor::setStateInformation(const void* data, int sizeInBytes) {
    auto xml = getXmlFromBinary(data, sizeInBytes);
    if (xml == nullptr) return;

    const auto root = juce::ValueTree::fromXml(*xml);
    if (!root.isValid()) return;

    // Support direct raw APVTS state fallback if ever passed by a host test.
    if (root.hasType("PARAMS")) {
        const juce::ScopedLock readGuard(audioPendingReadMutex_);
        ++uiPatchEpoch_;
        discardPendingAudioChangesLocked();
        reconcilingApvts_.store(true, std::memory_order_release);
        auto cleaned = root.createCopy();
        stripSuiteChildren(cleaned);
        apvts_.replaceState(cleaned);
        flushDirtyApvtsToPatch();
        {
            const juce::ScopedLock sl(bankMutex_);
            editBaseParams_ = currentPatch_.params;
            enqueueAudioPatch(currentPatch_, false, uiPatchEpoch_);
        }
        compareActive_.store(false, std::memory_order_relaxed);
        reconcilingApvts_.store(false, std::memory_order_release);
        stateRevision_.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    if (!root.hasType("OpenAMAtc1State")) return;
    const juce::ScopedLock readGuard(audioPendingReadMutex_);
    ++uiPatchEpoch_;
    discardPendingAudioChangesLocked();
    reconcilingApvts_.store(true, std::memory_order_release);

    // v1 stored 0..3 factory and 4 User; v2 stored 0..3 factory, 4 Alan M Bank A, and 5 User;
    // v3 places Alan M Bank A at 0, factory banks at 1..4, and User at 5.
    const int stateVersion = static_cast<int>(root.getProperty("version", 1));
    const int savedBank = static_cast<int>(root.getProperty("activeBank", 0));
    int mappedBank = savedBank;
    if (stateVersion < 2) {
        if (savedBank >= 0 && savedBank < kCartridgeBankCount) mappedBank = savedBank + 1;
        else if (savedBank == 4) mappedBank = kUserBankIndex;
    } else if (stateVersion == 2) {
        if (savedBank >= 0 && savedBank < kCartridgeBankCount) mappedBank = savedBank + 1;
        else if (savedBank == 4) mappedBank = kAlanBankIndex;
        else if (savedBank == 5) mappedBank = kUserBankIndex;
    }
    activeBank_.store(std::clamp(mappedBank, 0, kTotalBanks - 1),
                      std::memory_order_relaxed);
    activeSlot_.store(std::max(0, static_cast<int>(root.getProperty("activeSlot", 0))),
                      std::memory_order_relaxed);
    editorExpanded_.store(static_cast<bool>(root.getProperty("editorExpanded", true)),
                          std::memory_order_relaxed);
    pressureEnabled_.store(static_cast<bool>(root.getProperty("pressureEnabled", true)),
                           std::memory_order_relaxed);
    glideDefeatMask_.store(static_cast<uint8_t>(std::clamp(static_cast<int>(root.getProperty("glideDefeatMask", 0)), 0, 7)),
                           std::memory_order_relaxed);
    unisonBody_.store(std::clamp(static_cast<float>(static_cast<double>(root.getProperty("unisonBody", 1.0))), 0.0f, 1.0f),
                      std::memory_order_relaxed);
    unisonVintage_.store(std::clamp(static_cast<float>(static_cast<double>(root.getProperty("unisonVintage", 1.0))), 0.0f, 1.0f),
                         std::memory_order_relaxed);
    const double savedScale = static_cast<double>(root.getProperty("uiScale", 1.0));
    if (savedScale > 0.2 && savedScale < 3.5) {
        uiScale_.store(savedScale, std::memory_order_relaxed);
    }

    {
        const juce::ScopedLock sl(bankMutex_);
        currentPatchName_ = root.getProperty("patchName", "Init Patch").toString();
        const auto rawB64 = root.getProperty("raw64", "").toString();
        if (rawB64.isNotEmpty()) {
            juce::MemoryBlock mb;
            if (mb.fromBase64Encoding(rawB64) && mb.getSize() == atc1::kRawPatchBytes) {
                atc1::decodePatchRaw(static_cast<const uint8_t*>(mb.getData()),
                                     atc1::kRawPatchBytes, currentPatch_, 0, 0, false);
            }
        }
    }

    midiCc_.restoreState(root);
    if (!midiCc_.isSeeded()) {
        seedNativeCcMappings();
    }

    const auto paramsWrap = root.getChildWithName("Params");
    if (paramsWrap.isValid() && paramsWrap.getNumChildren() > 0) {
        auto paramsTree = paramsWrap.getChild(0).createCopy();
        stripSuiteChildren(paramsTree);
        apvts_.replaceState(paramsTree);
    }

    flushDirtyApvtsToPatch();
    {
        const juce::ScopedLock sl(bankMutex_);
        editBaseParams_ = currentPatch_.params;
        enqueueAudioPatch(currentPatch_, false, uiPatchEpoch_);
    }
    compareActive_.store(false, std::memory_order_relaxed);
    reconcilingApvts_.store(false, std::memory_order_release);
    stateRevision_.fetch_add(1, std::memory_order_relaxed);
}

juce::AudioProcessorEditor* OpenAMAtc1Processor::createEditor() {
    return new OpenAMAtc1Editor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
    return new OpenAMAtc1Processor();
}
