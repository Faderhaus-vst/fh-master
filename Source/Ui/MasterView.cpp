#include "MasterView.h"
#include "../MasterProcessor.h"
#include "FhChain.h"
#include "PbLayout.h"

using namespace juce;

namespace pbm
{
    namespace
    {
        namespace chain = pb::chain;
        namespace pro = pb::pro;

        /** Zusammenfassung: Schlüssel + Werte (Werte, die selbst Schlüssel sind, z.B. "g.pop", werden übersetzt). */
        String summaryText (const SummaryItem& item)
        {
            auto text = pb::tr (item.key);
            for (int i = 0; i < item.args.size(); ++i)
            {
                auto a = item.args[i];
                a = pb::i18n::hasKey (a) ? pb::tr (a) : pro::fmt::realMinus (a);
                text = text.replace ("{" + String (i) + "}", a);
            }
            return text;
        }

        String lufsText (float v)
        {
            return v <= -70.0f ? String (CharPointer_UTF8 ("\xe2\x80\x93")) : pro::fmt::number (v, 1);
        }

        /** Modulfarbe: Profi-Plugins aus palette.json, ältere aus ihrer Plugin-Farbe (hell etwas dunkler). */
        pro::Accent accentOf (const ModuleInfo& mi)
        {
            const auto name = pb::i18n::lookup (mi.nameKey, pb::Language::english);
            if (pro::accentNames().contains (name))
                return pro::accentFor (name);
            const Colour c (mi.colour);
            return { c, c.darker (0.45f), c.darker (0.55f) };
        }

        const char* const audioFiles = "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg;*.m4a";

        //==============================================================================
        /** Assistant gewählt: Listen-Knopf 200 mit Ring r = 118 (ein Segment je Modul, beim Zuhören füllen sie sich
            nacheinander), Hinweissatz, Target und Loudness als Kapseln. Fläche 1200 x 566 (Körper ab y 156). */
        struct AssistantStage : Component, private Timer, public SettableTooltipClient
        {
            AssistantStage (MasterProcessor& p, chain::Shell& s) : proc (p), shell (s), service (p.assistant)
            {
                for (auto* c : { &target, &loudness, &apply })
                    addAndMakeVisible (c);
                target.onClick = [this] (chain::Capsule& c) { showTargetMenu (c); };
                loudness.onClick = [this] (chain::Capsule& c) { showLoudnessMenu (c); };
                apply.onClick = [this] (chain::Capsule&) { service.apply(); };
                pb::setTooltipKey (target, "ui.target.tip");
                pb::setTooltipKey (loudness, "ui.loudness.tip");
                startTimerHz (15);
            }

            static constexpr float cx = 600.0f, cy = 234.0f, ringR = 118.0f;
            Rectangle<float> button() const       { return Rectangle<float> (200.0f, 200.0f).withCentre ({ cx, cy }); }
            /** Unterer Teil des Knopfs ("One click · 12 s"): öffnet das Menü hinter Listen. */
            Rectangle<float> optionsZone() const  { return { cx - 80.0f, cy + 8.0f, 160.0f, 26.0f }; }

            void timerCallback() override
            {
                const auto st = service.getStatus();
                if (st == AssistantService::Status::listening || st == AssistantService::Status::thinking || st != lastStatus)
                    refresh();
                lastStatus = st;
            }

            String targetText() const
            {
                if (service.customTarget.isNotEmpty())
                    return service.customTarget;
                if (service.genre >= 0)
                    return pb::tr (genreTargets()[(size_t) service.genre].nameKey);
                auto text = pb::tr ("ui.autoGenre");
                if (auto pr = service.getProposal(); pr != nullptr && pr->detection.best >= 0)
                    text << " (" << pb::tr (genreTargets()[(size_t) pr->detection.best].nameKey) << ")";
                return text;
            }

            String loudnessText() const
            {
                if (service.loudness == 2)
                    return pro::fmt::number (service.customLufs, 1) + " LUFS";
                static const char* keys[] = { "ui.loud.streaming", "ui.loud.fullscale", "", "ui.loud.loud", "ui.loud.club" };
                return pro::fmt::realMinus (pb::tr (keys[jlimit (0, 4, service.loudness)]));
            }

