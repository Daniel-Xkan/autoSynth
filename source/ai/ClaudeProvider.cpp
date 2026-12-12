#include "ai/ClaudeProvider.h"

#include "ai/MockProvider.h"

namespace autosynth::ai
{

namespace
{
const char* kDefaultBaseUrl = "https://api.anthropic.com";
const char* kFallbackBeta = "server-side-fallback-2026-07-01";

juce::var blockToWire (const ContentBlock& b)
{
    switch (b.type)
    {
        case ContentBlock::Type::Text:
            return makeObject ({ { "type", "text" }, { "text", b.text } });
        case ContentBlock::Type::ToolUse:
            return makeObject ({ { "type", "tool_use" }, { "id", b.id }, { "name", b.name },
                                 { "input", b.input.isObject() ? b.input : juce::var (new juce::DynamicObject()) } });
        case ContentBlock::Type::ToolResult:
        {
            auto o = makeObject ({ { "type", "tool_result" }, { "tool_use_id", b.id }, { "content", b.text } });
            if (b.isError)
                o.getDynamicObject()->setProperty ("is_error", true);
            return o;
        }
    }
    return {};
}

ErrorKind errorForStatus (int status)
{
    if (status == 401 || status == 403)
        return ErrorKind::Auth;
    if (status == 429)
        return ErrorKind::RateLimited;
    if (status == 529)
        return ErrorKind::Overloaded;
    if (status >= 500)
        return ErrorKind::Server;
    return ErrorKind::BadRequest;
}
} // namespace

//==============================================================================
ChatResponse sendWithRetries (int maxRetries, CancellationToken& cancel, const std::function<ChatResponse()>& attempt)
{
    ChatResponse r;
    for (int n = 0;; ++n)
    {
        if (cancel.isCancelled())
        {
            r = {};
            r.error = ErrorKind::Cancelled;
            r.errorMessage = "cancelled";
            r.attempts = n;
            return r;
        }
        r = attempt();
        r.attempts = n + 1;
        if (r.ok() || ! isRetryable (r.error) || n >= maxRetries)
            return r;
        const double wait = r.retryAfterSeconds > 0.0 ? std::min (r.retryAfterSeconds, 60.0)
                                                      : std::min (30.0, std::pow (2.0, (double) n));
        if (! cancel.sleepFor (wait))
        {
            r.error = ErrorKind::Cancelled;
            r.errorMessage = "cancelled";
            return r;
        }
    }
}

std::unique_ptr<LlmProvider> createProvider (const ProviderConfig& config, juce::String& error,
                                             std::shared_ptr<HttpTransport> transport)
{
    if (transport == nullptr)
        transport = std::shared_ptr<HttpTransport> (createDefaultHttpTransport());

    if (config.kind == "claude")
    {
        if (config.apiKey.isEmpty())
        {
            error = "No Anthropic API key. Set ANTHROPIC_API_KEY or store one in the Keychain (autosynth_ai --set-key).";
            return nullptr;
        }
        return std::make_unique<ClaudeProvider> (config, transport);
    }
    if (config.kind == "mock")
        return std::make_unique<KeywordMockProvider>();
    if (config.kind == "openai" || config.kind == "ollama")
    {
        error = "Provider '" + config.kind + "' is planned but not implemented yet.";
        return nullptr;
    }
    error = "Unknown provider '" + config.kind + "'.";
    return nullptr;
}

//==============================================================================
ClaudeProvider::ClaudeProvider (ProviderConfig c, std::shared_ptr<HttpTransport> t)
    : config (std::move (c)), transport (std::move (t))
{
    if (config.baseUrl.isEmpty())
        config.baseUrl = kDefaultBaseUrl;
}

juce::String ClaudeProvider::endpoint() const
{
    auto base = config.baseUrl.trimCharactersAtEnd ("/");
    if (base.endsWith ("/v1"))
        return base + "/messages";
    return base + "/v1/messages";
}

juce::var ClaudeProvider::buildRequestBody (const ChatRequest& request) const
{
    auto* root = new juce::DynamicObject();
    root->setProperty ("model", config.model);
    root->setProperty ("max_tokens", request.maxTokens);

    if (request.system.isNotEmpty())
    {
        juce::Array<juce::var> sys;
        // Tools render before the system prompt, so this breakpoint caches both.
        sys.add (makeObject ({ { "type", "text" }, { "text", request.system },
                               { "cache_control", makeObject ({ { "type", "ephemeral" } }) } }));
        root->setProperty ("system", sys);
    }

    if (! request.tools.empty())
    {
        juce::Array<juce::var> tools;
        for (const auto& t : request.tools)
            tools.add (makeObject ({ { "name", t.name }, { "description", t.description }, { "input_schema", t.inputSchema } }));
        root->setProperty ("tools", tools);
    }

    juce::Array<juce::var> messages;
    for (const auto& m : request.messages)
    {
        juce::var content;
        if (m.role == Role::Assistant && m.providerRaw.isArray())
            content = m.providerRaw;  // echo thinking / fallback blocks back unchanged
        else
        {
            juce::Array<juce::var> blocks;
            for (const auto& b : m.content)
                blocks.add (blockToWire (b));
            content = blocks;
        }
        messages.add (makeObject ({ { "role", m.role == Role::User ? "user" : "assistant" }, { "content", content } }));
    }
    root->setProperty ("messages", messages);

    if (config.effort.isNotEmpty())
        root->setProperty ("output_config", makeObject ({ { "effort", config.effort } }));
    if (config.refusalFallback)
        root->setProperty ("fallbacks", "default");
    return juce::var (root);
}

ChatResponse ClaudeProvider::parseResponse (int status, const juce::String& body, const juce::StringPairArray& headers)
{
    ChatResponse r;
    r.httpStatus = status;
    const auto json = juce::JSON::parse (body);

    if (status != 200)
    {
        r.error = errorForStatus (status);
        const auto retryAfter = headers.getValue ("retry-after", {});
        if (retryAfter.isNotEmpty())
            r.retryAfterSeconds = retryAfter.getDoubleValue();
        const auto err = json.getProperty ("error", {});
        const auto type = err.getProperty ("type", "").toString();
        const auto msg = err.getProperty ("message", "").toString();
        if (type == "overloaded_error")
            r.error = ErrorKind::Overloaded;
        else if (type == "rate_limit_error")
            r.error = ErrorKind::RateLimited;
        r.errorMessage = "HTTP " + juce::String (status) + (type.isNotEmpty() ? " " + type : juce::String())
                       + (msg.isNotEmpty() ? ": " + msg : (body.isNotEmpty() ? ": " + body.substring (0, 300) : juce::String()));
        return r;
    }

    const auto content = json.getProperty ("content", {});
    if (! json.isObject() || ! content.isArray())
    {
        r.error = ErrorKind::InvalidResponse;
        r.errorMessage = "unexpected response: " + body.substring (0, 300);
        return r;
    }

    r.model = json.getProperty ("model", "").toString();
    r.message.role = Role::Assistant;
    r.message.providerRaw = content;
    for (const auto& b : *content.getArray())
    {
        const auto type = b.getProperty ("type", "").toString();
        if (type == "text")
            r.message.content.push_back (ContentBlock::makeText (b.getProperty ("text", "").toString()));
        else if (type == "tool_use")
            r.message.content.push_back (ContentBlock::makeToolUse (b.getProperty ("id", "").toString(),
                                                                    b.getProperty ("name", "").toString(),
                                                                    b.getProperty ("input", {})));
        // thinking, redacted_thinking, fallback ... stay in providerRaw only.
    }

    const auto stop = json.getProperty ("stop_reason", "").toString();
    if (stop == "tool_use")
        r.stopReason = StopReason::ToolUse;
    else if (stop == "end_turn" || stop == "stop_sequence")
        r.stopReason = StopReason::EndTurn;
    else if (stop == "max_tokens")
        r.stopReason = StopReason::MaxTokens;
    else if (stop == "refusal")
    {
        r.stopReason = StopReason::Refusal;
        r.error = ErrorKind::Refusal;
        const auto details = json.getProperty ("stop_details", {});
        r.errorMessage = "The model declined this request"
                       + (details.isObject() ? " (" + details.getProperty ("category", "unspecified").toString() + ")" : juce::String())
                       + ".";
    }
    else
        r.stopReason = StopReason::Other;

    const auto usage = json.getProperty ("usage", {});
    r.usage.inputTokens = (int) usage.getProperty ("input_tokens", 0);
    r.usage.outputTokens = (int) usage.getProperty ("output_tokens", 0);
    r.usage.cacheReadTokens = (int) usage.getProperty ("cache_read_input_tokens", 0);
    r.usage.cacheWriteTokens = (int) usage.getProperty ("cache_creation_input_tokens", 0);
    return r;
}

ChatResponse ClaudeProvider::sendOnce (const ChatRequest& request, CancellationToken& cancel)
{
    HttpRequest http;
    http.url = endpoint();
    http.timeoutMs = config.timeoutSeconds * 1000;
    http.body = toCompactJson (buildRequestBody (request));
    http.headers.set ("x-api-key", config.apiKey);
    http.headers.set ("anthropic-version", config.anthropicVersion);
    http.headers.set ("content-type", "application/json");
    if (config.refusalFallback)
        http.headers.set ("anthropic-beta", kFallbackBeta);

    const auto res = transport->post (http, cancel);
    if (res.cancelled || cancel.isCancelled())
    {
        ChatResponse r;
        r.error = ErrorKind::Cancelled;
        r.errorMessage = "cancelled";
        return r;
    }
    if (res.status == 0)
    {
        ChatResponse r;
        r.error = res.timedOut ? ErrorKind::Timeout : ErrorKind::Network;
        r.errorMessage = res.transportError.isNotEmpty() ? res.transportError : juce::String ("network error");
        return r;
    }
    return parseResponse (res.status, res.body, res.headers);
}

ChatResponse ClaudeProvider::send (const ChatRequest& request, CancellationToken& cancel)
{
    return sendWithRetries (config.maxRetries, cancel, [&] { return sendOnce (request, cancel); });
}

} // namespace autosynth::ai
