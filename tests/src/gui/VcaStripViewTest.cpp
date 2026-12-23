/*
 * VcaStripViewTest.cpp - M3.7: the mixer's VCA strip and the channel's VCA menu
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

/*! The VCA model had no interface (plan R8.6). The strip's controls must be the GROUP's own
 *  models - so the strip, the file, undo and vca.* move one state - and the channel menu
 *  must edit membership through the vca.* commands, so a menu edit is the same recorded,
 *  undoable step the socket makes. Both held here on a real Engine. Q050-171 adds the two
 *  remaining surfaces: Project tools ▸ Groups... (the list dialog's spec over vca.*) and the
 *  Inspector's Clip menu entry for vca.edit_move.
 */

#include <QtTest>

#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QMenu>
#include <QPainter>
#include <QScreen>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTimer>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "AutomatableButton.h"
#include "CommandForm.h"
#include "CommandListDialog.h"
#include "CommandLists.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "Fader.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "ListTable.h"
#include "Mixer.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "ShellCommandMenus.h"
#include "Song.h"
#include "TimePos.h"
#include "Track.h"
#include "VcaGroup.h"
#include "VcaStripView.h"

using namespace lmms;
using namespace lmms::gui;
using lmms::control::clipIdOf;
using lmms::control::trackIdOf;

class VcaStripViewTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		// The strip's Fader is a GuiApplication widget, so the real application is started over a throwaway home.
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		Engine::audioEngine()->audioDev()->stopProcessing();
		ControlRegistry::setReady(true);
		while (Engine::mixer()->numChannels() < 3) { Engine::mixer()->createChannel(); }
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void theStripsControlsAreTheGroupsOwnModels()
	{
		VcaGroup* group = Engine::mixer()->createVcaGroup(QStringLiteral("Keys"));
		group->addMember(1);
		VcaStripView strip(group);
		QCOMPARE(strip.caption(), QStringLiteral("Keys"));
		QCOMPARE(strip.fader()->model(), group->vcaModel());
		QCOMPARE(strip.muteButton()->model(), group->muteModel());
		QCOMPARE(strip.soloButton()->model(), group->soloModel());
		// Moving the strip's model is moving the group: the member reads the gain.
		group->vcaModel()->setValue(0.5f);
		Engine::mixer()->refreshGroups();
		QVERIFY(group->gain() < 1.0f);
		group->vcaModel()->setValue(1.0f);
		QVERIFY(Engine::mixer()->deleteVcaGroup(group->id()));
	}

	void theChannelMenuEditsMembershipThroughTheCommands()
	{
		Mixer* mixer = Engine::mixer();
		mixer->clearVcaGroups();
		const std::size_t before = mixer->vcaGroups().size();
		int changes = 0;
		QMenu menu;
		populateVcaMenu(&menu, 2, [&changes]() { ++changes; });
		QList<QAction*> entries;
		for (QAction* action : menu.actions()) { if (!action->isSeparator()) { entries.append(action); } }
		QCOMPARE(entries.size(), 1); // no group yet: only "New VCA group"
		entries.last()->trigger();
		QCOMPARE(mixer->vcaGroups().size(), before + 1);
		VcaGroup* made = mixer->vcaGroups().back();
		QVERIFY2(made->contains(2), "the new group does not hold the channel it was made from");
		QCOMPARE(changes, 1);

		// Reopened, the menu shows that group CHECKED; toggling it unassigns.
		QMenu again;
		populateVcaMenu(&again, 2, [&changes]() { ++changes; });
		QAction* member = again.actions().first();
		QVERIFY(member->isCheckable() && member->isChecked());
		member->trigger();
		QVERIFY2(!made->contains(2), "unticking the group did not unassign the channel");

		// And it was ONE recorded step: control.undo puts the member back.
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("control.undo")).ok);
		QVERIFY2(made->contains(2), "control.undo did not restore the membership the menu removed");
	}

	// new-p15-234: the channel menu's actions must resolve membership when TRIGGERED, not
	// when the menu was built. Another client (the control socket, undo, a second window)
	// can change membership while the menu is open; clicking the entry must then dispatch
	// the operation matching the CURRENT state, not the stale state captured at construction.
	void aMemberToggleFollowsMembershipAtTriggerTime()
	{
		Mixer* mixer = Engine::mixer();
		mixer->clearVcaGroups();
		VcaGroup* group = mixer->createVcaGroup(QStringLiteral("Keys"));
		QVERIFY(!group->contains(2));

		// Menu built while NOT a member (entry unchecked). Another client assigns the
		// channel before the click: the click must UNassign, not re-assign.
		QMenu assignedElsewhere;
		populateVcaMenu(&assignedElsewhere, 2, [] {});
		QAction* entry = assignedElsewhere.actions().first();
		QVERIFY(entry->isCheckable() && !entry->isChecked());
		QVERIFY(group->addMember(2));
		entry->trigger();
		QVERIFY2(!group->contains(2),
			"menu built unassigned then assigned elsewhere: clicking must unassign, not assign");

		// Menu built while a member (entry checked). Another client unassigns before the
		// click: the click must ASSIGN, not unassign.
		QVERIFY(group->addMember(2));
		QMenu unassignedElsewhere;
		populateVcaMenu(&unassignedElsewhere, 2, [] {});
		QAction* checked = unassignedElsewhere.actions().first();
		QVERIFY(checked->isCheckable() && checked->isChecked());
		QVERIFY(group->removeMember(2));
		checked->trigger();
		QVERIFY2(group->contains(2),
			"menu built assigned then unassigned elsewhere: clicking must assign, not unassign");

		// Proof shot of the widget this test drives: the channel's VCA menu as built, with
		// the entry reflecting the membership the toggle above left behind.
		QMenu proof;
		populateVcaMenu(&proof, 2, [] {});
		QVERIFY2(saveMenuProofPng(&proof, QStringLiteral("vca-menu-member-toggle.png")),
			"the proof screenshot was not written");
		mixer->clearVcaGroups();
	}

	// Q050-171: "New VCA group" is TWO command invocations (vca.create, then vca.assign), so it
	// is two undo steps - not the one step every other menu line takes. Held here because the
	// limitation note states it.
	void newVcaGroupIsCreateThenAssignTwoUndoSteps()
	{
		Mixer* mixer = Engine::mixer();
		mixer->clearVcaGroups();
		QMenu menu;
		populateVcaMenu(&menu, 2, [] {});
		menu.actions().last()->trigger();
		QCOMPARE(mixer->vcaGroups().size(), std::size_t{1});
		VcaGroup* made = mixer->vcaGroups().back();
		QVERIFY(made->contains(2));

		// First undo: the assignment (vca.assign) goes, the group stays.
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("control.undo")).ok);
		QCOMPARE(mixer->vcaGroups().size(), std::size_t{1});
		QVERIFY2(!made->contains(2), "the first undo removed the group instead of the assignment");
		// Second undo: the creation (vca.create) goes, the group is gone.
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("control.undo")).ok);
		QVERIFY2(mixer->vcaGroups().empty(), "the second undo did not remove the created group");
	}

	// Q050-171: Project tools ▸ Groups... is the list dialog over vca.* - rename, remove, the edit
	// set and the phase lock - and its "New Group..." is vca.create. The spec is checked, then the
	// dialog is DRIVEN: each action is run through the dialog (forms filled and submitted), and the
	// result is read back and undone through the same registered commands the socket offers.
	void theGroupsListOffersCreateEditSetAndPhaseLock()
	{
		const ListSpec spec = CommandLists::vcaGroups();
		QCOMPARE(spec.title, QStringLiteral("Groups"));
		QCOMPARE(spec.listId, QStringLiteral("vca.list"));
		QCOMPARE(spec.arrayKey, QStringLiteral("groups"));
		QCOMPARE(spec.columns, QStringList({QStringLiteral("id"), QStringLiteral("name"),
			QStringLiteral("gain"), QStringLiteral("muted"), QStringLiteral("soloed"),
			QStringLiteral("member_count"), QStringLiteral("member_names")}));
		const struct { const char* label; const char* id; } expected[] = {
			{"Rename...", "vca.rename"},
			{"Remove", "vca.remove"},
			{"Add Track to Edit Set...", "vca.track_add"},
			{"Remove Track from Edit Set...", "vca.track_remove"},
			{"Phase Lock On", "vca.set_phase_lock"},
			{"Phase Lock Off", "vca.set_phase_lock"}};
		QCOMPARE(spec.actions.size(), 6);
		for (int i = 0; i < 6; ++i)
		{
			QCOMPARE(spec.actions[i].label, QString::fromLatin1(expected[i].label));
			QCOMPARE(spec.actions[i].id, QString::fromLatin1(expected[i].id));
			QCOMPARE(spec.actions[i].fromRow.value(QStringLiteral("group")), QStringLiteral("id"));
			const ControlCommand* command = ControlRegistry::instance()->command(spec.actions[i].id);
			QVERIFY2(command != nullptr && command->group == QStringLiteral("vca"), expected[i].id);
		}
		// Phase Lock On and Off are ONE command with the argument fixed, so the row says which.
		QVERIFY(spec.actions[4].fixed.value(QStringLiteral("locked")).toBool());
		QVERIFY(!spec.actions[5].fixed.value(QStringLiteral("locked")).toBool());
		// The two edits ask (the track named in a form), Remove confirms, Rename asks.
		QVERIFY(spec.actions[0].ask && spec.actions[2].ask && spec.actions[3].ask);
		QVERIFY(spec.actions[1].confirm);
		QCOMPARE(spec.extras.size(), 1);
		QCOMPARE(spec.extras[0].label, QStringLiteral("New Group..."));
		QCOMPARE(spec.extras[0].call.id, QStringLiteral("vca.create"));

		// Opened from the menu entry the musician uses (Project tools ▸ Groups...).
		Mixer* mixer = Engine::mixer();
		mixer->clearVcaGroups();
		QMenu projectMenu;
		ShellCommandMenus::populateProject(&projectMenu);
		QAction* entry = actionNamed(&projectMenu, QStringLiteral("Groups..."));
		QVERIFY2(entry != nullptr, "Project tools has no Groups... entry");
		QCOMPARE(entry->property("controlCommand").toString(), QStringLiteral("vca.list"));
		entry->trigger();
		CommandListDialog* dialog = nullptr;
		for (QWidget* widget : QApplication::topLevelWidgets())
		{
			auto* found = qobject_cast<CommandListDialog*>(widget);
			if (found != nullptr && found->isVisible()) { dialog = found; }
		}
		QVERIFY2(dialog != nullptr, "Groups... opened no list dialog");
		QCOMPARE(dialog->rowCount(), 0);

		// "New Group..." is vca.create through its form: a name, submitted.
		QCOMPARE(dialog->runExtra(0).errorKind, ControlErrorKind::Busy);
		QVERIFY(fillAndSubmit(dialog, {{QStringLiteral("name"), QStringLiteral("Strings")}}).ok);
		QCOMPARE(mixer->vcaGroups().size(), std::size_t{1});
		VcaGroup* group = mixer->vcaGroups().back();
		QCOMPARE(group->name(), QStringLiteral("Strings"));
		QCOMPARE(dialog->rowCount(), 1);  // the list was read again
		QCOMPARE(dialog->row(0).value(QStringLiteral("name")).toString(), QStringLiteral("Strings"));

		// Rename... asks for the name (the group's id comes from the row); one undo restores it.
		QCOMPARE(dialog->runAction(0, 0).errorKind, ControlErrorKind::Busy);
		QVERIFY(fillAndSubmit(dialog, {{QStringLiteral("name"), QStringLiteral("Brass")}}).ok);
		QCOMPARE(group->name(), QStringLiteral("Brass"));
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("control.undo")).ok);
		QCOMPARE(group->name(), QStringLiteral("Strings"));

		// Add Track to Edit Set... names the track in its form; Remove Track... takes it out again.
		SampleTrack* member = newSampleTrack();
		QVERIFY(member != nullptr);
		const QString track = trackIdOf(member);
		QCOMPARE(dialog->runAction(0, 2).errorKind, ControlErrorKind::Busy);
		QVERIFY(fillAndSubmit(dialog, {{QStringLiteral("track"), track}}).ok);
		QCOMPARE(group->editTracks().size(), std::size_t{1});
		QCOMPARE(dialog->runAction(0, 3).errorKind, ControlErrorKind::Busy);
		QVERIFY(fillAndSubmit(dialog, {{QStringLiteral("track"), track}}).ok);
		QVERIFY(group->editTracks().empty());
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("control.undo")).ok);  // the removal, one step
		QCOMPARE(group->editTracks().size(), std::size_t{1});

		// Phase Lock Off / On run at once (no form: both arguments are known) and are one step each.
		QVERIFY(group->isPhaseLocked());
		QVERIFY(dialog->runAction(0, 5).ok);
		QVERIFY2(!group->isPhaseLocked(), "Phase Lock Off left the group locked");
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("control.undo")).ok);
		QVERIFY2(group->isPhaseLocked(), "control.undo did not restore the phase lock");
		QVERIFY(dialog->runAction(0, 5).ok);
		QVERIFY(dialog->runAction(0, 4).ok);
		QVERIFY(group->isPhaseLocked());

		dialog->close();
		mixer->clearVcaGroups();
	}

	// gui-1201: the Groups list showed the group and its member COUNT but never a member's name.
	// The row must say who is in the group - the channel's own name, as the mixer strip shows it.
	void theGroupsListNamesEachMember()
	{
		const QString member = QStringLiteral("Lead Vox");
		VcaGroup* group = groupOverChannelTwo(member);
		QVERIFY2(group != nullptr, "the channel menu did not create a group holding the channel");
		QVERIFY2(CommandLists::vcaGroups().columns.contains(QStringLiteral("member_names")),
			"the Groups list has no column naming its members");
		CommandListDialog* dialog = openGroupsList();
		QVERIFY2(dialog != nullptr, "Project tools > Groups... opened no list dialog");
		QCOMPARE(dialog->rowCount(), 1);
		QCOMPARE(membersCell(dialog), member);
		QVERIFY2(saveProofPng(dialog, QStringLiteral("groups-list-members.png")), "the proof screenshot was not written");
		dialog->close();
		Engine::mixer()->clearVcaGroups();
	}

	// The same column follows membership: a channel that leaves the group leaves the row's cell,
	// while the group's own row stays.
	void theGroupsListDropsTheNameOfAChannelThatLeaves()
	{
		VcaGroup* group = groupOverChannelTwo(QStringLiteral("Pad"));
		QVERIFY2(group != nullptr, "the channel menu did not create a group holding the channel");
		CommandListDialog* dialog = openGroupsList();
		QVERIFY2(dialog != nullptr, "Project tools > Groups... opened no list dialog");
		QCOMPARE(membersCell(dialog), QStringLiteral("Pad"));

		// The channel's VCA submenu unticks the group: the group stays, its member list empties.
		QVERIFY2(unassignFromChannelMenu(), "the channel's VCA submenu does not show the channel as a member");
		QVERIFY2(group->members().empty(), "unticking the group did not unassign the channel");
		QVERIFY2(clickRefresh(dialog), "the list has no Refresh button");
		QCOMPARE(membersCell(dialog), QString());
		dialog->close();
		Engine::mixer()->clearVcaGroups();
		QVERIFY(renameChannelTwo(QStringLiteral("Channel 2")));
	}

	// Q050-171: the Inspector's Clip menu carries Move With Edit Group..., the vca.edit_move form.
	// Triggered from the menu, the form is filled and submitted: every track of the group's edit
	// set moves by the anchor's delta, and ONE control.undo puts them all back.
	void theClipsMenuCarriesMoveWithEditGroup()
	{
		Mixer* mixer = Engine::mixer();
		mixer->clearVcaGroups();
		SampleTrack* first = newSampleTrack();
		SampleTrack* second = newSampleTrack();
		QVERIFY(first != nullptr && second != nullptr);
		SampleClip* anchor = newClipAt(first, 1000, 500);
		SampleClip* partner = newClipAt(second, 1000, 500);
		QVERIFY(anchor != nullptr && partner != nullptr);
		const QString group = createAndFill(QStringLiteral("Take"), {first, second});

		QMenu menu;
		ShellCommandMenus::populateClip(&menu, anchor);
		QAction* move = nullptr;
		for (QAction* action : menu.actions())
		{
			if (action->property("controlCommand").toString() == QStringLiteral("vca.edit_move")) { move = action; }
		}
		QVERIFY2(move != nullptr, "the Clip menu has no Move With Edit Group entry");
		QVERIFY2(move->isEnabled(), "Move With Edit Group is disabled while its command is registered");
		QVERIFY(move->text().contains(QStringLiteral("Move With Edit Group")));
		QVERIFY(ControlRegistry::instance()->hasCommand(QStringLiteral("vca.edit_move")));

		move->trigger();
		CommandForm* form = visibleForm(nullptr);
		QVERIFY2(form != nullptr, "Move With Edit Group... opened no form");
		QVERIFY(form->fields().contains(QStringLiteral("group")));
		// The form starts from where the clip is; a submission without a group is refused, not run.
		QJsonObject args;
		QString error;
		QVERIFY(!form->collect(&args, &error));
		QVERIFY(form->setField(QStringLiteral("group"), group));
		QVERIFY(form->setField(QStringLiteral("position"), 1500));
		QVERIFY2(form->collect(&args, &error), qPrintable(error));
		QCOMPARE(args.value(QStringLiteral("clip")).toString(), clipIdOf(anchor));
		form->accept();
		const ControlResult moved = form->result();
		QVERIFY2(moved.ok, qPrintable(moved.errorMessage));
		QCOMPARE(moved.result.value(QStringLiteral("moved_count")).toInt(), 2);
		QCOMPARE(moved.result.value(QStringLiteral("delta")).toInt(), 500);
		QCOMPARE(static_cast<int>(anchor->startPosition()), 1500);
		QCOMPARE(static_cast<int>(partner->startPosition()), 1500);

		// ONE recorded step: control.undo puts both clips back.
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("control.undo")).ok);
		QCOMPARE(static_cast<int>(anchor->startPosition()), 1000);
		QCOMPARE(static_cast<int>(partner->startPosition()), 1000);
		mixer->clearVcaGroups();
	}

	// Q050-171: the limitation note and the Groups list's header comment must keep matching the
	// interface they describe. Every row action and extra the real ListSpec carries is named in the
	// note, so a menu line added or renamed without the note fails here; the pre-M3.7 "no
	// interface" sentence may appear only after the heading that dates it as history.
	void theLimitationNoteAndHeaderMatchTheInterface()
	{
		const QString raw = readSource(QStringLiteral("docs/KNOWN-LIMITATIONS.md"));
		const QString note = QString(raw).replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral(" "));  // wrapped lines read as one
		const QString header = readSource(QStringLiteral("include/CommandLists.h"));
		QVERIFY2(!raw.isEmpty(), "docs/KNOWN-LIMITATIONS.md is not reachable from the build directory");
		QVERIFY2(!header.isEmpty(), "include/CommandLists.h is not reachable from the build directory");

		const qsizetype history = note.indexOf(QStringLiteral("The pre-M3.7 record"));
		QVERIFY2(history >= 0, "the note does not label the pre-M3.7 claim as history");
		const qsizetype stale = note.indexOf(QStringLiteral("nothing in the interface created a group"));
		QVERIFY2(stale > history, "the stale no-interface claim is not confined to the historical record");
		QVERIFY2(!note.contains(QStringLiteral("nothing in the interface creates a group")),
			"the note still states the no-interface claim in the present tense");
		const qsizetype current = note.indexOf(QStringLiteral("A VCA group's mix half and its main edit-half gestures are in the interface"));
		QVERIFY2(current >= 0 && current < history, "the current interface description does not come before the history");

		// The surfaces the note names, and the corrected undo wording.
		for (const char* entry : {"**VCA group** submenu", "**New VCA group**", "**Project tools ▸ Groups...**",
				"Colour a Group's Channels...", "**Move With Edit Group...**", "two recorded undo steps"})
		{
			QVERIFY2(note.contains(QString::fromUtf8(entry)), entry);
		}
		// Every action of the Groups list, by label, and its "New Group..." extra.
		const ListSpec spec = CommandLists::vcaGroups();
		for (const RowAction& action : spec.actions)
		{
			QVERIFY2(note.contains(action.label), qPrintable(QStringLiteral("the note never names the Groups action ") + action.label));
		}
		QVERIFY2(note.contains(spec.extras.at(0).label), "the note never names the Groups list's New Group...");
		// The limits it keeps: socket-only phase-locked edits, the unshared membership form, the
		// deleted track that stays in the set, and the edits the lock does not carry.
		for (const char* limit : {"vca.edit_split", "also: true", "missing_tracks", "clip.delete"})
		{
			QVERIFY2(note.contains(QString::fromUtf8(limit)), limit);
		}

		// The header comment above vcaGroups() names the whole spec, not only rename/remove/create.
		const qsizetype declaration = header.indexOf(QStringLiteral("ListSpec vcaGroups();"));
		QVERIFY(declaration > 0);
		const QString comment = header.left(declaration).right(300);
		QVERIFY2(comment.contains(QStringLiteral("edit set")) && comment.contains(QStringLiteral("phase lock")),
			"include/CommandLists.h's vcaGroups() comment leaves out the edit set and the phase lock");
	}

	void theStripsMenuChoosesLinksAndNestingThroughTheCommands()
	{
		Mixer* mixer = Engine::mixer();
		mixer->clearVcaGroups();
		VcaGroup* outer = mixer->createVcaGroup(QStringLiteral("Outer"));
		VcaGroup* inner = mixer->createVcaGroup(QStringLiteral("Inner"));
		VcaGroup* other = mixer->createVcaGroup(QStringLiteral("Other"));
		VcaStripView strip(inner);
		QCOMPARE(strip.groupId(), inner->id());
		QVERIFY(strip.fader() != nullptr);
		QVERIFY(strip.muteButton() != nullptr && strip.soloButton() != nullptr);

		QMenu menu;
		strip.fillMenu(&menu);
		QMenu* links = menuNamed(&menu, QStringLiteral("Links"));
		QMenu* putInside = menuNamed(&menu, QStringLiteral("Put Inside"));
		QVERIFY(links != nullptr && putInside != nullptr);
		QCOMPARE(links->actions().size(), 4);
		for (QAction* action : links->actions()) { QVERIFY(action->isCheckable()); }

		// Mute is linked from the start; unticking it is one recorded vca.set_links.
		QAction* mute = actionNamed(links, QStringLiteral("Mute"));
		QVERIFY(mute->isChecked() == inner->linksMute());
		const bool before = inner->linksMute();
		mute->setChecked(!before);
		QCOMPARE(inner->linksMute(), !before);
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("control.undo")).ok);
		QCOMPARE(inner->linksMute(), before);

		// "No Group" is checked while the group sits at the top; choosing another nests it there.
		QAction* none = actionNamed(putInside, QStringLiteral("No Group"));
		QVERIFY(none->isChecked());
		QVERIFY(actionNamed(putInside, QStringLiteral("Inner")) == nullptr);  // never offered as its own parent
		actionNamed(putInside, QStringLiteral("Outer"))->trigger();
		QCOMPARE(inner->parentId(), outer->id());

		// Reopened: Outer is checked, and Outer itself - inside Inner's tree now - cannot take Inner as a parent.
		QMenu again;
		strip.fillMenu(&again);
		QMenu* insideAgain = menuNamed(&again, QStringLiteral("Put Inside"));
		QVERIFY(actionNamed(insideAgain, QStringLiteral("Outer"))->isChecked());
		VcaStripView outerStrip(outer);
		QMenu outerMenu;
		outerStrip.fillMenu(&outerMenu);
		QAction* loop = actionNamed(menuNamed(&outerMenu, QStringLiteral("Put Inside")), QStringLiteral("Inner"));
		QVERIFY(loop != nullptr);
		QVERIFY2(!loop->isEnabled(), "a group was offered a parent that sits inside it");
		QVERIFY(!loop->toolTip().isEmpty());
		QVERIFY(actionNamed(menuNamed(&outerMenu, QStringLiteral("Put Inside")), QStringLiteral("Other"))->isEnabled());

		// No Group puts it back at the top.
		actionNamed(menuNamed(&again, QStringLiteral("Put Inside")), QStringLiteral("No Group"))->trigger();
		QCOMPARE(inner->parentId(), VcaGroup::NoParent);
		QVERIFY(mixer->deleteVcaGroup(other->id()));
		mixer->clearVcaGroups();
	}

	void aStripWhoseGroupIsRemovedRetiresAtOnce()
	{
		Mixer* mixer = Engine::mixer();
		mixer->clearVcaGroups();
		VcaGroup* group = mixer->createVcaGroup(QStringLiteral("Doomed"));
		QPointer<VcaStripView> strip = new VcaStripView(group);
		strip->show();
		QVERIFY(strip->isVisible());
		QVERIFY(mixer->deleteVcaGroup(group->id()));
		QVERIFY2(!strip->isVisible(), "the strip stayed up over freed models");
		// Held as a QPointer from the start: rebuilding one from the raw pointer after deleteLater() ran reads freed memory.
		QTRY_VERIFY(strip.isNull());  // deleteLater() ran
	}

	void theContextMenuEventOpensTheSameMenu()
	{
		Mixer* mixer = Engine::mixer();
		mixer->clearVcaGroups();
		VcaGroup* group = mixer->createVcaGroup(QStringLiteral("Keys"));
		VcaStripView strip(group);
		strip.show();
		bool sawLinks = false;
		closePopupWhenUp(&sawLinks);
		QContextMenuEvent event(QContextMenuEvent::Mouse, QPoint(4, 4), strip.mapToGlobal(QPoint(4, 4)));
		QApplication::sendEvent(&strip, &event);
		QVERIFY2(sawLinks, "the right-click did not open the strip's menu");
		mixer->clearVcaGroups();
	}

	// new-p15-233: contextMenuEvent runs QMenu::exec(), a nested event loop. A strip
	// destroyed during that loop must leave the menu's lifetime independent of the strip:
	// the strip closes the parentless popup as it goes away, exec() unwinds, and only then
	// is the menu deleted. The zero-delay timer runs inside exec()'s loop, saves the open
	// frame, deletes the strip (directly, or through vca.remove's deleteLater path) and
	// saves the post-deletion frame while still inside that loop.
	void deletingTheStripWhileItsContextMenuIsOpenClosesTheMenu()
	{
		const MenuDeletionOutcome out = driveStripMenuDeletion(true, QStringLiteral("strip-menu-direct"));
		QVERIFY2(out.sawMenu, "the right-click did not open the strip's menu");
		QVERIFY2(out.menuOpen, "the popup was not visible before the strip was deleted");
		QVERIFY2(out.stripGoneInLoop, "the strip survived direct deletion inside the menu loop");
		QVERIFY2(out.menuAliveAndClosedInLoop,
			"the strip must close the parentless menu, not delete it while exec() is running");
		QVERIFY2(!out.popupUpInLoop, "the popup was still active after the strip was deleted");
		QVERIFY2(out.stripGoneAfter, "the strip survived the context-menu event");
		QVERIFY2(out.popupGoneAfter, "the menu was not deleted after exec() returned");
		QVERIFY2(!out.popupUpAfter, "a popup was still active after exec() returned");
	}

	void removingTheGroupWhileTheStripMenuIsOpenDoesNotDeleteTheMenuTwice()
	{
		const MenuDeletionOutcome out = driveStripMenuDeletion(false, QStringLiteral("strip-menu-remove"));
		QVERIFY2(out.sawMenu, "the right-click did not open the strip's menu");
		QVERIFY2(out.menuOpen, "the popup was not visible before vca.remove");
		QVERIFY2(out.removed, "vca.remove failed inside the menu loop");
		QVERIFY2(out.stripGoneInLoop, "deleteLater() did not retire the strip inside the menu loop");
		QVERIFY2(out.menuAliveAndClosedInLoop,
			"vca.remove's retirement must close the parentless menu, not delete it while exec() is running");
		QVERIFY2(!out.popupUpInLoop, "the popup was still active after vca.remove retired the strip");
		QVERIFY2(out.stripGoneAfter, "the strip survived its group's removal");
		QVERIFY2(out.popupGoneAfter, "the menu was not deleted after exec() returned");
		QVERIFY2(!out.popupUpAfter, "a popup was still active after exec() returned");
		QVERIFY2(out.groupsEmpty, "the removed VCA group is still listed");
	}