            void refresh()
            {
                target.setContent (pb::tr ("ui.target"), targetText());
                loudness.setContent (pb::tr ("ui.loudness"), loudnessText());
                apply.setContent (pb::tr ("ui.assistant"), pb::tr ("ui.apply"));
                const bool showApply = ! service.oneClick && service.getProposal() != nullptr && ! service.getProposal()->order.empty();
                apply.setVisible (showApply);
                int w = target.preferredWidth() + 10 + loudness.preferredWidth() + (showApply ? 10 + apply.preferredWidth() : 0);
                int x = (getWidth() - w) / 2;
                for (auto* c : { &target, &loudness, &apply })
                    if (c->isVisible())
                    {
                        c->setBounds (x, 410, c->preferredWidth(), 34);
                        x += c->preferredWidth() + 10;
                    }
                repaint();
            }

            void paint (Graphics& g) override
            {
                const auto& look = shell.look();
                const auto& T = look.tokens();
                const Point<float> c (cx, cy);

                // Ring: Spur, darüber ein Segment je Modul der Kette in seiner Farbe
                g.setColour (T.track);
                g.drawEllipse (Rectangle<float> (2.0f * ringR, 2.0f * ringR).withCentre (c), 6.0f);
                const auto order = proc.getChainOrder();
                const int n = (int) order.size();
                const auto st = service.getStatus();
                const float progress = st == AssistantService::Status::listening ? service.getProgress() : 1.0f;
                for (int i = 0; i < n; ++i)
                {
                    const float span = 360.0f / (float) n;
                    const float a0 = -180.0f + (float) i * span + 3.0f, a1 = -180.0f + (float) (i + 1) * span - 3.0f;
                    const float fill = jlimit (0.0f, 1.0f, progress * (float) n - (float) i);
                    if (fill <= 0.0f || a1 <= a0)
                        continue;
                    g.setColour (chain::moduleColour (accentOf (modules()[(size_t) order[(size_t) i]]), look.dark));
                    g.strokePath (pro::arc (c, ringR, a0, a0 + (a1 - a0) * fill), PathStrokeType (6.0f, PathStrokeType::curved, PathStrokeType::rounded));
                }

                // Listen-Knopf: Kreis 200, Füllung wie Kacheln, Schatten, innerer Rand line2
                const auto b = button();
                Path circle;
                circle.addEllipse (b);
                DropShadow (Colours::black.withAlpha (look.dark ? 0.45f : 0.10f), 30, { 0, 10 }).drawForPath (g, circle);
                g.setColour (chain::tileFill (look.dark));
                g.fillPath (circle);
                const auto mouse = getMouseXYRelative().toFloat();
                if (isMouseOver() && b.contains (mouse))
                {
                    g.setColour (T.ctrl);
                    g.fillPath (circle);
                }
                g.setColour (T.line2);
                g.drawEllipse (b.reduced (0.5f), 1.0f);

                String title, sub;
                if (st == AssistantService::Status::listening)
                    title = pb::tr ("ui.listening", roundToInt (100.0f * service.getProgress()));
                else if (st == AssistantService::Status::thinking)
                    title = pb::tr ("ui.thinking");
                else
                    title = pb::tr (service.hasCapture() || service.getProposal() != nullptr ? "ui.listenAgain" : "ui.listen");
                sub = pb::tr (service.oneClick ? "ui.flow.oneclick" : "ui.flow.custom") + String::fromUTF8 (" \xc2\xb7 ")
                    + String (roundToInt (service.listenSeconds)) + " s";
                const bool busy = st == AssistantService::Status::listening || st == AssistantService::Status::thinking;
                pro::drawText (g, title, { b.getX() + 14.0f, cy - 30.0f, b.getWidth() - 28.0f, 36.0f },
                               pro::font (busy ? 18.0f : 26.0f, pro::Weight::bold), T.text);
                const auto oz = optionsZone();
                if (isMouseOver() && oz.contains (mouse))
                {
                    g.setColour (T.ctrl);
                    g.fillRoundedRectangle (oz, 13.0f);
                }
                pro::drawText (g, sub, oz, pro::font (12.0f, pro::Weight::semiBold), T.muted);

                // Hinweissatz bzw. Zusammenfassung des Vorschlags
                String sentence = pb::tr ("ui.assistHint");
                if (auto pr = service.getProposal(); pr != nullptr && ! busy)
                {
                    StringArray parts;
                    for (auto& item : pr->summary)
                        if (item.key != "as.genreDetected" && item.key != "as.genreChosen" && item.key != "as.targetCustom")
                            parts.add (summaryText (item));
                    if (! parts.isEmpty())
                    {
                        sentence = parts.joinIntoString (", ");
                        sentence = sentence.substring (0, 1).toUpperCase() + sentence.substring (1) + ".";
                    }
                }
                if (service.isLearning())
                    sentence = pb::tr ("ui.learning");
                g.setFont (pro::font (13.0f));
                g.setColour (T.muted);
                g.drawFittedText (sentence, Rectangle<int> (150, 366, 900, 36), Justification::centredTop, 2, 0.9f);
            }

