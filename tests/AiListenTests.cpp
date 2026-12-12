// Tests for listening (phase 4): the analyze_sound tool, the listen-and-refine loop (round
// limit, early stop, cancelling) and reference clips (the gaps shrink over the rounds), all
// offline with the scripted mock provider and the real engine + analysis library.

#include "ai/AiAgent.h"
#include "ai/MockProvider.h"
#include "ai/listen/AnalysisListener.h"
#include "analysis/AudioClip.h"
#include "analysis/OfflineRender.h"
#include "preset/Preset.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace autosynth;
using namespace autosynth::ai;
using Catch::Approx;

namespace
{
int idx (const char* id) { return paramIndex (id); }
std::vector<float> defaults() { return preset::defaultValues(); }

juce::var toolUse (const juce::String& id, const juce::String& name, const juce::String& inputJson)
{
    return makeObject ({ { "content", juce::Array<juce::var> { makeObject ({ { "type", "tool_use" }, { "id", id }, { "name", name },
                                                                               { "input", juce::JSON::parse (inputJson) } }) } },
                         { "stop_reason", "tool_use" } });
}

juce::var setValues (const juce::String& id, const juce::String& valuesJson)
{
    return toolUse (id, "set_parameters", "{\"values\": " + valuesJson + "}");
}

juce::var endTurn (const juce::String& text)
{
    return makeObject ({ { "content", juce::Array<juce::var> { makeObject ({ { "type", "text" }, { "text", text } }) } },
                         { "stop_reason", "end_turn" } });
}

// A draft and refinement rounds that walk a saw towards a dark, slower-attack target.
juce::var convergingScript()
{
    return juce::Array<juce::var> {
        setValues ("t1", R"({"osc1_position": 0.66, "filter1_cutoff": 8000, "env1_attack": 0.005})"),
        endTurn ("Draft: a bright saw."),
        setValues ("t2", R"({"filter1_cutoff": 3000, "env1_attack": 0.04})"),
        endTurn ("Round 1: darker."),
        setValues ("t3", R"({"filter1_cutoff": 1200, "env1_attack": 0.09})"),
        endTurn ("Round 2: darker still."),
        setValues ("t4", R"({"filter1_cutoff": 600, "env1_attack": 0.15})"),
        endTurn ("A dark saw with a soft attack, matched to the reference."),
        endTurn ("(unused)"),
        endTurn ("(unused)"),
    };
}

std::vector<float> referencePatch()
{
    auto v = defaults();
    v[(size_t) idx ("osc1_position")] = 0.66f;
    v[(size_t) idx ("filter1_cutoff")] = 600.0f;
    v[(size_t) idx ("env1_attack")] = 0.15f;
    return v;
}

ListenNote shortNote() { return { 60, 100, 0.6, 0.6 }; }

// Wraps a provider and cancels the turn when the n-th request (1-based) arrives.
struct CancelOnRequest final : LlmProvider
{
    CancelOnRequest (std::unique_ptr<LlmProvider> p, int n) : inner (std::move (p)), cancelAt (n) {}
    juce::String name() const override { return "cancel-on-request"; }
    ProviderCapabilities capabilities() const override { return inner->capabilities(); }
    ChatResponse send (const ChatRequest& r, CancellationToken& cancel) override
    {
        if (++count == cancelAt)
            cancel.cancel();
        return inner->send (r, cancel);
    }
    std::unique_ptr<LlmProvider> inner;
    int cancelAt;
    int count = 0;
};

struct ValuesTarget final : PatchTarget
{
    std::vector<float> values = defaults();
    std::vector<float> getValues() const override { return values; }
    void setValues (const std::vector<ParamChange>& changes, bool useNew) override
    {
        for (const auto& c : changes)
            values[(size_t) c.index] = useNew ? c.newValue : c.oldValue;
    }
};

const ParamChange* findChange (const Proposal& p, const char* id)
{
    for (const auto& c : p.changes)
        if (c.index == idx (id))
            return &c;
    return nullptr;
}

TurnResult runDirect (AiSession& session, const juce::String& prompt)
{
    TurnResult result;
    REQUIRE (session.sendPrompt (prompt, [&] (const TurnResult& r) { result = r; }));
    session.waitUntilIdle();
    return result;
}
} // namespace

