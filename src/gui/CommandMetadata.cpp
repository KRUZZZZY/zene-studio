/*
 * CommandMetadata.cpp - how a registered command and its arguments read to a musician
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#include "CommandMetadata.h"

#include <cmath>

#include <QCoreApplication>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QMessageBox>
#include <QRegularExpression>
#include <QSet>

#include "CommandForm.h"
#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "GuiApplication.h"
#include "RevisionComparisonText.h"
#include "ScriptCommandBridge.h"
#include "UnattendedRun.h"

namespace lmms::gui
{

namespace
{

//! The spelling a word of an id or a key takes in prose: an acronym, a unit, an expansion.
const QHash<QString, QString>& wordForms()
{
	static const QHash<QString, QString> forms{
		{QStringLiteral("db"), QStringLiteral("dB")}, {QStringLiteral("hz"), QStringLiteral("Hz")},
		{QStringLiteral("khz"), QStringLiteral("kHz")}, {QStringLiteral("bpm"), QStringLiteral("BPM")},
		{QStringLiteral("id"), QStringLiteral("ID")}, {QStringLiteral("ids"), QStringLiteral("IDs")},
		{QStringLiteral("midi"), QStringLiteral("MIDI")}, {QStringLiteral("smf"), QStringLiteral("MIDI file")},
		{QStringLiteral("mts"), QStringLiteral("MTS")}, {QStringLiteral("vca"), QStringLiteral("VCA")},
		{QStringLiteral("oop"), QStringLiteral("out-of-process")}, {QStringLiteral("pdc"), QStringLiteral("latency compensation")},
		{QStringLiteral("cpu"), QStringLiteral("CPU")}, {QStringLiteral("ui"), QStringLiteral("UI")},
		{QStringLiteral("fx"), QStringLiteral("FX")}, {QStringLiteral("lufs"), QStringLiteral("LUFS")},
		{QStringLiteral("mpe"), QStringLiteral("MPE")}, {QStringLiteral("lua"), QStringLiteral("Lua")},
		{QStringLiteral("json"), QStringLiteral("JSON")}, {QStringLiteral("url"), QStringLiteral("URL")},
		{QStringLiteral("dawproject"), QStringLiteral("DAWproject")}, {QStringLiteral("wasm"), QStringLiteral("WASM")},
		{QStringLiteral("vst"), QStringLiteral("VST")}, {QStringLiteral("vst3"), QStringLiteral("VST3")},
		{QStringLiteral("clap"), QStringLiteral("CLAP")}, {QStringLiteral("lv2"), QStringLiteral("LV2")},
		{QStringLiteral("lfo"), QStringLiteral("LFO")}, {QStringLiteral("eq"), QStringLiteral("EQ")},
		{QStringLiteral("rms"), QStringLiteral("RMS")}, {QStringLiteral("osc"), QStringLiteral("OSC")},
		{QStringLiteral("wav"), QStringLiteral("WAV")}, {QStringLiteral("flac"), QStringLiteral("FLAC")},
		{QStringLiteral("mp3"), QStringLiteral("MP3")}, {QStringLiteral("ogg"), QStringLiteral("OGG")},
		{QStringLiteral("aiff"), QStringLiteral("AIFF")}, {QStringLiteral("tpdf"), QStringLiteral("TPDF")},
		{QStringLiteral("livecode"), QStringLiteral("live code")}, {QStringLiteral("safestart"), QStringLiteral("safe start")},
		{QStringLiteral("pct"), QStringLiteral("percent")}, {QStringLiteral("bak"), QStringLiteral("backup")},
	};
	return forms;
}

//! The unit a key's last word names ("gain_db" -> dB). Only for numeric fields (fieldUnit).
const QHash<QString, QString>& unitWords()
{
	static const QHash<QString, QString> units{
		{QStringLiteral("db"), QStringLiteral("dB")}, {QStringLiteral("ms"), QStringLiteral("ms")},
		{QStringLiteral("hz"), QStringLiteral("Hz")}, {QStringLiteral("khz"), QStringLiteral("kHz")},
		{QStringLiteral("bpm"), QStringLiteral("BPM")}, {QStringLiteral("tempo"), QStringLiteral("BPM")},
		{QStringLiteral("pct"), QStringLiteral("%")}, {QStringLiteral("percent"), QStringLiteral("%")},
		{QStringLiteral("tick"), QStringLiteral("ticks")}, {QStringLiteral("ticks"), QStringLiteral("ticks")},
		{QStringLiteral("sec"), QStringLiteral("s")}, {QStringLiteral("secs"), QStringLiteral("s")},
		{QStringLiteral("seconds"), QStringLiteral("s")}, {QStringLiteral("semitones"), QStringLiteral("semitones")},
		{QStringLiteral("semis"), QStringLiteral("semitones")}, {QStringLiteral("cents"), QStringLiteral("cents")},
		{QStringLiteral("frames"), QStringLiteral("frames")}, {QStringLiteral("samples"), QStringLiteral("samples")},
		{QStringLiteral("bars"), QStringLiteral("bars")}, {QStringLiteral("beats"), QStringLiteral("beats")},
		{QStringLiteral("lufs"), QStringLiteral("LUFS")}, {QStringLiteral("bytes"), QStringLiteral("bytes")},
		{QStringLiteral("octaves"), QStringLiteral("octaves")}, {QStringLiteral("steps"), QStringLiteral("steps")},
	};
	return units;
}

//! Verbs that read as nothing on their own: "remove" names its object, the command's group.
const QSet<QString>& objectVerbs()
{
	static const QSet<QString> verbs{QStringLiteral("add"), QStringLiteral("remove"), QStringLiteral("create"),
		QStringLiteral("delete"), QStringLiteral("rename"), QStringLiteral("move"), QStringLiteral("select"),
		QStringLiteral("duplicate"), QStringLiteral("split"), QStringLiteral("clear"), QStringLiteral("load"),
		QStringLiteral("save"), QStringLiteral("open"), QStringLiteral("import"), QStringLiteral("export"),
		QStringLiteral("reset"), QStringLiteral("enable"), QStringLiteral("disable"), QStringLiteral("assign"),
		QStringLiteral("unassign"), QStringLiteral("apply"), QStringLiteral("list"), QStringLiteral("get"),
		QStringLiteral("set"), QStringLiteral("restart"), QStringLiteral("bypass"), QStringLiteral("merge"),
		QStringLiteral("diff"), QStringLiteral("run"), QStringLiteral("read"), QStringLiteral("unload")};
	return verbs;
}

//! A trailing action word that a name puts first: "tempo_map_add" reads "Add Tempo Map".
const QSet<QString>& trailingActions()
{
	static const QSet<QString> actions{QStringLiteral("add"), QStringLiteral("remove"), QStringLiteral("set"),
		QStringLiteral("get"), QStringLiteral("list"), QStringLiteral("clear"), QStringLiteral("apply"),
		QStringLiteral("save"), QStringLiteral("delete"), QStringLiteral("create"), QStringLiteral("rename"),
		QStringLiteral("load"), QStringLiteral("import"), QStringLiteral("export"), QStringLiteral("generate"),
		QStringLiteral("arm"), QStringLiteral("reset"), QStringLiteral("sync"), QStringLiteral("move"),
		QStringLiteral("enable"), QStringLiteral("disable"), QStringLiteral("discard"), QStringLiteral("restore")};
	return actions;
}

//! The few ids the rules above would name badly.
const QHash<QString, const char*>& nameOverrides()
{
	static const QHash<QString, const char*> names{
		{QStringLiteral("render.render"), QT_TRANSLATE_NOOP("CommandMetadata", "Render Project")},
		{QStringLiteral("control.ping"), QT_TRANSLATE_NOOP("CommandMetadata", "Check the Control Connection")},
		{QStringLiteral("control.commands_list"), QT_TRANSLATE_NOOP("CommandMetadata", "List Commands")},
		{QStringLiteral("control.id_contract"), QT_TRANSLATE_NOOP("CommandMetadata", "Show the ID Contract")},
		{QStringLiteral("control.surface_report"), QT_TRANSLATE_NOOP("CommandMetadata", "Show the Control Surface Report")},
		{QStringLiteral("control.transactions"), QT_TRANSLATE_NOOP("CommandMetadata", "Show Recent Changes")},
		{QStringLiteral("control.undo_depth"), QT_TRANSLATE_NOOP("CommandMetadata", "Show Undo Depth")},
	};
	return names;
}

/*! The few descriptions whose wording is the script's rather than a musician's: the argument key a person
 *  never types, the id of the command that follows on. The forms and the palette say these with the names
 *  the launcher's menus carry; the registry keeps its own text, which is where `control.commands_list`, MCP
 *  and the help centre still reach the key and the route. */
