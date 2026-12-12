#include "ui/ModMatrixPage.h"

#include "plugin/PluginProcessor.h"
#include "ui/Fonts.h"
#include "ui/Format.h"
#include "ui/LookAndFeel.h"

namespace autosynth::ui
{

namespace
{
constexpr int kPad = 28, kRowH = 44;
// Column x positions and widths (from the mockup, fitted to the 1040 px synth area).
struct Cols
{
    int src = 0, dst = 130, amt = 330, via = 570, curve = 690, on = 790, by = 850;
};
const Cols cols;

juce::String percent (float a)
{
    const int p = (int) std::lround (a * 100.0f);
    return (p > 0 ? "+" : (p < 0 ? juce::String::charToString ((juce::juce_wchar) 0x2212) : juce::String())) + juce::String (std::abs (p)) + "%";
}
} // namespace

//==============================================================================
class ModMatrixPage::Table final : public juce::Component
{
public:
    explicit Table (UiContext& c) : ctx (c) {}

    void update()
    {
        routes = ctx.routes.active (ctx.view.values);
        setSize (getParentWidth() > 0 ? getParentWidth() : getWidth(), juce::jmax (kRowH, (int) routes.size() * kRowH + (routes.empty() ? 60 : 0)));
        repaint();
    }

    juce::Rectangle<float> barArea (int row) const { return { (float) cols.amt, (float) (row * kRowH + kRowH / 2 - 6), 150.0f, 12.0f }; }

    void paint (juce::Graphics& g) override
    {
        const auto& t = ctx.theme();
        if (routes.empty())
        {
            g.setColour (t.muted);
            g.setFont (fonts::barlow (14.0f));
            g.drawText ("No routes yet. Drag ENV or LFO from the source strip onto a knob, or use Add route.", 0, 0, getWidth(), 50,
                        juce::Justification::centredLeft, false);
            return;
        }
        for (size_t i = 0; i < routes.size(); ++i)
        {
            const auto& r = routes[i];
            const int y = (int) i * kRowH;
            g.setColour (t.grid);
            g.fillRect (0, y + kRowH - 1, getWidth(), 1);
            const bool live = r.source != "None";
            g.setFont (fonts::barlow (14.0f, fonts::Weight::Medium));
            g.setColour (live ? t.blue : t.muted);
            g.drawText (r.source, cols.src, y, cols.dst - cols.src - 8, kRowH, juce::Justification::centredLeft, true);
            if (r.bipolar)
            {
                // Bipolar: a 0..1 source centred to -1..1.
                const float w = textWidth (fonts::barlow (14.0f, fonts::Weight::Medium), r.source);
                g.setColour (t.muted);
                g.setFont (fonts::barlow (13.0f));
                g.drawText (juce::String::charToString ((juce::juce_wchar) 0x00B1), (int) (cols.src + w + 4), y, 16, kRowH,
                            juce::Justification::centredLeft, false);
            }
            g.setFont (fonts::barlow (14.0f));
            g.setColour (t.ink);
            g.drawText (fullLabel (ctx.specs[(size_t) r.destParam]), cols.dst, y, cols.amt - cols.dst - 8, kRowH, juce::Justification::centredLeft,
                        true);

            const auto bar = barArea ((int) i);
            const float cy = bar.getCentreY();
            g.setColour (t.rule);
            g.fillRect (bar.getX(), cy, bar.getWidth(), 1.0f);
            g.setColour (t.ink);
            g.fillRect (bar.getCentreX(), cy - 5.0f, 1.0f, 11.0f);
            g.setColour (t.blue);
            const float half = bar.getWidth() * 0.5f;
            const float x0 = bar.getCentreX() + juce::jmin (0.0f, r.amount) * half;
            g.fillRect (x0, cy - 1.0f, std::abs (r.amount) * half, 3.0f);
            g.setColour (t.ink);
            g.drawText (percent (r.amount), (int) bar.getRight() + 12, y, 60, kRowH, juce::Justification::centredLeft, false);

            g.setFont (fonts::barlow (14.0f));
            const bool scaled = r.scaledBy != "None";
            g.setColour (scaled ? t.blue : t.muted);
            g.drawText (scaled ? r.scaledBy : juce::String::charToString ((juce::juce_wchar) 0x2014), cols.via, y, cols.curve - cols.via - 8,
                        kRowH, juce::Justification::centredLeft, true);

            // Curve: a small drawing of the bend, then its value.
            const auto box = juce::Rectangle<float> ((float) cols.curve, (float) y + kRowH * 0.5f - 7.0f, 16.0f, 14.0f);
            juce::Path cp;
            const float e = std::exp2 (3.0f * juce::jlimit (-1.0f, 1.0f, r.curve));
            for (int k = 0; k <= 12; ++k)
            {
                const float u = (float) k / 12.0f;
                const auto q = juce::Point<float> (box.getX() + u * box.getWidth(), box.getBottom() - std::pow (u, e) * box.getHeight());
                if (k == 0)
                    cp.startNewSubPath (q);
                else
                    cp.lineTo (q);
            }
            g.setColour (t.rule);
            g.drawRect (box, 1.0f);
            g.setColour (t.ink);
            g.strokePath (cp, juce::PathStrokeType (1.2f));
            g.setColour (std::abs (r.curve) < 1.0e-3f ? t.muted : t.ink);
            g.drawText (std::abs (r.curve) < 1.0e-3f ? juce::String ("Linear") : percent (r.curve), cols.curve + 24, y, cols.on - cols.curve - 28,
                        kRowH, juce::Justification::centredLeft, false);

            const auto sq = juce::Rectangle<float> ((float) cols.on, (float) y + kRowH * 0.5f - 6.0f, 12.0f, 12.0f);
            g.setColour (live ? t.ink : juce::Colours::transparentBlack);
            g.fillRect (sq);
            g.setColour (t.ink);
            g.drawRect (sq, 1.0f);

            const bool ai = ctx.session.slotAddedByAi (r.slot);
            g.setColour (ai ? t.red : t.muted);
            g.drawText (ai ? "AI, this session" : "You", cols.by, y, getWidth() - cols.by, kRowH, juce::Justification::centredRight, false);
        }
    }