            void mouseMove (const MouseEvent&) override  { repaint(); }
            void mouseExit (const MouseEvent&) override  { repaint(); }

            void mouseUp (const MouseEvent& e) override
            {
                if (! e.mouseWasClicked() || ! button().contains (e.position))
                    return;
                if (e.mods.isPopupMenu() || optionsZone().contains (e.position))
                {
                    showListenMenu();
                    return;
                }
                if (service.getStatus() == AssistantService::Status::listening || service.getStatus() == AssistantService::Status::thinking)
                    service.cancel();
                else
                    service.startListening();
                refresh();
            }

            String getTooltip() override
            {
                const auto p = getMouseXYRelative().toFloat();
                if (optionsZone().contains (p))
                    return pb::tr ("ui.listenOptions.tip");
                if (button().contains (p))
                    return pb::tr ("ui.listen.tip");
                return {};
            }

            //--- Menüs ------------------------------------------------------------------------------
            void showMenu (PopupMenu& menu, Component& anchor, std::function<void (int)> done)
            {
                auto& lnf = shell.proLookAndFeel();
                menu.setLookAndFeel (&lnf);
                menu.showMenuAsync (lnf.menuOptions (anchor), [safe = SafePointer<AssistantStage> (this), done] (int r)
                {
                    if (safe != nullptr && r > 0)
                    {
                        done (r);
                        safe->refresh();
                    }
                });
            }

            void recomputeIfCustom (bool always = false)
            {
                if (service.hasCapture() && (always || ! service.oneClick))
                    service.recompute();
            }

            /** Menü hinter Listen: Ablauf, Hördauer, erlaubte Module, Ziel aus Dateien lernen. */
            void showListenMenu()
            {
                PopupMenu menu, seconds, allowed;
                menu.addSectionHeader (pb::tr ("ui.workflow"));
                menu.addItem (1, pb::tr ("ui.flow.oneclick"), true, service.oneClick);
                menu.addItem (2, pb::tr ("ui.flow.custom"), true, ! service.oneClick);
                for (int s : { 8, 10, 12, 15, 20, 25, 30 })
                    seconds.addItem (100 + s, String (s) + " s", true, roundToInt (service.listenSeconds) == s);
                menu.addSeparator();
                menu.addSubMenu (pb::tr ("ui.listenTime"), seconds);
                static const char* allowedKeys[8] = { "m.eq", "m.mb", "m.sat", "m.img", "m.low", "m.stab", "m.clar", "m.reb" };
                for (int i = 0; i < 8; ++i)
                    allowed.addItem (200 + i, pb::tr (allowedKeys[i]), true, service.allowed[(size_t) i]);
                menu.addSubMenu (pb::tr ("ui.allowed"), allowed, ! service.oneClick);
                menu.addSeparator();
                menu.addItem (3, service.isLearning() ? pb::tr ("ui.learning") : pb::tr ("ui.learnTarget"), ! service.isLearning());
                anchorBox.setBounds (optionsZone().toNearestInt());
                showMenu (menu, anchorBox, [this] (int r)
                {
                    if (r == 1 || r == 2) service.oneClick = r == 1;
                    else if (r == 3) learnFromFiles();
                    else if (r >= 200) { service.allowed[(size_t) (r - 200)] = ! service.allowed[(size_t) (r - 200)]; recomputeIfCustom(); }
                    else if (r >= 100) service.listenSeconds = (float) (r - 100);
                });
            }

