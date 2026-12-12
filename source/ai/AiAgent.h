#pragma once

// The conversation loop: user prompt -> model -> tool calls on a working copy of the patch ->
// tool results -> model ... -> final text. The conversation is kept between turns so the user
// can refine ("darker", "more movement"). Turns that fail are rolled back, so the history
// always stays valid for the next request.
//
// AiSession wraps an agent and a ProposalController and runs turns on a background thread.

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

    bool ok() const noexcept { return error == ErrorKind::None; }
};

class AiAgent
{
public:
    explicit AiAgent (LlmProvider& provider, const PresetLibrary* presets = nullptr);

    // Blocking; call from a background thread when the provider uses the network.
    TurnResult runTurn (const juce::String& userText, const std::vector<float>& startPatch, CancellationToken& cancel);

    void clearConversation() { history.clear(); }
    const std::vector<Message>& conversation() const noexcept { return history; }
    const juce::String& systemPrompt() const noexcept { return system; }

    int maxToolRounds = 12;
    int maxTokens = 16000;

private:
    LlmProvider& provider;
    const PresetLibrary* presets;
    juce::String system;
    std::vector<ToolDefinition> tools;
    std::vector<Message> history;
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
    void cancel();
    bool isBusy() const noexcept { return busy.load(); }
    void waitUntilIdle();

    ProposalController& proposals() noexcept { return controller; }
    AiAgent& agent() noexcept { return agentImpl; }
    LlmProvider& provider() noexcept { return *providerImpl; }

private:
    std::unique_ptr<LlmProvider> providerImpl;
    AiAgent agentImpl;
    ProposalController controller;
    Dispatcher dispatch;
    CancellationToken cancelToken;
    std::atomic<bool> busy { false };
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
    std::thread worker;
};

} // namespace autosynth::ai
