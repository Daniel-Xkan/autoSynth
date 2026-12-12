#include "ai/HttpTransport.h"

#include <juce_events/juce_events.h>

namespace autosynth::ai
{

namespace
{
class JuceHttpTransport final : public HttpTransport
{
public:
    HttpResponse post (const HttpRequest& request, CancellationToken& cancel) override
    {
        jassert (! juce::MessageManager::existsAndIsCurrentThread());  // keep the message thread responsive

        HttpResponse r;
        if (cancel.isCancelled())
        {
            r.cancelled = true;
            return r;
        }

        juce::String headerText;
        for (const auto& key : request.headers.getAllKeys())
            headerText << key << ": " << request.headers[key] << "\r\n";

        const auto url = juce::URL (request.url).withPOSTData (request.body);
        juce::WebInputStream stream (url, true);
        stream.withExtraHeaders (headerText).withConnectionTimeout (request.timeoutMs);

        const int abortId = cancel.addAbortCallback ([&stream] { stream.cancel(); });
        const auto start = juce::Time::getMillisecondCounterHiRes();
        const bool connected = ! cancel.isCancelled() && stream.connect (nullptr);  // re-check: cancel may race the registration
        if (connected)
        {
            r.status = stream.getStatusCode();
            r.headers = stream.getResponseHeaders();
            juce::MemoryOutputStream out;
            char buffer[8192];
            while (! stream.isExhausted() && ! cancel.isCancelled())
            {
                const int n = stream.read (buffer, (int) sizeof (buffer));
                if (n <= 0)
                    break;
                out.write (buffer, (size_t) n);
            }
            r.body = out.toUTF8();
        }
        cancel.removeAbortCallback (abortId);

        const double elapsed = juce::Time::getMillisecondCounterHiRes() - start;
        if (cancel.isCancelled())
        {
            r.cancelled = true;
            r.status = 0;
        }
        else if (! connected || r.status == 0)
        {
            r.status = 0;
            r.timedOut = elapsed >= request.timeoutMs * 0.95;
            r.transportError = r.timedOut ? "request timed out" : "could not connect to " + juce::URL (request.url).getDomain();
        }
        return r;
    }
};
} // namespace

std::unique_ptr<HttpTransport> createDefaultHttpTransport()
{
    return std::make_unique<JuceHttpTransport>();
}

} // namespace autosynth::ai
