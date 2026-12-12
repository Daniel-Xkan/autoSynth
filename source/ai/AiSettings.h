#pragma once

// User settings for the AI (provider, model, timeouts) and API key storage.
//
// Keys are the user's own ("bring your own key"). They live in the macOS Keychain as a
// generic password (service "com.autosynth.ai", account = provider kind). An environment
// variable (ANTHROPIC_API_KEY for Claude) overrides the Keychain, for the CLI harness and CI.
// Keys are never written to the settings file or to logs.

#include "ai/LlmProvider.h"

namespace autosynth::ai
{

struct AiSettings
{
    ProviderConfig provider;  // apiKey is never persisted
    int maxToolRounds = 12;
    bool listen = false;    // listen-and-refine loop on by default
    int listenRounds = 3;   // refinement rounds per request (0..10)

    // ~/Library/Application Support/autoSynth/ai-settings.json
    static juce::File defaultFile();
    static AiSettings load (const juce::File& file = defaultFile());
    bool save (const juce::File& file = defaultFile()) const;

    juce::var toVar() const;
    static AiSettings fromVar (const juce::var& v);
};

namespace keystore
{
constexpr const char* kService = "com.autosynth.ai";

// Environment variable that overrides the stored key for a provider kind
// ("claude" -> ANTHROPIC_API_KEY, "openai" -> OPENAI_API_KEY), empty if none.
juce::String envVarFor (const juce::String& providerKind);

enum class Source
{
    None,
    Environment,
    Keychain
};

// Environment first, then the Keychain.
juce::String resolveApiKey (const juce::String& providerKind, Source* source = nullptr);

// Keychain access (macOS; returns false / empty elsewhere). `service` is overridable for tests.
bool storeKey (const juce::String& account, const juce::String& key, juce::String& error, const juce::String& service = kService);
juce::String loadKey (const juce::String& account, const juce::String& service = kService);
bool deleteKey (const juce::String& account, const juce::String& service = kService);
} // namespace keystore

} // namespace autosynth::ai
