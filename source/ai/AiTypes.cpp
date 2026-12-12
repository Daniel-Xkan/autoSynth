#include "ai/AiTypes.h"

#include <algorithm>

namespace autosynth::ai
{

juce::String Message::allText() const
{
    juce::StringArray parts;
    for (const auto& b : content)
        if (b.type == ContentBlock::Type::Text && b.text.isNotEmpty())
            parts.add (b.text);
    return parts.joinIntoString ("\n");
}

const char* toString (ErrorKind k)
{
    switch (k)
    {
        case ErrorKind::None:            return "none";
        case ErrorKind::NoApiKey:        return "no_api_key";
        case ErrorKind::Auth:            return "authentication";
        case ErrorKind::BadRequest:      return "bad_request";
        case ErrorKind::RateLimited:     return "rate_limited";
        case ErrorKind::Overloaded:      return "overloaded";
        case ErrorKind::Server:          return "server_error";
        case ErrorKind::Timeout:         return "timeout";
        case ErrorKind::Network:         return "network";
        case ErrorKind::Cancelled:       return "cancelled";
        case ErrorKind::InvalidResponse: return "invalid_response";
        case ErrorKind::Refusal:         return "refusal";
        case ErrorKind::NotImplemented:  return "not_implemented";
    }
    return "unknown";
}

bool isRetryable (ErrorKind k)
{
    return k == ErrorKind::RateLimited || k == ErrorKind::Overloaded || k == ErrorKind::Server
        || k == ErrorKind::Timeout || k == ErrorKind::Network;
}

//==============================================================================
void CancellationToken::cancel()
{
    cancelled = true;
    {
        // Run under the lock: removeAbortCallback() then cannot return while a callback is
        // still using the object it aborts (e.g. a stream about to be destroyed).
        std::lock_guard<std::mutex> g (lock);
        for (auto& c : callbacks)
            c.second();
    }
    wake.signal();
}

bool CancellationToken::sleepFor (double seconds)
{
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + seconds * 1000.0;
    while (! isCancelled())
    {
        const double left = deadline - juce::Time::getMillisecondCounterHiRes();
        if (left <= 0.0)
            return true;
        wake.wait ((int) std::min (left, 100.0));
    }
    return false;
}

int CancellationToken::addAbortCallback (std::function<void()> fn)
{
    std::lock_guard<std::mutex> g (lock);
    const int id = nextId++;
    callbacks.emplace_back (id, std::move (fn));
    return id;
}

void CancellationToken::removeAbortCallback (int id)
{
    std::lock_guard<std::mutex> g (lock);
    callbacks.erase (std::remove_if (callbacks.begin(), callbacks.end(), [id] (const auto& c) { return c.first == id; }),
                     callbacks.end());
}

//==============================================================================
juce::var makeObject (std::initializer_list<std::pair<const char*, juce::var>> props)
{
    auto* o = new juce::DynamicObject();
    for (const auto& p : props)
        o->setProperty (juce::Identifier (p.first), p.second);
    return juce::var (o);
}

juce::String toCompactJson (const juce::var& v)
{
    return juce::JSON::toString (v, juce::JSON::FormatOptions {}.withSpacing (juce::JSON::Spacing::none).withMaxDecimalPlaces (6));
}

} // namespace autosynth::ai
