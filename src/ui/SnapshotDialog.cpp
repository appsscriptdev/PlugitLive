#include "SnapshotDialog.h"
#include <algorithm>

namespace plugit {

namespace {

juce::String describeScopeSummary(const SnapshotScopeSpec& scope) {
    int totalParams = 0;
    int fullCount = 0;
    for (const auto& ss : scope.slotSpecs) {
        if (ss.mode == SlotSnapshotMode::FullState)
            ++fullCount;
        else if (ss.mode == SlotSnapshotMode::SelectedParams)
            totalParams += static_cast<int>(ss.parameterIndices.size());
    }

    juce::String summary;
    if (!scope.slotSpecs.empty()) {
        summary += juce::String(scope.slotSpecs.size()) + " plugin(s)";
        if (totalParams > 0)
            summary += " (" + juce::String(totalParams) + " param)";
        if (fullCount > 0)
            summary += " (" + juce::String(fullCount) + " full)";
    }
    if (!scope.channelMixSpecs.empty()) {
        if (summary.isNotEmpty())
            summary += ", ";
        summary += juce::String(scope.channelMixSpecs.size()) + " ch mix";
    }
    return summary.isNotEmpty() ? summary : "Empty scope";
}

juce::String describeSnapshotSummary(const SessionSnapshot& s) {
    int totalParams = 0;
    int fullCount = 0;
    for (const auto& ss : s.slotScopes) {
        if (ss.mode == SlotSnapshotMode::FullState)
            ++fullCount;
        else if (ss.mode == SlotSnapshotMode::SelectedParams)
            totalParams += static_cast<int>(ss.parameters.size());
    }

    juce::String summary;
    if (!s.slotScopes.empty()) {
        summary += juce::String(s.slotScopes.size()) + " plugin(s)";
        if (totalParams > 0)
            summary += " (" + juce::String(totalParams) + " param)";
        if (fullCount > 0)
            summary += " (" + juce::String(fullCount) + " full)";
    }
    if (!s.channelMixScopes.empty()) {
        if (summary.isNotEmpty())
            summary += ", ";
        summary += juce::String(s.channelMixScopes.size()) + " ch mix";
    }
    if (summary.isEmpty())
        summary = "Empty scope";
    if (s.midiBinding.isValid())
        summary += "  [MIDI " + s.midiBinding.toDisplayString() + "]";
    return summary;
}

} // namespace

// =============================================================================
// SnapshotEditorDialog::Content
// =============================================================================
class SnapshotEditorDialog::Content final : public juce::Component,
                                            private juce::ChangeListener,
                                            private juce::TextEditor::Listener,
                                            private juce::ListBoxModel {
public:
    Content(AudioEngine& eng,
            SessionManager& sess,
            MidiController& midiCtrl,
            EditorMode editorMode,
            uint64_t existingId,
            std::function<void()> onDone)
        : engine(eng),
          session(sess),
          midi(midiCtrl),
          mode(editorMode),
          editingId(existingId),
          doneCallback(std::move(onDone)) {
        midi.addChangeListener(this);

        addAndMakeVisible(nameLabel);
        nameLabel.setText(mode == EditorMode::SnapshotGroup ? "Group Name:" : "Snapshot Name:",
                          juce::dontSendNotification);
        nameLabel.setFont(juce::Font(juce::FontOptions(12.5f, juce::Font::bold)));

        addAndMakeVisible(nameEditor);
        if (mode == EditorMode::SnapshotGroup) {
            if (const auto* existingGrp = session.findSnapshotGroup(editingId)) {
                nameEditor.setText(existingGrp->name, false);
            } else {
                const int num = static_cast<int>(session.getSnapshotGroups().size()) + 1;
                nameEditor.setText("Group " + juce::String(num), false);
            }
        } else {
            if (const auto* existing = session.findSnapshot(editingId)) {
                nameEditor.setText(existing->name, false);
                pendingMidiBinding = existing->midiBinding;
            } else {
                const int num = static_cast<int>(session.getSnapshotsInGroup(0).size()) + 1;
                nameEditor.setText("Snapshot " + juce::String(num), false);
            }
        }

        addAndMakeVisible(selectAllFullButton);
        selectAllFullButton.onClick = [this] { applyAllFullScope(); };

        addAndMakeVisible(clearScopeButton);
        clearScopeButton.onClick = [this] { clearAllScope(); };

        addAndMakeVisible(saveButton);
        saveButton.setButtonText(mode == EditorMode::SnapshotGroup ? "Save Group" : "Save Snapshot");
        saveButton.setColour(juce::TextButton::buttonColourId, theme::accent.withAlpha(0.32f));
        saveButton.onClick = [this] { commit(); };

        addAndMakeVisible(cancelButton);
        cancelButton.onClick = [this] {
            if (doneCallback)
                doneCallback();
        };

        addChildComponent(midiBindingLabel);
        midiBindingLabel.setFont(juce::Font(juce::FontOptions(12.0f)));
        midiBindingLabel.setColour(juce::Label::textColourId, theme::textMuted);

        addChildComponent(assignMidiButton);
        assignMidiButton.onClick = [this] { toggleMidiLearn(); };

        addChildComponent(clearMidiButton);
        clearMidiButton.onClick = [this] {
            if (learningHere) {
                midi.cancelMidiLearn();
                learningHere = false;
            }
            pendingMidiBinding = {};
            refreshMidiControls();
        };

        addAndMakeVisible(leftHeaderLabel);
        leftHeaderLabel.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
        leftHeaderLabel.setColour(juce::Label::textColourId, theme::accent);

        addAndMakeVisible(leftViewport);
        leftViewport.setViewedComponent(&leftContainer, false);
        leftViewport.setScrollBarsShown(true, false);

        addAndMakeVisible(rightHeaderLabel);
        rightHeaderLabel.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
        rightHeaderLabel.setColour(juce::Label::textColourId, theme::accent);

        addAndMakeVisible(paramSearchEditor);
        paramSearchEditor.setTextToShowWhenEmpty("Filter parameters (e.g. Key, Scale, Root)...", theme::textMuted);
        paramSearchEditor.addListener(this);

        addAndMakeVisible(selectFilteredParamsButton);
        selectFilteredParamsButton.onClick = [this] { setFilteredParamsChecked(true); };

        addAndMakeVisible(clearFilteredParamsButton);
        clearFilteredParamsButton.onClick = [this] { setFilteredParamsChecked(false); };

        addAndMakeVisible(paramListBox);
        paramListBox.setModel(this);
        paramListBox.setRowHeight(24);

        buildModelFromEngine();
        refreshMidiControls();
        setSize(780, 560);
    }

    ~Content() override {
        if (learningHere)
            midi.cancelMidiLearn();
        midi.removeChangeListener(this);
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(theme::bgMain);
    }

    void resized() override {
        auto area = getLocalBounds().reduced(12);

        auto topRow = area.removeFromTop(28);
        nameLabel.setBounds(topRow.removeFromLeft(105));
        cancelButton.setBounds(topRow.removeFromRight(76));
        topRow.removeFromRight(6);
        saveButton.setBounds(topRow.removeFromRight(116));
        topRow.removeFromRight(10);
        clearScopeButton.setBounds(topRow.removeFromRight(92));
        topRow.removeFromRight(6);
        selectAllFullButton.setBounds(topRow.removeFromRight(120));
        topRow.removeFromRight(10);
        nameEditor.setBounds(topRow);

        if (midiBindingLabel.isVisible()) {
            area.removeFromTop(6);
            auto midiRow = area.removeFromTop(24);
            assignMidiButton.setBounds(midiRow.removeFromLeft(138));
            midiRow.removeFromLeft(6);
            clearMidiButton.setBounds(midiRow.removeFromLeft(66));
            midiRow.removeFromLeft(10);
            midiBindingLabel.setBounds(midiRow);
        }

        area.removeFromTop(10);

        auto leftArea = area.removeFromLeft(static_cast<int>(area.getWidth() * 0.50f));
        area.removeFromLeft(10);
        auto rightArea = area;

        leftHeaderLabel.setBounds(leftArea.removeFromTop(20));
        leftArea.removeFromTop(4);
        leftViewport.setBounds(leftArea);
        layoutLeftRows();

        rightHeaderLabel.setBounds(rightArea.removeFromTop(20));
        rightArea.removeFromTop(4);
        auto searchRow = rightArea.removeFromTop(26);
        clearFilteredParamsButton.setBounds(searchRow.removeFromRight(64));
        searchRow.removeFromRight(4);
        selectFilteredParamsButton.setBounds(searchRow.removeFromRight(72));
        searchRow.removeFromRight(6);
        paramSearchEditor.setBounds(searchRow);

        rightArea.removeFromTop(6);
        paramListBox.setBounds(rightArea);
    }

private:
    struct SlotEntry {
        uint64_t channelId = 0;
        uint64_t slotId = 0;
        juce::String channelName;
        juce::String pluginName;
        bool included = false;
        SlotSnapshotMode slotMode = SlotSnapshotMode::SelectedParams;
        bool includeBypass = false;
        std::vector<SnapshotParameterEntry> allParams;
        std::set<int> selectedParamIndices;

        std::unique_ptr<juce::ToggleButton> includeToggle;
        std::unique_ptr<juce::TextButton> selectButton;
        std::unique_ptr<juce::ComboBox> modeCombo;
        std::unique_ptr<juce::ToggleButton> bypassToggle;
    };

    struct ChannelEntry {
        uint64_t channelId = 0;
        juce::String name;
        bool includeGain = false;
        bool includeMute = false;
        std::unique_ptr<juce::ToggleButton> gainToggle;
        std::unique_ptr<juce::ToggleButton> muteToggle;
        std::unique_ptr<juce::Label> headerLabel;
    };

    void changeListenerCallback(juce::ChangeBroadcaster* source) override {
        if (source == &midi) {
            if (!midi.isLearning())
                learningHere = false;
            refreshMidiControls();
        }
    }

    void toggleMidiLearn() {
        if (!midi.isMidiEnabled())
            return;

        if (learningHere) {
            midi.cancelMidiLearn();
            learningHere = false;
            refreshMidiControls();
            return;
        }

        learningHere = true;
        refreshMidiControls();
        juce::Component::SafePointer<Content> safeThis(this);
        midi.startMidiLearn([safeThis](MidiNoteBinding learned) {
            if (safeThis == nullptr)
                return;
            safeThis->learningHere = false;
            safeThis->pendingMidiBinding = learned;
            safeThis->refreshMidiControls();
        });
    }

    void refreshMidiControls() {
        const bool show = (mode == EditorMode::StandaloneSnapshot && midi.isMidiEnabled());
        midiBindingLabel.setVisible(show);
        assignMidiButton.setVisible(show);
        clearMidiButton.setVisible(show);

        if (show) {
            assignMidiButton.setButtonText(learningHere ? "Listening..." : "Assign MIDI Note");
            assignMidiButton.setColour(juce::TextButton::buttonColourId,
                                       learningHere ? theme::amber.withAlpha(0.35f) : theme::bgControl);
            midiBindingLabel.setText("MIDI Trigger: " + pendingMidiBinding.toDisplayString(),
                                     juce::dontSendNotification);
            clearMidiButton.setEnabled(pendingMidiBinding.isValid() || learningHere);
        }
        resized();
    }

    void buildModelFromEngine() {
        channelEntries.clear();
        slotEntries.clear();
        leftContainer.removeAllChildren();

        SnapshotScopeSpec existingScope;
        if (editingId > 0) {
            if (mode == EditorMode::SnapshotGroup) {
                if (const auto* grp = session.findSnapshotGroup(editingId))
                    existingScope = grp->scope;
            } else {
                existingScope = session.scopeFromSnapshot(editingId);
            }
        }

        const auto channels = engine.getChannelsSnapshot();
        for (const auto& ch : channels) {
            auto ce = std::make_unique<ChannelEntry>();
            ce->channelId = ch.channelId;
            ce->name = ch.name;

            for (const auto& ms : existingScope.channelMixSpecs) {
                if (ms.channelId == ch.channelId) {
                    ce->includeGain = ms.includeGain;
                    ce->includeMute = ms.includeMute;
                    break;
                }
            }

            ce->headerLabel = std::make_unique<juce::Label>("", ch.name);
            ce->headerLabel->setFont(juce::Font(juce::FontOptions(12.5f, juce::Font::bold)));
            ce->headerLabel->setColour(juce::Label::textColourId, theme::textPrimary);
            leftContainer.addAndMakeVisible(*ce->headerLabel);

            ce->gainToggle = std::make_unique<juce::ToggleButton>("Gain");
            ce->gainToggle->setToggleState(ce->includeGain, juce::dontSendNotification);
            auto* cePtr = ce.get();
            ce->gainToggle->onClick = [cePtr] { cePtr->includeGain = cePtr->gainToggle->getToggleState(); };
            leftContainer.addAndMakeVisible(*ce->gainToggle);

            ce->muteToggle = std::make_unique<juce::ToggleButton>("Mute");
            ce->muteToggle->setToggleState(ce->includeMute, juce::dontSendNotification);
            ce->muteToggle->onClick = [cePtr] { cePtr->includeMute = cePtr->muteToggle->getToggleState(); };
            leftContainer.addAndMakeVisible(*ce->muteToggle);

            channelEntries.push_back(std::move(ce));

            for (const auto& slot : ch.slots) {
                if (!slot.hasPlugin)
                    continue;

                auto* inst = engine.getPluginInstance(ch.channelId, slot.slotId);
                if (inst == nullptr)
                    continue;

                auto se = std::make_unique<SlotEntry>();
                se->channelId = ch.channelId;
                se->slotId = slot.slotId;
                se->channelName = ch.name;
                se->pluginName = slot.description.name.isNotEmpty() ? slot.description.name : inst->getName();
                se->allParams = SessionManager::inspectPluginParameters(*inst);

                for (const auto& ss : existingScope.slotSpecs) {
                    if (ss.channelId == ch.channelId && ss.slotId == slot.slotId) {
                        se->included = (ss.mode != SlotSnapshotMode::None || ss.includeBypass);
                        se->slotMode = ss.mode == SlotSnapshotMode::None ? SlotSnapshotMode::SelectedParams : ss.mode;
                        se->includeBypass = ss.includeBypass;
                        for (int idx : ss.parameterIndices)
                            se->selectedParamIndices.insert(idx);
                        break;
                    }
                }

                auto* sePtr = se.get();

                se->includeToggle = std::make_unique<juce::ToggleButton>();
                se->includeToggle->setToggleState(se->included, juce::dontSendNotification);
                se->includeToggle->onClick = [this, sePtr] {
                    sePtr->included = sePtr->includeToggle->getToggleState();
                    selectSlot(sePtr);
                };
                leftContainer.addAndMakeVisible(*se->includeToggle);

                se->selectButton = std::make_unique<juce::TextButton>(se->pluginName);
                se->selectButton->onClick = [this, sePtr] { selectSlot(sePtr); };
                leftContainer.addAndMakeVisible(*se->selectButton);

                se->modeCombo = std::make_unique<juce::ComboBox>();
                se->modeCombo->addItem("Full State", 1);
                se->modeCombo->addItem("Params", 2);
                se->modeCombo->setSelectedId(se->slotMode == SlotSnapshotMode::FullState ? 1 : 2, juce::dontSendNotification);
                se->modeCombo->onChange = [this, sePtr] {
                    sePtr->slotMode = (sePtr->modeCombo->getSelectedId() == 1)
                                          ? SlotSnapshotMode::FullState
                                          : SlotSnapshotMode::SelectedParams;
                    if (!sePtr->included) {
                        sePtr->included = true;
                        sePtr->includeToggle->setToggleState(true, juce::dontSendNotification);
                    }
                    selectSlot(sePtr);
                };
                leftContainer.addAndMakeVisible(*se->modeCombo);

                se->bypassToggle = std::make_unique<juce::ToggleButton>("Byp");
                se->bypassToggle->setToggleState(se->includeBypass, juce::dontSendNotification);
                se->bypassToggle->onClick = [sePtr] {
                    sePtr->includeBypass = sePtr->bypassToggle->getToggleState();
                    if (sePtr->includeBypass && !sePtr->included) {
                        sePtr->included = true;
                        sePtr->includeToggle->setToggleState(true, juce::dontSendNotification);
                    }
                };
                leftContainer.addAndMakeVisible(*se->bypassToggle);

                slotEntries.push_back(std::move(se));
            }
        }

        if (!slotEntries.empty())
            selectSlot(slotEntries.front().get());
        else
            refreshParamInspector();
    }

    void layoutLeftRows() {
        const int w = std::max(240, leftViewport.getMaximumVisibleWidth());
        int y = 4;

        for (auto& ce : channelEntries) {
            ce->headerLabel->setBounds(6, y, w - 126, 24);
            ce->gainToggle->setBounds(w - 118, y, 56, 24);
            ce->muteToggle->setBounds(w - 60, y, 56, 24);
            y += 28;

            for (auto& se : slotEntries) {
                if (se->channelId != ce->channelId)
                    continue;
                se->includeToggle->setBounds(16, y + 2, 24, 22);
                se->selectButton->setBounds(42, y, std::max(80, w - 194), 26);
                se->modeCombo->setBounds(w - 148, y, 92, 26);
                se->bypassToggle->setBounds(w - 52, y + 2, 48, 22);
                y += 30;
            }
            y += 6;
        }

        leftContainer.setSize(w, std::max(y, leftViewport.getHeight()));
    }

    void selectSlot(SlotEntry* slot) {
        selectedSlot = slot;
        for (auto& se : slotEntries) {
            const bool isSelected = (se.get() == selectedSlot);
            se->selectButton->setColour(juce::TextButton::buttonColourId,
                                        isSelected ? theme::accent.withAlpha(0.28f) : theme::bgControl);
            if (se->slotMode == SlotSnapshotMode::SelectedParams) {
                se->modeCombo->changeItemText(2, "Params (" + juce::String(se->selectedParamIndices.size()) + ")");
            } else {
                se->modeCombo->changeItemText(2, "Params");
            }
        }
        refreshParamInspector();
    }

    void refreshParamInspector() {
        filteredParamIndices.clear();
        if (selectedSlot == nullptr) {
            rightHeaderLabel.setText("PLUGIN PARAMETERS (Select a loaded plugin)", juce::dontSendNotification);
            paramListBox.updateContent();
            return;
        }

        rightHeaderLabel.setText(
            "PARAMETERS: " + selectedSlot->pluginName + " (" + selectedSlot->channelName + ")  [" +
                juce::String(selectedSlot->selectedParamIndices.size()) + " selected]",
            juce::dontSendNotification);

        const juce::String q = paramSearchEditor.getText().trim();
        for (size_t i = 0; i < selectedSlot->allParams.size(); ++i) {
            const auto& p = selectedSlot->allParams[i];
            if (q.isEmpty() || p.paramName.containsIgnoreCase(q) || p.displayValue.containsIgnoreCase(q))
                filteredParamIndices.push_back(static_cast<int>(i));
        }

        paramListBox.updateContent();
        paramListBox.repaint();
    }

    void applyAllFullScope() {
        for (auto& ce : channelEntries) {
            ce->includeGain = true;
            ce->includeMute = true;
            ce->gainToggle->setToggleState(true, juce::dontSendNotification);
            ce->muteToggle->setToggleState(true, juce::dontSendNotification);
        }
        for (auto& se : slotEntries) {
            se->included = true;
            se->slotMode = SlotSnapshotMode::FullState;
            se->includeBypass = true;
            se->includeToggle->setToggleState(true, juce::dontSendNotification);
            se->modeCombo->setSelectedId(1, juce::dontSendNotification);
            se->bypassToggle->setToggleState(true, juce::dontSendNotification);
        }
        selectSlot(selectedSlot);
    }

    void clearAllScope() {
        for (auto& ce : channelEntries) {
            ce->includeGain = false;
            ce->includeMute = false;
            ce->gainToggle->setToggleState(false, juce::dontSendNotification);
            ce->muteToggle->setToggleState(false, juce::dontSendNotification);
        }
        for (auto& se : slotEntries) {
            se->included = false;
            se->includeBypass = false;
            se->selectedParamIndices.clear();
            se->includeToggle->setToggleState(false, juce::dontSendNotification);
            se->bypassToggle->setToggleState(false, juce::dontSendNotification);
        }
        selectSlot(selectedSlot);
    }

    void setFilteredParamsChecked(bool checked) {
        if (selectedSlot == nullptr)
            return;
        for (int idx : filteredParamIndices) {
            if (checked)
                selectedSlot->selectedParamIndices.insert(idx);
            else
                selectedSlot->selectedParamIndices.erase(idx);
        }
        if (checked && !filteredParamIndices.empty()) {
            selectedSlot->included = true;
            selectedSlot->slotMode = SlotSnapshotMode::SelectedParams;
            selectedSlot->includeToggle->setToggleState(true, juce::dontSendNotification);
            selectedSlot->modeCombo->setSelectedId(2, juce::dontSendNotification);
        }
        selectSlot(selectedSlot);
    }

    void commit() {
        SnapshotScopeSpec spec;
        for (const auto& ce : channelEntries) {
            if (ce->includeGain || ce->includeMute)
                spec.channelMixSpecs.push_back({ce->channelId, ce->includeGain, ce->includeMute});
        }

        for (const auto& se : slotEntries) {
            if (!se->included)
                continue;
            SnapshotSlotSpec ss;
            ss.channelId = se->channelId;
            ss.slotId = se->slotId;
            ss.includeBypass = se->includeBypass;
            if (se->slotMode == SlotSnapshotMode::FullState) {
                ss.mode = SlotSnapshotMode::FullState;
            } else if (!se->selectedParamIndices.empty()) {
                ss.mode = SlotSnapshotMode::SelectedParams;
                for (int idx : se->selectedParamIndices)
                    ss.parameterIndices.push_back(idx);
            } else if (se->includeBypass) {
                ss.mode = SlotSnapshotMode::None;
            } else {
                continue;
            }
            spec.slotSpecs.push_back(std::move(ss));
        }

        const juce::String targetName = nameEditor.getText().trim();
        if (mode == EditorMode::SnapshotGroup) {
            if (editingId > 0)
                session.updateSnapshotGroup(editingId, &spec, &targetName);
            else
                session.createSnapshotGroup(targetName, spec);
        } else {
            uint64_t savedId = editingId;
            if (editingId > 0)
                session.updateSnapshot(editingId, &spec, &targetName);
            else
                savedId = session.captureSnapshot(targetName, spec);

            if (savedId > 0)
                session.setSnapshotMidiBinding(savedId, pendingMidiBinding);
        }

        if (doneCallback)
            doneCallback();
    }

    void textEditorTextChanged(juce::TextEditor&) override {
        refreshParamInspector();
    }

    int getNumRows() override { return static_cast<int>(filteredParamIndices.size()); }

    void paintListBoxItem(int rowNumber, juce::Graphics& g, int width, int height, bool) override {
        if (selectedSlot == nullptr || rowNumber < 0 || rowNumber >= static_cast<int>(filteredParamIndices.size()))
            return;

        const int paramIdx = filteredParamIndices[static_cast<size_t>(rowNumber)];
        const auto& p = selectedSlot->allParams[static_cast<size_t>(paramIdx)];
        const bool checked = selectedSlot->selectedParamIndices.count(paramIdx) > 0;

        if (checked)
            g.fillAll(theme::accent.withAlpha(0.18f));
        else if ((rowNumber & 1) == 1)
            g.fillAll(theme::bgSlot.withAlpha(0.35f));

        auto box = juce::Rectangle<float>(8.0f, (static_cast<float>(height) - 14.0f) * 0.5f, 14.0f, 14.0f);
        g.setColour(checked ? theme::accent : theme::border);
        g.drawRoundedRectangle(box, 2.5f, 1.3f);
        if (checked) {
            g.setColour(theme::accent);
            g.fillRoundedRectangle(box.reduced(3.0f), 1.5f);
        }

        g.setColour(theme::textMuted);
        g.setFont(juce::Font(juce::FontOptions(11.5f)));
        g.drawText(p.displayValue, width - 110, 0, 102, height, juce::Justification::centredRight, true);

        g.setColour(theme::textPrimary);
        g.setFont(juce::Font(juce::FontOptions(12.0f)));
        g.drawText(p.paramName, 28, 0, width - 144, height, juce::Justification::centredLeft, true);
    }

    void listBoxItemClicked(int rowNumber, const juce::MouseEvent&) override {
        if (selectedSlot == nullptr || rowNumber < 0 || rowNumber >= static_cast<int>(filteredParamIndices.size()))
            return;

        const int paramIdx = filteredParamIndices[static_cast<size_t>(rowNumber)];
        if (selectedSlot->selectedParamIndices.count(paramIdx) > 0) {
            selectedSlot->selectedParamIndices.erase(paramIdx);
        } else {
            selectedSlot->selectedParamIndices.insert(paramIdx);
            selectedSlot->included = true;
            selectedSlot->slotMode = SlotSnapshotMode::SelectedParams;
            selectedSlot->includeToggle->setToggleState(true, juce::dontSendNotification);
            selectedSlot->modeCombo->setSelectedId(2, juce::dontSendNotification);
        }
        selectSlot(selectedSlot);
    }

    AudioEngine& engine;
    SessionManager& session;
    MidiController& midi;
    EditorMode mode;
    uint64_t editingId = 0;
    std::function<void()> doneCallback;

    MidiNoteBinding pendingMidiBinding;
    bool learningHere = false;

    juce::Label nameLabel;
    juce::TextEditor nameEditor;
    juce::TextButton selectAllFullButton{"All Plugins (Full)"};
    juce::TextButton clearScopeButton{"Clear Scope"};
    juce::TextButton saveButton{"Save"};
    juce::TextButton cancelButton{"Cancel"};

    juce::TextButton assignMidiButton{"Assign MIDI Note"};
    juce::TextButton clearMidiButton{"Clear"};
    juce::Label midiBindingLabel;

    juce::Label leftHeaderLabel{"", "CHANNELS & PLUGINS IN SCOPE"};
    juce::Viewport leftViewport;
    juce::Component leftContainer;

    juce::Label rightHeaderLabel{"", "PARAMETERS"};
    juce::TextEditor paramSearchEditor;
    juce::TextButton selectFilteredParamsButton{"All Filtered"};
    juce::TextButton clearFilteredParamsButton{"None"};
    juce::ListBox paramListBox;

    std::vector<std::unique_ptr<ChannelEntry>> channelEntries;
    std::vector<std::unique_ptr<SlotEntry>> slotEntries;
    SlotEntry* selectedSlot = nullptr;
    std::vector<int> filteredParamIndices;
};

SnapshotEditorDialog::SnapshotEditorDialog(AudioEngine& engine,
                                           SessionManager& session,
                                           MidiController& midi,
                                           EditorMode mode,
                                           uint64_t existingId,
                                           std::function<void()> onClose)
    : DocumentWindow(
          mode == EditorMode::SnapshotGroup
              ? (existingId > 0 ? "Edit Snapshot Group Scope" : "New Snapshot Group")
              : (existingId > 0 ? "Edit Snapshot Scope" : "Save Scoped Snapshot"),
          theme::bgMain,
          DocumentWindow::closeButton),
      closeCallback(std::move(onClose)) {
    setUsingNativeTitleBar(true);
    setContentOwned(new Content(engine, session, midi, mode, existingId, [this] {
                        if (closeCallback)
                            closeCallback();
                    }),
                    true);
    setResizable(true, true);
    setResizeLimits(620, 440, 1400, 1000);
    centreWithSize(getWidth(), getHeight());
    setVisible(true);
    toFront(true);
}

void SnapshotEditorDialog::closeButtonPressed() {
    if (closeCallback)
        closeCallback();
}

// =============================================================================
// QuickGroupSnapshotDialog::Content
// =============================================================================
class QuickGroupSnapshotDialog::Content final : public juce::Component,
                                                private juce::ChangeListener,
                                                private juce::TextEditor::Listener {
public:
    Content(SessionManager& sess, MidiController& midiCtrl, uint64_t grpId, std::function<void()> onDone)
        : session(sess), midi(midiCtrl), groupId(grpId), doneCallback(std::move(onDone)) {
        midi.addChangeListener(this);

        const auto* grp = session.findSnapshotGroup(groupId);
        const juce::String grpName = grp ? grp->name : "Group";
        const juce::String scopeSummary = grp ? describeScopeSummary(grp->scope) : "";

        addAndMakeVisible(infoLabel);
        infoLabel.setText("Group: " + grpName + "  (" + scopeSummary + ")", juce::dontSendNotification);
        infoLabel.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
        infoLabel.setColour(juce::Label::textColourId, theme::accent);

        addAndMakeVisible(nameLabel);
        nameLabel.setFont(juce::Font(juce::FontOptions(12.0f)));

        addAndMakeVisible(nameEditor);
        const int nextNum = static_cast<int>(session.getSnapshotsInGroup(groupId).size()) + 1;
        nameEditor.setText(grpName + " " + juce::String(nextNum), false);
        nameEditor.selectAll();
        nameEditor.addListener(this);

        addChildComponent(assignMidiButton);
        assignMidiButton.onClick = [this] { toggleMidiLearn(); };

        addChildComponent(clearMidiButton);
        clearMidiButton.onClick = [this] {
            if (learningHere) {
                midi.cancelMidiLearn();
                learningHere = false;
            }
            pendingMidiBinding = {};
            refreshMidiControls();
        };

        addChildComponent(midiBindingLabel);
        midiBindingLabel.setFont(juce::Font(juce::FontOptions(11.5f)));
        midiBindingLabel.setColour(juce::Label::textColourId, theme::textMuted);

        addAndMakeVisible(captureButton);
        captureButton.setColour(juce::TextButton::buttonColourId, theme::accent.withAlpha(0.32f));
        captureButton.onClick = [this] { commit(); };

        addAndMakeVisible(cancelButton);
        cancelButton.onClick = [this] {
            if (doneCallback)
                doneCallback();
        };

        refreshMidiControls();
        setSize(430, midi.isMidiEnabled() ? 172 : 136);
    }

    ~Content() override {
        if (learningHere)
            midi.cancelMidiLearn();
        midi.removeChangeListener(this);
    }

    void parentHierarchyChanged() override {
        if (isShowing())
            nameEditor.grabKeyboardFocus();
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(theme::bgMain);
    }

    void resized() override {
        auto area = getLocalBounds().reduced(14);
        infoLabel.setBounds(area.removeFromTop(22));
        area.removeFromTop(8);

        auto inputRow = area.removeFromTop(26);
        nameLabel.setBounds(inputRow.removeFromLeft(105));
        nameEditor.setBounds(inputRow);

        if (assignMidiButton.isVisible()) {
            area.removeFromTop(8);
            auto midiRow = area.removeFromTop(24);
            assignMidiButton.setBounds(midiRow.removeFromLeft(132));
            midiRow.removeFromLeft(6);
            clearMidiButton.setBounds(midiRow.removeFromLeft(62));
            midiRow.removeFromLeft(8);
            midiBindingLabel.setBounds(midiRow);
        }

        area.removeFromTop(14);
        auto btnRow = area.removeFromTop(28);
        cancelButton.setBounds(btnRow.removeFromRight(76));
        btnRow.removeFromRight(8);
        captureButton.setBounds(btnRow.removeFromRight(130));
    }

private:
    void changeListenerCallback(juce::ChangeBroadcaster* source) override {
        if (source == &midi) {
            if (!midi.isLearning())
                learningHere = false;
            refreshMidiControls();
        }
    }

    void toggleMidiLearn() {
        if (!midi.isMidiEnabled())
            return;
        if (learningHere) {
            midi.cancelMidiLearn();
            learningHere = false;
            refreshMidiControls();
            return;
        }
        learningHere = true;
        refreshMidiControls();
        juce::Component::SafePointer<Content> safeThis(this);
        midi.startMidiLearn([safeThis](MidiNoteBinding learned) {
            if (safeThis == nullptr)
                return;
            safeThis->learningHere = false;
            safeThis->pendingMidiBinding = learned;
            safeThis->refreshMidiControls();
        });
    }

    void refreshMidiControls() {
        const bool show = midi.isMidiEnabled();
        assignMidiButton.setVisible(show);
        clearMidiButton.setVisible(show);
        midiBindingLabel.setVisible(show);

        if (show) {
            assignMidiButton.setButtonText(learningHere ? "Listening..." : "Assign MIDI Note");
            assignMidiButton.setColour(juce::TextButton::buttonColourId,
                                       learningHere ? theme::amber.withAlpha(0.35f) : theme::bgControl);
            midiBindingLabel.setText(pendingMidiBinding.toDisplayString(), juce::dontSendNotification);
            clearMidiButton.setEnabled(pendingMidiBinding.isValid() || learningHere);
        }
        resized();
    }

    void textEditorReturnKeyPressed(juce::TextEditor&) override {
        commit();
    }

    void commit() {
        const uint64_t sid = session.captureSnapshotInGroup(groupId, nameEditor.getText());
        if (sid > 0 && pendingMidiBinding.isValid())
            session.setSnapshotMidiBinding(sid, pendingMidiBinding);
        if (doneCallback)
            doneCallback();
    }

    SessionManager& session;
    MidiController& midi;
    uint64_t groupId = 0;
    std::function<void()> doneCallback;

    MidiNoteBinding pendingMidiBinding;
    bool learningHere = false;

    juce::Label infoLabel;
    juce::Label nameLabel{"", "Snapshot Name:"};
    juce::TextEditor nameEditor;
    juce::TextButton assignMidiButton{"Assign MIDI Note"};
    juce::TextButton clearMidiButton{"Clear"};
    juce::Label midiBindingLabel;
    juce::TextButton captureButton{"Capture Snapshot"};
    juce::TextButton cancelButton{"Cancel"};
};

QuickGroupSnapshotDialog::QuickGroupSnapshotDialog(SessionManager& session,
                                                   MidiController& midi,
                                                   uint64_t groupId,
                                                   std::function<void()> onClose)
    : DocumentWindow("Save Snapshot to Group",
                     theme::bgMain,
                     DocumentWindow::closeButton),
      closeCallback(std::move(onClose)) {
    setUsingNativeTitleBar(true);
    setContentOwned(new Content(session, midi, groupId, [this] {
                        if (closeCallback)
                            closeCallback();
                    }),
                    true);
    setResizable(false, false);
    centreWithSize(getWidth(), getHeight());
    setVisible(true);
    toFront(true);
}

void QuickGroupSnapshotDialog::closeButtonPressed() {
    if (closeCallback)
        closeCallback();
}

// =============================================================================
// ManageSnapshotsDialog::Content
// =============================================================================
class ManageSnapshotsDialog::Content final : public juce::Component,
                                             private juce::ChangeListener,
                                             private juce::ListBoxModel {
public:
    Content(AudioEngine&,
            SessionManager& sess,
            MidiController& midiCtrl,
            std::function<void(uint64_t)> onEditGroup,
            std::function<void(uint64_t)> onCaptureInGroup,
            std::function<void(uint64_t)> onEditStandalone,
            std::function<void()> onClose)
        : session(sess),
          midi(midiCtrl),
          editGroupCallback(std::move(onEditGroup)),
          captureInGroupCallback(std::move(onCaptureInGroup)),
          editStandaloneCallback(std::move(onEditStandalone)),
          doneCallback(std::move(onClose)) {
        session.addChangeListener(this);
        midi.addChangeListener(this);

        addAndMakeVisible(listBox);
        listBox.setModel(this);
        listBox.setRowHeight(26);

        addAndMakeVisible(renameEditor);
        renameEditor.setTextToShowWhenEmpty("Rename selected group or snapshot...", theme::textMuted);

        addAndMakeVisible(renameButton);
        renameButton.onClick = [this] {
            if (const auto* row = getSelectedRow()) {
                if (row->kind == RowKind::Group)
                    session.renameSnapshotGroup(row->groupId, renameEditor.getText());
                else if (row->kind == RowKind::Snapshot)
                    session.renameSnapshot(row->snapshotId, renameEditor.getText());
                refresh();
            }
        };

        addAndMakeVisible(newGroupButton);
        newGroupButton.onClick = [this] {
            if (editGroupCallback)
                editGroupCallback(0);
        };

        addAndMakeVisible(addSnapToGroupButton);
        addSnapToGroupButton.onClick = [this] {
            const uint64_t grpId = getSelectedGroupId();
            if (grpId > 0 && captureInGroupCallback)
                captureInGroupCallback(grpId);
        };

        addAndMakeVisible(newStandaloneButton);
        newStandaloneButton.onClick = [this] {
            if (editStandaloneCallback)
                editStandaloneCallback(0);
        };

        addAndMakeVisible(recallButton);
        recallButton.onClick = [this] {
            if (const auto* row = getSelectedRow(); row && row->kind == RowKind::Snapshot)
                session.recallSnapshot(row->snapshotId);
        };

        addAndMakeVisible(updateButton);
        updateButton.onClick = [this] {
            if (const auto* row = getSelectedRow(); row && row->kind == RowKind::Snapshot)
                session.updateSnapshot(row->snapshotId);
        };

        addAndMakeVisible(editScopeButton);
        editScopeButton.onClick = [this] {
            if (const auto* row = getSelectedRow()) {
                if (row->kind == RowKind::Group && editGroupCallback)
                    editGroupCallback(row->groupId);
                else if (row->kind == RowKind::Snapshot) {
                    if (row->groupId > 0 && editGroupCallback)
                        editGroupCallback(row->groupId);
                    else if (editStandaloneCallback)
                        editStandaloneCallback(row->snapshotId);
                }
            }
        };

        addChildComponent(assignMidiButton);
        assignMidiButton.onClick = [this] { toggleMidiLearnForSelected(); };

        addChildComponent(clearMidiButton);
        clearMidiButton.onClick = [this] {
            if (learningHere) {
                midi.cancelMidiLearn();
                learningHere = false;
            }
            if (const auto* row = getSelectedRow(); row && row->kind == RowKind::Snapshot)
                session.setSnapshotMidiBinding(row->snapshotId, {});
        };

        addAndMakeVisible(deleteButton);
        deleteButton.setColour(juce::TextButton::buttonColourId, theme::red.withAlpha(0.30f));
        deleteButton.onClick = [this] {
            if (const auto* row = getSelectedRow()) {
                if (row->kind == RowKind::Group)
                    session.deleteSnapshotGroup(row->groupId, true);
                else if (row->kind == RowKind::Snapshot)
                    session.deleteSnapshot(row->snapshotId);
                refresh();
            }
        };

        refresh();
        setSize(700, 445);
    }

    ~Content() override {
        if (learningHere)
            midi.cancelMidiLearn();
        session.removeChangeListener(this);
        midi.removeChangeListener(this);
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(theme::bgMain);
    }

    void resized() override {
        auto area = getLocalBounds().reduced(12);

        auto bottomRow1 = area.removeFromBottom(28);
        newGroupButton.setBounds(bottomRow1.removeFromLeft(105));
        bottomRow1.removeFromLeft(6);
        addSnapToGroupButton.setBounds(bottomRow1.removeFromLeft(122));
        bottomRow1.removeFromLeft(6);
        newStandaloneButton.setBounds(bottomRow1.removeFromLeft(116));
        bottomRow1.removeFromLeft(6);
        if (assignMidiButton.isVisible()) {
            assignMidiButton.setBounds(bottomRow1.removeFromLeft(130));
            bottomRow1.removeFromLeft(6);
            clearMidiButton.setBounds(bottomRow1.removeFromLeft(78));
            bottomRow1.removeFromLeft(6);
        }
        deleteButton.setBounds(bottomRow1.removeFromRight(74));

        area.removeFromBottom(6);
        auto bottomRow2 = area.removeFromBottom(28);
        recallButton.setBounds(bottomRow2.removeFromLeft(74));
        bottomRow2.removeFromLeft(6);
        updateButton.setBounds(bottomRow2.removeFromLeft(104));
        bottomRow2.removeFromLeft(6);
        editScopeButton.setBounds(bottomRow2.removeFromLeft(106));
        bottomRow2.removeFromLeft(10);
        renameButton.setBounds(bottomRow2.removeFromRight(76));
        bottomRow2.removeFromRight(6);
        renameEditor.setBounds(bottomRow2);

        area.removeFromBottom(8);
        listBox.setBounds(area);
    }

private:
    enum class RowKind { Group, StandaloneHeader, Snapshot };
    struct DisplayRow {
        RowKind kind = RowKind::Snapshot;
        uint64_t groupId = 0;
        uint64_t snapshotId = 0;
        juce::String title;
        juce::String detail;
        bool isActive = false;
    };

    void changeListenerCallback(juce::ChangeBroadcaster* source) override {
        if (source == &midi && !midi.isLearning())
            learningHere = false;
        refresh();
    }

    void toggleMidiLearnForSelected() {
        const auto* row = getSelectedRow();
        if (row == nullptr || row->kind != RowKind::Snapshot || !midi.isMidiEnabled())
            return;

        if (learningHere) {
            midi.cancelMidiLearn();
            learningHere = false;
            updateButtonStates();
            return;
        }

        const uint64_t targetSnapId = row->snapshotId;
        learningHere = true;
        updateButtonStates();

        juce::Component::SafePointer<Content> safeThis(this);
        midi.startMidiLearn([safeThis, targetSnapId](MidiNoteBinding learned) {
            if (safeThis == nullptr)
                return;
            safeThis->learningHere = false;
            safeThis->session.setSnapshotMidiBinding(targetSnapId, learned);
            safeThis->refresh();
        });
    }

    void refresh() {
        rows.clear();
        const auto groups = session.getSnapshotGroups();
        for (const auto& g : groups) {
            const auto children = session.getSnapshotsInGroup(g.groupId);
            rows.push_back({
                RowKind::Group,
                g.groupId,
                0,
                g.name,
                describeScopeSummary(g.scope) + "  •  " + juce::String(children.size()) + " snap(s)",
                g.activeSnapshotId > 0
            });
            for (const auto& s : children) {
                rows.push_back({
                    RowKind::Snapshot,
                    g.groupId,
                    s.snapshotId,
                    s.name,
                    describeSnapshotSummary(s),
                    s.snapshotId == g.activeSnapshotId
                });
            }
        }

        const auto standalone = session.getSnapshotsInGroup(0);
        if (!standalone.empty()) {
            rows.push_back({RowKind::StandaloneHeader, 0, 0, "Standalone Snapshots", "", false});
            const uint64_t activeStandalone = session.getActiveSnapshotId();
            for (const auto& s : standalone) {
                rows.push_back({
                    RowKind::Snapshot,
                    0,
                    s.snapshotId,
                    s.name,
                    describeSnapshotSummary(s),
                    s.snapshotId == activeStandalone
                });
            }
        }

        listBox.updateContent();
        listBox.repaint();
        updateButtonStates();
    }

    const DisplayRow* getSelectedRow() const {
        const int r = listBox.getSelectedRow();
        if (r >= 0 && r < static_cast<int>(rows.size()))
            return &rows[static_cast<size_t>(r)];
        return nullptr;
    }

    uint64_t getSelectedGroupId() const {
        if (const auto* row = getSelectedRow()) {
            if (row->groupId > 0)
                return row->groupId;
        }
        const auto groups = session.getSnapshotGroups();
        return groups.size() == 1 ? groups[0].groupId : 0;
    }

    void updateButtonStates() {
        const auto* row = getSelectedRow();
        const bool isSnap = (row != nullptr && row->kind == RowKind::Snapshot);
        const bool isGroupOrSnap = (row != nullptr && row->kind != RowKind::StandaloneHeader);

        addSnapToGroupButton.setEnabled(getSelectedGroupId() > 0);
        recallButton.setEnabled(isSnap);
        updateButtonStatesMidi(isSnap, row);
        updateButton.setEnabled(isSnap);
        editScopeButton.setEnabled(isGroupOrSnap);
        deleteButton.setEnabled(isGroupOrSnap);
        renameButton.setEnabled(isGroupOrSnap);
    }

    void updateButtonStatesMidi(bool isSnap, const DisplayRow* row) {
        const bool midiOn = midi.isMidiEnabled();
        assignMidiButton.setVisible(midiOn);
        clearMidiButton.setVisible(midiOn);

        if (midiOn) {
            assignMidiButton.setEnabled(isSnap);
            assignMidiButton.setButtonText(learningHere ? "Listening..." : "Assign MIDI Note");
            assignMidiButton.setColour(juce::TextButton::buttonColourId,
                                       learningHere ? theme::amber.withAlpha(0.35f) : theme::bgControl);
            bool hasBinding = false;
            if (isSnap && row != nullptr) {
                if (const auto* s = session.findSnapshot(row->snapshotId))
                    hasBinding = s->midiBinding.isValid();
            }
            clearMidiButton.setEnabled(hasBinding || learningHere);
        }
        resized();
    }

    int getNumRows() override { return static_cast<int>(rows.size()); }

    void paintListBoxItem(int rowNumber, juce::Graphics& g, int width, int height, bool selected) override {
        if (rowNumber < 0 || rowNumber >= static_cast<int>(rows.size()))
            return;

        const auto& r = rows[static_cast<size_t>(rowNumber)];
        if (r.kind == RowKind::StandaloneHeader) {
            g.fillAll(theme::bgTopBar);
            g.setColour(theme::textMuted);
            g.setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::bold)));
            g.drawText(r.title, 8, 0, width - 16, height, juce::Justification::centredLeft, true);
            return;
        }

        if (selected)
            g.fillAll(theme::accent.withAlpha(0.25f));
        else if (r.kind == RowKind::Group)
            g.fillAll(theme::bgTopBar);
        else if ((rowNumber & 1) == 1)
            g.fillAll(theme::bgSlot.withAlpha(0.35f));

        if (r.kind == RowKind::Group) {
            g.setColour(theme::textMuted);
            g.setFont(juce::Font(juce::FontOptions(11.0f)));
            g.drawText(r.detail, width - 270, 0, 262, height, juce::Justification::centredRight, true);

            g.setColour(theme::accent);
            g.setFont(juce::Font(juce::FontOptions(12.5f, juce::Font::bold)));
            g.drawText("GROUP: " + r.title, 8, 0, width - 280, height, juce::Justification::centredLeft, true);
            return;
        }

        const int indent = (r.groupId > 0) ? 24 : 10;
        g.setColour(theme::textMuted);
        g.setFont(juce::Font(juce::FontOptions(11.0f)));
        g.drawText(r.detail, width - 270, 0, 262, height, juce::Justification::centredRight, true);

        g.setColour(r.isActive ? theme::accent : theme::textPrimary);
        g.setFont(juce::Font(juce::FontOptions(12.5f, r.isActive ? juce::Font::bold : juce::Font::plain)));
        const juce::String prefix = r.isActive ? juce::String::fromUTF8("\xe2\x97\x8f ") : juce::String();
        g.drawText(prefix + r.title, indent, 0, width - indent - 278, height, juce::Justification::centredLeft, true);
    }

    void selectedRowsChanged(int) override {
        updateButtonStates();
        if (const auto* row = getSelectedRow(); row && row->kind != RowKind::StandaloneHeader)
            renameEditor.setText(row->title, false);
    }

    void listBoxItemDoubleClicked(int rowNumber, const juce::MouseEvent&) override {
        if (rowNumber >= 0 && rowNumber < static_cast<int>(rows.size())) {
            const auto& r = rows[static_cast<size_t>(rowNumber)];
            if (r.kind == RowKind::Snapshot)
                session.recallSnapshot(r.snapshotId);
        }
    }

    SessionManager& session;
    MidiController& midi;
    std::function<void(uint64_t)> editGroupCallback;
    std::function<void(uint64_t)> captureInGroupCallback;
    std::function<void(uint64_t)> editStandaloneCallback;
    std::function<void()> doneCallback;
    std::vector<DisplayRow> rows;
    bool learningHere = false;

    juce::ListBox listBox;
    juce::TextEditor renameEditor;
    juce::TextButton renameButton{"Rename"};
    juce::TextButton newGroupButton{"+ New Group"};
    juce::TextButton addSnapToGroupButton{"+ Snap in Group"};
    juce::TextButton newStandaloneButton{"+ Standalone"};
    juce::TextButton recallButton{"Recall"};
    juce::TextButton updateButton{"Re-capture"};
    juce::TextButton editScopeButton{"Edit Scope..."};
    juce::TextButton assignMidiButton{"Assign MIDI Note"};
    juce::TextButton clearMidiButton{"Clear MIDI"};
    juce::TextButton deleteButton{"Delete"};
};

ManageSnapshotsDialog::ManageSnapshotsDialog(AudioEngine& engine,
                                             SessionManager& session,
                                             MidiController& midi,
                                             std::function<void(uint64_t)> onEditGroup,
                                             std::function<void(uint64_t)> onQuickCaptureInGroup,
                                             std::function<void(uint64_t)> onEditStandaloneSnapshot,
                                             std::function<void()> onClose)
    : DocumentWindow("Manage Snapshots & Groups",
                     theme::bgMain,
                     DocumentWindow::closeButton),
      closeCallback(std::move(onClose)) {
    setUsingNativeTitleBar(true);
    setContentOwned(new Content(engine,
                                session,
                                midi,
                                std::move(onEditGroup),
                                std::move(onQuickCaptureInGroup),
                                std::move(onEditStandaloneSnapshot),
                                [this] {
                                    if (closeCallback)
                                        closeCallback();
                                }),
                    true);
    setResizable(true, true);
    setResizeLimits(580, 320, 1150, 850);
    centreWithSize(getWidth(), getHeight());
    setVisible(true);
    toFront(true);
}

void ManageSnapshotsDialog::closeButtonPressed() {
    if (closeCallback)
        closeCallback();
}

} // namespace plugit
