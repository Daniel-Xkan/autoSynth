#pragma once

// Claude through the Anthropic Messages API (POST {baseUrl}/v1/messages) with tool use.
// Non-streaming in v1. The system prompt and tool list are marked for prompt caching, so a
// long conversation pays for the parameter catalogue once per cache window.

#include "ai/LlmProvider.h"

namespace autosynth::ai
{

class ClaudeProvider final : public LlmProvider
{
public:
    ClaudeProvider (ProviderConfig config, std::shared_ptr<HttpTransport> transport);

    juce::String name() const override { return "claude"; }
    ProviderCapabilities capabilities() const override { return { true, false, true, true }; }
    ChatResponse send (const ChatRequest& request, CancellationToken& cancel) override;

    // Exposed for tests.
    juce::var buildRequestBody (const ChatRequest& request) const;
    static ChatResponse parseResponse (int status, const juce::String& body, const juce::StringPairArray& headers);
    juce::String endpoint() const;

private:
    ChatResponse sendOnce (const ChatRequest& request, CancellationToken& cancel);

    ProviderConfig config;
    std::shared_ptr<HttpTransport> transport;
};

} // namespace autosynth::ai
