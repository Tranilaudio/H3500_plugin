#include "PluginProcessor.h"
#include "PluginEditor.h"

H3500Processor::H3500Processor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)) {
    romFolder = settings().getValue("romFolder");
    if (romFolder.isNotEmpty()) loadRomFolder(juce::File(romFolder));
    else romMissing = "choose the folder with your ROM files";
    lastTick = juce::Time::getMillisecondCounter();
    startTimer(10);
}

H3500Processor::~H3500Processor() { stopTimer(); core.stop(); }

juce::PropertiesFile& H3500Processor::settings() {
    static juce::PropertiesFile file([] {
        juce::PropertiesFile::Options o;
        o.applicationName = "H3500 compatible";
        o.filenameSuffix = ".settings";
        o.folderName = "H3500 compatible";
        o.osxLibrarySubFolder = "Application Support";
        return o;
    }());
    return file;
}

// all files in the folder (and its subfolders) that look like one of the ROMs or PROMs
bool H3500Processor::loadRomFolder(const juce::File& dir) {
    if (!dir.isDirectory()) { romMissing = "the ROM folder " + dir.getFullPathName() + " is not there any more"; return false; }
    h3500plug::RomSet r;
    for (const auto& e : juce::RangedDirectoryIterator(dir, true, "*", juce::File::findFiles)) {
        const auto& f = e.getFile();
        if (f.getSize() > 0x80000 || f.getSize() < 32) continue;
        juce::MemoryBlock mb;
        if (!f.loadFileAsData(mb)) continue;
        std::vector<uint8_t> b((const uint8_t*)mb.getData(), (const uint8_t*)mb.getData() + mb.getSize());
        r.add(f.getFileName().toStdString(), b);
    }
    if (!r.complete()) {                         // say what is missing (the folder is not remembered)
        romMissing = juce::String(r.missing()).trimCharactersAtEnd("; ");
        romFolder = dir.getFullPathName();
        return false;
    }
    // keep the unit's programs and setup when only the ROM folder changes
    std::vector<uint8_t> nv = core.started() ? core.nvram_copy() : pendingNvram;
    if (!core.start(r, nv, (int)rate)) { romMissing = "the unit did not start with these ROMs"; return false; }
    setLatencySamples(core.latency_samples());
    romMissing.clear();
    romNote.clear();                             // started, but some effect ROM sockets are empty or files were skipped
    if (!r.optional_missing().empty()) romNote = "no " + juce::String(r.optional_missing()).trim() + " chip found: those programs are missing. ";
    for (const auto& n : r.notes) romNote += juce::String(n) + ". ";
    romFolder = dir.getFullPathName();
    settings().setValue("romFolder", romFolder);
    settings().saveIfNeeded();
    generation++;
    if (onStatusChanged) onStatusChanged();
    return true;
}

juce::var H3500Processor::statusObject() const {
    auto* o = new juce::DynamicObject();
    o->setProperty("ready", core.started());
    o->setProperty("gen", generation.load());
    o->setProperty("missing", romMissing);
    o->setProperty("folder", romFolder);
    o->setProperty("note", romNote);
    return juce::var(o);
}

void H3500Processor::prepareToPlay(double sampleRate, int samplesPerBlock) {
    if (sampleRate != rate) { rate = sampleRate; if (core.started()) core.set_rate((int)rate); }
    scratchL.assign((size_t)juce::jmax(samplesPerBlock, 4096), 0.f);
    scratchR.assign(scratchL.size(), 0.f);
    setLatencySamples(core.latency_samples());
}

bool H3500Processor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    const auto out = layouts.getMainOutputChannelSet(), in = layouts.getMainInputChannelSet();
    if (out != juce::AudioChannelSet::stereo()) return false;
    return in == juce::AudioChannelSet::stereo() || in == juce::AudioChannelSet::mono();
}

void H3500Processor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) {
    juce::ScopedNoDenormals noDenormals;
    const double t0 = juce::Time::getMillisecondCounterHiRes();
    for (const auto m : midi) { const auto msg = m.getMessage(); core.host_midi(msg.getRawData(), msg.getRawDataSize()); }
    midi.clear();

    const int n = buffer.getNumSamples(), nin = getTotalNumInputChannels();
    if ((size_t)n > scratchL.size()) { scratchL.resize((size_t)n); scratchR.resize((size_t)n); }
    // the unit reads its input after writing part of its output, so it gets a copy
    std::copy(buffer.getReadPointer(0), buffer.getReadPointer(0) + n, scratchL.begin());
    const float* r = nin > 1 ? buffer.getReadPointer(1) : buffer.getReadPointer(0);
    std::copy(r, r + n, scratchR.begin());
    float* outL = buffer.getWritePointer(0);
    float* outR = buffer.getNumChannels() > 1 ? buffer.getWritePointer(1) : scratchR.data();
    core.process(scratchL.data(), scratchR.data(), outL, outR, n);

    const double used = (juce::Time::getMillisecondCounterHiRes() - t0) / (1000.0 * n / rate);
    loadAvg += 0.05 * (used - loadAvg);
    core.load_pct = juce::jlimit(0, 100, (int)(loadAvg * 100));
}

void H3500Processor::hiResTimerCallback() {
    const juce::uint32 now = juce::Time::getMillisecondCounter();
    const int dt = (int)(now - lastTick); lastTick = now;
    core.keep_alive(juce::jlimit(1, 100, dt));
}

// ---------------------------------------------------------------- project state: the unit's battery RAM
void H3500Processor::getStateInformation(juce::MemoryBlock& destData) {
    juce::ValueTree t("H3500");
    std::vector<uint8_t> nv = core.started() ? core.nvram_copy() : pendingNvram;
    if (!nv.empty()) t.setProperty("nvram", juce::var(juce::MemoryBlock(nv.data(), nv.size())), nullptr);
    t.setProperty("version", 1, nullptr);
    juce::MemoryOutputStream s(destData, false);
    t.writeToStream(s);
}

void H3500Processor::setStateInformation(const void* data, int sizeInBytes) {
    const auto t = juce::ValueTree::readFromData(data, (size_t)sizeInBytes);
    if (!t.hasType("H3500")) return;
    if (const auto* mb = t.getProperty("nvram").getBinaryData()) {
        pendingNvram.assign((const uint8_t*)mb->getData(), (const uint8_t*)mb->getData() + mb->getSize());
        if (core.started() && core.start(core.rom_set(), pendingNvram, (int)rate)) {
            generation++;
            if (onStatusChanged) onStatusChanged();      // the editor posts this to its own thread
        }
    }
}

juce::AudioProcessorEditor* H3500Processor::createEditor() { return new H3500Editor(*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new H3500Processor(); }
