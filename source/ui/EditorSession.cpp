#include "ui/EditorSession.h"

#include "ai/listen/AnalysisListener.h"
#include "plugin/PluginProcessor.h"
#include "ui/ControlAnimator.h"
#include "ui/ModRoutes.h"

namespace autosynth::ui
{

//==============================================================================
void SwitchableProvider::set (std::shared_ptr<ai::LlmProvider> p, juce::String whyMissing)
{
    const std::lock_guard<std::mutex> g (lock);
    inner = std::move (p);
    missing = std::move (whyMissing);
}

juce::String SwitchableProvider::name() const
{
    const std::lock_guard<std::mutex> g (lock);
    return inner ? inner->name() : juce::String ("none");
}

ai::ProviderCapabilities SwitchableProvider::capabilities() const
{
    const std::lock_guard<std::mutex> g (lock);
    return inner ? inner->capabilities() : ai::ProviderCapabilities {};
}

ai::ChatResponse SwitchableProvider::send (const ai::ChatRequest& request, ai::CancellationToken& cancel)
{
    std::shared_ptr<ai::LlmProvider> p;
    juce::String why;
    {
        const std::lock_guard<std::mutex> g (lock);
        p = inner;
        why = missing;
    }
    if (p == nullptr)
    {
        ai::ChatResponse r;
        r.error = ai::ErrorKind::NoApiKey;
        r.errorMessage = why;
        return r;
    }
    return p->send (request, cancel);
}

//==============================================================================
EditorSession::EditorSession (AutoSynthProcessor& p)
    : proc (p), prefs (UiPrefs::load()), aiSettings (ai::AiSettings::load()), target (p)
{
    library.addDirectory (store.factoryFolder());
    library.addDirectory (PresetStore::defaultUserDir());
    const int i = store.indexOf (proc.presetName);
    session();  // builds the provider now, so a missing key is explained before the first request
    source = i >= 0 ? store.all()[(size_t) i].source : (proc.presetName == "Init" ? PresetSource::Factory : PresetSource::User);
}

EditorSession::~EditorSession()
{
    alive->store (false);
    stopAudition();
    aiSession.reset();  // cancels and joins a running turn
}

void EditorSession::setDark (bool dark, bool persist)
{
    if (prefs.dark == dark)
        return;
    prefs.dark = dark;
    if (persist)
        prefs.save();
    sendChangeMessage();
}

void EditorSession::setReduceMotion (bool reduce, bool persist)
{
    prefs.reduceMotion = reduce;
    if (persist)
        prefs.save();
    sendChangeMessage();
}

void EditorSession::refreshSystemMotion()
{
    systemReduceMotion = systemPrefersReducedMotion();
}

void EditorSession::valuesJumped()
{
    if (onValuesJumped)
        onValuesJumped();
}

//==============================================================================
ai::AiSession& EditorSession::session()
{
    if (aiSession == nullptr)
    {
        auto sw = std::make_unique<SwitchableProvider>();
        provider = sw.get();
        aiSession = std::make_unique<ai::AiSession> (std::move (sw), target, &library);
        // The AI's ears: renders offline on the AI worker thread, never touching the live synth.
        auto ears = std::make_unique<ai::AnalysisListener>();
        listener = ears.get();
        aiSession->setListener (std::move (ears));
        // Progress comes from the worker thread; hand it to the message thread.
        aiSession->agent().onListenRound = [this, stillAlive = alive] (const ai::ListenRound& r)
        {
            const int round = r.round;
            if (juce::MessageManager::getInstanceWithoutCreating() == nullptr)
                return;
            juce::MessageManager::callAsync ([this, stillAlive, round]
            {
                if (! stillAlive->load() || ! busy())
                    return;
                listenRoundNow = round;
                sendChangeMessage();
            });
        };
        refreshProvider();
    }
    return *aiSession;
}

void EditorSession::refreshProvider()
{
    if (aiSession == nullptr)
    {
        session();
        return;
    }
    if (aiSession->isBusy())
        return;
    auto cfg = aiSettings.provider;
    cfg.apiKey = ai::keystore::resolveApiKey (cfg.kind);
    juce::String error;
    std::shared_ptr<ai::LlmProvider> p = ai::createProvider (cfg, error);
    problem = p == nullptr ? (cfg.kind == "claude" && cfg.apiKey.isEmpty()
                                  ? juce::String ("Add your Anthropic API key in Settings (the Claude menu above).")
                                  : error)
                           : juce::String();
    provider->set (std::move (p), problem);
    aiSession->agent().maxToolRounds = aiSettings.maxToolRounds;
    aiSession->agent().clearConversation();  // a different model starts a fresh conversation
    sendChangeMessage();
}

void EditorSession::saveSettings()
{
    aiSettings.save();
    refreshProvider();
}

void EditorSession::setProviderForTesting (std::shared_ptr<ai::LlmProvider> p, const juce::String& label)
{
    session();
    problem = {};
    labelOverride = label;
    provider->set (std::move (p), {});
    sendChangeMessage();
}

juce::String EditorSession::providerLabel() const
{
    if (labelOverride.isNotEmpty())
        return labelOverride;
    return aiSettings.provider.kind == "mock" ? "Offline mock" : "Claude";
}

bool EditorSession::busy() const
{
    return aiSession != nullptr && aiSession->isBusy();
}

bool EditorSession::send (const juce::String& prompt, bool fromCurrentPatch)
{
    const auto text = prompt.trim();
    if (text.isEmpty() || busy())
        return false;
    auto& s = session();
    auto done = [this] (const ai::TurnResult& turn) { onTurn (turn); };
    // Listen-and-refine runs when it is switched on in the settings, and always with a reference clip.
    auto& listen = s.listenSettings();
    listen.enabled = aiSettings.listen || hasReference();
    listen.maxRounds = juce::jlimit (0, 10, aiSettings.listenRounds);
    listenRoundsTotal = listen.enabled ? listen.maxRounds : 0;
    listenRoundNow = -1;
    bool started = false;
    if (fromCurrentPatch)
        started = s.sendPrompt (text, done);
    else
    {
        s.agent().clearConversation();
        started = s.sendPrompt (text, preset::defaultValues(), done);
    }
    if (started)
        entries.push_back ({ Entry::Kind::User, text });
    sendChangeMessage();
    return started;
}

void EditorSession::cancel()
{
    if (aiSession != nullptr)
        aiSession->cancel();
}

void EditorSession::onTurn (const ai::TurnResult& turn)
{
    listenRoundNow = -1;
    if (turn.ok())
    {
        const auto text = turn.text.trim();
        entries.push_back ({ Entry::Kind::Assistant, text.isNotEmpty() ? text : juce::String ("Done.") });
        lastSummary = text;
        if (turn.listenRounds.size() > 1 || turn.listenEnd.isNotEmpty())
        {
            const int refined = juce::jmax (0, (int) turn.listenRounds.size() - 1);
            juce::String note = "Listened: " + juce::String (refined) + (refined == 1 ? " refinement round" : " refinement rounds");
            if (turn.listenEnd.isNotEmpty())
                note << ", ended: " << turn.listenEnd;
            if (! turn.listenRounds.empty() && turn.listenRounds.back().hearing.significantGaps >= 0)
            {
                const int gaps = turn.listenRounds.back().hearing.significantGaps;
                note << ". " << gaps << (gaps == 1 ? " clear difference" : " clear differences") << " from the reference remain";
            }
            entries.push_back ({ Entry::Kind::Note, note + "." });
        }
        if (pending().has_value() && ! pending()->isEmpty())
        {
            currentStage = Stage::Proposed;
            remember();
        }
        else
        {
            session().proposals().discard();
            entries.push_back ({ Entry::Kind::Note, "No parameter changes." });
        }
    }
    else if (turn.error == ai::ErrorKind::Cancelled)
        entries.push_back ({ Entry::Kind::Note, "Stopped." });
    else
    {
        juce::String msg;
        switch (turn.error)
        {
            case ai::ErrorKind::NoApiKey:    msg = problem.isNotEmpty() ? problem : turn.errorMessage; break;
            case ai::ErrorKind::Auth:        msg = "The API key was rejected. Check it in Settings."; break;
            case ai::ErrorKind::RateLimited: msg = "Rate limited by the API. Try again in a moment."; break;
            case ai::ErrorKind::Overloaded:  msg = "The model is overloaded. Try again in a moment."; break;
            case ai::ErrorKind::Timeout:     msg = "The request timed out."; break;
            case ai::ErrorKind::Network:     msg = "Could not reach the API. Check the network connection."; break;
            case ai::ErrorKind::Refusal:     msg = "The model declined this request."; break;
            default:                         msg = turn.errorMessage.isNotEmpty() ? turn.errorMessage : juce::String (ai::toString (turn.error)); break;
        }
        entries.push_back ({ Entry::Kind::Error, msg });
    }
    sendChangeMessage();
}

bool EditorSession::setReferenceAudio (const juce::File& clip, juce::String& error)
{
    if (! session().setReferenceAudio (clip, error))
        return false;
    entries.push_back ({ Entry::Kind::Note, "Reference: " + referenceName() + ". Requests now listen and match it." });
    sendChangeMessage();
    return true;
}

void EditorSession::clearReferenceAudio()
{
    if (! hasReference() || ! session().clearReferenceAudio())
        return;
    entries.push_back ({ Entry::Kind::Note, "Reference cleared." });
    sendChangeMessage();
}

bool EditorSession::hasReference() const { return listener != nullptr && listener->hasReference(); }
juce::String EditorSession::referenceName() const { return hasReference() ? listener->referenceName() : juce::String(); }

void EditorSession::stopListening()
{
    if (aiSession != nullptr && busy())
        aiSession->stopListening();
}

const std::optional<ai::Proposal>& EditorSession::pending() const
{
    static const std::optional<ai::Proposal> none;
    return aiSession != nullptr ? aiSession->proposals().pending() : none;
}

void EditorSession::remember()
{
    if (! pending().has_value())
        return;
    last = *pending();
    lastAfter = target.getValues();
    for (const auto& c : last->changes)
        if (c.index >= 0 && c.index < (int) lastAfter.size())
            lastAfter[(size_t) c.index] = c.newValue;
}

bool EditorSession::apply()
{
    stopAudition();
    if (aiSession == nullptr || ! aiSession->proposals().apply())
        return false;
    currentStage = Stage::Applied;
    edited = true;
    valuesJumped();
    sendChangeMessage();
    return true;
}

void EditorSession::discard()
{
    stopAudition();
    if (aiSession != nullptr)
        aiSession->proposals().discard();
    currentStage = last ? Stage::Reverted : Stage::Idle;
    sendChangeMessage();
}

bool EditorSession::canUndo() const { return aiSession != nullptr && aiSession->proposals().canUndo(); }
bool EditorSession::canRedo() const { return aiSession != nullptr && aiSession->proposals().canRedo(); }

void EditorSession::undo()
{
    stopAudition();
    if (aiSession != nullptr && aiSession->proposals().undo())
    {
        currentStage = Stage::Reverted;
        valuesJumped();
        sendChangeMessage();
    }
}

void EditorSession::redo()
{
    if (aiSession != nullptr && aiSession->proposals().redo())
    {
        currentStage = Stage::Applied;
        edited = true;
        valuesJumped();
        sendChangeMessage();
    }
}

void EditorSession::showProposalAgain()
{
    if (! last || lastAfter.empty())
        return;
    auto& c = session().proposals();
    c.propose (lastAfter, last->prompt, last->summary, last->adjustments);
    if (c.pending().has_value() && ! c.pending()->isEmpty())
        currentStage = Stage::Proposed;
    sendChangeMessage();
}

bool EditorSession::hasAB() const { return aiSession != nullptr && aiSession->proposals().hasAB() && currentStage == Stage::Applied; }
bool EditorSession::isB() const { return aiSession == nullptr || aiSession->proposals().currentAB() == ai::ProposalController::Slot::B; }

void EditorSession::selectAB (bool b)
{
    if (aiSession != nullptr && aiSession->proposals().selectAB (b ? ai::ProposalController::Slot::B : ai::ProposalController::Slot::A))
    {
        valuesJumped();
        sendChangeMessage();
    }
}

void EditorSession::startAudition()
{
    if (! auditionSnapshot.empty() || ! pending().has_value())
        return;
    for (const auto& c : pending()->changes)
    {
        auditionSnapshot.push_back ({ c.index, proc.getCurrentPreset().values[(size_t) c.index] });
        proc.setParameterValueByIndex (c.index, c.newValue);
    }
    proc.pushUiMidi (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100));
    sendChangeMessage();
}

