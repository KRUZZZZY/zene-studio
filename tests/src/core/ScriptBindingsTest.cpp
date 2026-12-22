/*
 * ScriptBindingsTest.cpp - coverage for the Lua binding layer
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

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <limits>
#include <stdexcept>

#if defined(Q_OS_UNIX)
#include <csignal>
#include <sys/resource.h>
#endif

#include "AutomatableModel.h"
#include "AutomationTrack.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Note.h"
#include "PatternStore.h"
#include "SampleTrack.h"
#include "ScriptBindings.h"
#include "ScriptApiVersion.h"
#include "ScriptCommandBridge.h"
#include "ScriptDawBindings.h"
#include "ScriptEngine.h"
#include "Song.h"
#include "Track.h"

namespace
{

//! Queue a project.new the way zene.command() does (a RegistryCall the apply side runs), but
//! without zene.command()'s own flush, so the next read's flush is what applies it.
bool queueProjectNew(lmms::ScriptCommandBridge::Request& request)
{
	using namespace lmms;
	request.id = QStringLiteral("project.new");
	ScriptCommand command;
	command.type = ScriptCommand::Type::DawEdit;
	command.i0 = static_cast<std::int32_t>(ScriptDawBindings::Op::RegistryCall);
	command.object0 = &request;
	return ScriptEngine::instance()->enqueue(command);
}

//! Run \a fn and report whether it threw a std::exception; its what() lands in
//! \a message when non-null.
template <typename Fn>
bool throws(Fn&& fn, QString* message = nullptr)
{
	try
	{
		fn();
	}
	catch (const std::exception& e)
	{
		if (message != nullptr) { *message = QString::fromUtf8(e.what()); }
		return true;
	}
	catch (...)
	{
		return true;
	}
	return false;
}

#if defined(Q_OS_UNIX)
//! Caps the size any file may grow to for the scope, so a write past it is cut short by the kernel
//! (write returns fewer bytes than asked). The old limit and SIGXFSZ come back when it leaves scope.
class ScopedFileSizeLimit
{
	struct rlimit m_original{};
	void (*m_originalHandler)(int) = SIG_DFL;
	bool m_active = false;

public:
	explicit ScopedFileSizeLimit(rlim_t bytes)
	{
		if (getrlimit(RLIMIT_FSIZE, &m_original) != 0) { return; }
		m_originalHandler = std::signal(SIGXFSZ, SIG_IGN);
		if (m_originalHandler == SIG_ERR) { return; }
		rlimit limited = m_original;
		limited.rlim_cur = bytes;
		m_active = setrlimit(RLIMIT_FSIZE, &limited) == 0;
		if (!m_active) { std::signal(SIGXFSZ, m_originalHandler); }
	}

	~ScopedFileSizeLimit()
	{
		if (m_active)
		{
			setrlimit(RLIMIT_FSIZE, &m_original);
			std::signal(SIGXFSZ, m_originalHandler);
		}
	}

	bool active() const { return m_active; }
};
#endif

//! The end Note::endPos() computes, but added in 64 bits: the product of a
//! position and a length is added in tick_t there, so summing wide enough here
//! is what makes an out-of-range pair VISIBLE instead of undefined.
qint64 noteEndTicks(const lmms::Note& note)
{
	return static_cast<qint64>(note.pos().getTicks()) + static_cast<qint64>(note.length().getTicks());
}

//! Whether \a note's position and length are a pair the tick range can hold:
//! both inside it, a length of at least one tick, and an end that does not run
//! past tick_t's maximum.
bool extentFits(const lmms::Note& note)
{
	const qint64 end = noteEndTicks(note);
	return note.pos().getTicks() >= 0 && note.length().getTicks() >= 1
		&& end <= std::numeric_limits<lmms::tick_t>::max();
}

//! The three numbers an extent assertion is about, for its failure message.
QString describeExtent(const lmms::Note& note)
{
	return QStringLiteral("pos %1 + length %2 = %3, tick range 0..%4")
		.arg(note.pos().getTicks()).arg(note.length().getTicks())
		.arg(noteEndTicks(note)).arg(std::numeric_limits<lmms::tick_t>::max());
}

/*! Queue one addNoteAt() request on \a clip, apply it, and return the note the
 *  apply side stored, or nullptr when exactly one note did not land. The
 *  assertions are about the stored Note: that is the object endPos() runs on. */
const lmms::Note* appliedNote(lmms::ScriptEngine* engine, lmms::LuaPatternClip& clip,
	int key, int pos, int length)
{
	using namespace lmms;
	clip.clearNotes();
	engine->processCommands();
	clip.addNoteAt(key, pos, length, 100);
	if (engine->processCommands() != 1) { return nullptr; }
	if (clip.noteCount() != 1) { return nullptr; }
	MidiClip* raw = engine->patternClipAt(clip.patternIndex(), clip.trackIndex());
	if (raw == nullptr || raw->notes().size() != 1) { return nullptr; }
	return raw->notes().front();
}

} // namespace

class ScriptBindingsTest : public QObject
{
	Q_OBJECT
private slots:
	void initTestCase()
	{
		using namespace lmms;
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		using namespace lmms;
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		using namespace lmms;
		Engine::getSong()->clearProject();
		ScriptEngine::instance()->takeLogMessages();
		ScriptEngine::instance()->setProjectDir(QDir::currentPath());
		ScriptBindings::beginRun();
	}

	// --- Note / NoteBuilder (spec section 3) ---

	void luaNoteDefaults()
	{
		using namespace lmms;
		LuaNote note;
		QCOMPARE(note.key(), 60);
		QCOMPARE(note.pos(), 0);
		QCOMPARE(note.length(), TimePos::ticksPerBar() / 4);
		QCOMPARE(note.volume(), 100);
		QCOMPARE(note.panning(), 0);
	}

	void luaNoteRoundTrip()
	{
		using namespace lmms;
		LuaNote note;
		note.setKey(64);
		note.setPos(48);
		note.setLength(24);
		note.setVolume(80);
		note.setPanning(-10);

		QCOMPARE(note.key(), 64);
		QCOMPARE(note.pos(), 48);
		QCOMPARE(note.length(), 24);
		QCOMPARE(note.volume(), 80);
		QCOMPARE(note.panning(), -10);

		// toNote() carries the fields over verbatim.
		const Note asNote = note.toNote();
		QCOMPARE(asNote.key(), 64);
		QCOMPARE(asNote.pos().getTicks(), 48);
		QCOMPARE(asNote.length().getTicks(), 24);
		QCOMPARE(int(asNote.getVolume()), 80);
		QCOMPARE(int(asNote.getPanning()), -10);

		// Out-of-range values are clamped by toNote(), not by the setters.
		note.setVolume(300);
		note.setPanning(-500);
		const Note clamped = note.toNote();
		QCOMPARE(int(clamped.getVolume()), int(MaxVolume));
		QCOMPARE(int(clamped.getPanning()), int(PanningLeft));

		// Construction from a Note copies every field.
		const Note source(TimePos(96), TimePos(12), 55, 111, -64);
		const LuaNote fromNote(source);
		QCOMPARE(fromNote.key(), 55);
		QCOMPARE(fromNote.pos(), 12);
		QCOMPARE(fromNote.length(), 96);
		QCOMPARE(fromNote.volume(), 111);
		QCOMPARE(fromNote.panning(), -64);
	}