    int rowAt (juce::Point<int> p) const
    {
        const int r = p.y / kRowH;
        return p.y >= 0 && r < (int) routes.size() ? r : -1;
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        dragRow = -1;
        const int row = rowAt (e.getPosition());
        if (row < 0)
            return;
        const auto& r = routes[(size_t) row];
        if (e.mods.isPopupMenu())
        {
            juce::PopupMenu m;
            m.addItem (1, "Invert");
            m.addItem (3, "Bipolar", true, r.bipolar);
            m.addItem (2, "Remove route");
            const int slot = r.slot;
            const float amount = r.amount;
            juce::Component::SafePointer<Table> safe (this);
            const bool bipolar = r.bipolar;
            m.showMenuAsync (juce::PopupMenu::Options(), [safe, slot, amount, bipolar] (int res)
            {
                if (safe == nullptr || res == 0)
                    return;
                const auto& routes = safe->ctx.routes;
                safe->ctx.applyChanges (res == 1 ? routes.setAmount (slot, -amount)
                                                 : (res == 3 ? routes.setBipolar (slot, ! bipolar) : routes.remove (slot)));
                safe->update();
            });
            return;
        }
        if (barArea (row).expanded (8.0f, 10.0f).contains (e.position))
        {
            dragRow = row;
            setAmountFrom (e);
        }
    }

