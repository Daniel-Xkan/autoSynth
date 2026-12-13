// Tests for the AI engine: tool validation and clamping, the Claude wire format and error
// handling (offline, through a fake transport), proposals with apply/undo/redo/A-B, thread
// safety with the audio thread, and a mock-provider round trip from prompt to rendered audio.

#include "AllocTracking.h"
#include "ai/AiAgent.h"
#include "ai/AiSettings.h"
#include "ai/ClaudeProvider.h"
#include "ai/MockProvider.h"
#include "preset/Preset.h"
#include "render/OfflineRender.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdlib>
#include <thread>

using namespace autosynth;
using namespace autosynth::ai;
using Catch::Approx;

namespace
{
const juce::File sourceDir { AUTOSYNTH_SOURCE_DIR };

int idx (const char* id) { return paramIndex (id); }
const ParamSpec& spec (const char* id) { return parameterList()[(size_t) idx (id)]; }
juce::var parse (const juce::String& json) { return juce::JSON::parse (json); }

std::vector<float> defaults() { return preset::defaultValues(); }

// Records requests and returns canned HTTP responses.
struct FakeTransport final : HttpTransport
{
    std::vector<HttpRequest> requests;
    std::vector<HttpResponse> responses;
    size_t next = 0;

    HttpResponse post (const HttpRequest& r, CancellationToken& cancel) override
    {
        requests.push_back (r);
        if (cancel.isCancelled())
        {
            HttpResponse c;
            c.cancelled = true;
            return c;
        }
        return next < responses.size() ? responses[next++] : HttpResponse {};
    }

    static HttpResponse ok (const juce::String& body)
    {
        HttpResponse r;
        r.status = 200;
        r.body = body;
        return r;
    }
    static HttpResponse status (int code, const juce::String& body, const juce::String& retryAfter = {})
    {
        HttpResponse r;
        r.status = code;
        r.body = body;
        if (retryAfter.isNotEmpty())
            r.headers.set ("Retry-After", retryAfter);
        return r;
    }
};

// In-memory patch for controller tests.
struct VectorTarget final : PatchTarget
{
    std::vector<float> values = preset::defaultValues();
    int writes = 0;
    std::vector<float> getValues() const override { return values; }
    void setValues (const std::vector<ParamChange>& changes, bool useNew) override
    {
        for (const auto& c : changes)
            values[(size_t) c.index] = useNew ? c.newValue : c.oldValue;
        ++writes;
    }
};

ChatRequest simpleRequest()
{
    ChatRequest req;
    req.system = "system";
    Message m;
    m.content.push_back (ContentBlock::makeText ("hello"));
    req.messages.push_back (m);
    return req;
}

ProviderConfig claudeConfig()
{
    ProviderConfig c;
    c.apiKey = "test-key";
    return c;
}

const char* kTextResponse = R"({"id":"msg_1","type":"message","role":"assistant","model":"claude-sonnet-5-5",
    "content":[{"type":"text","text":"Done."}],"stop_reason":"end_turn",
    "usage":{"input_tokens":10,"output_tokens":3,"cache_read_input_tokens":7}})";
} // namespace

//==============================================================================
TEST_CASE ("value validation clamps, rounds and rejects", "[ai][tools]")
{
    SECTION ("floats clamp to range and report it")
    {
        auto c = validateValue (spec ("filter1_cutoff"), 50000);
        CHECK (c.ok);
        CHECK (c.adjusted);
        CHECK (c.value == Approx (20000.0f));
        CHECK (c.note.contains ("maximum"));

        c = validateValue (spec ("filter1_cutoff"), -5.0);
        CHECK (c.ok);
        CHECK (c.value == Approx (20.0f));
        CHECK (c.note.contains ("minimum"));

        c = validateValue (spec ("filter1_cutoff"), 800);
        CHECK (c.ok);
        CHECK_FALSE (c.adjusted);
        CHECK (c.value == Approx (800.0f));

        c = validateValue (spec ("filter1_cutoff"), "1200");  // numeric text is accepted
        CHECK (c.ok);
        CHECK (c.value == Approx (1200.0f));
    }
    SECTION ("ints round to their step")
    {
        auto c = validateValue (spec ("osc1_unison_voices"), 4.6);
        CHECK (c.ok);
        CHECK (c.adjusted);
        CHECK (c.value == 5.0f);
        CHECK (c.note.contains ("rounded"));
        c = validateValue (spec ("osc1_unison_voices"), 99);
        CHECK (c.value == 16.0f);
    }
    SECTION ("bools take true/false, on/off and 0/1")
    {
        CHECK (validateValue (spec ("reverb_enable"), true).value == 1.0f);
        CHECK (validateValue (spec ("reverb_enable"), "off").value == 0.0f);
        CHECK (validateValue (spec ("reverb_enable"), 1).value == 1.0f);
        CHECK_FALSE (validateValue (spec ("reverb_enable"), 0.5).ok);
        CHECK_FALSE (validateValue (spec ("reverb_enable"), "maybe").ok);
    }
    SECTION ("choices take their label in any case, or an index")
    {
        const auto& s = spec ("filter1_type");
        const auto lp24 = validateValue (s, "Low-pass 24");
        REQUIRE (lp24.ok);
        CHECK (validateValue (s, "low-pass 24").value == lp24.value);
        CHECK (validateValue (s, "LOWPASS24").value == lp24.value);
        CHECK (validateValue (s, (int) lp24.value).value == lp24.value);
        const auto bad = validateValue (s, "Moog Ladder");
        CHECK_FALSE (bad.ok);
        CHECK (bad.note.contains ("Low-pass 24"));  // lists the valid options
        CHECK_FALSE (validateValue (s, 99).ok);
        CHECK (validateValue (spec ("mod1_destination"), "filter1_cutoff").ok);
        CHECK_FALSE (validateValue (spec ("mod1_destination"), "polyphony").ok);
    }
    SECTION ("non-numbers and non-finite values are rejected")
    {
        CHECK_FALSE (validateValue (spec ("osc1_level"), true).ok);
        CHECK_FALSE (validateValue (spec ("osc1_level"), "loud").ok);
        CHECK_FALSE (validateValue (spec ("osc1_level"), juce::var()).ok);
        CHECK_FALSE (validateValue (spec ("osc1_level"), std::nan ("")).ok);
    }
}

