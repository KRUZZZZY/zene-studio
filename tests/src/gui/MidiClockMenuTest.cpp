/*
 * MidiClockMenuTest.cpp - Edit > MIDI Clock drives clock.master_set / clock.slave_set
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

/*! The submenu's items follow clock.get_state: Follow External Clock enables the slave and Follow
 *  Its Tempo is offered only while it follows; Send Clock's check mark is the master's enabled flag
 *  whether the switch was accepted or refused (a headless engine may have no MIDI client to send
 *  through), and a refusal is named on the indicator line. The line's text is pinned per state.
 *  Clock Source is the GUI half of Q050-026's source selection: it lists what midi.device_list lists
 *  MINUS the names the follower cannot hold (cluster new-p16-115), choosing an entry drives
 *  clock.slave_set, and it never changes the follower's mode by itself. */

#include <QtTest>

#include <QAction>
#include <QActionGroup>
#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QFont>
#include <QJsonArray>
#include <QLabel>
#include <QJsonObject>
#include <QMenu>
#include <QPointer>
#include <QTemporaryDir>
#include <QVBoxLayout>
#include <QWidget>

#include <functional>

#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "MidiClock.h"
#include "MidiClockMenu.h"
#include "Song.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

QJsonObject clockPart(const char* part)
{
	return ControlRegistry::instance()->invoke(QStringLiteral("clock.get_state"), QJsonObject{})
		.result.value(QLatin1String(part)).toObject();
}

QAction* item(QMenu* menu, const QString& text)
{
	for (QAction* action : menu->actions())
	{
		if (action->text() == text) { return action; }
	}
	return nullptr;
}

//! Every entry label of \a menu, comma separated: the evidence for "what this
//! submenu offers" when the assertion below fails.
QString labels(QMenu* menu)
{
	QStringList names;
	for (QAction* action : menu->actions()) { names.append(action->text()); }
	return names.join(QStringLiteral(", "));
}

//! The Clock Source SUBMENU of a freshly built clock menu, or nullptr.
QMenu* sourceMenu(QMenu* clock)
{
	QAction* entry = item(clock, QStringLiteral("Clock Source"));
	return entry != nullptr ? entry->menu() : nullptr;
}

//! The exclusive QActionGroup holding the Clock Source entries of \a source, or nullptr.
QActionGroup* sourceGroup(QMenu* source)
{
	return source != nullptr ? source->findChild<QActionGroup*>() : nullptr;
}

//! A clock-source name the follower can hold, exactly at its capacity: the
//! boundary the Clock Source submenu must still offer.
QString holdableSourceName() { return QString(MidiClock::SourceNameCapacity, QLatin1Char('x')); }

//! One character past that capacity: clock.slave_set refuses this name, so the
//! submenu must not offer it (cluster new-p16-115).
QString unholdableSourceName() { return holdableSourceName() + QLatin1Char('x'); }

/*! cluster new-p16-115: a midi.device_list reply that reports a client with @a ports,
 *  in force for as long as this object lives. The Clock Source submenu is built from
 *  that command's reply and this box has no MIDI backend (the list is empty), so
 *  answering the command is how the REAL submenu path is driven with a device list it
 *  cannot get from hardware here. The registered handler goes back on destruction - an
 *  early return from a failed assertion included - so no later slot sees it. */
class DeviceListReply
{
public:
	explicit DeviceListReply(const QStringList& ports)
	{
		ControlCommand* command = registered();
		if (command == nullptr) { return; }
		m_original = command->handler;
		command->handler = [ports](const QJsonObject&) {
			QJsonArray readable;
			for (const QString& port : ports) { readable.append(port); }
			QJsonObject result;
			result.insert(QStringLiteral("client"), QStringLiteral("test client"));
			result.insert(QStringLiteral("configured"), QString());
			result.insert(QStringLiteral("readable"), readable);
			result.insert(QStringLiteral("writable"), QJsonArray{});
			result.insert(QStringLiteral("count"), readable.size());
			return ControlResult::success(result);
		};
		m_installed = true;
	}
	~DeviceListReply() { remove(); }
	DeviceListReply(const DeviceListReply&) = delete;
	DeviceListReply& operator=(const DeviceListReply&) = delete;

