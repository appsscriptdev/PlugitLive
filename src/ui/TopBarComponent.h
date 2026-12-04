#pragma once

#include "CpuGaugeComponent.h"
#include "LookAndFeel.h"
#include "../engine/AudioEngine.h"
#include "../plugins/PluginCacheManager.h"
#include "../session/SessionManager.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>

namespace plugit {

class TopBarComponent final : public juce::Component,
                              private juce::ChangeListener,
                              private juce::Timer {
public:
    TopBarComponent(AudioEngine& engine, PluginCacheManager& cache, SessionManager& session);
    ~TopBarComponent() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

    std::function<void()> onAddChannel;
    std::function<void()> onOpenSettings;
    std::function<void(uint64_t snapshotIdToEdit)> onOpenSnapshotEditor;
    std::function<void()> onManageSnapshots;

private:
    void changeListenerCallback(juce::ChangeBroadcaster*) override;
    void timerCallback() override;
    void refreshLabels();
    void refreshSnapshotsCombo();

    AudioEngine& engine;
    PluginCacheManager& cache;
    SessionManager& session;

    juce::Label titleLabel{"", "PlugitLive"};
    juce::Label audioStatusLabel;
    CpuGaugeComponent cpuGauge;
    juce::Label syncLatencyLabel;
    juce::Label scanStatusLabel;

    juce::TextButton addChannelButton{"+ Ch"};
    juce::TextButton settingsButton{"Settings"};

    juce::ComboBox snapshotCombo;
    juce::TextButton saveSnapshotButton{"+"};
    bool updatingCombo = false;
};

} // namespace plugit