TEST_CASE ("set_parameters applies a batch and reports clamps and rejections", "[ai][tools]")
{
    PatchToolbox tb (defaults());
    const auto out = tb.execute ("set_parameters", parse (R"({"values": {
        "filter1_cutoff": 50000, "filter1_type": "band-pass 12", "osc1_level": 0.5,
        "nonsense_knob": 3, "voice_mode": "Duophonic"}})"));
    CHECK_FALSE (out.isError);
    const auto r = parse (out.result);
    CHECK ((double) r["applied"]["filter1_cutoff"] == Approx (20000.0));
    CHECK (r["applied"]["filter1_type"].toString() == "Band-pass 12");
    CHECK (r["rejected"]["nonsense_knob"].toString().contains ("unknown"));
    CHECK (r["rejected"]["voice_mode"].toString().contains ("Poly"));
    REQUIRE (out.adjustments.size() == 1);
    CHECK (out.adjustments[0].startsWith ("filter1_cutoff"));

    CHECK (tb.patch()[(size_t) idx ("filter1_cutoff")] == Approx (20000.0f));
    CHECK (tb.patch()[(size_t) idx ("osc1_level")] == Approx (0.5f));
    CHECK (tb.patch()[(size_t) idx ("voice_mode")] == spec ("voice_mode").defaultValue);  // rejected -> unchanged

    // Nothing valid -> error result; malformed input -> error.
    CHECK (tb.execute ("set_parameters", parse (R"({"values": {"nope": 1}})")).isError);
    CHECK (tb.execute ("set_parameters", parse (R"({"values": 5})")).isError);
    // Lenient: the map at the top level is accepted.
    CHECK_FALSE (tb.execute ("set_parameters", parse (R"({"osc1_pan": -0.5})")).isError);
    CHECK (tb.patch()[(size_t) idx ("osc1_pan")] == Approx (-0.5f));
    // Unknown tools are reported, not fatal.
    CHECK (tb.execute ("make_it_good", {}).isError);
}

TEST_CASE ("modulation tools manage the mod matrix", "[ai][tools]")
{
    PatchToolbox tb (defaults());
    auto r = tb.addModulation (parse (R"({"source":"LFO 1","destination":"filter1_cutoff","amount":0.4})"));
    REQUIRE_FALSE (r.isError);
    CHECK ((int) parse (r.result)["slot"] == 1);

    // Same source and destination updates the slot; amount is clamped.
    r = tb.addModulation (parse (R"({"source":"lfo 1","destination":"filter1_cutoff","amount":3})"));
    REQUIRE_FALSE (r.isError);
    CHECK ((int) parse (r.result)["slot"] == 1);
    CHECK (tb.patch()[(size_t) idx ("mod1_amount")] == 1.0f);
    CHECK (r.adjustments.size() == 1);

    r = tb.addModulation (parse (R"({"source":"Env 2","destination":"osc1_position","amount":-0.2})"));
    CHECK ((int) parse (r.result)["slot"] == 2);

    CHECK (tb.addModulation (parse (R"({"source":"LFO 1","destination":"polyphony","amount":0.2})")).isError);   // not modulatable
    CHECK (tb.addModulation (parse (R"({"source":"Sunshine","destination":"osc1_level","amount":0.2})")).isError);
    CHECK (tb.addModulation (parse (R"({"source":"LFO 1","destination":"osc1_level"})")).isError);              // no amount

    const auto patch = parse (tb.getPatch ({}).result);
    REQUIRE (patch["modulation"].size() == 2);
    CHECK (patch["modulation"][1]["destination"].toString() == "osc1_position");

    // Remove by destination, then by slot.
    CHECK_FALSE (tb.removeModulation (parse (R"({"destination":"filter1_cutoff"})")).isError);
    CHECK (std::lround (tb.patch()[(size_t) idx ("mod1_destination")]) == 0);
    CHECK_FALSE (tb.removeModulation (parse (R"({"slot":2})")).isError);
    CHECK (tb.removeModulation (parse (R"({"slot":2})")).isError);  // already empty
    CHECK (tb.removeModulation (parse (R"({"slot":40})")).isError);

    // All slots used -> clear error.
    for (int i = 0; i < kNumModSlots; ++i)
        tb.addModulation (parse (juce::String (R"({"source":"Macro 1","destination":"%D","amount":0.1})")
                                     .replace ("%D", juce::String (choices::modDestinations()[(size_t) i + 1]))));
    const auto full = tb.addModulation (parse (R"({"source":"Macro 2","destination":"osc1_level","amount":0.1})"));
    CHECK (full.isError);
    CHECK (full.result.contains (juce::String (kNumModSlots)));
}