void EditorSession::stopAudition()
{
    if (auditionSnapshot.empty())
        return;
    proc.pushUiMidi (juce::MidiMessage::noteOff (1, 60));
    for (const auto& [index, value] : auditionSnapshot)
        proc.setParameterValueByIndex (index, value);
    auditionSnapshot.clear();
    sendChangeMessage();
}

bool EditorSession::slotAddedByAi (int slot) const
{
    if (aiSession == nullptr)
        return false;
    const ModRoutes routes;
    if (slot < 0 || slot >= (int) routes.slots().size())
        return false;
    const auto& s = routes.slots()[(size_t) slot];
    const auto values = proc.getCurrentPreset().values;
    for (const auto& p : aiSession->proposals().appliedHistory())
        for (const auto& c : p.changes)
            if ((c.index == s.destination || c.index == s.source) && std::abs (values[(size_t) c.index] - c.newValue) < 1.0e-4f)
                return true;
    return false;
}

//==============================================================================
juce::String EditorSession::presetSourceText() const
{
    return edited ? juce::String ("edited, not saved") : sourceLabel (source);
}

void EditorSession::loadPreset (int index)
{
    if (index < 0 || index >= (int) store.all().size())
        return;
    stopAudition();
    const auto& info = store.all()[(size_t) index];
    proc.applyPreset ({ info.name, info.values });
    source = info.source;
    edited = false;
    if (aiSession != nullptr)
        aiSession->proposals().discard();
    if (currentStage == Stage::Proposed)
        currentStage = last ? Stage::Reverted : Stage::Idle;
    sendChangeMessage();
}