    void setAmountFrom (const juce::MouseEvent& e)
    {
        const auto bar = barArea (dragRow);
        float a = (e.position.x - bar.getCentreX()) / (bar.getWidth() * 0.5f);
        a = std::round (juce::jlimit (-1.0f, 1.0f, a) * 100.0f) / 100.0f;
        ctx.applyChanges (ctx.routes.setAmount (routes[(size_t) dragRow].slot, a));
        update();
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (dragRow >= 0)
            setAmountFrom (e);
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (dragRow >= 0 || e.mods.isPopupMenu() || e.getDistanceFromDragStart() > 3)
        {
            dragRow = -1;
            return;
        }
        const int row = rowAt (e.getPosition());
        if (row < 0)
            return;
        const auto r = routes[(size_t) row];
        const int x = e.getPosition().x;
        juce::Component::SafePointer<Table> safe (this);
        if (x < cols.dst)
        {
            juce::PopupMenu m;
            const auto srcs = ctx.routes.sources();
            for (int i = 0; i < srcs.size(); ++i)
                m.addItem (i + 1, srcs[i], true, srcs[i] == r.source);
            m.showMenuAsync (juce::PopupMenu::Options(), [safe, srcs, slot = r.slot] (int res)
            {
                if (safe != nullptr && res > 0)
                {
                    safe->ctx.applyChanges (safe->ctx.routes.setSource (slot, srcs[res - 1]));
                    safe->update();
                }
            });
        }
        else if (x < cols.amt)
        {
            // Destinations grouped by section, as in the parameter list.
            juce::PopupMenu m;
            juce::String group;
            juce::PopupMenu sub;
            auto flush = [&]
            {
                if (group.isNotEmpty() && sub.getNumItems() > 0)
                    m.addSubMenu (group, sub);
                sub = {};
            };
            for (size_t i = 0; i < ctx.specs.size(); ++i)
            {
                if (! ctx.routes.canModulate ((int) i))
                    continue;
                if (juce::String (ctx.specs[i].group) != group)
                {
                    flush();
                    group = ctx.specs[i].group;
                }
                sub.addItem ((int) i + 1, shortLabel (ctx.specs[i]), true, (int) i == r.destParam);
            }
            flush();
            m.showMenuAsync (juce::PopupMenu::Options(), [safe, slot = r.slot] (int res)
            {
                if (safe != nullptr && res > 0)
                {
                    safe->ctx.applyChanges (safe->ctx.routes.setDestination (slot, res - 1));
                    safe->update();
                }
            });
        }
        else if (x >= cols.via && x < cols.curve)
        {
            // Scaled by: a second source that multiplies the amount.
            juce::PopupMenu m;
            const auto srcs = ctx.routes.sources();
            m.addItem (1, "None", true, r.scaledBy == "None");
            m.addSeparator();
            for (int i = 0; i < srcs.size(); ++i)
                m.addItem (i + 2, srcs[i], true, srcs[i] == r.scaledBy);
            m.showMenuAsync (juce::PopupMenu::Options(), [safe, srcs, slot = r.slot] (int res)
            {
                if (safe != nullptr && res > 0)
                {
                    safe->ctx.applyChanges (safe->ctx.routes.setScaledBy (slot, res == 1 ? juce::String ("None") : srcs[res - 2]));
                    safe->update();
                }
            });
        }
        else if (x >= cols.curve && x < cols.on - 6)
        {
            juce::PopupMenu m;
            const std::pair<float, const char*> curves[] = { { 0.0f, "Linear" },          { 0.25f, "+25%, rises late" },
                                                             { 0.5f, "+50%" },            { 1.0f, "+100%, very late" },
                                                             { -0.25f, "-25%, rises early" }, { -0.5f, "-50%" },
                                                             { -1.0f, "-100%, very early" } };
            for (int i = 0; i < (int) std::size (curves); ++i)
                m.addItem (i + 1, curves[i].second, true, std::abs (r.curve - curves[i].first) < 1.0e-3f);
            m.addSeparator();
            m.addItem (100, "Bipolar source", true, r.bipolar);
            m.showMenuAsync (juce::PopupMenu::Options(), [safe, slot = r.slot, bipolar = r.bipolar, curves] (int res)
            {
                if (safe == nullptr || res == 0)
                    return;
                safe->ctx.applyChanges (res == 100 ? safe->ctx.routes.setBipolar (slot, ! bipolar)
                                                   : safe->ctx.routes.setCurve (slot, curves[res - 1].first));
                safe->update();
            });
        }
        else if (x >= cols.on - 6 && x < cols.on + 24)
        {
            if (r.source != "None")
                ctx.applyChanges (ctx.routes.setSource (r.slot, "None"));
            else
                ctx.applyChanges (ctx.routes.setSource (r.slot, ctx.routes.sources()[0]));
            update();
        }
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        const int row = rowAt (e.getPosition());
        if (row >= 0 && barArea (row).expanded (8.0f, 10.0f).contains (e.position))
        {
            ctx.applyChanges (ctx.routes.setAmount (routes[(size_t) row].slot, 0.0f));
            update();
        }
    }

private:
    UiContext& ctx;
    std::vector<Route> routes;
    int dragRow = -1;
};

//==============================================================================
ModMatrixPage::ModMatrixPage (UiContext& c) : ctx (c)
{
    table = std::make_unique<Table> (ctx);
    viewport.setViewedComponent (table.get(), false);
    viewport.setScrollBarsShown (true, false);
    addAndMakeVisible (viewport);
    add = makeButton ("Add route");
    add->getProperties().set ("inkBorder", true);
    add->onClick = [this]
    {
        int dest = findParamIndex ("filter1_cutoff");
        if (! ctx.routes.canModulate (dest))
            for (size_t i = 0; i < ctx.specs.size() && ! ctx.routes.canModulate (dest); ++i)
                dest = (int) i;
        auto changes = ctx.routes.addRoute (ctx.view.values, "LFO 1", dest, 0.25f);
        if (changes.empty())
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::NoIcon, "Mod matrix", "Every route slot is in use.");
        ctx.applyChanges (changes);
        update();
    };
    close = makeButton ("Close");
    close->getProperties().set ("noBorder", true);
    close->onClick = [this] { if (ctx.closeOverlay) ctx.closeOverlay(); };
    addAndMakeVisible (*add);
    addAndMakeVisible (*close);
}

