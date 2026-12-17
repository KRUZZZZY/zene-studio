/*
 * ControlCommandsRecordTools.cpp - metronome options, punch at the playhead, remaining record time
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
/*! 0.5.0 L03 (W3), recording's working tools:
 *  - transport.metronome_options (WF-081): the click's level, accent, sound, and clicking only while
 *    recording (MetronomeOptions.h);
 *  - transport.punch_here (WF-079): punch in or out at the play position, one action while a pass
 *    runs - through transport.punch_set / punch_clear, so the region and its undo are theirs;
 *  - record.remaining (WF-085): how long the free disk space lasts at the rate the armed routes write. */

#include <atomic>
#include <cmath>

#include <QFileInfo>
#include <QJsonObject>
#include <QMap>
#include <QStorageInfo>

#include "AudioEngine.h"
#include "ConfigManager.h"
#include "ControlCommandDef.h"
#include "ControlRecordingSupport.h"
#include "ControlRegistry.h"
#include "ControlRegistryGroups.h"
#include "ControlReversibility.h"
#include "ControlVocabulary.h"
#include "DeprecationHelper.h"
#include "Engine.h"
#include "MetronomeOptions.h"
#include "MultiTrackRecorder.h"
#include "ControlMixerSupport.h"
#include "Mixer.h"
#include "RecorderTaps.h"
#include "Song.h"
#include "TrackRecorder.h"

namespace lmms
{

using namespace control;

namespace
{

// TEST SEAM (cluster new-p17-26-port): while set, groupByVolume() measures every
// volume as if it were unready: isValid() true but bytesAvailable() -1 - the
// state Qt reports for a volume that is mounted but not ready (no disc inserted).
// A production path never sets it.
std::atomic<bool> g_volumeUnreadyForTest{false};

ControlResult invoke(const QString& id, const QJsonObject& args) { return ControlRegistry::instance()->invoke(id, args); }

//! Run command @a id's own handler inside this command - its undo step is this command's one step, and
//! its transaction is what this command reports (a nested invoke() would record a second one).
ControlResult handlerOf(const QString& id, const QJsonObject& args)
{
	const ControlCommand* command = ControlRegistry::instance()->command(id);
	return command != nullptr ? command->handler(args) : ControlResult::failure(ControlErrorKind::NotFound, id);
}

ControlResult metronomeOptions(const QJsonObject& args)
{
	const metronomeoptions::Options before = metronomeoptions::options();
	metronomeoptions::Options next = before;
	const double requestedLevel = args.value(QStringLiteral("level")).toDouble(before.level);
	// NaN is neither < 0 nor > 2, so the range alone let it through and the command stored a level the
	// caller never asked for (setOptions bounds NaN to 1) and recorded an undo step for it. A level is a
	// real number in 0..2: anything else is refused, with nothing written.
	if (!std::isfinite(requestedLevel) || requestedLevel < 0.0 || requestedLevel > 2.0)
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("'level' is 0..2"));
	}
	next.level = static_cast<float>(requestedLevel);
	next.accent = args.value(QStringLiteral("accent")).toBool(before.accent);
	next.recordOnly = args.value(QStringLiteral("record_only")).toBool(before.recordOnly);
	if (args.contains(QStringLiteral("sound"))) { next.sound = static_cast<int>(metronomeoptions::soundNames().indexOf(args.value(QStringLiteral("sound")).toString())); }
	const bool changed = next.level != before.level || next.accent != before.accent || next.recordOnly != before.recordOnly || next.sound != before.sound;
	if (changed)
	{
		metronomeoptions::setOptions(next);
		addUndoStep([before]() { metronomeoptions::setOptions(before); }, [next]() { metronomeoptions::setOptions(next); });
	}
	return ControlResult::success(metronomeoptions::toJson(metronomeoptions::options()));
}

