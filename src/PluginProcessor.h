/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-ATC1) */
#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "Atc1Params.h"
#include "Atc1Engine.h"
#include "Atc1Sysex.h"
#include "suite/MidiCcMapping.h"
#include "suite/PatchBankManager.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <map>
#include <string>
#include <type_traits>
#include <vector>

class OpenAMAtc1Processor final : public juce::AudioProcessor {
public:
    static constexpr int kAlanBankIndex = 0;
    static constexpr int kFirstFactoryBankIndex = 1;
    static constexpr int kCartridgeBankCount = 4;
    static constexpr int kFactoryBankCount = 5;
    static constexpr int kUserBankIndex = 5;
    static constexpr int kTotalBanks = 6;
    static constexpr int kScopePoints = 128;

    static constexpr int cartridgeBankIndex(int bankIndex) noexcept {
        return (bankIndex >= kFirstFactoryBankIndex && bankIndex < kFactoryBankCount)
            ? (bankIndex - kFirstFactoryBankIndex)
            : -1;
    }

    struct UiSnapshot {
        std::array<int, atc1::kParamCount> params{};
        float masterGain = 0.90f;
        int activeBank = 0;
        int activeSlot = 0;
        int bankPatchCount = 128;
        juce::String bankName;
        juce::String patchName;
        int selectedPad = atc1::PadExitBank;
        int selectedSubPress = 0;
        atc1::ParamId activeEditParam = atc1::ParamId::VcfCutoff;
        bool holdExitBank = false;
        bool holdSave = false;
        bool saveArmed = false;
        bool isEdited = false;
        bool compareActive = false;
        bool pressureEnabled = true;
        uint8_t glideDefeatMask = 0;
        float unisonBody = 1.0f;
        float unisonVintage = 1.0f;
        std::array<int, atc1::kParamCount> assignedCc{};
        float pitchBend = 0.0f;
        float modWheel = 0.0f;
        uint64_t heldNotesLo = 0;
        uint64_t heldNotesHi = 0;
        float peakL = 0.0f;
        float peakR = 0.0f;
        bool midiLedLit = false;
        bool isLearningCc = false;
        juce::String learningParamId;
        juce::String learningParamName;
        bool editorExpanded = true;
        uint32_t stateRevision = 0;
        uint32_t ccRevision = 0;
        std::array<float, kScopePoints> scope{};

        int paramValue(atc1::ParamId id) const {
            return params[static_cast<size_t>(id)];
        }
    };

