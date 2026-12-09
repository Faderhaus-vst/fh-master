#pragma once

#include "Genres.h"
#include "Chain.h"

/** PB Master: Assistent. Aus dem Gehörten (Mitschnitt) und einem Ziel baut er eine Kette mit Einstellungen:

      EQ 2       Tonbalance: Abstand zum Ziel außerhalb des Toleranzkorridors, auf 6 Bänder verteilt (Least Squares)
      Rebalance  Gesangsbalance (nur Genre-Ziele, nur bei deutlichem Abstand)
      Multiband  Dynamik: wenn PLR über dem Ziel liegt; Schwellen aus den Bandpegeln des Mitschnitts
      Low End    zu viel Bass: glätten, zu wenig: Punch
      Saturation dezenter Glanz in den Höhen, wenn sie dünn sind (ab "Ausgewogen")
      Stereo     Breite zum Ziel (nie künstlich verbreitern), Bass Mono wenn der Bass breit ist
      Stabilizer / Clarity  Menge nach Intensität
      Lautheit   Gain-Staging über drei Stufen, damit der Limiter nicht alles allein macht:
                   Multiband  wird mit lauterem Ziel dichter (auch ohne Dynamik-Befund)
                   Clipper 2  Soft-Clip vor dem Maximizer: schneidet die obersten dB der Spitzen (Hard mit Knie,
                              4x Oversampling, Detail Preserve: Höhen laufen am Clip vorbei)
                   Maximizer  Rest; die fertige Kette wird offline am Mitschnitt gerechnet und der Gain nachgeregelt,
                              bis das Ziel (Streaming -14 / Laut -9 / Club -6 LUFS, Full Scale, eigenes) auf ±0,3 LU
                              getroffen ist. Ceiling True Peak -1 dBTP (Full Scale: Sample -0,1 dB).

    Intensität (0..4) skaliert EQ-Gains, Breite, Kompression, Clarity, Stabilizer, Soft Clip - nicht die Lautheit. */
namespace pbm
{
    /** Lautheitsziel (Zahl im Zustand gespeichert - nur hinten erweitern). Streaming -14, Laut -9, Club -6 LUFS-I,
        jeweils True Peak -1 dBTP; Full Scale: Genre-Lautheit, Sample-Ceiling -0,1 dB. */
    enum class Loudness { streaming = 0, fullScale, custom, loud, club };

    struct AssistantOptions
    {
        int genre = -1;                     // -1 = erkanntes Genre
        const Target* customTarget = nullptr;
        int intensity = 2;                  // 0 Dezent .. 4 Verwandelnd
        Loudness loudness = Loudness::streaming;
        float customLufs = -12.0f;
        // erlaubte Module (eigene Auswahl); Ein-Klick: alle
        bool useEq = true, useDynamics = true, useSaturation = true, useImager = true, useLowEnd = true,
             useStabilizer = true, useClarity = true, useRebalance = true;

        /** Nur Messtest: bisherige Lautheits-Strecke (bis 2026-12: Maximizer allein) zum Vergleich. */
        bool classicLoudness = false;
        /** Nur Messtest: Stellgrößen der Lautheits-Strecke vorgeben (< 0 = automatisch). */
        struct Tuning { float clipDb = -1.0f; int maxMode = -1; float character = -1.0f; float density = -1.0f; float preserve = -1.0f; int os = -1; } tuning;
    };

    /** Ein Satz der Zusammenfassung: Wörterbuch-Schlüssel + Werte für die Platzhalter. */
    struct SummaryItem
    {
        juce::String key;
        juce::StringArray args;
    };

    struct Proposal
    {
        bool valid = false;
        Features before, after;
        Detection detection;
        int genre = -1;                     // verwendetes Genre (-1 bei eigenem Ziel)
        Target target;
        float targetLufs = -14.0f;
        float ceilingDb = -1.0f;
        std::vector<int> order;             // Modultypen
        std::array<std::vector<float>, maxModules> values;   // vollständige Werte je Modultyp
        std::vector<SummaryItem> summary;
        int passes = 0;                     // Probeläufe für die Lautheit
    };

    /** Rechnet einige Sekunden (Probeläufe) - nicht auf dem Message- oder Audio-Thread aufrufen. */
    Proposal propose (const juce::AudioBuffer<float>& capture, double sampleRate, const AssistantOptions&,
                      const std::function<bool()>& shouldExit = {});

    /** Den Mitschnitt durch eine Kette rechnen (Probelauf, auch für Tests). */
    juce::AudioBuffer<float> render (const juce::AudioBuffer<float>& audio, double sampleRate, const std::vector<int>& order,
                                     const std::array<std::vector<float>, maxModules>& values);

    /** Ziellautheit für ein Ziel. */
    float targetLufsFor (const Target&, Loudness, float customLufs) noexcept;
}
