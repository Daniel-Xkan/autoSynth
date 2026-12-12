#include "ai/MockProvider.h"

#include "ai/ClaudeProvider.h"

namespace autosynth::ai
{

ScriptedProvider::ScriptedProvider (juce::var responses, int retries) : maxRetries (retries)
{
    if (auto* a = responses.getArray())
        script = *a;
}

std::unique_ptr<ScriptedProvider> ScriptedProvider::fromJson (const juce::String& json, juce::String& error)
{
    juce::var parsed;
    const auto result = juce::JSON::parse (json, parsed);
    if (result.failed())
    {
        error = "mock script is not valid JSON: " + result.getErrorMessage();
        return nullptr;
    }
    auto responses = parsed.isArray() ? parsed : parsed.getProperty ("responses", {});
    if (! responses.isArray())
    {
        error = "mock script needs a \"responses\" array";
        return nullptr;
    }
    return std::make_unique<ScriptedProvider> (responses);
}

ChatResponse ScriptedProvider::send (const ChatRequest& request, CancellationToken& cancel)
{
    {
        std::lock_guard<std::mutex> g (lock);
        received.push_back (request);
    }
    return sendWithRetries (maxRetries, cancel, [this]
    {
        juce::var entry;
        {
            std::lock_guard<std::mutex> g (lock);
            if (next < script.size())
                entry = script[next++];
        }
        if (entry.isVoid())
        {
            const auto body = makeObject ({ { "content", juce::Array<juce::var> { makeObject ({ { "type", "text" }, { "text", "(mock script exhausted)" } }) } },
                                            { "stop_reason", "end_turn" } });
            return ClaudeProvider::parseResponse (200, toCompactJson (body), {});
        }
        const int status = (int) entry.getProperty ("http_status", 200);
        juce::StringPairArray headers;
        if (auto* h = entry.getProperty ("headers", {}).getDynamicObject())
            for (const auto& kv : h->getProperties())
                headers.set (kv.name.toString(), kv.value.toString());
        const auto body = status == 200 ? entry : entry.getProperty ("body", {});
        return ClaudeProvider::parseResponse (status, toCompactJson (body), headers);
    });
}

std::vector<ChatRequest> ScriptedProvider::receivedRequests() const
{
    std::lock_guard<std::mutex> g (lock);
    return received;
}

int ScriptedProvider::remaining() const
{
    std::lock_guard<std::mutex> g (lock);
    return script.size() - next;
}

//==============================================================================
ChatResponse KeywordMockProvider::send (const ChatRequest& request, CancellationToken& cancel)
{
    ChatResponse r;
    if (cancel.isCancelled())
    {
        r.error = ErrorKind::Cancelled;
        return r;
    }
    r.model = "keyword-mock";
    r.message.role = Role::Assistant;
    r.attempts = 1;

    const auto& last = request.messages.back();
    const bool answeringTools = ! last.content.empty() && last.content.front().type == ContentBlock::Type::ToolResult;
    if (answeringTools)
    {
        r.message.content.push_back (ContentBlock::makeText ("(mock) Adjusted the patch using keyword rules."));
        r.stopReason = StopReason::EndTurn;
        return r;
    }

    const auto prompt = last.allText().toLowerCase();
    auto has = [&] (std::initializer_list<const char*> words)
    {
        for (auto* w : words)
            if (prompt.contains (w))
                return true;
        return false;
    };

    auto* v = new juce::DynamicObject();
    juce::Array<juce::var> mods;
    auto set = [v] (const char* id, juce::var value) { v->setProperty (id, value); };

    if (has ({ "bass", "sub", "808" }))
    {
        set ("voice_mode", "Mono");
        set ("osc1_octave", -1);
        set ("sub_enable", true);
        set ("sub_level", 0.5);
        set ("filter1_cutoff", 700);
    }
    if (has ({ "lead", "saw", "supersaw", "trance" }))
    {
        set ("osc1_position", 0.66);
        set ("osc1_unison_voices", 7);
        set ("osc1_unison_detune", 0.25);
        set ("osc1_level", 0.6);
    }
    if (has ({ "pad", "ambient", "atmos", "lush", "string" }))
    {
        set ("env1_attack", 0.8);
        set ("env1_release", 2.0);
        set ("chorus_enable", true);
        set ("reverb_enable", true);
        set ("reverb_mix", 0.35);
    }
    if (has ({ "pluck", "keys", "stab", "short" }))
    {
        set ("env1_attack", 0.002);
        set ("env1_decay", 0.3);
        set ("env1_sustain", 0.0);
        set ("env1_release", 0.25);
    }
    if (has ({ "bell", "metal", "glass" }))
        set ("osc1_wavetable", "FM Bells");
    if (has ({ "vocal", "choir", "voice", "vowel" }))
        set ("osc1_wavetable", "Vocal Formants");
    if (has ({ "organ" }))
        set ("osc1_wavetable", "Organ Drawbars");
    if (has ({ "bright", "airy", "crisp" }))
        set ("filter1_cutoff", 12000);
    if (has ({ "warm", "muffled", "mellow" }))
        set ("filter1_cutoff", 1200);
    if (has ({ "darker" }))
        set ("filter1_cutoff", 500);
    else if (has ({ "dark" }))
        set ("filter1_cutoff", 900);
    if (has ({ "distort", "dirty", "grit", "aggressive", "growl" }))
    {
        set ("dist_enable", true);
        set ("dist_drive", 18);
    }
    if (has ({ "echo", "delay" }))
        set ("delay_enable", true);
    if (has ({ "reverb", "space", "hall" }))
    {
        set ("reverb_enable", true);
        set ("reverb_size", 0.8);
    }
    if (has ({ "wobble", "movement", "moving", "evolving", "sweep", "pulsing" }))
        mods.add (makeObject ({ { "source", "LFO 1" }, { "destination", "filter1_cutoff" }, { "amount", 0.3 } }));
    if (has ({ "vibrato" }))
        mods.add (makeObject ({ { "source", "LFO 2" }, { "destination", "pitch_offset" }, { "amount", 0.004 } }));

    int id = 1;
    r.message.content.push_back (ContentBlock::makeText ("(mock) Applying keyword rules."));
    if (! v->getProperties().isEmpty())
        r.message.content.push_back (ContentBlock::makeToolUse ("mock_" + juce::String (id++), "set_parameters",
                                                                makeObject ({ { "values", juce::var (v) } })));
    else
        delete v;
    for (const auto& m : mods)
        r.message.content.push_back (ContentBlock::makeToolUse ("mock_" + juce::String (id++), "add_modulation", m));

    r.stopReason = id > 1 ? StopReason::ToolUse : StopReason::EndTurn;
    if (id == 1)
        r.message.content.back().text = "(mock) No keyword rule matched; the patch is unchanged.";
    return r;
}

} // namespace autosynth::ai