TEST_CASE ("analyze_sound renders the proposed or current patch and returns compact labelled measurements", "[ai][listen]")
{
    ScriptedProvider provider (juce::Array<juce::var> {
        setValues ("t1", R"({"osc1_position": 0.66, "filter1_cutoff": 500})"),
        toolUse ("t2", "analyze_sound", R"({"patch": "proposed"})"),
        toolUse ("t3", "analyze_sound", R"({"patch": "current", "note": 48, "hold_s": 0.5})"),
        toolUse ("t4", "analyze_sound", R"({"patch": "the other one"})"),
        endTurn ("Done."),
    });
    AiAgent agent (provider);

    SECTION ("without a listener there is no analyze_sound tool")
    {
        for (const auto& t : agent.toolDefinitions())
            CHECK (t.name != "analyze_sound");
        CHECK_FALSE (agent.systemPrompt().contains ("## Listening"));
    }

    SECTION ("with a listener")
    {
        AnalysisListener listener;
        agent.setListener (&listener);
        agent.listen.note = shortNote();
        bool found = false;
        for (const auto& t : agent.toolDefinitions())
            found = found || t.name == "analyze_sound";
        CHECK (found);
        CHECK (agent.systemPrompt().contains ("## Listening"));

        CancellationToken cancel;
        const auto turn = agent.runTurn ("dark saw", defaults(), cancel);
        REQUIRE (turn.ok());
        REQUIRE (turn.toolCalls.size() == 4);
        CHECK (turn.listenRounds.empty());  // the loop is off; only the tool listened

        const auto proposed = juce::JSON::parse (turn.toolCalls[1].result);
        CHECK_FALSE (turn.toolCalls[1].isError);
        CHECK (proposed["rendered"].toString() == "proposed patch");
        CHECK (proposed["summary"].toString().isNotEmpty());
        const auto centroid = proposed["measurements"]["centroid_hz"].toString();
        CHECK (centroid.contains (" Hz - brightness"));  // value, unit and label in one compact string
        CHECK (proposed["measurements"]["attack_s"].toString().contains (" s - attack"));
        CHECK (proposed.getProperty ("reference_gaps", {}).isVoid());
        CHECK (turn.toolCalls[1].result.length() < 3000);  // compact enough for the model

        const auto current = juce::JSON::parse (turn.toolCalls[2].result);
        CHECK (current["rendered"].toString() == "current patch");
        CHECK (current["test_note"].toString().startsWith ("C3"));
        // The default patch (sine at 8 kHz cutoff) and the dark saw measure differently.
        CHECK (current["measurements"]["centroid_hz"].toString() != centroid);

        CHECK (turn.toolCalls[3].isError);
    }
}