	void noteBuilderClamps()
	{
		using namespace lmms;
		LuaNoteBuilder builder;
		QCOMPARE(builder.key(), 60);
		QCOMPARE(builder.position(), 0);
		QCOMPARE(builder.length(), TimePos::ticksPerBar() / 4);
		QCOMPARE(builder.volume(), 100);
		QCOMPARE(builder.panning(), 0);

		// Fluent chaining returns the same object.
		QCOMPARE(&builder.at(72), &builder);

		builder.at(NumKeys + 50).pos(-5).len(0).vol(999).pan(999);
		QCOMPARE(builder.key(), NumKeys - 1);
		QCOMPARE(builder.position(), 0);
		QCOMPARE(builder.length(), 1);
		QCOMPARE(builder.volume(), 255);
		QCOMPARE(builder.panning(), 127);

		builder.at(-9).pan(-999);
		QCOMPARE(builder.key(), 0);
		QCOMPARE(builder.panning(), -128);

		builder.at(60).pos(0).len(24).vol(90).pan(-20);
		LuaNote& built = builder.build();
		QCOMPARE(built.key(), 60);
		QCOMPARE(built.pos(), 0);
		QCOMPARE(built.length(), 24);
		QCOMPARE(built.volume(), 90);
		QCOMPARE(built.panning(), -20);
	}

	void noteBuilderAddToClip()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		LuaPatternStore store;
		LuaPatternClip& clip = store.addPattern();
		QVERIFY(clip.isValid());
		QCOMPARE(clip.noteCount(), 0);

		LuaNoteBuilder builder;
		builder.at(65).pos(48).len(24).vol(77).pan(12);
		builder.addTo(clip);
		QCOMPARE(engine->processCommands(), 1);

