/*
 * SessionGridView.h - R5.3: the clip-launch grid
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

#ifndef LMMS_GUI_SESSION_GRID_VIEW_H
#define LMMS_GUI_SESSION_GRID_VIEW_H

#include <vector>

#include <QJsonArray>
#include <QJsonObject>
#include <QTimer>
#include <QWidget>

#include "lmms_export.h"

class QGridLayout;
class QLabel;
class QMenu;
class QPoint;
class QToolButton;

namespace lmms
{
struct ControlResult;
}

namespace lmms::gui
{

/*! The Session View's clip-launch grid (relief plan R5.3, the first new UI surface): track
 *  columns, scene rows, a scene-launch button per row, a stop button per column and Stop All.
 *
 *  REGISTRY-FIRST (M3.2). It holds no session state of its own and calls no model setter:
 *  every button runs a `session.*` command through the ControlRegistry, and every repaint is
 *  drawn from `session.get_state` - the grid, the slots, the scenes and the engine's
 *  per-column reading - so what the grid shows is what an agent reading the socket sees.
 *
 *  KEYBOARD AND ASSISTIVE TECHNOLOGY. Every cell is a focusable button with an accessible
 *  name that says where it is and what it holds ("Track 2, scene 3: bass, playing"). The
 *  arrow keys move between cells, Enter or Space launches the focused one - Live's model.
 *
 *  0.5.0 THEME 14 (DESIGN-DECISIONS.md; Bitwig's launcher is the model). Each column is headed by its track's name
 *  (numbered when it has none); each filled cell and each scene button carries a play mark whose shape says its state
 *  (SessionGridCells.h), and a scene's mark is its row's state - playing, queued, stopping, stopped or empty (empty
 *  also in italics). A cell's tooltip and accessible description say what launching it replaces in its track. An audio
 *  file dragged over a filled cell marks it "Replace" (a dashed outline and the text, so not by colour alone) and the
 *  status line says what the drop will replace; the drop is one session.set_slot - one undo step - and afterwards the
 *  status line says what it replaced, beside an Undo Replace button (control.undo, refused when something else was
 *  edited since). Direct replace with Undo, no confirmation: the research's industry default (theme14.md).
 */
class LMMS_EXPORT SessionGridView : public QWidget
{
	Q_OBJECT
public:
	explicit SessionGridView(QWidget* parent = nullptr);
	~SessionGridView() override;

	//! Re-reads session.get_state and redraws; the timer calls it. Public for tests.
	void refresh();

	//! The buttons, for tests and for the agent-surface sweep. nullptr off the grid.
	QToolButton* cellButton(int track, int scene) const;
	QToolButton* sceneButton(int scene) const;
	QToolButton* stopButton(int track) const;
	QToolButton* stopAllButton() const { return m_stopAll; }
	QToolButton* gridButton() const { return m_gridButton; }
	//! 0.5.0 theme 14: column @a track's header, and the button that undoes the last replacing drop.
	QLabel* columnHeader(int track) const;
	QToolButton* undoReplaceButton() const { return m_undoReplace; }
	//! The cell a drag is over (its index, track * scenes + scene), -1 when none: what the drop preview marks.
	int dropPreviewCell() const { return m_dropCell; }
	//! The status line's text (a test's view of it).
	QString statusLine() const;

	/*! 0.5.0 L02 (WF-064): the selection a sub-scene is made from. Ctrl+click (or Ctrl+Space on a focused cell)
	 *  selects or deselects a cell without launching it; the selected cells carry a dotted outline and say
	 *  "selected". The grid's menus then offer Sub-scenes > Make a Sub-scene From the Selection (session.subscene_create)
	 *  while every selected cell is in one scene, and a scene's menu launches, renames and deletes its sub-scenes. */
	bool isCellSelected(int track, int scene) const;
	void toggleCellSelection(int track, int scene);
	//! The selection as session.subscene_create's arguments, {scene, tracks}; empty when nothing is selected or the
	//! selected cells are in more than one scene.
	QJsonObject selection() const;