const QHash<QString, const char*>& descriptionWordings()
{
	static const QHash<QString, const char*> wordings{
		{QStringLiteral("session.set_scene"), QT_TRANSLATE_NOOP("CommandMetadata",
			"Name a scene and give it its own tempo, time signature and colour, and its Follow Action chain. "
			"A field you fill in is written, and a tempo or time signature you give applies to that scene; a "
			"field you leave alone keeps what it had. Switch the tempo override or the metre override off to "
			"keep the stored value for later without applying it, and leave the colour blank to clear it. The "
			"Follow Actions you give replace the scene's own chain, and giving none clears it; Follow Action "
			"Chain... in the scene's menu sets them, and a chain moves the whole row together when it fires. "
			"Undo reverses this in one step.")},
		{QStringLiteral("session.set_slot"), QT_TRANSLATE_NOOP("CommandMetadata",
			"Define one grid cell: a MIDI clip and the pattern it plays, an audio clip and its file, or an "
			"empty cell; plus how it launches, how it is quantised, how it plays back, and its Follow Action "
			"chain. Only the fields you fill in are written: a cell that is playing takes its new content at "
			"once, and one you empty stops. Follow Action Chain... in the cell's menu sets that cell's chain, "
			"and Follow Actions there switches it on or off. Undo reverses this in one step.")},
		{QStringLiteral("session.set_grid"), QT_TRANSLATE_NOOP("CommandMetadata",
			"Resize the Session View grid: a column per song track and a row per scene. Cells keep their "
			"content and their place, new cells are empty, and a cell that is playing when the grid no longer "
			"holds it stops. Undo reverses the resize in one step.")},
		{QStringLiteral("plugin.selected_load"), QT_TRANSLATE_NOOP("CommandMetadata",
			"Load a plug-in onto what is selected: an instrument onto the selected track, or an effect onto the "
			"selected track or mixer channel. The list beside the field is this build's own catalogue, by name, "
			"so nothing has to be recalled from elsewhere. A load that does not fit is refused with its reason. "
			"Adding an effect is one undo step; replacing an instrument may not be undone, and its parameter "
			"values go with it.")},
		// gui-1201-session-c-midi-clock-source-menus-t03: the Sync menu's two clock forms. Their registry text names
		// midi.device_list, clock.get_state and control.undo, points at docs/KNOWN-LIMITATIONS.md and says the
		// wire's invalid_args and the audio thread; a musician reads the port, the tempo, the lock and the undo.
		{QStringLiteral("clock.slave_set"), QT_TRANSLATE_NOOP("CommandMetadata",
			"Follow the MIDI clock of another device or program instead of keeping your own time. The tempo is "
			"measured over one quarter note of clock pulses and, with tempo following on, written to the project once "
			"it has left the dead band. With no clock arriving, nothing locks: the tempo and the transport stay "
			"as they are, and the clock status reads not locked. The source port is the input to follow, named as "
			"the Clock Source list in the Edit menu's MIDI Clock submenu names it; clock from any other port is "
			"ignored and counted, and choosing a different source forgets the measurement. An empty source port "
			"follows a clock from wherever it arrives, which is the only choice for an input that cannot say "
			"which port a byte came from. A name too long to hold is refused, not shortened. The drift bound is "
			"how far one pulse may stray from the average and still count as locked. Undo restores these "
			"settings, but not the tempo the follower has already written. Start, Stop, Continue and Song "
			"Position messages are counted and shown in the clock status; the transport does not yet follow "
			"them.")},
		{QStringLiteral("clock.master_set"), QT_TRANSLATE_NOOP("CommandMetadata",
			"Send this project's MIDI clock to another device or program: 24 clock pulses to the quarter note, "
			"with Start, Stop, Continue and a Song Position whenever the transport starts, stops or moves. The "
			"port is the output to send to, named as the device list names it; an empty port keeps the current "
			"one. Turning it on without a MIDI output to send through is refused with its reason, rather than "
			"reporting a success that sends nothing. Undo restores both the on or off setting and the port.")},
		// gui-1201-session-a-layer-rack-zones-t04: the zone list's Edit... form. Its registry text routes through
		// two command ids ('rack.layer_zone_remove then rack.layer_zone_add') and a zone-<n> id, and ends on the
		// ProjectJournal; a musician editing a zone reads the ranges, the place in the list and the undo instead.
		{QStringLiteral("rack.layer_zone_set"), QT_TRANSLATE_NOOP("CommandMetadata",
			"Change a zone of this track's layer rack in place: the key range and the velocity range that decide "
			"which layer plays a note. A field left blank keeps what it had, and the zone keeps its place in the "
			"list, so a note still finds the same zone first. The layer a zone plays on is not changed here: "
			"moving a zone to another layer means dropping it and adding it again. Saved with the track, and Undo "
			"reverses the edit in one step.")},
		// gui-1201-session-a-layer-rack-zones-t04: the Inspector sends' Add Send... form. Its registry text names
		// the submode as a command id (feedback.enable), reports pdc.report's element and its wire flags; a
		// musician adding a send reads where it goes, the pre-fader rule, the loop refusal and the undo.
		{QStringLiteral("mixer.send_to"), QT_TRANSLATE_NOOP("CommandMetadata",
			"Send this channel's signal to another channel at the level you give it: an auxiliary send, separate "
			"from where the channel's own output goes. A send into a bus is taken before the fader unless you say "
			"otherwise, so the bus does not follow the channel's fader. A send that would close a feedback loop is "
			"refused, unless Allow feedback sends is on; when it is accepted, the reply says the loop is running "
			"with its delay compensation suspended, and the interface warns you of the delay. Undo reverses this in "
			"one step.")},
		// gui-1204-session-a-mastering-run-t03: Auto-Master's form. Its registry text is the run's spec - the
		// folder key, the status answer's own keys, the refusal's error kind - which is what the control
		// surface and MCP need, and what a person reading the dialog should not have to know. The same facts,
		// said to the musician who runs it: the work, the folder, what undo takes back, and no wire key.
		{QStringLiteral("mastering.run"), QT_TRANSLATE_NOOP("CommandMetadata",
			"Auto-master the session: render the mix once, then branch every candidate of the engine's own "
			"candidate set off that one render - one wav per candidate into the folder you choose - and "
			"measure each with the BS.1770-4 meter: integrated loudness, the loudest 3 s window, measured "
			"true peak and crest factor, plus the residual against that candidate's named target and its "
			"loudness and true-peak verdicts. The folder is required and must be an absolute path. The "
			"session is not modified: the run renders a copy of it, so nothing in the project changes. The "
			"render starts at once and what comes back is the acknowledgement, not the result - the window "
			"stays usable while the render goes on. The measurements, the files it wrote and how many "
			"renders it cost appear in Project Tools > Mastering Report... when it finishes, and a run that "
			"fails says why there. A second run while one is going is refused rather than queued. Undo "
			"takes the files this run created back out and writes back the revisions the folder already "
			"held, byte for byte (bounded at 64 MiB of pre-existing wav files - beyond that the run is "
			"refused rather than performed with no way back), and the undo step is recorded when the run "
			"finishes, so undo must not be asked to take a run back before then. Names no best candidate: "
			"there is no validated preference scorer, so the choice is yours. Two optional labels, the "
			"genre and the delivery target, record a choice: the accepted genres come from the mastering "
			"candidate list, and the delivery target must be one of the names it lists. Both are kept on "
			"the run and on every candidate row, and they are labels only - they change neither the "
			"candidate set, nor its measurements, nor which candidate is preferred.")},
	};
	return wordings;
}

