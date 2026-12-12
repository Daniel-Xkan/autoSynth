// autosynth_ai: command-line harness for the AI sound designer.
//
// Sends a prompt (plus optional follow-ups like "darker") to the model, applies each proposal,
// then writes the preset JSON, a WAV of a test note and a JSON log of the conversation.
// Run with --help for options. See docs/AI.md.

#include "ai/AiAgent.h"
#include "ai/AiSettings.h"
#include "ai/MockProvider.h"
#include "ai/listen/AnalysisListener.h"
#include "render/OfflineRender.h"

#include <cmath>
#include <iostream>
#include <readpassphrase.h>
#include <unistd.h>

using namespace autosynth;
using namespace autosynth::ai;

namespace
{
const char* kUsage = R"(usage:
  autosynth_ai [options] "<prompt>" ["<follow-up>" ...]
  autosynth_ai --batch <prompts.json> [options]
  autosynth_ai --set-key | --delete-key | --key-status

options:
  --provider claude|mock   model provider (default: settings file, else claude)
  --mock-script FILE       replay scripted responses (offline; implies the mock provider)
  --model ID               model id (default claude-sonnet-5-5)
  --base-url URL           API base URL (default https://api.anthropic.com)
  --effort LEVEL           low|medium|high|xhigh|max, or "" for the API default (default medium)
  --base PRESET.json       start from this preset (default: Init patch)
  --presets DIR            preset folder offered to load_preset (default: ./presets if found)
  --out DIR                output folder (default ai-out)
  --name NAME              output file stem (default: derived from the prompt)
  --note N --hold S --tail S   test note (default 60, 1.5 s, 1.5 s); also the listening note
  --listen                 listen and refine: the model hears its proposal and may adjust it
  --listen-rounds N        refinement rounds per prompt (default 3, or the settings file)
  --reference CLIP.wav     reference clip to match (implies --listen); the model gets the gaps
  --only NAME[,NAME...]    batch: run only these entries
  --no-render              skip the WAV
  --verbose                print tool calls
  --print-system-prompt    print the system prompt (parameter catalogue) and exit

The API key comes from ANTHROPIC_API_KEY, else the macOS Keychain (store it with --set-key).
)";

struct Options
{
    juce::StringArray prompts;
    juce::String batchFile, mockScript, basePreset, presetsDir, name, only;
    juce::File outDir;
    render::NoteSettings note;
    juce::String reference;
    bool render = true, verbose = false;
    AiSettings settings = AiSettings::load();
};

juce::String slugify (const juce::String& text)
{
    juce::String s;
    for (auto c : text.toLowerCase())
    {
        if (juce::CharacterFunctions::isLetterOrDigit (c))
            s += c;
        else if (! s.endsWithChar ('_') && s.isNotEmpty())
            s += '_';
        if (s.length() >= 40)
            break;
    }
    return s.trimCharactersAtEnd ("_").isEmpty() ? juce::String ("sound") : s.trimCharactersAtEnd ("_");
}

juce::File findPresetsDir (const juce::String& explicitDir)
{
    const auto cwd = juce::File::getCurrentWorkingDirectory();
    if (explicitDir.isNotEmpty())
        return cwd.getChildFile (explicitDir);
    for (auto dir : { cwd, juce::File::getSpecialLocation (juce::File::currentExecutableFile).getParentDirectory() })
        for (int i = 0; i < 4 && dir.exists(); ++i, dir = dir.getParentDirectory())
            if (dir.getChildFile ("presets").isDirectory() && dir.getChildFile ("params/parameters.json").existsAsFile())
                return dir.getChildFile ("presets");
    return {};
}

std::unique_ptr<LlmProvider> makeProvider (const Options& o, juce::String& error)
{
    if (o.mockScript.isNotEmpty())
    {
        const auto f = juce::File::getCurrentWorkingDirectory().getChildFile (o.mockScript);
        if (! f.existsAsFile())
        {
            error = "mock script not found: " + f.getFullPathName();
            return nullptr;
        }
        return ScriptedProvider::fromJson (f.loadFileAsString(), error);
    }
    auto config = o.settings.provider;
    config.apiKey = keystore::resolveApiKey (config.kind);
    return createProvider (config, error);
}

struct SoundJob
{
    juce::String name;
    juce::StringArray prompts;  // first prompt, then follow-ups
    render::NoteSettings note;
};

juce::String roundName (int round) { return round == 0 ? juce::String ("draft") : "round " + juce::String (round); }

// One line per render of the listen loop, so convergence is visible in the terminal.
void printListenRound (const ListenRound& r)
{
    const auto& h = r.hearing;
    std::cout << "  [listen " << roundName (r.round) << "] ";
    if (! h.ok)
    {
        std::cout << "render failed: " << h.error << "\n";
        return;
    }
    if (r.round > 0)
        std::cout << r.changedParameters << " parameter(s) changed | ";
    auto num = [&] (const char* id, const char* unit) -> juce::String
    {
        const auto v = h.measurements.getProperty (id, {});
        if (v.isVoid())
            return "n/a";
        const double d = v;
        auto t = juce::String (d, std::abs (d) >= 100.0 ? 0 : 3);
        if (t.containsChar ('.'))
            t = t.trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
        return t + unit;
    };
    std::cout << h.summary << " | " << num ("loudness_lufs", " LUFS") << ", centroid " << num ("centroid_hz", " Hz") << ", attack "
              << num ("attack_s", " s") << ", release " << num ("release_s", " s") << ", width " << num ("width", "") << "\n";
    if (h.gapScore >= 0.0)
    {
        std::cout << "      gap score " << juce::String (h.gapScore, 2) << ", " << h.significantGaps << " significant";
        for (int i = 0; i < juce::jmin (3, h.gapHints.size()); ++i)
            std::cout << (i == 0 ? ": " : "; ") << h.gapHints[i];
        std::cout << "\n";
    }
}

juce::var listenRoundToVar (const ListenRound& r)
{
    const auto& h = r.hearing;
    auto v = makeObject ({ { "round", r.round }, { "stage", roundName (r.round) }, { "changed_parameters", r.changedParameters },
                           { "ok", h.ok }, { "summary", h.summary }, { "measurements", h.measurements } });
    if (! h.ok)
        v.getDynamicObject()->setProperty ("error", h.error);
    if (h.gapScore >= 0.0)
    {
        v.getDynamicObject()->setProperty ("gap_score", std::round (h.gapScore * 1000.0) / 1000.0);
        v.getDynamicObject()->setProperty ("significant_gaps", h.significantGaps);
        v.getDynamicObject()->setProperty ("gaps", h.gaps);
    }
    return v;
}

// Runs one sound: all prompts in one conversation, applying each proposal. Returns false on error.
bool runJob (const Options& o, const SoundJob& job, const PresetLibrary& presets)
{
    std::cout << "\n== " << job.name << "\n";
    AutoSynthProcessor proc;
    if (o.basePreset.isNotEmpty())
    {
        const auto report = proc.loadPresetFromFile (juce::File::getCurrentWorkingDirectory().getChildFile (o.basePreset));
        if (! report.ok)
        {
            std::cerr << "Could not load base preset: " << report.error << "\n";
            return false;
        }
    }
    ProcessorPatchTarget target (proc);

    juce::String error;
    auto provider = makeProvider (o, error);
    if (provider == nullptr)
    {
        std::cerr << "error: " << error << "\n";
        return false;
    }
    const auto providerName = provider->name();
    // Results come straight back from the worker thread; this thread just waits.
    AiSession session (std::move (provider), target, &presets, [] (std::function<void()> fn) { fn(); });
    session.agent().maxToolRounds = o.settings.maxToolRounds;

    const bool listening = o.settings.listen || o.reference.isNotEmpty();
    if (listening)
    {
        session.setListener (std::make_unique<AnalysisListener>());
        auto& ls = session.listenSettings();
        ls.enabled = true;
        ls.maxRounds = o.settings.listenRounds;
        ls.note = { job.note.note, 100, job.note.holdSeconds, job.note.tailSeconds };
        if (o.reference.isNotEmpty())
        {
            const auto clip = juce::File::getCurrentWorkingDirectory().getChildFile (o.reference);
            if (! session.setReferenceAudio (clip, error))
            {
                std::cerr << "reference: " << error << "\n";
                return false;
            }
            std::cout << "reference: " << clip.getFileName() << " ("
                      << session.agent().listener()->referenceForModel().getProperty ("summary", "").toString() << ")\n";
        }
        session.agent().onListenRound = [] (const ListenRound& r) { printListenRound (r); };
    }

    juce::Array<juce::var> turns;
    Usage total;
    bool ok = true;
    for (const auto& prompt : job.prompts)
    {
        std::cout << "> " << prompt << "\n";
        juce::WaitableEvent done;
        TurnResult result;
        const auto start = juce::Time::getMillisecondCounterHiRes();
        session.sendPrompt (prompt, [&] (const TurnResult& r)
        {
            result = r;
            done.signal();
        });
        done.wait();
        session.waitUntilIdle();
        const double seconds = (juce::Time::getMillisecondCounterHiRes() - start) / 1000.0;

        juce::Array<juce::var> calls;
        for (const auto& c : result.toolCalls)
        {
            calls.add (makeObject ({ { "tool", c.name }, { "input", c.input }, { "result", juce::JSON::parse (c.result) }, { "is_error", c.isError } }));
            if (o.verbose)
                std::cout << "  [tool] " << c.name << " " << toCompactJson (c.input) << "\n         -> " << c.result << "\n";
        }

        auto turn = makeObject ({ { "prompt", prompt }, { "ok", result.ok() }, { "seconds", seconds },
                                  { "requests", result.requests }, { "model", result.model }, { "tool_calls", calls },
                                  { "usage", makeObject ({ { "input_tokens", result.usage.inputTokens },
                                                           { "output_tokens", result.usage.outputTokens },
                                                           { "cache_read_tokens", result.usage.cacheReadTokens },
                                                           { "cache_write_tokens", result.usage.cacheWriteTokens } }) } });
        total += result.usage;
        if (! result.ok())
        {
            std::cerr << "error (" << toString (result.error) << "): " << result.errorMessage << "\n";
            turn.getDynamicObject()->setProperty ("error", juce::String (toString (result.error)) + ": " + result.errorMessage);
            turns.add (turn);
            ok = false;
            break;
        }

        const auto& proposal = *session.proposals().pending();
        std::cout << result.text << "\n";
        for (const auto& line : proposal.describe())
            std::cout << "  " << line << "\n";
        for (const auto& a : proposal.adjustments)
            std::cout << "  (adjusted) " << a << "\n";
        std::cout << "  " << proposal.changes.size() << " change(s), " << result.requests << " request(s), "
                  << juce::String (seconds, 1) << " s, tokens in/out " << result.usage.inputTokens << "/" << result.usage.outputTokens
                  << " (cache read " << result.usage.cacheReadTokens << ")\n";
        if (listening)
        {
            juce::Array<juce::var> rounds;
            for (const auto& r : result.listenRounds)
                rounds.add (listenRoundToVar (r));
            turn.getDynamicObject()->setProperty ("listen", makeObject ({ { "rounds", rounds }, { "end", result.listenEnd } }));
            std::cout << "  listening ended: " << result.listenEnd << " after " << juce::jmax (0, (int) result.listenRounds.size() - 1)
                      << " refinement round(s)\n";
        }
        turn.getDynamicObject()->setProperty ("text", result.text);
        turn.getDynamicObject()->setProperty ("proposal", proposal.toVar());
        turns.add (turn);
        session.proposals().apply();
    }

    const auto stem = o.outDir.getChildFile (job.name);
    o.outDir.createDirectory();
    proc.presetName = job.name;
    proc.savePresetToFile (stem.withFileExtension ("json"));

    auto log = makeObject ({ { "name", job.name }, { "provider", providerName }, { "model", o.settings.provider.model },
                             { "ok", ok }, { "turns", turns },
                             { "listening", listening ? makeObject ({ { "max_rounds", o.settings.listenRounds },
                                                                      { "reference", o.reference.isNotEmpty() ? juce::var (juce::File (o.reference).getFileName()) : juce::var() } })
                                                      : juce::var() },
                             { "total_usage", makeObject ({ { "input_tokens", total.inputTokens }, { "output_tokens", total.outputTokens },
                                                            { "cache_read_tokens", total.cacheReadTokens } }) } });

    if (o.render && ok)
    {
        const auto audio = render::renderNote (proc, job.note);
        const auto st = render::analyse (audio);
        juce::String werr;
        if (! render::writeWav (audio, job.note.sampleRate, stem.withFileExtension ("wav"), werr))
        {
            std::cerr << werr << "\n";
            ok = false;
        }
        log.getDynamicObject()->setProperty ("render", makeObject ({ { "note", job.note.note }, { "peak_db", juce::Decibels::gainToDecibels (st.peak) },
                                                                      { "rms_db", juce::Decibels::gainToDecibels (st.rms) }, { "finite", st.finite } }));
        std::cout << "  wrote " << stem.withFileExtension ("wav").getFullPathName() << " (peak "
                  << juce::String (juce::Decibels::gainToDecibels (st.peak), 1) << " dBFS, rms "
                  << juce::String (juce::Decibels::gainToDecibels (st.rms), 1) << " dBFS)\n";
        if (! st.finite || st.rms < 1.0e-5f)
            std::cout << "  warning: the render is " << (st.finite ? "silent" : "not finite") << "\n";
    }
    stem.withFileExtension ("log.json").replaceWithText (juce::JSON::toString (log) + "\n");
    std::cout << "  wrote " << stem.withFileExtension ("json").getFullPathName() << "\n";
    return ok;
}

int keyCommand (const juce::String& cmd, const Options& o)
{
    const auto kind = o.settings.provider.kind;
    if (cmd == "--key-status")
    {
        keystore::Source src;
        const auto key = keystore::resolveApiKey (kind, &src);
        std::cout << (src == keystore::Source::Environment ? "using " + keystore::envVarFor (kind)
                      : src == keystore::Source::Keychain  ? juce::String ("using the Keychain")
                                                           : juce::String ("no key found"))
                  << (key.isNotEmpty() ? " (" + key.substring (0, 7) + "...)" : juce::String()) << "\n";
        return key.isNotEmpty() ? 0 : 1;
    }
    if (cmd == "--delete-key")
    {
        std::cout << (keystore::deleteKey (kind) ? "deleted" : "no stored key") << "\n";
        return 0;
    }
    // --set-key: read without echo from the terminal, or a line from stdin.
    juce::String key;
    if (isatty (STDIN_FILENO))
    {
        char buf[512];
        if (readpassphrase ("API key: ", buf, sizeof (buf), RPP_REQUIRE_TTY) != nullptr)
            key = juce::String (buf).trim();
        memset (buf, 0, sizeof (buf));
    }
    else
    {
        std::string line;
        std::getline (std::cin, line);
        key = juce::String (line).trim();
    }
    if (key.isEmpty())
    {
        std::cerr << "no key given\n";
        return 1;
    }
    juce::String error;
    if (! keystore::storeKey (kind, key, error))
    {
        std::cerr << error << "\n";
        return 1;
    }
    std::cout << "stored in the Keychain (service " << keystore::kService << ", account " << kind << ")\n";
    return 0;
}
} // namespace

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    Options o;
    o.outDir = juce::File::getCurrentWorkingDirectory().getChildFile ("ai-out");

    for (int i = 1; i < argc; ++i)
    {
        const juce::String a (argv[i]);
        auto next = [&] () -> juce::String
        {
            if (i + 1 >= argc)
            {
                std::cerr << "missing value for " << a << "\n";
                std::exit (2);
            }
            return juce::String (argv[++i]);
        };
        if (a == "--help" || a == "-h")
        {
            std::cout << kUsage;
            return 0;
        }
        if (a == "--print-system-prompt")
        {
            std::cout << buildSystemPrompt();
            return 0;
        }
        if (a == "--set-key" || a == "--delete-key" || a == "--key-status")
            return keyCommand (a, o);
        if (a == "--provider")         o.settings.provider.kind = next();
        else if (a == "--mock-script") o.mockScript = next();
        else if (a == "--model")       o.settings.provider.model = next();
        else if (a == "--base-url")    o.settings.provider.baseUrl = next();
        else if (a == "--effort")      o.settings.provider.effort = next();
        else if (a == "--base")        o.basePreset = next();
        else if (a == "--presets")     o.presetsDir = next();
        else if (a == "--out")         o.outDir = juce::File::getCurrentWorkingDirectory().getChildFile (next());
        else if (a == "--name")        o.name = next();
        else if (a == "--note")        o.note.note = next().getIntValue();
        else if (a == "--hold")        o.note.holdSeconds = next().getDoubleValue();
        else if (a == "--tail")        o.note.tailSeconds = next().getDoubleValue();
        else if (a == "--batch")       o.batchFile = next();
        else if (a == "--only")        o.only = next();
        else if (a == "--no-render")   o.render = false;
        else if (a == "--listen")      o.settings.listen = true;
        else if (a == "--listen-rounds") o.settings.listenRounds = juce::jlimit (0, 10, next().getIntValue());
        else if (a == "--reference")   o.reference = next();
        else if (a == "--verbose")     o.verbose = true;
        else if (a.startsWith ("--"))
        {
            std::cerr << "unknown option " << a << "\n" << kUsage;
            return 2;
        }
        else
            o.prompts.add (a);
    }

    PresetLibrary presets;
    if (const auto dir = findPresetsDir (o.presetsDir); dir.isDirectory())
        presets.addDirectory (dir);

    std::vector<SoundJob> jobs;
    if (o.batchFile.isNotEmpty())
    {
        const auto file = juce::File::getCurrentWorkingDirectory().getChildFile (o.batchFile);
        const auto json = juce::JSON::parse (file.loadFileAsString());
        const auto list = json.getProperty ("prompts", {});
        if (! list.isArray())
        {
            std::cerr << "batch file needs a \"prompts\" array: " << file.getFullPathName() << "\n";
            return 2;
        }
        juce::StringArray only;
        only.addTokens (o.only, ",", "");
        only.removeEmptyStrings();
        for (const auto& e : *list.getArray())
        {
            SoundJob job;
            job.name = e.getProperty ("name", "").toString();
            job.prompts.add (e.getProperty ("prompt", "").toString());
            if (auto* f = e.getProperty ("followups", {}).getArray())
                for (const auto& x : *f)
                    job.prompts.add (x.toString());
            job.note = o.note;
            job.note.note = (int) e.getProperty ("note", o.note.note);
            if (job.name.isEmpty())
                job.name = slugify (job.prompts[0]);
            if (only.isEmpty() || only.contains (job.name))
                jobs.push_back (job);
        }
    }
    else if (! o.prompts.isEmpty())
        jobs.push_back ({ o.name.isNotEmpty() ? o.name : slugify (o.prompts[0]), o.prompts, o.note });
    else
    {
        std::cerr << kUsage;
        return 2;
    }

    int failed = 0;
    for (const auto& job : jobs)
        if (! runJob (o, job, presets))
            ++failed;
    std::cout << "\n" << (jobs.size() - (size_t) failed) << "/" << jobs.size() << " sound(s) done, output in "
              << o.outDir.getFullPathName() << "\n";
    return failed == 0 ? 0 : 1;
}
