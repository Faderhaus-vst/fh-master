#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

class MasterProcessor;

/** Editor von FH Master in der gemeinsamen Hülle "Kette" (PB Kit, FhChain.h, identisch mit FH Vocal Strip):
    Kette mit Assistant-Kachel, Modulen und "+"-Kachel, Modulleiste (Intensity und LUFS beim Assistant), darunter der
    Assistant (Listen-Ring, Target) oder das echte Plugin des gewählten Moduls. Frei skalierbar 3 : 2. */
juce::AudioProcessorEditor* createMasterEditor (MasterProcessor&);
