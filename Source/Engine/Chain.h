#pragma once

#include "ModuleSpec.h"
#include <array>
#include <atomic>

namespace pbm
{
    constexpr int maxModules = 22;

    /** Was die Kette in diesem Block tun soll (pro Block neu gebaut: live aus den Parametern, im Probelauf aus Feldern). */
    struct ChainState
    {
        int count = 0;
        std::array<int, maxModules> order {};          // Modultypen in Verarbeitungsreihenfolge
        std::array<bool, maxModules> active {};        // je Modultyp: wirkt (an und - falls jemand Solo hat - Solo)
        std::array<const float*, maxModules> values {}; // je Modultyp: Parameterwerte (Reihenfolge der ParamSpec)
    };

    /** Die Modul-Kette. Instanzen entstehen beim ersten Einfügen (ensure, Message-Thread) und bleiben bis zum Ende
        bestehen, damit der Audio-Thread nie auf freigegebenen Speicher trifft. Ein abgeschaltetes Modul rechnet
        weiter (Zustand bleibt aktuell, Umschalten knackst nicht) und wird über eine gleich lange Verzögerung des
        trockenen Signals überblendet - die Latenz der Kette ändert sich beim Bypass also nicht. */
    class Chain
    {
    public:
        Chain();
        ~Chain();

        void prepare (double sampleRate, int maxBlockSize, int numChannels);
        void reset();

        /** Instanz anlegen und vorbereiten (Message-Thread oder Probelauf). */
        ModuleDsp* ensure (int type);

        /** Fremd gehaltene Instanz einsetzen (eingebettetes Plugin, mit den Host-Parametern verknüpft). Message-Thread,
            vor prepare. Der Besitzer muss die Kette überleben. */
        void install (int type, ModuleDsp* external);
        ModuleDsp* instance (int type) const noexcept   { return slots[(size_t) type].live.load (std::memory_order_acquire); }

        /** Probelauf: Kerne mit eigenem Thread synchron rechnen lassen. Vor ensure() setzen. */
        void setOffline (bool b) { offline = b; }

        /** Audio-Thread. Module ohne Instanz werden übersprungen. */
        void process (juce::AudioBuffer<float>&, const ChainState&);

        /** Summe der Latenzen der Module in der Kette (Stand nach dem letzten Block). */
        int getLatency() const noexcept     { return latency.load (std::memory_order_relaxed); }

        /** Pegeländerung je Modultyp im letzten Block (dB, Ausgang - Eingang, geglättet), für die Kacheln. */
        float getActivityDb (int type) const noexcept { return slots[(size_t) type].activity.load (std::memory_order_relaxed); }

        double getSampleRate() const noexcept { return sampleRate; }

    private:
        struct Slot
        {
            std::unique_ptr<ModuleDsp> owned;
            ModuleDsp* dsp = nullptr;          // owned oder fremd (install)
            std::atomic<ModuleDsp*> live { nullptr };
            juce::AudioBuffer<float> dry, ring;   // ring: trockenes Signal, um die Latenz des Moduls verzögert gelesen
            int ringWrite = 0;
            juce::SmoothedValue<float> wet { 1.0f };
            bool fresh = true;
            float activitySmoothed = 0.0f;
            std::atomic<float> activity { 0.0f };
        };

        void processSlot (Slot&, juce::AudioBuffer<float>&, int numSamples, const float* values, bool active);
        void prepareSlot (Slot&);

        static constexpr int ringSize = 1 << 16;
        std::array<Slot, maxModules> slots;
        juce::CriticalSection createLock;
        double sampleRate = 0.0;
        int blockSize = 512, channels = 2;
        bool offline = false;
        std::atomic<int> latency { 0 };
    };
}
