#include "ui/Theme.h"

namespace autosynth::ui
{

namespace
{
Theme make (bool dark, std::initializer_list<juce::uint32> c)
{
    auto it = c.begin();
    auto next = [&] { return juce::Colour (*it++); };
    Theme t;
    t.dark = dark;
    t.paper = next();
    t.ink = next();
    t.text2 = next();
    t.muted = next();
    t.faint = next();
    t.dim = next();
    t.rule = next();
    t.grid = next();
    t.fill = next();
    t.red = next();
    t.blue = next();
    return t;
}
} // namespace

const Theme& Theme::light()
{
    static const Theme t = make (false, { 0xffF2F0EB, 0xff141414, 0xff2B2A27, 0xff5E5C57, 0xff8A8780, 0xffBDB9B1, 0xffC9C6BF,
                                          0xffDEDBD4, 0xffE3E0D9, 0xffC8371B, 0xff2449A6 });
    return t;
}

const Theme& Theme::darkTheme()
{
    static const Theme t = make (true, { 0xff161615, 0xffE9E6DF, 0xffD2CFC8, 0xffA3A099, 0xff807D76, 0xff4A4844, 0xff3B3A37,
                                         0xff2B2A27, 0xff26251F, 0xffF2643F, 0xff86A6FF });
    return t;
}

std::vector<std::pair<juce::String, juce::Colour>> Theme::tokens() const
{
    return { { "paper", paper }, { "ink", ink }, { "text2", text2 }, { "muted", muted }, { "faint", faint }, { "dim", dim },
             { "rule", rule },   { "grid", grid }, { "fill", fill },   { "red", red },     { "blue", blue } };
}

juce::File UiPrefs::defaultFile()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
#if JUCE_MAC
        .getChildFile ("Application Support")
#endif
        .getChildFile ("autoSynth")
        .getChildFile ("ui-settings.json");
}

UiPrefs UiPrefs::load (const juce::File& file)
{
    UiPrefs p;
    const auto v = juce::JSON::parse (file.loadFileAsString());
    if (v.isObject())
    {
        p.dark = (bool) v.getProperty ("dark", false);
        p.author = v.getProperty ("author", "").toString();
        if (v.hasProperty ("reduceMotion"))
            p.reduceMotion = (bool) v.getProperty ("reduceMotion", false);
    }
    return p;
}

bool UiPrefs::save (const juce::File& file) const
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("dark", dark);
    if (author.isNotEmpty())
        o->setProperty ("author", author);
    if (reduceMotion.has_value())
        o->setProperty ("reduceMotion", *reduceMotion);
    file.getParentDirectory().createDirectory();
    return file.replaceWithText (juce::JSON::toString (juce::var (o)));
}

} // namespace autosynth::ui
