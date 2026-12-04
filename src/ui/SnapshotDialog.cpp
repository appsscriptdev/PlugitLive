#include "SnapshotDialog.h"
#include <algorithm>

namespace plugit {

// =============================================================================
// SnapshotEditorDialog::Content
// =============================================================================
class SnapshotEditorDialog::Content final : public juce::Component,
                                            private juce::TextEditor::Listener,
                                            private juce::ListBoxModel {
public:
    Content(AudioEngine& eng,
            SessionManager& sess,
            uint64_t existingId,
            std::function<void()> onDone)
        : engine(eng),
          session(sess),
          editingSnapshotId(existingId),
          doneCallback(std::move(onDone)) {
        addAndMakeVisible(nameLabel);
        nameLabel.setFont(juce::Font(juce::FontOptions(12.5f, juce::Font::bold)));

        addAndMakeVisible(nameEditor);
        if (const auto* existing = session.findSnapshot(editingSnapshotId)) {
            nameEditor.setText(existing->name, false);
        } else {
            const int num = static_cast<int>(session.getSnapshots().size()) + 1;
            nameEditor.setText("Snapshot " + juce::String(num), false);
        }

        addAndMakeVisible(selectAllFullButton);
        selectAllFullButton.onClick = [this] { applyAllFullScope(); };

        addAndMakeVisible(clearScopeButton);
        clearScopeButton.onClick = [this] { clearAllScope(); };

        addAndMakeVisible(saveButton);
        saveButton.setColour(juce::TextButton::buttonColourId, theme::accent.withAlpha(0.32f));
        saveButton.onClick = [this] { commitSnapshot(); };

        addAndMakeVisible(cancelButton);
        cancelButton.onClick = [this] {
            if (doneCallback)
                doneCallback();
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
        setSize(780, 540);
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
        SlotSnapshotMode mode = SlotSnapshotMode::SelectedParams;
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

    void buildModelFromEngine() {
        channelEntries.clear();
        slotEntries.clear();
        leftContainer.removeAllChildren();

        const SnapshotScopeSpec existingScope = editingSnapshotId > 0
                                                    ? session.scopeFromSnapshot(editingSnapshotId)
                                                    : SnapshotScopeSpec{};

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
                        se->mode = ss.mode == SlotSnapshotMode::None ? SlotSnapshotMode::SelectedParams : ss.mode;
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
                se->modeCombo->setSelectedId(se->mode == SlotSnapshotMode::FullState ? 1 : 2, juce::dontSendNotification);
                se->modeCombo->onChange = [this, sePtr] {
                    sePtr->mode = (sePtr->modeCombo->getSelectedId() == 1)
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
            if (se->mode == SlotSnapshotMode::SelectedParams) {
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
            se->mode = SlotSnapshotMode::FullState;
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
            selectedSlot->mode = SlotSnapshotMode::SelectedParams;
            selectedSlot->includeToggle->setToggleState(true, juce::dontSendNotification);
            selectedSlot->modeCombo->setSelectedId(2, juce::dontSendNotification);
        }
        selectSlot(selectedSlot);
    }

    void commitSnapshot() {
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
            if (se->mode == SlotSnapshotMode::FullState) {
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

        const juce::String snapName = nameEditor.getText().trim();
        if (editingSnapshotId > 0)
            session.updateSnapshot(editingSnapshotId, &spec, &snapName);
        else
            session.captureSnapshot(snapName, spec);

        if (doneCallback)
            doneCallback();
    }

    // TextEditor::Listener
    void textEditorTextChanged(juce::TextEditor&) override {
        refreshParamInspector();
    }

    // ListBoxModel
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

        // Checkbox
        auto box = juce::Rectangle<float>(8.0f, (static_cast<float>(height) - 14.0f) * 0.5f, 14.0f, 14.0f);
        g.setColour(checked ? theme::accent : theme::border);
        g.drawRoundedRectangle(box, 2.5f, 1.3f);
        if (checked) {
            g.setColour(theme::accent);
            g.fillRoundedRectangle(box.reduced(3.0f), 1.5f);
        }

        // Value on right
        g.setColour(theme::textMuted);
        g.setFont(juce::Font(juce::FontOptions(11.5f)));
        g.drawText(p.displayValue, width - 110, 0, 102, height, juce::Justification::centredRight, true);

        // Name on left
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
            selectedSlot->mode = SlotSnapshotMode::SelectedParams;
            selectedSlot->includeToggle->setToggleState(true, juce::dontSendNotification);
            selectedSlot->modeCombo->setSelectedId(2, juce::dontSendNotification);
        }
        selectSlot(selectedSlot);
    }

    AudioEngine& engine;
    SessionManager& session;
    uint64_t editingSnapshotId = 0;
    std::function<void()> doneCallback;

    juce::Label nameLabel{"", "Snapshot Name:"};
    juce::TextEditor nameEditor;
    juce::TextButton selectAllFullButton{"All Plugins (Full)"};
    juce::TextButton clearScopeButton{"Clear Scope"};
    juce::TextButton saveButton{"Save Snapshot"};
    juce::TextButton cancelButton{"Cancel"};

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
                                           uint64_t existingSnapshotId,
                                           std::function<void()> onClose)
    : DocumentWindow(existingSnapshotId > 0 ? "Edit Snapshot Scope" : "Save Scoped Snapshot",
                     theme::bgMain,
                     DocumentWindow::closeButton),
      closeCallback(std::move(onClose)) {
    setUsingNativeTitleBar(true);
    setContentOwned(new Content(engine, session, existingSnapshotId, [this] {
                        if (closeCallback)
                            closeCallback();
                    }),
                    true);
    setResizable(true, true);
    setResizeLimits(620, 420, 1400, 1000);
    centreWithSize(getWidth(), getHeight());
    setVisible(true);
    toFront(true);
}

void SnapshotEditorDialog::closeButtonPressed() {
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
            std::function<void(uint64_t)> onEdit,
            std::function<void()> onClose)
        : session(sess),
          editCallback(std::move(onEdit)),
          doneCallback(std::move(onClose)) {
        session.addChangeListener(this);

        addAndMakeVisible(listBox);
        listBox.setModel(this);
        listBox.setRowHeight(28);

        addAndMakeVisible(renameEditor);
        renameEditor.setTextToShowWhenEmpty("Rename selected snapshot...", theme::textMuted);

        addAndMakeVisible(renameButton);
        renameButton.onClick = [this] {
            if (const auto id = getSelectedSnapshotId()) {
                if (session.renameSnapshot(id, renameEditor.getText()))
                    refresh();
            }
        };

        addAndMakeVisible(recallButton);
        recallButton.onClick = [this] {
            if (const auto id = getSelectedSnapshotId())
                session.recallSnapshot(id);
        };

        addAndMakeVisible(updateButton);
        updateButton.onClick = [this] {
            if (const auto id = getSelectedSnapshotId())
                session.updateSnapshot(id);
        };

        addAndMakeVisible(editScopeButton);
        editScopeButton.onClick = [this] {
            if (const auto id = getSelectedSnapshotId(); id > 0 && editCallback)
                editCallback(id);
        };

        addAndMakeVisible(newButton);
        newButton.onClick = [this] {
            if (editCallback)
                editCallback(0);
        };

        addAndMakeVisible(deleteButton);
        deleteButton.setColour(juce::TextButton::buttonColourId, theme::red.withAlpha(0.30f));
        deleteButton.onClick = [this] {
            if (const auto id = getSelectedSnapshotId()) {
                session.deleteSnapshot(id);
                refresh();
            }
        };

        refresh();
        setSize(580, 380);
    }

    ~Content() override {
        session.removeChangeListener(this);
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(theme::bgMain);
    }

    void resized() override {
        auto area = getLocalBounds().reduced(12);

        auto bottomBtns = area.removeFromBottom(28);
        newButton.setBounds(bottomBtns.removeFromLeft(110));
        bottomBtns.removeFromLeft(6);
        recallButton.setBounds(bottomBtns.removeFromLeft(74));
        bottomBtns.removeFromLeft(6);
        updateButton.setBounds(bottomBtns.removeFromLeft(110));
        bottomBtns.removeFromLeft(6);
        editScopeButton.setBounds(bottomBtns.removeFromLeft(96));
        bottomBtns.removeFromLeft(6);
        deleteButton.setBounds(bottomBtns.removeFromRight(76));

        area.removeFromBottom(8);
        auto renameRow = area.removeFromBottom(26);
        renameButton.setBounds(renameRow.removeFromRight(80));
        renameRow.removeFromRight(6);
        renameEditor.setBounds(renameRow);

        area.removeFromBottom(8);
        listBox.setBounds(area);
    }

private:
    void changeListenerCallback(juce::ChangeBroadcaster*) override {
        refresh();
    }

    void refresh() {
        snapshots = session.getSnapshots();
        listBox.updateContent();
        listBox.repaint();
        const bool hasSel = getSelectedSnapshotId() > 0;
        recallButton.setEnabled(hasSel);
        updateButton.setEnabled(hasSel);
        editScopeButton.setEnabled(hasSel);
        deleteButton.setEnabled(hasSel);
        renameButton.setEnabled(hasSel);
    }

    uint64_t getSelectedSnapshotId() const {
        const int row = listBox.getSelectedRow();
        if (row >= 0 && row < static_cast<int>(snapshots.size()))
            return snapshots[static_cast<size_t>(row)].snapshotId;
        return 0;
    }

    int getNumRows() override { return static_cast<int>(snapshots.size()); }

    void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override {
        if (row < 0 || row >= static_cast<int>(snapshots.size()))
            return;

        const auto& s = snapshots[static_cast<size_t>(row)];
        const bool active = (s.snapshotId == session.getActiveSnapshotId());

        if (selected)
            g.fillAll(theme::accent.withAlpha(0.25f));
        else if ((row & 1) == 1)
            g.fillAll(theme::bgSlot.withAlpha(0.35f));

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

        g.setColour(theme::textMuted);
        g.setFont(juce::Font(juce::FontOptions(11.5f)));
        g.drawText(summary, width - 230, 0, 222, height, juce::Justification::centredRight, true);

        g.setColour(active ? theme::accent : theme::textPrimary);
        g.setFont(juce::Font(juce::FontOptions(12.5f, active ? juce::Font::bold : juce::Font::plain)));
        const juce::String prefix = active ? juce::String::fromUTF8("\xe2\x97\x8f ") : juce::String();
        g.drawText(prefix + s.name, 8, 0, width - 246, height, juce::Justification::centredLeft, true);
    }

    void selectedRowsChanged(int lastRowSelected) override {
        const bool hasSel = (lastRowSelected >= 0 && lastRowSelected < static_cast<int>(snapshots.size()));
        recallButton.setEnabled(hasSel);
        updateButton.setEnabled(hasSel);
        editScopeButton.setEnabled(hasSel);
        deleteButton.setEnabled(hasSel);
        renameButton.setEnabled(hasSel);
        if (hasSel)
            renameEditor.setText(snapshots[static_cast<size_t>(lastRowSelected)].name, false);
    }

    void listBoxItemDoubleClicked(int row, const juce::MouseEvent&) override {
        if (row >= 0 && row < static_cast<int>(snapshots.size()))
            session.recallSnapshot(snapshots[static_cast<size_t>(row)].snapshotId);
    }

    SessionManager& session;
    std::function<void(uint64_t)> editCallback;
    std::function<void()> doneCallback;
    std::vector<SessionSnapshot> snapshots;

    juce::ListBox listBox;
    juce::TextEditor renameEditor;
    juce::TextButton renameButton{"Rename"};
    juce::TextButton newButton{"+ New Snapshot"};
    juce::TextButton recallButton{"Recall"};
    juce::TextButton updateButton{"Re-capture"};
    juce::TextButton editScopeButton{"Edit Scope..."};
    juce::TextButton deleteButton{"Delete"};
};

ManageSnapshotsDialog::ManageSnapshotsDialog(AudioEngine& engine,
                                             SessionManager& session,
                                             std::function<void(uint64_t)> onEditScope,
                                             std::function<void()> onClose)
    : DocumentWindow("Manage Session Snapshots",
                     theme::bgMain,
                     DocumentWindow::closeButton),
      closeCallback(std::move(onClose)) {
    setUsingNativeTitleBar(true);
    setContentOwned(new Content(engine, session, std::move(onEditScope), [this] {
                        if (closeCallback)
                            closeCallback();
                    }),
                    true);
    setResizable(true, true);
    setResizeLimits(480, 300, 1000, 800);
    centreWithSize(getWidth(), getHeight());
    setVisible(true);
    toFront(true);
}

void ManageSnapshotsDialog::closeButtonPressed() {
    if (closeCallback)
        closeCallback();
}

} // namespace plugit
