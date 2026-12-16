/*
 * MidiClipView.cpp - implementation of class MidiClipView which displays notes
 *
 * Copyright (c) 2004-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
 * Copyright (c) 2005-2007 Danny McRae <khjklujn/at/yahoo.com>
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

#include "MidiClipView.h"


#include <algorithm>
#include <QApplication>
#include <QCursor>
#include <QInputDialog>
#include <QMenu>
#include <QPainter>
#include <set>

#include "AutomationEditor.h"
#include "ClipEditsMenu.h"
#include "ClipLinks.h"
#include "ConfigManager.h"
#include "ControlClipLinkSupport.h"
#include "ControlRegistry.h"
#include "DeprecationHelper.h"
#include "GuiApplication.h"
#include "LinkedClipEdits.h"
#include "MainWindow.h"
#include "NoteEditor.h"
#include "InstrumentTrackView.h"
#include "MidiClip.h"
#include "PianoRoll.h"
#include "ProjectJournal.h"
#include "RenameDialog.h"
#include "SongEditor.h"
#include "TrackContainerView.h"
#include "TrackView.h"

namespace lmms::gui
{

namespace
{

void setMidiClipName(MidiClip* clip, const QString& name)
{
	if (clip->name() == name) { return; }
	QVector<JournallingObject*> toCheckpoint;
	if (clip->linkId() > 0)
	{
		for (Clip* member : ClipLinks::groupOf(clip)) { toCheckpoint.append(member); }
	}
	else { toCheckpoint.append(clip); }
	if (ProjectJournal* journal = Engine::projectJournal(); journal != nullptr)
	{
		journal->addJournalCheckPoint(toCheckpoint);
	}
	clip->setName(name);
	Engine::getSong()->setModified();
}

std::vector<ControllerPoint> controllerPrefix(const ControllerLane& lane, tick_t end)
{
	std::vector<ControllerPoint> points;
	for (const ControllerPoint& point : lane.points)
	{
		if (point.tick <= end) { points.push_back(point); }
	}
	const int endValue = lane.valueAt(end);
	if (points.empty()) { points.push_back({end, endValue}); }
	else if (points.back().tick < end && points.back().value != endValue) { points.push_back({end, endValue}); }
	return points;
}

std::vector<ControllerPoint> controllerSegment(const ControllerLane& lane, tick_t start, tick_t end)
{
	std::vector<ControllerPoint> points{{0, lane.valueAt(start)}};
	for (const ControllerPoint& point : lane.points)
	{
		if (point.tick > start && point.tick < end) { points.push_back({point.tick - start, point.value}); }
	}
	const int endValue = lane.valueAt(end);
	if (points.back().value != endValue) { points.push_back({end - start, endValue}); }
	return points;
}

} // namespace

constexpr int BeatStepButtonOffset = 4;

MidiClipView::MidiClipView( MidiClip* clip, TrackView* parent ) :
	ClipView( clip, parent ),
	m_clip( clip ),
	m_paintPixmap(),
	m_noteFillColor(255, 255, 255, 220),
	m_noteBorderColor(255, 255, 255, 220),
	m_mutedNoteFillColor(100, 100, 100, 220),
	m_mutedNoteBorderColor(100, 100, 100, 220),
	// TODO if this option is ever added to the GUI, rename it to legacysepattern
	m_legacySEPattern(ConfigManager::inst()->value("ui", "legacysebb", "0").toInt())
{
	connect( getGUI()->pianoRoll(), SIGNAL(currentMidiClipChanged()),
			this, SLOT(update()));
	update();

	setStyle( QApplication::style() );
}




MidiClip* MidiClipView::getMidiClip()
{
	return m_clip;
}




void MidiClipView::update()
{
	const bool linked = m_clip->linkId() > 0;
	const QString label = m_clip->name().isEmpty() ? tr("MIDI clip") : tr("MIDI clip: %1").arg(m_clip->name());
	setAccessibleName(linked ? tr("Linked %1").arg(label) : label);
	setAccessibleDescription(linked ? tr("This MIDI clip is linked. Its notes, name and colour are shared.") : label);
	setToolTip(linked ? tr("%1 (linked)").arg(m_clip->name()) : m_clip->name());

	ClipView::update();
}




void MidiClipView::openInPianoRoll()
{
	auto pRoll = getGUI()->pianoRoll();
	pRoll->setCurrentMidiClip(m_clip);
	// The note editor is the detail panel's editor; the classic piano roll keeps the clip too,
	// for live recording and chord stamping (docs/NOTE-EDITOR.md §7).
	if (getGUI()->noteEditor() != nullptr) { getGUI()->noteEditor()->setClip(m_clip); }
	getGUI()->mainWindow()->revealPanel(QStringLiteral("detail"));
}





void MidiClipView::setGhostInPianoRoll()
{
	// The ghost lives in the classic piano roll (the note editor has none), so that is what is shown.
	auto pRoll = getGUI()->pianoRoll();
	pRoll->setGhostMidiClip(m_clip);
	if (!pRoll->isVisible()) { getGUI()->mainWindow()->toggleClassicPianoRollWin(); }
	else { pRoll->raise(); pRoll->activateWindow(); }  // already open: bring it forward, never hide it
}

void MidiClipView::setGhostInAutomationEditor()
{
	auto aEditor = getGUI()->automationEditor();
	aEditor->setGhostMidiClip(m_clip);
	getGUI()->mainWindow()->revealPanel(QStringLiteral("automation"));
}

void MidiClipView::resetName() { setMidiClipName(m_clip, QString()); }




void MidiClipView::changeName()
{
	QString s = m_clip->name();
	RenameDialog rename_dlg( s );
	rename_dlg.exec();
	setMidiClipName(m_clip, s);
}




void MidiClipView::transposeSelection()
{
	const auto selection = getClickedClips();

	// Calculate the key boundaries for all clips
	int highest = 0;
	int lowest = NumKeys - 1;
	for (ClipView* clipview: selection)
	{
		if (auto mcv = qobject_cast<MidiClipView*>(clipview))
		{
			if (auto bounds = boundsForNotes(mcv->getMidiClip()->notes()))
			{
				lowest = std::min(bounds->lowest, lowest);
				highest = std::max(bounds->highest, highest);
			}
		}
	}

	int semitones = QInputDialog::getInt(this, tr("Transpose"), tr("Semitones to transpose by:"),
		/*start*/ 0, /*min*/ -lowest, /*max*/ (NumKeys - 1 - highest));

	transposeClips(selection, semitones);
}