    OpenAMAtc1Processor();
    ~OpenAMAtc1Processor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void reset() override;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;
    void processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "OpenAM-ATC1"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return true; }
    bool isMidiEffect() const override { return false; }
    // ENV 2 Release 127 falls to -60 dB in 22.5 s (15 s to -40 dB). The margin covers the unison gain trims and filter ring.
    double getTailLengthSeconds() const override { return 25.0; }

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    // Thread-safe UI interaction API.
    UiSnapshot getUiSnapshot() const;

    void uiSetParam(atc1::ParamId id, int rawValue);
    void uiTransmitParamCc(atc1::ParamId id, int rawValue);
    void uiPressPad(int padIndex);
    void uiSetHoldExitBank(bool held);
    void uiSetHoldSave(bool held);
    void uiSetHoldPressure(bool held);
    void uiSetHoldGlide(bool held);
    void uiSetUnisonBody(float body);
    void uiSetUnisonVintage(float vintage);
    float unisonBody() const noexcept { return unisonBody_.load(std::memory_order_relaxed); }
    float unisonVintage() const noexcept { return unisonVintage_.load(std::memory_order_relaxed); }
    void uiClearSaveArmed();
    void uiToggleCompareOrMidiCh();
    void uiStepEncoder(int deltaSteps);
    void uiSelectProgram(int bankIndex, int slotIndex);
    void uiStepProgram(int delta);
    void uiSelectBank(int bankIndex);
    void uiNoteOn(int midiNote, int velocity = 105);
    void uiNoteOff(int midiNote);
    void uiSetPitchWheel14(int raw0to16383);
    void uiSetPitchBend(float bipolarMinus1To1);
    void uiSetModWheelCc1(int val0to127);
    void uiSetModWheel(float norm0To1);
    void uiPanic();
    void uiResetAllControllers();
    void uiRandomizePatch(uint32_t seed);
    void uiInitPatch();
    void uiSendBankSysex();
    void uiSendSingleSysex();

    // Bank & patch browsing.
    int getBankPatchCount(int bankIndex) const;
    juce::String getBankName(int bankIndex) const;
    juce::String getPatchName(int bankIndex, int slotIndex) const;
    bool saveCurrentToUserBank(const juce::String& name);
    bool saveNativePresetFile(const juce::File& file, const juce::String& nameOverride = {});
    bool importSysexOrMidiFiles(const juce::Array<juce::File>& files, juce::String& outSummary);
    bool exportCurrentPatchSysex(const juce::File& file, juce::String& outCaveat);
    bool exportCurrentBankSysex(const juce::File& file, juce::String& outCaveat);
    bool hasHardwareSysexCaveats(juce::String& outNote) const;
    void reloadUserBank();
    void rebuildPatchManagerBanks();
    bool loadPatchRecord(const suite::PatchRecord& rec);
    suite::PatchBankManager& patchManager() { return patchManager_; }
    void reconcilePendingAudioChanges() const;

    // Test & storage hooks (overridable in headless tests so ~/Documents is never touched).
    juce::File getStorageFolder() const;
    void setTestStorageFolder(const juce::File& folder);
    bool loadSysexBytes(const uint8_t* data, size_t len, bool respectLocks = true);
    void flushDirtyApvtsToPatch();

    // Editor geometry persistence.
    bool isEditorExpanded() const { return editorExpanded_.load(std::memory_order_relaxed); }
    void setEditorExpanded(bool expanded);
    double getSavedUiScale() const { return uiScale_.load(std::memory_order_relaxed); }
    void setSavedUiScale(double scale) { uiScale_.store(scale, std::memory_order_relaxed); }

    juce::AudioProcessorValueTreeState& apvts() { return apvts_; }
    MidiCcMapping& midiCc() { return midiCc_; }
    const MidiCcMapping& midiCc() const { return midiCc_; }

    // Atomic telemetry accessors for tests and UI.
    float pitchBendNow() const { return pitchBendNow_.load(std::memory_order_relaxed); }
    float modWheelNow() const { return modWheelNow_.load(std::memory_order_relaxed); }
    uint64_t heldNotesLo() const { return heldNotesLo_.load(std::memory_order_relaxed); }
    uint64_t heldNotesHi() const { return heldNotesHi_.load(std::memory_order_relaxed); }