TEST_CASE ("load_wavetable, load_preset and get_patch", "[ai][tools]")
{
    PresetLibrary lib;
    lib.addDirectory (sourceDir.getChildFile ("presets"));
    REQUIRE (lib.names().contains ("Wobble Bass"));

    PatchToolbox tb (defaults(), &lib);
    CHECK (parse (tb.getPatch ({}).result)["values"].getDynamicObject()->getProperties().isEmpty());

    auto r = tb.loadWavetable (parse (R"({"oscillator":2,"wavetable":"fm bells","position":1.7})"));
    REQUIRE_FALSE (r.isError);
    CHECK (tb.patch()[(size_t) idx ("osc2_enable")] == 1.0f);  // turned on
    CHECK (tb.patch()[(size_t) idx ("osc2_position")] == 1.0f);  // clamped
    CHECK (r.adjustments.size() == 1);
    CHECK (tb.loadWavetable (parse (R"({"oscillator":4,"wavetable":"FM Bells"})")).isError);
    CHECK (tb.loadWavetable (parse (R"({"oscillator":1,"wavetable":"Square Wave Deluxe"})")).isError);

    const auto values = parse (tb.getPatch ({}).result)["values"];
    CHECK (values["osc2_wavetable"].toString() == "FM Bells");
    CHECK (values["osc2_enable"].isBool());
    CHECK (parse (tb.getPatch (parse (R"({"group":"osc1"})")).result)["values"].getDynamicObject()->getProperties().isEmpty());
    CHECK (parse (tb.getPatch (parse (R"({"group":"Filter 1","include_defaults":true})")).result)["values"]
               .getDynamicObject()->getProperties().size() == 10);

    r = tb.loadPreset (parse (R"({"name":"wobble bass"})"));
    REQUIRE_FALSE (r.isError);
    CHECK (tb.patch()[(size_t) idx ("filter1_cutoff")] == Approx (300.0f));
    CHECK (tb.loadPreset (parse (R"({"name":"Missing"})")).isError);

    // Without a library the tool is not offered.
    bool offered = false;
    for (const auto& d : PatchToolbox::definitions (nullptr))
        offered |= d.name == "load_preset";
    CHECK_FALSE (offered);
}

TEST_CASE ("tool definitions and system prompt come from the parameter list", "[ai][tools]")
{
    PresetLibrary lib;
    lib.addDirectory (sourceDir.getChildFile ("presets"));
    const auto defs = PatchToolbox::definitions (&lib);
    juce::StringArray names;
    for (const auto& d : defs)
    {
        names.add (d.name);
        CHECK (d.description.isNotEmpty());
        CHECK (d.inputSchema["type"].toString() == "object");
    }
    CHECK (names == juce::StringArray ({ "get_patch", "set_parameters", "add_modulation", "remove_modulation", "load_wavetable", "load_preset" }));

    const auto prompt = buildSystemPrompt();
    // Every parameter is listed, or its section is (a repeated section is one "osc2_*: same parameters as ..." line).
    for (const auto& s : parameterList())
        if (s.group != "Mod Matrix")
        {
            // Band copies (comp_low_gain, comp_mid_gain, ...) are one "comp_{low,mid,high}_gain: " line.
            auto banded = juce::String (s.id);
            for (const char* band : { "_low_", "_mid_", "_high_" })
                banded = banded.replace (band, "_{low,mid,high}_");
            CHECK ((prompt.contains (juce::String (s.id) + ": ") || prompt.contains (banded + ": ")
                    || prompt.contains (juce::String (s.id).upToFirstOccurrenceOf ("_", true, false) + "*: same parameters as ")));
        }
    CHECK (prompt.contains ("osc2_*: same parameters as Oscillator 1 with osc2_ for osc1_; defaults that differ: osc2_enable off"));
    CHECK (prompt.contains ("filter1_cutoff: 20..20000 Hz (mid 1000), def 8000 Hz ~mod"));
    CHECK (prompt.contains ("Low-pass 24"));
    CHECK (prompt.length() < 30000);  // ~7k tokens, cached

    // The committed params/parameters.json gives the identical prompt.
    std::vector<ParamSpec> fromFile;
    juce::String error;
    REQUIRE (parameterListFromJson (sourceDir.getChildFile ("params/parameters.json").loadFileAsString(), fromFile, error));
    CHECK (buildSystemPrompt (fromFile) == prompt);
}