void MidiClipView::transposeClips(QVector<ClipView*> clipvs, int semitones)
{
	if (semitones == 0) { return; }

	// The clips whose notes move, and the track of EVERY member of their link groups: notesChanged()
	// mirrors the edit onto the peers (ClipLinks::mirrorContent), so a member on a track this
	// selection never names is rewritten by the same gesture and its prior state has to be recorded
	// too. One step for the whole gesture (docs/LINKED-CLIPS.md §6.4), as the command path's
	// note.transpose gets from ControlRegistry::runHandler's merge.
	QVector<MidiClip*> clips;
	QVector<Track*> tracks;
	// One representative per link group: notesChanged() mirrors the transpose onto every peer,
	// so transposing a second selected peer would apply the relative shift a second time
	// (cluster new-p16-113). Unlinked clips (linkId<=0) are always distinct.
	std::set<int> seenLinkGroups;
	for (ClipView* clipview: clipvs)
	{
		auto mcv = qobject_cast<MidiClipView*>(clipview);
		if (!mcv) { continue; }

		MidiClip* clip = mcv->getMidiClip();
		if (clip->notes().empty()) { continue; }
		if (clip->linkId() > 0 && !seenLinkGroups.insert(clip->linkId()).second) { continue; }
		clips.append(clip);

		const QVector<Clip*> group = clip->linkId() > 0 ? ClipLinks::groupOf(clip)
			: QVector<Clip*>{clip};
		for (Clip* member: group)
		{
			Track* track = member->getTrack();
			if (track != nullptr && !tracks.contains(track)) { tracks.append(track); }
		}
	}
	if (clips.isEmpty()) { return; }

	QVector<JournallingObject*> touched;
	for (Track* track: tracks) { touched.append(track); }
	ProjectJournal* journal = Engine::projectJournal();
	const int mark = journal != nullptr ? journal->undoDepth() : -1;
	if (journal != nullptr) { journal->addJournalCheckPoint(touched); }

	for (MidiClip* clip: clips)
	{
		for (Note* note: clip->notes())
		{
			note->setKey(note->key() + semitones);
		}
		clip->notesChanged();
	}
	// The mirror pushes its own checkpoint for the peers it rewrites; fold it into this gesture's
	// step so one Ctrl+Z returns the whole group (the same merge an arranger drag makes,
	// ArrangementEdits.cpp applyDrop()).
	if (journal != nullptr && mark >= 0) { journal->mergeCheckpointsFrom(mark); }

	// At least one clip must have notes to show the transpose dialog, so something *has* changed
	Engine::getSong()->setModified();
}




