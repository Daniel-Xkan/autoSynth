#include "ui/MainPage.h"

#include "dsp/LfoShapes.h"
#include "dsp/MultiFilter.h"
#include "dsp/Wavetable.h"
#include "plugin/PluginProcessor.h"
#include "ui/Fonts.h"
#include "ui/Format.h"
#include "ui/LookAndFeel.h"
#include "ui/OutputScope.h"
#include "ui/wavetable/WavetablePanels.h"

#include <complex>

namespace autosynth::ui
{

namespace
{
float normOf (UiContext& ctx, int i, bool shown = true)
{
    const auto* s = ctx.spec (i);
    if (s == nullptr)
        return 0.0f;
    return juce::jlimit (0.0f, 1.0f, s->toNormalised (shown ? ctx.view.shown (i) : ctx.view.value (i)));
}

int find (const juce::String& id) { return findParamIndex (id.toStdString()); }

constexpr int kPadTop = 14, kPadSide = 16, kPadBottom = 12, kHeader = 14, kGap = 10;
} // namespace

//==============================================================================
SectionPanel::SectionPanel (UiContext& c, const Section& s) : ctx (c), sec (s)
{
    if (sec.enableParam >= 0)
    {
        enable = std::make_unique<OnSquare> (ctx, sec.enableParam, 9.0f);
        addAndMakeVisible (*enable);
    }
    if (sec.menuParam >= 0)
    {
        menu = std::make_unique<MenuLabel> (ctx, sec.menuParam, 13.0f);
        addAndMakeVisible (*menu);
    }
    for (const auto& slot : sec.slots)
        addAndMakeVisible (cells.add (new SlotCell (ctx, slot)));
}

bool SectionPanel::active() const
{
    return sec.enableParam < 0 || ctx.view.shown (sec.enableParam) > 0.5f;
}

juce::Rectangle<int> SectionPanel::layoutHeader (juce::Rectangle<int> area)
{
    auto row = area.removeFromTop (kHeader);
    int x = row.getX();
    if (enable)
    {
        enable->setBounds (x - 2, row.getY(), 13, kHeader);
        x += 17;
    }
    titleArea = { x, row.getY(), 120, kHeader };
    if (menu)
    {
        const int w = juce::jmin (row.getWidth() / 2, (int) menu->idealWidth() + 4);
        menu->setBounds (row.getRight() - w, row.getY() - 3, w, kHeader + 6);
    }
    area.removeFromTop (kGap);
    return area;
}

void SectionPanel::layoutGrid (juce::Rectangle<int> area, int columns, int rowGap)
{
    const float colW = (float) area.getWidth() / (float) columns;
    for (int i = 0; i < cells.size(); ++i)
    {
        const int col = i % columns, row = i / columns;
        cells[i]->setBounds ((int) std::round (area.getX() + col * colW), area.getY() + row * (Knob::cellHeight + rowGap), (int) colW,
                             Knob::cellHeight);
    }
}

void SectionPanel::paint (juce::Graphics& g)
{
    drawSectionLabel (g, ctx.theme(), sec.title, titleArea.toFloat());
}

void SectionPanel::update()
{
    // Off modules are drawn faint; a proposal that turns one on shows it at full strength.
    setAlpha (active() ? 1.0f : 0.45f);
    if (menu)
    {
        const auto r = menu->getBounds();
        const int w = juce::jmin (getWidth() / 2, (int) menu->idealWidth() + 4);
        menu->setBounds (r.getRight() - w, r.getY(), w, r.getHeight());
        menu->repaint();
    }
    if (enable)
        enable->repaint();
    for (auto* c : cells)
        c->update();
    repaint();
}

//==============================================================================
// Stacked wavetable frames: 9 frames back to front, the current frame heavy ink.
class WavetableView final : public juce::Component
{
public:
    WavetableView (UiContext& c, int tableParam, int positionParam, int enableParam, int oscillator)
        : ctx (c), table (tableParam), position (positionParam), enable (enableParam), osc (oscillator)
    {
        setInterceptsMouseClicks (false, false);
    }

    void paint (juce::Graphics& g) override
    {
        const auto& t = ctx.theme();
        const float sx = (float) getWidth() / 260.0f, sy = (float) getHeight() / 86.0f;
        g.setColour (t.rule);
        g.fillRect (0.0f, 85.0f * sy, (float) getWidth(), 1.0f);

        const auto& bank = WavetableBank::get();
        int tbl = table >= 0 ? (int) std::lround (ctx.view.shown (table)) : 0;
        // "User": draw the imported frames (message thread, like the import itself).
        const WavetableData* user = tbl >= bank.numTables() ? ctx.proc.getUserWavetable (osc) : nullptr;
        if (user != nullptr && ! user->isValid())
            user = nullptr;
        if (tbl < 0 || tbl >= bank.numTables())
            tbl = 0;  // "User" with nothing imported plays the default shapes
        const float pos = position >= 0 ? ctx.view.value (position) : 0.0f;
        const bool on = enable < 0 || ctx.view.shown (enable) > 0.5f;
        const int sel = (int) std::lround (pos * 8.0f);
        for (int f = 8; f >= 0; --f)
        {
            const int frames = user != nullptr ? user->numFrames : WavetableBank::kNumFrames;
            const int frameIndex = (int) std::lround ((float) f / 8.0f * (float) (frames - 1));
            const float* data = user != nullptr ? user->samples.data() + (size_t) frameIndex * (size_t) WavetableBank::kFrameSize
                                                : bank.frame (tbl, 4, frameIndex);
            float peak = 1.0e-6f;
            for (int i = 0; i < WavetableBank::kFrameSize; i += 16)
                peak = juce::jmax (peak, std::abs (data[i]));
            juce::Path p;
            constexpr int points = 64;
            for (int i = 0; i <= points; ++i)
            {
                const float x = (float) i / points;
                const float y = data[juce::jmin (WavetableBank::kFrameSize - 1, (int) (x * WavetableBank::kFrameSize))] / peak;
                const juce::Point<float> pt ((8.0f + (float) f * 7.0f + x * 196.0f) * sx, (58.0f - (float) f * 5.0f - y * 20.0f) * sy);
                if (i == 0)
                    p.startNewSubPath (pt);
                else
                    p.lineTo (pt);
            }
            const bool heavy = f == sel && on;
            g.setColour (heavy ? t.ink : t.dim);
            g.strokePath (p, juce::PathStrokeType (heavy ? 1.75f : 0.75f));
        }
    }

private:
    UiContext& ctx;
    int table, position, enable, osc;
};

// Filter response on a light grid (approximate analog prototypes for each type).
class FilterCurve final : public juce::Component
{
public:
    FilterCurve (UiContext& c, const juce::String& prefix) : ctx (c)
    {
        type = find (prefix + "type");
        cutoff = find (prefix + "cutoff");
        reso = find (prefix + "resonance");
        enable = find (prefix + "enable");
        blend = find (prefix + "blend");
        spread = find (prefix + "spread");
        setInterceptsMouseClicks (false, false);
    }