QString tr(const char* text)
{
	return QCoreApplication::translate("CommandMetadata", text);
}

//! A code span as prose says it: the backticks are gone, and an identifier that is words joined by
//! underscores is said as words. A dotted id or a path is left whole (it names a thing, not two words).
QString codeSpanText(const QString& span)
{
	if (span.contains(QLatin1Char('.')) || span.contains(QLatin1Char('/'))) { return span; }
	return QString(span).replace(QLatin1Char('_'), QLatin1Char(' '));
}

//! @a text with every prose snake_case word said as words ("in_sync" -> "in sync"); a dotted id or a path
//! is not one, so "session.set_slot" and "docs/KNOWN-LIMITATIONS.md" keep their spelling.
QString spacedWords(const QString& text)
{
	static const QRegularExpression snake(QStringLiteral("(?<![\\w./])[a-z][a-z0-9]*(?:_[a-z0-9]+)+(?![\\w/])"));
	QList<QRegularExpressionMatch> found;
	QRegularExpressionMatchIterator it = snake.globalMatch(text);
	while (it.hasNext()) { found.append(it.next()); }
	QString out = text;
	for (int i = found.size() - 1; i >= 0; --i)
	{
		const QRegularExpressionMatch& match = found.at(i);
		out.replace(match.capturedStart(), match.capturedLength(),
			QString(match.captured()).replace(QLatin1Char('_'), QLatin1Char(' ')));
	}
	return out;
}