	/*! What a right-click on @a button offers (a cell, a scene button; nullptr = the grid):
	 *  SessionGridMenus' entries, every one a session.* command. Public so a test can read
	 *  and trigger the menu without a modal exec. */
	void populateMenu(QMenu* menu, QToolButton* button) const;

protected:
	bool eventFilter(QObject* watched, QEvent* event) override;

private:
	void rebuild(int tracks, int scenes);
	//! The status line: the last refusal while it stands, else the grid's size.
	QString statusText(int tracks, int scenes) const;
	//! After a button's command: keep a refusal in the status line until an action succeeds, then redraw.
	void report(const ControlResult& result);
	void launchCell(int track, int scene);
	//! WF-063: the release half of a cell press (session.release_slot); a refusal is reported like a press's.
	void releaseCell(int track, int scene);
	//! 0.5.0 L02 (WF-053): an audio file dropped on a cell (from the browser or the desktop) becomes its
	//! clip - session.set_slot - and true when @a event was a drag or drop this handled (SessionGridDrop.cpp).
	//! 0.5.0 theme 14: a drag over a cell previews the drop, and a drop that replaced a clip says so.
	bool dropOnCell(QToolButton* cell, QEvent* event);
	void previewDrop(int cell, const QString& file);
	void finishDrop(int cell, const QString& file);
	//! The drop preview on @a button (cell @a index): "Replace" over a filled cell, the file over an empty one.
	void paintDropPreview(QToolButton* button, int index) const;
	QString dropPreviewText() const;
	void undoReplace();
	//! control.undo_depth's depth and evictions: what the Undo Replace button checks nothing has moved since.
	QJsonObject undoMark() const;
	//! The journal's newest step serial (0 without a journal): the drop step's stable identity, which a
	//! depth can repeat after an undo and a fresh edit but a serial never does (SessionGridDrop.cpp).
	quint64 topUndoSerial() const;
	void stopColumn(int track);
	QToolButton* makeButton(const QString& command);
	//! A launcher button's real hit rectangle for the workspace in force (tokens::tapTargetSize).
	static void sizeButton(QToolButton* button);
	//! The workspace changed (Appearance.h): size every button already built again, in either direction.
	void applyTapTargets();
	void readColumns(const QJsonArray& columns);
	//! A cell's Ctrl+click or Ctrl+Space: true when @a event on @a button was one (the selection changed).
	bool selectOnCell(QToolButton* button, QEvent* event);
	//! Cluster new-p15-201: the keyboard's half of a cell's hold. Return or Enter on @a button is the cell's
	//! own press while the key is down and its release when it comes up, so a Gate or Repeat cell plays for the
	//! whole hold; the cell that was pressed is the one let go, wherever the focus is by then, and a focus-out
	//! does that too. Auto-repeat does neither twice, a scene or stop button's whole action is its press, and
	//! false is every other event.
	bool keyboardButton(QToolButton* button, QEvent* event);
	//! Cluster new-p15-201: the press half of Enter - a cell is held from here until it is let go.
	void pressKey(QToolButton* button);
	//! Cluster new-p15-201: the release half - let go of the cell Enter pressed, once, and forget it.
	//! @a throughButton emits that cell's own release signal (the mouse's path, which redraws); a rebuild
	//! passes false, because the button it is holding is being replaced and must not refresh mid-rebuild.
	void releaseHeldCell(bool redraw, bool throughButton = true);
	std::vector<QString> cellNames(const QJsonArray& slotList) const;
	//! Q050-493: each audio cell's playback settings off their defaults into m_badges and m_playback (cellNames' order).
	void readPlayback(const QJsonArray& slotList);
	void readAuthoredClips(const QJsonArray& slotList);  //!< cluster 5360: what the cap hides still counts
	bool sceneHoldsClip(int scene) const;  //!< any authored track, drawn or not, holds a clip in drawn scene @a scene
	void paintHeaders();
	void paintCell(int track, int scene);
	//! The phase cell (@a track, @a scene) shows: "launching" while a launch is queued on it, else its column's phase
	//! when it is the clip sounding on the column, else empty (new-p8-220).
	QString cellPhase(int track, int scene) const;
	//! Q050-493: an audio cell's playback settings off their defaults after its name ("-6.0dB +12st W128"), and in
	//! words in its accessible name and tooltip. Called by paintCell after the cell's own text and tip.
	void paintPlayback(QToolButton* cell, int index);
	//! What launching cell (@a track, @a scene) replaces in its track, for its tooltip; empty when nothing.
	QString launchNote(int track, int scene) const;
	void paintScenes(const QJsonArray& sceneStates);
	QWidget* neighbour(QToolButton* button, int key) const;
	void showMenu(QToolButton* button, const QPoint& global);
	QJsonObject slotAt(int track, int scene) const;
	//! WF-055: reads the launcher's audio take, and lands one this grid started once it is finished.
	void readTake();