ControlResult punchHere(const QJsonObject& args)
{
	// 'edge' says which end of the pass this is, so a call without one is not an
	// "in" by default: it would silently arm a punch region at the play position.
	const QString edge = args.value(QStringLiteral("edge")).toString();
	if (edge != QLatin1String("in") && edge != QLatin1String("out"))
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("'edge' is 'in' or 'out'"));
	}
	const tick_t here = Engine::getSong()->getPlayPos().getTicks();
	const QJsonObject state = invoke(QStringLiteral("transport.punch_get_state"), {}).result;
	if (edge == QLatin1String("out"))
	{
		// Out: the region ends here; with no region armed there is nothing to close.
		if (!state.value(QStringLiteral("punch_armed")).toBool()) { return ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("no punch region is armed")); }
		const qint64 begin = jsonInteger(state.value(QStringLiteral("punch_begin")));
		if (here <= begin) { return handlerOf(QStringLiteral("transport.punch_clear"), {}); }
		return handlerOf(QStringLiteral("transport.punch_set"), {{QStringLiteral("start"), static_cast<double>(begin)},
			{QStringLiteral("end"), static_cast<double>(here)}, {QStringLiteral("enabled"), true}});
	}
	// In: from here to the end of the song (punched out later, or at the song's end), clamped to
	// the timeline. Each operand is clamped in 64-bit arithmetic before they are combined: a clip
	// that ends near the top of tick_t gives the song a length in bars whose multiplication by a
	// bar overflows int, and 'here + 1' overflows tick_t at its last tick. One tick past the play
	// position is the command's own limit - punch_set clamps 'end' to MaxSongLength + 1 and
	// refuses a region past the timeline - so a play head there still refuses, not wraps.
	const qint64 songEnd = static_cast<qint64>(Engine::getSong()->length()) * TimePos::ticksPerBar()
		+ TimePos::ticksPerBar();
	const qint64 lastEnd = static_cast<qint64>(MaxSongLength) + 1;
	const tick_t end = static_cast<tick_t>(std::max(std::min(static_cast<qint64>(here) + 1, lastEnd),
		std::min(static_cast<qint64>(MaxSongLength), songEnd)));  // review W3-batchA A4
	return handlerOf(QStringLiteral("transport.punch_set"), {{QStringLiteral("start"), static_cast<double>(here)},
		{QStringLiteral("end"), static_cast<double>(end)}, {QStringLiteral("enabled"), true}});
}

//! Where the armed routes write their takes, counted per directory: an armed route
//! writes to the file name it was armed with (record.arm_track 'file', which may sit
//! on another volume), and a route with no path yet writes beside the recovery file.
//! Routes on one filesystem share its free space, whether or not they write into one
//! directory - groupByVolume pools the directories by filesystem.
QMap<QString, int> armedTakePlaces(const MultiTrackRecorder& recorder, const QString& recoveryDir)
{
	QMap<QString, int> places;
	for (int i = 0; i < recorder.trackCount(); ++i)
	{
		const TrackRecorder& route = recorder.track(i);
		if (!route.isArmed()) { continue; }
		const QString path = QString::fromStdString(route.filePath());
		places[path.isEmpty() ? recoveryDir : QFileInfo(path).absolutePath()] += 1;
	}
	return places;
}

//! One filesystem's armed routes: the first directory they write into, the free bytes it has, and how
//! many routes write into it.
struct ArmedVolume
{
	QString dir;
	qint64 freeBytes = 0;
	int routes = 0;
};

//! Groups the armed places by the filesystem they sit on. The free space belongs to the FILESYSTEM,
//! not to each directory: two armed directories on one filesystem draw on the same pool, so their
//! routes are summed per filesystem. The filesystem is told apart by the identity its platform gives
//! it (filesystemIdentityKey()): POSIX by the device the kernel mounts it from (st_dev), which pools
//! every path of one filesystem - a directory, a link to it, a second mount of it - and keeps
//! independent filesystems apart even when they report the same device name (two tmpfs mounts both
//! answer 'tmpfs'); Windows by the volume's GUID, which one volume keeps under every path it is
//! mounted at. False, with @a unmeasured set, when a place's filesystem cannot be measured.
bool groupByVolume(const QMap<QString, int>& places, QMap<QString, ArmedVolume>* volumes, QString* unmeasured)
{
	for (auto it = places.cbegin(); it != places.cend(); ++it)
	{
		const QStorageInfo storage(it.key());
		// TEST SEAM: an unready volume answers bytesAvailable() -1 (see g_volumeUnreadyForTest).
		const qint64 availableBytes = g_volumeUnreadyForTest.load() ? -1 : storage.bytesAvailable();
		// An unready volume (mounted, no disc) is valid but reports no bytes: bytesAvailable()
		// is -1 there, and feeding it into the budget reported a negative remaining time.
		if (!storage.isValid() || !storage.isReady() || availableBytes < 0)
		{
			*unmeasured = it.key();
			return false;
		}
		const QString volume = filesystemIdentityKey(it.key(), platformVolumeNaming(),
			QString::fromUtf8(storage.device()), storage.rootPath());
		ArmedVolume& entry = (*volumes)[volume];
		if (entry.routes == 0)
		{
			entry.dir = it.key();
			entry.freeBytes = availableBytes;
		}
		entry.routes += it.value();
	}
	return true;
}