//! @a text as a musician reads it: Markdown code spans lose their backticks, and their identifiers and any
//! prose snake_case word are said as words. The registry keeps the original for commands_list and MCP.
QString proseText(const QString& text)
{
	QString out;
	int at = 0;
	while (at <= text.size())
	{
		const int open = text.indexOf(QLatin1Char('`'), at);
		if (open < 0) { out += spacedWords(text.mid(at)); break; }
		out += spacedWords(text.mid(at, open - at));
		const int close = text.indexOf(QLatin1Char('`'), open + 1);
		const int end = close < 0 ? text.size() : close;
		out += codeSpanText(text.mid(open + 1, end - open - 1));
		at = end + 1;
	}
	return out;
}

//! A word as prose spells it: its form, else itself lower-cased.
QString wordForm(const QString& word)
{
	const QString lower = word.toLower();
	return wordForms().value(lower, lower);
}

//! "set tempo map" -> "Set Tempo Map": a lower-case word gets a capital; an acronym keeps its own.
QString titleCase(const QStringList& words)
{
	QStringList out;
	for (const QString& word : words)
	{
		for (QString part : wordForm(word).split(QLatin1Char(' ')))
		{
			if (!part.isEmpty() && part == part.toLower()) { part[0] = part.at(0).toUpper(); }
			out.append(part);
		}
	}
	return out.join(QLatin1Char(' '));
}