TEST_CASE ("the AI sees the engine-upgrade parameters (oversampling, distortion mode, user wavetables)", "[ai][tools]")
{
    // The parameters added by the engine upgrades are in the catalogue the model reads...
    const auto prompt = buildSystemPrompt();
    CHECK (prompt.contains ("oversampling: 1x|2x|4x, def 2x"));
    CHECK (prompt.contains ("dist_mode: Global|Per Voice, def Global"));
    CHECK (prompt.contains ("Digital Steps|User"));

    // ...and the committed params/parameters.json (what the UI and AI read) lists them too.
    std::vector<ParamSpec> fromFile;
    juce::String error;
    REQUIRE (parameterListFromJson (sourceDir.getChildFile ("params/parameters.json").loadFileAsString(), fromFile, error));
    const auto inFile = [&] (const char* id)
    {
        return std::any_of (fromFile.begin(), fromFile.end(), [&] (const ParamSpec& s) { return s.id == id; });
    };
    CHECK (inFile ("oversampling"));
    CHECK (inFile ("dist_mode"));
    CHECK (fromFile.size() == parameterList().size());

    // The tools accept them.
    PatchToolbox tb (defaults());
    const auto out = tb.execute ("set_parameters", parse (R"({"values": {"oversampling": "4x", "dist_mode": "per voice"}})"));
    CHECK_FALSE (out.isError);
    const auto r = parse (out.result);
    CHECK (r["applied"]["oversampling"].toString() == "4x");
    CHECK (r["applied"]["dist_mode"].toString() == "Per Voice");
    CHECK (tb.patch()[(size_t) idx ("oversampling")] == 2.0f);
    CHECK (tb.patch()[(size_t) idx ("dist_mode")] == 1.0f);

    // load_wavetable offers the "User" table next to the built-in ones.
    const auto defs = PatchToolbox::definitions (nullptr);
    const auto wt = std::find_if (defs.begin(), defs.end(), [] (const ToolDefinition& d) { return d.name == "load_wavetable"; });
    REQUIRE (wt != defs.end());
    const auto* options = wt->inputSchema["properties"]["wavetable"]["enum"].getArray();
    REQUIRE (options != nullptr);
    CHECK (options->contains ("User"));
    CHECK (options->contains ("Basic Shapes"));
}

//==============================================================================
TEST_CASE ("Claude request body and headers", "[ai][claude]")
{
    auto transport = std::make_shared<FakeTransport>();
    transport->responses.push_back (FakeTransport::ok (kTextResponse));
    auto config = claudeConfig();
    config.baseUrl = "https://example.test/";
    ClaudeProvider claude (config, transport);

    ChatRequest req = simpleRequest();
    req.tools = PatchToolbox::definitions (nullptr);
    Message assistant;
    assistant.role = Role::Assistant;
    assistant.content.push_back (ContentBlock::makeToolUse ("toolu_1", "get_patch", parse ("{}")));
    req.messages.push_back (assistant);
    Message results;
    results.content.push_back (ContentBlock::makeToolResult ("toolu_1", "{\"values\":{}}", false));
    results.content.push_back (ContentBlock::makeToolResult ("toolu_2", "oops", true));
    req.messages.push_back (results);
    // A provider-raw assistant message is echoed verbatim (keeps thinking blocks).
    Message raw;
    raw.role = Role::Assistant;
    raw.providerRaw = parse (R"([{"type":"thinking","thinking":"","signature":"sig"},{"type":"text","text":"hi"}])");
    raw.content.push_back (ContentBlock::makeText ("hi"));
    req.messages.push_back (raw);

    CancellationToken cancel;
    const auto res = claude.send (req, cancel);
    REQUIRE (res.ok());
    CHECK (res.message.allText() == "Done.");
    CHECK (res.usage.cacheReadTokens == 7);

    REQUIRE (transport->requests.size() == 1);
    const auto& http = transport->requests[0];
    CHECK (http.url == "https://example.test/v1/messages");
    CHECK (http.headers["x-api-key"] == "test-key");
    CHECK (http.headers["anthropic-version"] == "2023-06-01");
    CHECK (http.headers["content-type"] == "application/json");
    CHECK (http.timeoutMs == 120000);

    const auto body = parse (http.body);
    CHECK (body["model"].toString() == "claude-sonnet-5-5");
    CHECK ((int) body["max_tokens"] == 16000);
    CHECK (body["system"][0]["cache_control"]["type"].toString() == "ephemeral");
    CHECK (body["tools"].size() == 5);
    CHECK (body["tools"][1]["input_schema"]["required"][0].toString() == "values");
    CHECK (body["output_config"]["effort"].toString() == "medium");
    const auto msgs = body["messages"];
    REQUIRE (msgs.size() == 4);
    CHECK (msgs[0]["role"].toString() == "user");
    CHECK (msgs[0]["content"][0]["text"].toString() == "hello");
    CHECK (msgs[1]["content"][0]["type"].toString() == "tool_use");
    CHECK (msgs[2]["content"][0]["type"].toString() == "tool_result");
    CHECK (msgs[2]["content"][0]["tool_use_id"].toString() == "toolu_1");
    CHECK (msgs[2]["content"][1]["is_error"]);
    CHECK (msgs[3]["content"][0]["type"].toString() == "thinking");
}

