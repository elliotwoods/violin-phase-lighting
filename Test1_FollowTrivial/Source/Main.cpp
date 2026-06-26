// JUCE application entry point for Test1_FollowTrivial.
#include "MainComponent.h"
#include "SelfTest.h"

#include <juce_gui_basics/juce_gui_basics.h>

namespace vplight {

class Application : public juce::JUCEApplication {
public:
    const juce::String getApplicationName() override { return "Test1 Follow Trivial"; }
    const juce::String getApplicationVersion() override { return "0.1.0"; }
    bool moreThanOneInstanceAllowed() override { return false; }

    void initialise(const juce::String& commandLine) override {
        // Headless self-test mode:  --selftest <outfile>  (runs checks, writes a
        // report, quits without opening a window). See SelfTest.h.
        juce::ArgumentList args(getApplicationName(), commandLine);
        if (commandLine.contains("--selftest")) {
            juce::String out = args.containsOption("--selftest")
                                   ? args.getValueForOption("--selftest")
                                   : commandLine.fromFirstOccurrenceOf("--selftest", false, false)
                                         .trim();
            out = out.trim().unquoted();
            if (out.isEmpty())
                out = "selftest.log";
            const int rc = selftest::run(out.toStdString());
            setApplicationReturnValue(rc);
            quit();
            return;
        }
        mainWindow_ = std::make_unique<MainWindow>();
    }
    void shutdown() override { mainWindow_ = nullptr; }

private:
    class MainWindow : public juce::DocumentWindow {
    public:
        MainWindow()
            : juce::DocumentWindow("Test1 Follow Trivial", juce::Colours::black,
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
