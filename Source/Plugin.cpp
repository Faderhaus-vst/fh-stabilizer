#include "PbPlugin.h"
#include "StabilizerDsp.h"
#include "ProEditor.h"
#include <juce_audio_formats/juce_audio_formats.h>

using namespace juce;

/** FH Stabilizer: adaptiver EQ, der die Klangbalance laufend Richtung einer Zielkurve zieht (Genre-Kurven, flach,
    aus dem Signal gelernt oder aus einer Referenzdatei). Shape hebt und senkt, Cut senkt nur. Linearphasig (STFT),
    Latenz = FFT-Größe (4096 Samples bis 50 kHz), wird dem Host gemeldet.
    Die eigene Zielkurve liegt im Zustand (Eigenschaft "customTarget") und lädt mit dem Projekt. */
class StabilizerProcessor : public pb::Processor, public stabilizer::Host
{
public:
    StabilizerProcessor() : pb::Processor (createLayout())
    {
        const auto raw = [this] (const String& id) { return params.getRawParameterValue (id); };
        target = raw ("target"); mode = raw ("mode"); amount = raw ("amount"); speed = raw ("speed");
        smoothing = raw ("smoothing"); sensitivity = raw ("sensitivity"); transients = raw ("transients");
        lowAmount = raw ("lowAmount"); midAmount = raw ("midAmount"); highAmount = raw ("highAmount");
        lowSplit = raw ("lowSplit"); highSplit = raw ("highSplit"); delta = raw ("delta"); output = raw ("output");
    }

    ~StabilizerProcessor() override { pool.removeAllJobs (true, 10000); }

    // Reihenfolge und IDs nie ändern (gespeicherte Projekte); neue Parameter nur hinten anhängen.
    // Reihenfolge der Ziel-Einträge = StabilizerDsp-Kurven (Index wird gespeichert), "Eigene" bleibt letzter.
    static pb::Layout createLayout()
    {
        pb::Layout layout;
        layout.add (pb::choiceParam ("target", "param.target",
                                     { "choice.target.balanced", "choice.target.pop", "choice.target.rock", "choice.target.hiphop",
                                       "choice.target.electronic", "choice.target.acoustic", "choice.target.orchestral",
                                       "choice.target.warm", "choice.target.bright", "choice.target.flat", "choice.target.custom" }, 0));
        layout.add (pb::choiceParam ("mode", "param.mode", { "choice.mode.shape", "choice.mode.cut" }, 0));
        layout.add (pb::percentParam ("amount", "param.amount", 0.5f));
        layout.add (pb::percentParam ("speed", "param.speed", 0.5f));
        layout.add (pb::percentParam ("smoothing", "param.smoothing", 0.5f));
        layout.add (pb::percentParam ("sensitivity", "param.sensitivity", 0.5f));
        layout.add (pb::percentParam ("transients", "param.transients", 0.0f));
        layout.add (pb::percentParam ("lowAmount", "param.lowAmount", 1.0f));
        layout.add (pb::percentParam ("midAmount", "param.midAmount", 1.0f));
        layout.add (pb::percentParam ("highAmount", "param.highAmount", 1.0f));
        layout.add (pb::hzParam ("lowSplit", "param.lowSplit", 40.0f, 1000.0f, 200.0f));
        layout.add (pb::hzParam ("highSplit", "param.highSplit", 1000.0f, 16000.0f, 4000.0f));
        layout.add (pb::boolParam ("delta", "param.delta", false));
        layout.add (pb::dbParam ("output", "param.output", -12.0f, 12.0f, 0.0f));
        return layout;
    }

    StringArray getEditorParameters() const override { return {}; }   // eigener Editor (createEditor)
    // Akzent der Profi-Linie (palette.json): FH Stabilizer
    Colour getPluginColour() const override { return pb::pro::accentFor ("Stabilizer").dark; }