TEST_CASE ("listen-and-refine stops at the round limit", "[ai][listen]")
{
    ScriptedProvider provider (convergingScript());
    AnalysisListener listener;
    AiAgent agent (provider);
    agent.setListener (&listener);
    agent.listen.enabled = true;
    agent.listen.note = shortNote();
    agent.listen.maxRounds = 2;

    std::vector<int> seen;
    agent.onListenRound = [&] (const ListenRound& r) { seen.push_back (r.round); };

    CancellationToken cancel;
    const auto turn = agent.runTurn ("bright saw, then darker", defaults(), cancel);
    REQUIRE (turn.ok());
    CHECK (turn.listenEnd == "round limit");
    REQUIRE (turn.listenRounds.size() == 3);  // draft + 2 rounds
    CHECK (seen == std::vector<int> { 0, 1, 2 });
    CHECK (turn.requests == 6);
    CHECK (provider.remaining() == 4);  // round 3 never ran
    CHECK (turn.listenRounds[1].changedParameters == 2);
    CHECK (turn.patch[(size_t) idx ("filter1_cutoff")] == Approx (1200.0f));
    CHECK (turn.text == "Round 2: darker still.");  // the latest explanation, not every draft

    // The listening messages are in the conversation and it stays well-formed.
    const auto& h = agent.conversation();
    REQUIRE (h.size() == 12);
    CHECK (h[4].role == Role::User);
    CHECK (h[4].allText().startsWith ("[Listening round 1 of 2]"));
    CHECK (h[4].allText().contains ("\"measurements\""));
    CHECK (h.back().role == Role::Assistant);

    SECTION ("the limit is configurable; 0 only measures the draft")
    {
        ScriptedProvider p2 (convergingScript());
        AiAgent a2 (p2);
        a2.setListener (&listener);
        a2.listen = { true, 0, shortNote() };
        const auto t2 = a2.runTurn ("saw", defaults(), cancel);
        REQUIRE (t2.ok());
        CHECK (t2.listenRounds.size() == 1);
        CHECK (t2.requests == 2);
        CHECK (t2.listenEnd == "round limit");
    }
}

TEST_CASE ("listen-and-refine ends early when the model is satisfied", "[ai][listen]")
{
    ScriptedProvider provider (juce::Array<juce::var> {
        setValues ("t1", R"({"filter1_cutoff": 900})"),
        endTurn ("Draft."),
        endTurn ("It already sounds right."),
        endTurn ("(unused)"),
    });
    AnalysisListener listener;
    AiAgent agent (provider);
    agent.setListener (&listener);
    agent.listen = { true, 3, shortNote() };
    CancellationToken cancel;
    const auto turn = agent.runTurn ("darker", defaults(), cancel);
    REQUIRE (turn.ok());
    CHECK (turn.listenEnd == "model satisfied");
    CHECK (turn.listenRounds.size() == 1);
    CHECK (turn.requests == 3);
    CHECK (turn.text == "It already sounds right.");
    CHECK (turn.patch[(size_t) idx ("filter1_cutoff")] == Approx (900.0f));
}

TEST_CASE ("listening can be cancelled at any point", "[ai][listen]")
{
    AnalysisListener listener;
    CancellationToken cancel;

    SECTION ("cancel after a render: the turn is discarded and the conversation rolled back")
    {
        ScriptedProvider provider (convergingScript());
        AiAgent agent (provider);
        agent.setListener (&listener);
        agent.listen = { true, 3, shortNote() };
        agent.onListenRound = [&] (const ListenRound& r)
        {
            if (r.round == 1)
                cancel.cancel();
        };
        const auto turn = agent.runTurn ("saw", defaults(), cancel);
        CHECK (turn.error == ErrorKind::Cancelled);
        CHECK (turn.patch == defaults());
        CHECK (agent.conversation().empty());
    }

    SECTION ("cancel during a refinement request")
    {
        // Request 4 is the second request of listening round 1.
        auto provider = std::make_unique<CancelOnRequest> (std::make_unique<ScriptedProvider> (convergingScript()), 4);
        auto* raw = provider.get();
        AiAgent agent (*raw);
        agent.setListener (&listener);
        agent.listen = { true, 3, shortNote() };
        const auto turn = agent.runTurn ("saw", defaults(), cancel);
        CHECK (turn.error == ErrorKind::Cancelled);
        CHECK (raw->count == 4);
        CHECK (agent.conversation().empty());
    }

    SECTION ("through the session: no proposal after a cancel; stopListening keeps the proposal so far")
    {
        ValuesTarget target;
        auto provider = std::make_unique<CancelOnRequest> (std::make_unique<ScriptedProvider> (convergingScript()), 5);
        AiSession session (std::move (provider), target, nullptr, [] (std::function<void()> fn) { fn(); });
        REQUIRE (session.setListener (std::make_unique<AnalysisListener>()));
        session.listenSettings() = { true, 3, shortNote() };
        const auto turn = runDirect (session, "saw");
        CHECK (turn.error == ErrorKind::Cancelled);
        CHECK_FALSE (session.proposals().pending().has_value());

        ScriptedProvider* scripted = nullptr;
        auto p2 = std::make_unique<ScriptedProvider> (convergingScript());
        scripted = p2.get();
        AiSession s2 (std::move (p2), target, nullptr, [] (std::function<void()> fn) { fn(); });
        REQUIRE (s2.setListener (std::make_unique<AnalysisListener>()));
        s2.listenSettings() = { true, 3, shortNote() };
        s2.agent().onListenRound = [&] (const ListenRound& r)
        {
            if (r.round == 1)
                s2.stopListening();
        };
        const auto t2 = runDirect (s2, "saw");
        REQUIRE (t2.ok());
        CHECK (t2.listenEnd == "stopped by user");
        CHECK (t2.listenRounds.size() == 2);
        CHECK (scripted->remaining() == 6);
        REQUIRE (s2.proposals().pending().has_value());
        const auto* cutoff = findChange (*s2.proposals().pending(), "filter1_cutoff");
        REQUIRE (cutoff != nullptr);
        CHECK (cutoff->newValue == Approx (3000.0f));  // the round-1 value
    }
}

