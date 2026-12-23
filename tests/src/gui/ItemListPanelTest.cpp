/*
 * ItemListPanelTest.cpp - the editable item list, the staged accessibility audit and the announcement policy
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

/*! Theme 10: the list beside a canvas is a synchronised, fully editable equivalent - its rows are the canvas's items,
 *  a typed cell, Insert and Delete are each the canvas's command and one undo step, a refusal is shown, and the
 *  selection follows both ways. Theme 17: the audit runs its checks separately (duplicate names among them), and
 *  announcements follow the level, the repeat window and the song's transitions. */

#include <algorithm>
#include <stdexcept>

#include <QtTest>

#include <QApplication>
#include <QFileInfo>
#include <QJsonArray>
#include <QKeyEvent>
#include <QPushButton>
#include <QTableView>
#include <QTemporaryDir>

#include "AccessibilityAudit.h"
#include "AccessibleWidgets.h"
#include "CompSwipeStrip.h"
#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "ItemList.h"
#include "MidiClip.h"
#include "MusicalTime.h"
#include "Note.h"
#include "NoteCanvas.h"
#include "NoteEditor.h"
#include "NoteGrid.h"
#include "NotePlayHandle.h"
#include "Song.h"
#include "../../../src/gui/ValueAnnouncementState.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult invoke(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

bool undo() { return invoke(QStringLiteral("control.undo")).ok; }

bool redo() { return invoke(QStringLiteral("control.redo")).ok; }

Note* noteAt(MidiClip* clip, int position, int key)
{
	for (Note* note : clip->notes())
	{
		if (note->pos().getTicks() == position && note->key() == key) { return note; }
	}
	return nullptr;
}

QString cell(ItemListPanel* panel, int row, int column)
{
	return panel->table()->model()->index(row, column).data().toString();
}

bool edit(ItemListPanel* panel, int row, int column, const QString& text)
{
	QAbstractItemModel* model = panel->table()->model();
	return model->setData(model->index(row, column), text, Qt::EditRole);
}

//! A click on the first cell of @a row, in the list's table, with @a modifiers held: what a user's mouse does.
void clickRow(ItemListPanel* panel, int row, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
	QTableView* table = panel->table();
	const QModelIndex index = table->model()->index(row, 0);
	QTest::mouseClick(table->viewport(), Qt::LeftButton, modifiers, table->visualRect(index).center());
}

//! The rows the list shows as selected, in row order.
QList<int> chosenRowNumbers(ItemListPanel* panel)
{
	QList<int> rows;
	for (const QModelIndex& index : panel->table()->selectionModel()->selectedRows()) { rows.append(index.row()); }
	std::sort(rows.begin(), rows.end());
	return rows;
}

//! One numeric row whose source refuses 999, and every step while refuseSteps is set, with a known message.
class StubListSource : public ItemListSource
{
public:
	explicit StubListSource(QObject* parent)
		: ItemListSource(parent)
	{
	}

	QString title() const override { return tr("Stub list"); }
	QList<ItemColumn> columns() const override
	{
		return {{QStringLiteral("value"), tr("Value"), ItemColumn::Kind::Number, 0, 1000, true}};
	}
	int rowCount() const override { return 1; }
	QString rowId(int) const override { return QStringLiteral("row"); }
	int value(int, int) const override { return m_value; }
	bool setValue(int, int, int newValue) override
	{
		if (newValue == 999 || refuseSteps) { refuse(tr("source says no")); return false; }
		m_value = newValue;
		return true;
	}

	bool refuseSteps = false;

private:
	int m_value = 42;
};

} // namespace

class ItemListPanelTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		qputenv("HOME", m_home.path().toLocal8Bit());
		ConfigManager::inst()->loadConfigFile(m_home.filePath(QStringLiteral("zene.xml")));
		Engine::init(true);
		NotePlayHandleManager::init();
		ControlRegistry::setReady(true);
		m_track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(m_track != nullptr);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		m_clip = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		QVERIFY(m_clip != nullptr);
		m_clip->addNote(Note(TimePos(48), TimePos(0), 60, 100), false);
		m_clip->addNote(Note(TimePos(48), TimePos(0), 64, 100), false);
		m_clip->addNote(Note(TimePos(96), TimePos(192), 62, 100), false);
		m_clip->rearrangeAllNotes();
		m_editor = new NoteEditor;
		m_editor->resize(1000, 600);
		m_editor->show();
		QVERIFY(QTest::qWaitForWindowExposed(m_editor));
		m_editor->setClip(m_clip);
		m_editor->setGridTicks(12);
		m_panel = ItemListPanel::open(m_editor->canvas(), QStringLiteral("notes"),
			[this](QObject* parent) { return itemlists::notes(m_editor, parent); });
		m_panel->show();
	}

	void cleanup()
	{
		delete m_editor;  // the list goes with the canvas it lists
		m_editor = nullptr;
		m_panel = nullptr;
		delete m_clip;
		m_clip = nullptr;
	}

	void theNoteListMirrorsTheClip()
	{
		QCOMPARE(m_panel->table()->model()->rowCount(), 3);
		QCOMPARE(m_panel->table()->model()->columnCount(), 4);
		QCOMPARE(cell(m_panel, 0, 1), NoteGrid::keyName(60));  // start, then pitch
		QCOMPARE(cell(m_panel, 1, 1), NoteGrid::keyName(64));
		QCOMPARE(cell(m_panel, 2, 1), NoteGrid::keyName(62));
		QCOMPARE(cell(m_panel, 2, 3), QStringLiteral("100"));
		// Changed elsewhere (here: the socket), the list re-reads.
		QVERIFY(invoke(QStringLiteral("note.edit"), {{QStringLiteral("clip"), m_editor->clipId()}, {QStringLiteral("edits"),
			QJsonArray{QJsonObject{{QStringLiteral("note"), control::noteIdOf(noteAt(m_clip, 192, 62))}, {QStringLiteral("velocity"), 80}}}}}).ok);
		QTRY_COMPARE(cell(m_panel, 2, 3), QStringLiteral("80"));
		// The expression lane's value is a column while the lane shows one.
		m_editor->setLane(NoteLane::Pan);
		QTRY_COMPARE(m_panel->table()->model()->columnCount(), 5);
	}

	void aTypedCellIsOneEditAndOneStep()
	{
		QVERIFY(edit(m_panel, 2, 3, QStringLiteral("90")));
		QCOMPARE(static_cast<int>(noteAt(m_clip, 192, 62)->getVolume()), 90);
		QVERIFY(edit(m_panel, 2, 1, QStringLiteral("72")));  // a pitch typed as a number
		QVERIFY(noteAt(m_clip, 192, 72) != nullptr);
		QVERIFY(undo());
		QVERIFY(noteAt(m_clip, 192, 62) != nullptr);
		QVERIFY(undo());
		QCOMPARE(static_cast<int>(noteAt(m_clip, 192, 62)->getVolume()), 100);
		// Text that is no value changes nothing and says so.
		QVERIFY(!edit(m_panel, 2, 3, QStringLiteral("loud")));
		QTRY_VERIFY(m_panel->statusText().startsWith(QStringLiteral("Not done")));
	}

	// new-p16-90: clearing a cell is a parse failure like any other bad text; it must say so, not
	// fall back to no explanation or to whatever the source refused earlier.
	void clearingACellShowsWhyItWasRefused()
	{
		QVERIFY(!edit(m_panel, 2, 3, QStringLiteral("")));
		QCOMPARE(static_cast<int>(noteAt(m_clip, 192, 62)->getVolume()), 100);
		QTRY_COMPARE(m_panel->statusText(), QStringLiteral("Not done: \"\" is not a value for this column"));

		QWidget surface;
		surface.resize(800, 600);
		surface.show();
		QVERIFY(QTest::qWaitForWindowExposed(&surface));
		auto* source = new StubListSource(nullptr);
		ItemListPanel panel(source, &surface, QStringLiteral("stub"));
		panel.show();
		QAbstractItemModel* model = panel.table()->model();
		QVERIFY(!model->setData(model->index(0, 0), QStringLiteral("999"), Qt::EditRole));
		QTRY_COMPARE(panel.statusText(), QStringLiteral("Not done: source says no"));
		QCOMPARE(source->value(0, 0), 42);
		QVERIFY(!model->setData(model->index(0, 0), QStringLiteral(""), Qt::EditRole));
		QTRY_COMPARE(panel.statusText(), QStringLiteral("Not done: \"\" is not a value for this column"));
		QCOMPARE(source->value(0, 0), 42);
		QVERIFY(!model->setData(model->index(0, 0), QStringLiteral("loud"), Qt::EditRole));
		QTRY_COMPARE(panel.statusText(), QStringLiteral("Not done: \"loud\" is not a value for this column"));
		panel.table()->setCurrentIndex(model->index(0, 0));
		source->refuseSteps = true;
		QVERIFY(!panel.stepCurrent(1));
		QCOMPARE(panel.statusText(), QStringLiteral("Not done: source says no"));
		source->refuseSteps = false;
		QVERIFY(model->setData(model->index(0, 0), QStringLiteral("43"), Qt::EditRole));
		QCOMPARE(source->value(0, 0), 43);
		QTRY_COMPARE(panel.statusText(), QStringLiteral(""));
	}

	void numericEditsRejectPercentCharacters()
	{
		QVERIFY(!edit(m_panel, 2, 3, QStringLiteral("1%2")));
		QCOMPARE(static_cast<int>(noteAt(m_clip, 192, 62)->getVolume()), 100);

		int parsed = -1;
		QVERIFY(ItemListSource::parse(ItemColumn::Kind::Percent, QStringLiteral("42 %"), &parsed));
		QCOMPARE(parsed, 42);
		QVERIFY(!ItemListSource::parse(ItemColumn::Kind::Number, QStringLiteral("42%"), &parsed));
		QVERIFY(!ItemListSource::parse(ItemColumn::Kind::Percent, QStringLiteral("4%%"), &parsed));
		QVERIFY(!ItemListSource::parse(ItemColumn::Kind::Percent, QStringLiteral("4%2"), &parsed));
	}

	void insertAndDeleteAreOneStepEach()
	{
		m_panel->table()->setCurrentIndex(m_panel->table()->model()->index(2, 0));
		QVERIFY(m_panel->insertItem());
		QCOMPARE(m_clip->notes().size(), std::size_t{4});
		QVERIFY(noteAt(m_clip, 288, 62) != nullptr);  // after the current note, on its key
		QVERIFY(undo());
		QCOMPARE(m_clip->notes().size(), std::size_t{3});
		m_panel->reload();
		m_panel->table()->selectRow(0);
		QVERIFY(m_panel->removeItems());
		QCOMPARE(m_clip->notes().size(), std::size_t{2});
		QVERIFY(noteAt(m_clip, 0, 60) == nullptr);
		QVERIFY(undo());
		QCOMPARE(m_clip->notes().size(), std::size_t{3});
	}

	void theClipListDeletesEverySelectedClip()
	{
		constexpr int firstPosition = 384;
		constexpr int secondPosition = 768;
		Clip* first = m_track->createClip(TimePos(firstPosition));
		Clip* second = m_track->createClip(TimePos(secondPosition));
		QVERIFY(first != nullptr);
		QVERIFY(second != nullptr);
		ItemListPanel* clips = ItemListPanel::open(m_editor, QStringLiteral("clips"),
			[](QObject* parent) { return itemlists::clips(parent); });
		const bool multipleSelectionAvailable = clips->table()->selectionMode() == QAbstractItemView::ExtendedSelection;
		const QString firstId = control::clipIdOf(first);
		const QString secondId = control::clipIdOf(second);
		const auto rowFor = [clips](const QString& id) {
			for (int row = 0; row < clips->source()->rowCount(); ++row)
			{
				if (clips->source()->rowId(row) == id) { return row; }
			}
			return -1;
		};
		const int firstRow = rowFor(firstId);
		const int secondRow = rowFor(secondId);
		const bool rowsFound = firstRow >= 0 && secondRow >= 0 && firstRow != secondRow;
		if (rowsFound)
		{
			QItemSelection selection;
			for (const int row : {firstRow, secondRow})
			{
				selection.select(clips->table()->model()->index(row, 0),
					clips->table()->model()->index(row, clips->table()->model()->columnCount() - 1));
			}
			clips->table()->selectionModel()->select(selection, QItemSelectionModel::ClearAndSelect);
		}
		const bool selectedBoth = clips->table()->selectionModel()->selectedRows().size() == 2;
		const bool removed = selectedBoth && clips->removeItems();
		const auto hasRow = [clips](const QString& id) {
			for (int row = 0; row < clips->source()->rowCount(); ++row)
			{
				if (clips->source()->rowId(row) == id) { return true; }
			}
			return false;
		};
		const bool firstRemains = hasRow(firstId);
		const bool secondRemains = hasRow(secondId);
		bool undoOk = true;
		for (int deleted = 0; deleted < static_cast<int>(!firstRemains) + static_cast<int>(!secondRemains); ++deleted)
		{
			undoOk = undo() && undoOk;
		}
		const auto clipAt = [this](int position) -> Clip* {
			for (Clip* clip : m_track->getClips())
			{
				if (clip->startPosition().getTicks() == position) { return clip; }
			}
			return nullptr;
		};
		// Undo restores the track from its checkpoint (Track::restoreState re-loads the clips as new objects), so the
		// fixture's clip is the restored object now at its start; deleting the old pointer would be a use-after-free.
		if (Clip* restored = clipAt(0)) { m_clip = dynamic_cast<MidiClip*>(restored); }
		const auto discardAt = [this, clipAt](int position) {
			if (Clip* clip = clipAt(position))
			{
				m_track->removeClip(clip);
				delete clip;
			}
		};
		discardAt(firstPosition);
		discardAt(secondPosition);
		QVERIFY(rowsFound);
		QVERIFY(selectedBoth);
		QVERIFY(removed);
		QVERIFY(!firstRemains);
		QVERIFY(!secondRemains);
		QVERIFY(undoOk);
		QVERIFY(multipleSelectionAvailable);
	}

	// cluster new-p9-207: a clip deleted and recreated at the same address with the same displayed properties
	// reproduces the clips list's display signature, so look() must still refresh its QPointer cache (and emit
	// changed) rather than keep the nulled pointer. The new clip is made by deleting the old one and creating
	// its replacement with no allocation in between, so the allocator hands back the freed chunk; the look()
	// that follows is forced synchronously by a no-op edit of a different clip through the source (runAndLook).
	void aRecreatedClipAtTheSameAddressIsRefreshed()
	{
		constexpr int targetPosition = 384;
		constexpr int targetLength = 96;
		Clip* target = m_track->createClip(TimePos(targetPosition));
		QVERIFY(target != nullptr);
		target->setName(QStringLiteral("RecreatedTarget"));
		target->changeLength(TimePos(targetLength));
		const quintptr address = reinterpret_cast<quintptr>(target);
		QObject owner;
		ItemListSource* source = itemlists::clips(&owner);
		QVERIFY(source != nullptr);
		const int targetRow = clipsRowForId(source, control::clipIdOf(target));
		const int otherRow = clipsRowForId(source, control::clipIdOf(m_clip));
		QVERIFY(targetRow >= 0);
		QVERIFY(otherRow >= 0);
		const int otherStart = source->value(otherRow, 2);

		Clip* recreated = replaceClip(target);
		for (int attempt = 0; attempt < 8 && reinterpret_cast<quintptr>(recreated) != address; ++attempt)
		{
			recreated = replaceClip(recreated);
		}
		QVERIFY(recreated != nullptr);
		const quintptr recreatedAddress = reinterpret_cast<quintptr>(recreated);
		const bool reused = recreatedAddress == address;
		recreated->setName(QStringLiteral("RecreatedTarget"));
		recreated->changeLength(TimePos(targetLength));

		source->setValue(otherRow, 2, otherStart);

		const QString recreatedId = control::clipIdOf(recreated);
		QString shownId;
		QString shownName;
		int shownStart = -1;
		int shownLength = -1;
		if (targetRow >= 0 && targetRow < source->rowCount())
		{
			shownId = source->rowId(targetRow);
			shownName = source->text(targetRow, 1);
			shownStart = source->value(targetRow, 2);
			shownLength = source->value(targetRow, 3);
		}
		m_track->removeClip(recreated);
		delete recreated;
		qDebug() << "new-p9-207 clip addresses: original" << address << "recreated" << recreatedAddress
			<< "reused" << reused;
		QVERIFY2(reused, "the recreated clip did not land at the freed clip's address, so this regression cannot run");
		QCOMPARE(shownId, recreatedId);
		QCOMPARE(shownName, QStringLiteral("RecreatedTarget"));
		QCOMPARE(shownStart, targetPosition);
		QCOMPARE(shownLength, targetLength);
	}

	void insertRefusesOneTickCompSegment()
	{
		const QString track = invoke(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")}})
			.result.value(QStringLiteral("track")).toString();
		QVERIFY(!track.isEmpty());
		QVERIFY(invoke(QStringLiteral("comp.lane_add"), {{QStringLiteral("track"), track}}).ok);
		QVERIFY(invoke(QStringLiteral("comp.lane_add"), {{QStringLiteral("track"), track}}).ok);
		QVERIFY(invoke(QStringLiteral("comp.select"), {{QStringLiteral("track"), track}, {QStringLiteral("begin"), 10},
			{QStringLiteral("end"), 11}, {QStringLiteral("lane"), 0}}).ok);

		CompSwipeStrip strip(track, nullptr);
		strip.setState(invoke(QStringLiteral("comp.get_state"), {{QStringLiteral("track"), track}}).result);
		ItemListPanel panel(itemlists::compSegments(&strip, nullptr), &strip, QStringLiteral("comp"));
		QCOMPARE(panel.table()->model()->rowCount(), 1);
		panel.table()->setCurrentIndex(panel.table()->model()->index(0, 0));

		QVERIFY(!panel.insertItem());
		QVERIFY(panel.statusText().startsWith(QStringLiteral("Not done:")));
		const QJsonArray segments = invoke(QStringLiteral("comp.get_state"), {{QStringLiteral("track"), track}}).result
			.value(QStringLiteral("composite")).toObject().value(QStringLiteral("segments")).toArray();
		QCOMPARE(segments.size(), 1);
		QCOMPARE(segments.first().toObject().value(QStringLiteral("begin")).toInt(), 10);
		QCOMPARE(segments.first().toObject().value(QStringLiteral("end")).toInt(), 11);
		QCOMPARE(segments.first().toObject().value(QStringLiteral("lane")).toInt(), 0);
	}

	void aNegativeCompRowIsRefusedNotIndexed()
	{
		const QString track = invoke(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")}})
			.result.value(QStringLiteral("track")).toString();
		QVERIFY(!track.isEmpty());
		QVERIFY(invoke(QStringLiteral("comp.lane_add"), {{QStringLiteral("track"), track}}).ok);
		QVERIFY(invoke(QStringLiteral("comp.lane_add"), {{QStringLiteral("track"), track}}).ok);
		QVERIFY(invoke(QStringLiteral("comp.select"), {{QStringLiteral("track"), track}, {QStringLiteral("begin"), 10},
			{QStringLiteral("end"), 11}, {QStringLiteral("lane"), 0}}).ok);

		CompSwipeStrip strip(track, nullptr);
		strip.setState(invoke(QStringLiteral("comp.get_state"), {{QStringLiteral("track"), track}}).result);
		ItemListSource* source = itemlists::compSegments(&strip, &strip);
		const int rows = source->rowCount();
		QVERIFY(rows >= 1);
		const QJsonObject before = invoke(QStringLiteral("comp.get_state"), {{QStringLiteral("track"), track}}).result;

		bool accepted = true;
		try { accepted = source->setValue(-1, 0, 5); }
		catch (const std::out_of_range&) { QFAIL("a negative row reached the segment list and threw out_of_range"); }
		QVERIFY(!accepted);
		QCOMPARE(source->rowCount(), rows);
		QVERIFY(invoke(QStringLiteral("comp.get_state"), {{QStringLiteral("track"), track}}).result == before);
	}

	void theSelectionFollowsBothWays()
	{
		m_panel->table()->selectRow(1);
		QVERIFY(noteAt(m_clip, 0, 64)->selected());
		QVERIFY(!noteAt(m_clip, 0, 60)->selected());
		QVERIFY(invoke(QStringLiteral("note.select"), {{QStringLiteral("clip"), m_editor->clipId()},
			{QStringLiteral("notes"), QJsonArray{control::noteIdOf(noteAt(m_clip, 192, 62))}}}).ok);
		m_panel->reload();
		const QModelIndexList rows = m_panel->table()->selectionModel()->selectedRows();
		QCOMPARE(rows.size(), 1);
		QCOMPARE(rows.first().row(), 2);
	}

	// cluster new-p12-109: a canvas reselection must move the list's current cell to the newly selected row,
	// or + / - (stepCurrent) would edit the note that was current before the reload, not the selected one.
	void canvasReselectionMovesCurrentCellToTheNewNote()
	{
		m_panel->table()->selectionModel()->setCurrentIndex(m_panel->table()->model()->index(1, 3),
			QItemSelectionModel::NoUpdate);
		QVERIFY(invoke(QStringLiteral("note.select"), {{QStringLiteral("clip"), m_editor->clipId()},
			{QStringLiteral("notes"), QJsonArray{control::noteIdOf(noteAt(m_clip, 192, 62))}}}).ok);
		m_panel->reload();
		QCOMPARE(m_panel->table()->currentIndex().row(), 2);
		QCOMPARE(m_panel->table()->currentIndex().column(), 3);
		m_panel->table()->setFocus();
		QTest::keyClick(m_panel->table(), Qt::Key_Plus);
		QCOMPARE(static_cast<int>(noteAt(m_clip, 192, 62)->getVolume()), 101);
		QCOMPARE(static_cast<int>(noteAt(m_clip, 0, 64)->getVolume()), 100);
	}

	void canvasReselectionKeepsCurrentCellWhenItStaysSelected()
	{
		m_panel->table()->selectionModel()->setCurrentIndex(m_panel->table()->model()->index(1, 3),
			QItemSelectionModel::NoUpdate);
		QVERIFY(invoke(QStringLiteral("note.select"), {{QStringLiteral("clip"), m_editor->clipId()},
			{QStringLiteral("notes"), QJsonArray{control::noteIdOf(noteAt(m_clip, 0, 64)),
				control::noteIdOf(noteAt(m_clip, 192, 62))}}}).ok);
		m_panel->reload();
		QCOMPARE(m_panel->table()->currentIndex().row(), 1);
		QCOMPARE(m_panel->table()->currentIndex().column(), 3);
	}

	void aClearedCanvasSelectionClearsTheCurrentCell()
	{
		m_panel->table()->selectionModel()->setCurrentIndex(m_panel->table()->model()->index(1, 3),
			QItemSelectionModel::NoUpdate);
		QVERIFY(invoke(QStringLiteral("note.select"), {{QStringLiteral("clip"), m_editor->clipId()},
			{QStringLiteral("notes"), QJsonArray{}}}).ok);
		m_panel->reload();
		QVERIFY(!m_panel->table()->currentIndex().isValid());
	}

	void aNonTrackingListKeepsItsCurrentCellAcrossReload()
	{
		m_editor->setControllerLane(QStringLiteral("cc:7"));
		const QJsonArray initial{QJsonObject{{QStringLiteral("tick"), 0}, {QStringLiteral("value"), 10}},
			QJsonObject{{QStringLiteral("tick"), 12}, {QStringLiteral("value"), 100}}};
		QVERIFY(invoke(QStringLiteral("clip.controllers_set"), {{QStringLiteral("clip"), m_editor->clipId()},
			{QStringLiteral("lane"), QStringLiteral("cc:7")}, {QStringLiteral("points"), initial}}).ok);
		ItemListPanel* points = ItemListPanel::open(m_editor, QStringLiteral("controller"),
			[this](QObject* parent) { return itemlists::controllerPoints(m_editor, parent); });
		QCOMPARE(points->table()->model()->rowCount(), 2);
		points->table()->selectionModel()->setCurrentIndex(points->table()->model()->index(1, 1),
			QItemSelectionModel::NoUpdate);
		points->reload();
		QCOMPARE(points->table()->currentIndex().row(), 1);
		QCOMPARE(points->table()->currentIndex().column(), 1);
	}

	void ctrlClickClearsTheOnlySelectedRow()
	{
		QTableView* table = m_panel->table();
		const QModelIndex index = table->model()->index(1, 0);
		table->selectionModel()->setCurrentIndex(index, QItemSelectionModel::NoUpdate);
		table->selectRow(1);
		QVERIFY(noteAt(m_clip, 0, 64)->selected());

		QTest::mouseClick(table->viewport(), Qt::LeftButton, Qt::ControlModifier, table->visualRect(index).center());

		QTRY_VERIFY(!noteAt(m_clip, 0, 64)->selected());
		QVERIFY(table->selectionModel()->selectedRows().isEmpty());
	}

	// cluster new-p18-41: the notes list selects several notes, as its source's note.select and note.remove_many do.
	void ctrlClickSelectsASecondNoteRow()
	{
		clickRow(m_panel, 0);
		QTRY_VERIFY(noteAt(m_clip, 0, 60)->selected());
		clickRow(m_panel, 1, Qt::ControlModifier);
		QCOMPARE(chosenRowNumbers(m_panel), (QList<int>{0, 1}));
		// The note area's own selection holds both, so the canvas draws the pick the list shows.
		QTRY_VERIFY(noteAt(m_clip, 0, 64)->selected());
		QVERIFY(noteAt(m_clip, 0, 60)->selected());
		QVERIFY(!noteAt(m_clip, 192, 62)->selected());
	}

	void theListShowsEveryNoteTheCanvasHasSelected()
	{
		QVERIFY(invoke(QStringLiteral("note.select"), {{QStringLiteral("clip"), m_editor->clipId()},
			{QStringLiteral("notes"), QJsonArray{control::noteIdOf(noteAt(m_clip, 0, 60)), control::noteIdOf(noteAt(m_clip, 0, 64))}}}).ok);
		m_panel->reload();
		QCOMPARE(chosenRowNumbers(m_panel), (QList<int>{0, 1}));
	}

	void deleteRemovesEveryChosenNoteInOneStep()
	{
		clickRow(m_panel, 0);
		clickRow(m_panel, 1, Qt::ControlModifier);
		clickRow(m_panel, 2, Qt::ControlModifier);
		QCOMPARE(chosenRowNumbers(m_panel), (QList<int>{0, 1, 2}));
		QVERIFY(m_panel->removeItems());
		QCOMPARE(m_clip->notes().size(), std::size_t{0});
		QVERIFY(undo());  // several notes removed by one Delete are one undo step
		QCOMPARE(m_clip->notes().size(), std::size_t{3});
	}

	void theControllerListEditsTheLane()
	{
		m_editor->setControllerLane(QStringLiteral("cc:7"));
		ItemListPanel* points = ItemListPanel::open(m_editor, QStringLiteral("controller"),
			[this](QObject* parent) { return itemlists::controllerPoints(m_editor, parent); });
		QCOMPARE(points->table()->model()->rowCount(), 0);
		QVERIFY(points->insertItem());
		points->reload();
		QCOMPARE(points->table()->model()->rowCount(), 1);
		QVERIFY(edit(points, 0, 1, QStringLiteral("100")));
		const ControllerLane* lane = m_clip->controllers().lane(ControllerKind::ControlChange, 7);
		QVERIFY(lane != nullptr);
		QCOMPARE(lane->points.front().value, 100);
		points->reload();
		points->table()->selectRow(0);
		QVERIFY(points->removeItems());
		QVERIFY(m_clip->controllers().lane(ControllerKind::ControlChange, 7) == nullptr);  // no points: no lane
		QVERIFY(undo());
		QVERIFY(m_clip->controllers().lane(ControllerKind::ControlChange, 7) != nullptr);
	}

	void aControllerPositionCollisionDoesNotDiscardEitherPoint()
	{
		m_editor->setControllerLane(QStringLiteral("cc:7"));
		const QJsonArray initial{QJsonObject{{QStringLiteral("tick"), 0}, {QStringLiteral("value"), 10}},
			QJsonObject{{QStringLiteral("tick"), 12}, {QStringLiteral("value"), 100}}};
		QVERIFY(invoke(QStringLiteral("clip.controllers_set"), {{QStringLiteral("clip"), m_editor->clipId()},
			{QStringLiteral("lane"), QStringLiteral("cc:7")}, {QStringLiteral("points"), initial}}).ok);
		ItemListPanel* points = ItemListPanel::open(m_editor, QStringLiteral("controller"),
			[this](QObject* parent) { return itemlists::controllerPoints(m_editor, parent); });
		QCOMPARE(points->table()->model()->rowCount(), 2);
		tick_t collisionTick = -1;
		QVERIFY(musicaltime::positionFromText(QStringLiteral("12 ticks"), &collisionTick));
		QCOMPARE(collisionTick, tick_t{12});
		edit(points, 0, 0, QStringLiteral("12 ticks"));

		const ControllerLane* lane = m_clip->controllers().lane(ControllerKind::ControlChange, 7);
		QVERIFY(lane != nullptr);
		QCOMPARE(lane->points.size(), std::size_t{2});
		QVERIFY(lane->points[0].tick != lane->points[1].tick);
		bool keptTen = false;
		bool keptHundred = false;
		for (const ControllerPoint& point : lane->points)
		{
			keptTen = keptTen || point.value == 10;
			keptHundred = keptHundred || point.value == 100;
		}
		QVERIFY(keptTen);
		QVERIFY(keptHundred);
	}

	void insertingAfterAControllerPointDoesNotDiscardTheInsertion()
	{
		m_editor->setControllerLane(QStringLiteral("cc:7"));
		const QJsonArray initial{QJsonObject{{QStringLiteral("tick"), 0}, {QStringLiteral("value"), 10}},
			QJsonObject{{QStringLiteral("tick"), 12}, {QStringLiteral("value"), 100}}};
		QVERIFY(invoke(QStringLiteral("clip.controllers_set"), {{QStringLiteral("clip"), m_editor->clipId()},
			{QStringLiteral("lane"), QStringLiteral("cc:7")}, {QStringLiteral("points"), initial}}).ok);
		ItemListPanel* points = ItemListPanel::open(m_editor, QStringLiteral("controller"),
			[this](QObject* parent) { return itemlists::controllerPoints(m_editor, parent); });
		points->table()->setCurrentIndex(points->table()->model()->index(0, 0));
		const bool inserted = points->insertItem();

		const ControllerLane* lane = m_clip->controllers().lane(ControllerKind::ControlChange, 7);
		QVERIFY(lane != nullptr);
		QCOMPARE(lane->points.size(), inserted ? std::size_t{3} : std::size_t{2});
		for (std::size_t i = 0; i < lane->points.size(); ++i)
		{
			for (std::size_t j = i + 1; j < lane->points.size(); ++j) { QVERIFY(lane->points[i].tick != lane->points[j].tick); }
		}
		bool keptTen = false;
		bool keptHundred = false;
		for (const ControllerPoint& point : lane->points)
		{
			keptTen = keptTen || point.value == 10;
			keptHundred = keptHundred || point.value == 100;
		}
		QVERIFY(keptTen);
		QVERIFY(keptHundred);
	}

	void aNegativeControllerRowIsRefusedNotIndexed()
	{
		// The row comes from the caller, not from the list: a negative one must be refused, never used to index the points.
		m_editor->setControllerLane(QStringLiteral("cc:7"));
		const QJsonArray initial{QJsonObject{{QStringLiteral("tick"), 0}, {QStringLiteral("value"), 10}},
			QJsonObject{{QStringLiteral("tick"), 12}, {QStringLiteral("value"), 100}}};
		QVERIFY(invoke(QStringLiteral("clip.controllers_set"), {{QStringLiteral("clip"), m_editor->clipId()},
			{QStringLiteral("lane"), QStringLiteral("cc:7")}, {QStringLiteral("points"), initial}}).ok);
		QObject owner;
		ItemListSource* points = itemlists::controllerPoints(m_editor, &owner);
		QVERIFY(!points->setValue(-1, 0, 5));
		QVERIFY(!points->setValue(-1, 1, 5));

		const ControllerLane* lane = m_clip->controllers().lane(ControllerKind::ControlChange, 7);
		QVERIFY(lane != nullptr);
		QCOMPARE(lane->points.size(), std::size_t{2});
		QCOMPARE(lane->points[0].value, 10);
		QCOMPARE(lane->points[1].value, 100);
	}

	void aNegativeNoteRowIsRefusedNotIndexed()
	{
		QObject owner;
		ItemListSource* notes = itemlists::notes(m_editor, &owner);
		QVERIFY(!notes->setValue(-1, 1, 62));
		QVERIFY(!notes->setValue(-1, 0, 12));
		QCOMPARE(m_clip->notes().size(), std::size_t{3});
	}

	// new-p23-131: value()/rowId() on a row the list does not have must not throw. A stale row (a note deleted
	// elsewhere between the panel's re-read and a cell's read) or a caller passing past the end reaches note(),
	// whose m_order.at() threw std::out_of_range, and with no clip it dereferenced null. The source answers its
	// empty record instead (empty id, 0), as clips/automation sources answer a missing row.
	void outOfRangeNoteRowsAnswerEmptyNotThrow()
	{
		QObject owner;
		ItemListSource* notes = itemlists::notes(m_editor, &owner);
		QCOMPARE(notes->rowCount(), 3);
		bool threw = false;
		int atEnd = -1;
		try { atEnd = notes->value(notes->rowCount(), 1); } catch (const std::out_of_range&) { threw = true; }
		QVERIFY(!threw);
		QCOMPARE(atEnd, 0);
		threw = false;
		int negative = -1;
		try { negative = notes->value(-1, 1); } catch (const std::out_of_range&) { threw = true; }
		QVERIFY(!threw);
		QCOMPARE(negative, 0);
		threw = false;
		QString id(QStringLiteral("unset"));
		try { id = notes->rowId(notes->rowCount()); } catch (const std::out_of_range&) { threw = true; }
		QVERIFY(!threw);
		QVERIFY(id.isEmpty());
		QCOMPARE(m_clip->notes().size(), std::size_t{3});
		QCOMPARE(notes->value(0, 1), 60);  // a real row still reads its note
	}

	void aNoteRowWithNoClipAnswerEmptyNotThrow()
	{
		QObject owner;
		ItemListSource* notes = itemlists::notes(nullptr, &owner);
		QCOMPARE(notes->rowCount(), 0);
		bool threw = false;
		int v = -1;
		QString id(QStringLiteral("unset"));
		try { v = notes->value(0, 1); id = notes->rowId(0); }
		catch (const std::out_of_range&) { threw = true; }
		QVERIFY(!threw);
		QCOMPARE(v, 0);
		QVERIFY(id.isEmpty());
	}

	// new-p23-131 (round 3): the stale row is driven through the open panel itself during the queued-reload
	// window. Row 2 is made current, the last note is removed by the real note.remove_many command (which starts
	// the panel's zero-delay reload timer but, with no event-loop turn, leaves the table's current index on row
	// 2 while the source now has two notes), then Key_Plus is sent synchronously to the table so it enters
	// ItemListPanel::eventFilter -> stepCurrent -> source->value(2, ...). The guard must answer empty (0)
	// instead of throwing std::out_of_range; the stale step must be refused with "Not done:" and the reload it
	// triggers must leave the two surviving notes with the panel still open. The panel is captured with the
	// product's window.screenshot where possible, else its own grab() renders it with the fallback logged.
	void aStaleRowIsRefusedThroughThePanelReloadWindow()
	{
		QTableView* table = m_panel->table();
		const QModelIndex stale = table->model()->index(2, 0);
		table->selectionModel()->setCurrentIndex(stale, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
		QCOMPARE(table->currentIndex().row(), 2);
		const QString lastNoteId = m_panel->source()->rowId(2);
		QVERIFY(!lastNoteId.isEmpty());

		// The real command removes the last note and only queues the panel's zero-delay reload.
		QVERIFY(invoke(QStringLiteral("note.remove_many"),
			{{QStringLiteral("clip"), m_editor->clipId()}, {QStringLiteral("notes"), QJsonArray{lastNoteId}}}).ok);
		QCOMPARE(m_clip->notes().size(), std::size_t{2});
		QCOMPARE(m_panel->source()->rowCount(), 2);
		// No event loop turn yet: the table still holds the stale current row 2 (the model has not reset).
		QCOMPARE(table->currentIndex().row(), 2);

		QKeyEvent plus(QEvent::KeyPress, Qt::Key_Plus, Qt::NoModifier);
		bool delivered = false;
		bool threw = false;
		try { delivered = QCoreApplication::sendEvent(table, &plus); }
		catch (const std::out_of_range&) { threw = true; }
		QVERIFY2(!threw, "the stale Key_Plus threw std::out_of_range through ItemListPanel");
		QVERIFY(delivered);
		QVERIFY2(m_panel->statusText().startsWith(QStringLiteral("Not done:")),
			qPrintable(QStringLiteral("status was: '%1'").arg(m_panel->statusText())));
		QVERIFY(m_panel->isVisible());
		QCOMPARE(m_panel->source()->rowCount(), 2);
		QCOMPARE(cell(m_panel, 0, 1), NoteGrid::keyName(60));
		QCOMPARE(cell(m_panel, 1, 1), NoteGrid::keyName(64));

		// Capture the refusal state as a person sees it: the "Not done:" status over the two surviving notes.
		// Prefer the product's window.screenshot; this test process has no shell main window, so log the
		// fallback and render with the panel's own grab(). Nothing is written unless the path is absolute.
		const QString path = qEnvironmentVariable("ZENE_ITEMLIST_STALE_SHOT");
		if (!path.isEmpty() && QFileInfo(path).isAbsolute())
		{
			m_panel->raise();
			m_panel->activateWindow();
			QCoreApplication::processEvents();
			const ControlResult taken = invoke(QStringLiteral("window.screenshot"),
				{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
			if (taken.ok && QApplication::activeWindow() == m_panel)
			{
				qInfo().noquote() << "captured the refused stale row with window.screenshot window=active:" << path;
			}
			else
			{
				qInfo().noquote() << "window.screenshot did not render the panel ("
					<< (taken.ok ? QStringLiteral("no active window") : taken.errorMessage) << "); grabbing it instead:" << path;
				QVERIFY(m_panel->grab().save(path, "PNG"));
			}
		}

		// Leave the fixture as it was found: the command removal was one undo step.
		QVERIFY(undo());
		QCOMPARE(m_clip->notes().size(), std::size_t{3});
		m_panel->reload();
		QCOMPARE(m_panel->table()->model()->rowCount(), 3);
	}

	void theCommandOpensAndClosesTheList()
	{
		m_panel->close();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		const ControlResult opened = invoke(QStringLiteral("window.item_list"), {{QStringLiteral("surface"), QStringLiteral("notes")}});
		QVERIFY2(opened.ok, qPrintable(opened.errorMessage));
		QVERIFY(opened.result.value(QStringLiteral("visible")).toBool());
		QCOMPARE(opened.result.value(QStringLiteral("count")).toInt(), 3);
		QCOMPARE(opened.result.value(QStringLiteral("rows")).toArray().first().toObject().value(QStringLiteral("key")).toString(),
			NoteGrid::keyName(60));
		QVERIFY(ItemListPanel::find(m_editor->canvas(), QStringLiteral("notes")) != nullptr);
		const ControlResult closed = invoke(QStringLiteral("window.item_list"), {{QStringLiteral("surface"), QStringLiteral("notes")}});
		QVERIFY(closed.ok);
		QVERIFY(!closed.result.value(QStringLiteral("visible")).toBool());  // toggled
		QCOMPARE(invoke(QStringLiteral("window.item_list"), {{QStringLiteral("surface"), QStringLiteral("xy")}}).errorKind, ControlErrorKind::NotFound);
		QCOMPARE(invoke(QStringLiteral("window.item_list"), {{QStringLiteral("surface"), QStringLiteral("piano")}}).errorKind,
			ControlErrorKind::InvalidArgs);
	}

	void aNullSurfaceOpensNothing()
	{
		// No canvas means no list: nothing is made for it and nothing is shown beside it.
		bool made = false;
		ItemListPanel* panel = ItemListPanel::open(nullptr, QStringLiteral("notes"), [this, &made](QObject* parent) {
			made = true;
			return itemlists::notes(m_editor, parent);
		});
		QVERIFY(panel == nullptr);
		QVERIFY(!made);
		QVERIFY(ItemListPanel::find(nullptr, QStringLiteral("notes")) == nullptr);
	}

	void reopeningAClosingPanelMakesAFreshOne()
	{
		// new-p15-88: WA_DeleteOnClose defers the old panel's deletion to the next event-loop
		// turn. Reopening before that turn must not reuse the closing panel (it would vanish
		// when the queued delete lands); open() must make a fresh one instead.
		QPointer<ItemListPanel> closing = m_panel;
		m_panel->close();  // deferred delete queued; no event processed yet, so the old panel still exists
		QVERIFY(!closing.isNull());
		QCOMPARE(ItemListPanel::find(m_editor->canvas(), QStringLiteral("notes")), static_cast<ItemListPanel*>(nullptr));

		ItemListPanel* reopened = ItemListPanel::open(m_editor->canvas(), QStringLiteral("notes"),
			[this](QObject* parent) { return itemlists::notes(m_editor, parent); });
		QVERIFY(reopened != nullptr);
		QVERIFY(reopened != closing);
		reopened->show();
		QVERIFY(reopened->isVisible());

		// The queued deferred delete removes only the closing panel, never the reopened one.
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY(closing.isNull());
		QVERIFY(!reopened->isHidden());
		QCOMPARE(ItemListPanel::find(m_editor->canvas(), QStringLiteral("notes")), reopened);

		// The normal toggle still works through the command, now on the fresh panel.
		const ControlResult closed = invoke(QStringLiteral("window.item_list"), {{QStringLiteral("surface"), QStringLiteral("notes")}});
		QVERIFY2(closed.ok, qPrintable(closed.errorMessage));
		QVERIFY(!closed.result.value(QStringLiteral("visible")).toBool());
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QCOMPARE(ItemListPanel::find(m_editor->canvas(), QStringLiteral("notes")), static_cast<ItemListPanel*>(nullptr));
	}

	void theAuditRunsItsChecksSeparately()
	{
		QWidget root;
		for (int strip = 0; strip < 2; ++strip)
		{
			auto* group = new QWidget(&root);
			auto* mute = new QPushButton(QStringLiteral("Mute"), group);
			mute->setObjectName(QStringLiteral("mute%1").arg(strip));
		}
		root.show();
		QJsonObject report = auditAccessibility(&root, false, {QStringLiteral("duplicates")});
		QCOMPARE(report.value(QStringLiteral("duplicates_count")).toInt(), 2);  // nothing tells the two apart
		QVERIFY(!report.contains(QStringLiteral("unnamed")));  // a check not run is not reported
		QCOMPARE(report.value(QStringLiteral("summary")).toObject().keys(), QStringList{QStringLiteral("duplicates")});
		int strip = 0;
		for (QWidget* group : root.findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly))
		{
			group->setAccessibleName(QStringLiteral("Strip %1").arg(++strip));
		}
		report = auditAccessibility(&root, false, {QStringLiteral("duplicates"), QStringLiteral("focus")});
		QCOMPARE(report.value(QStringLiteral("duplicates_count")).toInt(), 0);  // each strip's name tells them apart
		QVERIFY(report.contains(QStringLiteral("unreachable")));
		QCOMPARE(accessibilityCheckNames().size(), 5);
		QVERIFY(auditAccessibility(&root, false).contains(QStringLiteral("unnamed_count")));  // the old form runs them all
	}

	void announcementsFollowTheLevelAndTheRepeatWindow()
	{
		QVERIFY(a11y::shouldAnnounce(QStringLiteral("Saved one"), a11y::Politeness::Polite));
		QVERIFY2(!a11y::shouldAnnounce(QStringLiteral("Saved one"), a11y::Politeness::Polite), "the same message within a second");
		const ControlResult errorsOnly = invoke(QStringLiteral("view.announcements"), {{QStringLiteral("level"), QStringLiteral("errors")}});
		QVERIFY2(errorsOnly.ok, qPrintable(errorsOnly.errorMessage));
		QCOMPARE(a11y::announceLevel(), a11y::AnnounceLevel::Errors);
		QVERIFY(!a11y::shouldAnnounce(QStringLiteral("Recording"), a11y::Politeness::Polite));
		QVERIFY(a11y::shouldAnnounce(QStringLiteral("Not done: locked"), a11y::Politeness::Assertive));
		QVERIFY(undo());
		QCOMPARE(a11y::announceLevel(), a11y::AnnounceLevel::All);
		QVERIFY2(redo(), "redo re-applies the stored level through the same pull path");
		QCOMPARE(a11y::announceLevel(), a11y::AnnounceLevel::Errors);
		QVERIFY(!a11y::shouldAnnounce(QStringLiteral("Recording stopped"), a11y::Politeness::Polite));
		QVERIFY(undo());
		QCOMPARE(a11y::announceLevel(), a11y::AnnounceLevel::All);
		QCOMPARE(invoke(QStringLiteral("view.announcements"), {{QStringLiteral("level"), QStringLiteral("loud")}}).errorKind,
			ControlErrorKind::InvalidArgs);

		const ControlResult off = invoke(QStringLiteral("view.announcements"), {{QStringLiteral("level"), QStringLiteral("off")}});
		QVERIFY2(off.ok, qPrintable(off.errorMessage));
		QCOMPARE(a11y::announceLevel(), a11y::AnnounceLevel::Off);
		QVERIFY2(!a11y::shouldAnnounce(QStringLiteral("Not done: muted"), a11y::Politeness::Assertive),
			"off suppresses even assertive messages");
		QVERIFY(!a11y::shouldAnnounce(QStringLiteral("Opened tune"), a11y::Politeness::Polite));
		QVERIFY(undo());
		QCOMPARE(a11y::announceLevel(), a11y::AnnounceLevel::All);
		QVERIFY2(redo(), "redo after undo re-applies off");
		QCOMPARE(a11y::announceLevel(), a11y::AnnounceLevel::Off);
		QVERIFY(!a11y::shouldAnnounce(QStringLiteral("Not done: muted"), a11y::Politeness::Assertive));
		QVERIFY(undo());
		QCOMPARE(a11y::announceLevel(), a11y::AnnounceLevel::All);
	}

	void returningToLastAnnouncedValueCancelsPendingAnnouncement()
	{
		bool pending = false;
		using a11y::detail::ValueChangeAction;
		using a11y::detail::valueChangeAction;
		QCOMPARE(valueChangeAction(QStringLiteral("B"), QStringLiteral("A"), false, pending), ValueChangeAction::Announce);
		pending = false;  // announce() clears the pending flag
		QCOMPARE(valueChangeAction(QStringLiteral("A"), QStringLiteral("B"), true, pending), ValueChangeAction::Defer);
		QVERIFY(pending);
		QCOMPARE(valueChangeAction(QStringLiteral("B"), QStringLiteral("B"), true, pending), ValueChangeAction::NoChange);
		QVERIFY2(!pending, "returning to the settled value must leave nothing for the timer to announce");
	}

	void announcingASettledValueClearsThePendingFlag()
	{
		// A deferred change, then the settled value that is announced: the decision consumes the deferred work, so
		// the flag it set itself must be clear when it returns (ValueAnnouncementState.h).
		bool pending = false;
		using a11y::detail::ValueChangeAction;
		using a11y::detail::valueChangeAction;
		QCOMPARE(valueChangeAction(QStringLiteral("B"), QStringLiteral("A"), true, pending), ValueChangeAction::Defer);
		QVERIFY2(pending, "a deferred change leaves the value for the settle timer");
		QCOMPARE(valueChangeAction(QStringLiteral("C"), QStringLiteral("A"), false, pending), ValueChangeAction::Announce);
		QVERIFY2(!pending, "the announcement consumes the deferred change, so nothing stale may stay pending");
	}

	void aSaveIsAnnounced()
	{
		a11y::watchSongTransitions();
		Song* song = Engine::getSong();
		song->setModified();
		song->noteProjectSaved(m_home.filePath(QStringLiteral("tune.mmpz")));
		QTRY_COMPARE(a11y::lastAnnouncement(), QStringLiteral("Saved tune.mmpz"));
	}

	void aSourceWithoutItsEditorStaysEmpty()
	{
		// A list can outlive the editor it lists: the source must answer its empty state, not dereference the gone editor.
		ItemListSource* notes = itemlists::notes(m_editor, this);
		ItemListSource* points = itemlists::controllerPoints(m_editor, this);
		delete m_editor;  // QPointer in the source is nulled by the deletion
		m_editor = nullptr;
		m_panel = nullptr;
		QCOMPARE(notes->rowCount(), 0);
		QCOMPARE(notes->step(0), 1);  // the grid's floor, as with an open editor at grid 1
		QCOMPARE(notes->step(1), 1);
		QVERIFY(!notes->remove({}));
		QCOMPARE(points->rowCount(), 0);
		QCOMPARE(points->step(0), 1);
		QVERIFY(!points->remove({}));
	}

	void aSourceBuiltWithoutAnEditorStaysEmpty()
	{
		ItemListSource* notes = itemlists::notes(nullptr, this);
		ItemListSource* points = itemlists::controllerPoints(nullptr, this);
		QCOMPARE(notes->rowCount(), 0);
		QCOMPARE(notes->step(0), 1);
		QVERIFY(!notes->remove({}));
		QCOMPARE(points->rowCount(), 0);
		QCOMPARE(points->step(0), 1);
		QVERIFY(!points->remove({}));
	}

private:
	//! The row @a source shows for clip @a id, or -1.
	int clipsRowForId(ItemListSource* source, const QString& id) const
	{
		for (int row = 0; row < source->rowCount(); ++row)
		{
			if (source->rowId(row) == id) { return row; }
		}
		return -1;
	}

	//! Delete @a clip and immediately create its replacement at the same start, with nothing allocated between
	//! the free and the new MidiClip, so the new clip reuses the freed chunk's address.
	Clip* replaceClip(Clip* clip)
	{
		const int start = clip->startPosition().getTicks();
		m_track->removeClip(clip);
		delete clip;
		return m_track->createClip(TimePos(start));
	}

	QTemporaryDir m_home;
	InstrumentTrack* m_track = nullptr;
	MidiClip* m_clip = nullptr;
	NoteEditor* m_editor = nullptr;
	ItemListPanel* m_panel = nullptr;
};

QTEST_MAIN(ItemListPanelTest)
#include "ItemListPanelTest.moc"
