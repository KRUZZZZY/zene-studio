/*
 * ControlCommandsTransportLoop.cpp - transport.loop_get / transport.loop_set: the arrangement
 *                                    loop on the control surface (Q050-521, Rune E5).
 *
 * The engine half is the song timeline's loop (include/Timeline.h: loopBegin/loopEnd/
 * loopEnabled, setLoopPoints/setLoopEnabled) - the loop the Song Editor's ruler draws and the
 * transport plays round. Nothing on the surface read or wrote it, so a front end could not show
 * the loop a project was saved with nor set one (found by the Rune engine link). The shape is the
 * punch region's (ControlCommandsPunch.cpp): the SONG timeline, a Timeline checkpoint before the
 * write, the recorded inverse the command itself with the previous values.
 *
 * Why the checkpoint is a true inverse: Timeline::saveSettings writes lp0pos/lp1pos/lpstate
 * UNCONDITIONALLY and Timeline::loadSettings reads them unconditionally, so restoring a checkpoint
 * taken before the first loop edit puts the default loop back exactly. The loop is saved with the
 * project in the application and, since Q050-517, in serve mode (`zene --engine`).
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
 */

#include <algorithm>

#include <QJsonObject>
#include <QString>

#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ControlRegistryGroups.h"
#include "ControlRuneLinkRules.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "Song.h"
#include "Timeline.h"

namespace lmms
{

using namespace control;

namespace
{

const QString ClauseLoop = QStringLiteral("ProjectJournal (Timeline checkpoint: Timeline::saveSettings "
	"writes lp0pos/lp1pos/lpstate unconditionally and loadSettings reads them back, so restoring the "
	"checkpoint puts the previous loop back; the recorded inverse is transport.loop_set with it)");

//! The loop the song plays round: the SONG timeline, never the no-argument accessor, which in a
//! fresh instance addresses PlayMode::None's timeline (the punch commands' reason, word for word).
Timeline& songTimeline()
{
	return Engine::getSong()->getTimeline(Song::PlayMode::Song);
}

QJsonObject loopState(const Timeline& timeline)
{
	return QJsonObject{{QStringLiteral("enabled"), timeline.loopEnabled()},
		{QStringLiteral("start_ticks"), static_cast<qint64>(timeline.loopBegin().getTicks())},
		{QStringLiteral("end_ticks"), static_cast<qint64>(timeline.loopEnd().getTicks())}};
}

//! A tick argument, or \p fallback when it is absent. Clamped one tick past either end of the
//! timeline first: casting an out-of-range double to an integer is undefined, and a clamped value
//! is refused below exactly as the original would have been.
qint64 tickArgument(const QJsonObject& args, const QString& key, qint64 fallback)
{
	if (!args.contains(key)) { return fallback; }
	return static_cast<qint64>(std::clamp(args.value(key).toDouble(), -1.0, MaxSongLength + 1.0));
}

//! Empty when the arguments can be applied, otherwise the refusal's message.
QString loopArgumentsProblem(const QJsonObject& args, qint64 start, qint64 end)
{
	static const QStringList keys{QStringLiteral("enabled"), QStringLiteral("start_ticks"), QStringLiteral("end_ticks")};
	const bool any = std::any_of(keys.begin(), keys.end(), [&args](const QString& key) { return args.contains(key); });
	if (!any) { return QStringLiteral("give at least one of 'enabled', 'start_ticks' or 'end_ticks'"); }
	return runelink::loopRangeProblem(start, end, MaxSongLength);
}

ControlResult loopSet(const QJsonObject& args)
{
	Timeline& timeline = songTimeline();
	const QJsonObject before = loopState(timeline);
	const qint64 start = tickArgument(args, QStringLiteral("start_ticks"), timeline.loopBegin().getTicks());
	const qint64 end = tickArgument(args, QStringLiteral("end_ticks"), timeline.loopEnd().getTicks());
	const QString problem = loopArgumentsProblem(args, start, end);
	if (!problem.isEmpty()) { return ControlResult::failure(ControlErrorKind::InvalidArgs, problem); }
	const bool enabled = args.value(QStringLiteral("enabled")).toBool(timeline.loopEnabled());

	// SPEC A16: the checkpoint precedes the write and every refusal precedes the checkpoint, so a
	// refused call writes nothing and one control.undo restores the loop as it was.
	timeline.addJournalCheckPoint();
	timeline.setLoopPoints(TimePos(static_cast<tick_t>(start)), TimePos(static_cast<tick_t>(end)));
	timeline.setLoopEnabled(enabled);
	Engine::getSong()->setModified();

	QJsonObject result = loopState(timeline);
	result.insert(QStringLiteral("__transaction"),
		transactionPayload(before, QStringLiteral("transport.loop_set"), before, true, ClauseLoop));
	return ControlResult::success(result);
}

QJsonObject loopResultSchema()
{
	return objectSchema({
		{QStringLiteral("enabled"), booleanProperty()},
		{QStringLiteral("start_ticks"), integerProperty()},
		{QStringLiteral("end_ticks"), integerProperty()},
	});
}

void registerLoopGet(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("transport.loop_get");
	cmd.group = QStringLiteral("transport");
	cmd.verb = QStringLiteral("loop_get");
	cmd.description = QStringLiteral("The arrangement loop - the song timeline's loop points and whether "
		"looping is on: `start_ticks`, `end_ticks` (the loop is [start, end)) and `enabled`. The loop the "
		"Song Editor's ruler draws and the transport plays round; saved with the project. Writes nothing.");
	cmd.argsSchema = objectSchema({});
	cmd.resultSchema = loopResultSchema();
	cmd.mutating = false;
	cmd.handler = [](const QJsonObject&) { return ControlResult::success(loopState(songTimeline())); };
	registry.registerCommand(cmd);
}

void registerLoopSet(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("transport.loop_set");
	cmd.group = QStringLiteral("transport");
	cmd.verb = QStringLiteral("loop_set");
	cmd.description = QStringLiteral("Set the arrangement loop: any of `start_ticks`, `end_ticks` and "
		"`enabled` (what is left out keeps its value). The range is validated before anything is written: "
		"`end_ticks` <= `start_ticks`, a negative start or an end past the timeline is refused invalid_args, "
		"never swapped. Saved with the project (lp0pos/lp1pos/lpstate on the <timeline> element), in the "
		"application and in serve mode. One control.undo restores the previous loop (Timeline checkpoint).");
	cmd.argsSchema = objectSchema({
		{QStringLiteral("enabled"), booleanProperty()},
		{QStringLiteral("start_ticks"), integerProperty(0, MaxSongLength)},
		{QStringLiteral("end_ticks"), integerProperty(1, MaxSongLength)},
	});
	cmd.resultSchema = loopResultSchema();
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) { return loopSet(args); };
	registry.registerCommand(cmd);
}

} // namespace

void registerTransportLoopCommands(ControlRegistry& registry)
{
	registerLoopGet(registry);
	registerLoopSet(registry);
}

} // namespace lmms
