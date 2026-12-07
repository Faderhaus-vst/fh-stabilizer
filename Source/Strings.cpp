// FH Stabilizer: Wörterbuch Englisch/Deutsch (Schlüssel, Englisch, Deutsch). Anleitung: PB Kit\I18N.md.
#include "PbI18n.h"

const pb::i18n::Table& pb::i18n::pluginStrings()
{
    static const Table table {
        // Parameter (Host und Editor)
        { "param.target",      "Target",        "Ziel" },
        { "param.mode",        "Mode",          "Modus" },
        { "param.amount",      "Amount",        "Stärke" },
        { "param.speed",       "Speed",         "Tempo" },
        { "param.smoothing",   "Smoothing",     "Glättung" },
        { "param.sensitivity", "Sensitivity",   "Empfindlich" },
        { "param.transients",  "Transients",    "Transienten" },
        { "param.lowAmount",   "Low",           "Tiefen" },
        { "param.midAmount",   "Mid",           "Mitten" },
        { "param.highAmount",  "High",          "Höhen" },
        { "param.lowSplit",    "Low Split",     "Trennung tief" },
        { "param.highSplit",   "High Split",    "Trennung hoch" },
        { "param.delta",       "Delta",         "Delta" },
        { "param.output",      "Output",        "Output" },

        // Auswahl (Reihenfolge = gespeicherter Index)
        { "choice.target.balanced",   "Balanced",     "Ausgewogen" },
        { "choice.target.pop",        "Pop",          "Pop" },
        { "choice.target.rock",       "Rock",         "Rock" },
        { "choice.target.hiphop",     "Hip-Hop",      "Hip-Hop" },
        { "choice.target.electronic", "Electronic",   "Elektronisch" },
        { "choice.target.acoustic",   "Acoustic",     "Akustisch" },
        { "choice.target.orchestral", "Orchestral",   "Orchester" },
        { "choice.target.warm",       "Warm",         "Warm" },
        { "choice.target.bright",     "Bright",       "Hell" },
        { "choice.target.flat",       "Flat (Pink)",  "Flach (rosa)" },
        { "choice.target.custom",     "Custom",       "Eigene" },
        { "choice.mode.shape",        "Shape",        "Formen" },
        { "choice.mode.cut",          "Cut",          "Absenken" },

        // Oberfläche
        { "label.measured",       "Measured",          "Ist" },
        { "label.target",         "Target",            "Ziel" },
        { "label.live",           "Now",               "Jetzt" },
        { "label.correction",     "Correction",        "Korrektur" },
        { "label.low",            "Low",               "Tiefen" },
        { "label.mid",            "Mid",               "Mitten" },
        { "label.high",           "High",              "Höhen" },
        { "label.learn",          "Learn",             "Lernen" },
        { "label.reference",      "Load Reference …",  "Referenz laden …" },
        { "label.chooseReference","Choose a reference track", "Referenzstück wählen" },
        { "label.learning",       "Learning … {0} s",  "Lernen … {0} s" },
        { "label.learnedName",    "Learned",           "Gelernt" },
        { "label.learnTooShort",  "Too short - learn for at least 2 seconds of audio", "Zu kurz - mindestens 2 Sekunden Audio lernen" },
        { "label.analysing",      "Analysing {0} …",   "Analysiere {0} …" },
        { "label.referenceFailed","Could not read the reference (too short, too quiet or unknown format)",
                                  "Referenz nicht lesbar (zu kurz, zu leise oder unbekanntes Format)" },
        { "label.customIs",       "Custom target: {0}", "Eigenes Ziel: {0}" },
        // Profi-Linie (ProEditor.h)
        { "label.delta",          "Delta",             "Delta" },
        { "label.deviation",      "Deviation from target {0} dB", "Abweichung vom Ziel {0} dB" },
        { "label.targetIs",       "Target {0}",        "Ziel {0}" },
        { "hint.drag",            "drag zone tags and splits in the correction lane",
                                  "Zonen-Chips und Trennungen in der Korrektur ziehen" },

        // Tooltips
        { "tip.well",      "Top: long-term balance (measured) against the target. Bottom: the correction applied right now. "
                           "Drag the two split lines to set Low / Mid / High; double-click resets",
                           "Oben: Langzeit-Balance (Ist) gegen das Ziel. Unten: die Korrektur, die gerade wirkt. "
                           "Die zwei Trennlinien ziehen legt Tiefen / Mitten / Höhen fest; Doppelklick setzt zurück" },
        { "tip.learn",     "Listen to the playing audio and use its balance as the custom target (press again to finish)",
                           "Hört dem laufenden Audio zu und nimmt seine Balance als eigenes Ziel (zum Beenden noch einmal drücken)" },
        { "tip.reference", "Analyse an audio file and use its balance as the custom target",
                           "Analysiert eine Audiodatei und nimmt ihre Balance als eigenes Ziel" },

        { "tip.target",    "The tonal balance to pull towards. Flat = pink noise. Custom = learned or loaded from a reference",
                           "Die Klangbalance, zu der hin gezogen wird. Flach = rosa Rauschen. Eigene = gelernt oder aus einer Referenz" },
        { "tip.mode",      "Shape: raises and lowers towards the target. Cut: only lowers what sticks out, reacts faster",
                           "Formen: hebt und senkt Richtung Ziel. Absenken: senkt nur, was heraussteht, reagiert schneller" },

        // Preset-Kategorien
        { "cat.master",  "Mastering",   "Mastering" },
        { "cat.genre",   "Genre",       "Genre" },
        { "cat.tone",    "Tone",        "Klangfarbe" },
        { "cat.fix",     "Repair",      "Reparieren" },

        // Werks-Presets
        { "preset.gentle",      "Gentle Balance",       "Sanft ausgleichen" },
        { "preset.balance",     "Balanced Master",      "Ausgewogener Master" },
        { "preset.rescue",      "Rescue a Mix",         "Mix retten" },
        { "preset.pop",         "Pop Master",           "Pop-Master" },
        { "preset.rock",        "Rock Master",          "Rock-Master" },
        { "preset.hiphop",      "Hip-Hop Master",       "Hip-Hop-Master" },
        { "preset.electronic",  "Club Master",          "Club-Master" },
        { "preset.acoustic",    "Acoustic Master",      "Akustik-Master" },
        { "preset.orchestral",  "Orchestral Master",    "Orchester-Master" },
        { "preset.warm",        "Warm It Up",           "Wärmer machen" },
        { "preset.bright",      "Open the Top",         "Höhen öffnen" },
        { "preset.resonances",  "Tame Build-Ups",       "Anhäufungen zähmen" },
    };
    return table;
}