    // Analog prototype of the filter's magnitude in dB (display only).
    static float magnitudeDb (int type, float f, float fc, float q, float blendAmount = 0.0f, float spreadOct = 1.0f)
    {
        if (type >= dsp::kFilterBlend12)
        {
            using C = std::complex<float>;
            auto section = [&] (float centre, float qq, float wl, float wb, float wh)
            {
                const C s (0.0f, f / centre);
                const C den = s * s + s / qq + 1.0f;
                return (wl + wb * s / qq + wh * s * s) / den;
            };
            float m = 1.0f;
            if (type == dsp::kFilterNotchSpread)
            {
                const float k = std::exp2 (juce::jlimit (0.0f, 4.0f, spreadOct));
                m = std::abs (section (fc / k, q, 1.0f, 0.0f, 1.0f) * section (fc * k, q, 1.0f, 0.0f, 1.0f));
            }
            else
            {
                float wl, wb, wh;
                dsp::blendWeights (blendAmount, wl, wb, wh);
                const C h = section (fc, q, wl, wb, wh);
                m = std::abs (type == dsp::kFilterBlend24 ? h * h : h);
            }
            return 20.0f * std::log10 (juce::jmax (m, 1.0e-4f));
        }
        const float w = f / fc;
        auto lp2 = [&] { return 1.0f / std::sqrt (juce::square (1.0f - w * w) + juce::square (w / q)); };
        auto hp2 = [&] { return (w * w) / std::sqrt (juce::square (1.0f - w * w) + juce::square (w / q)); };
        auto bp2 = [&] { return (w / q) / std::sqrt (juce::square (1.0f - w * w) + juce::square (w / q)); };
        float m = 1.0f;
        switch (type)
        {
            case 0: m = lp2(); break;
            case 1: m = lp2() * lp2(); break;
            case 2: m = hp2(); break;
            case 3: m = hp2() * hp2(); break;
            case 4: m = bp2(); break;
            case 5: m = bp2() * bp2(); break;
            case 6: m = std::abs (1.0f - w * w) / std::sqrt (juce::square (1.0f - w * w) + juce::square (w / 0.7f)); break;
            case 7: m = 0.5f + 0.5f * std::abs (std::cos (juce::MathConstants<float>::pi * f / fc)) * (0.5f + q * 0.1f); break;
            case 8: m = 0.5f + 0.5f * std::abs (std::sin (juce::MathConstants<float>::pi * f / fc)) * (0.5f + q * 0.1f); break;
            default:
            {
                // Formant: three vowel-like peaks around the cutoff.
                m = 0.15f;
                for (float k : { 0.8f, 1.4f, 3.0f })
                    m += 0.6f / (1.0f + juce::square ((f - fc * k) / (fc * 0.12f * k)));
                break;
            }
        }
        return 20.0f * std::log10 (juce::jmax (m, 1.0e-4f));
    }

