#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "Engine/Assistant.h"

class MasterProcessor;

/** Dienste von PB Master auf dem Message-Thread (leben im Processor, damit sie das Schließen des Editors überstehen). */
namespace pbm
{
    //==============================================================================
    /** Assistent: Zuhören (Mitschnitt im DSP) -> Vorschlag im Hintergrund -> Kette übernehmen. */
    class AssistantService : private juce::Thread
    {
    public:
        enum class Status { idle, listening, thinking, done, failed };

        explicit AssistantService (MasterProcessor&);
        ~AssistantService() override;

        // Einstellungen (im Zustand gespeichert)
        int genre = -1;                 // -1 = erkennen
        juce::String customTarget;      // Name eines eigenen Ziels (leer = Genre)
        int intensity = 2;
        int loudness = 3;               // Loudness-Enum; neue Instanzen: Laut (-9), alte Projekte behalten ihr gespeichertes Ziel
        float customLufs = -12.0f;
        float listenSeconds = 12.0f;
        bool oneClick = true;           // Ein Klick: Zuhören -> gleich übernehmen; sonst erst nach "Übernehmen"
        std::array<bool, 8> allowed { true, true, true, true, true, true, true, true };   // EQ, Dyn, Sat, Img, Low, Stab, Clar, Reb

        void startListening();
        void cancel();
        /** Mit dem letzten Mitschnitt neu rechnen (Genre/Intensität/Ziel geändert). */
        void recompute();
        void apply();
        /** Vorschaubilder/Tests: Mitschnitt vorgeben und sofort (synchron) rechnen und übernehmen. */
        void runNow (const juce::AudioBuffer<float>& capture, double sampleRate);

        Status getStatus() const noexcept   { return status; }
        float getProgress() const noexcept;
        std::shared_ptr<const Proposal> getProposal() const;
        bool hasCapture() const noexcept    { return lastCapture.getNumSamples() > 0; }
        juce::AudioBuffer<float> copyCapture() const { const juce::ScopedLock sl (lock); juce::AudioBuffer<float> b; b.makeCopyOf (lastCapture); return b; }

        /** Aktuelles Ziel (für die Anzeige): aus dem Vorschlag oder aus der Auswahl. */
        bool getTarget (Target&) const;

        std::vector<Target> customTargets;
        void reloadCustomTargets();
        /** Eigenes Ziel aus Dateien lernen (Hintergrund), danach gewählt. */
        void learnTarget (const juce::Array<juce::File>&, const juce::String& name);
        bool isLearning() const noexcept { return learning.load(); }

        void tick();   // vom Timer des Processors
        void writeState (juce::ValueTree&) const;
        void readState (const juce::ValueTree&);

        std::function<void()> onChange;

    private:
        void run() override;
        AssistantOptions options() const;

        MasterProcessor& processor;
        Status status = Status::idle;
        juce::AudioBuffer<float> lastCapture;
        double captureRate = 48000.0;
        mutable juce::CriticalSection lock;
        std::shared_ptr<const Proposal> proposal, pending;
        bool applyWhenDone = false;
        std::atomic<bool> learning { false };
        std::unique_ptr<juce::Thread> learner;

        JUCE_DECLARE_WEAK_REFERENCEABLE (AssistantService)
    };

    //==============================================================================
    /** Referenz-Tracks (bis 10): laden im Hintergrund, Lautheit + Tonbalance, der lauteste 30-s-Ausschnitt spielt. */
    class ReferenceService
    {
    public:
        static constexpr int maxTracks = 10;
        static constexpr double loopSeconds = 30.0;

        struct Track
        {
            juce::File file;
            juce::String name;
            bool loaded = false, failed = false;
            Features features;
            std::shared_ptr<juce::AudioBuffer<float>> audio;   // in der Abtastrate des Hosts
            double audioRate = 0.0;
        };

        explicit ReferenceService (MasterProcessor&);
        ~ReferenceService();

        void add (const juce::File&);
        /** Vorschaubilder: Track aus einem Puffer (ohne Datei). */
        void addBuffer (const juce::String& name, const juce::AudioBuffer<float>&, double sampleRate);
        void remove (int index);
        void select (int index);
        int getSelected() const noexcept { return selected; }
        const std::vector<std::shared_ptr<Track>>& getTracks() const noexcept { return tracks; }
        static bool canRead (const juce::File&);

        void sampleRateChanged (double);
        void tick();
        void writeState (juce::ValueTree&) const;
        void readState (const juce::ValueTree&);

        std::function<void()> onChange;

    private:
        void load (std::shared_ptr<Track>);
        void pushToDsp();

        MasterProcessor& processor;
        std::vector<std::shared_ptr<Track>> tracks;
        int selected = -1;
        double hostRate = 0.0;
        juce::ThreadPool pool { 2 };
        std::atomic<int> finished { 0 };
    };

    //==============================================================================
    /** Undo-Verlauf über alle Parameter (Schnappschüsse, wenn sich etwas geändert hat und kurz ruhig ist). */
    class History
    {
    public:
        explicit History (juce::AudioProcessor&);

        struct Entry { juce::String label; std::vector<float> values; };

        void tick();
        void undo();
        void redo();
        void jumpTo (int index);
        bool canUndo() const noexcept { return position > 0; }
        bool canRedo() const noexcept { return position + 1 < (int) entries.size(); }
        const std::vector<Entry>& getEntries() const noexcept { return entries; }
        int getPosition() const noexcept { return position; }
        void clear();

        /** Nächsten Eintrag so benennen (z.B. "Assistent"), statt nach dem ersten geänderten Parameter. */
        void setNextLabel (const juce::String& key) { nextLabel = key; }

        std::function<void()> onChange;

    private:
        std::vector<float> snapshot() const;
        void restore (const std::vector<float>&);

        juce::AudioProcessor& processor;
        juce::Array<juce::AudioProcessorParameter*> params;
        std::vector<Entry> entries;
        int position = -1;
        std::vector<float> pendingValues;
        int stableTicks = 0;
        bool pendingChange = false;
        juce::String nextLabel;
        static constexpr int maxEntries = 100;
    };
}
