#pragma once

#include "PbPlugin.h"
#include "Chain.h"
#include "Embedded.h"

/** Host-Parameter von PB Master: globale Regler, je Modul Position/An/Solo und die Modul-Parameter.
    IDs nie ändern (gespeicherte Projekte und Presets). */
namespace pbm
{
    /** Name im Host: "<Modul> <Parameter>", in der aktuellen Sprache. Eingebettete Plugins (embedded[t] != nullptr):
        ihre Parameter werden als verknüpfte Host-Parameter "<modul>_<id>" angelegt (ein Wert, zwei Sichten). */
    void addParameters (pb::Layout&, const std::array<EmbeddedModule*, maxModules>& embedded);

    /** Kurzer Parametername (ohne Modul) für die Bedienoberfläche. */
    juce::String shortName (const ParamSpec&);

    /** Werte als Text, wie der Host sie zeigt (für den Assistenten-Bericht und Tests). */
    juce::String valueText (const ParamSpec&, float value);

    /** Globale Parameter-IDs */
    namespace gid
    {
        inline const char* input = "input";
        inline const char* output = "output";
        inline const char* gainMatch = "gainmatch";
        inline const char* dither = "dither";
        inline const char* shaping = "shaping";
        inline const char* autoBlank = "autoblank";
        inline const char* mono = "mono";
        inline const char* reference = "reference";
        inline const char* refMatch = "refmatch";
    }
}