    void paint (juce::Graphics& g) override
    {
        const auto& t = ctx.theme();
        const float sx = (float) getWidth() / 300.0f, sy = (float) getHeight() / 56.0f;
        g.setColour (t.grid);
        g.fillRect (0.0f, 22.0f * sy, (float) getWidth(), 1.0f);
        for (float x : { 75.0f, 150.0f, 225.0f })
            g.fillRect (x * sx, 0.0f, 1.0f, (float) getHeight());
        const int ty = type >= 0 ? (int) std::lround (ctx.view.shown (type)) : 1;
        const float fc = cutoff >= 0 ? ctx.view.shown (cutoff) : 1000.0f;
        const float q = 0.707f + (reso >= 0 ? ctx.view.shown (reso) : 0.0f) * 8.0f;
        juce::Path p;
        for (int i = 0; i <= 120; ++i)
        {
            const float x = (float) i / 120.0f;
            const float f = 20.0f * std::pow (1000.0f, x);
            const float db = magnitudeDb (ty, f, fc, q, blend >= 0 ? ctx.view.shown (blend) : 0.0f, spread >= 0 ? ctx.view.shown (spread) : 1.0f);
            const float y = juce::jlimit (1.0f, 55.0f, 22.0f - db * 0.9f);
            if (i == 0)
                p.startNewSubPath (x * 300.0f * sx, y * sy);
            else
                p.lineTo (x * 300.0f * sx, y * sy);
        }
        const bool pend = (type >= 0 && ctx.view.hasPending (type)) || (cutoff >= 0 && ctx.view.hasPending (cutoff))
                          || (reso >= 0 && ctx.view.hasPending (reso)) || ctx.view.hasPending (blend) || ctx.view.hasPending (spread);
        g.setColour (pend ? t.red : t.ink);
        g.strokePath (p, juce::PathStrokeType (1.5f));
    }

private:
    UiContext& ctx;
    int type = -1, cutoff = -1, reso = -1, enable = -1, blend = -1, spread = -1;
};

//==============================================================================
class MainPage::OscPanel final : public SectionPanel
{
public:
    OscPanel (UiContext& c, const Section& s, int oscNumber)
        : SectionPanel (c, s), wave (c, s.menuParam, find (s.prefix + "position"), s.enableParam, oscNumber - 1), osc (oscNumber),
          modFirst (s.modFirst), rowTabs ([this]() -> const Theme& { return ctx.theme(); }, { "Unison", "Mod" }, 11.0f)
    {
        addAndMakeVisible (wave);
        if (modFirst >= 0)
        {
            // Second row: the unison stack, or FM / RM / sync from the other oscillators.
            rowTabs.setPadding (7);
            rowTabs.setTitle ("Second row: unison or oscillator FM, RM and sync");
            rowTabs.onChange = [this] (int i)
            {
                rowTabs.setSelected (i);
                showMod = i == 1;
                resized();
            };
            addAndMakeVisible (rowTabs);
        }
        if (menu != nullptr)
        {
            // "User" reads as the imported table's name.
            menu->textFor = [this] (int choice) -> juce::String
            {
                if (choice >= WavetableBank::get().numTables())
                    if (const auto* t = ctx.proc.getUserWavetable (osc - 1); t != nullptr && t->name.isNotEmpty())
                        return t->name;
                return {};
            };
            menu->extraItems = [] (juce::PopupMenu& m)
            {
                m.addSeparator();
                m.addItem (1001, "Edit wavetable...");
                m.addItem (1000, "Import wavetable...");
            };
            menu->onExtraItem = [this] (int id)
            {
                if (id == 1001)
                    openEditor();
                else
                    importFile();
            };
        }
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (kPadSide, 0).withTrimmedTop (kPadTop).withTrimmedBottom (kPadBottom);
        r = layoutHeader (r);
        wave.setBounds (r.removeFromTop (86));
        r.removeFromTop (kGap);
        layoutGrid (r, 5, 6);
        if (modFirst < 0)
            return;
        rowTabs.setBounds (titleArea.getX() + 52, titleArea.getY() - 2, rowTabs.idealWidth(), kHeader + 4);
        // Row 1 stays; row 2 is the unison slots or the mod slots (laid out in the same place).
        const int unisonFirst = modFirst - 5;
        for (int i = unisonFirst; i < cells.size(); ++i)
        {
            const bool modCell = i >= modFirst;
            cells[i]->setVisible (modCell == showMod);
            if (modCell)
                cells[i]->setBounds (cells[unisonFirst + (i - modFirst)]->getBounds());
        }
    }

    // True while the second row shows FM, RM and sync (for tests and snapshots).
    void showModRow (bool on)
    {
        if (modFirst >= 0)
            rowTabs.onChange (on ? 1 : 0);
    }

    void refresh()
    {
        update();
        wave.repaint();
    }

    // Clicking the stacked frames opens the wavetable editor too.
    void mouseUp (const juce::MouseEvent& e) override
    {
        if (wave.getBounds().contains (e.getPosition()))
            openEditor();
    }

private:
    void openEditor()
    {
        if (ctx.openWavetableEditor)
            ctx.openWavetableEditor (osc - 1);
    }

    void importFile()
    {
        // Decoding and mip-mapping run here on the message thread (never the audio thread); the
        // engine swaps the finished table in lock-free and the oscillator switches to "User".
        chooser = std::make_unique<juce::FileChooser> ("Import a wavetable (.wav: single cycle or multi-frame)", juce::File(), "*.wav");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [this] (const juce::FileChooser& fc)
                              {
                                  const auto f = fc.getResult();
                                  if (f == juce::File())
                                      return;
                                  juce::String error;
                                  if (! ctx.proc.loadUserWavetableFile (osc - 1, f, error))
                                      juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::NoIcon, "Wavetable not imported", error);
                                  menu->repaint();
                                  wave.repaint();
                              });
    }

    WavetableView wave;
    int osc;
    int modFirst = -1;
    bool showMod = false;
    Segmented rowTabs;
    std::unique_ptr<juce::FileChooser> chooser;
};

class MainPage::SubPanel final : public SectionPanel
{
public:
    using SectionPanel::SectionPanel;
    void resized() override
    {
        auto r = getLocalBounds().reduced (8, 0).withTrimmedTop (kPadTop).withTrimmedBottom (kPadBottom);
        titleArea = r.removeFromTop (kHeader).withTrimmedLeft (8);
        r.removeFromTop (8);
        for (auto* c : cells)
        {
            c->setBounds (r.removeFromTop (Knob::cellHeight).withSizeKeepingCentre (Knob::cellWidth + 16, Knob::cellHeight));
            r.removeFromTop (8);
        }
    }
};

class MainPage::FilterPanel final : public SectionPanel
{
public:
    FilterPanel (UiContext& c, const Section& s) : SectionPanel (c, s), curve (c, s.prefix) { addAndMakeVisible (curve); }

    void resized() override
    {
        auto r = getLocalBounds().reduced (kPadSide, 0).withTrimmedTop (kPadTop).withTrimmedBottom (kPadBottom);
        r = layoutHeader (r);
        curve.setBounds (r.removeFromTop (juce::jmax (52, r.getHeight() - kGap - Knob::cellHeight)));
        r.removeFromTop (kGap);
        layoutGrid (r, 6, 0);
    }