void MidiClipView::constructContextMenu( QMenu * _cm )
{
	bool isBeat = m_clip->type() == MidiClip::Type::BeatClip;

	auto a = new QAction(embed::getIconPixmap("piano"), tr("Open in piano-roll"), _cm);
	_cm->insertAction( _cm->actions()[0], a );
	connect( a, SIGNAL(triggered(bool)),
					this, SLOT(openInPianoRoll()));

	auto b = new QAction(embed::getIconPixmap("ghost_note"), tr("Set as ghost in piano-roll"), _cm);
	if( m_clip->empty() ) { b->setEnabled( false ); }
	_cm->insertAction( _cm->actions()[1], b );
	connect( b, SIGNAL(triggered(bool)),
					this, SLOT(setGhostInPianoRoll()));

	auto c = new QAction(embed::getIconPixmap("automation_ghost_note"), tr("Set as ghost in automation editor"), _cm);
	if (m_clip->empty()) { c->setEnabled(false); }
	_cm->insertAction(_cm->actions()[2], c);
	connect(c, &QAction::triggered, this, &MidiClipView::setGhostInAutomationEditor);

	_cm->insertSeparator(_cm->actions()[3]);
	_cm->addSeparator();

	_cm->addAction( embed::getIconPixmap( "edit_erase" ),
			tr( "Clear all notes" ), m_clip, SLOT(clear()));

	if (canMergeSelection(getClickedClips()))
	{
		auto mergeAction = _cm->addAction(
			embed::getIconPixmap("edit_merge"),
			tr("Merge Selection") );
		connect( mergeAction, &QAction::triggered, this,
			[this]() { mergeClips(getClickedClips()); } );
	}

	auto clearOutOfBoundsAction = _cm->addAction(embed::getIconPixmap("clear_notes_out_of_bounds"), tr("Clear notes out of bounds"));
	connect( clearOutOfBoundsAction, &QAction::triggered, this,
		[this]() { bulkClearNotesOutOfBounds(getClickedClips()); } );

	if (!isBeat)
	{
		_cm->addAction(embed::getIconPixmap("scale"), tr("Transpose"), this, &MidiClipView::transposeSelection);
	}
	else
	{
		// 0.5.0 L07 (ED-085): the chance and ratchet of the step under the menu (ClipEditsMenu.cpp).
		// Luna cluster 3261: the product and the `- 1` were `int`, so a malformed step count
		// (a negative or astronomically large one loaded from a project) overflowed here.
		const QPoint at = mapFromGlobal(QCursor::pos());
		// new-p14-176: the loader allows up to INT_MAX / (2 * ticksPerBar) steps, so a cursor well across
		// the clip overflowed the product in int; widen one operand before the multiplication.
		const qint64 step = static_cast<qint64>(at.x() - BORDER_WIDTH) * m_clip->m_steps
			/ std::max(1, width() - BORDER_WIDTH * 2);
		addStepEditsMenu(_cm, m_clip,
			static_cast<int>(std::clamp(step, qint64{0}, qint64{std::max(0, m_clip->m_steps - 1)})));
	}
	_cm->addSeparator();
	if (m_clip->linkId() > 0)
	{
		auto makeUniqueAction = _cm->addAction(embed::getIconPixmap("edit_copy"), tr("Make Unique"));
		connect( makeUniqueAction, &QAction::triggered, this, [this]() {
			ControlRegistry::instance()->invoke(QStringLiteral("clip.link_make_unique"),
				{{QStringLiteral("clip"), control::cliplink::clipIdOf(m_clip)}});
		} );
	}

	_cm->addAction( embed::getIconPixmap( "reload" ), tr( "Reset name" ),
						this, SLOT(resetName()));
	_cm->addAction( embed::getIconPixmap( "edit_rename" ),
						tr( "Change name" ),
						this, SLOT(changeName()));

	if (isBeat)
	{
		_cm->addSeparator();

		_cm->addAction( embed::getIconPixmap( "step_btn_add" ),
			tr( "Add steps" ), m_clip, SLOT(addSteps()));
		_cm->addAction( embed::getIconPixmap( "step_btn_remove" ),
			tr( "Remove steps" ), m_clip, SLOT(removeSteps()));
		_cm->addAction( embed::getIconPixmap( "step_btn_duplicate" ),
			tr( "Clone Steps" ), m_clip, SLOT(cloneSteps()));
	}
}



bool MidiClipView::canMergeSelection(QVector<ClipView*> clipvs)
{
	// Can't merge a single Clip
	if (clipvs.size() < 2) { return false; }

	// We check if the owner of the first Clip is an Instrument Track
	bool isInstrumentTrack = dynamic_cast<InstrumentTrackView*>(clipvs.at(0)->getTrackView());

	// Then we create a set with all the Clips owners
	std::set<TrackView*> ownerTracks;
	for (auto clipv: clipvs) { ownerTracks.insert(clipv->getTrackView()); }

	// Can merge if there's only one owner track and it's an Instrument Track
	return isInstrumentTrack && ownerTracks.size() == 1;
}