ControlResult remaining(const QJsonObject&)
{
	const QString recoveryDir = QFileInfo(ConfigManager::inst()->recoveryFile()).absolutePath();
	const MultiTrackRecorder& recorder = Engine::audioEngine()->recorder();
	int armed = 0;
	for (int i = 0; i < recorder.trackCount(); ++i) { armed += recorder.track(i).isArmed() ? 1 : 0; }
	const double bytesPerRoute = static_cast<double>(Engine::audioEngine()->outputSampleRate()) * 3.0;  // 24-bit mono a route
	QMap<QString, int> places = armedTakePlaces(recorder, recoveryDir);
	if (places.isEmpty()) { places[recoveryDir] = 1; }
	// A place whose volume cannot be measured is refused rather than dropped from the answer.
	QMap<QString, ArmedVolume> volumes;
	QString unmeasured;
	if (!groupByVolume(places, &volumes, &unmeasured))
	{
		return ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("cannot measure the volume holding '%1'").arg(unmeasured));
	}
	// The pass runs on until the volume with the least room left for its routes runs out.
	QString dir;
	qint64 free = 0;
	double seconds = 0.0;
	bool seen = false;
	for (auto it = volumes.cbegin(); it != volumes.cend(); ++it)
	{
		const double here = static_cast<double>(it->freeBytes) / (bytesPerRoute * std::max(1, it->routes));
		if (!seen || here < seconds)
		{
			seen = true;
			seconds = here;
			free = it->freeBytes;
			dir = it->dir;
		}
	}
	return ControlResult::success({{QStringLiteral("seconds"), seconds}, {QStringLiteral("armed_routes"), armed},
		{QStringLiteral("free_bytes"), static_cast<double>(free)}, {QStringLiteral("directory"), dir}});
}

const QStringList& sourceNames() { static const QStringList names{QStringLiteral("input"), QStringLiteral("master"), QStringLiteral("channel")}; return names; }
const QStringList& tapNames() { static const QStringList names{QStringLiteral("post_fader"), QStringLiteral("pre_fx"), QStringLiteral("pre_fader")}; return names; }

QJsonObject tapJson(int route, const recordertaps::Tap& tap)
{
	QJsonObject out{{QStringLiteral("route"), route}, {QStringLiteral("source"), sourceNames().value(static_cast<int>(tap.source))},
		{QStringLiteral("side"), tap.side == 0 ? QStringLiteral("left") : QStringLiteral("right")}};
	if (tap.source == recordertaps::Source::Channel)
	{
		MixerChannel* channel = nullptr;
		for (int i = 0; i < Engine::mixer()->numChannels() && channel == nullptr; ++i)
		{
			if (Engine::mixer()->mixerChannel(i)->id() == tap.channelId) { channel = Engine::mixer()->mixerChannel(i); }
		}
		out.insert(QStringLiteral("channel"), channel != nullptr ? channelIdOf(channel) : QString());
		out.insert(QStringLiteral("tap"), tapNames().value(tap.point));
	}
	return out;
}

//! Whether @a first and @a second describe the same tap.
bool sameTap(const recordertaps::Tap& first, const recordertaps::Tap& second)
{
	return first.source == second.source && first.channelId == second.channelId
		&& first.point == second.point && first.side == second.side;
}

//! Applies the fields @a args carries to @a tap (a call without 'source'): 'side' to any tap,
//! 'channel' and 'tap' only while it takes a channel - the other sources have neither. False,
//! with @a error set and @a tap unchanged, when a field does not fit the tap or the channel does
//! not exist.
bool adjustTap(const QJsonObject& args, recordertaps::Tap* tap, ControlResult* error)
{
	recordertaps::Tap next = *tap;
	const bool wantsChannel = args.contains(QStringLiteral("channel"));
	const bool wantsPoint = args.contains(QStringLiteral("tap"));
	if ((wantsChannel || wantsPoint) && next.source != recordertaps::Source::Channel)
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'channel' and 'tap' are for a channel tap: set 'source' to 'channel'"));
		return false;
	}
	if (args.contains(QStringLiteral("side")))
	{
		next.side = args.value(QStringLiteral("side")).toString() == QLatin1String("right") ? 1 : 0;
	}
	if (wantsPoint)
	{
		next.point = std::max(0, static_cast<int>(tapNames().indexOf(args.value(QStringLiteral("tap")).toString())));
	}
	if (wantsChannel)
	{
		MixerChannel* channel = resolveMixerChannel(args.value(QStringLiteral("channel")).toString(), error);
		if (channel == nullptr) { return false; }
		next.channelId = channel->id();
	}
	*tap = next;
	return true;
}