		QCOMPARE(clip.noteCount(), 1);
		LuaNote& note = clip.note(0);
		QCOMPARE(note.key(), 65);
		QCOMPARE(note.pos(), 48);
		QCOMPARE(note.length(), 24);
		QCOMPARE(note.volume(), 77);
	}

	// --- FloatModel / BoolModel wrappers ---

	void floatModelWrapper()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		FloatModel model(0.25f, -1.0f, 2.0f, 0.01f, nullptr, QStringLiteral("Cutoff"));
		LuaFloatModel wrapper(&model);
		QVERIFY(wrapper.isValid());
		QCOMPARE(wrapper.value(), 0.25f);
		QCOMPARE(wrapper.minValue(), -1.0f);
		QCOMPARE(wrapper.maxValue(), 2.0f);
		QCOMPARE(wrapper.name(), QStringLiteral("Cutoff"));

		wrapper.setValue(1.5f);
		// Model writes are queued, not applied by the worker thread: the apply
		// side drains them (ScriptBindings.cpp / spec section 4).
		QCOMPARE(engine->processCommands(), 1);
		QCOMPARE(model.value(), 1.5f);
		QCOMPARE(wrapper.value(), 1.5f);

		// A default-constructed wrapper is inert, not a crash.
		LuaFloatModel nullWrapper;
		QVERIFY(!nullWrapper.isValid());
		QCOMPARE(nullWrapper.value(), 0.0f);
		QCOMPARE(nullWrapper.minValue(), 0.0f);
		QCOMPARE(nullWrapper.maxValue(), 0.0f);
		QVERIFY(nullWrapper.name().isEmpty());
		nullWrapper.setValue(9.0f); // no-op, must not crash
		QVERIFY(!nullWrapper.isValid());
	}

	void boolModelWrapper()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		BoolModel model(false, nullptr, QStringLiteral("Mute"));
		LuaBoolModel wrapper(&model);
		QVERIFY(wrapper.isValid());
		QCOMPARE(wrapper.value(), false);
		QCOMPARE(wrapper.name(), QStringLiteral("Mute"));

		wrapper.setValue(true);
		QCOMPARE(engine->processCommands(), 1);
		QCOMPARE(model.value(), true);
		QCOMPARE(wrapper.value(), true);

		LuaBoolModel nullWrapper;
		QVERIFY(!nullWrapper.isValid());
		QCOMPARE(nullWrapper.value(), false);
		QVERIFY(nullWrapper.name().isEmpty());
		nullWrapper.setValue(true); // no-op, must not crash
		QCOMPARE(model.value(), true);
	}

	// --- Track / InstrumentTrack wrappers ---

	void instrumentTrackWrapper()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		LuaPatternStore store;
		LuaInstrumentTrack& track = store.addInstrumentTrack();
		QVERIFY(track.isValid());

		auto* raw = dynamic_cast<InstrumentTrack*>(engine->trackAt(0));
		QVERIFY(raw != nullptr);

		QCOMPARE(track.name(), raw->name());
		QVERIFY(!track.name().isEmpty());

		track.setName(QStringLiteral("Lead"));
		engine->processCommands();
		QCOMPARE(track.name(), QStringLiteral("Lead"));
		QCOMPARE(raw->name(), QStringLiteral("Lead"));

		// Nothing in this headless harness loads an instrument plugin, so the
		// track's instrument is null and the wrapper mirrors the empty name.
		QVERIFY(raw->instrument() == nullptr);
		QVERIFY(track.instrumentName().isEmpty());

		track.setVolume(42);
		QCOMPARE(track.volume(), 42);
		QCOMPARE(raw->getVolume(), 42);

		track.setPanning(-30);
		QCOMPARE(track.panning(), -30);
		QCOMPARE(int(raw->panningModel()->value()), -30);

		LuaFloatModel& volume = track.volumeModel();
		QVERIFY(volume.isValid());
		QCOMPARE(volume.value(), raw->volumeModel()->value());
		LuaFloatModel& panning = track.panningModel();
		QVERIFY(panning.isValid());
		QCOMPARE(panning.value(), raw->panningModel()->value());

		// Null wrapper: every accessor degrades to a sentinel, never crashes.
		LuaInstrumentTrack nullTrack;
		QVERIFY(!nullTrack.isValid());
		QVERIFY(nullTrack.name().isEmpty());
		QVERIFY(nullTrack.instrumentName().isEmpty());
		QCOMPARE(nullTrack.volume(), 0);
		QCOMPARE(nullTrack.panning(), 0);
		QVERIFY(!nullTrack.volumeModel().isValid());
		QVERIFY(!nullTrack.panningModel().isValid());
		nullTrack.setName(QStringLiteral("ignored"));
		nullTrack.setVolume(10);
		nullTrack.setPanning(10);
		QCOMPARE(engine->pendingCommandCount(), 0);
	}

	/*! A name travels to the apply side in a fixed 256-byte payload, so a name
	 *  that does not fit must be refused with an error rather than silently
	 *  truncated - and truncation that splits a multibyte UTF-8 character is
	 *  worse than a refusal, because the stored name is corrupt. */
	void anOverlongNameIsRefusedRatherThanTruncated()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		LuaPatternStore store;
		LuaInstrumentTrack& track = store.addInstrumentTrack();
		QVERIFY(track.isValid());

		const QString before = track.name();
		const QString longName(400, QLatin1Char('x'));
		QString message;
		QVERIFY(throws([&] { track.setName(longName); }, &message));
		QVERIFY2(!message.isEmpty(), "the refusal said nothing");
		engine->processCommands();
		QCOMPARE(track.name(), before);  // unchanged, not truncated

		// A multibyte name that would be cut mid-character is refused too.
		const QString multiByte = QString(QChar(0x00E4)).repeated(200);
		QVERIFY(throws([&] { track.setName(multiByte); }));
		engine->processCommands();
		QCOMPARE(track.name(), before);
	}

	void trackWrapper()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		LuaPatternStore store;
		LuaInstrumentTrack& added = store.addInstrumentTrack();
		QVERIFY(added.isValid());

		LuaTrack& track = store.track(0);
		QVERIFY(track.isValid());
		QCOMPARE(track.type(), QStringLiteral("instrument"));
		QCOMPARE(track.index(), 0);
		QCOMPARE(track.name(), added.name());
		QCOMPARE(track.clipCount(), 1);
		QVERIFY(track.asInstrumentTrack().isValid());
		QVERIFY(track.volumeModel().isValid());
		QVERIFY(track.muteModel().isValid());
		QCOMPARE(track.muteModel().value(), false);

		track.setName(QStringLiteral("Bass"));
		engine->processCommands();
		QCOMPARE(track.name(), QStringLiteral("Bass"));

		// Out-of-range index yields an invalid view.
		QVERIFY(!store.track(99).isValid());
		QCOMPARE(store.track(99).index(), -1);
		QCOMPARE(store.track(99).type(), QStringLiteral("invalid"));
		QVERIFY(store.track(99).name().isEmpty());
		QCOMPARE(store.track(99).clipCount(), 0);
		QVERIFY(!store.track(99).asInstrumentTrack().isValid());
		QVERIFY(!store.track(99).volumeModel().isValid());
		QVERIFY(!store.track(99).muteModel().isValid());
	}

	/*! A Lua view names a project object it does not own, and a script can
	 *  destroy that object in the SAME run: zene.command() is applied on the
	 *  apply side while the run is still on the Lua stack. Every view saved
	 *  across a project replacement must therefore report itself invalid and
	 *  answer with the sentinel a null wrapper already answered with, never
	 *  dereference the freed Track / MidiClip / model. */
	void savedViewsOfAReplacedProjectAreInvalidated()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		engine->takeLogMessages();
		const QString source = QStringLiteral(R"(
local store = zene.patternStore()
local row = store:addInstrumentTrack()
row:setName('doomed')
local index = store:trackCount() - 1
local view = store:track(index)
local clip = zene.song():pattern(0, index)
local volume = row:volumeModel()
local mute = view:muteModel()
assert(view:isValid() and row:isValid() and clip:isValid(), 'setup: the views are live')
assert(volume:isValid() and mute:isValid(), 'setup: the model views are live')
local reply, err = zene.command('project.new')
assert(reply ~= nil, tostring(err))
assert(not view:isValid(), 'a Track view outlived the track it named')
assert(not row:isValid(), 'an InstrumentTrack view outlived the track it named')
assert(not clip:isValid(), 'a PatternClip view outlived the clip it named')
assert(not volume:isValid(), 'a FloatModel view outlived the track that owned it')
assert(not mute:isValid(), 'a BoolModel view outlived the track that owned it')
assert(view:name() == '', 'Track:name() on a dead view')
assert(view:type() == 'invalid', 'Track:type() on a dead view')
assert(view:index() == -1, 'Track:index() on a dead view')
assert(view:clipCount() == 0, 'Track:clipCount() on a dead view')
assert(view:instrumentName() == '', 'Track:instrumentName() on a dead view')
assert(not view:asInstrumentTrack():isValid(), 'Track:asInstrumentTrack() on a dead view')
assert(not view:volumeModel():isValid(), 'Track:volumeModel() on a dead view')
assert(not view:muteModel():isValid(), 'Track:muteModel() on a dead view')
assert(row:name() == '', 'InstrumentTrack:name() on a dead view')
assert(row:instrumentName() == '', 'InstrumentTrack:instrumentName() on a dead view')
assert(row:volume() == 0, 'InstrumentTrack:volume() on a dead view')
assert(row:panning() == 0, 'InstrumentTrack:panning() on a dead view')
assert(not row:instrument():isValid(), 'InstrumentTrack:instrument() on a dead view')
assert(not row:volumeModel():isValid(), 'InstrumentTrack:volumeModel() on a dead view')
assert(not row:panningModel():isValid(), 'InstrumentTrack:panningModel() on a dead view')
assert(clip:name() == '', 'PatternClip:name() on a dead view')
assert(clip:lengthTicks() == 0, 'PatternClip:lengthTicks() on a dead view')
assert(clip:noteCount() == 0, 'PatternClip:noteCount() on a dead view')
assert(volume:value() == 0, 'FloatModel:value() on a dead view')
assert(volume:name() == '', 'FloatModel:name() on a dead view')
assert(mute:value() == false, 'BoolModel:value() on a dead view')
row:setName('ignored')
view:setName('ignored')
clip:setName('ignored')
clip:clearNotes()
volume:setValue(1)
mute:setValue(true)
print('dead views are inert')
)");
		QString error;
		QCOMPARE(engine->runString(source, &error, QStringLiteral("=(dead views)")),
			ScriptEngine::RunResult::Ok);
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QVERIFY(engine->takeLogMessages().contains(QStringLiteral("dead views are inert")));
		// A setter that had queued work on a freed target would show up here.
		QCOMPARE(engine->pendingCommandCount(), 0);
		engine->processCommands();
	}

	/*! The same hazard through the other project-replacing command: opening a
	 *  project inside the sandbox discards the session the saved views name. */
	void savedViewsOfAnOpenedProjectAreInvalidated()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		engine->takeLogMessages();
		QTemporaryDir projectDir;
		QVERIFY(projectDir.isValid());
		engine->setProjectDir(projectDir.path());
		const QString source = QStringLiteral(R"(
local store = zene.patternStore()
local row = store:addInstrumentTrack()
local index = store:trackCount() - 1
local view = store:track(index)
local clip = zene.song():pattern(0, index)
local volume = row:volumeModel()
assert(view:isValid() and row:isValid() and clip:isValid() and volume:isValid(), 'setup')
assert(zene.song():saveProject('replacement.mmp'), 'the sandbox project must be writable')
local opened, err = zene.command('project.open', {path = 'replacement.mmp'})
assert(opened ~= nil, tostring(err))
assert(not view:isValid(), 'a Track view outlived the project it named')
assert(not row:isValid(), 'an InstrumentTrack view outlived the project it named')
assert(not clip:isValid(), 'a PatternClip view outlived the clip it named')
assert(not volume:isValid(), 'a FloatModel view outlived the track that owned it')
assert(view:name() == '' and view:type() == 'invalid' and view:index() == -1)
assert(row:name() == '' and row:volume() == 0 and not row:instrument():isValid())
assert(clip:name() == '' and clip:noteCount() == 0 and clip:lengthTicks() == 0)
assert(volume:value() == 0 and volume:name() == '')
print('opened views are inert')
)");
		QString error;
		QCOMPARE(engine->runString(source, &error, QStringLiteral("=(opened views)")),
			ScriptEngine::RunResult::Ok);
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QVERIFY(engine->takeLogMessages().contains(QStringLiteral("opened views are inert")));
		engine->setProjectDir(QDir::currentPath());
	}

	/*! A read flushes the command queue before it dereferences the object it
	 *  names. A queued project replacement that the flush applies deletes that
	 *  object during the read: the check made before the flush passed, so the
	 *  check made after it must decide. Each read below must answer with the
	 *  dead-view sentinel and never touch the freed Track / MidiClip / model. */
	void readAcrossAQueuedProjectReplacementIsSafe()
	{
		using namespace lmms;

		{
			LuaPatternStore store;
			store.addInstrumentTrack();
			LuaTrack& track = store.track(0);
			QVERIFY(track.isValid());
			ScriptCommandBridge::Request request;
			QVERIFY(queueProjectNew(request));
			QCOMPARE(track.name(), QString());
			QVERIFY(!track.isValid());
		}
		{
			LuaPatternStore store;
			LuaInstrumentTrack& row = store.addInstrumentTrack();
			QVERIFY(row.isValid());
			ScriptCommandBridge::Request request;
			QVERIFY(queueProjectNew(request));
			QCOMPARE(row.name(), QString());
			QVERIFY(!row.isValid());
		}
		{
			LuaPatternStore store;
			LuaInstrumentTrack& row = store.addInstrumentTrack();
			QVERIFY(row.isValid());
			ScriptCommandBridge::Request request;
			QVERIFY(queueProjectNew(request));
			QCOMPARE(row.volume(), 0);
			QVERIFY(!row.isValid());
		}
		{
			LuaPatternStore store;
			LuaInstrumentTrack& row = store.addInstrumentTrack();
			QVERIFY(row.isValid());
			ScriptCommandBridge::Request request;
			QVERIFY(queueProjectNew(request));
			QCOMPARE(row.panning(), 0);
			QVERIFY(!row.isValid());
		}
		{
			LuaPatternStore store;
			store.addInstrumentTrack();
			LuaBoolModel& mute = store.track(0).muteModel();
			QVERIFY(mute.isValid());
			ScriptCommandBridge::Request request;
			QVERIFY(queueProjectNew(request));
			QCOMPARE(mute.value(), false);
			QVERIFY(!mute.isValid());
		}
		{
			LuaPatternStore store;
			LuaPatternClip& clip = store.addPattern();
			QVERIFY(clip.isValid());
			ScriptCommandBridge::Request request;
			QVERIFY(queueProjectNew(request));
			QCOMPARE(clip.name(), QString());
			QVERIFY(!clip.isValid());
		}
		{
			LuaPatternStore store;
			LuaPatternClip& clip = store.addPattern();
			QVERIFY(clip.isValid());
			ScriptCommandBridge::Request request;
			QVERIFY(queueProjectNew(request));
			QCOMPARE(clip.noteCount(), 0);
			QVERIFY(!clip.isValid());
		}
		{
			LuaPatternStore store;
			LuaInstrumentTrack& row = store.addInstrumentTrack();
			LuaFloatModel& volume = row.volumeModel();
			QVERIFY(volume.isValid());
			ScriptCommandBridge::Request request;
			QVERIFY(queueProjectNew(request));
			QCOMPARE(volume.value(), 0.0f);
			QVERIFY(!volume.isValid());
		}
	}

	/*! Cluster new-p14-290: a queued edit outlives the call that queued it.
	 *  Nothing drains the queue until processCommands() (auto-apply off), and
	 *  the project can be cleared meanwhile. Every edit whose Track / MidiClip /
	 *  model went with it must be dropped and reported, never applied to the
	 *  freed object; an edit on a live target still applies. */
	void queuedEditsOnADeletedTargetAreDropped()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		LuaPatternStore store;
		LuaInstrumentTrack& row = store.addInstrumentTrack();
		LuaPatternClip& clip = store.addPattern();
		LuaFloatModel& volume = row.volumeModel();
		LuaBoolModel& mute = store.track(0).muteModel();
		QVERIFY(row.isValid() && clip.isValid() && volume.isValid() && mute.isValid());

		clip.addPannedNote(60, 0, 48, 100, 0);
		QCOMPARE(engine->processCommands(), 1);
		QCOMPARE(clip.noteCount(), 1);

		clip.addPannedNote(62, 48, 48, 100, 0);
		clip.removeNote(0);
		clip.clearNotes();
		clip.setName(QStringLiteral("gone"));
		clip.setLengthTicks(192);
		clip.addCheckPoint();
		row.setVolume(50);
		row.setPanning(10);
		row.setName(QStringLiteral("gone"));
		volume.setValue(0.5f);
		mute.setValue(true);
		const int queued = engine->pendingCommandCount();
		QCOMPARE(queued, 11);

		engine->takeLogMessages();
		Engine::getSong()->clearProject();
		QVERIFY(!clip.isValid());
		QVERIFY(!row.isValid());
		QCOMPARE(engine->processCommands(), queued);
		QCOMPARE(engine->pendingCommandCount(), 0);
		const QStringList log = engine->takeLogMessages();
		QCOMPARE(log.count(QStringLiteral("[error] a queued edit was dropped: "
			"the object it named was deleted before it was applied")), queued);
	}

	/*! A Lua view of an instrument must not outlive the instrument it names:
	 *  replacing the track's instrument deletes the old one, and the saved
	 *  view must report itself invalid and answer with the null sentinels. */
	void instrumentViewInvalidatedWhenTargetDestroyed()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		LuaPatternStore store;
		LuaInstrumentTrack& track = store.addInstrumentTrack();
		QVERIFY(track.isValid());

		auto* rawTrack = dynamic_cast<InstrumentTrack*>(engine->trackAt(0));
		QVERIFY(rawTrack != nullptr);

		// The DummyInstrument fallback gives a live instrument with no plugin module.
		rawTrack->loadInstrument(QString());
		QVERIFY(rawTrack->instrument() != nullptr);
		QVERIFY(!track.instrumentName().isEmpty());

		LuaInstrument& saved = track.instrument();
		QVERIFY(saved.isValid());
		QVERIFY(!saved.name().isEmpty());

		// Replacing the instrument deletes the old one.
		rawTrack->loadInstrument(QString());
		QVERIFY(!saved.isValid());
		QVERIFY(saved.name().isEmpty());
		QCOMPARE(saved.parameterCount(), 0);
		QVERIFY(saved.parameterName(0).isEmpty());
		QVERIFY(!saved.parameterModel(0).isValid());

		// A setter on the dead view must be a no-op and must not crash.
		saved.name(); // read again
		QCOMPARE(engine->pendingCommandCount(), 0);
	}

	void trackTypeNames_data()
	{
		using namespace lmms;
		QTest::addColumn<int>("trackType");
		QTest::addColumn<QString>("expected");
		QTest::newRow("instrument") << int(Track::Type::Instrument) << QStringLiteral("instrument");
		QTest::newRow("pattern") << int(Track::Type::Pattern) << QStringLiteral("pattern");
		QTest::newRow("sample") << int(Track::Type::Sample) << QStringLiteral("sample");
		QTest::newRow("automation") << int(Track::Type::Automation) << QStringLiteral("automation");
		QTest::newRow("hidden-automation")
			<< int(Track::Type::HiddenAutomation) << QStringLiteral("hidden_automation");
	}

	void trackTypeNames()
	{
		using namespace lmms;
		QFETCH(int, trackType);
		QFETCH(QString, expected);

		Track* track = Track::create(static_cast<Track::Type>(trackType), Engine::getSong());
		QVERIFY(track != nullptr);
		QCOMPARE(LuaTrack(track).type(), expected);
	}

	// --- PatternClip wrapper ---

	void patternClipWrapper()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		LuaPatternStore store;
		LuaPatternClip& clip = store.addPattern();
		QVERIFY(clip.isValid());
		QCOMPARE(clip.patternIndex(), 0);
		QCOMPARE(clip.trackIndex(), 0);
		QCOMPARE(clip.noteCount(), 0);

		clip.setName(QStringLiteral("Verse"));
		QCOMPARE(engine->processCommands(), 1);
		QCOMPARE(clip.name(), QStringLiteral("Verse"));

		clip.setLengthTicks(0); // clamped up to 1
		engine->processCommands();
		QCOMPARE(clip.lengthTicks(), 1);
		clip.setLengthTicks(TimePos::ticksPerBar() * 2);
		engine->processCommands();
		QCOMPARE(clip.lengthTicks(), TimePos::ticksPerBar() * 2);

		// addNoteAt clamps key/pos/length/volume.
		clip.addNoteAt(NumKeys + 40, -7, 0, 999);
		engine->processCommands();
		QCOMPARE(clip.noteCount(), 1);
		LuaNote& clamped = clip.note(0);
		QCOMPARE(clamped.key(), NumKeys - 1);
		QCOMPARE(clamped.pos(), 0);
		QCOMPARE(clamped.length(), 1);
		QCOMPARE(clamped.volume(), int(MaxVolume));

		// addNote(LuaNote) routes through the same clamp path.
		LuaNote note;
		note.setKey(61);
		note.setPos(24);
		note.setLength(12);
		note.setVolume(64);
		clip.addNote(note);
		engine->processCommands();
		QCOMPARE(clip.noteCount(), 2);
		LuaNote& added = clip.note(1);
		QCOMPARE(added.key(), 61);
		QCOMPARE(added.pos(), 24);
		QCOMPARE(added.length(), 12);
		QCOMPARE(added.volume(), 64);

		clip.removeNote(0);
		engine->processCommands();
		QCOMPARE(clip.noteCount(), 1);
		QCOMPARE(clip.note(0).key(), 61);

		clip.addCheckPoint();
		QCOMPARE(engine->processCommands(), 1);

		// Out-of-range reads throw instead of returning garbage.
		QString message;
		QVERIFY(throws([&] { clip.note(-1); }, &message));
		QVERIFY2(message.contains(QStringLiteral("out of range")), qPrintable(message));
		QVERIFY(throws([&] { clip.note(clip.noteCount()); }));

		clip.clearNotes();
		engine->processCommands();
		QCOMPARE(clip.noteCount(), 0);

		// A null clip is inert: no commands, sentinel reads.
		LuaPatternClip nullClip;
		QVERIFY(!nullClip.isValid());
		QCOMPARE(nullClip.patternIndex(), -1);
		QCOMPARE(nullClip.trackIndex(), -1);
		QVERIFY(nullClip.name().isEmpty());
		QCOMPARE(nullClip.lengthTicks(), 0);
		QCOMPARE(nullClip.noteCount(), 0);
		QCOMPARE(nullClip.note(0).key(), 60);
		nullClip.setName(QStringLiteral("ignored"));
		nullClip.setLengthTicks(480);
		nullClip.addNote(note);
		nullClip.addNoteAt(60, 0, 24, 100);
		nullClip.removeNote(0);
		nullClip.clearNotes();
		nullClip.addCheckPoint();
		QCOMPARE(engine->pendingCommandCount(), 0);
		QCOMPARE(nullClip.noteCount(), 0);
	}

	/*! Cluster new-p15-198: a note's position and length are validated
	 *  TOGETHER, so the end they add up to is a tick the range can hold.
	 *  Note::endPos() adds them in tick_t (include/Note.h), and clamping the
	 *  two on their own - which is all addPannedNote() did - leaves the sum:
	 *  a note at the top tick with a length of one ended before it started
	 *  (INT_MIN), and a large length wrapped it just as far. */
	void patternClipNoteExtentStaysWithinTheTickRange()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		LuaPatternStore store;
		LuaPatternClip& clip = store.addPattern();
		QVERIFY(clip.isValid());
		constexpr tick_t MaxTick = std::numeric_limits<tick_t>::max();

		// The finding's repro: tick INT_MAX with a length of one.
		const Note* top = appliedNote(engine, clip, 60, MaxTick, 1);
		QVERIFY(top != nullptr);
		QVERIFY2(extentFits(*top), qPrintable(describeExtent(*top)));

		// Two large positive values whose sum is past the range: the position
		// stays where the script put the note, and the length gives way.
		const Note* wide = appliedNote(engine, clip, 60, 1000, MaxTick);
		QVERIFY(wide != nullptr);
		QVERIFY2(extentFits(*wide), qPrintable(describeExtent(*wide)));
		QCOMPARE(wide->pos().getTicks(), tick_t(1000));
		QCOMPARE(wide->length().getTicks(), MaxTick - 1000);

		// Exhaustion: both at the top of the range.
		const Note* both = appliedNote(engine, clip, 60, MaxTick, MaxTick);
		QVERIFY(both != nullptr);
		QVERIFY2(extentFits(*both), qPrintable(describeExtent(*both)));

		// Nothing that already fitted changed: an ordinary note, and the lower
		// clamp the wrapper has always applied.
		const Note* ordinary = appliedNote(engine, clip, 60, 96, 48);
		QVERIFY(ordinary != nullptr);
		QCOMPARE(ordinary->pos().getTicks(), tick_t(96));
		QCOMPARE(ordinary->length().getTicks(), tick_t(48));
		const Note* low = appliedNote(engine, clip, 60, -7, 0);
		QVERIFY(low != nullptr);
		QCOMPARE(low->pos().getTicks(), tick_t(0));
		QCOMPARE(low->length().getTicks(), tick_t(1));

		// A null clip is still inert: the same call queues nothing.
		LuaPatternClip nullClip;
		nullClip.addNoteAt(60, MaxTick, 1, 100);
		QCOMPARE(engine->pendingCommandCount(), 0);
	}

	// --- Transport / PatternStore / Song ---

	void transportWrapper()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		auto* song = Engine::getSong();
		LuaTransport transport;

		QCOMPARE(transport.isPlaying(), false);
		song->getTimeline().setTicks(480);
		QCOMPARE(transport.position(), 480);

		transport.play();
		QCOMPARE(engine->processCommands(), 1);
		QCOMPARE(transport.isPlaying(), true);
		QCOMPARE(song->isPlaying(), true);

		transport.stop();
		QCOMPARE(engine->processCommands(), 1);
		QCOMPARE(transport.isPlaying(), false);
		QCOMPARE(song->isPlaying(), false);
	}

	/*! A read made right after a queued write must see that write: every
	 *  getter samples engine state the write has not reached yet, so a getter
	 *  that skips the flush hands the script the value from before its own
	 *  call. lengthTicks/tempo/masterVolume are the three that did. */
	void aGetterRightAfterAQueuedWriteSeesThatWrite()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		LuaSong song;

		LuaPatternClip& clip = song.addPattern();
		QVERIFY(clip.isValid());
		const int defaultLength = clip.lengthTicks();
		QVERIFY(defaultLength > 0);

		// No explicit processCommands()/flush: the getter has to do it.
		clip.setLengthTicks(100);
		QCOMPARE(clip.lengthTicks(), 100);
		QCOMPARE(engine->pendingCommandCount(), 0);

		song.setTempo(140);
		QCOMPARE(song.tempo(), 140);
		QCOMPARE(engine->pendingCommandCount(), 0);

		song.setMasterVolume(88);
		QCOMPARE(song.masterVolume(), 88);
		QCOMPARE(engine->pendingCommandCount(), 0);
	}

	void patternStoreWrapper()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		LuaPatternStore store;

		QCOMPARE(store.patternCount(), 0);
		QCOMPARE(store.trackCount(), 0);

		LuaPatternClip& first = store.addPattern();
		QVERIFY(first.isValid());
		QCOMPARE(store.patternCount(), 1);
		QCOMPARE(store.trackCount(), 1);
		QCOMPARE(first.patternIndex(), 0);
		QCOMPARE(first.trackIndex(), 0);

		LuaInstrumentTrack& second = store.addInstrumentTrack();
		QVERIFY(second.isValid());
		QCOMPARE(store.trackCount(), 2);
		QCOMPARE(store.patternCount(), 1);

		// addPattern() now targets the newest track's clip of the newest pattern.
		LuaPatternClip& secondClip = store.addPattern();
		QVERIFY(secondClip.isValid());
		QCOMPARE(secondClip.patternIndex(), 0);
		QCOMPARE(secondClip.trackIndex(), 1);

		// patternClip() exposes the same clip by index.
		LuaPatternClip& byIndex = store.patternClip(0, 0);
		QVERIFY(byIndex.isValid());
		QCOMPARE(byIndex.patternIndex(), 0);
		QCOMPARE(byIndex.trackIndex(), 0);
		QVERIFY(!store.patternClip(0, 99).isValid());
		QVERIFY(!store.patternClip(-1, 0).isValid());

		QCOMPARE(engine->pendingCommandCount(), 0);
	}

	void songWrapper()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		LuaSong song;

		// patternStore()/transport()/addPattern()/pattern()/patternCount().
		QCOMPARE(song.patternCount(), 0);
		QCOMPARE(song.patternStore().patternCount(), 0);
		QVERIFY(!song.transport().isPlaying());

		LuaPatternClip& clip = song.addPattern();
		QVERIFY(clip.isValid());
		QCOMPARE(song.patternCount(), 1);
		QCOMPARE(song.patternStore().trackCount(), 1);

		clip.setName(QStringLiteral("Chorus"));
		engine->processCommands();
		QCOMPARE(song.pattern(0, 0).name(), QStringLiteral("Chorus"));

		// tempo()/setTempo() with clamping.
		song.setTempo(123);
		engine->processCommands();
		QCOMPARE(song.tempo(), 123);
		song.setTempo(5000);
		engine->processCommands();
		QCOMPARE(song.tempo(), 999);
		song.setTempo(-7);
		engine->processCommands();
		QCOMPARE(song.tempo(), int(MinTempo));

		// masterVolume()/setMasterVolume() with clamping.
		song.setMasterVolume(77);
		engine->processCommands();
		QCOMPARE(song.masterVolume(), 77);
		song.setMasterVolume(999);
		engine->processCommands();
		QCOMPARE(song.masterVolume(), 200);
		song.setMasterVolume(-1);
		engine->processCommands();
		QCOMPARE(song.masterVolume(), 0);

		// saveProject() writes inside the sandbox and refuses to escape it.
		QTemporaryDir projectDir;
		QVERIFY(projectDir.isValid());
		engine->setProjectDir(projectDir.path());
		QVERIFY(song.saveProject(QStringLiteral("saved.mmp")));
		// saveProjectFile() defaults to withResources=false, so DataFile writes
		// the plain project file at the resolved path.
		QVERIFY(QFileInfo::exists(QDir(projectDir.path()).absoluteFilePath(QStringLiteral("saved.mmp"))));

		QString message;
		QVERIFY(throws([&] { song.saveProject(QStringLiteral("../escape.mmp")); }, &message));
		QVERIFY2(message.contains(QStringLiteral("escapes the project directory")),
			qPrintable(message));
	}

	// --- ProjectFile / Log / MIDI ---

	void projectFileWrapper()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		QTemporaryDir projectDir;
		QVERIFY(projectDir.isValid());
		engine->setProjectDir(projectDir.path());

		LuaProjectFile files;
		QCOMPARE(files.projectDir(), projectDir.path());
		// exists() resolves with forWrite=false, and resolveProjectPath()
		// rejects paths that do not exist yet, so a missing file is reported
		// as an error rather than as false.
		QString missing;
		QVERIFY(throws([&] { files.exists(QStringLiteral("notes.txt")); }, &missing));
		QVERIFY2(missing.contains(QStringLiteral("does not exist")), qPrintable(missing));

		QVERIFY(files.write(QStringLiteral("notes.txt"), QStringLiteral("hello sandbox")));
		QVERIFY(files.exists(QStringLiteral("notes.txt")));
		QCOMPARE(files.read(QStringLiteral("notes.txt")), QStringLiteral("hello sandbox"));

		const QStringList listing = files.list(QStringLiteral("."));
		QVERIFY2(listing.contains(QStringLiteral("notes.txt")), qPrintable(listing.join('|')));

		// Reads outside the sandbox are refused.
		QString message;
		QVERIFY(throws([&] { files.read(QStringLiteral("/etc/passwd")); }, &message));
		QVERIFY2(message.contains(QStringLiteral("escapes the project directory")),
			qPrintable(message));

		message.clear();
		QVERIFY(throws([&] { files.write(QStringLiteral("../escape.txt"), QStringLiteral("x")); },
			&message));
		QVERIFY2(message.contains(QStringLiteral("escapes the project directory")),
			qPrintable(message));

		message.clear();
		QVERIFY(throws([&] { files.list(QStringLiteral("../../")); }, &message));
		QVERIFY2(message.contains(QStringLiteral("escapes the project directory")),
			qPrintable(message));

		// Missing file inside the sandbox.
		message.clear();
		QVERIFY(throws([&] { files.read(QStringLiteral("missing.txt")); }, &message));
		QVERIFY2(message.contains(QStringLiteral("does not exist")), qPrintable(message));

		// Writing onto a directory fails at open() time.
		QVERIFY(QDir(projectDir.path()).mkdir(QStringLiteral("adir")));
		message.clear();
		QVERIFY(throws([&] { files.write(QStringLiteral("adir"), QStringLiteral("x")); }, &message));
		QVERIFY2(message.contains(QStringLiteral("cannot open")), qPrintable(message));

		// A sandbox root that does not exist is rejected outright.
		engine->setProjectDir(QDir(projectDir.path()).absoluteFilePath(QStringLiteral("gone")));
		message.clear();
		QVERIFY(throws([&] { files.exists(QStringLiteral("x")); }, &message));
		QVERIFY2(message.contains(QStringLiteral("sandbox root does not exist")), qPrintable(message));
	}

	/*! A write the kernel cuts short must not destroy what the file held. QFile::open(
	 *  WriteOnly | Truncate) empties the target before write() can fail, so the old bytes
	 *  are gone unless the write refuses to touch a file it cannot replace wholly. */
	void projectFileWriteKeepsTheOriginalWhenTheKernelCutsItShort()
	{
#if !defined(Q_OS_UNIX)
		QSKIP("RLIMIT_FSIZE is a POSIX facility");
#else
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		QTemporaryDir projectDir;
		QVERIFY(projectDir.isValid());
		engine->setProjectDir(projectDir.path());

		const QString target = QDir(projectDir.path()).absoluteFilePath(QStringLiteral("large.txt"));
		const QByteArray original(18000, 'o');
		const auto writeFile = [&target](const QByteArray& bytes) {
			QFile file(target);
			if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return false; }
			return file.write(bytes) == bytes.size() && file.flush();
		};
		const auto readFile = [&target]() {
			QFile file(target);
			return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
		};
		QVERIFY(writeFile(original));
		QCOMPARE(readFile(), original);

		QString error;
		// (a) A normal write of more than 16 KiB succeeds and reads back through the Lua surface.
		QCOMPARE(engine->runString(QStringLiteral(R"(
local files = lmms.projectFile()
local payload = string.rep('A', 20000)
assert(files:write('large.txt', payload), 'a normal write must succeed')
assert(files:read('large.txt') == payload, 'a normal write must read back')
)"), &error, QStringLiteral("=(normal write)")), ScriptEngine::RunResult::Ok);
		QVERIFY2(error.isEmpty(), qPrintable(error));

		QVERIFY(writeFile(original));
		QCOMPARE(readFile(), original);

		{
			ScopedFileSizeLimit limit(8);
			QVERIFY2(limit.active(), "RLIMIT_FSIZE must be enforceable for this test to mean anything");
			// (b) The kernel cuts the 20000-byte write after 8 bytes: write reports false,
			// the script still completes, and the file must still hold the original bytes.
			QCOMPARE(engine->runString(QStringLiteral(R"(
local files = lmms.projectFile()
local ok = files:write('large.txt', string.rep('n', 20000))
assert(ok == false, 'a short write must report false')
lmms.log():info('short write refused')
)"), &error, QStringLiteral("=(short write)")), ScriptEngine::RunResult::Ok);
			QVERIFY2(error.isEmpty(), qPrintable(error));
			QVERIFY2(engine->takeLogMessages().contains(QStringLiteral("[info] short write refused")),
				"the script must run past the refused write");
			QCOMPARE(readFile(), original);
		}

		// (c) Once the limit is gone a normal write replaces the whole file again.
		QCOMPARE(engine->runString(QStringLiteral(R"(
local files = lmms.projectFile()
assert(files:write('large.txt', 'small'), 'a normal write after the limit must succeed')
assert(files:read('large.txt') == 'small', 'the shorter write must replace the file wholly')
)"), &error, QStringLiteral("=(write after limit)")), ScriptEngine::RunResult::Ok);
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QCOMPARE(readFile(), QByteArray("small"));
#endif
	}

	/*! saveProject() must capture the state the SCRIPT has already written, not
	 *  the state the apply side had reached when saveProject() was called: a
	 *  script that writes and then saves without an explicit processCommands()
	 *  wrote nothing at all if the save reads Song before the queue drains. */
	void saveProjectSeesTheScriptsOwnQueuedWrites()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		LuaSong song;

		QTemporaryDir projectDir;
		QVERIFY(projectDir.isValid());
		engine->setProjectDir(projectDir.path());

		// No processCommands(): the save itself has to see this write.
		song.setTempo(150);
		QCOMPARE(engine->pendingCommandCount(), 1);
		QVERIFY(song.saveProject(QStringLiteral("queued.mmp")));

		// Drain before the assertions below so this test leaves no queued
		// command behind for the next case even when one of them fails.
		engine->processCommands();

		// Read the bpm back OUT of the written document rather than from the
		// Song, so this asserts what the file holds and not what memory holds.
		QFile written(QDir(projectDir.path()).absoluteFilePath(QStringLiteral("queued.mmp")));
		QVERIFY2(written.open(QIODevice::ReadOnly | QIODevice::Text),
			"the saved project must be readable");
		const QString xml = QString::fromUtf8(written.readAll());
		QVERIFY2(xml.contains(QStringLiteral("bpm=\"150\"")), qPrintable(xml.left(200)));
	}

	void logWrapper()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		LuaLog log;

		log.info(QStringLiteral("hello"));
		log.warn(QStringLiteral("careful"));
		log.error(QStringLiteral("boom"));
		log.write(QStringLiteral("raw line"));

		const QStringList messages = engine->takeLogMessages();
		QCOMPARE(messages.size(), 4);
		QCOMPARE(messages[0], QStringLiteral("[info] hello"));
		QCOMPARE(messages[1], QStringLiteral("[warn] careful"));
		QCOMPARE(messages[2], QStringLiteral("[error] boom"));
		QCOMPARE(messages[3], QStringLiteral("raw line"));
	}

	void midiWrappers()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();

		LuaMidiEvent event;
		QVERIFY(!event.isValid());
		QCOMPARE(&event.set(3, 64, 100, true), &event);
		QVERIFY(event.isValid());
		QCOMPARE(event.channel(), 3);
		QCOMPARE(event.key(), 64);
		QCOMPARE(event.velocity(), 100);
		QCOMPARE(event.isNoteOn(), true);

		LuaMidiIn midiIn;
		QVERIFY(!midiIn.hasEvent());
		QVERIFY(!midiIn.next().isValid());

		engine->pushMidiInEvent(1, 60, 90, true);
		engine->pushMidiInEvent(1, 62, 0, false);
		QVERIFY(midiIn.hasEvent());
		LuaMidiEvent& first = midiIn.next();
		QVERIFY(first.isValid());
		QCOMPARE(first.channel(), 1);
		QCOMPARE(first.key(), 60);
		QCOMPARE(first.velocity(), 90);
		QCOMPARE(first.isNoteOn(), true);
		LuaMidiEvent& second = midiIn.next();
		QCOMPARE(second.key(), 62);
		QCOMPARE(second.isNoteOn(), false);
		QVERIFY(!midiIn.hasEvent());

		LuaMidiOut midiOut;
		midiOut.noteOn(2, 67, 111);
		midiOut.noteOff(2, 67);
		QCOMPARE(engine->processCommands(), 2);
		const QStringList log = engine->takeLogMessages();
		QCOMPARE(log.size(), 2);
		QCOMPARE(log[0], QStringLiteral("MIDI out: note-on ch2 key67 vel111"));
		QCOMPARE(log[1], QStringLiteral("MIDI out: note-off ch2 key67 vel0"));
	}

	// --- lmms namespace surface (registerAll) ---

	void lmmsNamespace()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		QTemporaryDir projectDir;
		QVERIFY(projectDir.isValid());
		engine->setProjectDir(projectDir.path());
		// The version the engine reports is the BUILD's own, from one place
		// (CMakeLists' ZENE_LUA_API_VERSION_*, passed to this test binary too -
		// docs/LUA-COMPATIBILITY-POLICY.md §1, "where the version comes from").
		// The `0.1` literal this replaced was the pre-DAW-binding value: adding
		// zene.mixer()/zene.apiSurface() bumped MINOR to 0.2, which is that
		// policy's own rule ("an addition bumps MINOR"), so the expectation is
		// re-derived from the build rather than pinned to either number.
		const QString source =
			QStringLiteral(R"(
assert(lmms.version() == '%1')
assert(lmms.ticksPerBar() == 192)
assert(lmms.stepsPerBar() == 16)
assert(lmms.song() ~= nil)
assert(lmms.patternStore() ~= nil)
assert(lmms.transport() ~= nil)
assert(lmms.log() ~= nil)
assert(lmms.projectFile() ~= nil)
assert(lmms.midiIn() ~= nil)
assert(lmms.midiOut() ~= nil)
local builder = lmms.note()
assert(builder:at(72):pos(24):len(12):vol(90):pan(-5):key() == 72)
assert(lmms.projectDir() == lmms.projectFile():projectDir())
local files = lmms.projectFile():list('.')
assert(type(files) == 'table')
assert(#files == 0)
lmms.log():info('namespace ok')
local budget = lmms.instructionBudget()
lmms.setInstructionBudget(budget)
)").arg(QString::fromLatin1(ZENE_LUA_API_MAJOR_MINOR_STRING));
		QVERIFY(engine->runString(source, nullptr, QStringLiteral("=(namespace)"))
			== ScriptEngine::RunResult::Ok);
		QVERIFY2(engine->lastError().isEmpty(), qPrintable(engine->lastError()));
		QVERIFY(engine->takeLogMessages().contains(QStringLiteral("[info] namespace ok")));
		QCOMPARE(engine->instructionBudget(), quint64(5000000));
	}

	/*! Cluster new-p14-289: a script may queue several note removals before
	 *  the apply side drains the queue (no flush between them). Each queued
	 *  removal must still name the note the script pointed at when it queued
	 *  the call - its index in the state the script could see - not whatever
	 *  note later happens to sit at that index after an earlier queued
	 *  removal shifted the list. */
	void deferredNoteRemovalsRemoveTheIntendedNotes()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		LuaPatternStore store;
		LuaPatternClip& clip = store.addPattern();
		QVERIFY(clip.isValid());

		clip.addNoteAt(60, 0, 48, 100);
		clip.addNoteAt(61, 48, 48, 100);
		clip.addNoteAt(62, 96, 48, 100);
		QCOMPARE(engine->processCommands(), 3);
		QCOMPARE(clip.noteCount(), 3);

		// Queue both removals without flushing: the script means the notes
		// currently at indices 0 and 1 (keys 60 and 61). Resolving the
		// second index only when the queue drains would remove key 62
		// instead and leave key 61 behind.
		clip.removeNote(0);
		clip.removeNote(1);
		QCOMPARE(engine->processCommands(), 2);
		QCOMPARE(clip.noteCount(), 1);
		QCOMPARE(clip.note(0).key(), 62);
	}

	/*! Cluster new-p14-289: the same backlog, driven through the engine: a
	 *  script queues removals at 0 and 1 and finishes before the apply side
	 *  drains anything, so the queue is applied at the end of the run. The
	 *  notes the script meant (keys 60 and 61) must be the ones removed. */
	void deferredNoteRemovalsThroughALuaRunRemoveTheIntendedNotes()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		engine->setAutoApply(false);
		struct AutoApplyGuard
		{
			ScriptEngine* engine;
			~AutoApplyGuard() { engine->setAutoApply(true); }
		} autoApplyGuard{engine};

		LuaPatternStore store;
		engine->setAutoApply(true);
		LuaPatternClip& clip = store.addPattern();
		QVERIFY(clip.isValid());
		clip.addNoteAt(60, 0, 48, 100);
		clip.addNoteAt(61, 48, 48, 100);
		clip.addNoteAt(62, 96, 48, 100);
		QCOMPARE(engine->processCommands(), 3);
		QCOMPARE(clip.noteCount(), 3);

		engine->setAutoApply(false);
		const QString source = QStringLiteral(
			"--! zene-api 0.1\n"
			"local clip = lmms.song():pattern(0, 0)\n"
			"clip:removeNote(0)\n"
			"clip:removeNote(1)\n");
		QVERIFY(engine->runString(source, nullptr, QStringLiteral("=(p14-289)"))
			== ScriptEngine::RunResult::Ok);
		QVERIFY2(engine->lastError().isEmpty(), qPrintable(engine->lastError()));
		QCOMPARE(engine->pendingCommandCount(), 2);

		QCOMPARE(engine->processCommands(), 2);
		QCOMPARE(clip.noteCount(), 1);
		QCOMPARE(clip.note(0).key(), 62);
	}

	/*! Cluster new-p14-289: an index that was already gone when the call was
	 *  queued stays a no-op (it must not fall through to whatever note later
	 *  occupies a shifted slot), and a single removal still removes the
	 *  note at that index. */
	void deferredNoteRemovalEdges()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		LuaPatternStore store;
		LuaPatternClip& clip = store.addPattern();
		QVERIFY(clip.isValid());

		clip.addNoteAt(60, 0, 48, 100);
		clip.addNoteAt(61, 48, 48, 100);
		QCOMPARE(engine->processCommands(), 2);

		// Out of range when queued: nothing is even queued, because there is
		// no note for the call to name.
		clip.removeNote(5);
		QCOMPARE(engine->pendingCommandCount(), 0);
		QCOMPARE(engine->processCommands(), 0);
		QCOMPARE(clip.noteCount(), 2);

		// The same note queued twice removes it once; the second call finds
		// it already gone and does not remove the note that shifted into
		// its slot.
		clip.removeNote(0);
		clip.removeNote(0);
		QCOMPARE(engine->processCommands(), 2);
		QCOMPARE(clip.noteCount(), 1);
		QCOMPARE(clip.note(0).key(), 61);
	}

	/*! Cluster new-p14-289 (round 3): on an empty clip, queue an addition
	 *  and then removeNote(0) before draining. The addition is applied
	 *  first, so the removal must still name the newly added note and leave
	 *  the clip empty - the enqueue-time bounds check must not drop the
	 *  removal just because the applied clip is still empty. */
	void queuedAddThenRemoveOnAnEmptyClipRemovesTheAddedNote()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		LuaPatternStore store;
		LuaPatternClip& clip = store.addPattern();
		QVERIFY(clip.isValid());
		QCOMPARE(clip.noteCount(), 0);

		clip.addNoteAt(60, 0, 48, 100);
		clip.removeNote(0);
		// The removal's flush applies the queued add, so only the removal
		// itself is still pending to drain.
		QCOMPARE(engine->processCommands(), 1);
		QCOMPARE(clip.noteCount(), 0);
	}
};

QTEST_GUILESS_MAIN(ScriptBindingsTest)
#include "ScriptBindingsTest.moc"
