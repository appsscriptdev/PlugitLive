#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_events/juce_events.h>

#include <atomic>
#include <functional>
#include <memory>
#include <vector>

namespace plugit {

struct MidiNoteBinding {
    bool enabled = false;
    int channel = 0;      // 0 = Omni, 1..16 = specific MIDI channel
    int noteNumber = -1;  // 0..127

    bool operator==(const MidiNoteBinding& other) const noexcept {
        return enabled == other.enabled && channel == other.channel && noteNumber == other.noteNumber;
    }

    bool operator!=(const MidiNoteBinding& other) const noexcept {
        return !(*this == other);
    }

    bool isValid() const noexcept {
        return enabled && noteNumber >= 0 && noteNumber <= 127;
    }

    bool matches(int msgChannel, int msgNote) const noexcept {
        if (!isValid())
            return false;
        if (noteNumber != msgNote)
            return false;
        return (channel == 0 || channel == msgChannel);
    }

    juce::String toDisplayString() const {
        if (!isValid())
            return "None";
        const juce::String noteName = juce::MidiMessage::getMidiNoteName(noteNumber, true, true, 4);
        juce::String text = noteName + " (" + juce::String(noteNumber) + ")";
        if (channel >= 1 && channel <= 16)
            text += " Ch " + juce::String(channel);
        return text;
    }
};

/**
 * CoreMIDI input manager supporting device selection, persistent settings,
 * MIDI Note Learn, and thread-safe dispatching to the message thread.
 */
class MidiController final : public juce::MidiInputCallback,
                             public juce::ChangeBroadcaster {
public:
    MidiController();
    ~MidiController() override;

    void initializeMidi();
    void shutdownMidi();

    void setMidiEnabled(bool enabled);
    bool isMidiEnabled() const noexcept { return midiEnabled; }

    /** Empty identifier means listen to all available MIDI input devices. */
    void setSelectedDeviceIdentifier(const juce::String& identifier);
    juce::String getSelectedDeviceIdentifier() const { return selectedDeviceId; }

    juce::Array<juce::MidiDeviceInfo> getAvailableMidiInputs() const;
    int getActiveInputCount() const noexcept { return static_cast<int>(openInputs.size()); }

    void startMidiLearn(std::function<void(MidiNoteBinding)> onLearned);
    void cancelMidiLearn();
    bool isLearning() const noexcept { return learnCallback != nullptr; }

    std::function<void(int channel, int noteNumber)> onMidiNoteReceived;

    /** Synchronous test helper exercising MIDI Learn and recall dispatch. */
    void injectNoteOnForTesting(int channel, int noteNumber);

private:
    void handleIncomingMidiMessage(juce::MidiInput* source, const juce::MidiMessage& message) override;
    void dispatchNoteOn(int channel, int noteNumber);
    void openConfiguredInputs();
    void closeAllInputs();

    static juce::File getMidiSettingsFile();
    void loadSettingsFromDisk();
    void saveSettingsToDisk() const;

    bool midiEnabled = false;
    bool persistenceEnabled = false;
    juce::String selectedDeviceId;

    std::vector<std::unique_ptr<juce::MidiInput>> openInputs;
    std::function<void(MidiNoteBinding)> learnCallback;
    std::shared_ptr<std::atomic<bool>> aliveFlag = std::make_shared<std::atomic<bool>>(true);
};

} // namespace plugit