    void refresh()
    {
        update();
        curve.repaint();
    }

private:
    FilterCurve curve;
};

//==============================================================================
// ENV / LFO strip (selected source filled ink; chips drag onto knobs), its shape and its knobs.
class MainPage::ModPanel final : public juce::Component
{
public:
    ModPanel (UiContext& c, MainPage& o, const MainLayout& l) : ctx (c), owner (o)
    {
        for (const auto& e : l.envelopes)
            sources.push_back (e);
        for (const auto& lf : l.lfos)
            sources.push_back (lf);
        for (size_t i = 0; i < sources.size(); ++i)
        {
            auto* chip = chips.add (new Chip (*this, (int) i, sources[i].title));
            addAndMakeVisible (chip);
        }
        select (0);
    }

    void select (int i)
    {
        if (sources.empty())
            return;
        selected = juce::jlimit (0, (int) sources.size() - 1, i);
        cells.clear();
        for (const auto& s : sources[(size_t) selected].slots)
            addAndMakeVisible (cells.add (new SlotCell (ctx, s)));
        resized();
        repaint();
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (kPadSide, 0).withTrimmedTop (kPadTop).withTrimmedBottom (kPadBottom);
        auto strip = r.removeFromTop (24);
        stripArea = strip;
        const float w = (float) strip.getWidth() / (float) juce::jmax (1, chips.size());
        for (int i = 0; i < chips.size(); ++i)
            chips[i]->setBounds ((int) std::round (strip.getX() + i * w), strip.getY(), (int) std::round (w), strip.getHeight());
        r.removeFromTop (kGap);
        graphArea = r.removeFromTop (juce::jmax (40, r.getHeight() - kGap - 2 * Knob::cellHeight));
        r.removeFromTop (kGap);
        const int columns = 5;
        const float colW = (float) r.getWidth() / columns;
        for (int i = 0; i < cells.size(); ++i)
            cells[i]->setBounds ((int) std::round (r.getX() + (i % columns) * colW), r.getY() + (i / columns) * Knob::cellHeight, (int) colW,
                                 Knob::cellHeight);
    }

    void paint (juce::Graphics& g) override
    {
        const auto& t = ctx.theme();
        g.setColour (t.rule);
        g.drawRect (stripArea, 1);
        if (sources.empty())
            return;
        const auto& sec = sources[(size_t) selected];
        // LFOs keep a line above the graph for the shape editor's link.
        const auto ga = sec.prefix.startsWith ("env") ? graphArea : graphArea.withTrimmedTop (18);
        const float sx = (float) ga.getWidth() / 300.0f, sy = (float) ga.getHeight() / 56.0f;
        auto pt = [&] (float x, float y) { return juce::Point<float> (ga.getX() + x * sx, ga.getY() + y * sy); };
        juce::Path p;
        bool pend = false;
        auto val = [&] (const juce::String& suffix, bool normalised) -> float
        {
            const int i = find (sec.prefix + suffix);
            if (i < 0)
                return 0.0f;
            pend = pend || ctx.view.hasPending (i);
            return normalised ? normOf (ctx, i) : ctx.view.shown (i);
        };
        if (sec.prefix.startsWith ("env"))
        {
            // DAHDSR: segment widths follow the knob positions; sloped segments drawn with their curves.
            g.setColour (t.rule);
            g.fillRect (juce::Rectangle<float> (pt (0, 52.5f), pt (300, 53.5f)));
            const float base = val ("curve", false);
            auto stageCurve = [&] (const char* id) { return juce::jlimit (-1.0f, 1.0f, base + val (id, false)); };
            const float del = val ("delay", true) * 40.0f, a = 6.0f + val ("attack", true) * 80.0f, h = val ("hold", true) * 40.0f;
            const float d = 6.0f + val ("decay", true) * 60.0f, s = val ("sustain", false), rel = 10.0f + val ("release", true) * 100.0f;
            const float sw = 40.0f, total = del + a + h + d + sw + rel, k = total > 300.0f ? 300.0f / total : 1.0f;
            const float sy0 = 52.0f - 46.0f * s;
            auto segment = [&] (float x0, float w, float y0, float y1, float c, bool rising)
            {
                for (int i = 1; i <= 16; ++i)
                {
                    const float u = (float) i / 16.0f;
                    const float shaped = dsp::shapeCurve (u, c);
                    const float y = rising ? y0 + (y1 - y0) * shaped : y1 + (y0 - y1) * (1.0f - shaped);
                    p.lineTo (pt ((x0 + w * u) * k, y));
                }
            };
            p.startNewSubPath (pt (0, 52));
            float x = del;
            p.lineTo (pt (x * k, 52));
            segment (x, a, 52.0f, 6.0f, stageCurve ("attack_curve"), true);
            x += a + h;
            p.lineTo (pt (x * k, 6));
            segment (x, d, 6.0f, sy0, stageCurve ("decay_curve"), false);
            x += d + sw;
            p.lineTo (pt (x * k, sy0));
            segment (x, rel, sy0, 52.0f, stageCurve ("release_curve"), false);
        }
        else
        {
            g.setColour (t.rule);
            g.fillRect (juce::Rectangle<float> (pt (0, 28), pt (300, 29)));
            const int shape = (int) std::lround (val ("shape", false));
            const int mode = (int) std::lround (val ("mode", false));
            const int lfoIndex = sec.prefix.substring (3).getIntValue() - 1;
            const auto custom = ctx.proc.getLfoShape (lfoIndex).isValid() ? ctx.proc.getLfoShape (lfoIndex) : lfo::defaultCustom();
            dsp::LfoState noise;  // Perlin / Lorenz preview: a fixed seed, two cycles
            noise.reset (0.0f, 7u);
            const float start = val ("phase", false), delay = val ("delay", true) * 0.6f;
            juce::Random rnd (7);
            float held = 0.0f;
            // Two cycles across the graph; the trigger mode decides where the phase goes.
            auto phaseAt = [&] (float tc)
            {
                const float u = tc - delay;
                const float from = dsp::LfoState::startPhaseFor (mode, start);
                if (u < 0.0f)
                    return from;
                switch (mode)
                {
                    case dsp::kLfoOneShot: return juce::jmin (1.0f, from + u);
                    case dsp::kLfoSustain: return u < 1.0f ? juce::jmin (start, u) : juce::jmin (1.0f, start + (u - 1.0f));
                    case dsp::kLfoLoop:
                        if (u < 1.0f || start > 0.999f)
                            return juce::jmin (1.0f, u);
                        return start + std::fmod (u - 1.0f, 1.0f - start);
                    default: return std::fmod (from + u, 1.0f);
                }
            };
            for (int i = 0; i <= 150; ++i)
            {
                const float x = (float) i / 150.0f, ph = phaseAt (x * 2.0f);
                float y = 0.0f;
                switch (shape)
                {
                    case 5:
                        if (i % 19 == 0)
                            held = rnd.nextFloat() * 2.0f - 1.0f;
                        y = held;
                        break;
                    case 6: y = std::sin (x * 9.0f) * 0.6f + std::sin (x * 23.0f + 1.0f) * 0.3f; break;
                    case dsp::kLfoPerlin:
                    case dsp::kLfoLorenz: y = noise.advance (shape, i == 0 ? 0.0f : 2.0f / 150.0f); break;
                    case dsp::kLfoCustom: y = custom.curve.valueAt (ph); break;
                    default:
                    {
                        dsp::LfoState st;
                        st.phase = ph;
                        y = st.value (shape, dsp::LfoState::tableFor (shape));
                        break;
                    }
                }
                const auto q = pt (x * 300.0f, 28.0f - y * 22.0f);
                if (i == 0)
                    p.startNewSubPath (q);
                else
                    p.lineTo (q);
            }
        }
        g.setColour (pend ? t.red : t.ink);
        g.strokePath (p, juce::PathStrokeType (1.5f));

        if (! sec.prefix.startsWith ("env"))
        {
            // The drawable shape editor opens from the graph.
            const auto link = editLinkBounds();
            const int lfoIndex = sec.prefix.substring (3).getIntValue() - 1;
            const bool customOn = (int) std::lround (val ("shape", false)) == dsp::kLfoCustom;
            const auto& drawn = ctx.proc.getLfoShape (lfoIndex);
            const auto label = customOn ? "Edit " + (drawn.isValid() ? drawn.name : juce::String ("Custom")) : juce::String ("Draw shape");
            const auto font = fonts::barlow (12.0f);
            const float w = juce::jmin (link.getWidth(), textWidth (font, label));
            g.setFont (font);
            g.setColour (t.text2);
            g.drawText (label, link, juce::Justification::centredRight, true);
            g.fillRect (link.getRight() - w, link.getBottom() - 1.0f, w, 1.0f);
        }
    }

