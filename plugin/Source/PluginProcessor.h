#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_extra/juce_gui_extra.h>
#include "h3500_core.h"

// The plugin: the emulated unit as a stereo effect. ROMs come from a folder the user picks once (remembered
// for all projects); the project keeps the unit's battery RAM (current program, user programs, setup).
class H3500Processor : public juce::AudioProcessor, private juce::HighResolutionTimer {
public:
    H3500Processor();
    ~H3500Processor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "H3500 compatible"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 10.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    // ---- for the editor (message thread)
    h3500plug::Core core;
    juce::String romFolder, romMissing, romNote;
    std::atomic<int> generation{0};             // counts (re)starts of the unit; the web editor reconnects on change
    bool loadRomFolder(const juce::File& dir);  // remembers the folder for next time when it works
    juce::var statusObject() const;
    std::function<void()> onStatusChanged;      // set by the editor while it is open

private:
    void hiResTimerCallback() override;          // keeps the unit running while the host does not call processBlock
    void startUnit();
    static juce::PropertiesFile& settings();

    double rate = 48000.0;
    std::vector<uint8_t> pendingNvram;           // battery RAM from the project, used at the next start
    std::vector<float> scratchL, scratchR;
    juce::uint32 lastTick = 0;
    double loadAvg = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(H3500Processor)
};
