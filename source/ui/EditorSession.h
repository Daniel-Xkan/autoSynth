#pragma once

// Editor state that outlives the editor window: the AI session (conversation, pending
// proposal, undo/redo, A/B), the chat transcript, preset bookkeeping and the theme choice.
// Owned by the processor and created the first time an editor opens; used only on the
// message thread. Network turns run on AiSession's worker thread.

#include "ai/AiAgent.h"
#include "ai/AiSettings.h"
#include "ui/PresetStore.h"
#include "ui/Theme.h"

#include <juce_events/juce_events.h>

#include <atomic>
#include <mutex>

namespace autosynth
{
class AutoSynthProcessor;
}

namespace autosynth::ui
{

// Lets the provider (Claude / offline mock / model) change without losing the session's
// proposals and undo history. Swapped only while no turn is running.
class SwitchableProvider final : public ai::LlmProvider
{
public:
    void set (std::shared_ptr<ai::LlmProvider> p, juce::String whyMissing);
    juce::String name() const override;
    ai::ProviderCapabilities capabilities() const override;
    ai::ChatResponse send (const ai::ChatRequest& request, ai::CancellationToken& cancel) override;

private:
    mutable std::mutex lock;
    std::shared_ptr<ai::LlmProvider> inner;
    juce::String missing;  // why there is no provider (e.g. no API key)
};

class EditorSession : public juce::ChangeBroadcaster
{
public:
    explicit EditorSession (AutoSynthProcessor& processor);
    ~EditorSession() override;

    AutoSynthProcessor& processor() noexcept { return proc; }

    //==========================================================================
    // Theme
    bool isDark() const noexcept { return prefs.dark; }
    // `persist` false keeps the choice for this session only (tests, snapshots).
    void setDark (bool dark, bool persist = true);
    const Theme& theme() const noexcept { return Theme::get (prefs.dark); }

    // Motion: controls animate to new values after Apply / Undo / Redo / A/B unless reduced.
    // Follows the system's Reduce motion setting until the user chooses in Settings.
    bool reduceMotion() const noexcept { return prefs.reduceMotion.value_or (systemReduceMotion); }
    bool reduceMotionFollowsSystem() const noexcept { return ! prefs.reduceMotion.has_value(); }
    void setReduceMotion (bool reduce, bool persist = true);
    void refreshSystemMotion();  // re-reads the system setting (when an editor opens)

    // Called synchronously after Apply, Undo, Redo and A/B have written their values (once each),
    // before anything repaints, so the editor can animate its controls. Message thread.
    std::function<void()> onValuesJumped;

    //==========================================================================
    // AI
    struct Entry
    {
        enum class Kind
        {
            User,
            Assistant,
            Error,
            Note
        };
        Kind kind = Kind::User;
        juce::String text;
    };

    enum class Stage
    {
        Idle,      // nothing proposed yet
        Proposed,  // a proposal waits for Apply
        Applied,   // the last proposal was applied (A/B available)
        Reverted   // undone or discarded; "Show proposal" brings it back
    };

    const std::vector<Entry>& transcript() const noexcept { return entries; }
    Stage stage() const noexcept { return currentStage; }
    bool busy() const;
    // Sends a prompt; `fromCurrentPatch` false starts the model from Init (fresh conversation).
    bool send (const juce::String& prompt, bool fromCurrentPatch = true);
    void cancel();

    // Reference clip for listen-and-refine (phase 4). While one is loaded every request listens:
    // the model hears its proposal and closes the gaps to the clip. Only while no turn runs.
    bool setReferenceAudio (const juce::File& clip, juce::String& error);
    void clearReferenceAudio();
    bool hasReference() const;
    juce::String referenceName() const;
    // Listening progress of the running turn: round 0 is the draft, then 1..total; -1 when the
    // turn is not listening (yet).
    int listenRound() const noexcept { return listenRoundNow; }
    int listenRounds() const noexcept { return listenRoundsTotal; }
    // Ends listening after the round in progress and proposes the patch as it is.
    void stopListening();

    const std::optional<ai::Proposal>& pending() const;
    const ai::Proposal* lastProposal() const { return last ? &*last : nullptr; }
    int lastChangeCount() const { return last ? (int) last->changes.size() : 0; }
    bool apply();
    void discard();
    bool canUndo() const;
    bool canRedo() const;
    void undo();
    void redo();
    void showProposalAgain();
    bool hasAB() const;
    bool isB() const;
    void selectAB (bool b);

    // Hold to audition: plays the pending proposal (and a test note) while held.
    void startAudition();
    void stopAudition();
    bool auditioning() const noexcept { return ! auditionSnapshot.empty(); }

    ai::AiSettings& settings() noexcept { return aiSettings; }
    void saveSettings();
    // Rebuilds the provider from settings() (after a key, provider or model change).
    void refreshProvider();
    juce::String providerLabel() const;  // "Claude", "Offline mock"
    juce::String providerProblem() const { return problem; }  // why sending will fail, empty if ready
    // The model behind the chat, for one-off requests outside the conversation (the wavetable
    // editor's "Describe with Claude"). Thread-safe to call send() on from a worker thread.
    ai::LlmProvider& llm() { session(); return *provider; }
    // Replaces the provider behind the session (tests and the snapshot tool use scripted ones).
    void setProviderForTesting (std::shared_ptr<ai::LlmProvider> p, const juce::String& label);

    // Mod routes the AI added in applied proposals that are still live (for "Added by").
    bool slotAddedByAi (int slot) const;

    //==========================================================================
    // Presets
    PresetStore& presets() noexcept { return store; }
    juce::String presetSourceText() const;  // "Factory", "Yours", "Made with Claude" or "edited, not saved"
    bool editedNotSaved() const noexcept { return edited; }
    void loadPreset (int index);
    void stepPreset (int delta);
    // Saves the current patch as a user preset. A patch changed by Claude is saved as
    // "Made with Claude" and its author always credits Claude.
    int saveCurrent (const juce::String& name, juce::String& error, const juce::String& author = {});
    // Author for the save dialog: the name typed last time, "<name> with Claude" or "Claude" when
    // Claude changed the patch.
    juce::String suggestedAuthor() const;
    bool savingCreditsClaude() const noexcept { return edited || source == PresetSource::Claude; }

    void setChatDraft (const juce::String& s) { draft = s; sendChangeMessage(); }
    juce::String takeChatDraft() { auto d = draft; draft = {}; return d; }

private:
    ai::AiSession& session();
    void onTurn (const ai::TurnResult& turn);
    void remember();  // keeps the pending proposal for "Show proposal"

    AutoSynthProcessor& proc;
    UiPrefs prefs;
    bool systemReduceMotion = false;
    void valuesJumped();
    ai::AiSettings aiSettings;
    ai::ProcessorPatchTarget target;
    PresetStore store;
    ai::PresetLibrary library;
    SwitchableProvider* provider = nullptr;  // owned by aiSession
    std::unique_ptr<ai::AiSession> aiSession;
    juce::String problem, labelOverride;

    std::vector<Entry> entries;
    Stage currentStage = Stage::Idle;
    std::optional<ai::Proposal> last;
    std::vector<float> lastAfter;
    std::vector<std::pair<int, float>> auditionSnapshot;

    PresetSource source = PresetSource::Factory;
    bool edited = false;
    juce::String lastSummary, draft;
    ai::SoundListener* listener = nullptr;  // owned by aiSession
    int listenRoundNow = -1, listenRoundsTotal = 0;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
};

} // namespace autosynth::ui
