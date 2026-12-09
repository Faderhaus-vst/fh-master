#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <vector>

/** PB Master: Analyse eines gehörten Ausschnitts (Assistent, Referenzen, Ziele aus Dateien).

    Tonbalance: Langzeit-Spektrum (FFT 8192, Hann, 50 % Überlappung), auf 1/3 Oktave geglättet und auf "rosa"
    bezogen (+3 dB/Okt): ein flacher Verlauf bedeutet gleiche Energie je Oktave. Auf 0 dB im Mittel 100 Hz–5 kHz
    gezogen, damit nur die Form zählt. Dazu Lautheit (BS.1770, integriert), True Peak, PLR (Spitze zu Lautheit),
    Lautheitsbereich (Kurzzeit 10..95 %), Breite (Seite zu Mitte je Bereich), Korrelation, Tempo und Impulsdichte
    (Spektralfluss, Autokorrelation 60–180 BPM). */
namespace pbm
{
    constexpr int numPoints = 96;                   // Tonbalance-Punkte, logarithmisch 20 Hz .. 20 kHz
    double pointHz (int i) noexcept;
    int pointNear (double hz) noexcept;

    using Curve = std::array<float, numPoints>;

    /** Mittelwert einer Kurve über einen Frequenzbereich. */
    float curveMean (const Curve&, double loHz, double hiHz) noexcept;

    /** Kurve auf 0 dB im Mittel 100 Hz–5 kHz ziehen. */
    void normaliseCurve (Curve&) noexcept;

    struct Features
    {
        bool valid = false;
        double seconds = 0.0;
        Curve tonal {};                 // dB je Oktave relativ (siehe oben)
        float integratedLufs = -100.0f;
        float shortTermMaxLufs = -100.0f;
        float truePeakDb = -100.0f;
        float plrDb = 0.0f;             // True Peak - integriert
        float lraLu = 0.0f;             // Lautheitsbereich
        float widthDb = -40.0f;         // Seite zu Mitte, 150 Hz–16 kHz
        float lowWidthDb = -40.0f;      // Seite zu Mitte unter 150 Hz
        float correlation = 1.0f;       // -1..1
        float tempoBpm = 0.0f;          // 0 = kein Puls erkannt
        float pulse = 0.0f;             // 0..1: wie regelmäßig der Puls ist
        float onsetsPerSecond = 0.0f;
        float vocalDb = 0.0f;           // Präsenz 1–4 kHz im Mittel gegenüber 100 Hz–5 kHz (Gesangsbalance)

        /** Bandmittel (dB) aus tonal: Sub 20–60, Bass 60–250, Tiefmitten 250–800, Mitten 0,8–3 k, Präsenz 3–8 k, Luft 8–20 k. */
        float band (int index) const noexcept;
        static constexpr int numBands = 6;
    };

    /** Analysiert einen Stereo-Ausschnitt (beliebig lang, sinnvoll ab 8 s). */
    Features analyse (const juce::AudioBuffer<float>&, double sampleRate);

    /** Kurzes Spektrum für die Anzeige: Samples (mono) -> dB je Punkt (1/6 Oktave, rosa bezogen, nicht normiert). */
    class LiveSpectrum
    {
    public:
        static constexpr int order = 13, size = 1 << order;
        LiveSpectrum();
        /** samples: size Werte. decay: 0..1 (Anteil des alten Werts). */
        void update (const float* samples, double sampleRate, float decay);
        const Curve& curve() const noexcept { return smoothed; }
        void clear() { smoothed.fill (-120.0f); }

    private:
        juce::dsp::FFT fft { order };
        juce::dsp::WindowingFunction<float> window { (size_t) size, juce::dsp::WindowingFunction<float>::hann };
        std::vector<float> work;
        Curve smoothed {};
    };

    /** Leistungsspektrum (je FFT-Bin) -> Kurve je Punkt mit Glättung über 'octaves', rosa bezogen. */
    void binsToCurve (const std::vector<double>& power, int fftSize, double sampleRate, double octaves, Curve& out);
}