	QGridLayout* m_grid = nullptr;
	QLabel* m_status = nullptr;
	QToolButton* m_stopAll = nullptr;
	QToolButton* m_gridButton = nullptr;
	QToolButton* m_undoReplace = nullptr;  //!< shown after a drop replaced a clip, until the next action
	QJsonObject m_undoAt;                  //!< undoMark() just after that drop
	quint64 m_undoSerial = 0;              //!< topUndoSerial() just after that drop: the step Undo Replace may undo
	QString m_notice;          //!< the last button command's refusal, until one succeeds
	QJsonArray m_slots;        //!< session.get_state's slots, from the last refresh
	QJsonArray m_sceneStates;  //!< and its scenes
	QJsonArray m_subScenes;    //!< and its sub-scenes (WF-064)
	std::vector<int> m_selected;  //!< the selected cells (track * scenes + scene), WF-064
	std::vector<QToolButton*> m_cells;
	std::vector<QToolButton*> m_sceneButtons;
	std::vector<QToolButton*> m_stopButtons;
	std::vector<QLabel*> m_headers;    //!< per column: its track's name
	std::vector<QString> m_names;      //!< each cell's name from the last refresh, empty for an empty cell
	std::vector<QString> m_badges;     //!< Q050-493: each cell's playback badge (sessiongrid::playbackBadge)
	std::vector<QString> m_playback;   //!< Q050-493: the same settings in words (sessiongrid::playbackWords)
	int m_dropCell = -1;               //!< the cell a drag is over (track * scenes + scene)
	QString m_dropFile;                //!< and the audio file it carries
	//! Cluster new-p15-201: the cell Enter is holding down, by address, so the release goes to the cell that
	//! was pressed and not to whatever has the focus when the key comes up; -1 when nothing is held.
	int m_heldTrack = -1;
	int m_heldScene = -1;
	std::vector<int> m_playingScene;  //!< per column, from the last refresh; -1 when idle
	std::vector<int> m_queuedScene;   //!< per authored column: a launch queued behind the sounding clip; -1 when none
	std::vector<QString> m_phases;    //!< per column: launching, playing, stopping or empty (every authored track, cluster 5360)
	std::vector<bool> m_sceneHasClip;  //!< per drawn scene: any authored track, drawn or not, holds a clip (cluster 5360)
	std::vector<QString> m_playingName;  //!< per drawn track: the name of the clip it plays, even in a scene row not drawn
	QJsonObject m_take;                //!< session.record_slot_status, from the last refresh
	mutable bool m_landTake = false;   //!< a record entry of this grid's menu started the take in hand
	int m_gridTracks = -1;             //!< the authored grid, from session.get_state
	int m_gridScenes = -1;
	int m_tracks = -1;                 //!< the columns and scenes this view draws: at most 64 x 64 (cluster 5360)
	int m_scenes = -1;
	QTimer m_timer;
};

} // namespace lmms::gui

#endif // LMMS_GUI_SESSION_GRID_VIEW_H