TEST_CASE ("Claude responses: tool use, refusal and API errors", "[ai][claude]")
{
    auto r = ClaudeProvider::parseResponse (200, R"({"content":[{"type":"thinking","thinking":""},
        {"type":"tool_use","id":"t1","name":"set_parameters","input":{"values":{"osc1_level":0.3}}}],
        "stop_reason":"tool_use","usage":{"input_tokens":5,"output_tokens":9}})", {});
    REQUIRE (r.ok());
    CHECK (r.stopReason == StopReason::ToolUse);
    REQUIRE (r.message.content.size() == 1);  // thinking stays in providerRaw only
    CHECK (r.message.content[0].name == "set_parameters");
    CHECK ((double) r.message.content[0].input["values"]["osc1_level"] == Approx (0.3));
    CHECK (r.message.providerRaw.size() == 2);

    r = ClaudeProvider::parseResponse (200, R"({"content":[],"stop_reason":"refusal","stop_details":{"type":"refusal","category":"cyber"}})", {});
    CHECK (r.error == ErrorKind::Refusal);
    CHECK (r.errorMessage.contains ("cyber"));

    juce::StringPairArray headers;
    headers.set ("Retry-After", "12");
    r = ClaudeProvider::parseResponse (429, R"({"type":"error","error":{"type":"rate_limit_error","message":"slow down"}})", headers);
    CHECK (r.error == ErrorKind::RateLimited);
    CHECK (r.retryAfterSeconds == Approx (12.0));
    CHECK (r.errorMessage.contains ("slow down"));

    CHECK (ClaudeProvider::parseResponse (401, R"({"error":{"type":"authentication_error","message":"invalid x-api-key"}})", {}).error == ErrorKind::Auth);
    CHECK (ClaudeProvider::parseResponse (529, R"({"error":{"type":"overloaded_error","message":"busy"}})", {}).error == ErrorKind::Overloaded);
    CHECK (ClaudeProvider::parseResponse (500, "<html>", {}).error == ErrorKind::Server);
    CHECK (ClaudeProvider::parseResponse (400, R"({"error":{"type":"invalid_request_error","message":"bad"}})", {}).error == ErrorKind::BadRequest);
    CHECK (ClaudeProvider::parseResponse (200, "not json", {}).error == ErrorKind::InvalidResponse);
}

TEST_CASE ("retries, timeouts and cancellation", "[ai][claude]")
{
    CancellationToken cancel;
    SECTION ("rate limits and overload are retried, honouring retry-after")
    {
        auto t = std::make_shared<FakeTransport>();
        t->responses = { FakeTransport::status (429, "{}", "0"), FakeTransport::status (529, "{}", "0"), FakeTransport::ok (kTextResponse) };
        ClaudeProvider claude (claudeConfig(), t);
        const auto r = claude.send (simpleRequest(), cancel);
        CHECK (r.ok());
        CHECK (r.attempts == 3);
    }
    SECTION ("the retry budget is respected")
    {
        auto t = std::make_shared<FakeTransport>();
        t->responses = { FakeTransport::status (503, "{}", "0"), FakeTransport::status (503, "{}", "0"), FakeTransport::status (503, "{}", "0") };
        auto config = claudeConfig();
        config.maxRetries = 1;
        ClaudeProvider claude (config, t);
        const auto r = claude.send (simpleRequest(), cancel);
        CHECK (r.error == ErrorKind::Server);
        CHECK (t->requests.size() == 2);
    }
    SECTION ("client errors are not retried")
    {
        auto t = std::make_shared<FakeTransport>();
        t->responses = { FakeTransport::status (400, R"({"error":{"message":"bad"}})"), FakeTransport::ok (kTextResponse) };
        ClaudeProvider claude (claudeConfig(), t);
        CHECK (claude.send (simpleRequest(), cancel).error == ErrorKind::BadRequest);
        CHECK (t->requests.size() == 1);
    }
    SECTION ("timeouts are reported")
    {
        auto t = std::make_shared<FakeTransport>();
        HttpResponse timedOut;
        timedOut.timedOut = true;
        t->responses = { timedOut };
        auto config = claudeConfig();
        config.maxRetries = 0;
        ClaudeProvider claude (config, t);
        CHECK (claude.send (simpleRequest(), cancel).error == ErrorKind::Timeout);
    }
    SECTION ("cancellation stops before sending and during backoff")
    {
        auto t = std::make_shared<FakeTransport>();
        ClaudeProvider claude (claudeConfig(), t);
        cancel.cancel();
        CHECK (claude.send (simpleRequest(), cancel).error == ErrorKind::Cancelled);
        CHECK (t->requests.empty());

        CancellationToken later;
        t->responses = { FakeTransport::status (429, "{}", "30") };  // would wait 30 s
        std::thread canceller ([&] { juce::Thread::sleep (100); later.cancel(); });
        const auto start = juce::Time::getMillisecondCounterHiRes();
        CHECK (claude.send (simpleRequest(), later).error == ErrorKind::Cancelled);
        CHECK (juce::Time::getMillisecondCounterHiRes() - start < 5000.0);
        canceller.join();
    }
    SECTION ("missing key and unimplemented providers are reported")
    {
        juce::String error;
        ProviderConfig c;
        CHECK (createProvider (c, error) == nullptr);
        CHECK (error.contains ("ANTHROPIC_API_KEY"));
        c.kind = "ollama";
        CHECK (createProvider (c, error) == nullptr);
        CHECK (error.contains ("not implemented"));
    }
}