//! "missing count" -> "Missing count": the first word gets a capital, the rest keep their form.
QString sentenceCase(const QStringList& words)
{
	QStringList out;
	for (const QString& word : words) { out.append(wordForm(word)); }
	QString text = out.join(QLatin1Char(' '));
	if (!text.isEmpty() && text.at(0).isLower()) { text[0] = text.at(0).toUpper(); }
	return text;
}

QStringList wordsOf(const QString& text)
{
	return text.split(QLatin1Char('_'), Qt::SkipEmptyParts);
}

//! A whole number in full (a tick, a size - never "1.23457e+06"), else the shortest text that reads back as the same
//! number: a value typed into a form or taken from a default must not change on its way to the command.
QString numberText(double number)
{
	constexpr double MaxExactWhole = 9007199254740992.0;  // 2^53: every whole number below it is exact in a double
	const bool whole = std::abs(number) < MaxExactWhole && number == std::floor(number);
	if (whole) { return QString::number(static_cast<qint64>(number)); }
	return QString::number(number, 'g', QLocale::FloatingPointShortest);
}

bool isPrimitiveArray(const QJsonArray& array)
{
	for (const QJsonValue& item : array)
	{
		if (item.isArray() || item.isObject()) { return false; }
	}
	return true;
}

//! A key's words without the unit they end in, or the "id" a reference ends in ("track_id" -> track).
QStringList labelWords(const QString& key, QString* unit)
{
	QStringList words = wordsOf(key);
	*unit = words.isEmpty() ? QString() : unitWords().value(words.last().toLower());
	const bool reference = !words.isEmpty() && words.last().toLower() == QStringLiteral("id");
	if (words.size() > 1 && (!unit->isEmpty() || reference)) { words.removeLast(); }
	else if (words.size() == 1) { unit->clear(); }  // "tempo" is the field, its unit beside the editor
	return words;
}

const control::ReversibilityEntry* reversibilityOf(const QString& id)
{
	return control::ReversibilityTable::instance().lookup(id);
}

PathRole declaredRole(const QString& declared)
{
	if (declared == QStringLiteral("output")) { return PathRole::SaveFile; }
	if (declared == QStringLiteral("folder")) { return PathRole::OpenFolder; }
	if (declared == QStringLiteral("output_folder")) { return PathRole::SaveFolder; }
	return PathRole::OpenFile;
}