            void showTargetMenu (Component& anchor)
            {
                PopupMenu menu;
                auto pr = service.getProposal();
                String detected;
                if (pr != nullptr && pr->detection.best >= 0)
                    detected = " (" + pb::tr (genreTargets()[(size_t) pr->detection.best].nameKey) + ")";
                const bool isAuto = service.genre < 0 && service.customTarget.isEmpty();
                menu.addItem (1, pb::tr ("ui.autoGenre") + detected, true, isAuto);
                menu.addSeparator();
                for (int g = 0; g < numGenres; ++g)
                    menu.addItem (100 + g, pb::tr (genreTargets()[(size_t) g].nameKey), true, service.customTarget.isEmpty() && service.genre == g);
                if (! service.customTargets.empty())
                {
                    menu.addSeparator();
                    for (int i = 0; i < (int) service.customTargets.size(); ++i)
                        menu.addItem (200 + i, service.customTargets[(size_t) i].nameKey, true,
                                      service.customTarget == service.customTargets[(size_t) i].nameKey);
                }
                showMenu (menu, anchor, [this] (int id)
                {
                    service.customTarget = {};
                    service.genre = -1;
                    if (id >= 200)
                        service.customTarget = service.customTargets[(size_t) (id - 200)].nameKey;
                    else if (id >= 100)
                        service.genre = id - 100;
                    recomputeIfCustom (true);
                });
            }

            void showLoudnessMenu (Component& anchor)
            {
                PopupMenu menu, custom;
                menu.addItem (1, pro::fmt::realMinus (pb::tr ("ui.loud.streaming")), true, service.loudness == 0);
                menu.addItem (4, pro::fmt::realMinus (pb::tr ("ui.loud.loud")), true, service.loudness == 3);
                menu.addItem (5, pro::fmt::realMinus (pb::tr ("ui.loud.club")), true, service.loudness == 4);
                menu.addItem (2, pb::tr ("ui.loud.fullscale"), true, service.loudness == 1);
                for (int l = -6; l >= -24; --l)
                    custom.addItem (100 - l, pro::fmt::number ((double) l, 1) + " LUFS", true,
                                    service.loudness == 2 && roundToInt (service.customLufs) == l);
                menu.addSubMenu (pb::tr ("ui.loud.custom"), custom, true, nullptr, service.loudness == 2);
                showMenu (menu, anchor, [this] (int r)
                {
                    if (r == 1 || r == 2)
                        service.loudness = r - 1;
                    else if (r == 4 || r == 5)
                        service.loudness = r - 1;   // 3 Laut, 4 Club
                    else if (r >= 100)
                    {
                        service.loudness = 2;
                        service.customLufs = (float) (100 - r);
                    }
                    recomputeIfCustom();
                });
            }

            void learnFromFiles()
            {
                chooser = std::make_unique<FileChooser> (pb::tr ("ui.learnTarget"), File(), audioFiles);
                chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::canSelectMultipleItems,
                    [safe = SafePointer<AssistantStage> (this)] (const FileChooser& fc)
                    {
                        if (safe == nullptr || fc.getResults().isEmpty()) return;
                        auto files = fc.getResults();
                        if (files.size() > 10) files.removeRange (10, files.size() - 10);
                        const auto name = files.size() == 1 ? files[0].getFileNameWithoutExtension()
                                                             : pb::tr ("ui.targetFromN", files.size());
                        safe->service.learnTarget (files, name);
                    });
            }

            MasterProcessor& proc;
            chain::Shell& shell;
            AssistantService& service;
            chain::Capsule target, loudness, apply;
            Component anchorBox;
            std::unique_ptr<FileChooser> chooser;
            AssistantService::Status lastStatus = AssistantService::Status::idle;
        };

