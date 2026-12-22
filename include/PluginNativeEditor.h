/*
 * PluginNativeEditor.h - R4.4: the window a plug-in's own editor opens in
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

#ifndef LMMS_GUI_PLUGIN_NATIVE_EDITOR_H
#define LMMS_GUI_PLUGIN_NATIVE_EDITOR_H

#include <functional>

#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QString>

#include "lmms_export.h"

class QWidget;

namespace lmms
{
class Effect;
class EffectChain;
class Instrument;
}

namespace lmms::gui
{

//! 0.5.0 L10 (MX-091): the device an editor window shows, for the host header above the plug-in's
//! view - bypass and A/B for an effect, presets for both. Neither set: no header.
struct PluginEditorOwner
{
	Effect* effect = nullptr;
	Instrument* instrument = nullptr;
};

/*! Q050-522: where plugin.editor_open puts an editor window. With a @a parent - a top-level window of ANOTHER
 *  process (a front end's), by its native id (an X11 window id) - the editor is a dialog-type window made that
 *  window's transient before it is shown (Qt::Dialog + QWindow::fromWinId + setTransientParent), so the window
 *  manager keeps it above that window; with @a onTop it stays above every window (Qt::WindowStaysOnTopHint), the
 *  fallback where no parent relation can exist. Neither: the plain top-level it always was. */
struct PluginEditorPlacement
{
	quint64 parent = 0;
	bool onTop = false;
	bool operator==(const PluginEditorPlacement& other) const { return parent == other.parent && onTop == other.onTop; }
	bool operator!=(const PluginEditorPlacement& other) const { return !(*this == other); }
};

//! Why an editor window closed, as the plugin_editor event's 'reason' says: "window" (from its own window - the
//! title bar's close), "command" (plugin.editor_close, or a reopen elsewhere), "host" (the host: the device or
//! project went, the engine quit).
enum class PluginEditorCloseReason
{
	Window,
	Command,
	Host
};

/*! One plug-in's editor WINDOW, for every format: a native top-level window whose id the
 *  plug-in's view is attached to, sized to the view. The format supplies three hooks - attach
 *  to a parent window id, detach, report the view's size (VST3: Vst3EditorSession; CLAP: the
 *  host's gui extension). Closing the window detaches the editor; closing the editor deletes
 *  the window. Main thread.
 *
 *  Q050-522: every open editor is listed (openEditors(), for plugin.editor_get_state) and each one that opens or
 *  closes is published on the control event stream as a `plugin_editor` event (ControlEventHub). In serve mode
 *  (`zene --engine --editors`) the window holds the plug-in's own view only: the host header's buttons open
 *  forms and lists, which are interface the front end has instead. */
class LMMS_EXPORT PluginNativeEditor
{
public:
	struct Hooks
	{
		std::function<bool(void* parentWindow, QString* error)> attach;
		std::function<void()> detach;
		std::function<void(int* width, int* height)> size;
	};

	using Owner = PluginEditorOwner;

	/*! While one is alive (plugin.editor_open / plugin.editor_close's handler, main thread): an open() places the
	 *  window at @a placement when it is given - an editor open elsewhere is closed and reopened there - and a
	 *  close() reports "command". No placement given (nullptr): open() is what it always was. */
	class LMMS_EXPORT RequestScope
	{
	public:
		explicit RequestScope(const PluginEditorPlacement* placement);
		~RequestScope();
		RequestScope(const RequestScope&) = delete;
		RequestScope& operator=(const RequestScope&) = delete;
	private:
		bool m_previousActive;
		const PluginEditorPlacement* m_previousPlacement;
	};

	~PluginNativeEditor();
	bool open(Hooks hooks, const QString& title, QString* error, Owner owner = {});
	void close();
	bool isOpen() const { return !m_window.isNull(); }
	//! The plug-in asks for a @a width x @a height view (clap.gui request_resize), in the plug-in API's own units:
	//! physical pixels on X11 and Windows, logical points on Cocoa. The window follows, with the host header above
	//! it. False - and the window untouched - when no editor window is open or the window cannot hold the view and
	//! its header, so the caller does not tell the plug-in a refused size was granted. Main thread.
	bool resizeView(int width, int height);
	//! resizeView with the device pixel ratio the physical units are converted by (0: the window's own).
	bool resizeViewAt(int width, int height, qreal devicePixelRatio);
	//! @a apiLength in Qt's logical (device-independent) units: Cocoa's are already logical, the others' are physical
	//! and are divided by @a devicePixelRatio (rounded to the nearest unit); 0 or less when the result is not a size.
	static int logicalLength(int apiLength, qreal devicePixelRatio, bool apiUnitsAreLogical);

	//! Every open editor: {target, plugin, name, window, parent, on_top}, in the order they opened.
	static QJsonArray openEditors();
	//! The open editor of @a plugin (its Effect or Instrument) as openEditors() lists it, or an empty object.
	static QJsonObject stateOf(const void* plugin);
	//! Closes every open editor ("host"): serve mode does it while its QApplication still exists.
	static void closeAll();
	//! Why @a parent cannot be an editor's parent here - no such window on this display - or empty when it can.
	static QString checkParent(quint64 parent);

private:
	bool raiseUnlessMoved(const PluginEditorPlacement* asked);
	void closeWindow(PluginEditorCloseReason reason, bool ownerAlive);
	void windowClosed();
	QJsonObject describe(bool ownerAlive);
	void publish(const QString& kind, const QString& reason, const QJsonObject& state);

	Hooks m_hooks;
	QPointer<QWidget> m_window;
	QPointer<QWidget> m_view;
	QPointer<QWidget> m_header;
	// Q050-522: what the listing and the events say about it.
	Owner m_owner;
	QString m_title;
	PluginEditorPlacement m_placement;
	quint64 m_windowId = 0;
	QJsonObject m_address;  //!< target and plugin when last read from a live owner
};

/*! R4.4's button, for an instrument's generated control view: "Show plugin editor" runs
 *  plugin.editor_open for @a instrument's own track through the registry, and a refusal (no
 *  editor, or one that can only float) is shown in place of the button's hint. One helper, so
 *  every format's view offers the same control. */
LMMS_EXPORT QWidget* makeNativeEditorButton(Instrument* instrument, QWidget* parent);

/*! The same button for an effect's control dialog: it names the effect as plugin.editor_open
 *  does - the track or mixer channel whose chain holds it, and its stable fx-<n> - at the
 *  moment it is clicked, so a chain edited since the dialog opened is still addressed right. */
LMMS_EXPORT QWidget* makeNativeEditorButton(Effect* effect, QWidget* parent);

//! The plugin.* / oop.* target id (trk-<n> or ch-<n>) of the track or mixer channel that owns
//! @a chain; empty if none does.
LMMS_EXPORT QString targetIdOfChain(const EffectChain* chain);

} // namespace lmms::gui

#endif // LMMS_GUI_PLUGIN_NATIVE_EDITOR_H
