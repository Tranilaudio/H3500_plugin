#include "PluginEditor.h"
#include "BinaryData.h"

static std::vector<uint8_t> fromBase64(const juce::String& s) {
    juce::MemoryOutputStream out;
    if (!juce::Base64::convertFromBase64(out, s)) return {};
    const auto* p = (const uint8_t*)out.getData();
    return std::vector<uint8_t>(p, p + out.getDataSize());
}

H3500Editor::H3500Editor(H3500Processor& p)
    : AudioProcessorEditor(&p), proc(p),
      web(juce::WebBrowserComponent::Options{}
              .withNativeIntegrationEnabled()
              .withKeepPageLoadedWhenBrowserIsHidden()
              .withResourceProvider([this](const juce::String& url) { return resource(url); })
              .withEventListener("h3500tx", [this](juce::var v) { proc.core.gui_send(fromBase64(v.toString())); })
              .withEventListener("h3500cmd", [this](juce::var v) {
                  if (v.isString() && v.toString() == "hello") { sendStatus(); sendLibrary(); }
                  else if (v.isString() && v.toString() == "pickRoms") pickRoms();
                  else if (v.isObject() && v.hasProperty("save")) saveFile(v["save"].toString(), v["data"].toString());
                  else if (v.isObject() && v.hasProperty("lib")) libraryFile().replaceWithText(v["lib"].toString());
              })) {
    addAndMakeVisible(web);
    setResizable(true, true);
    setResizeLimits(900, 600, 4000, 3000);
    setSize(1500, 940);
    juce::Component::SafePointer<H3500Editor> safe(this);
    proc.onStatusChanged = [safe] { juce::MessageManager::callAsync([safe] { if (safe) safe->sendStatus(); }); };
    web.goToURL(juce::WebBrowserComponent::getResourceProviderRoot());
    startTimer(15);
}

H3500Editor::~H3500Editor() { proc.onStatusChanged = nullptr; stopTimer(); }

std::optional<juce::WebBrowserComponent::Resource> H3500Editor::resource(const juce::String& url) {
    if (url == "/" || url.startsWith("/index") || url.startsWith("/?")) {
        const auto* d = (const std::byte*)BinaryData::H3500_editor_html;
        return juce::WebBrowserComponent::Resource{std::vector<std::byte>(d, d + BinaryData::H3500_editor_htmlSize), "text/html"};
    }
    return std::nullopt;
}

void H3500Editor::timerCallback() {
    auto b = proc.core.gui_receive();
    if (!b.empty()) web.emitEventIfBrowserIsVisible("h3500rx", juce::Base64::toBase64(b.data(), b.size()));
}

juce::File H3500Editor::libraryFile() {
    auto dir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
#if JUCE_MAC
                   .getChildFile("Application Support")
#endif
                   .getChildFile("H3500 compatible");
    dir.createDirectory();
    return dir.getChildFile("library.json");
}

void H3500Editor::sendLibrary() {
    const auto f = libraryFile();
    web.emitEventIfBrowserIsVisible("h3500lib", f.existsAsFile() ? f.loadFileAsString() : juce::String("[]"));
}

void H3500Editor::sendStatus() { web.emitEventIfBrowserIsVisible("h3500status", proc.statusObject()); }

void H3500Editor::pickRoms() {
    const juce::File start = proc.romFolder.isNotEmpty() ? juce::File(proc.romFolder) : juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
    chooser = std::make_unique<juce::FileChooser>("Choose the folder with your ROM and PROM files", start, "*", true);
    juce::Component::SafePointer<H3500Editor> safe(this);
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                         [safe](const juce::FileChooser& fc) {
                             if (!safe) return;
                             const auto dir = fc.getResult();
                             if (dir == juce::File()) return;
                             safe->proc.loadRomFolder(dir);
                             safe->sendStatus();
                         });
}

void H3500Editor::saveFile(const juce::String& name, const juce::String& base64) {
    auto data = std::make_shared<std::vector<uint8_t>>(fromBase64(base64));
    chooser = std::make_unique<juce::FileChooser>("Save", juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile(name), "*", true);
    chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                         [data](const juce::FileChooser& fc) {
                             const auto f = fc.getResult();
                             if (f != juce::File()) f.replaceWithData(data->data(), data->size());
                         });
}
