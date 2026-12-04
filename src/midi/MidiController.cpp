#include "MidiController.h"

namespace plugit {

MidiController::MidiController() = default;

MidiController::~MidiController() {
    aliveFlag->store(false, std::memory_order_release);
    shutdownMidi();
}

juce::File MidiController::getMidiSettingsFile() {
    auto dir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                   .getChildFile("Application Support")
                   .getChildFile("PlugitLive");
    dir.createDirectory();
    return dir.getChildFile("MidiSettings.xml");
}

void MidiController::loadSettingsFromDisk() {
    const auto file = getMidiSettingsFile();
    if (!file.existsAsFile())
        return;

    if (auto xml = juce::XmlDocument::parse(file)) {
        midiEnabled = xml->getBoolAttribute("enabled", false);
        selectedDeviceId = xml->getStringAttribute("deviceId");
    }
}

void MidiController::saveSettingsToDisk() const {
    if (!persistenceEnabled)
        return;

    juce::XmlElement xml("MIDI_SETTINGS");
    xml.setAttribute("enabled", midiEnabled);
    xml.setAttribute("deviceId", selectedDeviceId);
    xml.writeTo(getMidiSettingsFile());
}

void MidiController::initializeMidi() {
    persistenceEnabled = true;
    loadSettingsFromDisk();
    openConfiguredInputs();
    sendChangeMessage();
}

void MidiController::shutdownMidi() {
    learnCallback = nullptr;
    closeAllInputs();
}

void MidiController::setMidiEnabled(bool enabled) {
    if (midiEnabled == enabled)
        return;

    midiEnabled = enabled;
    if (!midiEnabled)
        learnCallback = nullptr;

    openConfiguredInputs();
    saveSettingsToDisk();
    sendChangeMessage();
}

void MidiController::setSelectedDeviceIdentifier(const juce::String& identifier) {
    if (selectedDeviceId == identifier)
        return;

    selectedDeviceId = identifier;
    openConfiguredInputs();
    saveSettingsToDisk();
    sendChangeMessage();
}

juce::Array<juce::MidiDeviceInfo> MidiController::getAvailableMidiInputs() const {
    return juce::MidiInput::getAvailableDevices();
}

void MidiController::openConfiguredInputs() {
    closeAllInputs();
    if (!midiEnabled)
        return;

    const auto devices = juce::MidiInput::getAvailableDevices();
    for (const auto& dev : devices) {
        if (selectedDeviceId.isEmpty() || dev.identifier == selectedDeviceId) {
            if (auto input = juce::MidiInput::openDevice(dev.identifier, this)) {
                input->start();
                openInputs.push_back(std::move(input));
            }
        }
    }
}

void MidiController::closeAllInputs() {
    for (auto& input : openInputs) {
        if (input != nullptr)
            input->stop();
    }
    openInputs.clear();
}

void MidiController::startMidiLearn(std::function<void(MidiNoteBinding)> onLearned) {
    if (!midiEnabled)
        return;
    learnCallback = std::move(onLearned);
    sendChangeMessage();
}

void MidiController::cancelMidiLearn() {
    if (learnCallback != nullptr) {
        learnCallback = nullptr;
        sendChangeMessage();
    }
}

void MidiController::handleIncomingMidiMessage(juce::MidiInput*, const juce::MidiMessage& message) {
    if (!message.isNoteOn())
        return;

    const int ch = message.getChannel();
    const int note = message.getNoteNumber();
    auto alive = aliveFlag;

    juce::MessageManager::callAsync([this, alive, ch, note]() {
        if (alive->load(std::memory_order_acquire))
            dispatchNoteOn(ch, note);
    });
}

void MidiController::injectNoteOnForTesting(int channel, int noteNumber) {
    dispatchNoteOn(channel, noteNumber);
}

void MidiController::dispatchNoteOn(int channel, int noteNumber) {
    if (!midiEnabled)
        return;

    if (learnCallback != nullptr) {
        auto cb = std::move(learnCallback);
        learnCallback = nullptr;
        const MidiNoteBinding learned{true, channel, noteNumber};
        sendChangeMessage();
        cb(learned);
        return;
    }

    if (onMidiNoteReceived)
        onMidiNoteReceived(channel, noteNumber);
}

} // namespace plugit