//==============================================================================
TEST_CASE ("proposals: apply, discard, undo, redo and A/B", "[ai][proposal]")
{
    VectorTarget target;
    ProposalController pc (target);
    const auto init = target.values;

    auto after = init;
    after[(size_t) idx ("filter1_cutoff")] = 500.0f;
    after[(size_t) idx ("reverb_enable")] = 1.0f;
    const auto& p = pc.propose (after, "dark verb", "Darker with reverb.");
    REQUIRE (p.changes.size() == 2);
    CHECK (p.describe().contains ("filter1_cutoff: 8000 Hz -> 500 Hz"));
    CHECK (p.describe().contains ("reverb_enable: off -> on"));
    CHECK (target.values == init);  // proposing changes nothing
    CHECK (pc.workingBase() == after);  // refinements start from the proposal

    SECTION ("discard")
    {
        pc.discard();
        CHECK_FALSE (pc.pending());
        CHECK (pc.workingBase() == init);
        CHECK_FALSE (pc.apply());
    }

    SECTION ("apply, undo, redo, A/B")
    {
        REQUIRE (pc.apply());
        CHECK (target.values == after);
        CHECK_FALSE (pc.pending());
        CHECK (pc.canUndo());

        // A/B toggles between before and after.
        REQUIRE (pc.hasAB());
        CHECK (pc.selectAB (ProposalController::Slot::A));
        CHECK (target.values == init);
        CHECK (pc.selectAB (ProposalController::Slot::B));
        CHECK (target.values == after);
        CHECK (pc.selectAB (ProposalController::Slot::A));

        // Undo while auditioning A still restores the true "before".
        CHECK (pc.undo());
        CHECK (target.values == init);
        CHECK_FALSE (pc.hasAB());
        CHECK (pc.canRedo());

        CHECK (pc.redo());
        CHECK (target.values == after);
        CHECK (pc.hasAB());

        // A second proposal; a user tweak after proposing is respected by undo.
        auto after2 = after;
        after2[(size_t) idx ("osc1_level")] = 0.3f;
        pc.propose (after2, "quieter", "");
        target.values[(size_t) idx ("osc1_pan")] = 0.5f;  // user moves a knob meanwhile
        REQUIRE (pc.apply());
        CHECK (target.values[(size_t) idx ("osc1_level")] == Approx (0.3f));
        CHECK (target.values[(size_t) idx ("osc1_pan")] == Approx (0.0f));  // proposal wins on apply
        CHECK (pc.undo());
        CHECK (target.values[(size_t) idx ("osc1_pan")] == Approx (0.5f));
        CHECK (target.values[(size_t) idx ("osc1_level")] == spec ("osc1_level").defaultValue);
        CHECK (pc.undo());
        CHECK_FALSE (pc.canUndo());

        // A new apply drops the redo branch.
        pc.propose (after2, "again", "");
        pc.apply();
        CHECK_FALSE (pc.canRedo());
        CHECK (pc.appliedHistory().size() == 1);
    }
}

TEST_CASE ("proposals apply to the processor's parameters", "[ai][proposal]")
{
    AutoSynthProcessor proc;
    ProcessorPatchTarget target (proc);
    ProposalController pc (target);
    auto after = target.getValues();
    after[(size_t) idx ("filter1_cutoff")] = 1234.0f;
    after[(size_t) idx ("filter1_type")] = validateValue (spec ("filter1_type"), "Band-pass 24").value;
    pc.propose (after, "x", "");
    REQUIRE (pc.apply());
    CHECK (proc.getParameterValue ("filter1_cutoff") == Approx (1234.0f).epsilon (0.001));
    CHECK (preset::toVar (proc.getCurrentPreset())["parameters"]["filter1_type"].toString() == "Band-pass 24");
    REQUIRE (pc.undo());
    CHECK (proc.getParameterValue ("filter1_cutoff") == Approx (8000.0f).epsilon (0.001));
}

TEST_CASE ("applying a proposal glides without clicks and without audio-thread allocation", "[ai][proposal][realtime]")
{
    using namespace alloc_tracking;
    AutoSynthProcessor proc;
    constexpr int block = 512;
    proc.prepareToPlay (48000.0, block);
    juce::AudioBuffer<float> buf (2, block);
    float last[2] {}, maxStep = 0.0f, peak = 0.0f;
    auto run = [&] (int blocks, juce::MidiBuffer midi = {}) -> float
    {
        maxStep = peak = 0.0f;
        for (int b = 0; b < blocks; ++b)
        {
            buf.clear();
            allocationCount = 0;
            trackAllocations = true;
            proc.processBlock (buf, midi);
            trackAllocations = false;
            REQUIRE (allocationCount.load() == 0);
            midi.clear();
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < block; ++i)
                {
                    const float x = buf.getSample (c, i);
                    REQUIRE (std::isfinite (x));
                    maxStep = std::max (maxStep, std::abs (x - last[c]));
                    peak = std::max (peak, std::abs (x));
                    last[c] = x;
                }
        }
        return maxStep;
    };

    juce::MidiBuffer on;
    on.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
    run (30, on);
    const float stepBefore = run (5);
    const float peakBefore = peak;

    // A typical AI proposal: big jumps on many continuous parameters at once.
    ProcessorPatchTarget target (proc);
    ProposalController pc (target);
    auto after = target.getValues();
    after[(size_t) idx ("master_volume")] = 6.0f;
    after[(size_t) idx ("osc1_level")] = 1.0f;
    after[(size_t) idx ("osc1_pan")] = -1.0f;
    after[(size_t) idx ("filter1_cutoff")] = 20000.0f;
    pc.propose (after, "louder", "");
    REQUIRE (pc.apply());
    const float stepAfter = run (5);
    CHECK (peak > peakBefore * 2.0f);  // it changed
    CHECK (stepAfter < 8.0f * stepBefore);  // and glided (same bound as the engine smoothing test)

    // A/B and undo glide too.
    pc.selectAB (ProposalController::Slot::A);
    CHECK (run (5) < 8.0f * stepBefore);
    pc.undo();
    run (5);
}

