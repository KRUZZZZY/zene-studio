/*
 * ScriptCommandBridgeTest.cpp - zene.command() reaches the registry and keeps the sandbox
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

/*! The scripting spine (include/ScriptCommandBridge.h): a Lua script calls any registered command
 *  through zene.command and gets the reply as a table; zene.commands lists the registry; the
 *  sandbox holds - a refused command and a path outside the project directory come back as
 *  nil, message, "refused", and nothing runs. */

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QJsonObject>
#include <QTemporaryDir>

#include <utility>

extern "C"
{
#include <lua.h>
#include <lauxlib.h>
}

#include "ControlRegistry.h"
#include "Engine.h"
#include "ScriptCommandBridge.h"
#include "ScriptEngine.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;

namespace
{

QStringList run(const QString& source)
{
	ScriptEngine* engine = ScriptEngine::instance();
	engine->takeLogMessages();
	QString error;
	const auto result = engine->runString(source, &error, QStringLiteral("=(bridge test)"));
	if (result != ScriptEngine::RunResult::Ok) { return {QStringLiteral("ERROR: ") + error}; }
	return engine->takeLogMessages();
}

bool hasTrackNamed(const QString& name)
{
	for (const Track* track : Engine::getSong()->tracks())
	{
		if (track->name() == name) { return true; }
	}
	return false;
}

//! Field @a key of the table at the top of @a L, as (value, whether Lua holds it as an integer).
std::pair<qint64, bool> tableInteger(lua_State* L, const char* key)
{
	lua_getfield(L, -1, key);
	const bool isInteger = lua_isinteger(L, -1) != 0;
	const auto value = static_cast<qint64>(lua_tointeger(L, -1));
	lua_pop(L, 1);
	return {value, isInteger};
}

//! Whether field @a key of the table at the top of @a L is a Lua float rather than an integer.
bool tableFieldIsFloat(lua_State* L, const char* key)
{
	lua_getfield(L, -1, key);
	const bool isFloat = lua_isnumber(L, -1) != 0 && lua_isinteger(L, -1) == 0;
	lua_pop(L, 1);
	return isFloat;
}

} // namespace

class ScriptCommandBridgeTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
		QVERIFY(m_projectDir.isValid());
		ScriptEngine::instance()->setProjectDir(m_projectDir.path());
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void commandsListsTheWholeRegistry()
	{
		const QStringList out = run(QStringLiteral(
			"local ids = zene.commands()\n"
			"local found = false\n"
			"for _, id in ipairs(ids) do if id == 'track.add' then found = true end end\n"
			"print(#ids .. ' ' .. tostring(found))\n"));
		QCOMPARE(out, QStringList{QStringLiteral("%1 true").arg(ControlRegistry::instance()->commandIds().size())});
	}

	void aCommandRunsThroughTheRegistryAndAnswersATable()
	{
		const QStringList out = run(QStringLiteral(
			"local reply, err = zene.command('track.add', {type = 'instrument', name = 'From Lua'})\n"
			"print(tostring(err == nil) .. ' ' .. string.sub(reply.track, 1, 4))\n"
			"local list = zene.command('track.list')\n"
			"print(tostring(#list.tracks > 0) .. ' ' .. type(list.tracks[1].id))\n"));
		QCOMPARE(out, (QStringList{QStringLiteral("true trk-"), QStringLiteral("true string")}));
		QVERIFY(hasTrackNamed(QStringLiteral("From Lua")));
	}

	void largeIntegerRepliesKeepTheirExactValue()
	{
		// BUG 8 (cluster new-p15-183): the reply conversion read every QJsonValue through
		// toDouble(), which rounds a QJsonValue that holds an exact integer above 2^53 (Qt 6 keeps
		// those bits); pushNumber()'s whole-number test then cannot recover them. This is the shape
		// zene.command() pushes for a reply - the same pushJsonObject() ControllerScript uses.
		lua_State* L = luaL_newstate();
		QVERIFY(L != nullptr);
		constexpr qint64 AboveTwoTo53 = 9007199254740993LL;	// 2^53 + 1, not a double
		ScriptCommandBridge::pushJsonObject(L, QJsonObject{
			{QStringLiteral("above"), QJsonValue(AboveTwoTo53)},
			{QStringLiteral("below"), QJsonValue(-AboveTwoTo53)},
			{QStringLiteral("whole"), QJsonValue(static_cast<qint64>(42))},
			{QStringLiteral("fraction"), QJsonValue(0.5)},
			{QStringLiteral("huge"), QJsonValue(1e300)}});
		const auto above = tableInteger(L, "above");
		const auto below = tableInteger(L, "below");
		const auto whole = tableInteger(L, "whole");
		const bool fractionIsFloat = tableFieldIsFloat(L, "fraction");
		const bool hugeIsFloat = tableFieldIsFloat(L, "huge");
		lua_close(L);

		QVERIFY(whole.second);
		QCOMPARE(whole.first, static_cast<qint64>(42));
		QVERIFY(fractionIsFloat);
		QVERIFY(hugeIsFloat);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
		// Qt 6 stores QJsonValue(qint64) with full precision (qjsonvalue.html, QJsonValue(qint64):
		// "retains its full precision, as long as it is retrieved with toInteger()"); Qt 5.15's
		// constructor documents the loss above 2^53 at construction time, before the bridge sees it.
		QVERIFY(above.second);
		QCOMPARE(above.first, AboveTwoTo53);
		QVERIFY(below.second);
		QCOMPARE(below.first, -AboveTwoTo53);
#else
		Q_UNUSED(above);
		Q_UNUSED(below);
#endif
	}

	void aFullCommandQueueReturnsATypedRefusal()
	{
		ScriptEngine* engine = ScriptEngine::instance();
		engine->processCommands();
		ScriptCommand filler;
		filler.type = ScriptCommand::Type::AddCheckPoint;
		const quint64 droppedBefore = engine->droppedCommandCount();
		const int attempts = 4 * static_cast<int>(ScriptCommandQueueCapacity);
		for (int i = 0; i < attempts; ++i) { engine->enqueue(filler); }
		QVERIFY(engine->droppedCommandCount() > droppedBefore);
		QVERIFY(engine->pendingCommandCount() > 0);

		const QStringList out = run(QStringLiteral(
			"local reply, err, kind = zene.command('track.list')\n"
			"print(type(reply) .. ' ' .. tostring(kind))\n"));
		engine->processCommands();
		QCOMPARE(out, QStringList{QStringLiteral("nil refused")});
	}

	void stringsWithEmbeddedNullBytesKeepTheirLengthAcrossCommands()
	{
		const QString seededName = QString::fromUtf8("A\0B", 3);
		const ControlResult seeded = ControlRegistry::instance()->invoke(QStringLiteral("track.add"),
			{{QStringLiteral("type"), QStringLiteral("instrument")}, {QStringLiteral("name"), seededName}});
		QVERIFY2(seeded.ok, qPrintable(seeded.errorMessage));

		const QStringList out = run(QStringLiteral(
			"local added, err = zene.command('track.add', {type = 'instrument', name = 'C\\0D'})\n"
			"local fromLua = zene.command('track.get_state', {track = added.track})\n"
			"local fromJson = zene.command('track.get_state', {track = '%1'})\n"
			"print(tostring(err == nil) .. ' ' .. #fromLua.name .. ' ' .. (string.byte(fromLua.name, 2) or -1))\n"
			"print(#fromJson.name .. ' ' .. (string.byte(fromJson.name, 2) or -1))\n").arg(seeded.result.value(QStringLiteral("track")).toString()));
		QCOMPARE(out, (QStringList{QStringLiteral("true 3 0"), QStringLiteral("3 0")}));
	}

	void aNonTableArgumentIsRejectedTyped()
	{
		// A scalar second argument used to be silently swapped for {}, so the registry
		// validated (and ran) defaults the caller never asked for (review L17 #17).
		const QStringList out = run(QStringLiteral(
			"local reply, err, kind = zene.command('track.list', 'oops')\n"
			"print(tostring(reply) .. ' ' .. kind)\n"
			"local reply2, err2, kind2 = zene.command('track.list', 42)\n"
			"print(tostring(reply2) .. ' ' .. kind2)\n"
			"local reply3, err3 = zene.command('track.list', nil)\n"
			"print(tostring(reply3 ~= nil) .. ' ' .. tostring(err3 == nil))\n"));
		QCOMPARE(out, (QStringList{QStringLiteral("nil invalid_args"), QStringLiteral("nil invalid_args"),
			QStringLiteral("true true")}));
	}

	/*! BUG 15 (cluster 5343): a table nested past the conversion's limit, or one that refers to
	 *  itself, used to be cut off and the cut-off data handed to the registry as JSON null - the
	 *  comment above MaxDepth promised a refusal that never happened. A command whose schema
	 *  checks nothing (`events.get_state` has no args schema) then RAN on arguments the script
	 *  never passed. The conversion reports the failure now, and the call is refused. */
	void anOverDeepArgumentIsRefusedNotConvertedToNull()
	{
		const QStringList out = run(QStringLiteral(
			"local function nest(depth)\n"
			"  local value = {leaf = 1}\n"
			"  for i = 2, depth do value = {inner = value} end\n"
			"  return value\n"
			"end\n"
			"local reply, err, kind = zene.command('events.get_state', {deep = nest(40)})\n"
			"print(type(reply) .. ' ' .. tostring(kind) .. ' '\n"
			"  .. tostring(err ~= nil and err:find('deeper than 16', 1, true) ~= nil))\n"));
		QCOMPARE(out, QStringList{QStringLiteral("nil invalid_args true")});
	}

	void aSelfReferencingArgumentIsRefusedNotConvertedToNull()
	{
		// The cycle the limit exists for: conversion stops at the limit instead of recursing
		// forever, and the call is refused like any other over-deep argument.
		const QStringList out = run(QStringLiteral(
			"local loop = {}\n"
			"loop.self = loop\n"
			"local reply, err, kind = zene.command('events.get_state', {deep = loop})\n"
			"print(type(reply) .. ' ' .. tostring(kind) .. ' ' .. tostring(err ~= nil))\n"));
		QCOMPARE(out, QStringList{QStringLiteral("nil invalid_args true")});
	}

	void anArgumentAtTheNestingLimitStillRuns()
	{
		// The limit itself does not move: a table nested exactly MaxDepth (16) levels below the
		// arguments still converts, and the command runs. A refusal that also rejected this
		// would reject data scripts legitimately pass.
		const QStringList out = run(QStringLiteral(
			"local function nest(depth)\n"
			"  local value = {leaf = 1}\n"
			"  for i = 2, depth do value = {inner = value} end\n"
			"  return value\n"
			"end\n"
			"local reply, err = zene.command('events.get_state', {deep = nest(16)})\n"
			"print(type(reply) .. ' ' .. tostring(err == nil))\n"));
		QCOMPARE(out, QStringList{QStringLiteral("table true")});
	}

	/*! Array arguments (cluster 5346-port): a Lua array as the arguments table used to become an
	 *  empty JSON object - `{}` - because the conversion's `.toObject()` on a `QJsonArray` is empty,
	 *  so e.g. `track.add` ran with defaults and added a track the script never described. All
	 *  command schemas are objects, so an array here is an `invalid_args` refusal, not `{}`. */
	void aTopLevelArrayArgumentIsRefusedNotDiscarded()
	{
		const int tracksBefore = Engine::getSong()->tracks().size();
		const QStringList out = run(QStringLiteral(
			"local reply, err, kind = zene.command('events.get_state', {'discarded', 'also'})\n"
			"print(type(reply) .. ' ' .. tostring(kind) .. ' '\n"
			"  .. tostring(err ~= nil and err:find('array', 1, true) ~= nil))\n"
			"local added, err2, kind2 = zene.command('track.add', {'instrument', 'Discarded'})\n"
			"print(type(added) .. ' ' .. tostring(kind2))\n"));
		QCOMPARE(out, (QStringList{QStringLiteral("nil invalid_args true"), QStringLiteral("nil invalid_args")}));
		QCOMPARE(Engine::getSong()->tracks().size(), tracksBefore);
	}

	/*! A table that is neither a proper 1..n array nor a string-keyed object (mixed entries or a
	 *  sparse/holey array) used to lose its numeric entries silently in the object conversion and
	 *  the command ran on the remainder. That data cannot be represented in JSON, so it is refused
	 *  like an over-deep table, at any nesting level. */
	void aMixedOrSparseTableArgumentIsRefusedNotDiscarded()
	{
		const QStringList out = run(QStringLiteral(
			"local r1, e1, k1 = zene.command('events.get_state', {values = {1, 2, extra = 'x'}})\n"
			"print(type(r1) .. ' ' .. tostring(k1) .. ' ' .. tostring(e1 ~= nil))\n"
			"local r2, e2, k2 = zene.command('events.get_state', {values = {[1] = 1, [3] = 3}})\n"
			"print(type(r2) .. ' ' .. tostring(k2) .. ' ' .. tostring(e2 ~= nil))\n"
			"local r3, e3, k3 = zene.command('events.get_state', {name = 'x', 999})\n"
			"print(type(r3) .. ' ' .. tostring(k3) .. ' ' .. tostring(e3 ~= nil))\n"));
		QCOMPARE(out, (QStringList{QStringLiteral("nil invalid_args true"), QStringLiteral("nil invalid_args true"),
			QStringLiteral("nil invalid_args true")}));
	}

	/*! The refusal above must not reject data that does convert: a proper 1..n array field and an
	 *  ordinary object still run, exactly as before. */
	void aProperArrayFieldStillRuns()
	{
		const QStringList out = run(QStringLiteral(
			"local reply, err = zene.command('events.get_state', {values = {1, 2, 3}})\n"
			"print(type(reply) .. ' ' .. tostring(err == nil))\n"));
		QCOMPARE(out, QStringList{QStringLiteral("table true")});
	}

	void aRegistryRefusalComesBackTyped()
	{
		const QStringList out = run(QStringLiteral(
			"local reply, err, kind = zene.command('no.such_command')\n"
			"print(tostring(reply) .. ' ' .. kind)\n"));
		QCOMPARE(out, QStringList{QStringLiteral("nil not_found")});
	}

	void commandsThatLeaveTheSandboxAreRefused()
	{
		for (const QString& id : {QStringLiteral("control.quit"), QStringLiteral("script.run"),
			QStringLiteral("settings.set"), QStringLiteral("telemetry.consent")})
		{
			QVERIFY2(!ScriptCommandBridge::refusalFor(id).isEmpty(), qPrintable(id));
		}
		QVERIFY(ScriptCommandBridge::refusalFor(QStringLiteral("track.add")).isEmpty());
		const QStringList out = run(QStringLiteral(
			"local reply, err, kind = zene.command('control.quit')\n"
			"print(tostring(reply) .. ' ' .. kind)\n"));
		QCOMPARE(out, QStringList{QStringLiteral("nil refused")});
	}

	void aPathOutsideTheProjectDirectoryIsRefusedAndNothingIsWritten()
	{
		QTemporaryDir outside;
		const QString escape = QDir(outside.path()).filePath(QStringLiteral("escape.mmp"));
		const QStringList out = run(QStringLiteral(
			"local reply, err, kind = zene.command('project.save', {path = '%1'})\n"
			"print(tostring(reply) .. ' ' .. kind)\n").arg(escape));
		QCOMPARE(out, QStringList{QStringLiteral("nil refused")});
		QVERIFY(!QFile::exists(escape));

		QJsonObject nested{{QStringLiteral("options"), QJsonObject{{QStringLiteral("out_dir"), outside.path()}}}};
		QString error;
		QVERIFY(!ScriptCommandBridge::sandboxPaths(QStringLiteral("render.render"), nested, &error));
		// Paths under names the key rule does not know (review L01-1 #1): browser.query's root,
		// project.diff's a/b, stem.job_start's source.
		QJsonObject root{{QStringLiteral("root"), QStringLiteral("/")}};
		QVERIFY(!ScriptCommandBridge::sandboxPaths(QStringLiteral("browser.query"), root, &error));
		QJsonObject diff{{QStringLiteral("a"), QStringLiteral("/etc/hosts")}, {QStringLiteral("b"), QStringLiteral("x.mmp")}};
		QVERIFY(!ScriptCommandBridge::sandboxPaths(QStringLiteral("project.diff"), diff, &error));
		QJsonObject stem{{QStringLiteral("source"), outside.path()}};
		QVERIFY(!ScriptCommandBridge::sandboxPaths(QStringLiteral("stem.job_start"), stem, &error));
		// ...while `a` is not a path for a command that does not take one there.
		QJsonObject other{{QStringLiteral("a"), QStringLiteral("/not-a-path")}};
		QVERIFY(ScriptCommandBridge::sandboxPaths(QStringLiteral("revisions.compare"), other, &error));
		QVERIFY(!ScriptCommandBridge::refusalFor(QStringLiteral("stem.model_download")).isEmpty());
		QJsonObject inside{{QStringLiteral("path"), QStringLiteral("song.mmp")}};
		QVERIFY2(ScriptCommandBridge::sandboxPaths(QStringLiteral("project.save"), inside, &error), qPrintable(error));
		QVERIFY(inside.value(QStringLiteral("path")).toString().startsWith(QDir(m_projectDir.path()).canonicalPath()));
	}

private:
	QTemporaryDir m_projectDir;
};

QTEST_MAIN(ScriptCommandBridgeTest)
#include "ScriptCommandBridgeTest.moc"
