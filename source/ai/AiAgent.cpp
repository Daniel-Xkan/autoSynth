#include "ai/AiAgent.h"

#include <juce_events/juce_events.h>

namespace autosynth::ai
{

AiAgent::AiAgent (LlmProvider& p, const PresetLibrary* lib)
    : provider (p), presets (lib), system (buildSystemPrompt()), tools (PatchToolbox::definitions (lib))
{
}

TurnResult AiAgent::runTurn (const juce::String& userText, const std::vector<float>& startPatch, CancellationToken& cancel)
{
    TurnResult result;
    const size_t rollback = history.size();
    PatchToolbox toolbox (startPatch, presets);

    Message user;
    user.role = Role::User;
    user.content.push_back (ContentBlock::makeText (userText));
    history.push_back (user);

    juce::StringArray texts;
    for (int round = 0;; ++round)
    {
        if (round >= maxToolRounds)
        {
            // Close the turn with an assistant message so the next request stays well-formed.
            Message note;
            note.role = Role::Assistant;
            note.content.push_back (ContentBlock::makeText ("(Stopped after " + juce::String (maxToolRounds) + " tool rounds.)"));
            history.push_back (note);
            texts.add ("(Stopped: too many tool calls in one turn; the changes so far are in the proposal.)");
            break;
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
            history.resize (rollback);
            result.error = res.error;
            result.errorMessage = res.errorMessage;
            result.patch = startPatch;
            return result;
        }

        history.push_back (res.message);
        if (const auto t = res.message.allText(); t.isNotEmpty())
            texts.add (t);

        std::vector<ContentBlock> toolResults;
        for (const auto& b : res.message.content)
        {
            if (b.type != ContentBlock::Type::ToolUse)
                continue;
            const auto out = toolbox.execute (b.name, b.input);
            result.toolCalls.push_back ({ b.name, b.input, out.result, out.isError });
            result.adjustments.addArray (out.adjustments);
            toolResults.push_back (ContentBlock::makeToolResult (b.id, out.result, out.isError));
        }

        if (toolResults.empty())
        {
            if (res.stopReason == StopReason::MaxTokens)
                texts.add ("(The reply was cut off at the token limit.)");
            break;
        }

        Message reply;  // all results of one assistant message go back in one user message
        reply.role = Role::User;
        reply.content = std::move (toolResults);
        history.push_back (std::move (reply));

        if (cancel.isCancelled())
        {
            history.resize (rollback);
            result.error = ErrorKind::Cancelled;
            result.errorMessage = "cancelled";
            result.patch = startPatch;
            return result;
        }
    }

    result.text = texts.joinIntoString ("\n").trim();
    result.patch = toolbox.patch();
    return result;
}

//==============================================================================
AiSession::AiSession (std::unique_ptr<LlmProvider> p, PatchTarget& target, const PresetLibrary* presets, Dispatcher d)
    : providerImpl (std::move (p)), agentImpl (*providerImpl, presets), controller (target), dispatch (std::move (d))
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

void AiSession::waitUntilIdle()
{
    if (worker.joinable())
        worker.join();
}

} // namespace autosynth::ai
