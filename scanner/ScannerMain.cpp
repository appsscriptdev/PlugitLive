#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

extern "C" void plugitSetProhibitedActivationPolicy();

namespace {

juce::String getArgValue(const juce::StringArray& args, const juce::String& flag) {
    for (int i = 0; i < args.size() - 1; ++i) {
        if (args[i] == flag)
            return args[i + 1];
    }
    return {};
}

} // namespace

int main(int argc, char* argv[]) {
    plugitSetProhibitedActivationPolicy();
    juce::ScopedJuceInitialiser_GUI juceInit;

    juce::StringArray args;
    for (int i = 1; i < argc; ++i)
        args.add(juce::String::fromUTF8(argv[i]));

    const juce::String formatName = getArgValue(args, "--format");
    const juce::String fileOrId = getArgValue(args, "--file");
    const juce::String outPath = getArgValue(args, "--out");

    if (formatName.isEmpty() || fileOrId.isEmpty() || outPath.isEmpty())
        return 2;

    std::unique_ptr<juce::AudioPluginFormat> format;
    if (formatName.equalsIgnoreCase("AU") || formatName.equalsIgnoreCase("AudioUnit")) {
        format = std::make_unique<juce::AudioUnitPluginFormat>();
    } else if (formatName.equalsIgnoreCase("VST3")) {
        format = std::make_unique<juce::VST3PluginFormat>();
    } else {
        return 3;
    }

    juce::OwnedArray<juce::PluginDescription> found;
    format->findAllTypesForFile(found, fileOrId);

    juce::XmlElement root("PLUGINS");
    for (const auto* desc : found) {
        if (desc != nullptr) {
            if (auto xml = desc->createXml())
                root.addChildElement(xml.release());
        }
    }

    const juce::File outFile(outPath);
    if (!root.writeTo(outFile))
        return 4;

    return 0;
}
