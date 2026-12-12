#pragma once

// Minimal blocking HTTP POST used by the providers. Call it from a background thread only
// (never the audio thread, never the message thread in a plugin). Swappable so tests can
// run without a network.

#include "ai/AiTypes.h"

#include <memory>

namespace autosynth::ai
{

struct HttpRequest
{
    juce::String url;
    juce::StringPairArray headers;
    juce::String body;
    int timeoutMs = 120000;
};

struct HttpResponse
{
    int status = 0;  // 0 = no HTTP response (connection failed, timeout, cancelled)
    juce::String body;
    juce::StringPairArray headers;
    bool timedOut = false;
    bool cancelled = false;
    juce::String transportError;
};

class HttpTransport
{
public:
    virtual ~HttpTransport() = default;
    virtual HttpResponse post (const HttpRequest& request, CancellationToken& cancel) = 0;
};

// Default transport built on juce::WebInputStream (NSURLSession on macOS).
std::unique_ptr<HttpTransport> createDefaultHttpTransport();

} // namespace autosynth::ai