TEST_CASE ("proposals can be applied while the audio thread runs", "[ai][proposal][threads]")
{
    AutoSynthProcessor proc;
    proc.prepareToPlay (48000.0, 256);
    ProcessorPatchTarget target (proc);
    ProposalController pc (target);

    std::atomic<bool> stop { false }, finite { true };
    std::thread audio ([&]
    {
        juce::AudioBuffer<float> buf (2, 256);
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, 48, (juce::uint8) 100), 0);
        while (! stop)
        {
            buf.clear();
            proc.processBlock (buf, midi);
            midi.clear();
            if (! std::isfinite (buf.getMagnitude (0, 256)))
                finite = false;
        }
    });

    juce::Random rng (42);
    for (int i = 0; i < 60; ++i)
    {
        auto after = target.getValues();
        for (const char* id : { "filter1_cutoff", "osc1_position", "reverb_mix", "osc1_unison_voices", "filter1_type" })
        {
            const auto& s = spec (id);
            after[(size_t) idx (id)] = s.fromNormalised (rng.nextFloat());
        }
        pc.propose (after, "random", "");
        pc.apply();
        if (i % 3 == 0)
            pc.selectAB (ProposalController::Slot::A);
        if (i % 5 == 0)
            pc.undo();
    }
    stop = true;
    audio.join();
    CHECK (finite);
}

//==============================================================================
TEST_CASE ("mock provider round trip: prompt -> tool calls -> proposal -> applied patch -> audio", "[ai][roundtrip]")
{
    juce::String error;
    auto scripted = ScriptedProvider::fromJson (sourceDir.getChildFile ("tests/data/mock_session.json").loadFileAsString(), error);
    REQUIRE (scripted != nullptr);
    auto* mock = scripted.get();

    PresetLibrary lib;
    lib.addDirectory (sourceDir.getChildFile ("presets"));
    AutoSynthProcessor proc;
    ProcessorPatchTarget target (proc);
    // Direct dispatch: the callback runs on the worker; this thread waits for it.
    AiSession session (std::move (scripted), target, &lib, [] (std::function<void()> fn) { fn(); });

    auto send = [&] (const juce::String& text)
    {
        juce::WaitableEvent done;
        TurnResult out;
        REQUIRE (session.sendPrompt (text, [&] (const TurnResult& r) { out = r; done.signal(); }));
        REQUIRE (done.wait (10000));
        session.waitUntilIdle();
        return out;
    };

    const auto init = render::renderNote (proc, {});

    // Turn 1: the model inspects the patch, then makes changes in one batch.
    const auto t1 = send ("a slow evolving vocal pad");
    REQUIRE (t1.ok());
    CHECK (t1.requests == 3);
    CHECK (t1.toolCalls.size() == 4);
    CHECK (t1.text.contains ("vocal pad"));
    CHECK (t1.adjustments.size() == 1);  // the cutoff clamp (the unknown id is a rejection, not an adjustment)
    // The bad id was reported back to the model, inside the batch's tool result.
    const auto requests = mock->receivedRequests();
    REQUIRE (requests.size() == 3);
    const auto& toolResults = requests[2].messages.back();
    REQUIRE (toolResults.content.size() == 3);  // all results in one user message
    CHECK (toolResults.content[1].text.contains ("not_a_param"));
    CHECK (toolResults.content[1].text.contains ("maximum"));
    CHECK (requests[0].tools.size() == 6);
    CHECK (requests[0].system.contains ("filter1_cutoff"));

    REQUIRE (session.proposals().pending());
    const auto proposal = *session.proposals().pending();
    CHECK (proposal.prompt == "a slow evolving vocal pad");
    CHECK (proposal.describe().contains ("osc1_wavetable: Basic Shapes -> Vocal Formants"));
    CHECK (proposal.describe().contains ("filter1_cutoff: 8000 Hz -> 20000 Hz"));
    CHECK (proposal.describe().contains ("mod1_destination: none -> osc1_position"));
    CHECK (proc.getParameterValue ("env1_attack") == Approx (spec ("env1_attack").defaultValue));  // not applied yet

    REQUIRE (session.proposals().apply());
    CHECK (proc.getParameterValue ("env1_attack") == Approx (0.9f).epsilon (0.001));
    CHECK (proc.getParameterValue ("reverb_enable") == 1.0f);
    CHECK (proc.getParameterValue ("osc1_unison_voices") == 5.0f);

    const auto pad = render::renderNote (proc, {});
    const auto padStats = render::analyse (pad);
    CHECK (padStats.finite);
    CHECK (padStats.rms > 1.0e-3f);
    // The slow attack makes the first 50 ms much quieter than the Init patch's.
    CHECK (pad.getRMSLevel (0, 0, 2400) < 0.3f * init.getRMSLevel (0, 0, 2400));

    // Turn 2: refinement keeps the conversation.
    const auto t2 = send ("darker");
    REQUIRE (t2.ok());
    const auto all = mock->receivedRequests();
    REQUIRE (all.size() == 5);
    CHECK (all[3].messages.size() == 7);  // 6 from turn 1 + the new prompt
    CHECK (all[3].messages.front().allText() == "a slow evolving vocal pad");
    const auto& refine = *session.proposals().pending();
    REQUIRE (refine.changes.size() == 1);
    CHECK (refine.describe()[0] == "filter1_cutoff: 20000 Hz -> 900 Hz");
    REQUIRE (session.proposals().apply());

    // Preset JSON round trip of the final patch.
    preset::Preset loaded;
    REQUIRE (preset::fromJson (proc.getPresetJson(), loaded).ok);
    CHECK (loaded.values[(size_t) idx ("filter1_cutoff")] == Approx (900.0f).epsilon (0.001));

    // Undo the refinement, then the pad.
    REQUIRE (session.proposals().undo());
    CHECK (proc.getParameterValue ("filter1_cutoff") == Approx (20000.0f).epsilon (0.001));
    REQUIRE (session.proposals().undo());
    CHECK (proc.getParameterValue ("osc1_unison_voices") == 1.0f);
}

