#include "SetListDialog.h"
#include <algorithm>

namespace plugit {

class SetListDialog::Content final : public juce::Component,
                                     private juce::ChangeListener,
                                     private juce::ListBoxModel {
public:
    Content(SessionManager& sess, MidiController& midiCtrl)
        : session(sess), midi(midiCtrl) {
        session.addChangeListener(this);
        midi.addChangeListener(this);
        setWantsKeyboardFocus(true);

        // Left pane controls
        addAndMakeVisible(prevCueButton);
        prevCueButton.onClick = [this] { session.firePreviousCue(); };

        addAndMakeVisible(fireCueButton);
        fireCueButton.setColour(juce::TextButton::buttonColourId, theme::accent.withAlpha(0.32f));
        fireCueButton.onClick = [this] {
            if (selectedCueId > 0)
                session.fireCue(selectedCueId);
        };

        addAndMakeVisible(nextCueButton);
        nextCueButton.onClick = [this] { session.fireNextCue(); };

        addAndMakeVisible(cueListBox);
        cueListBox.setModel(this);
        cueListBox.setRowHeight(28);

        addAndMakeVisible(addCueButton);
        addCueButton.onClick = [this] {
            SetListCue cue;
            cue.name = "Cue " + juce::String(session.getSetListCues().size() + 1);
            const uint64_t newId = session.addCue(cue);
            selectCueById(newId);
        };

        addAndMakeVisible(moveUpButton);
        moveUpButton.onClick = [this] {
            const int row = cueListBox.getSelectedRow();
            if (row > 0 && session.moveCue(row, row - 1))
                cueListBox.selectRow(row - 1);
        };

        addAndMakeVisible(moveDownButton);
        moveDownButton.onClick = [this] {
            const int row = cueListBox.getSelectedRow();
            if (row >= 0 && row + 1 < static_cast<int>(cues.size()) && session.moveCue(row, row + 1))
                cueListBox.selectRow(row + 1);
        };

        addAndMakeVisible(duplicateCueButton);
        duplicateCueButton.onClick = [this] {
            if (const auto* existing = session.findCue(selectedCueId)) {
                SetListCue copy = *existing;
                copy.cueId = 0;
                copy.name = existing->name + " Copy";
                copy.hotkeyDescription.clear();
                copy.midiBinding = {};
                const uint64_t newId = session.addCue(copy);
                selectCueById(newId);
            }
        };

        addAndMakeVisible(deleteCueButton);
        deleteCueButton.setColour(juce::TextButton::buttonColourId, theme::red.withAlpha(0.30f));
        deleteCueButton.onClick = [this] {
            if (selectedCueId > 0) {
                session.deleteCue(selectedCueId);
            }
        };

        // Right pane editor
        addAndMakeVisible(editorHeaderLabel);
        editorHeaderLabel.setFont(juce::Font(juce::FontOptions(12.5f, juce::Font::bold)));
        editorHeaderLabel.setColour(juce::Label::textColourId, theme::accent);

        addAndMakeVisible(cueNameLabel);
        addAndMakeVisible(cueNameEditor);
        cueNameEditor.onTextChange = [this] {
            if (updatingEditor || selectedCueId == 0)
                return;
            if (const auto* existing = session.findCue(selectedCueId)) {
                SetListCue updated = *existing;
                updated.name = cueNameEditor.getText();
                suppressFullReload = true;
                session.updateCue(selectedCueId, updated);
                suppressFullReload = false;
                cues = session.getSetListCues();
                cueListBox.repaint();
            }
        };

        addAndMakeVisible(hotkeyLabel);
        addAndMakeVisible(setHotkeyButton);
        setHotkeyButton.onClick = [this] { toggleHotkeyCapture(); };

        addAndMakeVisible(clearHotkeyButton);
        clearHotkeyButton.onClick = [this] {
            capturingHotkey = false;
            if (const auto* existing = session.findCue(selectedCueId)) {
                SetListCue updated = *existing;
                updated.hotkeyDescription.clear();
                session.updateCue(selectedCueId, updated);
            }
        };

        addAndMakeVisible(hotkeyValueLabel);
        hotkeyValueLabel.setColour(juce::Label::textColourId, theme::textMuted);

        addChildComponent(assignMidiButton);
        assignMidiButton.onClick = [this] { toggleMidiLearn(); };

        addChildComponent(clearMidiButton);
        clearMidiButton.onClick = [this] {
            if (learningMidi) {
                midi.cancelMidiLearn();
                learningMidi = false;
            }
            if (const auto* existing = session.findCue(selectedCueId)) {
                SetListCue updated = *existing;
                updated.midiBinding = {};
                session.updateCue(selectedCueId, updated);
            }
        };

        addChildComponent(midiValueLabel);
        midiValueLabel.setColour(juce::Label::textColourId, theme::textMuted);

        addAndMakeVisible(choicesViewport);
        choicesViewport.setViewedComponent(&choicesContainer, false);
        choicesViewport.setScrollBarsShown(true, false);

        refreshAll();
        setSize(860, 540);
    }

    ~Content() override {
        if (learningMidi)
            midi.cancelMidiLearn();
        session.removeChangeListener(this);
        midi.removeChangeListener(this);
    }

    void paint(juce::Graphics& g) override {
        g.fillAll(theme::bgMain);
    }

    void resized() override {
        auto area = getLocalBounds().reduced(12);

        auto leftPane = area.removeFromLeft(static_cast<int>(area.getWidth() * 0.42f));
        area.removeFromLeft(12);
        auto rightPane = area;

        // Left pane
        auto transportRow = leftPane.removeFromTop(28);
        prevCueButton.setBounds(transportRow.removeFromLeft(66));
        transportRow.removeFromLeft(6);
        nextCueButton.setBounds(transportRow.removeFromRight(66));
        transportRow.removeFromRight(6);
        fireCueButton.setBounds(transportRow);
        leftPane.removeFromTop(8);

        auto leftBottomRow = leftPane.removeFromBottom(28);
        addCueButton.setBounds(leftBottomRow.removeFromLeft(84));
        leftBottomRow.removeFromLeft(4);
        moveUpButton.setBounds(leftBottomRow.removeFromLeft(42));
        leftBottomRow.removeFromLeft(4);
        moveDownButton.setBounds(leftBottomRow.removeFromLeft(50));
        leftBottomRow.removeFromLeft(4);
        duplicateCueButton.setBounds(leftBottomRow.removeFromLeft(48));
        deleteCueButton.setBounds(leftBottomRow.removeFromRight(64));
        leftPane.removeFromBottom(8);

        cueListBox.setBounds(leftPane);

        // Right pane
        editorHeaderLabel.setBounds(rightPane.removeFromTop(22));
        rightPane.removeFromTop(8);

        auto nameRow = rightPane.removeFromTop(26);
        cueNameLabel.setBounds(nameRow.removeFromLeft(90));
        cueNameEditor.setBounds(nameRow);
        rightPane.removeFromTop(8);

        auto hkRow = rightPane.removeFromTop(26);
        hotkeyLabel.setBounds(hkRow.removeFromLeft(90));
        setHotkeyButton.setBounds(hkRow.removeFromLeft(110));
        hkRow.removeFromLeft(6);
        clearHotkeyButton.setBounds(hkRow.removeFromLeft(58));
        hkRow.removeFromLeft(8);
        hotkeyValueLabel.setBounds(hkRow);

        if (assignMidiButton.isVisible()) {
            rightPane.removeFromTop(6);
            auto midiRow = rightPane.removeFromTop(26);
            midiRow.removeFromLeft(90);
            assignMidiButton.setBounds(midiRow.removeFromLeft(132));
            midiRow.removeFromLeft(6);
            clearMidiButton.setBounds(midiRow.removeFromLeft(58));
            midiRow.removeFromLeft(8);
            midiValueLabel.setBounds(midiRow);
        }

        rightPane.removeFromTop(10);
        choicesViewport.setBounds(rightPane);
        layoutChoicesRows();
    }

    bool keyPressed(const juce::KeyPress& key) override {
        if (capturingHotkey) {
            if (key == juce::KeyPress::escapeKey) {
                capturingHotkey = false;
                refreshEditorOnly();
                return true;
            }
            const juce::String desc = key.getTextDescription();
            if (desc.isNotEmpty()) {
                capturingHotkey = false;
                if (const auto* existing = session.findCue(selectedCueId)) {
                    SetListCue updated = *existing;
                    updated.hotkeyDescription = desc;
                    session.updateCue(selectedCueId, updated);
                }
                return true;
            }
            return false;
        }

        if (!cueNameEditor.hasKeyboardFocus(true) && session.handleHotkey(key))
            return true;

        return false;
    }

private:
    struct GroupRow {
        uint64_t groupId = 0;
        std::vector<uint64_t> snapshotIds;
        std::unique_ptr<juce::Label> label;
        std::unique_ptr<juce::ComboBox> combo;
    };

    struct StandaloneRow {
        uint64_t snapshotId = 0;
        std::unique_ptr<juce::ToggleButton> toggle;
    };

    void changeListenerCallback(juce::ChangeBroadcaster* source) override {
        if (suppressFullReload)
            return;
        if (source == &midi) {
            if (!midi.isLearning())
                learningMidi = false;
        }
        refreshAll();
    }

    void toggleHotkeyCapture() {
        if (selectedCueId == 0)
            return;
        capturingHotkey = !capturingHotkey;
        if (capturingHotkey)
            grabKeyboardFocus();
        refreshEditorOnly();
    }

    void toggleMidiLearn() {
        if (!midi.isMidiEnabled() || selectedCueId == 0)
            return;

        if (learningMidi) {
            midi.cancelMidiLearn();
            learningMidi = false;
            refreshEditorOnly();
            return;
        }

        const uint64_t targetCueId = selectedCueId;
        learningMidi = true;
        refreshEditorOnly();

        juce::Component::SafePointer<Content> safeThis(this);
        midi.startMidiLearn([safeThis, targetCueId](MidiNoteBinding learned) {
            if (safeThis == nullptr)
                return;
            safeThis->learningMidi = false;
            if (const auto* existing = safeThis->session.findCue(targetCueId)) {
                SetListCue updated = *existing;
                updated.midiBinding = learned;
                safeThis->session.updateCue(targetCueId, updated);
            } else {
                safeThis->refreshAll();
            }
        });
    }

    void selectCueById(uint64_t cueId) {
        selectedCueId = cueId;
        for (size_t i = 0; i < cues.size(); ++i) {
            if (cues[i].cueId == cueId) {
                cueListBox.selectRow(static_cast<int>(i));
                break;
            }
        }
        refreshEditorOnly();
    }

    void refreshAll() {
        cues = session.getSetListCues();
        cueListBox.updateContent();

        if (selectedCueId == 0 && !cues.empty())
            selectedCueId = cues.front().cueId;
        else if (session.findCue(selectedCueId) == nullptr)
            selectedCueId = cues.empty() ? 0 : cues.front().cueId;

        int rowToSelect = -1;
        for (size_t i = 0; i < cues.size(); ++i) {
            if (cues[i].cueId == selectedCueId) {
                rowToSelect = static_cast<int>(i);
                break;
            }
        }
        if (rowToSelect >= 0)
            cueListBox.selectRow(rowToSelect, false, false);

        cueListBox.repaint();
        refreshEditorOnly();
    }

    void refreshEditorOnly() {
        updatingEditor = true;
        const auto* cue = session.findCue(selectedCueId);
        const bool hasCue = (cue != nullptr);

        fireCueButton.setEnabled(hasCue);
        prevCueButton.setEnabled(!cues.empty());
        nextCueButton.setEnabled(!cues.empty());
        duplicateCueButton.setEnabled(hasCue);
        deleteCueButton.setEnabled(hasCue);

        const int selRow = cueListBox.getSelectedRow();
        moveUpButton.setEnabled(hasCue && selRow > 0);
        moveDownButton.setEnabled(hasCue && selRow >= 0 && selRow + 1 < static_cast<int>(cues.size()));

        cueNameEditor.setEnabled(hasCue);
        setHotkeyButton.setEnabled(hasCue);
        clearHotkeyButton.setEnabled(hasCue && cue->hotkeyDescription.isNotEmpty());

        if (!hasCue) {
            editorHeaderLabel.setText("CUE CONFIGURATION (Click '+ Add Cue' to begin)", juce::dontSendNotification);
            cueNameEditor.setText("", false);
            hotkeyValueLabel.setText("None", juce::dontSendNotification);
            setHotkeyButton.setButtonText("Set Hotkey");
        } else {
            editorHeaderLabel.setText("CUE CONFIGURATION: " + cue->name, juce::dontSendNotification);
            if (!cueNameEditor.hasKeyboardFocus(true))
                cueNameEditor.setText(cue->name, false);

            setHotkeyButton.setButtonText(capturingHotkey ? "Press Key..." : "Set Hotkey");
            setHotkeyButton.setColour(juce::TextButton::buttonColourId,
                                      capturingHotkey ? theme::amber.withAlpha(0.35f) : theme::bgControl);
            hotkeyValueLabel.setText(cue->hotkeyDescription.isNotEmpty() ? cue->hotkeyDescription : "None",
                                     juce::dontSendNotification);
        }

        const bool midiOn = midi.isMidiEnabled();
        assignMidiButton.setVisible(midiOn);
        clearMidiButton.setVisible(midiOn);
        midiValueLabel.setVisible(midiOn);
        if (midiOn) {
            assignMidiButton.setEnabled(hasCue);
            assignMidiButton.setButtonText(learningMidi ? "Listening..." : "Assign MIDI Note");
            assignMidiButton.setColour(juce::TextButton::buttonColourId,
                                       learningMidi ? theme::amber.withAlpha(0.35f) : theme::bgControl);
            const bool hasBinding = (hasCue && cue->midiBinding.isValid());
            clearMidiButton.setEnabled(hasBinding || learningMidi);
            midiValueLabel.setText(hasCue ? cue->midiBinding.toDisplayString() : "None",
                                   juce::dontSendNotification);
        }

        rebuildChoiceControls(cue);
        updatingEditor = false;
        resized();
    }

    void rebuildChoiceControls(const SetListCue* cue) {
        groupRows.clear();
        standaloneRows.clear();
        choicesContainer.removeAllChildren();
        groupsHeaderLabel.reset();
        standaloneHeaderLabel.reset();
        emptyHintLabel.reset();

        if (cue == nullptr)
            return;

        const auto groups = session.getSnapshotGroups();
        const auto standalone = session.getSnapshotsInGroup(0);

        if (groups.empty() && standalone.empty()) {
            emptyHintLabel = std::make_unique<juce::Label>(
                "",
                "No Snapshot Groups or Standalone Snapshots exist yet.\nCreate them from the top-right Snapshots menu.");
            emptyHintLabel->setColour(juce::Label::textColourId, theme::textMuted);
            emptyHintLabel->setJustificationType(juce::Justification::centredLeft);
            choicesContainer.addAndMakeVisible(*emptyHintLabel);
            return;
        }

        if (!groups.empty()) {
            groupsHeaderLabel = std::make_unique<juce::Label>("", "SNAPSHOT GROUPS (One snapshot per group)");
            groupsHeaderLabel->setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::bold)));
            groupsHeaderLabel->setColour(juce::Label::textColourId, theme::accent);
            choicesContainer.addAndMakeVisible(*groupsHeaderLabel);

