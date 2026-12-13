#include "ui/PresetBrowser.h"

#include "plugin/PluginProcessor.h"
#include "render/OfflineRender.h"
#include "ui/Fonts.h"
#include "ui/LookAndFeel.h"

#include <juce_dsp/juce_dsp.h>

namespace autosynth::ui
{

//==============================================================================
PresetPreview PresetPreview::measure (const juce::AudioBuffer<float>& audio, double sr)
{
    PresetPreview p;
    const int n = audio.getNumSamples();
    if (n == 0 || sr <= 0.0)
        return p;
    p.seconds = n / sr;
    const auto* l = audio.getReadPointer (0);
    const auto* r = audio.getReadPointer (audio.getNumChannels() > 1 ? 1 : 0);

    constexpr int steps = 96;
    const int hop = juce::jmax (1, n / steps);
    float peak = 1.0e-9f;
    for (int s = 0; s < steps; ++s)
    {
        double sum = 0.0;
        for (int i = s * hop; i < juce::jmin (n, (s + 1) * hop); ++i)
            sum += 0.5 * (l[i] * l[i] + r[i] * r[i]);
        const float rms = (float) std::sqrt (sum / hop);
        p.envelope.push_back (rms);
        peak = juce::jmax (peak, rms);
    }
    for (size_t s = 0; s < p.envelope.size(); ++s)
    {
        // Show level in dB over a 48 dB range, like a level meter.
        const float db = 20.0f * std::log10 (juce::jmax (1.0e-6f, p.envelope[s] / peak));
        if (p.attackSeconds == 0.0f && p.envelope[s] >= 0.9f * peak)
            p.attackSeconds = (float) ((double) (s * (size_t) hop) / sr);
        p.envelope[s] = juce::jlimit (0.0f, 1.0f, 1.0f + db / 48.0f);
    }

    double mid = 0.0, side = 0.0;
    for (int i = 0; i < n; ++i)
    {
        mid += juce::square (0.5 * (l[i] + r[i]));
        side += juce::square (0.5 * (l[i] - r[i]));
    }
    p.width = mid > 0.0 ? (float) juce::jlimit (0.0, 1.0, std::sqrt (side / mid)) : 0.0f;

    // Spectral centroid of the loudest part (the second quarter of the note).
    constexpr int order = 12, size = 1 << order;
    if (n > size)
    {
        juce::dsp::FFT fft (order);
        std::vector<float> buf ((size_t) size * 2, 0.0f);
        const int start = juce::jmin (n - size, n / 4);
        for (int i = 0; i < size; ++i)
        {
            const float w = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) size);
            buf[(size_t) i] = 0.5f * (l[start + i] + r[start + i]) * w;
        }
        fft.performFrequencyOnlyForwardTransform (buf.data());
        double num = 0.0, den = 0.0;
        for (int k = 1; k < size / 2; ++k)
        {
            num += (double) k * buf[(size_t) k];
            den += buf[(size_t) k];
        }
        p.brightness = den > 0.0 ? (float) juce::jlimit (0.0, 1.0, std::sqrt ((num / den) / (size / 2))) : 0.0f;
    }
    return p;
}

PresetPreview PresetPreview::render (const std::vector<float>& values)
{
    AutoSynthProcessor proc;
    for (size_t i = 0; i < values.size(); ++i)
        proc.setParameterValueByIndex ((int) i, values[i]);
    render::NoteSettings s;
    s.sampleRate = 32000.0;
    s.holdSeconds = 2.0;
    s.tailSeconds = 2.0;
    const auto audio = render::renderNote (proc, s);
    return measure (audio, s.sampleRate);
}

//==============================================================================
class PresetBrowser::List final : public juce::Component
{
public:
    explicit List (PresetBrowser& o) : owner (o) {}
    static constexpr int rowH = 44, starW = 22;

