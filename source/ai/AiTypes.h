#pragma once

// Provider-neutral chat types for the AI sound designer.
//
// The shapes follow the common denominator of the Anthropic Messages API, OpenAI-compatible
// chat completions and Ollama: a list of user/assistant messages whose content is text,
// tool calls (assistant) and tool results (user). Each provider converts to and from its own
// wire format. Provider-specific blocks that must be echoed back unchanged (for example
// Claude's thinking blocks) are kept in Message::providerRaw.

#include <juce_core/juce_core.h>

#include <atomic>
#include <functional>
#include <mutex>
#include <vector>

namespace autosynth::ai
{

enum class Role
{
    User,
    Assistant
};

struct ContentBlock
{
    enum class Type
    {
        Text,
        ToolUse,    // assistant asks to run a tool
        ToolResult  // user returns a tool's output
    };

    Type type = Type::Text;
    juce::String text;       // Text, or the result body for ToolResult
    juce::String id;         // ToolUse id, or the id a ToolResult answers
    juce::String name;       // ToolUse tool name
    juce::var input;         // ToolUse arguments (JSON object)
    bool isError = false;    // ToolResult only

    static ContentBlock makeText (const juce::String& t)
    {
        ContentBlock b;
        b.text = t;
        return b;
    }
    static ContentBlock makeToolUse (const juce::String& id, const juce::String& name, const juce::var& input)
    {
        ContentBlock b;
        b.type = Type::ToolUse;
        b.id = id;
        b.name = name;
        b.input = input;
        return b;
    }
    static ContentBlock makeToolResult (const juce::String& toolUseId, const juce::String& body, bool error)
    {
        ContentBlock b;
        b.type = Type::ToolResult;
        b.id = toolUseId;
        b.text = body;
        b.isError = error;
        return b;
    }
};

struct Message
{
    Role role = Role::User;
    std::vector<ContentBlock> content;
    // The provider's own encoding of this message's content, echoed back verbatim on later
    // requests when set (keeps thinking/fallback blocks intact). Empty for user messages.
    juce::var providerRaw;

    juce::String allText() const;
};

struct ToolDefinition
{
    juce::String name;
    juce::String description;
    juce::var inputSchema;  // JSON Schema object
};

enum class StopReason
{
    EndTurn,
    ToolUse,
    MaxTokens,
    Refusal,
    Other
};

enum class ErrorKind
{
    None,
    NoApiKey,
    Auth,            // 401 / 403
    BadRequest,      // 400 / 404 / 413 / 422
    RateLimited,     // 429
    Overloaded,      // 529
    Server,          // other 5xx
    Timeout,
    Network,         // could not connect / connection dropped
    Cancelled,
    InvalidResponse, // unparsable or unexpected body
    Refusal,         // the model declined
    NotImplemented
};

const char* toString (ErrorKind);
// True for errors worth retrying with backoff.
bool isRetryable (ErrorKind);

struct Usage
{
    int inputTokens = 0;
    int outputTokens = 0;
    int cacheReadTokens = 0;
    int cacheWriteTokens = 0;

    Usage& operator+= (const Usage& o)
    {
        inputTokens += o.inputTokens;
        outputTokens += o.outputTokens;
        cacheReadTokens += o.cacheReadTokens;
        cacheWriteTokens += o.cacheWriteTokens;
        return *this;
    }
};

struct ChatRequest
{
    juce::String system;  // stable system prompt (cached where the provider supports it)
    std::vector<Message> messages;
    std::vector<ToolDefinition> tools;
    int maxTokens = 16000;
    // Optional streaming hook: providers that stream call it with text as it arrives.
    // Providers that do not stream ignore it and return the whole response at once.
    std::function<void (const juce::String&)> onTextDelta;
};

struct ChatResponse
{
    ErrorKind error = ErrorKind::None;
    juce::String errorMessage;
    int httpStatus = 0;
    double retryAfterSeconds = 0.0;  // from the server, 0 if not given
    int attempts = 0;

    Message message;  // role Assistant
    StopReason stopReason = StopReason::EndTurn;
    juce::String model;  // the model that actually answered
    Usage usage;

    bool ok() const noexcept { return error == ErrorKind::None; }
};

//==============================================================================
// Cancellation shared between the requesting thread and the worker. cancel() may be called
// from any thread (never the audio thread). Long waits register an abort callback.
class CancellationToken
{
public:
    void cancel();
    bool isCancelled() const noexcept { return cancelled.load(); }
    void reset() { cancelled = false; }

    // Sleeps up to `seconds`; returns false if cancelled meanwhile.
    bool sleepFor (double seconds);

    // Registers a callback run by cancel() (e.g. to abort a blocking socket read).
    // Returns an id for removeAbortCallback.
    int addAbortCallback (std::function<void()> fn);
    void removeAbortCallback (int id);

private:
    std::atomic<bool> cancelled { false };
    std::mutex lock;
    std::vector<std::pair<int, std::function<void()>>> callbacks;
    int nextId = 1;
    juce::WaitableEvent wake { true };
};

// JSON helpers.
juce::var makeObject (std::initializer_list<std::pair<const char*, juce::var>> props);
juce::String toCompactJson (const juce::var& v);

} // namespace autosynth::ai