    juce::Rectangle<float> editLinkBounds() const
    {
        return { (float) graphArea.getRight() - 160.0f, (float) graphArea.getY() - 3.0f, 160.0f, 16.0f };
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (sources.empty() || sources[(size_t) selected].prefix.startsWith ("env") || ! graphArea.contains (e.getPosition()))
            return;
        if (ctx.openLfoEditor)
            ctx.openLfoEditor (sources[(size_t) selected].prefix.substring (3).getIntValue() - 1);
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        const bool overGraph = ! sources.empty() && ! sources[(size_t) selected].prefix.startsWith ("env") && graphArea.contains (e.getPosition());
        setMouseCursor (overGraph ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    }

    void refresh()
    {
        for (auto* c : cells)
            c->update();
        for (auto* c : chips)
            c->repaint();
        repaint();
    }

    struct Chip final : public juce::Component, public juce::SettableTooltipClient
    {
        Chip (ModPanel& o, int i, juce::String n) : owner (o), index (i), name (std::move (n))
        {
            setTooltip ("Drag onto any knob to modulate it");
            setMouseCursor (juce::MouseCursor::DraggingHandCursor);
        }
        void paint (juce::Graphics& g) override
        {
            const auto& t = owner.ctx.theme();
            const bool sel = owner.selected == index;
            if (sel)
                g.fillAll (t.ink);
            bool routed = false;
            for (const auto& r : owner.ctx.routes.active (owner.ctx.view.values))
                routed = routed || (r.source.equalsIgnoreCase (name) && std::abs (r.amount) > 1.0e-4f);
            g.setColour (sel ? t.paper : (routed ? t.blue : t.text2));
            g.setFont (fonts::barlow (12.0f));
            g.drawText (name, getLocalBounds(), juce::Justification::centred, false);
            if (index < owner.chips.size() - 1)
            {
                g.setColour (t.rule);
                g.fillRect (getWidth() - 1, 0, 1, getHeight());
            }
        }
        void mouseDown (const juce::MouseEvent&) override { owner.select (index); }
        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (e.getDistanceFromDragStart() < 4)
                return;
            if (auto* dnd = juce::DragAndDropContainer::findParentDragContainerFor (this))
                if (! dnd->isDragAndDropActive())
                {
                    juce::Image img (juce::Image::ARGB, getWidth(), getHeight(), true);
                    {
                        juce::Graphics g (img);
                        const auto& t = owner.ctx.theme();
                        g.fillAll (t.ink);
                        g.setColour (t.paper);
                        g.setFont (fonts::barlow (12.0f));
                        g.drawText (name, img.getBounds(), juce::Justification::centred, false);
                    }
                    dnd->startDragging ("modsource:" + name, this, juce::ScaledImage (img));
                }
        }
        ModPanel& owner;
        int index;
        juce::String name;
    };