void MidiClipView::mergeClips(QVector<ClipView*> clipvs)
{
	// Get the track that we are merging Clips in
	auto track = dynamic_cast<InstrumentTrack*>(clipvs.at(0)->getTrackView()->getTrack());

	if (!track)
	{
		qWarning("Warning: Couldn't retrieve InstrumentTrack in mergeClips()");
		return;
	}

	// For Undo/Redo
	track->addJournalCheckPoint();
	track->saveJournallingState(false);

	// Find the earliest position of all the selected ClipVs
	const auto earliestClipV = std::min_element(clipvs.constBegin(), clipvs.constEnd(),
		[](ClipView* a, ClipView* b)
		{
			return a->getClip()->startPosition() <
				b->getClip()->startPosition();
		}
	);
	const TimePos earliestPos = (*earliestClipV)->getClip()->startPosition();

	// Find the latest position of all the selected ClipVs
	const auto latestClipV = std::max_element(clipvs.constBegin(), clipvs.constEnd(),
	[](ClipView* a, ClipView* b)
	{
		return a->getClip()->endPosition() <
			b->getClip()->endPosition();
	}
	);
	const TimePos latestPos = (*latestClipV)->getClip()->endPosition();


	// Create a clip where all notes will be added
	auto newMidiClip = dynamic_cast<MidiClip*>(track->createClip(earliestPos));
	if (!newMidiClip)
	{
		qWarning("Warning: Failed to convert Clip to MidiClip on mergeClips");
		return;
	}

	newMidiClip->saveJournallingState(false);

	// Add the notes and remove the Clips that are being merged
	for (auto clipv: clipvs)
	{
		// Convert ClipV to MidiClipView
		auto mcView = dynamic_cast<MidiClipView*>(clipv);

		if (!mcView)
		{
			qWarning("Warning: Non-MidiClip Clip on InstrumentTrack");
			continue;
		}

		const NoteVector& currentClipNotes = mcView->getMidiClip()->notes();
		TimePos mcViewPos = mcView->getMidiClip()->startPosition() + mcView->getMidiClip()->startTimeOffset();

		const TimePos clipStartTime = -mcView->getMidiClip()->startTimeOffset();
		const TimePos clipEndTime = mcView->getMidiClip()->length() - mcView->getMidiClip()->startTimeOffset();

		for (Note* note: currentClipNotes)
		{
			const TimePos newNoteStart = std::max(note->pos(), clipStartTime);
			const TimePos newNoteEnd = std::min(note->endPos(), clipEndTime);
			const TimePos newLength = newNoteEnd - newNoteStart;
			if (newLength > 0)
			{
				Note* newNote = newMidiClip->addNote(*note, false);
				newNote->setPos(newNoteStart + (mcViewPos - earliestPos));
				newNote->setLength(newLength);
			}
		}

		// Merge the visible controller window in the same song-time frame as this clip's notes.
		// setControllerPoints keeps one point per tick, so a later clip in clipvs wins a collision.
		const tick_t controllerStart = -mcView->getMidiClip()->startTimeOffset().getTicks();
		const tick_t controllerEnd = mcView->getMidiClip()->length().getTicks()
			- mcView->getMidiClip()->startTimeOffset().getTicks();
		const tick_t controllerShift = mcView->getMidiClip()->startPosition().getTicks() - earliestPos.getTicks();
		for (const ControllerLane& lane : mcView->getMidiClip()->controllers().lanes())
		{
			std::vector<ControllerPoint> points;
			if (const ControllerLane* existing = newMidiClip->controllers().lane(lane.kind, lane.controller))
			{
				points = existing->points;
			}
			for (ControllerPoint point : controllerSegment(lane, controllerStart, controllerEnd))
			{
				point.tick += controllerShift;
				points.push_back(point);
			}
			newMidiClip->setControllerPoints(lane.kind, lane.controller, std::move(points));
		}

		// We disable the journalling system before removing, so the
		// removal doesn't get added to the undo/redo history
		clipv->getClip()->saveJournallingState(false);
		// No need to check for nullptr because we check while building the clipvs QVector
		clipv->remove();
	}

	// Update length to extend from the start of the first clip to the end of the last clip
	newMidiClip->changeLength(latestPos - earliestPos);
	newMidiClip->setAutoResize(false);
	// Rearrange notes because we might have moved them
	newMidiClip->rearrangeAllNotes();
	// Restore journalling states now that the operation is finished
	newMidiClip->restoreJournallingState();
	track->restoreJournallingState();
	// Update song
	Engine::getSong()->setModified();
	getGUI()->songEditor()->update();
}

void MidiClipView::clearNotesOutOfBounds()
{
	// This shared note-content edit replaces a clip, so capture every linked track as ONE undo step.
	if (m_clip->linkId() > 0) { ClipLinks::checkpointGroupTracks(m_clip); }
	else { m_clip->getTrack()->addJournalCheckPoint(); }
	m_clip->getTrack()->saveJournallingState(false);

	// The clone keeps this clip's linkId and joins the track, so it is a member
	// of the link group from the moment it exists. Its edits below would then
	// mirror onto this clip and its peers: a clear would empty the group before
	// the loop reads this clip's notes, and each add would overwrite them. So
	// the clone is built with mirroring suspended, and the peers keep their
	// notes. remove() edits no notes.
	ClipLinks::MirroringSuspension noMirroring;
	auto newClip = m_clip->clone();
	newClip->clearNotes();

	TimePos startBound = -m_clip->startTimeOffset();
	TimePos endBound = m_clip->length() - m_clip->startTimeOffset();

	for (Note const* note: m_clip->m_notes)
	{
		const TimePos newNoteStart = std::max(note->pos(), startBound) - startBound;
		const TimePos newNoteEnd = std::min(note->endPos(), endBound) - startBound;
		const TimePos newLength = newNoteEnd - newNoteStart;
		if (newLength > 0)
		{
			Note newNote = Note{*note};
			newNote.setPos(newNoteStart);
			newNote.setLength(newLength);
			newClip->addNote(newNote, false);
		}
	}
	for (const ControllerLane& lane : m_clip->controllers().lanes())
	{
		newClip->setControllerPoints(lane.kind, lane.controller,
			controllerSegment(lane, startBound.getTicks(), endBound.getTicks()));
	}
	newClip->setStartTimeOffset(0);
	newClip->changeLength(m_clip->length());
	newClip->updateLength();

	// The group's other members take the same shared notes. Each instance keeps its independent source window.
	Track* track = m_clip->getTrack();
	remove();
	ClipLinks::adoptTrimmedContent(newClip);
	track->restoreJournallingState();
}

