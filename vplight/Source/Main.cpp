// JUCE application entry point for the Violin Phase lighting shell.
#include "MainComponent.h"

#include <juce_gui_basics/juce_gui_basics.h>

namespace vplight {

class Application : public juce::JUCEApplication {
public:
    const juce::String getApplicationName() override { return "Violin Phase Lighting"; }
    const juce::String getApplicationVersion() override { return "0.1.0"; }
    bool moreThanOneInstanceAllowed() override { return false; }

    void initialise(const juce::String&) override { mainWindow_ = std::make_unique<MainWindow>(); }
    void shutdown() override { mainWindow_ = nullptr; }

private:
    class MainWindow : public juce::DocumentWindow {
    public:
        MainWindow()
            : juce::DocumentWindow("Violin Phase Lighting",
                                   juce::Colours::black,
                                   juce::DocumentWindow::allButtons) {
            setUsingNativeTitleBar(true);
            setContentOwned(new MainComponent(), true);
            setResizable(true, true);
            centreWithSize(getWidth(), getHeight());
            setVisible(true);
        }
        void closeButtonPressed() override {
            juce::JUCEApplication::getInstance()->systemRequestedQuit();
        }
    };

    std::unique_ptr<MainWindow> mainWindow_;
};

} // namespace vplight

START_JUCE_APPLICATION(vplight::Application)