        //==============================================================================
        class MasterEditor : public chain::Shell,
                             public FileDragAndDropTarget
        {
        public:
            explicit MasterEditor (MasterProcessor& p) : chain::Shell (p), proc (p), stageView (p, *this)
            {
                setChainLineY (56.0f);
                barSlot().addAndMakeVisible (intensity);
                intensity.onChange = [this] (int i)
                {
                    proc.assistant.intensity = i;
                    if (proc.assistant.hasCapture() && ! proc.assistant.oneClick)
                        proc.assistant.recompute();
                };
                pb::setTooltipKey (intensity, "ui.intensity.tip");
                stage().addAndMakeVisible (stageView);
                stage().addChildComponent (anchor);
                stageView.setBounds (0, 0, chain::designW, chain::bodyH - chain::pluginTop);

                setFooterEntries ({ chain::FooterEntry::param (gid::input, "p.input"),
                                    chain::FooterEntry::param (gid::output, "p.output"),
                                    chain::FooterEntry::param (gid::dither, "p.dither"),
                                    chain::FooterEntry::param (gid::shaping, "ui.noiseShaping"),
                                    chain::FooterEntry::button ("p.reference",
                                        [this] { return String ((int) proc.references.getTracks().size()) + "/" + String (ReferenceService::maxTracks); },
                                        [this] (Component& a) { showReferenceMenu (a); }),
                                    chain::FooterEntry::separator(),
                                    chain::FooterEntry::toggle (gid::gainMatch, "ui.gainMatchShort"),
                                    chain::FooterEntry::toggle (gid::mono, "p.mono"),
                                    chain::FooterEntry::toggle (gid::autoBlank, "ui.autoBlankShort") });
                setPresetFormatter ([this]
                {
                    auto& pm = proc.presets();
                    const auto cat = pb::tr (pm.getCurrentCategory());
                    const auto name = pm.getCurrentDisplayName();
                    return cat.isNotEmpty() ? cat + String::fromUTF8 (" \xc2\xb7 ") + name : name;
                });
                refreshTexts();
                // Vorschaubilder: Ansicht über PB_MASTER_VIEW=<modul-id> wählen (sonst Assistant)
                select (moduleIndex (SystemStats::getEnvironmentVariable ("PB_MASTER_VIEW", {})));
            }

            ~MasterEditor() override
            {
                showPlugin (nullptr, {});
            }

            //--- Kette ----------------------------------------------------------------------------
            std::vector<chain::Tile> getTiles() override
            {
                const bool dark = look().dark;
                std::vector<chain::Tile> tiles;
                chain::Tile a;
                a.kind = chain::Tile::Kind::neutral;
                a.id = "assistant";
                a.name = pb::tr ("ui.assistant");
                const auto st = proc.assistant.getStatus();
                a.value = st == AssistantService::Status::listening ? String (roundToInt (100.0f * proc.assistant.getProgress())) + String::fromUTF8 ("\xe2\x80\xaf%")
                        : st == AssistantService::Status::thinking ? String (CharPointer_UTF8 ("\xe2\x80\xa6"))
                        : pb::tr ("ui.listen");
                a.activity = st == AssistantService::Status::listening ? proc.assistant.getProgress() : 0.0f;
                tiles.push_back (a);
                for (int type : proc.getChainOrder())
                {
                    const auto& mi = modules()[(size_t) type];
                    chain::Tile t;
                    t.id = mi.id;
                    t.name = pb::tr (mi.nameKey);
                    t.colour = chain::moduleColour (accentOf (mi), dark);
                    t.on = proc.isModuleOn (type);
                    t.solo = proc.isModuleSolo (type);
                    const float act = proc.dsp.chain.getActivityDb (type);
                    t.value = ! t.on ? pb::tr ("kit.off") : t.solo ? pb::tr ("ui.solo")
                                                                    : pro::fmt::db (std::abs (act) < 0.05f ? 0.0f : act);
                    t.activity = std::abs (act) / 12.0f;
                    tiles.push_back (t);
                }
                chain::Tile add;
                add.kind = chain::Tile::Kind::add;
                add.id = "add";
                tiles.push_back (add);
                return tiles;
            }

            int getSelectedTile() const override
            {
                if (selected < 0)
                    return 0;
                const auto order = proc.getChainOrder();
                const auto it = std::find (order.begin(), order.end(), selected);
                return it == order.end() ? 0 : 1 + (int) std::distance (order.begin(), it);
            }

            int typeOfTile (int i) const
            {
                const auto order = proc.getChainOrder();
                return isPositiveAndBelow (i - 1, (int) order.size()) ? order[(size_t) (i - 1)] : -1;
            }

            void tileClicked (int i) override     { select (typeOfTile (i)); }
            void tileDotClicked (int i) override
            {
                if (const int t = typeOfTile (i); t >= 0)
                    proc.setModuleOn (t, ! proc.isModuleOn (t));
            }

            bool canDragTile (int i) const override { return typeOfTile (i) >= 0; }

            void tileMoved (int from, int to) override
            {
                auto order = proc.getChainOrder();
                const int n = (int) order.size();
                const int f = from - 1, t = jlimit (0, n - 1, to - 1);
                if (! isPositiveAndBelow (f, n) || f == t)
                    return;
                const int type = order[(size_t) f];
                order.erase (order.begin() + f);
                order.insert (order.begin() + t, type);
                proc.history.setNextLabel ("hist.order");
                proc.setChainOrder (order);
            }

            void tileMenu (int i, Component& a) override
            {
                const int type = typeOfTile (i);
                if (type < 0)
                    return;
                PopupMenu menu;
                menu.addItem (1, pb::tr ("ui.on"), true, proc.isModuleOn (type));
                menu.addItem (2, pb::tr ("ui.solo"), true, proc.isModuleSolo (type));
                menu.addSeparator();
                menu.addItem (3, pb::tr ("ui.remove"));
                showMenu (menu, a, [this, type] (int r)
                {
                    if (r == 1) proc.setModuleOn (type, ! proc.isModuleOn (type));
                    if (r == 2) proc.setModuleSolo (type, ! proc.isModuleSolo (type));
                    if (r == 3)
                    {
                        proc.history.setNextLabel ("hist.remove");
                        proc.removeModule (type);
                        if (selected == type)
                            select (-1);
                    }
                });
            }

            /** Wohin ein neues Modul kommt: vor die Lautheits-Stufe am Ende (Clipper, Maximizer/Limiter). Ein Clipper
                selbst kommt direkt vor den Maximizer/Limiter. */
            int insertPoint (int type) const
            {
                const auto order = proc.getChainOrder();
                const auto isFinal = [] (const String& id) { return id == "max" || id == "lim" || id == "vlim"; };
                const bool clipper = modules()[(size_t) type].id == "clip";
                int at = (int) order.size();
                while (at > 0)
                {
                    const auto& id = modules()[(size_t) order[(size_t) at - 1]].id;
                    if (! (isFinal (id) || (! clipper && id == "clip")))
                        break;
                    --at;
                }
                return at;
            }

            void addTileClicked (Component& a) override
            {
                PopupMenu menu;
                menu.addSectionHeader (pb::tr ("ui.addModule"));
                for (const int t : menuOrder())
                    menu.addItem (t + 1, pb::tr (modules()[(size_t) t].nameKey), ! proc.isInChain (t));
                showMenu (menu, a, [this] (int r)
                {
                    proc.history.setNextLabel ("hist.add");
                    proc.addModule (r - 1, insertPoint (r - 1));
                    select (r - 1);
                });
            }

            chain::ModuleBar getModuleBar() override
            {
                chain::ModuleBar b;
                const auto& T = look().tokens();
                b.big = lufsText (proc.dsp.outMeter.integrated.load());
                b.sub = pb::tr ("ui.lufsSub", lufsText (proc.dsp.outTruePeakDb.load()));
                if (selected < 0)
                {
                    b.colour = T.text;
                    b.title = pb::tr ("ui.assistant");
                    b.meta = pb::tr ("ui.assistant.meta");
                    b.dotGlow = false;
                    return b;
                }
                const auto& mi = modules()[(size_t) selected];
                b.colour = chain::moduleColour (accentOf (mi), look().dark);
                b.title = pb::tr (mi.nameKey);
                const double sr = proc.getSampleRate() > 0.0 ? proc.getSampleRate() : 48000.0;
                int lat = 0;
                if (auto* inst = proc.dsp.chain.instance (selected))
                    lat = inst->latency();
                b.meta = pb::tr ("ui.moduleLatency", (lat == 0 ? String ("0") : lat * 1000.0 / sr < 10.0 ? pro::fmt::number (lat * 1000.0 / sr, 1) : pro::fmt::number (std::round (lat * 1000.0 / sr), 0)) + " ms")
                       + (proc.isModuleSolo (selected) ? String::fromUTF8 (" \xc2\xb7 ") + pb::tr ("ui.solo") : String());
                b.showOnTag = true;
                b.on = proc.isModuleOn (selected);
                return b;
            }

            void moduleBarOnClicked() override
            {
                if (selected >= 0)
                    proc.setModuleOn (selected, ! proc.isModuleOn (selected));
            }

            bool canUndo() override  { return proc.history.canUndo(); }
            bool canRedo() override  { return proc.history.canRedo(); }
            void undo() override     { proc.history.undo(); }
            void redo() override     { proc.history.redo(); }

            void tick() override
            {
                // gewähltes Modul aus der Kette entfernt (Undo, Preset, Assistant): zurück zum Assistant
                if (selected >= 0 && ! proc.isInChain (selected))
                    select (-1);
                intensity.setSelected (proc.assistant.intensity);
            }

            void refreshTexts() override
            {
                std::vector<chain::Segmented::Item> items;
                for (auto* k : { "ui.int.0", "ui.int.1", "ui.int.2", "ui.int.3", "ui.int.4" })
                    items.push_back ({ pb::tr (k), Colours::transparentBlack });
                intensity.setItems (items);
                intensity.setSelected (proc.assistant.intensity);
                intensity.setBounds (0, 0, intensity.preferredWidth(), 44);
                setBarSlotWidth (selected < 0 ? intensity.preferredWidth() : 0);
                stageView.refresh();
                if (selected >= 0)
                    setPluginColour (chain::moduleColour (accentOf (modules()[(size_t) selected]), look().dark));
            }

            //--- Ansicht --------------------------------------------------------------------------------
            void select (int type)
            {
                if (type >= 0 && (! proc.isInChain (type) || proc.embeddedProcessor (type) == nullptr))
                    type = -1;
                if (type == selected && (type < 0 || currentPlugin() != nullptr))
                    return;
                selected = type;
                showPlugin (nullptr, {});
                const bool assistant = type < 0;
                stageView.setVisible (assistant);
                intensity.setVisible (assistant);
                setBarSlotWidth (assistant ? intensity.preferredWidth() : 0);
                if (! assistant)
                    showPlugin (std::unique_ptr<AudioProcessorEditor> (createWithoutDemo (*proc.embeddedProcessor (type))),
                                chain::moduleColour (accentOf (modules()[(size_t) type]), look().dark),
                                ds::aluMetrics::headerH + ds::aluMetrics::seamH);
                else
                    stageView.refresh();
            }

            /** Vorschaubilder (PB_DEMO): eingebettet sollen die Plugins die Werte des Assistenten zeigen, keine eigenen. */
            static AudioProcessorEditor* createWithoutDemo (pb::Processor& p)
            {
                const auto demo = SystemStats::getEnvironmentVariable ("PB_DEMO", {});
               #if JUCE_WINDOWS
                if (demo.isNotEmpty()) _putenv_s ("PB_DEMO", "");
                auto* e = p.createEditor();
                if (demo.isNotEmpty()) _putenv_s ("PB_DEMO", demo.toRawUTF8());
               #else
                if (demo.isNotEmpty()) unsetenv ("PB_DEMO");
                auto* e = p.createEditor();
                if (demo.isNotEmpty()) setenv ("PB_DEMO", demo.toRawUTF8(), 1);
               #endif
                return e;
            }

            //--- Referenzen (Fuß "Reference n/10") -------------------------------------------------------
            void showReferenceMenu (Component& a)
            {
                const auto& tracks = proc.references.getTracks();
                const int sel = proc.references.getSelected();
                PopupMenu menu, remove, history;
                menu.addSectionHeader (pb::tr ("ui.references", (int) tracks.size(), ReferenceService::maxTracks));
                for (int i = 0; i < (int) tracks.size(); ++i)
                {
                    const auto& tr = *tracks[(size_t) i];
                    const String lufs = tr.failed ? pb::tr ("ui.unreadable")
                                      : tr.loaded ? lufsText (tr.features.integratedLufs) + " LUFS" : String ("...");
                    menu.addItem (1 + i, String (i + 1) + "  " + tr.name + "   " + lufs, tr.loaded, i == sel);
                    remove.addItem (21 + i, tr.name);
                }
                if (tracks.empty())
                    menu.addItem (99, pb::tr ("ui.dropHint"), false);
                menu.addItem (40, pb::tr ("ui.addRef"), (int) tracks.size() < ReferenceService::maxTracks);
                if (! tracks.empty())
                    menu.addSubMenu (pb::tr ("ui.remove"), remove);
                menu.addSeparator();
                const bool refOn = proc.params.getRawParameterValue (gid::reference)->load() > 0.5f;
                const bool refMatch = proc.params.getRawParameterValue (gid::refMatch)->load() > 0.5f;
                const bool canUse = isPositiveAndBelow (sel, (int) tracks.size()) && tracks[(size_t) sel]->loaded;
                menu.addItem (41, pb::tr ("ui.refListen"), canUse, refOn);
                menu.addItem (42, pb::tr ("p.refMatch"), true, refMatch);
                menu.addItem (43, pb::tr ("ui.matchEq"), canUse);
                menu.addSeparator();
                const auto& e = proc.history.getEntries();
                for (int i = (int) e.size() - 1; i >= 0; --i)
                {
                    auto label = e[(size_t) i].label;
                    if (label.startsWith ("hist."))
                        label = pb::tr (label);
                    history.addItem (1000 + i, String (i) + "  " + label, true, i == proc.history.getPosition());
                }
                history.addSeparator();
                history.addItem (999, pb::tr ("ui.clearHistory"));
                menu.addSubMenu (pb::tr ("ui.history"), history);
                showMenu (menu, a, [this] (int r)
                {
                    if (r >= 1000) proc.history.jumpTo (r - 1000);
                    else if (r == 999) proc.history.clear();
                    else if (r == 40) browseReferences();
                    else if (r == 41) toggleParam (gid::reference);
                    else if (r == 42) toggleParam (gid::refMatch);
                    else if (r == 43) matchToReference();
                    else if (r >= 21) proc.references.remove (r - 21);
                    else if (r >= 1) proc.references.select (r - 1);
                });
            }

            void toggleParam (const char* id)
            {
                if (auto* p = proc.params.getParameter (id))
                {
                    p->beginChangeGesture();
                    p->setValueNotifyingHost (p->getValue() > 0.5f ? 0.0f : 1.0f);
                    p->endChangeGesture();
                }
            }

            void browseReferences()
            {
                chooser = std::make_unique<FileChooser> (pb::tr ("ui.addRef"), File(), audioFiles);
                chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::canSelectMultipleItems,
                    [safe = SafePointer<MasterEditor> (this)] (const FileChooser& fc)
                    {
                        if (safe == nullptr) return;
                        for (auto& f : fc.getResults())
                            safe->proc.references.add (f);
                    });
            }

