#include "Params.h"

using namespace juce;

namespace pbm
{
    namespace
    {
        String hzText (float v)
        {
            return v >= 1000.0f ? String (v / 1000.0f, v >= 10000.0f ? 1 : 2) + " kHz" : String (roundToInt (v)) + " Hz";
        }

        String msText (float v)
        {
            return v >= 1000.0f ? String (v / 1000.0f, 2) + " s" : String (v, v < 10.0f ? 1 : 0) + " ms";
        }

        /** Name "<Modul> <Parameter>" über das Wörterbuch. */
        template <typename Base>
        struct Named : Base
        {
            template <typename... Args>
            Named (String moduleKeyIn, Args&&... args) : Base (std::forward<Args> (args)...), moduleKey (std::move (moduleKeyIn)) {}

            String getName (int maximumStringLength) const override
            {
                const auto n = moduleKey.isEmpty() ? pb::tr (this->name) : pb::tr (moduleKey) + " " + pb::tr (this->name);
                return n.substring (0, maximumStringLength);
            }
            String getLabel() const override { return pb::tr (this->label); }

            String moduleKey;
        };

        /** Host-Parameter, der einen Parameter eines eingebetteten Plugins spiegelt. Gespeichert ist der Wert nur
            dort (getValue liest ihn), Änderungen laufen in beide Richtungen:
              Host/Preset/Undo/Assistent -> setValue -> Plugin-Parameter (mit Benachrichtigung, damit dessen
                                                       Parameterbaum und Editor es mitbekommen)
              Editor des Plugins -> Listener -> Benachrichtigung und Gesten dieses Parameters (Host, Undo, Presets) */
        struct LinkedParam : RangedAudioParameter, private AudioProcessorParameter::Listener
        {
            LinkedParam (const String& fullId, const String& moduleKeyIn, RangedAudioParameter& target)
                : RangedAudioParameter (ParameterID { fullId, 1 }, target.getName (128)), inner (target), moduleKey (moduleKeyIn)
            {
                inner.addListener (this);
            }
            ~LinkedParam() override { inner.removeListener (this); }

            float getValue() const override             { return inner.getValue(); }
            void setValue (float v) override
            {
                const ScopedValueSetter<bool> svs (echo(), true);
                inner.setValueNotifyingHost (v);
            }
            float getDefaultValue() const override      { return inner.getDefaultValue(); }
            int getNumSteps() const override            { return inner.getNumSteps(); }
            bool isDiscrete() const override            { return inner.isDiscrete(); }
            bool isBoolean() const override             { return inner.isBoolean(); }
            String getText (float v, int len) const override        { return inner.getText (v, len); }
            float getValueForText (const String& t) const override { return inner.getValueForText (t); }
            String getLabel() const override            { return inner.getLabel(); }
            StringArray getAllValueStrings() const override { return inner.getAllValueStrings(); }
            bool isOrientationInverted() const override { return inner.isOrientationInverted(); }
            bool isAutomatable() const override         { return inner.isAutomatable(); }
            const NormalisableRange<float>& getNormalisableRange() const override { return inner.getNormalisableRange(); }
            String getName (int maximumStringLength) const override
            {
                return (pb::tr (moduleKey) + " " + inner.getName (128)).substring (0, maximumStringLength);
            }

            void parameterValueChanged (int, float v) override
            {
                if (! echo())
                    sendValueChangedMessageToListeners (v);
            }
            void parameterGestureChanged (int, bool starting) override
            {
                if (starting) beginChangeGesture(); else endChangeGesture();
            }

            /** Gerade läuft unser eigenes setValue (gleicher Thread): Rückmeldung des Plugins nicht noch einmal melden. */
            static bool& echo() { thread_local bool flag = false; return flag; }

            RangedAudioParameter& inner;
            String moduleKey;
        };