ModMatrixPage::~ModMatrixPage() = default;

void ModMatrixPage::resized()
{
    auto r = getLocalBounds().reduced (kPad, 0);
    titleArea = r.removeFromTop (56);
    close->setBounds (titleArea.getRight() - 60, titleArea.getCentreY() - 16, 60, 32);
    add->setBounds (close->getX() - 12 - 96, titleArea.getCentreY() - 16, 96, 32);
    headArea = r.removeFromTop (33);
    r.removeFromTop (1);
    viewport.setBounds (r.withTrimmedBottom (16));
    table->setSize (viewport.getMaximumVisibleWidth(), table->getHeight());
    update();
}

void ModMatrixPage::paint (juce::Graphics& g)
{
    const auto& t = ctx.theme();
    g.fillAll (t.paper);
    g.setColour (t.ink);
    g.setFont (fonts::barlow (16.0f, fonts::Weight::Medium));
    g.drawText ("Mod matrix", titleArea, juce::Justification::centredLeft, false);
    g.setColour (t.muted);
    g.setFont (fonts::barlow (13.0f));
    g.drawText ("Same routes as the blue arcs on the knobs. Edit in either place; drag a source chip onto a knob to add one.",
                titleArea.withTrimmedLeft (110).withTrimmedRight (240), juce::Justification::centredLeft, true);

    g.setColour (t.ink);
    g.fillRect (headArea.getX(), headArea.getY(), headArea.getWidth(), 1);
    g.fillRect (headArea.getX(), headArea.getBottom(), headArea.getWidth(), 1);
    g.setColour (t.muted);
    g.setFont (fonts::barlow (12.0f, fonts::Weight::Medium));
    const int x = headArea.getX(), y = headArea.getY(), h = headArea.getHeight();
    for (auto [cx, text] : { std::pair { cols.src, "Source" }, std::pair { cols.dst, "Destination" }, std::pair { cols.amt, "Amount" },
                             std::pair { cols.via, "Scaled by" }, std::pair { cols.curve, "Curve" }, std::pair { cols.on, "On" } })
        g.drawText (text, x + cx, y, 140, h, juce::Justification::centredLeft, false);
    g.drawText ("Added by", headArea.withTrimmedRight (8), juce::Justification::centredRight, false);
}

