#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace plugit {

namespace theme {
inline const juce::Colour bgMain       {0xff14171c};
inline const juce::Colour bgTopBar     {0xff191d24};
inline const juce::Colour bgStrip      {0xff1d222b};
inline const juce::Colour bgSlot       {0xff262c37};
inline const juce::Colour bgControl    {0xff2e3543};
inline const juce::Colour border       {0xff363e4f};
inline const juce::Colour textPrimary  {0xfff1f5f9};
inline const juce::Colour textMuted    {0xff94a3b8};
inline const juce::Colour accent       {0xff38bdf8};
inline const juce::Colour green        {0xff22c55e};
inline const juce::Colour amber        {0xfff59e0b};
inline const juce::Colour red          {0xffef4444};
} // namespace theme

class StudioLookAndFeel final : public juce::LookAndFeel_V4 {
public:
    StudioLookAndFeel() {
        setColour(juce::ResizableWindow::backgroundColourId, theme::bgMain);
        setColour(juce::TextButton::buttonColourId, theme::bgControl);
        setColour(juce::TextButton::buttonOnColourId, theme::accent.withAlpha(0.28f));
        setColour(juce::TextButton::textColourOffId, theme::textPrimary);
        setColour(juce::TextButton::textColourOnId, theme::textPrimary);
        setColour(juce::ComboBox::backgroundColourId, theme::bgControl);
        setColour(juce::ComboBox::textColourId, theme::textPrimary);
        setColour(juce::ComboBox::outlineColourId, theme::border);
        setColour(juce::ComboBox::arrowColourId, theme::textMuted);
        setColour(juce::PopupMenu::backgroundColourId, theme::bgStrip);
        setColour(juce::PopupMenu::textColourId, theme::textPrimary);
        setColour(juce::PopupMenu::highlightedBackgroundColourId, theme::accent.withAlpha(0.25f));
        setColour(juce::PopupMenu::highlightedTextColourId, theme::textPrimary);
        setColour(juce::Label::textColourId, theme::textPrimary);
        setColour(juce::Slider::backgroundColourId, theme::bgMain);
        setColour(juce::Slider::trackColourId, theme::accent);
        setColour(juce::Slider::thumbColourId, theme::textPrimary);
        setColour(juce::TextEditor::backgroundColourId, theme::bgMain);
        setColour(juce::TextEditor::textColourId, theme::textPrimary);
        setColour(juce::TextEditor::outlineColourId, theme::border);
        setColour(juce::ListBox::backgroundColourId, theme::bgStrip);
    }

    void drawButtonBackground(juce::Graphics& g,
                              juce::Button& button,
                              const juce::Colour& backgroundColour,
                              bool shouldDrawButtonAsHighlighted,
                              bool shouldDrawButtonAsDown) override {
        auto bounds = button.getLocalBounds().toFloat().reduced(0.5f);
        auto base = backgroundColour;

        if (!button.isEnabled())
            base = base.withAlpha(0.4f);
        else if (shouldDrawButtonAsDown)
            base = base.brighter(0.18f);
        else if (shouldDrawButtonAsHighlighted)
            base = base.brighter(0.10f);

        g.setColour(base);
        g.fillRoundedRectangle(bounds, 4.0f);

        g.setColour(button.getToggleState() ? theme::accent : theme::border);
        g.drawRoundedRectangle(bounds, 4.0f, 1.0f);
    }

    void drawComboBox(juce::Graphics& g,
                      int width,
                      int height,
                      bool isButtonDown,
                      int,
                      int,
                      int,
                      int,
                      juce::ComboBox& box) override {
        auto bounds = juce::Rectangle<float>(0.5f, 0.5f, static_cast<float>(width) - 1.0f, static_cast<float>(height) - 1.0f);
        g.setColour(isButtonDown ? theme::bgControl.brighter(0.1f) : theme::bgControl);
        g.fillRoundedRectangle(bounds, 4.0f);
        g.setColour(theme::border);
        g.drawRoundedRectangle(bounds, 4.0f, 1.0f);

        juce::Path arrow;
        const float cx = static_cast<float>(width) - 12.0f;
        const float cy = static_cast<float>(height) * 0.5f;
        arrow.addTriangle(cx - 3.5f, cy - 2.0f, cx + 3.5f, cy - 2.0f, cx, cy + 2.5f);
        g.setColour(box.isEnabled() ? theme::textMuted : theme::textMuted.withAlpha(0.4f));
        g.fillPath(arrow);
    }

    juce::Font getComboBoxFont(juce::ComboBox&) override {
        return juce::Font(juce::FontOptions(12.0f));
    }

    juce::Font getTextButtonFont(juce::TextButton&, int buttonHeight) override {
        return juce::Font(juce::FontOptions(juce::jmin(12.5f, static_cast<float>(buttonHeight) * 0.56f)));
    }
};

} // namespace plugit