        std::unique_ptr<RangedAudioParameter> make (const String& moduleKey, const String& fullId, const ParamSpec& p)
        {
            const ParameterID id { fullId, 1 };
            switch (p.kind)
            {
                case Kind::choice:
                {
                    const auto choices = p.choices;
                    return std::make_unique<Named<AudioParameterChoice>> (moduleKey, id, p.key, p.choices, (int) p.def,
                        AudioParameterChoiceAttributes()
                            .withStringFromValueFunction ([choices] (int i, int maxLen)
                            {
                                const auto t = pb::tr (choices[i]);
                                return maxLen > 0 ? t.substring (0, maxLen) : t;
                            })
                            .withValueFromStringFunction ([choices] (const String& text)
                            {
                                for (int i = 0; i < choices.size(); ++i)
                                    if (text.trim().equalsIgnoreCase (pb::tr (choices[i])) || text.trim().equalsIgnoreCase (choices[i]))
                                        return i;
                                return jlimit (0, choices.size() - 1, text.getIntValue());
                            }));
                }
                case Kind::toggle:
                    return std::make_unique<Named<AudioParameterBool>> (moduleKey, id, p.key, p.def > 0.5f,
                        AudioParameterBoolAttributes()
                            .withStringFromValueFunction ([] (bool v, int) { return pb::tr (v ? "kit.on" : "kit.off"); })
                            .withValueFromStringFunction ([] (const String& t)
                            {
                                const auto s = t.trim().toLowerCase();
                                return s == pb::tr ("kit.on").toLowerCase() || s == "on" || s == "an" || s == "1" || s == "true";
                            }));
                case Kind::percent:
                    return std::make_unique<Named<AudioParameterFloat>> (moduleKey, id, p.key, NormalisableRange<float> (0.0f, 1.0f), p.def,
                        AudioParameterFloatAttributes()
                            .withLabel ("%")
                            .withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v * 100.0f)) + " %"; })
                            .withValueFromStringFunction ([] (const String& s) { return s.getFloatValue() / 100.0f; }));
                case Kind::hz:
                case Kind::ms:
                {
                    NormalisableRange<float> range (p.min, p.max);
                    range.setSkewForCentre (std::sqrt (jmax (0.01f, p.min) * p.max));
                    const bool hz = p.kind == Kind::hz;
                    return std::make_unique<Named<AudioParameterFloat>> (moduleKey, id, p.key, range, p.def,
                        AudioParameterFloatAttributes()
                            .withLabel (hz ? "Hz" : "ms")
                            .withStringFromValueFunction ([hz] (float v, int) { return hz ? hzText (v) : msText (v); }));
                }
                case Kind::db:
                case Kind::real:
                default:
                {
                    NormalisableRange<float> range (p.min, p.max);
                    if (p.centre > p.min && p.centre < p.max)
                        range.setSkewForCentre (p.centre);
                    const auto unit = p.unit;
                    const int decimals = p.kind == Kind::db ? 1 : p.decimals;
                    return std::make_unique<Named<AudioParameterFloat>> (moduleKey, id, p.key, range, p.def,
                        AudioParameterFloatAttributes()
                            .withLabel (unit)
                            .withStringFromValueFunction ([decimals, unit] (float v, int)
                            {
                                return (decimals > 0 ? String (v, decimals) : String (roundToInt (v))) + (unit.isEmpty() ? String() : unit == ":1" ? String (":1") : " " + pb::tr (unit));
                            }));
                }
            }
        }
    }

    String shortName (const ParamSpec& p) { return pb::tr (p.key); }

    String valueText (const ParamSpec& p, float v)
    {
        auto param = make ({}, "x", p);
        return param->getText (param->convertTo0to1 (v), 64);
    }

    void addParameters (pb::Layout& layout, const std::array<EmbeddedModule*, maxModules>& embedded)
    {
        // global
        layout.add (pb::dbParam (gid::input, "p.input", -12.0f, 12.0f, 0.0f));
        layout.add (pb::dbParam (gid::output, "p.outGain", -12.0f, 12.0f, 0.0f));
        layout.add (pb::boolParam (gid::gainMatch, "p.gainMatch", false));
        layout.add (pb::choiceParam (gid::dither, "p.dither", { "c.os.off", "24 Bit", "20 Bit", "16 Bit", "12 Bit", "8 Bit" }, 0));
        layout.add (pb::choiceParam (gid::shaping, "p.shaping", { "c.shaping.off", "c.shaping.low", "c.shaping.medium", "c.shaping.high" }, 2));
        layout.add (pb::boolParam (gid::autoBlank, "p.autoBlank", true));
        layout.add (pb::boolParam (gid::mono, "p.mono", false));
        layout.add (pb::boolParam (gid::reference, "p.reference", false));
        layout.add (pb::boolParam (gid::refMatch, "p.refMatch", true));

        // Standardkette: EQ, Multiband, Stereo, Clipper 2, Maximizer (neutral eingestellt)
        const auto defaultPos = [] (const String& id)
        {
            const char* chain[] = { "eq", "mb", "img", "clip", "max" };
            for (int i = 0; i < 5; ++i)
                if (id == chain[i])
                    return i + 1;
            return 0;
        };

        for (auto& m : modules())
        {
            // Position in der Kette (0 = nicht drin). Nicht automatisierbar: ändert die Struktur.
            layout.add (std::make_unique<Named<AudioParameterInt>> (m.nameKey, ParameterID { posId (m), 1 }, "p.position", 0, maxModules,
                                                                     defaultPos (m.id), AudioParameterIntAttributes().withAutomatable (false)));
            layout.add (std::make_unique<Named<AudioParameterBool>> (m.nameKey, ParameterID { onId (m), 1 }, "p.moduleOn", true,
                AudioParameterBoolAttributes().withStringFromValueFunction ([] (bool v, int) { return pb::tr (v ? "kit.on" : "kit.off"); })));
            layout.add (std::make_unique<Named<AudioParameterBool>> (m.nameKey, ParameterID { soloId (m), 1 }, "p.moduleSolo", false,
                AudioParameterBoolAttributes().withStringFromValueFunction ([] (bool v, int) { return pb::tr (v ? "kit.on" : "kit.off"); })));
            const int t = moduleIndex (m.id);
            if (m.embedded)
            {
                auto* e = embedded[(size_t) t];
                jassert (e != nullptr && e->parameters().size() == m.params.size());
                for (size_t i = 0; i < m.params.size(); ++i)
                    layout.add (std::make_unique<LinkedParam> (paramId (m, m.params[i]), m.nameKey, *e->parameters()[i]));
            }
            else
                for (auto& p : m.params)
                    layout.add (make (m.nameKey, paramId (m, p), p));
        }
    }
}