void MidiClipView::bulkClearNotesOutOfBounds(QVector<ClipView*> clipvs)
{
	for (auto clipv: clipvs)
	{
		// Convert ClipV to MidiClipView
		auto mcView = dynamic_cast<MidiClipView*>(clipv);
		if (!mcView)
		{
			qWarning("Warning: Non-MidiClip Clip on InstrumentTrack");
			continue;
		}
		mcView->clearNotesOutOfBounds();
	}
	Engine::getSong()->setModified();
	getGUI()->songEditor()->update();
}


void MidiClipView::mousePressEvent( QMouseEvent * _me )
{
	const auto pos = position(_me);

	bool displayPattern = fixedClips() || (pixelsPerBar() >= 96 && m_legacySEPattern);
	if (_me->button() == Qt::LeftButton && m_clip->m_clipType == MidiClip::Type::BeatClip && displayPattern
		&& pos.y() > BeatStepButtonOffset && pos.y() < BeatStepButtonOffset + m_stepBtnOff.height())

	// when mouse button is pressed in pattern mode

	{
//	get the step number that was clicked on. As in wheelEvent above, a float index is only exact
//	up to 2^24 steps, so the offset is widened before the multiplication.
		const qint64 step = static_cast<qint64>(pos.x() - BORDER_WIDTH) * m_clip->m_steps
			/ std::max(1, width() - BORDER_WIDTH * 2);

//	debugging to ensure we get the correct step...
//		qDebug( "Step (%lld) %d", static_cast<long long>(step), static_cast<int>(step) );

		if( step >= m_clip->m_steps )
		{
			qDebug( "Something went wrong in clip.cpp: step %lld doesn't exist in clip!",
				static_cast<long long>(step) );
			return;
		}

		const int stepIndex = static_cast<int>( step );
		Note * n = m_clip->noteAtStep( stepIndex );

		if( n == nullptr )
		{
			m_clip->addStepNote( stepIndex );
		}
		else // note at step found
		{
			m_clip->addJournalCheckPoint();
			m_clip->setStep( stepIndex, false );
		}

		Engine::getSong()->setModified();
		update();

		if( getGUI()->pianoRoll()->currentMidiClip() == m_clip )
		{
			getGUI()->pianoRoll()->update();
		}
	}
	else

	// if not in pattern mode, let parent class handle the event

	{
		ClipView::mousePressEvent( _me );
	}
}

void MidiClipView::mouseDoubleClickEvent(QMouseEvent *_me)
{
	if (m_trackView->trackContainerView()->knifeMode()) { return; }

	if( _me->button() != Qt::LeftButton )
	{
		_me->ignore();
		return;
	}
	if( m_clip->m_clipType == MidiClip::Type::MelodyClip || !fixedClips() )
	{
		openInPianoRoll();
	}
}




void MidiClipView::wheelEvent(QWheelEvent * we)
{
	const auto pos = we->position().toPoint();
	if(m_clip->m_clipType == MidiClip::Type::BeatClip &&
				(fixedClips() || pixelsPerBar() >= 96) &&
				pos.y() > height() - m_stepBtnOff.height())
	{
//	get the step number that was wheeled on. The count may be millions of steps, and a float
//	is only exact up to 2^24: (x - border) * steps / width landed on the neighbouring step for
//	a clip near the loader's limit. Widen the offset before multiplying, as the step menu does.
		const qint64 step = static_cast<qint64>(pos.x() - BORDER_WIDTH) * m_clip->m_steps
			/ std::max(1, width() - BORDER_WIDTH * 2);

		if( step >= m_clip->m_steps )
		{
			return;
		}

		Note * n = m_clip->noteAtStep( static_cast<int>( step ) );
		const int direction = (we->angleDelta().y() > 0 ? 1 : -1) * (we->inverted() ? -1 : 1);
		if(!n && direction > 0)
		{
			n = m_clip->addStepNote( static_cast<int>( step ) );
			n->setVolume( 0 );
		}
		if( n != nullptr )
		{
			int vol = n->getVolume();
			if(direction > 0)
			{
				n->setVolume( qMin( 100, vol + 5 ) );
			}
			else
			{
				n->setVolume( qMax( 0, vol - 5 ) );
			}
			m_clip->notesChanged();

			Engine::getSong()->setModified();
			update();
			m_clip->updatePatternTrack();
		}
		we->accept();
	}
	else
	{
		ClipView::wheelEvent(we);
	}
}


static int computeNoteRange(int minKey, int maxKey)
{
	return (maxKey - minKey) + 1;
}


