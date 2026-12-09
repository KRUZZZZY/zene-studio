/*
 * PluginQuarantineMenu.cpp - Edit > Plugin Quarantine: the quarantine list dialog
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

#include "PluginQuarantineMenu.h"

#include <QAction>
#include <QDialog>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSet>
#include <QVBoxLayout>
#include <QWidget>

#include "ControlRegistry.h"
#include "SafeStart.h"

namespace lmms::gui
{

namespace
{

std::function<QString()> s_picker;
std::function<bool(const QString&)> s_crashAsker;
std::function<void(const QString&)> s_crashFailureReporter;
//! Crash suspects already offered this session, by crashed-session identity
//! (pid/time/runs of the previous session plus the suspect it named), so a
//! second offerCrashQuarantine() call for the same crash never re-asks.
QSet<QString> s_offeredCrashSuspects;

QString pickFile()
{
	if (s_picker) { return s_picker(); }
	return QFileDialog::getOpenFileName(nullptr, QMenu::tr("Quarantine a Plugin File"));
}

ControlResult invoke(const char* id, const QJsonObject& args = QJsonObject{})
{
	return ControlRegistry::instance()->invoke(QLatin1String(id), args);
}

/*! The quarantine list the Edit > Plugin Quarantine entry opens: one row per quarantined file
 *  (plugin.scan_cache_get_state's `quarantine` array), the counts line, and the three operations
 *  the submenu used to carry - Quarantine a Plugin File... (the picker), Release the selected row,
 *  and Rescan Plugins, which applies an edit. With no entries the list is hidden and the dialog
 *  says so in words ("No plugins are quarantined."), which is the state a sweep opened it in.
 *  Every action rebuilds the list from the command, so the dialog never shows stale state. */
class PluginQuarantineDialog : public QDialog
{
public:
	explicit PluginQuarantineDialog(QWidget* parent)
		: QDialog(parent)
	{
		buildUi();
		refresh();
	}

	//! Re-read plugin.scan_cache_get_state and rebuild every control from it. `refusal` replaces
	//! the counts line when an operation was refused.
	void refresh(const QString& refusal = QString());

private:
	void buildUi();
	void addRow(const QJsonObject& entry);
	void releaseSelected();
	void quarantinePickedFile();
	void rescan();

	QLabel* m_status = nullptr;
	QLabel* m_empty = nullptr;
	QListWidget* m_rows = nullptr;
	QPushButton* m_release = nullptr;
	QPushButton* m_add = nullptr;
	QPushButton* m_rescan = nullptr;
};

QPushButton* makeButton(QWidget* parent, QHBoxLayout* row, const QString& text, const char* name)
{
	auto* button = new QPushButton(text, parent);
	button->setObjectName(QLatin1String(name));
	row->addWidget(button);
	return button;
}

void PluginQuarantineDialog::buildUi()
{
	setObjectName(QStringLiteral("PluginQuarantineDialog"));
	setWindowTitle(QDialog::tr("Plugin Quarantine"));
	resize(640, 360);
	auto* layout = new QVBoxLayout(this);
	m_status = new QLabel(this);
	m_status->setObjectName(QStringLiteral("quarantineStatus"));
	m_status->setWordWrap(true);
	layout->addWidget(m_status);
	m_empty = new QLabel(QDialog::tr("No plugins are quarantined."), this);
	m_empty->setObjectName(QStringLiteral("quarantineEmpty"));
	layout->addWidget(m_empty);
	m_rows = new QListWidget(this);
	m_rows->setObjectName(QStringLiteral("quarantineList"));
	layout->addWidget(m_rows, 1);
	auto* buttons = new QHBoxLayout();
	m_release = makeButton(this, buttons, QDialog::tr("Release"), "quarantineRelease");
	m_add = makeButton(this, buttons, QDialog::tr("Quarantine a Plugin File..."), "quarantineAdd");
	m_rescan = makeButton(this, buttons, QDialog::tr("Rescan Plugins"), "quarantineRescan");
	buttons->addStretch(1);
	QPushButton* close = makeButton(this, buttons, QDialog::tr("Close"), "quarantineClose");
	close->setDefault(true);
	layout->addLayout(buttons);
	QObject::connect(m_rows, &QListWidget::itemSelectionChanged, this,
		[this] { m_release->setEnabled(!m_rows->selectedItems().isEmpty()); });
	QObject::connect(m_release, &QPushButton::clicked, this, [this] { releaseSelected(); });
	QObject::connect(m_add, &QPushButton::clicked, this, [this] { quarantinePickedFile(); });
	QObject::connect(m_rescan, &QPushButton::clicked, this, [this] { rescan(); });
	QObject::connect(close, &QPushButton::clicked, this, &QDialog::close);
}

