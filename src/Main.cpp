#include "ui/MainComponent.h"

class PlugitLiveApplication final : public juce::JUCEApplication {
public:
    const juce::String getApplicationName() override { return "PlugitLive"; }
    const juce::String getApplicationVersion() override { return "0.1.0"; }
    bool moreThanOneInstanceAllowed() override { return false; }

    void initialise(const juce::String&) override {
        mainWindow = std::make_unique<MainWindow>(getApplicationName());
    }

    void shutdown() override {
        if (mainWindow != nullptr)
            mainWindow->prepareForQuit();
        mainWindow.reset();
    }

    void systemRequestedQuit() override {
        if (mainWindow != nullptr)
            mainWindow->prepareForQuit();
        quit();
    }

private:
    class MainWindow final : public juce::DocumentWindow {
    public:
        explicit MainWindow(const juce::String& name)
            : DocumentWindow(name,
                             plugit::theme::bgMain,
                             DocumentWindow::allButtons) {
            setUsingNativeTitleBar(true);
            content = new plugit::MainComponent();
            setContentOwned(content, true);
            setResizable(true, true);
            setResizeLimits(820, 480, 4096, 2160);
            centreWithSize(getWidth(), getHeight());
            setVisible(true);
        }

        void prepareForQuit() {
            if (content != nullptr)
                content->prepareForQuit();
        }

        void closeButtonPressed() override {
            prepareForQuit();
            juce::JUCEApplication::getInstance()->systemRequestedQuit();
        }

    private:
        plugit::MainComponent* content = nullptr;
    };

    std::unique_ptr<MainWindow> mainWindow;
};

START_JUCE_APPLICATION(PlugitLiveApplication)