void ModMatrixPage::update()
{
    table->update();
    repaint();
}

//==============================================================================
// Every parameter without a designed slot, grouped as in the parameter list.
struct MorePage::Content final : public juce::Component
{
    explicit Content (UiContext& c) : ctx (c)
    {
        for (auto& g : fallbackGroups (buildMainLayout()))
        {
            Group grp { g.title, {} };
            for (const auto& s : g.slots)
            {
                auto* cell = cells.add (new SlotCell (ctx, s));
                addAndMakeVisible (cell);
                grp.cells.push_back (cell);
            }
            groups.push_back (std::move (grp));
        }
    }

    void layout (int width)
    {
        int y = 8;
        const int perRow = juce::jmax (1, (width - 160) / 72);
        for (auto& g : groups)
        {
            g.y = y;
            for (size_t i = 0; i < g.cells.size(); ++i)
                g.cells[i]->setBounds (160 + (int) (i % (size_t) perRow) * 72, y + 6 + (int) (i / (size_t) perRow) * (Knob::cellHeight + 8), 72,
                                       Knob::cellHeight);
            const int rows = (int) ((g.cells.size() + (size_t) perRow - 1) / (size_t) perRow);
            y += 6 + rows * (Knob::cellHeight + 8) + 12;
            g.bottom = y;
        }
        setSize (width, y);
    }

    void paint (juce::Graphics& gr) override
    {
        const auto& t = ctx.theme();
        for (const auto& g : groups)
        {
            drawSectionLabel (gr, t, g.title, juce::Rectangle<float> (0.0f, (float) g.y + 6.0f, 150.0f, 16.0f));
            gr.setColour (t.rule);
            gr.fillRect (0, g.bottom - 6, getWidth(), 1);
        }
    }

    void update()
    {
        for (auto* c : cells)
            c->update();
    }

    struct Group
    {
        juce::String title;
        std::vector<SlotCell*> cells;
        int y = 0, bottom = 0;
    };
    UiContext& ctx;
    juce::OwnedArray<SlotCell> cells;
    std::vector<Group> groups;
};

MorePage::MorePage (UiContext& c) : ctx (c)
{
    content = std::make_unique<Content> (ctx);
    viewport.setViewedComponent (content.get(), false);
    viewport.setScrollBarsShown (true, false);
    addAndMakeVisible (viewport);
    close = makeButton ("Close");
    close->getProperties().set ("noBorder", true);
    close->onClick = [this] { if (ctx.closeOverlay) ctx.closeOverlay(); };
    addAndMakeVisible (*close);
}

MorePage::~MorePage() = default;

void MorePage::resized()
{
    auto r = getLocalBounds().reduced (kPad, 0);
    auto title = r.removeFromTop (56);
    close->setBounds (title.getRight() - 60, title.getCentreY() - 16, 60, 32);
    r.removeFromTop (1);
    viewport.setBounds (r);
    content->layout (viewport.getMaximumVisibleWidth());
}

void MorePage::paint (juce::Graphics& g)
{
    const auto& t = ctx.theme();
    g.fillAll (t.paper);
    auto title = getLocalBounds().reduced (kPad, 0).removeFromTop (56);
    g.setColour (t.ink);
    g.setFont (fonts::barlow (16.0f, fonts::Weight::Medium));
    g.drawText ("More controls", title, juce::Justification::centredLeft, false);
    g.setColour (t.muted);
    g.setFont (fonts::barlow (13.0f));
    g.drawText ("Parameters without a place on the main page, generated from the parameter list.", title.withTrimmedLeft (130).withTrimmedRight (80),
                juce::Justification::centredLeft, true);
    g.setColour (t.ink);
    g.fillRect (title.getX(), title.getBottom(), title.getWidth(), 1);
}

void MorePage::update()
{
    content->update();
}

} // namespace autosynth::ui