    void paint (juce::Graphics& g) override
    {
        const auto& t = owner.ctx.theme();
        const auto& all = owner.ctx.session.presets().all();
        const int w = getWidth();
        for (size_t i = 0; i < owner.shown.size(); ++i)
        {
            const auto& p = all[(size_t) owner.shown[i]];
            const int y = (int) i * rowH;
            const bool sel = owner.shown[i] == owner.selected;
            if (sel)
            {
                g.setColour (t.ink);
                g.fillRect (0, y, w, rowH);
            }
            g.setColour (t.grid);
            g.fillRect (0, y + rowH - 1, w, 1);
            const auto fg = sel ? t.paper : t.ink;
            const auto fg2 = sel ? t.paper.withAlpha (0.8f) : t.muted;
            g.setColour (p.favourite ? fg : (sel ? t.paper.withAlpha (0.6f) : t.rule));
            drawStar (g, juce::Rectangle<float> (2.0f, (float) y + rowH * 0.5f - 6.0f, 12.0f, 12.0f), p.favourite);
            g.setColour (fg);
            g.setFont (fonts::barlow (14.0f, fonts::Weight::Medium));
            g.drawText (p.name, starW, y, 186 - starW, rowH, juce::Justification::centredLeft, true);
            g.setFont (fonts::barlow (14.0f));
            g.setColour (fg2);
            g.drawText (p.type, 190, y, 66, rowH, juce::Justification::centredLeft, true);
            g.drawText (p.character.joinIntoString (", "), 260, y, w - 260 - 90, rowH, juce::Justification::centredLeft, true);
            g.setFont (fonts::barlow (13.0f));
            const auto src = p.source == PresetSource::Claude ? juce::String ("Claude") : sourceLabel (p.source);
            g.setColour (sel ? t.paper : (p.source == PresetSource::Claude ? t.red : t.muted));
            g.drawText (src, w - 86, y, 86, rowH, juce::Justification::centredRight, false);
        }
        if (owner.shown.empty())
        {
            g.setColour (t.muted);
            g.setFont (fonts::barlow (14.0f));
            g.drawText ("No presets match.", 0, 0, w, rowH, juce::Justification::centredLeft, false);
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        const int row = e.getPosition().y / rowH;
        if (row >= 0 && row < (int) owner.shown.size() && e.getPosition().x < starW)
        {
            // The star toggles the favourite.
            auto& store = owner.ctx.session.presets();
            const auto& p = store.all()[(size_t) owner.shown[(size_t) row]];
            store.setFavourite (p.name, ! p.favourite);
            owner.refreshList();
            return;
        }
        if (row >= 0 && row < (int) owner.shown.size())
        {
            owner.selected = owner.shown[(size_t) row];
            owner.requestPreview();
            owner.repaint();
            repaint();
        }
    }

    void mouseDoubleClick (const juce::MouseEvent&) override { owner.loadSelected (false); }

    PresetBrowser& owner;
};

//==============================================================================
PresetBrowser::PresetBrowser (UiContext& c) : juce::Thread ("autoSynth preset preview"), ctx (c)
{
    search.setFont (fonts::barlow (16.0f));
    search.setBorder ({});
    search.setIndents (0, 4);
    search.setTextToShowWhenEmpty ("Search presets", ctx.theme().faint);
    search.onTextChange = [this]
    {
        filter.query = search.getText();
        refreshList();
    };
    search.onEscapeKey = [this] { if (ctx.closeOverlay) ctx.closeOverlay(); };
    search.onReturnKey = [this] { loadSelected (false); };
    addAndMakeVisible (search);

    list = std::make_unique<List> (*this);
    viewport.setViewedComponent (list.get(), false);
    viewport.setScrollBarsShown (true, false);
    addAndMakeVisible (viewport);

    load = makeButton ("Load", true, 14.0f);
    load->onClick = [this] { loadSelected (false); };
    loadAsk = makeButton ("Load and ask " + ctx.session.providerLabel() + " to change it", false, 14.0f);
    loadAsk->getProperties().set ("inkBorder", true);
    loadAsk->onClick = [this] { loadSelected (true); };
    close = makeButton ("Close", false, 14.0f);
    close->getProperties().set ("noBorder", true);
    close->onClick = [this] { if (ctx.closeOverlay) ctx.closeOverlay(); };
    for (auto* b : { load.get(), loadAsk.get(), close.get() })
        addAndMakeVisible (b);
    setWantsKeyboardFocus (true);
    startThread (juce::Thread::Priority::low);
    refreshList();
}

PresetBrowser::~PresetBrowser()
{
    stopThread (4000);
}

const PresetInfo* PresetBrowser::selectedInfo() const
{
    const auto& all = ctx.session.presets().all();
    return selected >= 0 && selected < (int) all.size() ? &all[(size_t) selected] : nullptr;
}

void PresetBrowser::refreshList()
{
    auto& store = ctx.session.presets();
    shown = store.filter (filter);
    if (selected >= (int) store.all().size() || (selected >= 0 && std::find (shown.begin(), shown.end(), selected) == shown.end()))
        selected = shown.empty() ? -1 : shown.front();
    if (selected < 0 && ! shown.empty())
        selected = shown.front();

    items.clear();
    for (auto facet : { PresetStore::Facet::Type, PresetStore::Facet::Character, PresetStore::Facet::Source })
        for (const auto& [value, count] : store.facet (facet, 6))
            items.push_back ({ facet, value, count, {} });
    resized();
    requestPreview();
    repaint();
}

void PresetBrowser::selectByName (const juce::String& name)
{
    const int i = ctx.session.presets().indexOf (name);
    if (i >= 0)
        selected = i;
    refreshList();
}

void PresetBrowser::resized()
{
    auto r = getLocalBounds().reduced (1);
    topBar = r.removeFromTop (60);
    auto top = topBar;
    titleCell = top.removeFromLeft (220);
    closeCell = top.removeFromRight (90);
    close->setBounds (closeCell.reduced (8, 12));
    top.removeFromLeft (24 + 16 + 12);
    searchHint = top.removeFromRight (220);
    search.setBounds (top.withSizeKeepingCentre (top.getWidth(), 26));

    nav = r.removeFromLeft (220);
    detail = r.removeFromRight (330);
    centre = r.reduced (24, 0);
    headArea = centre.withHeight (37);
    viewport.setBounds (centre.withTrimmedTop (38));
    list->setSize (viewport.getMaximumVisibleWidth(), juce::jmax (1, (int) shown.size()) * List::rowH);

    // Filters: Favourites, then three groups of square checkboxes with counts.
    int y = nav.getY() + 20 + 20;
    favArea = { nav.getX() + 24, y, nav.getWidth() - 48, 25 };
    y += 25 + 22;
    PresetStore::Facet last = PresetStore::Facet::Type;
    bool first = true;
    for (auto& it : items)
    {
        if (first || it.facet != last)
        {
            if (! first)
                y += 22;
            y += 20;  // group title
            last = it.facet;
            first = false;
        }
        it.area = { nav.getX() + 24, y, nav.getWidth() - 48, 25 };
        y += 25;
    }

    auto d = detail.reduced (24);
    d.removeFromTop (16 + 14 + 30 + 14);
    graphArea = d.removeFromTop (64);
    auto buttons = detail.reduced (24).removeFromBottom (94);
    load->setBounds (buttons.removeFromTop (40));
    buttons.removeFromTop (14);
    loadAsk->setBounds (buttons.removeFromTop (40));
}

void PresetBrowser::paint (juce::Graphics& g)
{
    const auto& t = ctx.theme();
    g.fillAll (t.paper);
    g.setColour (t.ink);
    g.drawRect (getLocalBounds(), 1);
    g.fillRect (topBar.getX(), topBar.getBottom() - 1, topBar.getWidth(), 1);
    g.setColour (t.rule);
    g.fillRect (titleCell.getRight(), topBar.getY(), 1, topBar.getHeight() - 1);
    g.fillRect (closeCell.getX(), topBar.getY(), 1, topBar.getHeight() - 1);
    g.fillRect (nav.getRight(), nav.getY(), 1, nav.getHeight());
    g.setColour (t.ink);
    g.fillRect (detail.getX(), detail.getY(), 1, detail.getHeight());

    g.setFont (fonts::barlow (17.0f, fonts::Weight::Medium));
    g.drawText ("Presets", titleCell.withTrimmedLeft (24), juce::Justification::centredLeft, false);
    // Search glass.
    {
        const float cx = (float) titleCell.getRight() + 24.0f + 8.0f, cy = (float) topBar.getCentreY();
        g.drawEllipse (cx - 6.0f, cy - 6.0f, 10.5f, 10.5f, 1.2f);
        g.drawLine (cx + 3.5f, cy + 3.5f, cx + 7.0f, cy + 7.0f, 1.2f);
    }
    g.setColour (t.muted);
    g.setFont (fonts::barlow (12.0f));
    g.drawText ("Searches names, descriptions and authors", searchHint.withTrimmedRight (24), juce::Justification::centredRight, false);

    // Filters.
    {
        g.setColour (t.muted);
        g.setFont (fonts::barlow (12.0f));
        g.drawText ("Show", favArea.getX(), favArea.getY() - 20, 160, 16, juce::Justification::centredLeft, false);
        const auto box = juce::Rectangle<float> ((float) favArea.getX(), (float) favArea.getCentreY() - 4.0f, 10.0f, 10.0f);
        g.setColour (filter.favouritesOnly ? t.ink : juce::Colours::transparentBlack);
        g.fillRect (box);
        g.setColour (t.ink);
        g.drawRect (box, 1.0f);
        g.setFont (fonts::barlow (14.0f));
        g.drawText ("Favourites", favArea.withTrimmedLeft (20), juce::Justification::centredLeft, false);
        g.setColour (t.muted);
        g.setFont (fonts::barlow (12.0f));
        g.drawText (juce::String (ctx.session.presets().numFavourites()), favArea, juce::Justification::centredRight, false);
    }
    const char* titles[] = { "Type", "Character", "Source" };
    int lastFacet = -1;
    for (const auto& it : items)
    {
        if ((int) it.facet != lastFacet)
        {
            lastFacet = (int) it.facet;
            g.setColour (t.muted);
            g.setFont (fonts::barlow (12.0f));
            g.drawText (titles[lastFacet], it.area.getX(), it.area.getY() - 20, 160, 16, juce::Justification::centredLeft, false);
        }
        const auto& set = it.facet == PresetStore::Facet::Type ? filter.types : (it.facet == PresetStore::Facet::Character ? filter.characters : filter.sources);
        const bool on = set.count (it.value) > 0;
        const auto box = juce::Rectangle<float> ((float) it.area.getX(), (float) it.area.getCentreY() - 4.0f, 10.0f, 10.0f);
        g.setColour (on ? t.ink : juce::Colours::transparentBlack);
        g.fillRect (box);
        g.setColour (t.ink);
        g.drawRect (box, 1.0f);
        g.setFont (fonts::barlow (14.0f));
        const auto label = it.facet == PresetStore::Facet::Character ? it.value.substring (0, 1).toUpperCase() + it.value.substring (1) : it.value;
        g.drawText (label, it.area.withTrimmedLeft (20), juce::Justification::centredLeft, false);
        g.setColour (t.muted);
        g.setFont (fonts::barlow (12.0f));
        g.drawText (juce::String (it.count), it.area, juce::Justification::centredRight, false);
    }

    // Table header.
    g.setColour (t.ink);
    g.fillRect (headArea.getX(), headArea.getBottom(), headArea.getWidth(), 1);
    g.setColour (t.muted);
    g.setFont (fonts::barlow (12.0f, fonts::Weight::Medium));
    const int hy = headArea.getY() + 12, hh = headArea.getHeight() - 12;
    g.drawText ("Name", headArea.getX() + List::starW, hy, 180 - List::starW, hh, juce::Justification::centredLeft, false);
    g.drawText ("Type", headArea.getX() + 190, hy, 60, hh, juce::Justification::centredLeft, false);
    g.drawText ("Character", headArea.getX() + 260, hy, 160, hh, juce::Justification::centredLeft, false);
    g.drawText ("Source", headArea.getRight() - 8 - 76, hy, 76, hh, juce::Justification::centredRight, false);

    // Details.
    const auto* p = selectedInfo();
    if (p == nullptr)
        return;
    auto d = detail.reduced (24);
    g.setColour (t.muted);
    g.setFont (fonts::barlow (12.0f));
    g.drawText (p->type + ", " + sourceLabel (p->source).toLowerCase() + (p->author.isNotEmpty() ? ", by " + p->author : juce::String()),
                d.removeFromTop (16), juce::Justification::centredLeft, true);
    d.removeFromTop (14);
    g.setColour (t.ink);
    g.setFont (fonts::barlow (24.0f, fonts::Weight::Medium));
    g.drawText (p->name, d.removeFromTop (30), juce::Justification::centredLeft, true);
    d.removeFromTop (14);

    // Level of a rendered test note over time.
    const auto ga = graphArea.toFloat();
    g.setColour (t.fill);
    for (int i = 1; i < 4; ++i)
        g.fillRect (ga.getX() + ga.getWidth() * (float) i / 4.0f, ga.getY(), 1.0f, ga.getHeight());
    g.setColour (t.rule);
    g.fillRect (ga.getX(), ga.getBottom() - 1.0f, ga.getWidth(), 1.0f);
    PresetPreview pv;
    bool have = false;
    {
        const juce::ScopedLock sl (previewLock);
        if (auto it = previews.find (p->name); it != previews.end())
        {
            pv = it->second;
            have = true;
        }
    }
    if (have && ! pv.envelope.empty())
    {
        juce::Path path;
        for (size_t i = 0; i < pv.envelope.size(); ++i)
        {
            const float x = ga.getX() + ga.getWidth() * (float) i / (float) (pv.envelope.size() - 1);
            const float y = ga.getBottom() - 2.0f - pv.envelope[i] * (ga.getHeight() - 4.0f);
            if (i == 0)
                path.startNewSubPath (x, y);
            else
                path.lineTo (x, y);
        }
        g.setColour (t.ink);
        g.strokePath (path, juce::PathStrokeType (1.5f));
    }
    else
    {
        g.setColour (t.faint);
        g.drawText ("Rendering a test note...", ga, juce::Justification::centred, false);
    }
    d.removeFromTop (64 + 14);

    const auto descFont = fonts::barlow (15.0f);
    juce::AttributedString as;
    as.append (p->description, descFont, t.text2);
    as.setLineSpacing (descFont.getHeight() * 0.5f);
    juce::TextLayout tl;
    tl.createLayout (as, (float) d.getWidth());
    tl.draw (g, d.removeFromTop ((int) tl.getHeight() + 2).toFloat());
    d.removeFromTop (14);

    auto note = d.removeFromTop (16);
    g.setFont (fonts::barlow (12.0f));
    g.setColour (t.muted);
    const juce::String by = p->descriptionByClaude ? "Description written by Claude from the patch." : "Description derived from the patch.";
    g.drawText (by, note, juce::Justification::centredLeft, false);
    const float bw = textWidth (fonts::barlow (12.0f), by);
    explainArea = { note.getX() + (int) bw + 6, note.getY(), (int) textWidth (fonts::barlow (12.0f), "Explain in detail") + 2, note.getHeight() };
    g.setColour (t.ink);
    g.drawText ("Explain in detail", explainArea, juce::Justification::centredLeft, false);
    g.fillRect (explainArea.getX(), explainArea.getBottom() - 1, explainArea.getWidth(), 1);
    d.removeFromTop (14);

    // Measured traits.
    g.setColour (t.rule);
    g.fillRect (d.getX(), d.getY(), d.getWidth(), 1);
    const juce::String dash = juce::String::charToString ((juce::juce_wchar) 0x2014);
    const std::pair<juce::String, juce::String> traits[] = {
        { "Brightness", have ? juce::String (pv.brightness, 2) : dash },
        { "Attack", have ? (pv.attackSeconds < 1.0f ? juce::String (juce::roundToInt (pv.attackSeconds * 1000.0f)) + " ms"
                                                     : juce::String (pv.attackSeconds, 1) + " s")
                         : dash },
        { "Stereo width", have ? juce::String (pv.width, 2) : dash }
    };
    g.setFont (fonts::barlow (13.0f));
    for (const auto& [k, v] : traits)
    {
        auto row = d.removeFromTop (29);
        g.setColour (t.muted);
        g.drawText (k, row, juce::Justification::centredLeft, false);
        g.setColour (t.ink);
        g.drawText (v, row, juce::Justification::centredRight, false);
        g.setColour (t.grid);
        g.fillRect (row.getX(), row.getBottom() - 1, row.getWidth(), 1);
    }
}

void PresetBrowser::mouseUp (const juce::MouseEvent& e)
{
    const auto pos = e.getPosition();
    if (favArea.contains (pos))
    {
        filter.favouritesOnly = ! filter.favouritesOnly;
        refreshList();
        return;
    }
    for (const auto& it : items)
        if (it.area.contains (pos))
        {
            auto& set = it.facet == PresetStore::Facet::Type ? filter.types
                                                              : (it.facet == PresetStore::Facet::Character ? filter.characters : filter.sources);
            if (set.count (it.value) > 0)
                set.erase (it.value);
            else
                set.insert (it.value);
            refreshList();
            return;
        }
    if (explainArea.contains (pos))
    {
        if (const auto* p = selectedInfo())
        {
            const auto name = p->name;
            loadSelected (false);
            if (ctx.askClaude)
                ctx.askClaude ("Explain the preset \"" + name + "\" in detail: how it is built and how it moves over time. Do not change anything.",
                               true);
        }
    }
}

void PresetBrowser::mouseMove (const juce::MouseEvent& e)
{
    bool link = explainArea.contains (e.getPosition()) || favArea.contains (e.getPosition());
    for (const auto& it : items)
        link = link || it.area.contains (e.getPosition());
    setMouseCursor (link ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
}

bool PresetBrowser::keyPressed (const juce::KeyPress& k)
{
    if (k == juce::KeyPress::escapeKey)
    {
        if (ctx.closeOverlay)
            ctx.closeOverlay();
        return true;
    }
    if (k == juce::KeyPress::upKey || k == juce::KeyPress::downKey)
    {
        auto it = std::find (shown.begin(), shown.end(), selected);
        if (it != shown.end())
        {
            const auto pos = (int) (it - shown.begin()) + (k == juce::KeyPress::downKey ? 1 : -1);
            if (pos >= 0 && pos < (int) shown.size())
                selected = shown[(size_t) pos];
            requestPreview();
            repaint();
            list->repaint();
        }
        return true;
    }
    return false;
}

void PresetBrowser::loadSelected (bool ask)
{
    const auto* p = selectedInfo();
    if (p == nullptr)
        return;
    const auto name = p->name;
    ctx.session.loadPreset (selected);
    if (ctx.closeOverlay)
        ctx.closeOverlay();
    if (ask && ctx.askClaude)
        ctx.askClaude ("Starting from " + name + ": ", false);
}

void PresetBrowser::drawStar (juce::Graphics& g, juce::Rectangle<float> area, bool filled)
{
    juce::Path star;
    star.addStar (area.getCentre(), 5, area.getWidth() * 0.22f, area.getWidth() * 0.5f, 0.0f);
    if (filled)
        g.fillPath (star);
    else
        g.strokePath (star, juce::PathStrokeType (1.0f, juce::PathStrokeType::mitered));
}

void PresetBrowser::requestPreview()
{
    const auto* p = selectedInfo();
    if (p == nullptr)
        return;
    {
        const juce::ScopedLock sl (previewLock);
        if (previews.count (p->name) > 0)
            return;
        wantName = p->name;
        wantValues = p->values;
    }
    notify();
}

void PresetBrowser::run()
{
    while (! threadShouldExit())
    {
        juce::String name;
        std::vector<float> values;
        {
            const juce::ScopedLock sl (previewLock);
            std::swap (name, wantName);
            std::swap (values, wantValues);
        }
        if (name.isEmpty())
        {
            wait (-1);
            continue;
        }
        auto pv = PresetPreview::render (values);
        {
            const juce::ScopedLock sl (previewLock);
            previews[name] = std::move (pv);
        }
        juce::Component::SafePointer<PresetBrowser> safe (this);
        juce::MessageManager::callAsync ([safe] { if (safe != nullptr) safe->repaint(); });
    }
}

} // namespace autosynth::ui