//! Whether a path argument is one the command WRITES: by its key ("out_dir", "report") or its verb.
bool writesPath(const QString& id, const QString& key)
{
	static const QSet<QString> outputKeys{QStringLiteral("out"), QStringLiteral("output"), QStringLiteral("destination"),
		QStringLiteral("dest"), QStringLiteral("report"), QStringLiteral("export"), QStringLiteral("save")};
	static const QSet<QString> outputVerbs{QStringLiteral("save"), QStringLiteral("export"), QStringLiteral("render"),
		QStringLiteral("bounce"), QStringLiteral("write"), QStringLiteral("stems"), QStringLiteral("backup"),
		QStringLiteral("archive"), QStringLiteral("collect"), QStringLiteral("freeze"), QStringLiteral("consolidate"),
		QStringLiteral("record"), QStringLiteral("extract"), QStringLiteral("generate")};
	for (const QString& word : wordsOf(key)) { if (outputKeys.contains(word.toLower())) { return true; } }
	for (const QString& word : wordsOf(id.section(QLatin1Char('.'), 1))) { if (outputVerbs.contains(word)) { return true; } }
	return false;
}

//! "tempo_map_add" -> add tempo map: a trailing action word goes first (not after a leading verb).
void putActionFirst(QStringList& words)
{
	if (words.size() > 1 && trailingActions().contains(words.last()) && !objectVerbs().contains(words.first()))
	{
		words.prepend(words.takeLast());
	}
}

//! A one-word verb that needs its object named ("remove" of the track group), unless the group IS the verb.
bool isBareVerb(const QStringList& words, const QString& group)
{
	return words.size() == 1 && objectVerbs().contains(words.first()) && words.first() != group;
}

} // namespace

QString commandName(const QString& id)
{
	if (const auto named = nameOverrides().find(id); named != nameOverrides().end()) { return tr(named.value()); }
	const QString group = id.section(QLatin1Char('.'), 0, 0);
	QStringList words = wordsOf(id.section(QLatin1Char('.'), 1));
	if (words.isEmpty()) { return commandCategory(id); }
	if (words == QStringList{QStringLiteral("get"), QStringLiteral("state")})
	{
		return tr("Show %1 State").arg(commandCategory(id));
	}
	putActionFirst(words);
	const bool bare = isBareVerb(words, group);
	if (words.first() == QStringLiteral("get")) { words.first() = QStringLiteral("show"); }
	return bare ? titleCase(words) + QLatin1Char(' ') + commandCategory(id) : titleCase(words);
}

QString commandCategory(const QString& id)
{
	return titleCase(wordsOf(id.section(QLatin1Char('.'), 0, 0)));
}

QString commandDescription(const QString& id)
{
	const ControlCommand* command = ControlRegistry::instance()->command(id);
	return command != nullptr ? command->description : QString();
}

QString commandDescriptionInWords(const QString& id)
{
	const auto wording = descriptionWordings().find(id);
	return proseText(wording != descriptionWordings().end() ? tr(wording.value()) : commandDescription(id));
}

bool commandIsIrreversible(const QString& id)
{
	const control::ReversibilityEntry* entry = reversibilityOf(id);
	return entry != nullptr && entry->cls != control::ReversibilityClass::NotMutating && !entry->reversible;
}

QString commandUndoWarning(const QString& id)
{
	if (!commandIsIrreversible(id)) { return QString(); }
	// A manual-fallback row is partly undoable (plugin.load of an effect is, of an instrument is not), so
	// it is told as "may not", never as the flat "cannot" a verified irreversible command earns.
	return reversibilityOf(id)->cls == control::ReversibilityClass::Irreversible ? tr("This cannot be undone.")
		: tr("Undo may not fully reverse this.");
}

QJsonObject commandProperties(const QString& id)
{
	const ControlCommand* command = ControlRegistry::instance()->command(id);
	return command != nullptr ? command->argsSchema.value(QStringLiteral("properties")).toObject() : QJsonObject();
}

QStringList commandRequired(const QString& id)
{
	QStringList out;
	const ControlCommand* command = ControlRegistry::instance()->command(id);
	if (command == nullptr) { return out; }
	for (const QJsonValue& key : command->argsSchema.value(QStringLiteral("required")).toArray()) { out.append(key.toString()); }
	return out;
}

QString fieldLabel(const QString& key, const QJsonObject& spec)
{
	const QString title = spec.value(QStringLiteral("title")).toString();
	if (!title.isEmpty()) { return title; }
	QString unit;
	const QString label = sentenceCase(labelWords(key, &unit));
	return unit.isEmpty() ? label : QStringLiteral("%1 (%2)").arg(label, unit);
}

