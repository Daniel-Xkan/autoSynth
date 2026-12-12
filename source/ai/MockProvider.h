#pragma once

// Offline providers for tests, CI and the harness (no key, no network).

#include "ai/LlmProvider.h"

#include <mutex>

namespace autosynth::ai
{

// Replays scripted responses in order. Each entry is either a Messages-API style response
//   {"content": [{"type": "tool_use", "id": "t1", "name": "set_parameters", "input": {...}}],
//    "stop_reason": "tool_use"}
// or an HTTP error {"http_status": 429, "headers": {"retry-after": "0"}, "body": {...}}.
// Every request it receives is recorded for inspection.
class ScriptedProvider final : public LlmProvider
{
public:
    explicit ScriptedProvider (juce::var responses, int maxRetries = 2);
    static std::unique_ptr<ScriptedProvider> fromJson (const juce::String& json, juce::String& error);

    juce::String name() const override { return "scripted-mock"; }
    ProviderCapabilities capabilities() const override { return { true, false, false, false }; }
    ChatResponse send (const ChatRequest& request, CancellationToken& cancel) override;

    std::vector<ChatRequest> receivedRequests() const;
    int remaining() const;

private:
    juce::Array<juce::var> script;
    int next = 0;
    int maxRetries;
    mutable std::mutex lock;
    std::vector<ChatRequest> received;
};

// A tiny rule-based stand-in for a model: maps keywords in the prompt ("bass", "pad",
// "darker", "wobble" ...) to tool calls. Lets the harness and the batch script run end to
// end offline. It is not a sound designer.
class KeywordMockProvider final : public LlmProvider
{
public:
    juce::String name() const override { return "keyword-mock"; }
    ProviderCapabilities capabilities() const override { return { true, false, false, false }; }
    ChatResponse send (const ChatRequest& request, CancellationToken& cancel) override;
};

} // namespace autosynth::ai
