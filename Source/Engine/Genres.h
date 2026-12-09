#pragma once

#include "Analysis.h"

/** PB Master: Ziele des Assistenten (10 eigene Genre-Ziele + eigene Ziele aus Referenzdateien) und Genre-Erkennung.

    Ein Ziel beschreibt, wie ein fertig gemasterter Track des Genres typischerweise aussieht:
      - Tonbalance (dB je Oktave relativ, normiert wie Features::tonal) und eine Toleranz (Korridor),
      - Breite (Seite zu Mitte), Dynamik (PLR), typische Lautheit bei "Full Scale",
      - Puls: Tempo-Mitte und Regelmäßigkeit, Impulsdichte (für die Erkennung),
      - Gesangspräsenz 1–4 kHz (nur Genre-Ziele; eigene Ziele haben keine).
    Die Zahlen sind eigene Erfahrungswerte (keine Messdaten fremder Produkte). */
namespace pbm
{
    struct Target
    {
        juce::String nameKey;          // Wörterbuch-Schlüssel (Genre) oder Name (eigenes Ziel)
        bool custom = false;
        Curve tonal {};
        float toleranceDb = 2.5f;
        float widthDb = -9.0f;
        float plrDb = 9.0f;
        float fullScaleLufs = -9.0f;
        float tempoBpm = 115.0f;       // 0 = kein Puls erwartet
        float pulse = 0.5f;            // 0..1
        float onsetsPerSecond = 4.0f;
        bool hasVocal = true;
        float vocalDb = -2.5f;
    };

    /** Die 10 Genre-Ziele (feste Reihenfolge, Index wird im Zustand gespeichert). */
    const std::vector<Target>& genreTargets();
    constexpr int numGenres = 10;

    /** Passender Stabilizer-Zielkurven-Index (0..9) zu einem Genre. */
    int stabilizerTargetFor (int genre) noexcept;

    struct Detection
    {
        int best = -1;
        std::array<float, numGenres> score {};   // 0..1, Summe 1 (Wahrscheinlichkeit, grob)
        float confidence = 0.0f;                  // Abstand der besten zur zweiten Wahl, 0..1
    };

    /** Genre aus Spektrum, Puls (Tempo/Transienten), Dynamik und Breite. */
    Detection detectGenre (const Features&);

    /** Eigenes Ziel aus einem oder mehreren analysierten Dateien (gemittelt). */
    Target targetFromReferences (const std::vector<Features>&, const juce::String& name);

    /** Eigene Ziele: Dokumente\Faderhaus\FH Master\Targets\*.pbtarget (XML); ältere Ziele werden einmal übernommen. */
    juce::File customTargetFolder();
    bool saveCustomTarget (const Target&);
    std::vector<Target> loadCustomTargets();
}