            for (const auto& g : groups) {
                auto gr = std::make_unique<GroupRow>();
                gr->groupId = g.groupId;

                gr->label = std::make_unique<juce::Label>("", g.name);
                gr->label->setFont(juce::Font(juce::FontOptions(12.5f, juce::Font::bold)));
                choicesContainer.addAndMakeVisible(*gr->label);

                gr->combo = std::make_unique<juce::ComboBox>();
                gr->combo->addItem("(Leave Unchanged)", 1);

                uint64_t chosenSnapId = 0;
                if (auto it = cue->groupSnapshotChoices.find(g.groupId); it != cue->groupSnapshotChoices.end())
                    chosenSnapId = it->second;

                int selectId = 1;
                const auto children = session.getSnapshotsInGroup(g.groupId);
                for (size_t i = 0; i < children.size(); ++i) {
                    const int itemId = 100 + static_cast<int>(i);
                    gr->snapshotIds.push_back(children[i].snapshotId);
                    gr->combo->addItem(children[i].name, itemId);
                    if (children[i].snapshotId == chosenSnapId)
                        selectId = itemId;
                }
                gr->combo->setSelectedId(selectId, juce::dontSendNotification);

                auto* grPtr = gr.get();
                gr->combo->onChange = [this, grPtr] {
                    if (updatingEditor || selectedCueId == 0)
                        return;
                    if (const auto* existing = session.findCue(selectedCueId)) {
                        SetListCue updated = *existing;
                        const int sel = grPtr->combo->getSelectedId();
                        if (sel == 1) {
                            updated.groupSnapshotChoices.erase(grPtr->groupId);
                        } else {
                            const int idx = sel - 100;
                            if (idx >= 0 && idx < static_cast<int>(grPtr->snapshotIds.size()))
                                updated.groupSnapshotChoices[grPtr->groupId] = grPtr->snapshotIds[static_cast<size_t>(idx)];
                        }
                        session.updateCue(selectedCueId, updated);
                    }
                };
                choicesContainer.addAndMakeVisible(*gr->combo);
                groupRows.push_back(std::move(gr));
            }
        }

        if (!standalone.empty()) {
            standaloneHeaderLabel = std::make_unique<juce::Label>("", "UNGROUPED SNAPSHOTS");
            standaloneHeaderLabel->setFont(juce::Font(juce::FontOptions(11.5f, juce::Font::bold)));
            standaloneHeaderLabel->setColour(juce::Label::textColourId, theme::accent);
            choicesContainer.addAndMakeVisible(*standaloneHeaderLabel);

            for (const auto& s : standalone) {
                auto sr = std::make_unique<StandaloneRow>();
                sr->snapshotId = s.snapshotId;
                sr->toggle = std::make_unique<juce::ToggleButton>(s.name);
                const bool checked = std::find(cue->standaloneSnapshotIds.begin(),
                                               cue->standaloneSnapshotIds.end(),
                                               s.snapshotId) != cue->standaloneSnapshotIds.end();
                sr->toggle->setToggleState(checked, juce::dontSendNotification);

                auto* srPtr = sr.get();
                sr->toggle->onClick = [this, srPtr] {
                    if (updatingEditor || selectedCueId == 0)
                        return;
                    if (const auto* existing = session.findCue(selectedCueId)) {
                        SetListCue updated = *existing;
                        auto& vec = updated.standaloneSnapshotIds;
                        vec.erase(std::remove(vec.begin(), vec.end(), srPtr->snapshotId), vec.end());
                        if (srPtr->toggle->getToggleState())
                            vec.push_back(srPtr->snapshotId);
                        session.updateCue(selectedCueId, updated);
                    }
                };
                choicesContainer.addAndMakeVisible(*sr->toggle);
                standaloneRows.push_back(std::move(sr));
            }
        }
    }

    void layoutChoicesRows() {
        const int w = std::max(260, choicesViewport.getMaximumVisibleWidth());
        int y = 4;

        if (emptyHintLabel != nullptr) {
            emptyHintLabel->setBounds(6, y, w - 12, 48);
            y += 56;
        }

        if (groupsHeaderLabel != nullptr) {
            groupsHeaderLabel->setBounds(4, y, w - 8, 20);
            y += 24;
            for (auto& gr : groupRows) {
                gr->label->setBounds(8, y, 150, 26);
                gr->combo->setBounds(164, y, std::max(120, w - 172), 26);
                y += 32;
            }
            y += 8;
        }

        if (standaloneHeaderLabel != nullptr) {
            standaloneHeaderLabel->setBounds(4, y, w - 8, 20);
            y += 24;
            for (auto& sr : standaloneRows) {
                sr->toggle->setBounds(8, y, w - 16, 24);
                y += 28;
            }
        }

        choicesContainer.setSize(w, std::max(y, choicesViewport.getHeight()));
    }

    // ListBoxModel
    int getNumRows() override { return static_cast<int>(cues.size()); }

    void paintListBoxItem(int rowNumber, juce::Graphics& g, int width, int height, bool selected) override {
        if (rowNumber < 0 || rowNumber >= static_cast<int>(cues.size()))
            return;

        const auto& c = cues[static_cast<size_t>(rowNumber)];
        const bool isLive = (c.cueId == session.getActiveCueId());

        if (selected)
            g.fillAll(theme::accent.withAlpha(0.25f));
        else if ((rowNumber & 1) == 1)
            g.fillAll(theme::bgSlot.withAlpha(0.35f));

        juce::StringArray tags;
        if (c.hotkeyDescription.isNotEmpty())
            tags.add(c.hotkeyDescription);
        if (c.midiBinding.isValid())
            tags.add("MIDI " + c.midiBinding.toDisplayString());
        const juce::String tagText = tags.joinIntoString(" | ");

        if (tagText.isNotEmpty()) {
            g.setColour(theme::textMuted);
            g.setFont(juce::Font(juce::FontOptions(11.0f)));
            g.drawText(tagText, width - 160, 0, 152, height, juce::Justification::centredRight, true);
        }

        const juce::String idxPrefix = juce::String(rowNumber + 1).paddedLeft('0', 2) + ". ";
        const juce::String dot = isLive ? juce::String::fromUTF8("\xe2\x97\x8f ") : juce::String();
        g.setColour(isLive ? theme::accent : theme::textPrimary);
        g.setFont(juce::Font(juce::FontOptions(12.5f, isLive ? juce::Font::bold : juce::Font::plain)));
        g.drawText(dot + idxPrefix + c.name, 8, 0, width - (tagText.isNotEmpty() ? 168 : 16), height,
                   juce::Justification::centredLeft, true);
    }

    void selectedRowsChanged(int lastRowSelected) override {
        if (lastRowSelected >= 0 && lastRowSelected < static_cast<int>(cues.size())) {
            const uint64_t newId = cues[static_cast<size_t>(lastRowSelected)].cueId;
            if (newId != selectedCueId) {
                selectedCueId = newId;
                capturingHotkey = false;
                if (learningMidi) {
                    midi.cancelMidiLearn();
                    learningMidi = false;
                }
                refreshEditorOnly();
            }
        }
    }

    void listBoxItemDoubleClicked(int rowNumber, const juce::MouseEvent&) override {
        if (rowNumber >= 0 && rowNumber < static_cast<int>(cues.size()))
            session.fireCue(cues[static_cast<size_t>(rowNumber)].cueId);
    }

    SessionManager& session;
    MidiController& midi;
    std::vector<SetListCue> cues;
    uint64_t selectedCueId = 0;

    bool updatingEditor = false;
    bool suppressFullReload = false;
    bool capturingHotkey = false;
    bool learningMidi = false;

    juce::TextButton prevCueButton{"< Prev"};
    juce::TextButton fireCueButton{"Fire Cue"};
    juce::TextButton nextCueButton{"Next >"};
    juce::ListBox cueListBox;
    juce::TextButton addCueButton{"+ Add Cue"};
    juce::TextButton moveUpButton{"Up"};
    juce::TextButton moveDownButton{"Down"};
    juce::TextButton duplicateCueButton{"Dup"};
    juce::TextButton deleteCueButton{"Delete"};

    juce::Label editorHeaderLabel;
    juce::Label cueNameLabel{"", "Cue Name:"};
    juce::TextEditor cueNameEditor;
    juce::Label hotkeyLabel{"", "Hotkey:"};
    juce::TextButton setHotkeyButton{"Set Hotkey"};
    juce::TextButton clearHotkeyButton{"Clear"};
    juce::Label hotkeyValueLabel;
    juce::TextButton assignMidiButton{"Assign MIDI Note"};
    juce::TextButton clearMidiButton{"Clear"};
    juce::Label midiValueLabel;

    juce::Viewport choicesViewport;
    juce::Component choicesContainer;
    std::unique_ptr<juce::Label> groupsHeaderLabel;
    std::unique_ptr<juce::Label> standaloneHeaderLabel;
    std::unique_ptr<juce::Label> emptyHintLabel;
    std::vector<std::unique_ptr<GroupRow>> groupRows;
    std::vector<std::unique_ptr<StandaloneRow>> standaloneRows;
};

SetListDialog::SetListDialog(SessionManager& session,
                             MidiController& midi,
                             std::function<void()> onClose)
    : DocumentWindow("PlugitLive Set List",
                     theme::bgMain,
                     DocumentWindow::closeButton),
      closeCallback(std::move(onClose)) {
    setUsingNativeTitleBar(true);
    setContentOwned(new Content(session, midi), true);
    setResizable(true, true);
    setResizeLimits(680, 420, 1400, 1000);
    centreWithSize(getWidth(), getHeight());
    setVisible(true);
    toFront(true);
}

void SetListDialog::closeButtonPressed() {
    if (closeCallback)
        closeCallback();
}

} // namespace plugit