	bool installed() const { return m_installed; }

	//! The readable ports midi.device_list answers now: what the submenu reads.
	QStringList reported() const
	{
		QStringList names;
		const QJsonArray readable = ControlRegistry::instance()
			->invoke(QStringLiteral("midi.device_list"), QJsonObject{})
			.result.value(QStringLiteral("readable")).toArray();
		for (const QJsonValue& value : readable) { names.append(value.toString()); }
		return names;
	}

private:
	//! The registered command, mutable: the registry keeps it as a value, so casting
	//! away the const of command()'s pointer is what lets a test answer it.
	static ControlCommand* registered()
	{
		return const_cast<ControlCommand*>(
			ControlRegistry::instance()->command(QStringLiteral("midi.device_list")));
	}

	void remove()
	{
		if (!m_installed) { return; }
		m_installed = false;
		if (ControlCommand* command = registered()) { command->handler = m_original; }
	}

	std::function<ControlResult(const QJsonObject&)> m_original;
	bool m_installed = false;
};

//! Evidence only: with ZENE_MIDI_CLOCK_SHOT_DIR set, the rendered menu is saved there.
void saveShot(QMenu* menu, const QString& name)
{
	const QString dir = qEnvironmentVariable("ZENE_MIDI_CLOCK_SHOT_DIR");
	if (dir.isEmpty()) { return; }
	menu->ensurePolished();
	menu->resize(menu->sizeHint());
	menu->grab().save(QDir(dir).filePath(name));
}

//! Retired generation-1 lines read from the live QPointers: still in the group, already
//! detached from the submenu (parent()==nullptr), and already out of any group
//! (actionGroup()==nullptr). With the fix: 0 / 2 / 2 of 2; reverted: 2 / 0 / 0 of 2.
QStringList retiredLines(QActionGroup* group, const QList<QPointer<QAction>>& retired)
{
	int inGroup = 0;
	int parentNull = 0;
	int groupNull = 0;
	for (const QPointer<QAction>& old : retired)
	{
		if (old.isNull()) { continue; }
		if (group->actions().contains(old.data())) { ++inGroup; }
		if (old->parent() == nullptr) { ++parentNull; }
		if (old->actionGroup() == nullptr) { ++groupNull; }
	}
	return {QStringLiteral("retired gen1 still in group: %1 of %2").arg(inGroup).arg(retired.size()),
		QStringLiteral("retired gen1 parent==nullptr: %1 of %2").arg(parentNull).arg(retired.size()),
		QStringLiteral("retired gen1 actionGroup==nullptr: %1 of %2").arg(groupNull).arg(retired.size())};
}

//! Observed membership of the live objects after a rebuild: the submenu's own action
//! texts, the exclusive group's action texts and checked texts, and the retired
//! generation-1 counts above. Computed from the objects at capture time - with the fix
//! reverted this reads group=6 / retired-in-group=2, with it group=2 / retired-in-group=0,
//! while the submenu line is 2 either way.
QString rebuildMembershipText(QMenu* source, QActionGroup* group,
	const QList<QPointer<QAction>>& retired)
{
	QStringList menuTexts;
	for (QAction* action : source->actions()) { menuTexts.append(action->text()); }
	QStringList groupTexts;
	QStringList checkedTexts;
	for (QAction* action : group->actions())
	{
		groupTexts.append(action->text());
		if (action->isChecked()) { checkedTexts.append(action->text()); }
	}
	QStringList lines{
		QStringLiteral("submenu actions: %1 [%2]").arg(source->actions().size()).arg(menuTexts.join(QStringLiteral(", "))),
		QStringLiteral("group actions: %1 [%2]").arg(group->actions().size()).arg(groupTexts.join(QStringLiteral(", "))),
		QStringLiteral("checked in group: [%1]").arg(checkedTexts.join(QStringLiteral(", ")))};
	lines.append(retiredLines(group, retired));
	return lines.join(QLatin1Char('\n'));
}

