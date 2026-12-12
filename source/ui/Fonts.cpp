#include "ui/Fonts.h"

#include "BinaryData.h"

namespace autosynth::ui::fonts
{

juce::Typeface::Ptr typeface (Weight w)
{
    static juce::Typeface::Ptr regular = juce::Typeface::createSystemTypefaceFor (BinaryData::BarlowRegular_ttf,
                                                                                    BinaryData::BarlowRegular_ttfSize);
    static juce::Typeface::Ptr medium = juce::Typeface::createSystemTypefaceFor (BinaryData::BarlowMedium_ttf,
                                                                                   BinaryData::BarlowMedium_ttfSize);
    static juce::Typeface::Ptr semibold = juce::Typeface::createSystemTypefaceFor (BinaryData::BarlowSemiBold_ttf,
                                                                                     BinaryData::BarlowSemiBold_ttfSize);
    switch (w)
    {
        case Weight::Medium:   return medium;
        case Weight::SemiBold: return semibold;
        case Weight::Regular:  break;
    }
    return regular;
}

juce::Font barlow (float px, Weight w)
{
    return juce::Font (juce::FontOptions (typeface (w)).withPointHeight (px).withFeatureEnabled ("tnum"));
}

juce::Font sectionLabel()
{
    return barlow (12.0f, Weight::SemiBold).withExtraKerningFactor (0.08f);
}

} // namespace autosynth::ui::fonts