TEST_CASE ("failed or cancelled turns leave the conversation valid", "[ai][agent]")
{
    auto scripted = std::make_unique<ScriptedProvider> (parse (R"([
        {"http_status": 400, "body": {"type":"error","error":{"type":"invalid_request_error","message":"nope"}}},
        {"content":[{"type":"tool_use","id":"t1","name":"set_parameters","input":{"values":{"osc1_level":0.2}}}],"stop_reason":"tool_use"},
        {"content":[{"type":"text","text":"ok"}],"stop_reason":"end_turn"}
    ])"), 0);
    AiAgent agent (*scripted);
    CancellationToken cancel;

    auto r = agent.runTurn ("first", defaults(), cancel);
    CHECK (r.error == ErrorKind::BadRequest);
    CHECK (agent.conversation().empty());  // rolled back
    CHECK (r.patch == defaults());

    r = agent.runTurn ("second", defaults(), cancel);
    REQUIRE (r.ok());
    CHECK (agent.conversation().size() == 4);
    CHECK (r.patch[(size_t) idx ("osc1_level")] == Approx (0.2f));

    // A model that never stops calling tools is cut off and the turn still closes cleanly.
    juce::Array<juce::var> loop;
    for (int i = 0; i < 5; ++i)
        loop.add (parse (R"({"content":[{"type":"tool_use","id":"t","name":"get_patch","input":{}}],"stop_reason":"tool_use"})"));
    ScriptedProvider looping (loop);
    AiAgent capped (looping);
    capped.maxToolRounds = 3;
    r = capped.runTurn ("loop", defaults(), cancel);
    CHECK (r.ok());
    CHECK (r.requests == 3);
    CHECK (capped.conversation().back().role == Role::Assistant);

    cancel.cancel();
    const auto before = agent.conversation().size();
    CHECK (agent.runTurn ("third", defaults(), cancel).error == ErrorKind::Cancelled);
    CHECK (agent.conversation().size() == before);
}

TEST_CASE ("keyword mock runs offline end to end", "[ai][agent]")
{
    KeywordMockProvider mock;
    AiAgent agent (mock);
    CancellationToken cancel;
    const auto r = agent.runTurn ("dark wobble bass", defaults(), cancel);
    REQUIRE (r.ok());
    CHECK (r.patch[(size_t) idx ("voice_mode")] == validateValue (spec ("voice_mode"), "Mono").value);
    CHECK (std::lround (r.patch[(size_t) idx ("mod1_destination")]) != 0);
}

//==============================================================================
TEST_CASE ("settings and API key resolution", "[ai][settings]")
{
    AiSettings s;
    CHECK (s.provider.model == "claude-sonnet-5-5");
    s.provider.model = "claude-opus-5-5";
    s.provider.timeoutSeconds = 30;
    s.provider.apiKey = "secret";
    const auto v = s.toVar();
    CHECK_FALSE (juce::JSON::toString (v).contains ("secret"));  // keys never go to the settings file
    const auto back = AiSettings::fromVar (v);
    CHECK (back.provider.model == "claude-opus-5-5");
    CHECK (back.provider.timeoutSeconds == 30);

    const auto file = juce::File::createTempFile (".json");
    REQUIRE (s.save (file));
    CHECK (AiSettings::load (file).provider.model == "claude-opus-5-5");
    file.deleteFile();

    CHECK (keystore::envVarFor ("claude") == "ANTHROPIC_API_KEY");
    const char* old = std::getenv ("ANTHROPIC_API_KEY");
    const std::string saved = old != nullptr ? old : "";
    ::setenv ("ANTHROPIC_API_KEY", "sk-from-env", 1);
    keystore::Source src;
    CHECK (keystore::resolveApiKey ("claude", &src) == "sk-from-env");
    CHECK (src == keystore::Source::Environment);
    if (old != nullptr)
        ::setenv ("ANTHROPIC_API_KEY", saved.c_str(), 1);
    else
        ::unsetenv ("ANTHROPIC_API_KEY");
}

// Touches the real login Keychain, so it is hidden by default: run with
//   build/tests/AutoSynthTests "[keychain]"
TEST_CASE ("Keychain store, load and delete", "[.][keychain]")
{
    const juce::String service = "com.autosynth.ai.test";
    juce::String error;
    REQUIRE (keystore::storeKey ("claude", "sk-test-123", error, service));
    CHECK (keystore::loadKey ("claude", service) == "sk-test-123");
    REQUIRE (keystore::storeKey ("claude", "sk-test-456", error, service));  // overwrite
    CHECK (keystore::loadKey ("claude", service) == "sk-test-456");
    CHECK (keystore::deleteKey ("claude", service));
    CHECK (keystore::loadKey ("claude", service).isEmpty());
}