    UiContext& ctx;
    MainPage& owner;
    std::vector<Section> sources;
    juce::OwnedArray<Chip> chips;
    juce::OwnedArray<SlotCell> cells;
    int selected = 0;
    juce::Rectangle<int> stripArea, graphArea;
};

//==============================================================================
class MainPage::FxPanel final : public juce::Component
{
public:
    FxPanel (UiContext& c, MainPage& o, const MainLayout& l) : ctx (c), owner (o), effects (l.effects), scope (c)
    {
        for (size_t i = 0; i < effects.size(); ++i)
            addAndMakeVisible (tabs.add (new Tab (*this, (int) i)));
        addChildComponent (scope);
        moreCount = 0;
        for (const auto& g : fallbackGroups (l))
            moreCount += (int) g.slots.size();
        chainOrder = currentOrder();
        select (0);
    }

    // Effect indices in chain order (as the fxorder_* parameters set it; ties keep the list order).
    std::vector<int> currentOrder() const
    {
        std::vector<int> order;
        for (size_t i = 0; i < effects.size(); ++i)
            order.push_back ((int) i);
        std::stable_sort (order.begin(), order.end(), [this] (int a, int b)
                          { return std::lround (positionOf (a)) < std::lround (positionOf (b)); });
        return order;
    }

    float positionOf (int effect) const
    {
        const int p = effects[(size_t) effect].orderParam;
        return p >= 0 ? ctx.view.value (p) : (float) effect + 1.0f;
    }

    // Moves `effect` to chain position `slot` (0-based) as one change of every position parameter.
    void moveEffect (int effect, int slot)
    {
        auto order = currentOrder();
        order.erase (std::find (order.begin(), order.end(), effect));
        order.insert (order.begin() + juce::jlimit (0, (int) order.size(), slot), effect);
        Changes changes;
        for (size_t k = 0; k < order.size(); ++k)
            if (const int p = effects[(size_t) order[k]].orderParam; p >= 0 && std::lround (ctx.view.value (p)) != (long) k + 1)
                changes.push_back ({ p, (float) k + 1.0f });
        if (! changes.empty())
            ctx.applyChanges (changes);
        chainOrder = currentOrder();
        resized();
        repaint();
    }

    void select (int i)
    {
        if (effects.empty())
            return;
        selected = juce::jlimit (0, (int) effects.size() - 1, i);
        cells.clear();
        for (const auto& s : effects[(size_t) selected].slots)
            addAndMakeVisible (cells.add (new SlotCell (ctx, s)));
        resized();
        repaint();
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (kPadSide, 14);
        auto row = r.removeFromTop (30);
        labelArea = row.removeFromLeft (52);
        int x = row.getX();
        const auto font = fonts::barlow (13.0f);
        for (int e : chainOrder)
        {
            auto* t = tabs[e];
            const int w = (int) std::ceil (textWidth (font, effects[(size_t) e].title)) + 12 + 7 + 7 + 12 + 1;
            t->setBounds (x, row.getY(), w, row.getHeight());
            x += w;
        }
        tabsArea = { row.getX(), row.getY(), x - row.getX(), row.getHeight() };

        // Bottom row: legend on the left, scope toggle and links on the right.
        bottomArea = r.removeFromBottom (18);
        r.removeFromBottom (8);
        r.removeFromTop (12);
        const bool scopeOn = ctx.proc.isScopeEnabled();
        scope.setVisible (scopeOn);
        if (scopeOn)
        {
            scope.setBounds (r.removeFromRight (360));
            r.removeFromRight (24);
        }
        auto knobs = r;
        nameArea = knobs.removeFromLeft (70);
        // One row while it fits, then further rows below (an effect with many settings, e.g. the EQ).
        const int perRow = juce::jmax (1, knobs.getWidth() / 64);
        visibleMask = visibility();
        for (int i = 0, k = 0; i < cells.size(); ++i)
        {
            const bool show = (visibleMask >> i & 1u) != 0;
            cells[i]->setVisible (show);
            if (! show)
                continue;
            cells[i]->setBounds (knobs.getX() + (k % perRow) * 64, knobs.getY() + (k / perRow) * (Knob::cellHeight + 6), 64, Knob::cellHeight);
            ++k;
        }
    }

    // Which of the selected effect's settings apply now (bit i = slot i), e.g. the compressor's
    // band settings only in Multiband mode.
    uint64_t visibility() const
    {
        uint64_t mask = 0;
        if (effects.empty())
            return mask;
        const auto& slots = effects[(size_t) selected].slots;
        for (size_t i = 0; i < slots.size() && i < 64; ++i)
            if (slots[i].showWhen < 0 || (int) std::lround (ctx.view.shown (slots[i].showWhen)) == slots[i].showWhenValue)
                mask |= uint64_t (1) << i;
        return mask;
    }

    juce::String modLinkText() const
    {
        int n = 0;
        for (const auto& route : ctx.routes.active (ctx.view.values))
            n += route.source != "None" ? 1 : 0;
        return "Mod matrix, " + juce::String (n) + (n == 1 ? " route" : " routes");
    }

    juce::Rectangle<float> modLinkBounds() const
    {
        const auto font = fonts::barlow (13.0f);
        const float w = textWidth (font, modLinkText());
        return { (float) bottomArea.getRight() - w, (float) bottomArea.getY(), w, (float) bottomArea.getHeight() };
    }