ControlResult routeSource(const QJsonObject& args)
{
	const int route = args.value(QStringLiteral("route")).toInt(-1);
	if (route < 0 || route >= Engine::audioEngine()->recorder().trackCount())
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("'route' is a record route (record.get_state lists them)"));
	}
	const recordertaps::Tap before = recordertaps::get(route);
	if (!args.contains(QStringLiteral("source")))
	{
		// No source: a report, or the fields the current tap can take changed in place. The tap is
		// kept whole, so the source, channel and side not named stay as they are.
		recordertaps::Tap tap = before;
		ControlResult error;
		if (!adjustTap(args, &tap, &error)) { return error; }
		if (!sameTap(tap, before))
		{
			recordertaps::set(route, tap);
			addUndoStep([route, before]() { recordertaps::set(route, before); }, [route, tap]() { recordertaps::set(route, tap); });
		}
		return ControlResult::success(tapJson(route, tap));
	}
	recordertaps::Tap tap;
	tap.source = static_cast<recordertaps::Source>(std::max(0, static_cast<int>(sourceNames().indexOf(args.value(QStringLiteral("source")).toString()))));
	tap.side = args.value(QStringLiteral("side")).toString() == QLatin1String("right") ? 1 : 0;
	tap.point = std::max(0, static_cast<int>(tapNames().indexOf(args.value(QStringLiteral("tap")).toString(QStringLiteral("post_fader")))));
	if (tap.source == recordertaps::Source::Channel)
	{
		ControlResult error;
		MixerChannel* channel = resolveMixerChannel(args.value(QStringLiteral("channel")).toString(), &error);
		if (channel == nullptr) { return error; }
		tap.channelId = channel->id();
	}
	recordertaps::set(route, tap);
	addUndoStep([route, before]() { recordertaps::set(route, before); }, [route, tap]() { recordertaps::set(route, tap); });
	return ControlResult::success(tapJson(route, tap));
}

void add(ControlRegistry& registry, const char* id, const QString& description, const QJsonObject& args, bool mutating,
	ControlResult (*handler)(const QJsonObject&))
{
	control::defineCommandWithSchema(registry, QLatin1String(id), description, objectSchema(args), mutating, handler);
}

} // namespace

namespace control
{

void setRecordVolumeUnreadyForTest(bool unready) { g_volumeUnreadyForTest.store(unready); }

} // namespace control

void registerRecordToolCommands(ControlRegistry& registry)
{
	metronomeoptions::options();  // read the stored options on this thread, before any click
	add(registry, "transport.metronome_options", QStringLiteral("How the metronome clicks: 'level' (0..2), 'accent' (the bar's first "
		"beat accented), 'sound' (classic, rim, clave or stick) and 'record_only' (click only while recording; a count-in "
		"clicks either way). transport.set_metronome switches it on. Preferences, kept in the config file. With no arguments "
		"it reports them. One undo step."),
		{{QStringLiteral("level"), numberProperty()}, {QStringLiteral("accent"), booleanProperty()},
			{QStringLiteral("sound"), enumProperty(metronomeoptions::soundNames())}, {QStringLiteral("record_only"), booleanProperty()}},
		true, metronomeOptions);
	add(registry, "transport.punch_here", QStringLiteral("Punch at the play position, one action while a pass runs: 'edge' in starts "
		"the punch region here (to the song's end), out ends it here. Through transport.punch_set, so it is that command's undo "
		"step."), {{QStringLiteral("edge"), enumProperty({QStringLiteral("in"), QStringLiteral("out")})}}, true, punchHere);
	add(registry, "record.route_source", QStringLiteral("Where record route 'route' takes its audio from: 'source' input (the "
		"engine's input, its input channel - the default), master (the mix, resampling) or channel (mixer channel 'channel' at "
		"'tap' pre_fx, pre_fader or post_fader); 'side' left or right (a route records one channel). Interface state, not saved "
		"with the project. With only 'route' it reports it. One undo step."),
		{{QStringLiteral("route"), integerProperty(0, 1024)}, {QStringLiteral("source"), enumProperty(sourceNames())},
			{QStringLiteral("channel"), stringProperty()}, {QStringLiteral("tap"), enumProperty(tapNames())},
			{QStringLiteral("side"), enumProperty({QStringLiteral("left"), QStringLiteral("right")})}}, true, routeSource);
	add(registry, "record.remaining", QStringLiteral("How long recording can go on: the free space where takes are written, at the "
		"rate the armed routes write (24-bit, one channel a route; one route when none is armed), in seconds."), {}, false, remaining);
}

} // namespace lmms