//! Evidence only (cluster new-p21-243 round 2): with ZENE_MIDI_CLOCK_SHOT_DIR set, save
//! a panel showing the rendered submenu beside its observed group membership. The menu
//! alone cannot show group membership - the old code also rendered two entries - so the
//! membership lines, read from the live group/submenu/retired actions, are the evidence.
void saveRebuildShot(QMenu* source, QActionGroup* group, const QList<QPointer<QAction>>& retired)
{
	const QString dir = qEnvironmentVariable("ZENE_MIDI_CLOCK_SHOT_DIR");
	if (dir.isEmpty()) { return; }
	source->ensurePolished();
	source->resize(source->sizeHint());
	QWidget panel;
	QVBoxLayout layout(&panel);
	QLabel heading(QStringLiteral("Clock Source rebuilt twice - no DeferredDelete between rebuilds"));
	QLabel menuShot;
	menuShot.setPixmap(source->grab());
	QLabel membership(rebuildMembershipText(source, group, retired));
	membership.setFont(QFont(QStringLiteral("DejaVu Sans Mono")));
	layout.addWidget(&heading);
	layout.addWidget(&menuShot);
	layout.addWidget(&membership);
	panel.setMinimumWidth(560);
	panel.ensurePolished();
	panel.resize(panel.sizeHint());
	panel.show();
	panel.grab().save(QDir(dir).filePath(QStringLiteral("clock-source-group-rebuilt.png")));
}

} // namespace

class MidiClockMenuTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		ConfigManager::inst()->loadConfigFile(m_home.filePath(QStringLiteral("zene.xml")));
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanup()
	{
		// Never leak a clock mode into the next slot: the follower is one object
		// for the whole run, and a slot that stops early (a failed assertion
		// returns from the slot) must not leave the slave following.
		ControlRegistry::instance()->invoke(QStringLiteral("clock.slave_set"),
			{{QStringLiteral("enabled"), false}, {QStringLiteral("follow_tempo"), false},
				{QStringLiteral("source_port"), QString()}});
	}

	void cleanupTestCase()
	{
		ControlRegistry::instance()->invoke(QStringLiteral("clock.slave_set"), {{QStringLiteral("enabled"), false}});
		ControlRegistry::instance()->invoke(QStringLiteral("clock.master_set"), {{QStringLiteral("enabled"), false}});
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void theLineNamesTheState()
	{
		const auto state = [](bool sending, bool following, bool locked, bool ready = true) {
			return QJsonObject{{QStringLiteral("master"), QJsonObject{{QStringLiteral("enabled"), sending},
					{QStringLiteral("port_ready"), ready}}},
				{QStringLiteral("slave"), QJsonObject{{QStringLiteral("enabled"), following},
					{QStringLiteral("locked"), locked}, {QStringLiteral("tempo_bpm"), 123.44}}}};
		};
		QCOMPARE(midiClockStatusText(state(false, false, false)), QStringLiteral("Clock not sending, not following"));
		QCOMPARE(midiClockStatusText(state(true, true, false)), QStringLiteral("Clock sending, following: no lock"));
		QCOMPARE(midiClockStatusText(state(false, true, true)),
			QStringLiteral("Clock not sending, following: locked at 123.4 BPM"));
	}

	// The master's enabled flag says the clock is on; port_ready says whether anything is
	// subscribed to receive it (MidiClock::masterPortReady). An enabled master with no output
	// routed must not read as "sending" - it emits to nobody.
	void theLineDistinguishesEnabledFromRouted()
	{
		const auto state = [](bool sending, bool ready) {
			return QJsonObject{
				{QStringLiteral("master"), QJsonObject{{QStringLiteral("enabled"), sending},
					{QStringLiteral("port_ready"), ready}}},
				{QStringLiteral("slave"), QJsonObject{{QStringLiteral("enabled"), false}}}};
		};
		QCOMPARE(midiClockStatusText(state(true, true)), QStringLiteral("Clock sending, not following"));
		QVERIFY(midiClockStatusText(state(true, false))
			!= midiClockStatusText(state(true, true)));
		QVERIFY(midiClockStatusText(state(true, false))
			!= midiClockStatusText(state(false, false)));
	}

	// The line names the follower's source when one is chosen, on every branch; with
	// "Any Input" (empty source_port) the text is exactly what it was before.
	void theLineNamesTheChosenSource()
	{
		const auto state = [](bool following, bool locked, const QString& port) {
			return QJsonObject{{QStringLiteral("master"), QJsonObject{{QStringLiteral("enabled"), false},
					{QStringLiteral("port_ready"), true}}},
				{QStringLiteral("slave"), QJsonObject{{QStringLiteral("enabled"), following},
					{QStringLiteral("locked"), locked}, {QStringLiteral("tempo_bpm"), 123.44},
					{QStringLiteral("source_port"), port}}}};
		};
		const QString port = QStringLiteral("System:Timer");
		QCOMPARE(midiClockStatusText(state(false, false, port)),
			QStringLiteral("Clock not sending, not following (source: System:Timer)"));
		QCOMPARE(midiClockStatusText(state(true, false, port)),
			QStringLiteral("Clock not sending, following: no lock (source: System:Timer)"));
		QCOMPARE(midiClockStatusText(state(true, true, port)),
			QStringLiteral("Clock not sending, following: locked at 123.4 BPM (source: System:Timer)"));
		QCOMPARE(midiClockStatusText(state(false, false, QString())),
			QStringLiteral("Clock not sending, not following"));
		QCOMPARE(midiClockStatusText(state(true, true, QString())),
			QStringLiteral("Clock not sending, following: locked at 123.4 BPM"));
	}

	// With no MIDI backend the submenu offers "Any Input" alone, so a named source is
	// set through the command; the menu line must show it when the menu opens, and
	// choosing "Any Input" must refresh the line AT ONCE (not on the next open), drop
	// the suffix, and leave both modes as they were.
	void choosingASourceRefreshesTheLine()
	{
		QMenu parent;
		QMenu* clock = addMidiClockMenu(&parent);
		QAction* any = item(sourceMenu(clock), QStringLiteral("Any Input"));
		QVERIFY(any != nullptr);
		ControlRegistry* registry = ControlRegistry::instance();
		QVERIFY(registry->invoke(QStringLiteral("clock.slave_set"),
			{{QStringLiteral("enabled"), true}, {QStringLiteral("source_port"), QStringLiteral("System:Timer")}}).ok);
		emit clock->aboutToShow();
		QVERIFY2(clock->actions().last()->text().contains(QStringLiteral("System:Timer")),
			qPrintable(clock->actions().last()->text()));
		saveShot(clock, QStringLiteral("clock-menu-named-source.png"));

		// Changed behind the menu's back: the line is stale until the choice refreshes it.
		QVERIFY(registry->invoke(QStringLiteral("clock.slave_set"),
			{{QStringLiteral("enabled"), true}, {QStringLiteral("source_port"), QStringLiteral("System:Announce")}}).ok);
		const bool sending = clockPart("master").value(QStringLiteral("enabled")).toBool();
		any->trigger();
		const QString line = clock->actions().last()->text();
		QVERIFY2(!line.contains(QStringLiteral("source:")), qPrintable(line));
		QVERIFY(!line.contains(QStringLiteral("System:")));
		saveShot(clock, QStringLiteral("clock-menu-any-input.png"));
		QVERIFY(clockPart("slave").value(QStringLiteral("enabled")).toBool());
		QCOMPARE(clockPart("master").value(QStringLiteral("enabled")).toBool(), sending);
	}

	void followingIsSwitchedFromTheMenu()
	{
		QMenu parent;
		QMenu* clock = addMidiClockMenu(&parent);
		QAction* follow = item(clock, QStringLiteral("Follow External Clock"));
		QAction* followTempo = item(clock, QStringLiteral("Follow Its Tempo"));
		QVERIFY(follow != nullptr && followTempo != nullptr);
		QVERIFY(!follow->isChecked());
		QVERIFY(!followTempo->isEnabled());

		follow->trigger();
		QVERIFY(clockPart("slave").value(QStringLiteral("enabled")).toBool());
		QVERIFY(follow->isChecked());
		QVERIFY(followTempo->isEnabled());
		QVERIFY(clock->actions().last()->text().startsWith(QStringLiteral("Clock not sending, following")));

		followTempo->trigger();
		QCOMPARE(followTempo->isChecked(), clockPart("slave").value(QStringLiteral("follow_tempo")).toBool());
		QVERIFY(followTempo->isChecked());

		follow->trigger();
		QVERIFY(!clockPart("slave").value(QStringLiteral("enabled")).toBool());
		QVERIFY(!follow->isChecked());
		QVERIFY(!followTempo->isEnabled());
	}

	//! The follow preference SURVIVES a disable, and the re-enable actually
	//! follows again: the poll timer has to be running, or the measured tempo is
	//! never written to the Song. The menu sends only 'enabled' on the way back,
	//! so the saved preference is the only thing that carries the mode.
	void slaveSetRetainsFollowPreferenceAcrossDisable()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		MidiClock* midiClock = MidiClock::instance();
		Song* song = Engine::getSong();
		song->setTempo(100);

		registry->invoke(QStringLiteral("clock.slave_set"),
			{{QStringLiteral("enabled"), false}, {QStringLiteral("follow_tempo"), false}});
		registry->invoke(QStringLiteral("clock.slave_set"),
			{{QStringLiteral("enabled"), true}, {QStringLiteral("follow_tempo"), true}});
		QVERIFY(clockPart("slave").value(QStringLiteral("follow_tempo")).toBool());

		// The menu sends only enabled:false here; the saved tempo preference must survive.
		registry->invoke(QStringLiteral("clock.slave_set"), {{QStringLiteral("enabled"), false}});
		QVERIFY(!clockPart("slave").value(QStringLiteral("enabled")).toBool());
		QVERIFY(clockPart("slave").value(QStringLiteral("follow_tempo")).toBool());

		// Re-enable using the menu's enabled-only command and send a fresh clock stream.
		registry->invoke(QStringLiteral("clock.slave_set"), {{QStringLiteral("enabled"), true}});
		QVERIFY(clockPart("slave").value(QStringLiteral("follow_tempo")).toBool());
		// The pulses carry INJECTED timestamps: exact 120 BPM intervals, so the
		// measured tempo is 120 whatever the wall clock does. The stream starts a
		// minute ahead of the monotonic clock, because the tracker's lock is
		// dropped when no pulse has arrived for half a second - and the age it
		// measures is the distance from the LAST pulse to the audio period's own
		// clock, so a pulse from the future is never aged out. Nothing in this
		// test waits for the wall clock.
		const quint64 pulseInterval = 60000000000ULL / (120ULL * MidiClockPulsesPerQuarter);
		quint64 timestamp = MidiClock::nowNs() + 60000000000ULL;
		for (int pulse = 0; pulse < 48; ++pulse)
		{
			timestamp += pulseInterval;
			midiClock->handleInputMessage(MidiClockMessage::Clock, 0, timestamp, QString());
		}
		QVERIFY(midiClock->slaveEnabled());
		QVERIFY(midiClock->slaveFollowTempo());
		QVERIFY(midiClock->tracker().locked());
		const int measuredTempo = qRound(midiClock->tracker().tempoBpm());
		QCOMPARE(measuredTempo, 120);
		// The command must have restarted its existing poll timer: the tempo
		// changes only when that timer's callback applies the fresh measurement.
		// The poll runs every 250 ms, so the 1500 ms bound is six polls' worth.
		QTRY_COMPARE_WITH_TIMEOUT(song->getTempo(), measuredTempo, 1500);

		registry->invoke(QStringLiteral("clock.slave_set"),
			{{QStringLiteral("enabled"), false}, {QStringLiteral("follow_tempo"), false}});
	}

	void sendClockShowsTheMasterAcceptedOrRefused()
	{
		QMenu parent;
		QMenu* clock = addMidiClockMenu(&parent);
		QAction* send = item(clock, QStringLiteral("Send Clock"));
		QVERIFY(send != nullptr);
		send->trigger();
		const bool sending = clockPart("master").value(QStringLiteral("enabled")).toBool();
		QCOMPARE(send->isChecked(), sending);
		const QString line = clock->actions().last()->text();
		QVERIFY2(sending ? line.startsWith(QStringLiteral("Clock sending")) : line.startsWith(QStringLiteral("Refused: ")),
			qPrintable(line));
	}

	// Q050-026: choosing a source in the GUI must reach the ENGINE through the
	// registered command (not a private field), must not switch the follower's
	// mode by itself, and must be offered what midi.device_list offers - with no
	// MIDI backend that list is empty, which is why "Any Input" is there alone and
	// why this test pins that shape rather than a device it cannot have.
	void theSourceSubmenuDrivesTheSameCommand()
	{
		QMenu parent;
		QMenu* clock = addMidiClockMenu(&parent);
		QMenu* source = sourceMenu(clock);
		QVERIFY2(source != nullptr, "the clock menu must offer a Clock Source submenu");
		QAction* any = item(source, QStringLiteral("Any Input"));
		QVERIFY2(any != nullptr, qPrintable(QStringLiteral("entries: %1").arg(labels(source))));
		QCOMPARE(clockPart("slave").value(QStringLiteral("enabled")).toBool(), false);
		QCOMPARE(any->isChecked(), true);

		// With no readable port there is exactly one choice, and it is the empty
		// source: the state says so.
		QCOMPARE(source->actions().size(), 1);
		QCOMPARE(clockPart("slave").value(QStringLiteral("source_port")).toString(), QString());

		// Following first, then choosing: the choice is reported back by the engine
		// (an agent or the menu can read the same number) and the MODE is unchanged,
		// because picking a port is not a decision to start following.
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("clock.slave_set"),
			{{QStringLiteral("enabled"), true}}).ok);
		any->trigger();
		QJsonObject slave = clockPart("slave");
		QVERIFY2(slave.value(QStringLiteral("enabled")).toBool(), "choosing a source must not stop following");
		QCOMPARE(slave.value(QStringLiteral("source_port")).toString(), QString());

		// AND "Any Input" CLEARS a source that was configured, which is the whole
		// reason an empty string is a selectable state rather than "no opinion":
		// with no client port to pick (this run has no MIDI backend) the entry is
		// proved against the engine's own vocabulary instead of a device list.
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("clock.slave_set"),
			{{QStringLiteral("enabled"), true},
				{QStringLiteral("source_port"), QStringLiteral("128:0 Sequencer:Ableton Push")}}).ok);
		QCOMPARE(clockPart("slave").value(QStringLiteral("source_port")).toString(),
			QStringLiteral("128:0 Sequencer:Ableton Push"));
		any->trigger();
		slave = clockPart("slave");
		QCOMPARE(slave.value(QStringLiteral("source_port")).toString(), QString());
		QVERIFY2(slave.value(QStringLiteral("enabled")).toBool(), "clearing the source must not stop following");

		// The state line is still the LAST item: the submenu was inserted above it.
		QVERIFY(clock->actions().last()->text().startsWith(QStringLiteral("Clock ")));
	}

	//! cluster new-p17-100: toggling "Follow Its Tempo" changes only the tempo preference. If following
	//! was switched off through another surface after this menu was opened, the stale checked item must
	//! not switch following back on - the click only records the preference.
	void followTempoDoesNotReenableFollowing()
	{
		QMenu parent;
		QMenu* clock = addMidiClockMenu(&parent);
		QAction* followTempo = item(clock, QStringLiteral("Follow Its Tempo"));
		QVERIFY(followTempo != nullptr);
		ControlRegistry* registry = ControlRegistry::instance();
		// Following ON with the preference off, and the menu opened (its state read).
		QVERIFY(registry->invoke(QStringLiteral("clock.slave_set"),
			{{QStringLiteral("enabled"), true}, {QStringLiteral("follow_tempo"), false}}).ok);
		emit clock->aboutToShow();
		QVERIFY(followTempo->isEnabled());
		QVERIFY(!followTempo->isChecked());
		// Another surface stops following; the open menu's item is now stale but still enabled.
		QVERIFY(registry->invoke(QStringLiteral("clock.slave_set"),
			{{QStringLiteral("enabled"), false}, {QStringLiteral("follow_tempo"), false}}).ok);
		QVERIFY(followTempo->isEnabled());
		QVERIFY(!followTempo->isChecked());
		// Clicking it must record the preference WITHOUT re-enabling following.
		followTempo->trigger();
		QVERIFY2(!clockPart("slave").value(QStringLiteral("enabled")).toBool(),
			"toggling Follow Its Tempo re-enabled following");
		QVERIFY2(clockPart("slave").value(QStringLiteral("follow_tempo")).toBool(),
			"the tempo preference was not recorded");
		// Refreshing shows the preference checked and following still off.
		emit clock->aboutToShow();
		QVERIFY(followTempo->isChecked());
		QVERIFY(!followTempo->isEnabled());
		QVERIFY(!clockPart("slave").value(QStringLiteral("enabled")).toBool());
		saveShot(clock, QStringLiteral("clock-menu-stale-follow-tempo.png"));
		// The normal path still works: while following, the toggle flips the preference.
		QVERIFY(registry->invoke(QStringLiteral("clock.slave_set"),
			{{QStringLiteral("enabled"), true}}).ok);
		emit clock->aboutToShow();
		QVERIFY(followTempo->isEnabled());
		followTempo->trigger();
		QVERIFY(clockPart("slave").value(QStringLiteral("enabled")).toBool());
		QVERIFY(!clockPart("slave").value(QStringLiteral("follow_tempo")).toBool());
	}

	/*! cluster new-p16-115: Clock Source must offer the ports midi.device_list lists
	 *  MINUS the ones the follower cannot hold. midi.device_list reports what the MIDI
	 *  client has; the follower stores the chosen name in a buffer of
	 *  MidiClock::SourceNameCapacity, and clock.slave_set REFUSES a longer one rather
	 *  than truncating it. Offering such a name lets a person pick an entry that
	 *  changes nothing while the old source stays active. Pinned on both sides of the
	 *  boundary, against the command's own verdict: every entry the submenu keeps is
	 *  one clock.slave_set accepts, and the name it drops is one the command refuses. */
	void theSourceSubmenuOffersOnlyNamesTheCommandAccepts()
	{
		const QString holdable = holdableSourceName();
		const QString unholdable = unholdableSourceName();
		QVERIFY2(MidiClock::sourcePortProblem(holdable).isEmpty(),
			"the boundary name must be holdable, or this slot pins nothing");
		QVERIFY2(!MidiClock::sourcePortProblem(unholdable).isEmpty(),
			"one character past the bound must be unholdable");

		// A client that reports both names, one on each side of the bound.
		DeviceListReply devices({holdable, unholdable});
		QVERIFY2(devices.installed(), "midi.device_list is not registered");
		QCOMPARE(devices.reported(), (QStringList{holdable, unholdable}));

		// The REAL submenu, rebuilt the way opening it rebuilds it.
		QMenu parent;
		QMenu* clock = addMidiClockMenu(&parent);
		QMenu* source = sourceMenu(clock);
		QVERIFY2(source != nullptr, "the clock menu must offer a Clock Source submenu");
		emit source->aboutToShow();
		QVERIFY2(item(source, unholdable) == nullptr,
			qPrintable(QStringLiteral("the submenu offers a name clock.slave_set refuses: %1")
				.arg(labels(source))));
		QVERIFY2(item(source, holdable) != nullptr,
			qPrintable(QStringLiteral("the submenu dropped a name the follower can hold: %1")
				.arg(labels(source))));
		QCOMPARE(source->actions().size(), 2);   // "Any Input" and the holdable port
		saveShot(source, QStringLiteral("clock-source-offered.png"));

		// Choosing the offered entry drives the command and takes effect.
		item(source, holdable)->trigger();
		QCOMPARE(clockPart("slave").value(QStringLiteral("source_port")).toString(), holdable);
		QVERIFY(item(source, holdable)->isChecked());
		saveShot(source, QStringLiteral("clock-source-chosen.png"));
		saveShot(clock, QStringLiteral("clock-line-chosen.png"));

		// The name the submenu withholds is the one the command refuses, typed,
		// leaving the source that was in force - the state the entry could not change.
		const ControlResult refused = ControlRegistry::instance()->invoke(QStringLiteral("clock.slave_set"),
			{{QStringLiteral("enabled"), true}, {QStringLiteral("source_port"), unholdable}});
		QVERIFY2(!refused.ok, "the withheld name must be one clock.slave_set refuses");
		QCOMPARE(refused.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(clockPart("slave").value(QStringLiteral("source_port")).toString(), holdable);
	}

	//! cluster new-p21-243: a rebuild must retire the old entries SYNCHRONOUSLY from the
	//! submenu, from the exclusive group and from the submenu's child list. Deferred
	//! deletion alone leaves them in items.sources (and as children of the menu) until
	//! the event loop turns, so a second rebuild before that turn accumulates stale
	//! checked entries in the group. No event loop turn happens between the rebuilds
	//! below - that absence is the point, not a timing race.
	void rebuildRetiresOldSourceActionsSynchronously()
	{
		DeviceListReply devices({QStringLiteral("PortA")});
		QVERIFY2(devices.installed(), "midi.device_list is not registered");
		QMenu parent;
		QMenu* clock = addMidiClockMenu(&parent);
		QMenu* source = sourceMenu(clock);
		QVERIFY(source != nullptr);
		QActionGroup* group = sourceGroup(source);
		QVERIFY(group != nullptr);
		QCOMPARE(source->actions().size(), 2);   // "Any Input" and PortA
		QCOMPARE(group->actions().size(), 2);
		QList<QPointer<QAction>> retired;
		for (QAction* action : source->actions()) { retired.append(action); }

		// Two rebuilds, exactly as opening Clock Source twice runs rebuildSourceItems,
		// but with no processEvents in between to honour the pending deleteLaters.
		emit source->aboutToShow();
		emit source->aboutToShow();

		// Capture the observed membership BEFORE the assertions, so a failing run
		// (product fix reverted) records group=6/stale-retirees in the same shot
		// shape that a passing run records group=2/no-stale-retirees.
		saveRebuildShot(source, group, retired);

		QCOMPARE(source->actions().size(), 2);
		QCOMPARE(group->actions().size(), 2);
		for (const QPointer<QAction>& old : retired)
		{
			QVERIFY(!old.isNull());
			QVERIFY2(old->parent() == nullptr, "retired source action is still a child of the submenu");
			QVERIFY2(old->actionGroup() == nullptr, "retired source action is still in the exclusive group");
			QVERIFY(!group->actions().contains(old.data()));
		}
		saveShot(source, QStringLiteral("clock-source-rebuilt.png"));

		// Deferred deletion still reaps the reparented retirees once dispatched.
		// (processEvents() alone does not deliver DeferredDelete events; Qt's
		// documented dispatcher workaround is sendPostedEvents for them.)
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		for (const QPointer<QAction>& old : retired) { QVERIFY(old.isNull()); }
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(MidiClockMenuTest)
#include "MidiClockMenuTest.moc"