TEST_CASE ("with a reference clip the gaps shrink over the rounds and the user gets one proposal", "[ai][listen][reference]")
{
    // The reference: a dark saw with a soft attack, rendered to a WAV like a user's clip.
    const auto note = shortNote();
    const auto refClip = analysis::renderValues (referencePatch(),
                                                 analysis::RenderSettings::singleNote (note.note, note.velocity, note.holdSeconds, note.tailSeconds));
    juce::TemporaryFile tmp (".wav");
    juce::String error;
    REQUIRE (analysis::writeWav (tmp.getFile(), refClip, error));

    ValuesTarget target;
    const auto before = target.values;
    auto p = std::make_unique<ScriptedProvider> (convergingScript());
    auto* provider = p.get();
    AiSession session (std::move (p), target, nullptr, [] (std::function<void()> fn) { fn(); });

    CHECK_FALSE (session.setReferenceAudio (tmp.getFile(), error));  // no listener yet
    REQUIRE (session.setListener (std::make_unique<AnalysisListener>()));
    CHECK_FALSE (session.setReferenceAudio (juce::File ("/nonexistent/clip.wav"), error));
    REQUIRE (session.setReferenceAudio (tmp.getFile(), error));
    session.listenSettings() = { true, 3, note };

    const auto turn = runDirect (session, "match this");
    REQUIRE (turn.ok());
    CHECK (turn.listenEnd == "round limit");
    REQUIRE (turn.listenRounds.size() == 4);

    // Convergence: the gap score and the brightness / attack gaps get smaller every round.
    for (size_t i = 1; i < turn.listenRounds.size(); ++i)
    {
        const auto& prev = turn.listenRounds[i - 1].hearing;
        const auto& cur = turn.listenRounds[i].hearing;
        INFO ("round " << i << ": gap score " << prev.gapScore << " -> " << cur.gapScore);
        CHECK (cur.gapScore < prev.gapScore);
        CHECK (std::abs ((double) cur.gaps["centroid_hz"]["diff"]) < std::abs ((double) prev.gaps["centroid_hz"]["diff"]));
        CHECK (cur.significantGaps <= prev.significantGaps);
    }
    const auto& first = turn.listenRounds.front().hearing;
    const auto& last = turn.listenRounds.back().hearing;
    CHECK (first.significantGaps > 0);
    CHECK (last.significantGaps == 0);
    CHECK (last.gapScore < 0.25 * first.gapScore);

    // The model was told about the reference up front and got the gaps every round.
    const auto requests = provider->receivedRequests();
    REQUIRE (requests.size() == 8);
    const auto firstPrompt = requests[0].messages[0].allText();
    CHECK (firstPrompt.startsWith ("match this"));
    CHECK (firstPrompt.contains ("[Reference clip \"" + tmp.getFile().getFileName() + "\" is loaded"));
    CHECK (firstPrompt.contains ("significant_gaps"));
    const auto round1 = requests[2].messages.back().allText();
    CHECK (round1.startsWith ("[Listening round 1 of 3]"));
    CHECK (round1.contains ("reference_gaps"));
    CHECK (round1.contains ("reference is darker"));

    // Exactly one proposal, old -> new against the patch from before the loop.
    REQUIRE (session.proposals().pending().has_value());
    const auto& proposal = *session.proposals().pending();
    CHECK (proposal.changes.size() == 3);
    const auto* cutoff = findChange (proposal, "filter1_cutoff");
    REQUIRE (cutoff != nullptr);
    CHECK (cutoff->oldValue == Approx (before[(size_t) idx ("filter1_cutoff")]));
    CHECK (cutoff->newValue == Approx (600.0f));
    const auto* attack = findChange (proposal, "env1_attack");
    REQUIRE (attack != nullptr);
    CHECK (attack->oldValue == Approx (before[(size_t) idx ("env1_attack")]));
    CHECK (attack->newValue == Approx (0.15f));
    CHECK (target.values == before);  // nothing reached the synth before apply
    REQUIRE (session.proposals().apply());
    CHECK (target.values[(size_t) idx ("filter1_cutoff")] == Approx (600.0f));

    SECTION ("the reference can be cleared")
    {
        CHECK (session.clearReferenceAudio());
        CHECK_FALSE (session.agent().listener()->hasReference());
    }
}

