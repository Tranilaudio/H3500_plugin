#pragma once
#include "PluginProcessor.h"

// The window: the same web editor as for the hardware unit, in a web view. It talks to the plugin's own
// emulated unit with the firmware's protocol; the bytes travel as base64 strings in JUCE web-view events.
class H3500Editor : public juce::AudioProcessorEditor, private juce::Timer {
public:
    explicit H3500Editor(H3500Processor&);
    ~H3500Editor() override;
    void resized() override { web.setBounds(getLocalBounds()); }

private:
    void timerCallback() override;               // unit -> editor bytes
    void sendStatus();
    void sendLibrary();
    static juce::File libraryFile();   // the editor's snapshot library, shared by all projects
    void pickRoms();
    void saveFile(const juce::String& name, const juce::String& base64);
    std::optional<juce::WebBrowserComponent::Resource> resource(const juce::String& url);

    H3500Processor& proc;
    juce::WebBrowserComponent web;
    std::unique_ptr<juce::FileChooser> chooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(H3500Editor)
};