private:
    enum class CmdKind : uint8_t {
        NoteOn = 0,
        NoteOff,
        PitchWheel14,
        ModWheelCc1,
        Panic,
        ResetAllControllers,
        TxCc
    };

    struct UiCommand {
        CmdKind kind = CmdKind::NoteOn;
        int arg1 = 0;
        int arg2 = 0;
    };

    struct AudioPatchSlot {
        std::array<uint8_t, atc1::kRawPatchBytes> raw{};
        std::array<int, atc1::kParamCount> params{};
    };
    static_assert(std::is_trivially_copyable_v<AudioPatchSlot>);

    struct AudioPendingEvent {
        std::array<uint8_t, atc1::kRawPatchBytes> raw{};
        std::array<int, atc1::kParamCount> params{};
        uint64_t seq = 0;
        uint64_t bankSlotSeq = 0;
        uint64_t uiEpoch = 0;
        int bank = 0;
        int slot = 0;
        int sysexBank = 0;
        int sysexSlot = 0;
        bool isSysex = false;
    };
    static_assert(std::is_trivially_copyable_v<AudioPendingEvent>);

    static juce::AudioProcessorValueTreeState::ParameterLayout createParamLayout();

    void loadEmbeddedFactoryBanks();
    void seedNativeCcMappings();
    void pushCommand(UiCommand cmd);
    void drainUiCommands();
    void handleMidiMessage(const juce::MidiMessage& msg, bool bypassChannelFilter = false);
    void syncEffectiveParamsToEngine();
    void applyPatchToState(const atc1::Patch& patch, int bankIndex, int slotIndex,
                           const juce::String& name, bool respectLocks, bool resetEnvs);
    void enqueueAudioPatch(const atc1::Patch& patch, bool resetEnvs, uint64_t uiEpoch);
    std::array<atc1::Patch, atc1::kBankPatchCount> buildCurrentBankForSysex() const;
    void enqueueSysexBytes(const std::vector<uint8_t>& syx);
    void enqueueBankSysexTransmit();
    void enqueueSingleSysexTransmit();
    void pushAudioPendingEvent(const AudioPendingEvent& ev) noexcept;
    void discardPendingAudioChangesLocked() const;
    void reconcilePendingAudioChangesLocked() const;
    void publishAudioUserBank(const std::vector<atc1::Patch>& loaded);
    void applyDecodedAudioPatch(atc1::Patch& decoded, int bankHint, int slotHint, bool isSysex);

    juce::AudioProcessorValueTreeState apvts_;
    MidiCcMapping midiCc_;

    std::array<std::atomic<float>*, atc1::kParamCount> rawParams_{};
    std::array<const MidiCcMapping::Entry*, atc1::kParamCount> ccEntries_{};
    std::array<int, atc1::kParamCount> audioBaseParams_{};
    std::array<int, atc1::kParamCount> lastAudioParams_{};
    std::atomic<float>* masterGainParam_ = nullptr;
    const MidiCcMapping::Entry* ccMasterGain_ = nullptr;

    // Pure C++17 synth engine (audio thread owned after prepareToPlay).
    atc1::Atc1Engine engine_;
    std::vector<float> extInScratch_;
    juce::MidiBuffer outgoingMidi_;
    double sampleRate_ = 48000.0;
    int bankSelectMsb_ = 0;
    int pendingBankSelect_ = 0;
    bool sawBankMsbSincePc_ = false;
    bool bankSelectArmed_ = false;
    int modWheelMsb_ = 0;
    int modWheelLsb_ = 0;

    // Lock-free SPSC command ring (UI thread -> audio thread).
    static constexpr int kCmdRingCapacity = 256;
    juce::AbstractFifo cmdFifo_{ kCmdRingCapacity };
    std::array<UiCommand, kCmdRingCapacity> cmdBuffer_{};
    std::atomic<bool> cmdDropped_{ false };
    bool bypassed_ = false;
    int lastMidiChannel_ = 0;

    // Non-blocking SpinLock handoff for full patch swaps into audio thread.
    juce::SpinLock pendingPatchLock_;
    atc1::Patch pendingPatch_{};
    bool pendingResetEnvs_ = false;
    uint64_t pendingPatchEpoch_ = 0;
    std::atomic<bool> hasPendingPatch_{ false };

    // Trivially copyable User Bank mirror for zero-allocation audio-thread Program Change.
    std::array<AudioPatchSlot, atc1::kBankPatchCount> audioUserBank_{};
    int audioUserBankCount_ = 0;
    juce::SpinLock pendingUserBankLock_;
    std::array<AudioPatchSlot, atc1::kBankPatchCount> pendingUserBank_{};
    int pendingUserBankCount_ = 0;
    std::atomic<bool> hasPendingUserBank_{ false };

    // Non-blocking SpinLock handoff for authentic MIDI SysEx bank dump transmission.
    juce::SpinLock txSysexLock_;
    std::array<uint8_t, atc1::kBankDumpBytes> txSysexBuf_{};
    size_t txSysexLen_ = 0;
    std::atomic<bool> hasTxSysex_{ false };

    // Wait-free SPSC queue + data-race-free 3-slot overflow triple buffer for audio-thread PC/SysEx reconciliation.
    static constexpr int kAudioPendingCapacity = 16;
    mutable juce::AbstractFifo audioPendingFifo_{ kAudioPendingCapacity };
    std::array<AudioPendingEvent, kAudioPendingCapacity> audioPendingRing_{};
    std::array<AudioPendingEvent, 3> audioOverflowSlots_{};
    int audioOverflowWriteIdx_ = 0;
    int audioOverflowReadIdx_ = 2;
    mutable std::atomic<int> audioOverflowExchange_{ 1 }; // bits 0..1 = slot index, bit 2 = dirty flag
    uint64_t audioEventSeq_ = 0;
    uint64_t audioLastPcSeq_ = 0;
    uint64_t audioObservedUiEpoch_ = 0;
    int audioLastPcBank_ = 0;
    int audioLastPcSlot_ = 0;
    uint64_t lastAppliedEventSeq_ = 0;
    uint64_t lastAppliedBankSlotSeq_ = 0;
    uint64_t uiPatchEpoch_ = 0;
    mutable std::atomic<uint64_t> reconciledAudioSeq_{ 0 };
    mutable std::atomic<bool> reconcilingApvts_{ false };
    mutable juce::CriticalSection audioPendingReadMutex_;

    // Immutable 5x128 embedded factory banks + user bank protected by bankMutex_ (UI/state thread only).
    std::array<std::array<atc1::Patch, atc1::kBankPatchCount>, kFactoryBankCount> factoryBanks_{};
    mutable juce::CriticalSection bankMutex_;
    std::vector<atc1::Patch> userBank_;
    std::map<juce::String, std::vector<atc1::Patch>> externalBankPatches_;
    suite::PatchBankManager patchManager_{ "OpenAM-ATC1" };
    atc1::Patch currentPatch_{};
    std::array<int, atc1::kParamCount> editBaseParams_{};
    juce::String currentPatchName_{ "Init Patch" };
    juce::File testStorageFolder_;

    // UI front-panel state (message thread).
    std::atomic<int> activeBank_{ 0 };
    std::atomic<int> activeSlot_{ 0 };
    std::atomic<int> selectedPad_{ atc1::PadExitBank };
    std::atomic<int> selectedSubPress_{ 0 };
    std::atomic<int> activeEditParam_{ static_cast<int>(atc1::ParamId::VcfCutoff) };
    std::atomic<bool> holdExitBank_{ false };
    std::atomic<bool> holdSave_{ false };
    std::atomic<bool> holdPressure_{ false };
    std::atomic<bool> holdGlide_{ false };
    std::atomic<bool> saveArmed_{ false };
    std::atomic<bool> compareActive_{ false };
    std::atomic<bool> pressureEnabled_{ true };
    std::atomic<uint8_t> glideDefeatMask_{ 0 };
    std::atomic<float> unisonBody_{ 1.0f };
    std::atomic<float> unisonVintage_{ 1.0f };
    std::atomic<bool> localControl_{ true };
    std::array<int, atc1::kParamCount> compareBackup_{};
    std::atomic<bool> editorExpanded_{ true };
    std::atomic<double> uiScale_{ 1.0 };
    std::atomic<uint32_t> stateRevision_{ 0 };

    // Atomic audio-thread -> UI telemetry.
    std::atomic<float> pitchBendNow_{ 0.0f };
    std::atomic<float> modWheelNow_{ 0.0f };
    std::atomic<uint64_t> heldNotesLo_{ 0 };
    std::atomic<uint64_t> heldNotesHi_{ 0 };
    std::atomic<float> peakL_{ 0.0f };
    std::atomic<float> peakR_{ 0.0f };
    std::atomic<int> midiLedCountdown_{ 0 };
    std::array<std::atomic<float>, kScopePoints> scopeAtomic_{};

    bool isGlobalParam(atc1::ParamId id) const;
    void writeParamsToApvts(const std::array<int, atc1::kParamCount>& values);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OpenAMAtc1Processor)
};