void PluginQuarantineDialog::refresh(const QString& refusal)
{
	const ControlResult state = invoke("plugin.scan_cache_get_state");
	m_status->setText(!refusal.isEmpty() ? refusal
		: state.ok ? pluginQuarantineStatusText(state.result) : state.errorMessage);
	m_rows->clear();
	for (const QJsonValue& entry : state.result.value(QStringLiteral("quarantine")).toArray())
	{
		addRow(entry.toObject());
	}
	const bool listed = state.ok && m_rows->count() > 0;
	m_rows->setVisible(listed);
	m_empty->setText(state.ok ? QDialog::tr("No plugins are quarantined.")
		: QDialog::tr("The scan cache could not be read."));
	m_empty->setVisible(!listed);
	m_release->setEnabled(false);
	m_add->setEnabled(state.ok);
	m_rescan->setEnabled(state.ok);
}

void PluginQuarantineDialog::addRow(const QJsonObject& entry)
{
	const QString path = entry.value(QStringLiteral("path")).toString();
	const QString reason = entry.value(QStringLiteral("reason")).toString();
	const bool exists = entry.value(QStringLiteral("file_exists")).toBool();
	auto* row = new QListWidgetItem(exists ? path : QDialog::tr("%1 (file gone)").arg(path), m_rows);
	row->setToolTip(reason.isEmpty() ? path : reason);
	row->setData(Qt::UserRole, path);
}

void PluginQuarantineDialog::releaseSelected()
{
	const QList<QListWidgetItem*> selected = m_rows->selectedItems();
	if (selected.isEmpty()) { return; }
	const ControlResult removed = invoke("plugin.scan_cache_quarantine_remove",
		{{QStringLiteral("path"), selected.first()->data(Qt::UserRole).toString()}});
	refresh(removed.ok ? QString() : QDialog::tr("Refused: %1").arg(removed.errorMessage));
}

void PluginQuarantineDialog::quarantinePickedFile()
{
	const QString path = pickFile();
	if (path.isEmpty()) { return; }
	const ControlResult added = invoke("plugin.scan_cache_quarantine_add",
		{{QStringLiteral("path"), path}, {QStringLiteral("reason"), QDialog::tr("quarantined from the dialog")}});
	refresh(added.ok ? QString() : QDialog::tr("Refused: %1").arg(added.errorMessage));
}

void PluginQuarantineDialog::rescan()
{
	const ControlResult scanned = invoke("plugin.scan_start");
	refresh(scanned.ok ? QString() : QDialog::tr("Refused: %1").arg(scanned.errorMessage));
}

//! The one dialog per anchor widget (the menu bar in the application, the menu in a test):
//! re-showing it re-reads the scan cache, so an entry added elsewhere appears on the next open.
PluginQuarantineDialog* openQuarantineDialog(QWidget* anchor)
{
	QDialog* found = anchor->findChild<QDialog*>(QStringLiteral("PluginQuarantineDialog"),
		Qt::FindDirectChildrenOnly);
	auto* dialog = dynamic_cast<PluginQuarantineDialog*>(found);
	if (dialog == nullptr) { dialog = new PluginQuarantineDialog(anchor); }
	else { dialog->refresh(); }
	dialog->show();
	dialog->raise();
	dialog->activateWindow();
	return dialog;
}

} // namespace

