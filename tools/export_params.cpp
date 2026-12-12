// Writes the machine-readable parameter list as JSON.
// Usage: autosynth_param_export [output.json]   (stdout if no path is given)

#include "params/ParamSpec.h"

#include <iostream>

int main (int argc, char** argv)
{
    const auto json = autosynth::parameterListToJson (autosynth::parameterList());
    if (argc < 2)
    {
        std::cout << json.toStdString();
        return 0;
    }

    const juce::File out = juce::File::getCurrentWorkingDirectory().getChildFile (juce::String (argv[1]));
    out.getParentDirectory().createDirectory();
    if (! out.replaceWithText (json))
    {
        std::cerr << "Could not write " << out.getFullPathName() << "\n";
        return 1;
    }
    std::cout << "Wrote " << autosynth::parameterList().size() << " parameters to " << out.getFullPathName() << "\n";
    return 0;
}