    juce::Rectangle<float> moreLinkBounds() const
    {
        if (moreCount == 0)
            return {};
        const auto font = fonts::barlow (13.0f);
        const float w = textWidth (font, moreText());
        return { modLinkBounds().getX() - 24.0f - w, (float) bottomArea.getY(), w, (float) bottomArea.getHeight() };
    }

    // "Scope" toggle: a square on-mark and its label, left of the links.
    juce::Rectangle<float> scopeToggleBounds() const
    {
        const float w = 7.0f + 7.0f + textWidth (fonts::barlow (13.0f), "Scope");
        const float right = moreCount > 0 ? moreLinkBounds().getX() : modLinkBounds().getX();
        return { right - 24.0f - w, (float) bottomArea.getY(), w, (float) bottomArea.getHeight() };
    }

    juce::String moreText() const { return "More controls, " + juce::String (moreCount); }

    void paint (juce::Graphics& g) override
    {
        const auto& t = ctx.theme();
        drawSectionLabel (g, t, "FX", labelArea.toFloat());
        g.setColour (t.rule);
        g.drawRect (tabsArea, 1);

        const auto font = fonts::barlow (13.0f);
        g.setFont (font);
        auto underline = [&] (juce::Rectangle<float> b, const juce::String& text, juce::Colour c)
        {
            g.setColour (c);
            g.drawText (text, b, juce::Justification::centredLeft, false);
            g.fillRect (b.getX(), b.getCentreY() + 8.0f, b.getWidth(), 1.0f);
        };
        underline (modLinkBounds(), modLinkText(), t.blue);
        if (moreCount > 0)
            underline (moreLinkBounds(), moreText(), t.ink);

        // Scope toggle.
        {
            const auto b = scopeToggleBounds();
            const auto sq = juce::Rectangle<float> (b.getX(), b.getCentreY() - 3.5f, 7.0f, 7.0f);
            const bool on = ctx.proc.isScopeEnabled();
            g.setColour (on ? t.ink : juce::Colours::transparentBlack);
            g.fillRect (sq);
            g.setColour (t.ink);
            g.drawRect (sq, 1.0f);
            g.setColour (on ? t.ink : t.muted);
            g.drawText ("Scope", b.withTrimmedLeft (14.0f), juce::Justification::centredLeft, false);
        }

        if (! effects.empty())
        {
            g.setColour (t.muted);
            g.drawText (effects[(size_t) selected].title, nameArea.withHeight (40), juce::Justification::centredLeft, false);
        }

        // Drop marker while a tab is dragged.
        if (dropX >= 0)
        {
            g.setColour (t.ink);
            g.fillRect (dropX - 1, tabsArea.getY() - 3, 2, tabsArea.getHeight() + 6);
        }

        // Legend: red = proposal not applied, blue = modulation.
        g.setFont (fonts::barlow (12.0f));
        float lx = (float) bottomArea.getX();
        const float ly = (float) bottomArea.getCentreY();
        for (auto [c, text] : { std::pair { t.red, "AI proposal, not applied" }, std::pair { t.blue, "Modulation" } })
        {
            g.setColour (c);
            g.fillRect (lx, ly - 1.0f, 18.0f, 2.0f);
            g.setColour (t.muted);
            const float w = textWidth (fonts::barlow (12.0f), text);
            g.drawText (text, juce::Rectangle<float> (lx + 26.0f, ly - 8.0f, w + 4.0f, 16.0f), juce::Justification::centredLeft, false);
            lx += 26.0f + w + 24.0f;
        }
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (modLinkBounds().contains (e.position) && ctx.openModMatrix)
            ctx.openModMatrix();
        else if (moreLinkBounds().contains (e.position) && ctx.openMore)
            ctx.openMore();
        else if (scopeToggleBounds().expanded (4.0f).contains (e.position))
        {
            ctx.proc.setScopeEnabled (! ctx.proc.isScopeEnabled());
            resized();
            repaint();
        }
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        const bool link = modLinkBounds().contains (e.position) || moreLinkBounds().contains (e.position)
                          || scopeToggleBounds().expanded (4.0f).contains (e.position);
        setMouseCursor (link ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    }

    void refresh()
    {
        if (auto order = currentOrder(); order != chainOrder)
        {
            chainOrder = order;
            resized();
        }
        if (scope.isVisible() != ctx.proc.isScopeEnabled() || visibility() != visibleMask)
            resized();
        for (auto* c : cells)
            c->update();
        for (auto* tb : tabs)
            tb->refresh();
        repaint();
    }

    // Chain slot a tab dropped at x (FX panel coordinates) lands in, and the marker position.
    int slotForX (int x, int& markerX) const
    {
        int slot = 0;
        markerX = tabsArea.getX();
        for (size_t k = 0; k < chainOrder.size(); ++k)
        {
            const auto b = tabs[chainOrder[k]]->getBounds();
            if (x > b.getCentreX())
            {
                slot = (int) k + 1;
                markerX = b.getRight();
            }
        }
        return slot;
    }

    struct Tab final : public juce::Component
    {
        Tab (FxPanel& o, int i) : owner (o), index (i)
        {
            const auto& sec = owner.effects[(size_t) index];
            if (sec.enableParam >= 0)
            {
                square = std::make_unique<OnSquare> (owner.ctx, sec.enableParam, 7.0f);
                addAndMakeVisible (*square);
            }
            setMouseCursor (juce::MouseCursor::PointingHandCursor);
        }
        void resized() override
        {
            if (square)
                square->setBounds (12 - 3, 0, 13, getHeight());
        }
        void refresh()
        {
            if (square)
                square->repaint();
            repaint();
        }
        void paint (juce::Graphics& g) override
        {
            const auto& t = owner.ctx.theme();
            const auto& sec = owner.effects[(size_t) index];
            const bool sel = owner.selected == index;
            const bool on = sec.enableParam < 0 || owner.ctx.view.value (sec.enableParam) > 0.5f;
            if (sel || dragging)
                g.fillAll (t.fill);
            g.setColour (on || sel ? t.ink : t.muted);
            g.setFont (fonts::barlow (13.0f));
            g.drawText (sec.title, getLocalBounds().withTrimmedLeft (12 + 7 + 7), juce::Justification::centredLeft, false);
            g.setColour (t.rule);
            g.fillRect (getWidth() - 1, 0, 1, getHeight());
        }
        void mouseDrag (const juce::MouseEvent& e) override
        {
            // Drag sideways to reorder the chain.
            if (! dragging && std::abs (e.getDistanceFromDragStartX()) < 6)
                return;
            dragging = true;
            setMouseCursor (juce::MouseCursor::DraggingHandCursor);
            const auto pos = e.getEventRelativeTo (&owner).getPosition();
            owner.slotForX (pos.x, owner.dropX);
            owner.repaint();
        }
        void mouseUp (const juce::MouseEvent& e) override
        {
            if (dragging)
            {
                dragging = false;
                owner.dropX = -1;
                setMouseCursor (juce::MouseCursor::PointingHandCursor);
                int marker = 0;
                int slot = owner.slotForX (e.getEventRelativeTo (&owner).getPosition().x, marker);
                const auto& order = owner.chainOrder;
                const int from = (int) (std::find (order.begin(), order.end(), index) - order.begin());
                if (slot > from)
                    --slot;  // the tab leaves its own place first
                owner.moveEffect (index, slot);
                owner.owner.selectEffect (index);
                return;
            }
            owner.owner.selectEffect (index);
        }

        FxPanel& owner;
        int index;
        bool dragging = false;
        std::unique_ptr<OnSquare> square;
    };

    UiContext& ctx;
    MainPage& owner;
    std::vector<Section> effects;
    juce::OwnedArray<Tab> tabs;
    juce::OwnedArray<SlotCell> cells;
    OutputScope scope;
    std::vector<int> chainOrder;
    uint64_t visibleMask = 0;
    int selected = 0, moreCount = 0, dropX = -1;
    juce::Rectangle<int> labelArea, tabsArea, nameArea, bottomArea;
};

//==============================================================================
MainPage::MainPage (UiContext& c) : ctx (c), layout (buildMainLayout())
{
    for (size_t i = 0; i < layout.oscillators.size(); ++i)
        addAndMakeVisible (oscs.add (new OscPanel (ctx, layout.oscillators[i], (int) i + 1)));
    sub = std::make_unique<SubPanel> (ctx, layout.subNoise);
    addAndMakeVisible (*sub);
    for (const auto& f : layout.filters)
        addAndMakeVisible (filters.add (new FilterPanel (ctx, f)));
    mod = std::make_unique<ModPanel> (ctx, *this, layout);
    addAndMakeVisible (*mod);
    fx = std::make_unique<FxPanel> (ctx, *this, layout);
    addAndMakeVisible (*fx);
    update();
}

MainPage::~MainPage() = default;

void MainPage::selectSource (int i) { mod->select (i); }

void MainPage::showOscModRow (int oscillator, bool on)
{
    if (oscillator >= 0 && oscillator < oscs.size())
        oscs[oscillator]->showModRow (on);
}

void MainPage::selectEffect (int i)
{
    fxSel = i;
    fx->select (i);
}

void MainPage::resized()
{
    auto r = getLocalBounds();
    // Band heights: oscillators 292 (mockup); filters and modulation 258 (the mockup's 182 plus a
    // second row of envelope / LFO knobs for delay, hold, curves, trigger mode); effects the rest.
    auto b1 = r.removeFromTop (292);
    band1 = b1.getBottom();
    auto subArea = b1.removeFromRight (112);
    sub->setBounds (subArea);
    const float ow = (float) b1.getWidth() / (float) juce::jmax (1, oscs.size());
    for (int i = 0; i < oscs.size(); ++i)
        oscs[i]->setBounds ((int) std::round (b1.getX() + i * ow), b1.getY(), (int) std::round (ow), b1.getHeight());

    auto b2 = r.removeFromTop (258);
    band2 = b2.getBottom();
    mod->setBounds (b2.removeFromRight (340));
    const float fw = (float) b2.getWidth() / (float) juce::jmax (1, filters.size());
    for (int i = 0; i < filters.size(); ++i)
        filters[i]->setBounds ((int) std::round (b2.getX() + i * fw), b2.getY(), (int) std::round (fw), b2.getHeight());

    fx->setBounds (r);
}

void MainPage::paint (juce::Graphics& g)
{
    const auto& t = ctx.theme();
    g.setColour (t.rule);
    g.fillRect (0, band1 - 1, getWidth(), 1);
    g.fillRect (0, band2 - 1, getWidth(), 1);
    for (auto* o : oscs)
        g.fillRect (o->getRight() - 1, o->getY(), 1, o->getHeight() - 1);
    for (auto* f : filters)
        g.fillRect (f->getRight() - 1, f->getY(), 1, f->getHeight() - 1);
}

void MainPage::update()
{
    for (auto* o : oscs)
        o->refresh();
    sub->update();
    sub->setAlpha (1.0f);
    for (auto* f : filters)
        f->refresh();
    mod->refresh();
    fx->refresh();
}

void MainPage::dragOperationStarted (const juce::DragAndDropTarget::SourceDetails&)
{
    ctx.view.modDragActive = true;
    update();
}

void MainPage::dragOperationEnded (const juce::DragAndDropTarget::SourceDetails&)
{
    ctx.view.modDragActive = false;
    update();
}

} // namespace autosynth::ui