void EditorSession::stepPreset (int delta)
{
    const int n = (int) store.all().size();
    if (n == 0)
        return;
    int i = store.indexOf (proc.presetName);
    i = i < 0 ? (delta > 0 ? 0 : n - 1) : ((i + delta) % n + n) % n;
    loadPreset (i);
}

juce::String EditorSession::suggestedAuthor() const
{
    if (! savingCreditsClaude())
        return prefs.author;
    return prefs.author.isEmpty() ? juce::String ("Claude") : prefs.author + " with Claude";
}

int EditorSession::saveCurrent (const juce::String& name, juce::String& error, const juce::String& author)
{
    const bool byClaude = savingCreditsClaude();
    auto who = author.trim();
    if (byClaude && who.isNotEmpty() && ! who.containsIgnoreCase ("claude"))
        who << " with Claude";  // AI-written presets always credit Claude
    const int i = store.save (name, proc.getCurrentPreset().values, byClaude ? PresetSource::Claude : PresetSource::User,
                              byClaude ? lastSummary : juce::String(), error, who);
    if (i >= 0)
    {
        // Remember the person's own name for next time.
        auto own = who.upToFirstOccurrenceOf (" with Claude", false, true).trim();
        if (own.equalsIgnoreCase ("claude"))
            own = {};
        if (own != prefs.author && (own.isNotEmpty() || ! byClaude))
        {
            prefs.author = own;
            prefs.save();
        }
    }
    if (i >= 0)
    {
        proc.presetName = store.all()[(size_t) i].name;
        source = store.all()[(size_t) i].source;
        edited = false;
        library.add (proc.presetName, store.all()[(size_t) i].file);
    }
    sendChangeMessage();
    return i;
}

} // namespace autosynth::ui