    // Werks-Presets: je Kategorie von zurückhaltend bis kräftig. Nur Abweichungen vom Standard
    // (Ausgewogen, Shape, Amount 50 %, Speed/Smoothing/Sensitivity 50 %, Transienten 0, alle Bereiche 100 %).
    // target: 1 Pop, 2 Rock, 3 Hip-Hop, 4 Elektronisch, 5 Akustisch, 6 Orchester, 7 Warm, 8 Hell; mode 1 = Cut.
    std::vector<pb::Preset> getFactoryPresets() const override
    {
        return {
            { "cat.master", "preset.gentle",       { { "amount", 30 }, { "speed", 30 }, { "smoothing", 70 } } },
            { "cat.master", "preset.balance",      { { "amount", 55 }, { "transients", 30 } } },
            { "cat.master", "preset.rescue",       { { "amount", 85 }, { "speed", 65 }, { "smoothing", 40 }, { "sensitivity", 65 } } },

            { "cat.genre",  "preset.pop",          { { "target", 1 }, { "amount", 50 }, { "transients", 25 } } },
            { "cat.genre",  "preset.rock",         { { "target", 2 }, { "amount", 45 }, { "transients", 45 } } },
            { "cat.genre",  "preset.hiphop",       { { "target", 3 }, { "amount", 50 }, { "transients", 35 }, { "lowSplit", 150 } } },
            { "cat.genre",  "preset.electronic",   { { "target", 4 }, { "amount", 55 }, { "speed", 40 }, { "transients", 30 } } },
            { "cat.genre",  "preset.acoustic",     { { "target", 5 }, { "amount", 35 }, { "smoothing", 80 }, { "transients", 55 } } },
            { "cat.genre",  "preset.orchestral",   { { "target", 6 }, { "amount", 30 }, { "speed", 20 }, { "smoothing", 85 } } },

            { "cat.tone",   "preset.warm",         { { "target", 7 }, { "amount", 40 }, { "highAmount", 70 } } },
            { "cat.tone",   "preset.bright",       { { "target", 8 }, { "amount", 40 }, { "lowAmount", 30 } } },

            { "cat.fix",    "preset.resonances",   { { "mode", 1 }, { "amount", 60 }, { "speed", 80 }, { "smoothing", 15 }, { "sensitivity", 60 } } },
        };
    }

    // Editor der FH Profi-Linie (Source/ProEditor.h). Nur für Vorschaubilder (EditorSnapshot / PB Inspect): PB_DEMO=1
    // schickt ein Beispielsignal durch den DSP.
    AudioProcessorEditor* createEditor() override
    {
        if (SystemStats::getEnvironmentVariable ("PB_DEMO", {}) == "1")
            loadDemo();
        return new stui::Editor (*this, dsp, *this);
    }

    void prepareDsp (double newSampleRate, int maxBlockSize, int numChannels) override
    {
        dsp.prepare (newSampleRate, maxBlockSize, numChannels);
        setDspLatency (dsp.getLatency());
    }

    void resetDsp() override { dsp.reset(); }

    void processDsp (AudioBuffer<float>& buffer) override { dsp.process (buffer, settings()); }

    //--- eigene Zielkurve im Zustand (Eigenschaft der Wurzel, speichert der Rahmen mit) ---
    void setStateInformation (const void* data, int size) override
    {
        pb::Processor::setStateInformation (data, size);
        restoreCustomTarget();
    }

    //--- stabilizer::Host ------------------------------------------------------------
    void finishLearning() override
    {
        std::array<float, StabilizerDsp::numBands> curve {};
        if (dsp.getLearnedCurve (curve))
        {
            setCustomTarget (curve, pb::tr ("label.learnedName"));
            status = {};
        }
        else
            status = pb::tr ("label.learnTooShort");
    }

    void chooseReference() override
    {
        chooser = std::make_unique<FileChooser> (pb::tr ("label.chooseReference"), File(), "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles, [this] (const FileChooser& fc)
        {
            const auto file = fc.getResult();
            if (file.existsAsFile())
                analyseReferenceFile (file);
        });
    }

    String statusText() const override
    {
        if (status.isNotEmpty())
            return status;
        const auto name = params.state.getProperty ("customName").toString();
        if (dsp.hasCustomTarget() && name.isNotEmpty())
            return pb::tr ("label.customIs", name);
        return {};
    }

private:
    StabilizerDsp::Settings settings() const
    {
        StabilizerDsp::Settings s;
        s.target = jlimit (0, StabilizerDsp::numTargets - 1, roundToInt (target->load()));
        s.mode = roundToInt (mode->load());
        s.amount = amount->load(); s.speed = speed->load(); s.smoothing = smoothing->load();
        s.sensitivity = sensitivity->load(); s.transients = transients->load();
        s.lowAmount = lowAmount->load(); s.midAmount = midAmount->load(); s.highAmount = highAmount->load();
        s.lowSplitHz = lowSplit->load(); s.highSplitHz = jmax (highSplit->load(), lowSplit->load() * 2.0f);
        s.delta = delta->load() > 0.5f;
        s.outputDb = output->load();
        return s;
    }