TEST_CASE ("listening hears the live patch's user wavetables", "[ai][listen][wavetable]")
{
    // Oscillator 1 on User, unfiltered; the live patch has a square table imported.
    struct TableTarget final : PatchTarget
    {
        std::vector<float> values = defaults();
        std::array<WavetableData, kNumOscillators> tables {};
        std::vector<float> getValues() const override { return values; }
        void setValues (const std::vector<ParamChange>&, bool) override {}
        std::array<WavetableData, kNumOscillators> getUserWavetables() const override { return tables; }
    };
    TableTarget target;
    const auto& choices = parameterList()[(size_t) idx ("osc1_wavetable")].choices;
    target.values[(size_t) idx ("osc1_wavetable")] = (float) (choices.size() - 1);  // "User"
    REQUIRE (choices.back() == "User");
    target.values[(size_t) idx ("osc1_position")] = 0.0f;
    target.values[(size_t) idx ("filter1_enable")] = 0.0f;

    auto heardCentroid = [&]
    {
        AiSession session (std::make_unique<ScriptedProvider> (juce::Array<juce::var> { endTurn ("Keeping it.") }), target, nullptr,
                           [] (std::function<void()> fn) { fn(); });
        REQUIRE (session.setListener (std::make_unique<AnalysisListener>()));
        session.listenSettings() = { true, 0, shortNote() };
        const auto turn = runDirect (session, "how does it sound?");
        REQUIRE (turn.ok());
        REQUIRE (turn.listenRounds.size() == 1);
        return (double) turn.listenRounds[0].hearing.measurements["centroid_hz"];
    };

    const double basicShapes = heardCentroid();  // no table: User plays Basic Shapes (a sine here)
    std::vector<float> square (2048);
    for (size_t i = 0; i < square.size(); ++i)
        square[i] = i < square.size() / 2 ? 1.0f : -1.0f;
    const auto imported = wavetable_import::fromSamples (square.data(), (int) square.size(), 2048, "Square");
    REQUIRE (imported.ok);
    target.tables[0] = imported.data;
    const double userSquare = heardCentroid();
    INFO ("centroid: basic shapes " << basicShapes << " Hz, user square " << userSquare << " Hz");
    CHECK (userSquare > 2.0 * basicShapes);
}
