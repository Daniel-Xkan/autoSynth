#pragma once

// The swappable model provider. v1 ships Claude (Anthropic Messages API) and a scripted mock.
// The interface is shaped so an OpenAI-compatible endpoint or a local Ollama server can be
// added without touching the agent: providers take neutral ChatRequests (tools as JSON
// Schema, tool calls and results as content blocks), the base URL is configurable, the API
// key is optional, and streaming is an optional capability.

#include "ai/AiTypes.h"
#include "ai/HttpTransport.h"

#include <memory>

namespace autosynth::ai
{

struct ProviderCapabilities
{
    bool toolUse = true;
    bool streaming = false;
    bool promptCaching = false;
    bool requiresApiKey = true;
};

struct ProviderConfig
{
    juce::String kind = "claude";  // "claude", "mock"; later "openai", "ollama"
    juce::String model = "claude-sonnet-5-5";
    juce::String baseUrl;          // empty = provider default
    juce::String apiKey;           // may be empty for local providers
    int timeoutSeconds = 120;
    int maxRetries = 2;            // retries for rate limits, overload, 5xx and network errors
    // Claude specifics (ignored by other providers).
    juce::String anthropicVersion = "2023-06-01";
    juce::String effort = "medium";  // output_config.effort; empty = API default
    bool refusalFallback = true;     // server-side fallback model when the main model declines
};

class LlmProvider
{
public:
    virtual ~LlmProvider() = default;

    virtual juce::String name() const = 0;
    virtual ProviderCapabilities capabilities() const = 0;

    // One request/response exchange, including retries. Blocking: call from a background
    // thread. Never throws; failures are reported in ChatResponse::error.
    virtual ChatResponse send (const ChatRequest& request, CancellationToken& cancel) = 0;
};

// Builds the provider for `config`. Returns nullptr and sets `error` for unknown kinds or
// kinds not implemented yet. `transport` defaults to the real network.
std::unique_ptr<LlmProvider> createProvider (const ProviderConfig& config, juce::String& error,
                                             std::shared_ptr<HttpTransport> transport = nullptr);

// Retry helper shared by HTTP providers: calls `attempt` until it succeeds, fails with a
// non-retryable error, the retry budget is used, or `cancel` fires. Backoff honours
// retry-after, otherwise 1 s, 2 s, 4 s ... capped at 30 s.
ChatResponse sendWithRetries (int maxRetries, CancellationToken& cancel, const std::function<ChatResponse()>& attempt);

} // namespace autosynth::ai
