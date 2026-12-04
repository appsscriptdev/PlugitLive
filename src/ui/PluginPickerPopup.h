#pragma once

#include "LookAndFeel.h"
#include "../plugins/PluginCacheManager.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <map>
#include <memory>

namespace plugit {

class PluginSearchBox final : public juce::Component,
                              private juce::TextEditor::Listener,
                              private juce::ListBoxModel {
public:
    using SelectCallback = std::function<void(const juce::PluginDescription*)>;

    PluginSearchBox(juce::Array<juce::PluginDescription> plugins,
                    bool hasExistingPlugin,
                    SelectCallback onSelect)
        : allPlugins(std::move(plugins)),
          showClear(hasExistingPlugin),
          selectCallback(std::move(onSelect)) {
        addAndMakeVisible(searchBox);
        searchBox.setTextToShowWhenEmpty("Type plugin or vendor name...", theme::textMuted);
        searchBox.addListener(this);

        if (showClear) {
            addAndMakeVisible(clearButton);
            clearButton.setButtonText("Clear Slot");
            clearButton.onClick = [this] {
                if (auto* callout = findParentComponentOfClass<juce::CallOutBox>())
                    callout->dismiss();
                if (selectCallback)
                    selectCallback(nullptr);
            };
        }

        addAndMakeVisible(listBox);
        listBox.setModel(this);
        listBox.setRowHeight(24);

        rebuildFilteredList();
        setSize(340, 360);
    }

    void resized() override {
        auto area = getLocalBounds().reduced(8);
        auto topRow = area.removeFromTop(28);
        if (showClear) {
            clearButton.setBounds(topRow.removeFromRight(80));
            topRow.removeFromRight(6);
        }
        searchBox.setBounds(topRow);
        area.removeFromTop(6);
        listBox.setBounds(area);
    }

    void parentHierarchyChanged() override {
        if (isShowing())
            searchBox.grabKeyboardFocus();
    }

    int getNumRows() override { return filtered.size(); }

    void paintListBoxItem(int rowNumber, juce::Graphics& g, int width, int height, bool rowIsSelected) override {
        if (rowNumber < 0 || rowNumber >= filtered.size())
            return;

        if (rowIsSelected)
            g.fillAll(theme::accent.withAlpha(0.25f));
        else if ((rowNumber & 1) == 1)
            g.fillAll(theme::bgSlot.withAlpha(0.35f));

        const auto& desc = filtered.getReference(rowNumber);
        const bool isAu = desc.pluginFormatName.containsIgnoreCase("AudioUnit");
        const juce::String tag = isAu ? "AU" : "VST3";

        g.setColour(isAu ? theme::accent : theme::green);
        g.setFont(juce::Font(juce::FontOptions(10.5f, juce::Font::bold)));
        g.drawText(tag, width - 46, 0, 40, height, juce::Justification::centredRight, false);

        g.setColour(theme::textPrimary);
        g.setFont(juce::Font(juce::FontOptions(12.5f)));
        const juce::String label = desc.name + juce::String::fromUTF8("  \xe2\x80\x94  ") + desc.manufacturerName;
        g.drawText(label, 8, 0, width - 58, height, juce::Justification::centredLeft, true);
    }

    void listBoxItemClicked(int row, const juce::MouseEvent&) override {
        selectRow(row);
    }

    void returnKeyPressed(int row) override {
        selectRow(row);
    }

private:
    void textEditorTextChanged(juce::TextEditor&) override {
        rebuildFilteredList();
    }

    void textEditorReturnKeyPressed(juce::TextEditor&) override {
        if (!filtered.isEmpty())
            selectRow(0);
    }

    void rebuildFilteredList() {
        filtered.clear();
        const juce::String q = searchBox.getText().trim();
        for (const auto& d : allPlugins) {
            if (q.isEmpty() ||
                d.name.containsIgnoreCase(q) ||
                d.manufacturerName.containsIgnoreCase(q) ||
                d.pluginFormatName.containsIgnoreCase(q)) {
                filtered.add(d);
            }
        }
        listBox.updateContent();
        if (!filtered.isEmpty())
            listBox.selectRow(0);
    }

    void selectRow(int row) {
        if (row < 0 || row >= filtered.size())
            return;
        const juce::PluginDescription chosen = filtered.getReference(row);
        if (auto* callout = findParentComponentOfClass<juce::CallOutBox>())
            callout->dismiss();
        if (selectCallback)
            selectCallback(&chosen);
    }

    juce::Array<juce::PluginDescription> allPlugins;
    juce::Array<juce::PluginDescription> filtered;
    bool showClear = false;
    SelectCallback selectCallback;

    juce::TextEditor searchBox;
    juce::TextButton clearButton;
    juce::ListBox listBox;
};

class PluginPickerPopup {
public:
    static void show(juce::Component* anchor,
                     PluginCacheManager& cache,
                     bool hasExistingPlugin,
                     std::function<void(const juce::PluginDescription*)> onSelect) {
        if (anchor == nullptr)
            return;

        auto plugins = cache.getCachedPluginsSnapshot();
        juce::PopupMenu menu;

        constexpr int kSearchId = 1;
        constexpr int kClearId = 2;
        constexpr int kFirstPluginId = 100;

        menu.addItem(kSearchId, "Search All Plugins (" + juce::String(plugins.size()) + ")...");
        if (hasExistingPlugin)
            menu.addItem(kClearId, "Clear Slot (Bypass/Empty)");

        if (plugins.isEmpty()) {
            menu.addSeparator();
            menu.addItem(99, cache.isScanning() ? "Scanning AU & VST3 plugins..." : "No cached plugins (Scan in Settings)",
                         false, false);
        } else {
            menu.addSeparator();
            std::map<juce::String, juce::PopupMenu> auByVendor;
            std::map<juce::String, juce::PopupMenu> vst3ByVendor;

            for (int i = 0; i < plugins.size(); ++i) {
                const auto& desc = plugins.getReference(i);
                const juce::String vendor = desc.manufacturerName.isNotEmpty() ? desc.manufacturerName : "Other";
                const int itemId = kFirstPluginId + i;
                if (desc.pluginFormatName.containsIgnoreCase("AudioUnit"))
                    auByVendor[vendor].addItem(itemId, desc.name);
                else
                    vst3ByVendor[vendor].addItem(itemId, desc.name);
            }

            if (!auByVendor.empty()) {
                juce::PopupMenu auMenu;
                for (auto& [vendor, sub] : auByVendor)
                    auMenu.addSubMenu(vendor, sub);
                menu.addSubMenu("AudioUnit (AU)", auMenu);
            }

            if (!vst3ByVendor.empty()) {
                juce::PopupMenu vstMenu;
                for (auto& [vendor, sub] : vst3ByVendor)
                    vstMenu.addSubMenu(vendor, sub);
                menu.addSubMenu("VST3", vstMenu);
            }
        }

        juce::Component::SafePointer<juce::Component> safeAnchor(anchor);
        menu.showMenuAsync(
            juce::PopupMenu::Options().withTargetComponent(anchor).withMinimumWidth(220),
            [safeAnchor, plugins, hasExistingPlugin, onSelect](int chosenId) {
                if (chosenId == 0)
                    return;
                if (chosenId == kClearId) {
                    if (onSelect)
                        onSelect(nullptr);
                    return;
                }
                if (chosenId == kSearchId) {
                    if (safeAnchor != nullptr) {
                        auto box = std::make_unique<PluginSearchBox>(plugins, hasExistingPlugin, onSelect);
                        juce::CallOutBox::launchAsynchronously(
                            std::move(box),
                            safeAnchor->getScreenBounds(),
                            nullptr);
                    }
                    return;
                }
                const int idx = chosenId - kFirstPluginId;
                if (idx >= 0 && idx < plugins.size() && onSelect) {
                    const auto chosen = plugins.getReference(idx);
                    onSelect(&chosen);
                }
            });
    }
};

} // namespace plugit