private:
	struct MenuDeletionOutcome
	{
		bool sawMenu = false;
		bool menuOpen = false;
		bool removed = true;
		bool stripGoneInLoop = false;
		bool menuAliveAndClosedInLoop = false;
		bool popupUpInLoop = false;
		bool stripGoneAfter = false;
		bool popupGoneAfter = false;
		bool popupUpAfter = false;
		bool groupsEmpty = false;
	};

	MenuDeletionOutcome driveStripMenuDeletion(bool directDelete, const QString& proofStem)
	{
		MenuDeletionOutcome out;
		Mixer* mixer = Engine::mixer();
		mixer->clearVcaGroups();
		VcaGroup* group = mixer->createVcaGroup(QStringLiteral("Doomed"));
		const int groupId = group->id();
		QWidget host;
		host.setFixedSize(240, 340);
		host.setAutoFillBackground(true);
		QPointer<VcaStripView> strip = new VcaStripView(group, &host);
		strip->setGeometry(20, 20, 180, 300);
		host.show();
		QPointer<QWidget> popup;
		QTimer::singleShot(0, [&, groupId, directDelete] {
			popup = QApplication::activePopupWidget();
			out.sawMenu = !popup.isNull();
			if (!out.sawMenu) { return; }
			out.menuOpen = popup->isVisible();
			saveStripMenuScreen(proofStem + QStringLiteral("-1-open"));
			if (directDelete)
			{
				// MixerView::refreshVcaStrips delete()s strips synchronously (MixerView.cpp:622).
				delete strip.data();
			}
			else
			{
				out.removed = ControlRegistry::instance()->invoke(QStringLiteral("vca.remove"),
					{{QStringLiteral("group"), QStringLiteral("vca-%1").arg(groupId)}}).ok;
				// vca.remove retires the strip via the model's destroyed -> deleteLater().
				QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
			}
			out.stripGoneInLoop = strip.isNull();
			out.menuAliveAndClosedInLoop = !popup.isNull() && !popup->isVisible();
			out.popupUpInLoop = QApplication::activePopupWidget() != nullptr;
			saveStripMenuScreen(proofStem + QStringLiteral("-2-closed"));
		});
		QContextMenuEvent event(QContextMenuEvent::Mouse, QPoint(4, 4), strip->mapToGlobal(QPoint(4, 4)));
		QApplication::sendEvent(strip.data(), &event);
		out.stripGoneAfter = strip.isNull();
		out.popupGoneAfter = popup.isNull();
		out.popupUpAfter = QApplication::activePopupWidget() != nullptr;
		out.groupsEmpty = mixer->vcaGroups().empty();
		mixer->clearVcaGroups();
		return out;
	}

	//! With STRIP_MENU_PROOF_DIR set, the whole offscreen screen is saved as @a stem.png:
	//! the frame inside the menu's nested loop shows the strip and popup before deletion,
	//! then the host with the strip gone and the popup closed after deletion.
	static void saveStripMenuScreen(const QString& stem)
	{
		const QString dir = qEnvironmentVariable("STRIP_MENU_PROOF_DIR");
		if (dir.isEmpty()) { return; }
		QCoreApplication::processEvents();
		QGuiApplication::sync();
		const QPixmap shot = QGuiApplication::primaryScreen()->grabWindow(0);
		if (!shot.isNull()) { shot.save(dir + QLatin1Char('/') + stem + QStringLiteral(".png")); }
	}
	//! A file of the source tree (the test binary runs from <build>/tests), or empty when it is not reachable.
	static QString readSource(const QString& relative)
	{
		for (const char* up : {"/../../", "/../../../"})
		{
			QFile file(QCoreApplication::applicationDirPath() + QString::fromLatin1(up) + relative);
			if (file.open(QIODevice::ReadOnly | QIODevice::Text)) { return QString::fromUtf8(file.readAll()); }
		}
		return QString();
	}

	//! A sample track in the song.
	static SampleTrack* newSampleTrack()
	{
		return dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
	}

	//! A clip of @a length ticks at @a position on @a track.
	static SampleClip* newClipAt(SampleTrack* track, int position, int length)
	{
		auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(position)));
		if (clip != nullptr) { clip->changeLength(TimePos(length)); }
		return clip;
	}

	//! A group made and filled the way an agent would: vca.create, then vca.track_add per track.
	static QString createAndFill(const QString& name, const QList<SampleTrack*>& tracks)
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QString group = registry->invoke(QStringLiteral("vca.create"), {{QStringLiteral("name"), name}})
			.result.value(QStringLiteral("group")).toString();
		for (SampleTrack* track : tracks)
		{
			registry->invoke(QStringLiteral("vca.track_add"),
				{{QStringLiteral("group"), group}, {QStringLiteral("track"), trackIdOf(track)}});
		}
		return group;
	}

	//! The newest form still on screen under @a parent (anywhere when null), or nullptr.
	static CommandForm* visibleForm(QWidget* parent)
	{
		CommandForm* found = nullptr;
		const QList<CommandForm*> forms = parent != nullptr ? parent->findChildren<CommandForm*>() : allForms();
		for (CommandForm* form : forms) { if (form->isVisible()) { found = form; } }
		return found;
	}

	static QList<CommandForm*> allForms()
	{
		QList<CommandForm*> forms;
		for (QWidget* widget : QApplication::allWidgets())
		{
			if (auto* form = qobject_cast<CommandForm*>(widget)) { forms.append(form); }
		}
		return forms;
	}

	//! The form the last form-asking action opened under @a dialog, filled with @a fields and submitted.
	static ControlResult fillAndSubmit(QWidget* dialog, const QJsonObject& fields)
	{
		CommandForm* form = visibleForm(dialog);
		if (form == nullptr) { return ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("no form opened")); }
		for (auto it = fields.begin(); it != fields.end(); ++it)
		{
			if (!form->setField(it.key(), it.value())) { return ControlResult::failure(ControlErrorKind::InvalidArgs, it.key()); }
		}
		form->accept();
		return form->result();
	}

	//! Once the strip's menu is up (it is shown inside exec(), so it is polled for, not waited a fixed time), notes
	//! whether it carries the Links submenu and closes it.
	static void closePopupWhenUp(bool* sawLinks, int triesLeft = 200)
	{
		QTimer::singleShot(10, [sawLinks, triesLeft] {
			auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
			if (menu == nullptr)
			{
				if (triesLeft > 0) { closePopupWhenUp(sawLinks, triesLeft - 1); }
				return;
			}
			*sawLinks = menuNamed(menu, QStringLiteral("Links")) != nullptr;
			menu->close();
		});
	}

	static QMenu* menuNamed(QMenu* menu, const QString& name)
	{
		QAction* action = actionNamed(menu, name);
		return action != nullptr ? action->menu() : nullptr;
	}

	static QAction* actionNamed(QMenu* menu, const QString& name)
	{
		for (QAction* action : menu->actions())
		{
			if (action->text() == name) { return action; }
		}
		return nullptr;
	}

	//! Mixer channel 2 named @a name through the registered command (the name the strip shows).
	static bool renameChannelTwo(const QString& name)
	{
		MixerChannel* channel = Engine::mixer()->mixerChannel(2);
		if (channel == nullptr) { return false; }
		return ControlRegistry::instance()->invoke(QStringLiteral("mixer.rename_channel"),
			{{QStringLiteral("channel"), control::channelIdOf(channel)}, {QStringLiteral("name"), name}}).ok;
	}

	//! The group channel 2's own VCA submenu makes ("New VCA group"), or nullptr.
	static VcaGroup* groupOverChannelTwo(const QString& channelName)
	{
		Engine::mixer()->clearVcaGroups();
		if (!renameChannelTwo(channelName)) { return nullptr; }
		QMenu menu;
		populateVcaMenu(&menu, 2, [] {});
		menu.actions().last()->trigger();
		return Engine::mixer()->vcaGroups().empty() ? nullptr : Engine::mixer()->vcaGroups().back();
	}

	//! Project tools > Groups..., the menu entry the musician opens, and the dialog it shows.
	static CommandListDialog* openGroupsList()
	{
		QMenu projectMenu;
		ShellCommandMenus::populateProject(&projectMenu);
		QAction* entry = actionNamed(&projectMenu, QStringLiteral("Groups..."));
		if (entry == nullptr) { return nullptr; }
		entry->trigger();
		for (QWidget* widget : QApplication::topLevelWidgets())
		{
			auto* dialog = qobject_cast<CommandListDialog*>(widget);
			if (dialog != nullptr && dialog->isVisible()) { return dialog; }
		}
		return nullptr;
	}

	//! The text row 0 draws in the Groups list's member-names column (the cell the musician reads).
	static QString membersCell(CommandListDialog* dialog)
	{
		const int column = CommandLists::vcaGroups().columns.indexOf(QStringLiteral("member_names"));
		QTableWidgetItem* cell = column < 0 ? nullptr : dialog->table()->item(0, column);
		return cell != nullptr ? cell->text()
			: (column < 0 ? QStringLiteral("<no members column>") : QStringLiteral("<no cell>"));
	}

	//! Untick the group in channel 2's own VCA submenu (the menu edit); false when the menu does not offer it.
	static bool unassignFromChannelMenu()
	{
		QMenu menu;
		populateVcaMenu(&menu, 2, [] {});
		QAction* assigned = menu.actions().isEmpty() ? nullptr : menu.actions().first();
		if (assigned == nullptr || !assigned->isCheckable() || !assigned->isChecked()) { return false; }
		assigned->trigger();
		return true;
	}

	//! The list's own Refresh button, clicked: the dialog re-reads vca.list.
	static bool clickRefresh(CommandListDialog* dialog)
	{
		for (QPushButton* button : dialog->findChildren<QPushButton*>())
		{
			if (button->text() == QStringLiteral("Refresh")) { button->click(); return true; }
		}
		return false;
	}

	//! With GROUPS_LIST_PROOF_DIR set, the dialog as it is drawn is written there as @a name (the run's
	//! screenshot of the entry point it drove); without it the test writes nothing and still passes.
	static bool saveProofPng(QWidget* dialog, const QString& name)
	{
		const QString dir = qEnvironmentVariable("GROUPS_LIST_PROOF_DIR");
		if (dir.isEmpty()) { return true; }
		dialog->resize(1100, 420);  // every column, its title and the member names in one image
		QCoreApplication::processEvents();
		return dialog->grab().save(dir + QLatin1Char('/') + name);
	}

	//! new-p15-234 proof shot: with VCA_MENU_PROOF_DIR set, @a widget as drawn is written there as
	//! @a name (the channel's VCA menu after the trigger-time toggle); without it a no-op.
	static bool saveMenuProofPng(QWidget* widget, const QString& name)
	{
		const QString dir = qEnvironmentVariable("VCA_MENU_PROOF_DIR");
		if (dir.isEmpty()) { return true; }
		widget->show();
		QCoreApplication::processEvents();
		return widget->grab().save(dir + QLatin1Char('/') + name);
	}

	QTemporaryDir m_home;
};

QTEST_MAIN(VcaStripViewTest)
#include "VcaStripViewTest.moc"