int MidiClipView::beatStepCountToPaint(int steps, int drawableWidth)
{
	const int stepCount = std::max(1, steps);
	return drawableWidth / stepCount > 0 ? stepCount : 0;
}

void MidiClipView::paintEvent( QPaintEvent * )
{
	QPainter painter( this );

	if( !needsUpdate() )
	{
		painter.drawPixmap( 0, 0, m_paintPixmap );
		return;
	}

	setNeedsUpdate( false );

	if (m_paintPixmap.isNull() || m_paintPixmap.size() != size())
	{
		m_paintPixmap = QPixmap(size());
	}

	QPainter p( &m_paintPixmap );

	QColor c;
	bool const muted = m_clip->getTrack()->isMuted() || m_clip->isMuted();
	bool current = getGUI()->pianoRoll()->currentMidiClip() == m_clip;
	bool beatClip = m_clip->m_clipType == MidiClip::Type::BeatClip;

	if( beatClip )
	{
		// Do not paint PatternClips how we paint MidiClips
		c = patternClipBackground();
	}
	else
	{
		c = getColorForDisplay( painter.background().color() );
	}

	// invert the gradient for the background in the B&B editor
	QLinearGradient lingrad( 0, 0, 0, height() );
	lingrad.setColorAt( beatClip ? 0 : 1, c.darker( 300 ) );
	lingrad.setColorAt( beatClip ? 1 : 0, c );

	// paint a black rectangle under the clip to prevent glitches with transparent backgrounds
	p.fillRect( rect(), QColor( 0, 0, 0 ) );

	if( gradient() )
	{
		p.fillRect( rect(), lingrad );
	}
	else
	{
		p.fillRect( rect(), c );
	}

	// Check whether we will paint a text box and compute its potential height
	// This is needed so we can paint the notes underneath it.
	bool const drawTextBox = !m_clip->name().isEmpty();

	// TODO Warning! This might cause problems if ClipView::paintTextLabel changes
	int textBoxHeight = 0;
	const int textTop = BORDER_WIDTH + 1;
	if (drawTextBox)
	{
		QFont labelFont = this->font();
		labelFont.setHintingPreference( QFont::PreferFullHinting );

		QFontMetrics fontMetrics(labelFont);
		textBoxHeight = fontMetrics.height() + 2 * textTop;
	}

	// Compute pixels per bar
	const int baseWidth = fixedClips() ? parentWidget()->width() - 2 * BORDER_WIDTH
						: width() - BORDER_WIDTH;
	const float pixelsPerBar = 1.0f * baseWidth / m_clip->length() * TimePos::ticksPerBar();

	const int offset = m_clip->startTimeOffset();

	// Length of one bar/beat in the [0,1] x [0,1] coordinate system
	const float tickLength = 1.0f / m_clip->length();

	const int x_base = BORDER_WIDTH;

	bool displayPattern = fixedClips() || (pixelsPerBar >= 96 && m_legacySEPattern);
	NoteVector const & noteCollection = m_clip->m_notes;

	// Beat clip paint event (on BB Editor)
	if (beatClip && displayPattern)
	{
		QPixmap stepon0;
		QPixmap stepon200;
		QPixmap stepoff;
		QPixmap stepoffl;
		QPixmap stephighlight;
		const int steps = std::max(1, m_clip->m_steps);
		const int w = width() - 2 * BORDER_WIDTH;
		const int stepsToPaint = beatStepCountToPaint(steps, w);

		// scale step graphics to fit the beat clip length
		stepon0
			= m_stepBtnOn0.scaled(w / steps, m_stepBtnOn0.height(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
		stepon200 = m_stepBtnOn200.scaled(
			w / steps, m_stepBtnOn200.height(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
		stepoff
			= m_stepBtnOff.scaled(w / steps, m_stepBtnOff.height(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
		stepoffl = m_stepBtnOffLight.scaled(
			w / steps, m_stepBtnOffLight.height(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
		stephighlight = m_stepBtnHighlight.scaled(
			w / steps, m_stepBtnHighlight.height(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);

		for (int it = 0; it < stepsToPaint; it++)	// go through the steps with visible buttons
		{
			Note* n = m_clip->noteAtStep(it);

			// figure out x and y coordinates for step graphic
			const int x = BORDER_WIDTH + static_cast<int>(static_cast<qint64>(it) * w / steps);
			const int y = BeatStepButtonOffset;

			const bool isAtPlayPos = Engine::getSong()->getPlayPos(Song::PlayMode::Pattern) * TimePos::stepsPerBar() / TimePos::ticksPerBar() == it
				&& Engine::getSong()->playMode() == Song::PlayMode::Pattern;

			if (n)
			{
				const int vol = n->getVolume();
				p.drawPixmap(x, y, stepoffl);
				p.drawPixmap(x, y, stepon0);
				p.setOpacity(std::sqrt(vol / 200.0));
				p.drawPixmap(x, y, stepon200);
				p.setOpacity(1);
			}
			else if ((it / 4) % 2)
			{
				p.drawPixmap(x, y, stepoffl);
			}
			else
			{
				p.drawPixmap(x, y, stepoff);
			}
			if (isAtPlayPos)
			{
				p.drawPixmap(x, y, stephighlight);
			}
		} // end for loop

		// draw a transparent rectangle over muted clips
		if (muted)
		{
			p.setBrush(mutedBackgroundColor());
			p.setOpacity(0.5);
			p.drawRect(0, 0, width(), height());
		}
	}
	// Melody clip and Beat clip (on Song Editor) paint event
	else if
	(
		!noteCollection.empty() &&
			(m_clip->m_clipType == MidiClip::Type::MelodyClip ||
			m_clip->m_clipType == MidiClip::Type::BeatClip)
	)
	{
		// Compute the minimum and maximum key in the clip
		// so that we know how much there is to draw.
		int maxKey = std::numeric_limits<int>::min();
		int minKey = std::numeric_limits<int>::max();

		for (Note const * note : noteCollection)
		{
			int const key = note->key();
			maxKey = qMax( maxKey, key );
			minKey = qMin( minKey, key );
		}

		// If needed adjust the note range so that we always have paint a certain interval
		int const minimalNoteRange = 12; // Always paint at least one octave
		int const actualNoteRange = computeNoteRange(minKey, maxKey);

		if (actualNoteRange < minimalNoteRange)
		{
			int missingNumberOfNotes = minimalNoteRange - actualNoteRange;
			minKey = std::max(0, minKey - missingNumberOfNotes / 2);
			maxKey = maxKey + missingNumberOfNotes / 2;
			if (missingNumberOfNotes % 2 == 1)
			{
				// Put more range at the top to bias drawing towards the bottom
				++maxKey;
			}
		}

		int const adjustedNoteRange = computeNoteRange(minKey, maxKey);

		// Transform such that [0, 1] x [0, 1] paints in the correct area
		float distanceToTop = textBoxHeight;

		// This moves the notes smoothly under the text
		int widgetHeight = height();
		int fullyAtTopAtLimit = MINIMAL_TRACK_HEIGHT;
		int fullyBelowAtLimit = 4 * fullyAtTopAtLimit;
		if (widgetHeight <= fullyBelowAtLimit)
		{
			if (widgetHeight <= fullyAtTopAtLimit)
			{
				distanceToTop = 0;
			}
			else
			{
				float const a = 1. / (fullyAtTopAtLimit - fullyBelowAtLimit);
				float const b = - float(fullyBelowAtLimit) / (fullyAtTopAtLimit - fullyBelowAtLimit);
				float const scale = a * widgetHeight + b;
				distanceToTop = (1. - scale) * textBoxHeight;
			}
		}

		int const notesBorder = 4; // Border for the notes towards the top and bottom in pixels

		// The relevant painting code starts here
		p.save();

		p.translate(0., distanceToTop + notesBorder);
		p.scale(width(), height() - distanceToTop - 2 * notesBorder);

		// set colour based on mute status
		QColor noteFillColor = muted ? getMutedNoteFillColor().lighter(200)
									 : (c.lightness() > 175 ? getNoteFillColor().darker(400) : getNoteFillColor());
		QColor noteBorderColor = muted ? getMutedNoteBorderColor()
									   : (hasCustomColor() ? c.lighter(200) : getNoteBorderColor());

		bool const drawAsLines = height() < 64;
		if (drawAsLines)
		{
			p.setPen(noteFillColor);
		}
		else
		{
			p.setPen(noteBorderColor);
			p.setRenderHint(QPainter::Antialiasing);
		}

		// Needed for Qt5 although the documentation for QPainter::setPen(QColor) as it's used above
		// states that it should already set a width of 0.
		QPen pen = p.pen();
		pen.setWidth(0);
		p.setPen(pen);

		float const noteHeight = 1. / adjustedNoteRange;

		// scan through all the notes and draw them on the clip
		for (Note const * currentNote : noteCollection)
		{
			// Map to 0, 1, 2, ...
			int mappedNoteKey = currentNote->key() - minKey;
			int invertedMappedNoteKey = adjustedNoteRange - mappedNoteKey - 1;

			float const noteStartX = (currentNote->pos() + offset) * tickLength;
			float const noteLength = currentNote->length() * tickLength;

			float const noteStartY = invertedMappedNoteKey * noteHeight;

			QRectF noteRectF( noteStartX, noteStartY, noteLength, noteHeight);
			if (drawAsLines)
			{
				p.drawLine(QPointF(noteStartX, noteStartY + 0.5 * noteHeight),
					   QPointF(noteStartX + noteLength, noteStartY + 0.5 * noteHeight));
			}
			else
			{
				p.fillRect( noteRectF, noteFillColor );
				p.drawRect( noteRectF );
			}
		}

		p.restore();
	}

	// bar lines
	const int lineSize = 3;
	p.setPen( c.darker( 200 ) );

	for(float t = (offset % TimePos::ticksPerBar()) * pixelsPerBar / TimePos::ticksPerBar(); t < m_clip->length(); t += pixelsPerBar)
	{
		p.drawLine( x_base + t - 1,
				BORDER_WIDTH,
				x_base + t - 1,
				BORDER_WIDTH + lineSize );
		p.drawLine( x_base + t - 1,
				rect().bottom() - ( lineSize + BORDER_WIDTH ),
				x_base + t - 1,
				rect().bottom() - BORDER_WIDTH );
	}

	// clip name
	if (drawTextBox)
	{
		paintTextLabel(m_clip->name(), p);
	}
	if (m_clip->linkId() > 0)
	{
		p.save();
		p.setRenderHint(QPainter::Antialiasing, true);
	const QColor marker = c.lightness() > 128 ? c.darker(260) : c.lighter(240);
		p.setPen(QPen(marker, 1.4));
		p.setBrush(Qt::NoBrush);
		p.drawRoundedRect(QRectF(width() - 20, 4, 10, 6), 3, 3);
		p.drawRoundedRect(QRectF(width() - 15, 7, 10, 6), 3, 3);
		p.restore();
	}

	if( !( fixedClips() && beatClip ) )
	{
		// inner border
		p.setPen( c.lighter( current ? 160 : 130 ) );
		p.drawRect( 1, 1, rect().right() - BORDER_WIDTH,
			rect().bottom() - BORDER_WIDTH );

		// outer border
		p.setPen( current ? c.lighter( 130 ) : c.darker( 300 ) );
		p.drawRect( 0, 0, rect().right(), rect().bottom() );
	}

	// draw the 'muted' pixmap only if the clip was manually muted
	if( m_clip->isMuted() )
	{
		const int spacing = BORDER_WIDTH;
		const int size = 14;
		p.drawPixmap( spacing, height() - ( size + spacing ),
			embed::getIconPixmap( "muted", size, size ) );
	}
	
	if (m_marker)
	{
		p.setPen(markerColor());
		p.drawLine(m_markerPos, rect().bottom(), m_markerPos, rect().top());
	}

	painter.drawPixmap( 0, 0, m_paintPixmap );
}


bool MidiClipView::destructiveSplitClip(const TimePos pos)
{
	const TimePos splitPos = m_initialClipPos + pos;
	const TimePos internalSplitPos = pos - m_clip->startTimeOffset();

	// Don't split if we slid off the Clip or if we're on the clip's start/end
	// Cutting at exactly the start/end position would create a zero length
	// clip (bad), and a clip the same length as the original one (pointless).
	if (splitPos <= m_initialClipPos || splitPos >= m_initialClipEnd) { return false; }

	// Linked content stays shared: splitting changes only this instance's window, and both pieces
	// continue to expose the same note list.
	if (m_clip->linkId() > 0) { return ClipView::splitClip(pos); }

	m_clip->getTrack()->addJournalCheckPoint();
	m_clip->getTrack()->saveJournallingState(false);

	// Both halves are clones that join this clip's link group as they are made
	// (see clearNotesOutOfBounds): built with mirroring suspended, so neither
	// clear nor copy reaches this clip's notes before the loops below read them.
	ClipLinks::MirroringSuspension noMirroring;
	auto leftClip = m_clip->clone();
	leftClip->clearNotes();
	auto rightClip =  m_clip->clone();
	rightClip->clearNotes();

	for (Note const* note : m_clip->m_notes)
	{
		if (note->pos() >= internalSplitPos)
		{
			auto movedNote = Note{*note};
			movedNote.setPos(note->pos() - internalSplitPos);
			rightClip->addNote(movedNote, false);
		}
		else if (note->endPos() > internalSplitPos)
		{
			auto movedNote = Note{*note};
			movedNote.setPos(0);
			movedNote.setLength(note->endPos() - internalSplitPos);
			rightClip->addNote(movedNote, false);
		}
	}

	for (Note const* note : m_clip->m_notes)
	{
		if (note->endPos() <= internalSplitPos)
		{
			leftClip->addNote(*note, false);
		}
		else if (note->pos() < internalSplitPos)
		{
			auto movedNote = Note{*note};
			movedNote.setLength(internalSplitPos - note->pos());
			leftClip->addNote(movedNote, false);
		}
	}

	const tick_t splitTick = internalSplitPos.getTicks();
	const tick_t controllerEnd = m_clip->length().getTicks() - m_clip->startTimeOffset().getTicks();
	for (const ControllerLane& lane : m_clip->controllers().lanes())
	{
		leftClip->setControllerPoints(lane.kind, lane.controller, controllerPrefix(lane, splitTick));
		rightClip->setControllerPoints(lane.kind, lane.controller,
			controllerSegment(lane, splitTick, controllerEnd));
	}

	leftClip->movePosition(m_initialClipPos);
	leftClip->setAutoResize(false);
	leftClip->changeLength(splitPos - m_initialClipPos);
	leftClip->setStartTimeOffset(m_clip->startTimeOffset());

	rightClip->movePosition(splitPos);
	rightClip->setAutoResize(false);
	rightClip->changeLength(m_initialClipEnd - splitPos);
	rightClip->setStartTimeOffset(0);

	remove();
	m_clip->getTrack()->restoreJournallingState();
	return true;
}


} // namespace lmms::gui