QString fieldUnit(const QString& key, const QJsonObject& spec)
{
	const QString declared = spec.value(QStringLiteral("unit")).toString();
	if (!declared.isEmpty()) { return declared; }
	const QString type = schemaType(spec);
	if (!spec.isEmpty() && type != QStringLiteral("integer") && type != QStringLiteral("number")) { return QString(); }
	const QStringList words = wordsOf(key);
	return words.isEmpty() ? QString() : unitWords().value(words.last().toLower());
}

QString fieldRange(const QJsonObject& spec)
{
	const QJsonValue low = spec.value(QStringLiteral("minimum"));
	const QJsonValue high = spec.value(QStringLiteral("maximum"));
	if (low.isDouble() && high.isDouble()) { return tr("%1 to %2").arg(numberText(low.toDouble()), numberText(high.toDouble())); }
	if (low.isDouble()) { return tr("%1 or more").arg(numberText(low.toDouble())); }
	if (high.isDouble()) { return tr("up to %1").arg(numberText(high.toDouble())); }
	return QString();
}

QString fieldHelp(const QString& id, const QString& key, const QJsonObject& spec, bool required)
{
	QStringList parts;
	const QString description = spec.value(QStringLiteral("description")).toString();
	if (!description.isEmpty()) { parts.append(description); }
	const QString range = fieldRange(spec);
	const QString unit = fieldUnit(key, spec);
	if (!range.isEmpty()) { parts.append(tr("Range: %1.").arg(unit.isEmpty() ? range : range + QLatin1Char(' ') + unit)); }
	const QString role = pathRoleText(pathRole(id, key, spec));
	if (!role.isEmpty()) { parts.append(role); }
	const QJsonValue fallback = spec.value(QStringLiteral("default"));
	if (!fallback.isUndefined()) { parts.append(tr("Default: %1.").arg(choiceLabel(fallback))); }
	if (required) { parts.append(tr("Required.")); }
	else { parts.append(tr("Optional: leave it blank and the command uses its own default.")); }
	return parts.join(QLatin1Char(' '));
}

PathRole pathRole(const QString& id, const QString& key, const QJsonObject& spec)
{
	const QString declared = spec.value(QStringLiteral("path")).toString();
	if (!declared.isEmpty()) { return declaredRole(declared); }
	if (!ScriptCommandBridge::isPathArgument(id, key)) { return PathRole::None; }
	static const QSet<QString> folderWords{QStringLiteral("dir"), QStringLiteral("folder"), QStringLiteral("directory"),
		QStringLiteral("root")};
	const QStringList words = wordsOf(key);
	const bool folder = !words.isEmpty() && folderWords.contains(words.last().toLower());
	const bool writes = writesPath(id, key);
	if (folder) { return writes ? PathRole::SaveFolder : PathRole::OpenFolder; }
	return writes ? PathRole::SaveFile : PathRole::OpenFile;
}

QString pathRoleText(PathRole role)
{
	switch (role)
	{
	case PathRole::OpenFile: return tr("Input: an existing file this command reads.");
	case PathRole::SaveFile: return tr("Output: the file this command writes (it is created or replaced).");
	case PathRole::OpenFolder: return tr("Input: an existing folder this command reads.");
	case PathRole::SaveFolder: return tr("Output: the folder this command writes into.");
	case PathRole::None: break;
	}
	return QString();
}

QString choiceLabel(const QJsonValue& value)
{
	if (value.isBool()) { return value.toBool() ? tr("On") : tr("Off"); }
	if (!value.isString()) { return valueText(value); }
	QString text = value.toString();
	text.replace(QLatin1Char('-'), QLatin1Char('_'));
	const QStringList words = wordsOf(text);
	return words.isEmpty() ? value.toString() : sentenceCase(words);
}

QString valueText(const QJsonValue& value)
{
	if (value.isString()) { return value.toString(); }
	if (value.isBool()) { return value.toBool() ? tr("yes") : tr("no"); }
	if (value.isDouble()) { return numberText(value.toDouble()); }
	if (value.isArray() && isPrimitiveArray(value.toArray()))
	{
		QStringList items;
		for (const QJsonValue& item : value.toArray()) { items.append(valueText(item)); }
		return items.join(QStringLiteral(", "));
	}
	if (value.isArray()) { return QString::fromUtf8(QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact)); }
	if (value.isObject()) { return QString::fromUtf8(QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact)); }
	return QString();
}

