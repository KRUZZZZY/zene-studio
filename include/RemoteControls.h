/*
 * RemoteControls.h - eight MIDI controls driving the selected device's parameters, page by page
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
#ifndef LMMS_REMOTE_CONTROLS_H
#define LMMS_REMOTE_CONTROLS_H

#include <algorithm>

#include <QJsonObject>
#include <QObject>

#include "MidiSurfaceInput.h"
#include "lmms_export.h"

namespace lmms
{

class AutomatableModel;

//! One knob turn, as the MIDI thread hands it over.
struct RemoteTurn
{
	int knob = 0;
	int value = 0;
	int channel = 0;  //!< the wire channel (0..15) the CC arrived on: the channel the page goes back on
};

/*! 0.5.0 L10 (MX-106): remote-control pages. A controller's eight knobs (CCs 'first_cc' ..
 *  'first_cc' + 7 on one MIDI channel, or any channel) drive the parameters of one device, eight at a
 *  time: page 0 is parameters 1-8, page 1 is 9-16, ... The device is set (remote.target) or, with
 *  'follow' on, follows the selection - the shell names the selected track's instrument or channel's
 *  first device. A knob moves its parameter's model directly, as any MIDI controller does (the MCU
 *  surface's faders are the precedent); when the page or the device changes, the values are sent
 *  back so motorised or LED-ring knobs show them. Session state, not project state.
 *
 *  THREADS: MidiSurfaceInput - decoded on the MIDI client's thread, applied on the UI thread. */
class LMMS_EXPORT RemoteControls : public QObject, public MidiSurfaceInput<RemoteTurn>
{
	Q_OBJECT
public:
	static constexpr int Knobs = 8;
	//! CC 120-127 are MIDI's channel-mode messages (All Sound Off, All Notes Off, ...), not controls:
	//! a knob page has to end at CC 119, the highest ordinary controller number.
	static constexpr int LastOrdinaryCc = 119;
	//! The first CC of the highest knob page (112..119), and the bound both the command's schema and
	//! RemoteControls::connect use.
	static constexpr int MaxFirstCc = LastOrdinaryCc - (Knobs - 1);
	static_assert(MaxFirstCc + Knobs <= 120, "the last knob's CC must stay below the channel-mode range");

	RemoteControls();
	~RemoteControls() override;

	static RemoteControls* instance();
	static RemoteControls* connect(const QString& input, const QString& output, int channel, int firstCc);
	static void disconnect();

	//! The device the knobs drive: a track or channel ('target') and its device ('plugin', fx-<n> or inst).
	void setTarget(const QString& target, const QString& plugin);
	//! What the selection names, taken only while following.
	void followSelection(const QString& target, const QString& plugin);
	void setFollow(bool follow) { m_follow = follow; }
	void setPage(int page);
	QJsonObject state() const;

	//! Apply knob @a knob (0..7) at @a value (0..127) - what a received CC does, for the UI thread.
	bool applyKnob(int knob, int value);

#ifdef LMMS_TESTING
	//! The control-change byte a feedback page writes for @a model - what a knob's LED ring is told.
	//! Test seam: the write leaves through MidiPort, and a harness has no controller to read it from.
	static int ccValueFor(const AutomatableModel* model);
#endif

protected:
	bool decode(const MidiEvent& event, RemoteTurn* out) override;
	void apply(const RemoteTurn& turn) override
	{
		// UI thread. A knob that arrived on any channel ('channel' left out) makes that channel the one the
		// page goes back on: a controller listens on the channel it plays on. A configured channel is never
		// overridden - it is what the user asked for.
		if (m_channel < 0) { m_feedbackChannel = turn.channel; }
		applyKnob(turn.knob, turn.value);
	}

private:
	void sendPage();
	//! Point the surface's port at the channel the feedback goes out on, so the port's own out-event filter
	//! (MidiPort::processOutEvent) does not drop what sendPage() writes.
	void configureFeedback();
	//! The channel page feedback is sent on: the configured one, or the channel the last knob turn came in on.
	int feedbackChannel() const { return m_channel >= 0 ? std::max(0, m_channel) : m_feedbackChannel; }
	int pageCount() const;

	int m_channel = -1;  //!< -1: any
	int m_firstCc = 16;
	QString m_target;
	QString m_plugin;
	bool m_follow = true;
	int m_page = 0;
	int m_feedbackChannel = 0;  //!< the channel the last knob turn arrived on; 0 until one does
};

} // namespace lmms

#endif // LMMS_REMOTE_CONTROLS_H
