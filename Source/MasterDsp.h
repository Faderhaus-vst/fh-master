#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include "Engine/Chain.h"
#include "Engine/Dither.h"
#include "Modules/max/Loudness.h"
#include "Modules/max/TruePeak.h"
#include <memory>

/** DSP von PB Master (ohne JUCE-Processor, damit der Test ihn direkt messen kann).

    Eingang (Pegel) -> Mitschnitt für den Assistenten -> Modul-Kette -> Gain Match -> Ausgang -> Dither.
    Danach optional: Referenz-Track statt des eigenen Signals (zum Vergleichen, lautheitsangeglichen),
    Mono-Prüfung. Messung: Lautheit (BS.1770) und Spitzen am Ein- und Ausgang, Spektrum über einen Ring. */
class MasterDsp
{
public:
    struct Settings
    {
        float inputDb = 0.0f;
        float outputDb = 0.0f;
        bool gainMatch = false;        // Ausgang auf die Lautheit des Eingangs (fairer Vergleich mit Bypass)
        int ditherBits = 0;            // 0 aus, sonst Index in Dither::bitDepths
        int shaping = 2;               // Rauschformung 0 aus .. 3 stark
        bool autoBlank = true;         // Dither in Stille stumm
        bool mono = false;             // Abhören in Mono
        bool reference = false;        // Referenz statt Ausgang hören
        bool refMatch = true;          // Referenz auf die Lautheit des Ausgangs bringen
    };

    MasterDsp();

    void prepare (double sampleRate, int maxBlockSize, int numChannels);
    void reset();
    void process (juce::AudioBuffer<float>&, const Settings&, const pbm::ChainState&);

    pbm::Chain chain;
    int getLatency() const noexcept { return chain.getLatency(); }
    double getSampleRate() const noexcept { return sampleRate; }

    //--- Messung (Audio-Thread schreibt, jeder Thread liest) ----------------------------------
    pbm_max::LoudnessMeter inMeter, outMeter;
    std::atomic<float> inPeakDb { -100.0f }, outPeakDb { -100.0f }, outTruePeakDb { -100.0f };
    std::atomic<float> gainMatchDb { 0.0f };
    std::atomic<float> refGainDb { 0.0f };
    /** Ausgang: Korrelation -1..+1 und Breite (Seite gegen Mitte in dB), über ~300 ms geglättet. */
    std::atomic<float> outCorrelation { 1.0f }, outWidthDb { -100.0f };

    /** Mono-Summe für die Spektren (Ring, schreibender Index atomar). */
    static constexpr int scopeSize = 1 << 14;
    struct Scope
    {
        std::array<float, scopeSize> ring {};
        std::atomic<int> write { 0 };
        void push (const juce::AudioBuffer<float>&, int n) noexcept;
        void read (float* dest, int count) const noexcept;   // die letzten count Werte
    };
    Scope inScope, outScope, refScope;

    //--- Mitschnitt für den Assistenten (Message-Thread steuert) ---------------------------------
    static constexpr double maxCaptureSeconds = 30.0;
    void startCapture (double seconds);
    void cancelCapture() noexcept { capturing.store (false); captured.store (0); }
    bool isCapturing() const noexcept { return capturing.load(); }
    float captureProgress() const noexcept;
    /** Nach dem Ende: das Gehörte (nur Blöcke mit Signal), Stereo. Leer, solange es läuft. */
    juce::AudioBuffer<float> takeCapture();

    //--- Referenz-Track (Message-Thread setzt, Audio-Thread spielt) ------------------------------
    /** audio: in der Abtastrate des Hosts; lufs: integrierte Lautheit des Tracks. nullptr = keine Referenz. */
    void setReference (std::shared_ptr<juce::AudioBuffer<float>> audio, float lufs);
    void setReferenceLoop (double startSeconds, double endSeconds);
    double getReferencePosition() const noexcept { return refPosition.load(); }

private:
    double sampleRate = 44100.0;
    int channels = 2;
    juce::SmoothedValue<float> inGain { 1.0f }, outGain { 1.0f }, matchGain { 1.0f }, refGain { 1.0f };
    pbm_max::LoudnessMeter preMatchMeter;
    pbm::Dither dither;
    pbm_max::PeakInterpolator truePeak[2];
    float tpHold = 0.0f;
    double corrLR = 0.0, corrLL = 0.0, corrRR = 0.0, energyM = 0.0, energyS = 0.0;

    juce::AudioBuffer<float> captureBuffer;
    std::atomic<bool> capturing { false };
    std::atomic<int> captureTarget { 0 }, captured { 0 };

    juce::SpinLock refLock;
    std::shared_ptr<juce::AudioBuffer<float>> refAudio;
    float refLufs = -100.0f;
    std::atomic<double> refPosition { 0.0 };
    int refLoopStart = 0, refLoopEnd = 0;
};
