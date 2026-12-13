#include "ai/AiAgent.h"

#include <juce_events/juce_events.h>

#include <algorithm>
#include <cmath>

namespace autosynth::ai
{

namespace
{
ToolDefinition analyzeSoundDefinition()
{
    auto prop = [] (const char* type, const juce::String& description) { return makeObject ({ { "type", type }, { "description", description } }); };
    auto* props = new juce::DynamicObject();
    props->setProperty ("patch", makeObject ({ { "type", "string" },
                                               { "enum", juce::Array<juce::var> { "proposed", "current" } },
                                               { "description", "proposed (default): the patch with your changes so far. "
                                                                "current: the patch as it was before this request." } }));
    props->setProperty ("note", prop ("integer", "MIDI note of the test note (default: the listening note, normally 60 = C4)."));
    props->setProperty ("hold_s", prop ("number", "Seconds the note is held before release (default 1.5)."));
    return { "analyze_sound",
             "Listens to a patch: renders a test note offline through the synth and measures it (loudness, brightness, "
             "noisiness, envelope, stereo image, pitch, movement over time). Returns labelled values with units and a "
             "plain-English summary. When a reference clip is loaded it also returns the gaps to close (reference minus "
             "patch, biggest first) and a gap score (0 = identical, 1 = just noticeable). Use it to check your changes.",
             makeObject ({ { "type", "object" }, { "properties", juce::var (props) } }) };
}

const char* kListeningPrompt =
    "\n## Listening\n"
    "You can hear your work: analyze_sound renders a test note of the patch and measures it. The measurements describe that "
    "one test note, so read them together with what you know about the parameters. When a reference clip is loaded, close its "
    "significant gaps, biggest first, without losing what the user asked for. Your proposal may be rendered and sent back to you "
    "for refinement before the user hears it.\n";

int countChanges (const std::vector<float>& a, const std::vector<float>& b)
{
    int n = 0;
    for (size_t i = 0; i < std::min (a.size(), b.size()); ++i)
        if (std::abs (a[i] - b[i]) > 1.0e-7f * std::max (1.0f, std::abs (a[i])))
            ++n;
    return n + (int) (std::max (a.size(), b.size()) - std::min (a.size(), b.size()));
}
} // namespace

AiAgent::AiAgent (LlmProvider& p, const PresetLibrary* lib)
    : provider (p), presets (lib), system (buildSystemPrompt()), tools (PatchToolbox::definitions (lib))
{
}

void AiAgent::setListener (SoundListener* l)
{
    soundListener = l;
    system = buildSystemPrompt();
    tools = PatchToolbox::definitions (presets);
    if (soundListener != nullptr)
    {
        system << kListeningPrompt;
        tools.push_back (analyzeSoundDefinition());
    }
}

ToolOutcome AiAgent::analyzeSound (const juce::var& input, const PatchToolbox& toolbox, const std::vector<float>& startPatch,
                                   CancellationToken& cancel)
{
    ToolOutcome o;
    auto fail = [&o] (const juce::String& message)
    {
        o.isError = true;
        o.result = toCompactJson (makeObject ({ { "error", message } }));
        return o;
    };
    if (soundListener == nullptr)
        return fail ("listening is not available");
    const auto which = input.getProperty ("patch", "proposed").toString().trim().toLowerCase();
    if (which != "proposed" && which != "current")
        return fail ("patch must be \"proposed\" or \"current\"");
    auto note = listen.note;
    if (const auto n = input.getProperty ("note", {}); ! n.isVoid())
    {
        const int v = (int) n;
        if (v < 0 || v > 127)
            return fail ("note must be a MIDI note 0-127");
        note.note = v;
    }
    if (const auto h = input.getProperty ("hold_s", {}); ! h.isVoid())
        note.holdSeconds = juce::jlimit (0.05, 8.0, (double) h);
    const auto hearing = soundListener->listen (which == "current" ? startPatch : toolbox.patch(), note, which + " patch", cancel);
    if (! hearing.ok)
        return fail ("could not render: " + hearing.error);
    o.result = toCompactJson (hearing.forModel);
    return o;
}

AiAgent::Exchange AiAgent::exchange (PatchToolbox& toolbox, const std::vector<float>& startPatch, TurnResult& result,
                                     juce::StringArray& texts, CancellationToken& cancel)
{
    for (int round = 0;; ++round)
    {
        if (round >= maxToolRounds)
        {
            // Close the exchange with an assistant message so the next request stays well-formed.
            Message note;
            note.role = Role::Assistant;
            note.content.push_back (ContentBlock::makeText ("(Stopped after " + juce::String (maxToolRounds) + " tool rounds.)"));
            history.push_back (note);
            texts.add ("(Stopped: too many tool calls in one turn; the changes so far are in the proposal.)");
            return Exchange::ToolLimit;
        }

        ChatRequest req;
        req.system = system;
        req.messages = history;
        req.tools = tools;
        req.maxTokens = maxTokens;

        auto res = provider.send (req, cancel);
        ++result.requests;
        result.usage += res.usage;
        if (res.model.isNotEmpty())
            result.model = res.model;
        if (! res.ok())
        {
            result.error = res.error;
            result.errorMessage = res.errorMessage;
            return Exchange::Failed;
        }

        history.push_back (res.message);
        if (const auto t = res.message.allText(); t.isNotEmpty())
            texts.add (t);

        std::vector<ContentBlock> toolResults;
        for (const auto& b : res.message.content)
        {
            if (b.type != ContentBlock::Type::ToolUse)
                continue;
            const auto out = b.name == "analyze_sound" && soundListener != nullptr ? analyzeSound (b.input, toolbox, startPatch, cancel)
                                                                                   : toolbox.execute (b.name, b.input);
            result.toolCalls.push_back ({ b.name, b.input, out.result, out.isError });
            result.adjustments.addArray (out.adjustments);
            toolResults.push_back (ContentBlock::makeToolResult (b.id, out.result, out.isError));
        }

        if (toolResults.empty())
        {
            if (res.stopReason == StopReason::MaxTokens)
                texts.add ("(The reply was cut off at the token limit.)");
            return Exchange::Finished;
        }

        Message reply;  // all results of one assistant message go back in one user message
        reply.role = Role::User;
        reply.content = std::move (toolResults);
        history.push_back (std::move (reply));

        if (cancel.isCancelled())
        {
            result.error = ErrorKind::Cancelled;
            result.errorMessage = "cancelled";
            return Exchange::Failed;
        }
    }
}

void AiAgent::listenLoop (PatchToolbox& toolbox, const std::vector<float>& startPatch, TurnResult& result,
                          juce::StringArray& texts, CancellationToken& cancel)
{
    auto hear = [&] (int round, const std::vector<float>& previous) -> bool
    {
        ListenRound r;
        r.round = round;
        r.changedParameters = countChanges (previous, toolbox.patch());
        r.hearing = soundListener->listen (toolbox.patch(), listen.note, "proposed patch", cancel);
        if (cancel.isCancelled())
        {
            result.error = ErrorKind::Cancelled;
            result.errorMessage = "cancelled";
            return false;
        }
        result.listenRounds.push_back (r);
        if (onListenRound)
            onListenRound (r);
        if (! r.hearing.ok)
        {
            result.listenEnd = "render failed: " + r.hearing.error;
            return false;
        }
        return true;
    };

    if (! hear (0, startPatch))
        return;

    const int rounds = std::max (0, listen.maxRounds);
    if (rounds == 0)
        result.listenEnd = "round limit";
    for (int round = 1; round <= rounds; ++round)
    {
        if (stopListen.load())
        {
            result.listenEnd = "stopped by user";
            return;
        }
        if (cancel.isCancelled())
        {
            result.error = ErrorKind::Cancelled;
            result.errorMessage = "cancelled";
            return;
        }

        const bool hasRef = soundListener->hasReference();
        juce::String text;
        text << "[Listening round " << round << " of " << rounds << "] Your proposed patch was rendered and measured (JSON below). "
             << (hasRef ? "Compare it with the request and close the reference gaps, biggest first. "
                        : "Compare it with what the request asked for. ")
             << "If it already fits, reply without tool calls; otherwise adjust the patch with the tools"
             << (round < rounds ? " and it will be rendered again. " : ". This is the last round. ")
             << "Either way, end with one to three sentences for the user that describe the whole change from the original patch.\n"
             << toCompactJson (result.listenRounds.back().hearing.forModel);
        Message m;
        m.role = Role::User;
        m.content.push_back (ContentBlock::makeText (text));
        history.push_back (std::move (m));

        const auto before = toolbox.patch();
        juce::StringArray roundTexts;
        if (exchange (toolbox, startPatch, result, roundTexts, cancel) == Exchange::Failed)
            return;
        if (cancel.isCancelled())
        {
            result.error = ErrorKind::Cancelled;
            result.errorMessage = "cancelled";
            return;
        }
        if (! roundTexts.isEmpty())
            texts = roundTexts;  // the latest explanation replaces the draft's

        if (countChanges (before, toolbox.patch()) == 0)
        {
            result.listenEnd = "model satisfied";
            return;
        }
        if (! hear (round, before))
            return;
        if (round == rounds)
            result.listenEnd = "round limit";
    }
}

TurnResult AiAgent::runTurn (const juce::String& userText, const std::vector<float>& startPatch, CancellationToken& cancel)
{
    TurnResult result;
    const size_t rollback = history.size();
    PatchToolbox toolbox (startPatch, presets);
    toolbox.setUserTables (userTables);
    toolbox.setExtras (extras);
    stopListen = false;

    auto failed = [&]
    {
        history.resize (rollback);
        if (result.error == ErrorKind::None)
            result.error = ErrorKind::Cancelled;
        result.patch = startPatch;
        return result;
    };

    juce::String prompt = userText;
    if (soundListener != nullptr && soundListener->hasReference())
    {
        // Tell the model about the reference and where the current patch stands against it.
        const auto now = soundListener->listen (toolbox.patch(), listen.note, "current patch", cancel);
        if (cancel.isCancelled())
        {
            result.error = ErrorKind::Cancelled;
            result.errorMessage = "cancelled";
            return failed();
        }
        if (prompt.trim().isEmpty())
            prompt = "Make the patch sound like the reference clip.";
        prompt << "\n\n[Reference clip \"" << soundListener->referenceName() << "\" is loaded: make the patch match it. "
               << "Its measurements, then the gaps between it and the current patch (reference minus patch); analyze_sound "
               << "measures your changes against it.]\nreference: " << toCompactJson (soundListener->referenceForModel());
        if (now.ok)
            prompt << "\ncurrent patch: " << toCompactJson (now.forModel);
    }

    Message user;
    user.role = Role::User;
    user.content.push_back (ContentBlock::makeText (prompt));
    history.push_back (user);

    juce::StringArray texts;
    if (exchange (toolbox, startPatch, result, texts, cancel) == Exchange::Failed)
        return failed();

    if (listen.enabled && soundListener != nullptr)
    {
        listenLoop (toolbox, startPatch, result, texts, cancel);
        if (result.error != ErrorKind::None)
            return failed();
    }

    result.text = texts.joinIntoString ("\n").trim();
    result.patch = toolbox.patch();
    return result;
}

//==============================================================================
AiSession::AiSession (std::unique_ptr<LlmProvider> p, PatchTarget& target, const PresetLibrary* presets, Dispatcher d)
    : providerImpl (std::move (p)), agentImpl (*providerImpl, presets), patchTarget (target), controller (target), dispatch (std::move (d))
{
    if (! dispatch)
        dispatch = [] (std::function<void()> fn)
        {
            if (juce::MessageManager::getInstanceWithoutCreating() != nullptr)
                juce::MessageManager::callAsync (std::move (fn));
            else
                fn();
        };
}

AiSession::~AiSession()
{
    alive->store (false);
    cancel();
    waitUntilIdle();
}

bool AiSession::sendPrompt (const juce::String& text, std::function<void (const TurnResult&)> onDone)
{
    // Read the starting patch here, on the caller's thread; the worker only sees the copy.
    return sendPrompt (text, controller.workingBase(), std::move (onDone));
}

bool AiSession::sendPrompt (const juce::String& text, std::vector<float> base, std::function<void (const TurnResult&)> onDone)
{
    if (busy.exchange (true))
        return false;
    if (worker.joinable())
        worker.join();
    cancelToken.reset();
    // The listener hears the live user wavetables (the AI only changes parameters); the tools
    // see their names and descriptions.
    const auto liveTables = patchTarget.getUserWavetables();
    UserTables infos {};
    for (size_t o = 0; o < liveTables.size(); ++o)
        if (liveTables[o].isValid())
            infos[o] = { liveTables[o].name, liveTables[o].description, liveTables[o].numFrames };
    agentImpl.setUserTables (infos);
    const auto liveTuning = patchTarget.getTuning();
    const auto liveShapes = patchTarget.getLfoShapes();
    PatchExtras extras;
    extras.tuningName = liveTuning.isStandard() ? juce::String() : liveTuning.name;
    for (int k = 0; k < kNumLfos; ++k)
        extras.customShapeNames[(size_t) k] = liveShapes[(size_t) k].isValid() ? liveShapes[(size_t) k].name : lfo::defaultCustom().name;
    agentImpl.setExtras (extras);
    if (listenerImpl != nullptr)
    {
        listenerImpl->setUserWavetables (liveTables);
        listenerImpl->setTuningAndShapes (liveTuning, liveShapes);
    }
    worker = std::thread ([this, prompt = text, startPatch = std::move (base), callback = std::move (onDone)]
    {
        dispatch ([this, stillAlive = alive, userPrompt = prompt, turn = agentImpl.runTurn (prompt, startPatch, cancelToken), callback]
        {
            if (! stillAlive->load())
                return;  // the session was destroyed before the result arrived
            if (turn.ok())
                controller.propose (turn.patch, userPrompt, turn.text, turn.adjustments);
            busy = false;
            if (callback)
                callback (turn);
        });
    });
    return true;
}

void AiSession::cancel()
{
    cancelToken.cancel();
}

bool AiSession::setListener (std::unique_ptr<SoundListener> l)
{
    if (busy.load())
        return false;
    agentImpl.setListener (l.get());
    listenerImpl = std::move (l);
    return true;
}

bool AiSession::setReferenceAudio (const juce::File& clip, juce::String& error)
{
    if (busy.load())
    {
        error = "a request is running; set the reference clip when it has finished";
        return false;
    }
    if (listenerImpl == nullptr)
    {
        error = "listening is not available (no sound listener attached)";
        return false;
    }
    return listenerImpl->setReferenceAudio (clip, error);
}

bool AiSession::clearReferenceAudio()
{
    if (busy.load() || listenerImpl == nullptr)
        return false;
    listenerImpl->clearReferenceAudio();
    return true;
}

void AiSession::waitUntilIdle()
{
    if (worker.joinable())
        worker.join();
}

} // namespace autosynth::ai
