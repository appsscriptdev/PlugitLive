#pragma once

#include "LookAndFeel.h"
#include "../midi/MidiController.h"
#include "../session/SessionManager.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>

namespace plugit {

/**
 * Pop-out Cue Set List window allowing users to build an ordered list of
 * cues, choose one snapshot per Snapshot Group plus any ungrouped snapshots,
 * and assign custom hotkeys or MIDI note triggers (when MIDI is enabled).
 */
class SetListDialog final : public juce::DocumentWindow {
public:
    SetListDialog(SessionManager& session,
                  MidiController& midi,
                  std::function<void()> onClose);

    void closeButtonPressed() override;

private:
    class Content;
    std::function<void()> closeCallback;
};

} // namespace plugit
