/*
 * VcaStripView.cpp - M3.7: a VCA group's own strip in the mixer, and the channel's VCA menu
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

#include "VcaStripView.h"

#include <QAction>
#include <QContextMenuEvent>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QPointer>
#include <QVBoxLayout>

#include "AutomatableButton.h"
#include "ControlMixerSupport.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "Fader.h"
#include "Mixer.h"
#include "MixerGroups.h"
#include "MixerStripTags.h"
#include "VcaGroup.h"

namespace lmms::gui
{

VcaStripView::VcaStripView(VcaGroup* group, QWidget* parent) :
	QWidget(parent),
	m_groupId(group->id())
{
	setObjectName(QStringLiteral("vcaStrip"));
	setAccessibleName(tr("VCA group %1").arg(group->name()));
	setAccessibleDescription(tr("Scales every member channel's level together; the members' own "
		"faders do not move."));
	setToolTip(tr("VCA %1 - %n member channel(s)", nullptr, static_cast<int>(group->members().size()))
		.arg(group->name()));

	m_name = new QLabel(group->name(), this);
	m_name->setAlignment(Qt::AlignHCenter);
	m_name->setWordWrap(true);
	m_name->setFixedWidth(64);
	m_name->setAccessibleName(tr("VCA name"));

	auto* members = new QLabel(tr("%n ch", nullptr, static_cast<int>(group->members().size())), this);
	members->setAlignment(Qt::AlignHCenter);
	members->setAccessibleName(tr("Member count"));

	m_mute = new AutomatableButton(this, tr("Mute"));
	m_mute->setObjectName(QStringLiteral("btn-mute"));
	m_mute->setToolTip(tr("Mute every member of this VCA group"));
	m_mute->setCheckable(true);
	m_mute->setModel(group->muteModel());

	m_solo = new AutomatableButton(this, tr("Solo"));
	m_solo->setObjectName(QStringLiteral("btn-solo"));
	m_solo->setToolTip(tr("Solo this VCA group's members"));
	m_solo->setCheckable(true);
	m_solo->setModel(group->soloModel());

	m_fader = new Fader(group->vcaModel(), tr("VCA %1").arg(group->name()), this);

	auto* layout = new QVBoxLayout(this);
	layout->setContentsMargins(4, 4, 4, 4);
	layout->setSpacing(2);
	// 0.5.0 theme 16: the same type badge as the channel strips (MixerStripTags.h).
	layout->addWidget(mixerstriptags::makeBadge(this, tr("VCA")), 0, Qt::AlignHCenter);
	layout->addWidget(m_name, 0, Qt::AlignHCenter);
	layout->addWidget(members, 0, Qt::AlignHCenter);
	layout->addWidget(m_solo, 0, Qt::AlignHCenter);
	layout->addWidget(m_mute, 0, Qt::AlignHCenter);
	layout->addWidget(m_fader, 1, Qt::AlignHCenter);

	// A removed group (vca.remove, an undo) frees these models before the mixer's next sync
	// rebuilds the strips - MixerView polls every 500 ms - and a repaint in between read the
	// freed fader model: a SIGSEGV in Fader::calculateKnobPosYFromModel, ~1 run in 12 of
	// control-vca-commands.py (BUGS_FOUND 11.12). The strip retires the moment the fader goes.
	connect(group->vcaModel(), &QObject::destroyed, this, [this] {
		hide();
		deleteLater();
	});
}

QString VcaStripView::caption() const
{
	return m_name->text();
}

void VcaStripView::fillMenu(QMenu* menu)
{
	Mixer* mixer = Engine::mixer();
	VcaGroup* group = mixer->vcaGroup(m_groupId);
	if (group == nullptr) { return; }
	const QString id = QStringLiteral("vca-%1").arg(m_groupId);
	QMenu* links = menu->addMenu(tr("Links"));
	links->setToolTipsVisible(true);
	const struct { QString text; const char* key; bool on; QString tip; } options[] = {
		{tr("Level"), "gain", group->linksGain(), tr("This group's fader scales its members' level")},
		{tr("Mute"), "mute", group->linksMute(), tr("This group's Mute mutes its members")},
		{tr("Solo"), "solo", group->linksSolo(), tr("This group's Solo solos its members")},
		{tr("Suspend All"), "suspended", group->isSuspended(), tr("Turn the level, mute and solo links off for now, keeping their choices")}};
	for (const auto& option : options)
	{
		QAction* action = links->addAction(option.text);
		action->setToolTip(option.tip);
		action->setCheckable(true);
		action->setChecked(option.on);
		action->setData(QStringLiteral("vca.set_links"));
		const QString key = QLatin1String(option.key);
		connect(action, &QAction::toggled, this, [id, key](bool on) {
			ControlRegistry::instance()->invoke(QStringLiteral("vca.set_links"), {{QStringLiteral("group"), id}, {key, on}});
		});
	}
	QMenu* inside = menu->addMenu(tr("Put Inside"));
	inside->setToolTipsVisible(true);
	const auto putIn = [this, id, inside](const QString& text, const QString& parent, bool checked) {
		QAction* action = inside->addAction(text);
		action->setCheckable(true);
		action->setChecked(checked);
		action->setData(QStringLiteral("vca.set_parent"));
		connect(action, &QAction::triggered, this, [id, parent] {
			ControlRegistry::instance()->invoke(QStringLiteral("vca.set_parent"), {{QStringLiteral("group"), id}, {QStringLiteral("parent"), parent}});
		});
		return action;
	};
	putIn(tr("No Group"), QString(), group->parentId() == VcaGroup::NoParent);  // group 0 is a group (review L20 #1)
	for (const VcaGroup* other : mixer->vcaGroups())
	{
		if (other->id() == m_groupId) { continue; }
		QAction* action = putIn(other->name(), QStringLiteral("vca-%1").arg(other->id()), group->parentId() == other->id());
		// vca.set_parent refuses a loop (a parent that is already inside this group) or nesting past the limit:
		// such a parent is offered disabled, with the reason, instead of refused unseen.
		if (wouldLoop(*mixer, m_groupId, other->id()))
		{
			action->setEnabled(false);
			action->setToolTip(tr("%1 is inside this group, or nesting here goes deeper than %2 levels").arg(other->name()).arg(MaxGroupDepth));
		}
	}
}

void VcaStripView::contextMenuEvent(QContextMenuEvent* event)
{
	// exec() runs a nested event loop: a strip destroyed meanwhile (its group removed,
	// or MixerView's refresh deleting it) must not take the open menu down with it.
	// The menu is parentless and held by a QPointer; the strip's destroyed signal closes
	// it so exec() unwinds, and the menu is deleted after exec only if still alive.
	// Actions connect with `this` as receiver, so they auto-disconnect with the strip.
	QPointer<QMenu> owned = new QMenu();
	fillMenu(owned.data());
	connect(this, &QObject::destroyed, owned.data(), &QMenu::close);
	owned->exec(event->globalPos());
	delete owned.data();  // null if the menu was already deleted while exec ran
}




namespace
{

//! Invoke one command and run @a changed after it (the channel menu's one dispatch seam).
using VcaMenuRun = std::function<void(const QString&, const QJsonObject&)>;

VcaMenuRun makeMenuRun(std::function<void()> changed)
{
	return [changed](const QString& id, const QJsonObject& args) {
		ControlRegistry::instance()->invoke(id, args);
		if (changed) { changed(); }
	};
}

//! The live membership of the channel a menu entry names, at TRIGGER time:
//! 1 = a live member (unassign), 0 = not a member but both endpoints exist (assign),
//! -1 = an endpoint is gone (a removed group or channel cannot be toggled; the click
//! is then a no-op, never a stale dispatch).
int liveMembershipState(int groupNumericId, const QString& channelId)
{
	Mixer* liveMixer = Engine::mixer();
	if (liveMixer == nullptr) { return -1; }
	VcaGroup* liveGroup = liveMixer->vcaGroup(groupNumericId);
	if (liveGroup == nullptr) { return -1; }
	ControlResult channelError;
	MixerChannel* liveChannel = control::resolveMixerChannel(channelId, &channelError);
	if (liveChannel == nullptr) { return -1; }
	return liveGroup->contains(static_cast<mix_ch_t>(liveChannel->index())) ? 1 : 0;
}

//! One group's checkable entry: checked now, and toggled by LIVE membership when fired
//! (another client can change it while the menu is open; new-p15-234).
void addVcaToggleEntry(QMenu* menu, VcaGroup* group, mix_ch_t channelIndex,
	const QString& channelId, const VcaMenuRun& run)
{
	QAction* entry = menu->addAction(group->name());
	entry->setCheckable(true);
	entry->setChecked(group->contains(channelIndex));  // a channel can be in several groups (review L20 #2)
	const int groupNumericId = group->id();
	const QString groupId = QStringLiteral("vca-%1").arg(groupNumericId);
	QObject::connect(entry, &QAction::triggered, menu, [run, groupId, channelId, groupNumericId]() {
		const int state = liveMembershipState(groupNumericId, channelId);
		if (state < 0) { return; }
		run(state == 1 ? QStringLiteral("vca.unassign") : QStringLiteral("vca.assign"),
			QJsonObject{{QStringLiteral("group"), groupId}, {QStringLiteral("channel"), channelId}});
	});
}

//! The trailing "New VCA group" entry: create named after the channel, then assign it.
void addNewVcaGroupEntry(QMenu* menu, const QString& name, const QString& channelId, const VcaMenuRun& run)
{
	QAction* create = menu->addAction(QObject::tr("New VCA group"));
	QObject::connect(create, &QAction::triggered, menu, [run, name, channelId]() {
		const ControlResult made = ControlRegistry::instance()->invoke(QStringLiteral("vca.create"),
			QJsonObject{{QStringLiteral("name"), QObject::tr("VCA %1").arg(name)}});
		if (!made.ok) { return; }
		run(QStringLiteral("vca.assign"), QJsonObject{{QStringLiteral("group"),
			made.result.value(QStringLiteral("group"))}, {QStringLiteral("channel"), channelId}});
	});
}

} // anonymous namespace

void populateVcaMenu(QMenu* menu, mix_ch_t channelIndex, std::function<void()> changed)
{
	Mixer* mixer = Engine::mixer();
	if (mixer == nullptr || channelIndex >= static_cast<mix_ch_t>(mixer->numChannels())) { return; }
	MixerChannel* channel = mixer->mixerChannel(channelIndex);
	const QString channelId = QStringLiteral("ch-%1").arg(channel->id());
	const VcaMenuRun run = makeMenuRun(changed);

	for (VcaGroup* group : mixer->vcaGroups())
	{
		addVcaToggleEntry(menu, group, channelIndex, channelId, run);
	}
	if (!mixer->vcaGroups().empty()) { menu->addSeparator(); }
	addNewVcaGroupEntry(menu, channel->m_name, channelId, run);
}

} // namespace lmms::gui