    void setCustomTarget (const std::array<float, StabilizerDsp::numBands>& curve, const String& name)
    {
        dsp.setCustomTarget (curve);
        StringArray values;
        for (float v : curve)
            values.add (String (v, 2));
        params.state.setProperty ("customTarget", values.joinIntoString (" "), nullptr);
        params.state.setProperty ("customName", name, nullptr);
        if (auto* p = params.getParameter ("target"))
        {
            p->beginChangeGesture();
            p->setValueNotifyingHost (p->convertTo0to1 ((float) StabilizerDsp::customTarget));
            p->endChangeGesture();
        }
    }

    void restoreCustomTarget()
    {
        StringArray values;
        values.addTokens (params.state.getProperty ("customTarget").toString(), " ", {});
        values.removeEmptyStrings();
        if (values.size() != StabilizerDsp::numBands)
        {
            dsp.clearCustomTarget();
            return;
        }
        std::array<float, StabilizerDsp::numBands> curve {};
        for (int b = 0; b < StabilizerDsp::numBands; ++b)
            curve[(size_t) b] = values[b].getFloatValue();
        dsp.setCustomTarget (curve);
    }

    void analyseReferenceFile (const File& file)
    {
        status = pb::tr ("label.analysing", file.getFileNameWithoutExtension());
        WeakReference<pb::Processor> self (this);
        pool.addJob ([self, file]
        {
            AudioFormatManager formats;
            formats.registerBasicFormats();
            std::array<float, StabilizerDsp::numBands> curve {};
            bool ok = false;
            if (std::unique_ptr<AudioFormatReader> reader { formats.createReaderFor (file) })
            {
                // höchstens 10 Minuten, Stereo reicht
                const auto length = (int) std::min<int64> (reader->lengthInSamples, (int64) (reader->sampleRate * 600.0));
                AudioBuffer<float> audio (jlimit (1, 2, (int) reader->numChannels), jmax (1, length));
                reader->read (&audio, 0, length, 0, true, audio.getNumChannels() > 1);
                ok = StabilizerDsp::analyseReference (audio, reader->sampleRate, curve);
            }
            MessageManager::callAsync ([self, file, curve, ok]
            {
                if (auto* p = dynamic_cast<StabilizerProcessor*> (self.get()))
                {
                    if (ok)
                    {
                        p->setCustomTarget (curve, file.getFileNameWithoutExtension());
                        p->status = {};
                    }
                    else
                        p->status = pb::tr ("label.referenceFailed");
                }
            });
        });
    }

    void loadDemo()
    {
        // rosa-ähnliches Rauschen mit zu viel Bass und dumpfen Höhen, dazu Schläge: Ist, Ziel und Korrektur zeigen etwas
        const double sr = 48000.0;
        dsp.prepare (sr, 1024, 2);
        Random rng (3);
        float b0 = 0, b1 = 0, b2 = 0, lp = 0;
        AudioBuffer<float> buffer (2, 1024);
        auto s = settings();
        s.speed = 0.9f;
        for (int round = 0; round < 420; ++round)
        {
            for (int i = 0; i < buffer.getNumSamples(); ++i)
            {
                const float white = rng.nextFloat() * 2.0f - 1.0f;
                b0 = 0.99765f * b0 + white * 0.0990460f;
                b1 = 0.96300f * b1 + white * 0.2965164f;
                b2 = 0.57000f * b2 + white * 1.0526913f;
                const float pink = 0.06f * (b0 + b1 + b2 + white * 0.1848f);
                lp += 0.25f * (pink - lp);   // dumpf
                const double t = (round * buffer.getNumSamples() + i) / sr;
                const double beat = std::fmod (t, 0.5);
                const float kick = (float) (std::sin (MathConstants<double>::twoPi * 55.0 * t) * std::exp (-7.0 * beat));
                const float mid = 0.05f * (float) std::sin (MathConstants<double>::twoPi * 420.0 * t);
                buffer.setSample (0, i, lp + 0.35f * kick + mid);
                buffer.setSample (1, i, 0.95f * lp + 0.35f * kick + mid);
            }
            dsp.process (buffer, s);
        }
    }

    std::atomic<float>* target = nullptr, *mode = nullptr, *amount = nullptr, *speed = nullptr, *smoothing = nullptr,
                       *sensitivity = nullptr, *transients = nullptr, *lowAmount = nullptr, *midAmount = nullptr,
                       *highAmount = nullptr, *lowSplit = nullptr, *highSplit = nullptr, *delta = nullptr, *output = nullptr;
    StabilizerDsp dsp;
    ThreadPool pool { 1 };
    std::unique_ptr<FileChooser> chooser;
    String status;
};

AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new StabilizerProcessor(); }