            /** Match EQ in die Kette (vor den Limiter) und auf die gewählte Referenz lernen. Eigene Kurve: das Gehörte des Assistenten. */
            void matchToReference()
            {
                const auto& tracks = proc.references.getTracks();
                const int sel = proc.references.getSelected();
                if (! isPositiveAndBelow (sel, (int) tracks.size()) || ! tracks[(size_t) sel]->loaded)
                    return;
                const int type = moduleIndex ("match");
                if (! proc.isInChain (type))
                {
                    proc.history.setNextLabel ("hist.add");
                    proc.addModule (type, insertPoint (type));
                }
                auto* inst = proc.dsp.chain.ensure (type);
                const double sr = proc.getSampleRate() > 0 ? proc.getSampleRate() : 48000.0;
                matchLearn (inst, *tracks[(size_t) sel]->audio, tracks[(size_t) sel]->audioRate, true, tracks[(size_t) sel]->name);
                auto own = proc.assistant.copyCapture();
                if (own.getNumSamples() > 0)
                    matchLearn (inst, own, sr, false, {});
                select (type);
            }

            bool isInterestedInFileDrag (const StringArray& files) override
            {
                for (auto& f : files)
                    if (ReferenceService::canRead (File (f)))
                        return true;
                return false;
            }

            void filesDropped (const StringArray& files, int, int) override
            {
                for (auto& f : files)
                    if (ReferenceService::canRead (File (f)))
                        proc.references.add (File (f));
            }

            void showMenu (PopupMenu& menu, Component& a, std::function<void (int)> done)
            {
                auto& lnf = proLookAndFeel();
                menu.setLookAndFeel (&lnf);
                menu.showMenuAsync (lnf.menuOptions (a), [safe = SafePointer<MasterEditor> (this), done] (int r)
                {
                    if (safe != nullptr && r > 0)
                    {
                        done (r);
                        safe->stageView.refresh();
                    }
                });
            }

            MasterProcessor& proc;
            AssistantStage stageView;
            chain::Segmented intensity;
            Component anchor;
            std::unique_ptr<FileChooser> chooser;
            int selected = -2;
        };
    }
}

AudioProcessorEditor* createMasterEditor (MasterProcessor& p) { return new pbm::MasterEditor (p); }
