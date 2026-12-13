#pragma once

// The conversation loop: user prompt -> model -> tool calls on a working copy of the patch ->
// tool results -> model ... -> final text. The conversation is kept between turns so the user
// can refine ("darker", "more movement"). Turns that fail are rolled back, so the history
// always stays valid for the next request.
//
// Listening (optional, needs a SoundListener): the analyze_sound tool lets the model render
// and measure the current or proposed patch at any time. With ListenSettings::enabled, the
// agent also runs a listen-and-refine loop after the model's draft: it renders the proposal,
// sends the measurements (and the gaps to a reference clip, if one is loaded) back to the
// model, and lets it adjust, up to ListenSettings::maxRounds times. All of this happens on
// the working copy inside one turn, so the user still gets exactly one proposal, diffed
// against the patch from before the turn.
//
// AiSession wraps an agent and a ProposalController and runs turns on a background thread.

#include "ai/Listening.h"
#include "ai/LlmProvider.h"
#include "ai/PatchTools.h"
#include "ai/Proposal.h"

#include <memory>
#include <thread>

namespace autosynth::ai
{

struct ToolCallLog
{
    juce::String name;
    juce::var input;
    juce::String result;
    bool isError = false;
};

struct TurnResult
{
    ErrorKind error = ErrorKind::None;
    juce::String errorMessage;
    juce::String text;              // the model's explanation
    std::vector<float> patch;       // working patch after the tool calls
    juce::StringArray adjustments;  // clamps / roundings reported to the model
    std::vector<ToolCallLog> toolCalls;
    Usage usage;
    int requests = 0;
    juce::String model;

    // Listen-and-refine loop (empty when listening is off). rounds[0] is the model's draft.
    std::vector<ListenRound> listenRounds;
    juce::String listenEnd;  // "model satisfied", "round limit", "stopped by user", "render failed"

    bool ok() const noexcept { return error == ErrorKind::None; }
};

class AiAgent
{
public:
    explicit AiAgent (LlmProvider& provider, const PresetLibrary* presets = nullptr);

    // Blocking; call from a background thread when the provider uses the network.
    TurnResult runTurn (const juce::String& userText, const std::vector<float>& startPatch, CancellationToken& cancel);

    void clearConversation() { history.clear(); }
    // Names and descriptions of the oscillators' own tables, for the next turns' tools.
    void setUserTables (const UserTables& t) { userTables = t; }
    void setExtras (const PatchExtras& e) { extras = e; }
    const std::vector<Message>& conversation() const noexcept { return history; }
    const juce::String& systemPrompt() const noexcept { return system; }
    const std::vector<ToolDefinition>& toolDefinitions() const noexcept { return tools; }

    // Attaches a listener (not owned; nullptr detaches). Adds the analyze_sound tool and a
    // short listening section to the system prompt. Call only while no turn is running.
    void setListener (SoundListener* listener);
    SoundListener* listener() const noexcept { return soundListener; }

    // Ends the listen-and-refine loop after the round in progress and keeps the proposal as
    // it is then. Any thread. (cancel() on the turn's token instead discards the whole turn.)
    void stopListening() { stopListen = true; }

    int maxToolRounds = 12;  // per model exchange: the draft, and each listening round
    int maxTokens = 16000;
    ListenSettings listen;
    // Called on the worker thread after each render of the loop (draft and every round).
    std::function<void (const ListenRound&)> onListenRound;

private:
    enum class Exchange
    {
        Finished,   // the model stopped calling tools
        ToolLimit,  // stopped after maxToolRounds
        Failed      // provider error or cancelled; result.error is set
    };
    // Runs model <-> tools until the model stops calling tools. Appends to `history`.
    Exchange exchange (PatchToolbox& toolbox, const std::vector<float>& startPatch, TurnResult& result,
                       juce::StringArray& texts, CancellationToken& cancel);
    ToolOutcome analyzeSound (const juce::var& input, const PatchToolbox& toolbox, const std::vector<float>& startPatch,
                              CancellationToken& cancel);
    void listenLoop (PatchToolbox& toolbox, const std::vector<float>& startPatch, TurnResult& result,
                     juce::StringArray& texts, CancellationToken& cancel);

    LlmProvider& provider;
    const PresetLibrary* presets;
    juce::String system;
    std::vector<ToolDefinition> tools;
    std::vector<Message> history;
    UserTables userTables {};
    PatchExtras extras;
    SoundListener* soundListener = nullptr;
    std::atomic<bool> stopListen { false };
};

class AiSession
{
public:
    // How results reach the caller's thread. Default: juce::MessageManager::callAsync when a
    // message manager exists, otherwise straight from the worker thread.
    using Dispatcher = std::function<void (std::function<void()>)>;

    AiSession (std::unique_ptr<LlmProvider> provider, PatchTarget& target, const PresetLibrary* presets = nullptr,
               Dispatcher dispatcher = {});
    ~AiSession();

    // Starts a turn on the worker thread. Returns false if one is already running. When it
    // finishes, a successful turn becomes the pending proposal (replacing any earlier one)
    // and `onDone` is called through the dispatcher.
    bool sendPrompt (const juce::String& text, std::function<void (const TurnResult&)> onDone);
    // Same, but the model starts from `startPatch` instead of workingBase() (e.g. "start from
    // Init" in the chat panel). The proposal is still the difference from the live patch.
    bool sendPrompt (const juce::String& text, std::vector<float> startPatch, std::function<void (const TurnResult&)> onDone);
    // Discards the running turn (no proposal). Any point, including mid-listening.
    void cancel();
    // Ends listening after the current round and proposes the patch as it is.
    void stopListening() { agentImpl.stopListening(); }

    // Listening. The session owns the listener. setListener/setReferenceAudio return false
    // (and set `error`) while a turn is running.
    bool setListener (std::unique_ptr<SoundListener> listener);
    // A reference clip the model should match: it gets the gaps (clip minus patch) to close.
    bool setReferenceAudio (const juce::File& clip, juce::String& error);
    bool clearReferenceAudio();
    ListenSettings& listenSettings() noexcept { return agentImpl.listen; }
    bool isBusy() const noexcept { return busy.load(); }
    void waitUntilIdle();

    ProposalController& proposals() noexcept { return controller; }
    AiAgent& agent() noexcept { return agentImpl; }
    LlmProvider& provider() noexcept { return *providerImpl; }

private:
    std::unique_ptr<LlmProvider> providerImpl;
    std::unique_ptr<SoundListener> listenerImpl;
    AiAgent agentImpl;
    PatchTarget& patchTarget;
    ProposalController controller;
    Dispatcher dispatch;
    CancellationToken cancelToken;
    std::atomic<bool> busy { false };
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
    std::thread worker;
};

} // namespace autosynth::ai