void setPluginQuarantinePicker(std::function<QString()> picker) { s_picker = std::move(picker); }

QString pluginQuarantineStatusText(const QJsonObject& state)
{
	return QMenu::tr("%1 files in the scan cache, %2 quarantined")
		.arg(state.value(QStringLiteral("entry_count")).toInt())
		.arg(state.value(QStringLiteral("quarantine_count")).toInt());
}

QAction* addPluginQuarantineMenu(QMenu* menu)
{
	QAction* entry = menu->addAction(QMenu::tr("Plugin Quarantine..."));
	entry->setData(QStringLiteral("plugin.scan_cache_get_state"));
	entry->setToolTip(QMenu::tr("List the plugins the scan skips, release one, quarantine a file or rescan"));
	// Built on open, not here: reading the scan cache may construct the plugin factory, and that
	// runs the first scan (the note plugin.scan_cache_get_state carries).
	QObject::connect(entry, &QAction::triggered, menu, [menu] {
		QWidget* anchor = menu->parentWidget() != nullptr ? menu->parentWidget() : menu;
		openQuarantineDialog(anchor);
	});
	return entry;
}

void setCrashQuarantineAsker(std::function<bool(const QString&)> asker) { s_crashAsker = std::move(asker); }

void setCrashQuarantineFailureReporter(std::function<void(const QString&)> reporter)
{
	s_crashFailureReporter = std::move(reporter);
}

bool offerCrashQuarantine()
{
	const safestart::ActivePlugin suspect = safestart::crashSuspect();
	if (!suspect.present) { return false; }
	// crashSuspect() stays latched for the whole session, so remember this
	// suspect as offered BEFORE asking: whatever the answer (no, yes, or a
	// refused quarantine) a later call for the same crashed session returns
	// false instead of prompting again. A different crashed session (new
	// pid/time) is a different identity and is offered normally.
	const safestart::SessionRecord previous = safestart::lastSession();
	const QString identity = QStringLiteral("%1|%2|%3|%4|%5|%6|%7")
		.arg(previous.processId).arg(previous.unixTime).arg(previous.safeStartRuns)
		.arg(QString::fromStdString(suspect.file)).arg(QString::fromStdString(suspect.phase))
		.arg(QString::fromStdString(suspect.name)).arg(QString::fromStdString(suspect.format));
	if (s_offeredCrashSuspects.contains(identity)) { return false; }
	s_offeredCrashSuspects.insert(identity);
	const QString file = QString::fromStdString(suspect.file);
	const bool scanning = suspect.phase == "scan";
	const QString text = scanning
		? QMenu::tr("The previous session ended unexpectedly while Zene Studio was scanning this plug-in:\n\n%1\n\n"
			"Quarantine it so it is not scanned again? You can release it later from Edit > Plugin Quarantine.")
			.arg(file)
		: QMenu::tr("The previous session ended unexpectedly while Zene Studio was loading this plug-in:\n\n%1\n\n"
			"Quarantine it so it is not loaded again? You can release it later from Edit > Plugin Quarantine.")
			.arg(file);
	bool yes = false;
	if (s_crashAsker) { yes = s_crashAsker(text); }
	else
	{
		yes = QMessageBox::question(nullptr, QMenu::tr("Plug-in crash"), text,
			QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes) == QMessageBox::Yes;
	}
	if (!yes) { return false; }
	const ControlResult added = invoke("plugin.scan_cache_quarantine_add",
		{{QStringLiteral("path"), file},
		 {QStringLiteral("reason"), scanning ? QMenu::tr("crashed the previous session while it was being scanned")
			: QMenu::tr("crashed the previous session while it was being instantiated")}});
	if (added.ok) { return true; }
	const QString failure = QMenu::tr("Could not quarantine this plug-in. The scan cache was not changed.\n\n%1")
		.arg(added.errorMessage);
	if (s_crashFailureReporter) { s_crashFailureReporter(failure); }
	else { QMessageBox::warning(nullptr, QMenu::tr("Plug-in quarantine failed"), failure); }
	return false;
}

} // namespace lmms::gui