QString percentText(double percent)
{
	// One decimal place, as the CPU readouts in the diagnostics window say a percentage: a measured load is a
	// float with far more digits than a person reads. A whole percentage keeps the decimal ("1.0", not "1"), so
	// a column of them lines up; and -0.0 is 0.0, so a load that rounds to nothing never reads "-0.0".
	return QString::number(percent == 0.0 ? 0.0 : percent, 'f', 1);
}

namespace
{

//! One result field as a summary line reads it: a nested list or record by its size, a number with its unit.
QString summaryValue(const QString& key, const QJsonValue& value)
{
	constexpr int MaxValueChars = 200;
	if (value.isArray() && !isPrimitiveArray(value.toArray()))
	{
		return QCoreApplication::translate("CommandMetadata", "%n item(s)", nullptr, static_cast<int>(value.toArray().size()));
	}
	if (value.isObject())
	{
		return QCoreApplication::translate("CommandMetadata", "%n value(s)", nullptr, static_cast<int>(value.toObject().size()));
	}
	const QString unit = value.isDouble() ? fieldUnit(key) : QString();
	// A percentage with its unit reads at the precision a person reads it (cluster gui-1201): "0.1 %", not
	// the round-trip digits of the measured float. Every other value keeps valueText's exact reading.
	const QString reading = value.isDouble() && unit == QStringLiteral("%") ? percentText(value.toDouble()) : valueText(value);
	QString text = unit.isEmpty() ? reading : reading + QLatin1Char(' ') + unit;
	if (text.size() > MaxValueChars) { text = text.left(MaxValueChars - 1) + QStringLiteral("…"); }
	return text;
}

//! True for a reply key that is not a line of the person's answer: the nested "summary" object is read
//! first (resultSummary). Auto-Master's `poll` route is for clients; its note tells a person where to
//! find the result instead. Other commands keep their existing summaries.
bool isReplyBookkeeping(const QString& key, const QJsonValue& value)
{
	if (key == QLatin1String("poll") && value.toString() == QLatin1String("mastering.get_state")) { return true; }
	return key == QLatin1String("summary") && value.isObject();
}

} // namespace

QString resultSummary(const QJsonObject& result, int maxLines)
{
	// A comparison of two revisions reads as a comparison, not as "Comparison: 10 value(s)".
	if (isRevisionComparison(result)) { return revisionComparisonText(result, maxLines); }
	QStringList lines;
	bool truncated = false;
	const auto add = [&](const QString& key, const QJsonValue& value) {
		if (lines.size() >= maxLines) { truncated = true; return; }
		lines.append(QStringLiteral("%1: %2").arg(fieldLabel(key), summaryValue(key, value)));
	};
	// A nested "summary" object IS the answer in brief (the accessibility audit's per-check counts): read its
	// entries first, as lines of their own. The notice is capped, and the audit's bookkeeping fields would
	// otherwise push the five counts past the cap and show "Summary: 5 value(s)" instead.
	const QJsonValue summary = result.value(QStringLiteral("summary"));
	if (summary.isObject())
	{
		const QJsonObject counts = summary.toObject();
		for (auto it = counts.begin(); it != counts.end(); ++it) { add(it.key(), it.value()); }
	}
	for (auto it = result.begin(); it != result.end(); ++it)
	{
		if (isReplyBookkeeping(it.key(), it.value())) { continue; }
		add(it.key(), it.value());
	}
	if (truncated) { lines.append(QStringLiteral("…")); }
	return lines.isEmpty() ? tr("Done.") : lines.join(QLatin1Char('\n'));
}

bool confirmAction(QWidget* parent, const QString& label, const QString& target, const QString& caution)
{
	// An agent instance asks no modal question even on a visible display (A13);
	// the registry's headless flag is only about the display.
	if (ControlRegistry::instance()->isHeadless() || isAgentInstance() || getGUI() == nullptr) { return true; }
	const QString what = target.isEmpty() ? label : tr("%1 \"%2\"").arg(label, target);
	const QString question = caution.isEmpty() ? tr("%1 - are you sure?").arg(what)
		: tr("%1 - %2 Are you sure?").arg(what, caution);
	return QMessageBox::question(parent, label, question) == QMessageBox::Yes;
}

} // namespace lmms::gui
