/* eqfader.h - defination of EqFader class.
*
* Copyright (c) 2014 David French <dave/dot/french3/at/googlemail/dot/com>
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

#ifndef EQFADER_H
#define EQFADER_H
#include <atomic>

#include <QList>
#include <QPointer>
#include <QWidget>

#include "EffectControls.h"
#include "Fader.h"
#include "GuiApplication.h"
#include "MainWindow.h"
#include "TextFloat.h"

namespace lmms::gui
{


class EqFader : public Fader
{

public:
	Q_OBJECT
public:
	// cluster new-p9-122: the peak fields are the plugin controls' atomics -
	// the audio thread publishes maxima with relaxed stores while this widget
	// runs on the GUI timer, so the raw-float handoff raced and the old
	// read-then-clear could drop a peak written in between.
	//
	// cluster new-p21-150: those atomics are *fields of the effect controls*
	// (EqControls::m_inPeakL ... m_highShelfPeakR, DelayControls::m_outPeakL/R,
	// CompressorControls::m_inPeakL ...), so their addresses are only valid while
	// that object is alive - and the window this fader lives in belongs to the GUI
	// shell (MainWindow::addWindowedWidget puts the plugin's dialog in the
	// workspace), so the fader can outlive the device it draws for. The model is a
	// field of the same object: every controls class that builds an EqFader parents
	// its models to itself (Model::Model(Model*) -> QObject(parent)), which makes
	// model->parent() that object. The QPointer below is the weak reference the
	// meters need, the way ModelView weak-references the model it draws.
	EqFader( FloatModel * model, const QString & name, QWidget * parent,  std::atomic<float>* lPeak, std::atomic<float>* rPeak ) :
		Fader(model, name, parent, false),
		m_peakOwner(model != nullptr ? model->parent() : nullptr)
	{
		setMinimumSize( 23, 116 );
		setMaximumSize( 23, 116 );
		resize( 23, 116 );
		m_lPeak = lPeak;
		m_rPeak = rPeak;
		// The timer source is the main window, which a build without the GUI
		// application does not have (the SimpleTextFloat precedent): the fader then
		// has no timer, and whoever drives it calls this same slot.
		if( auto* mainWindow = getGUI() != nullptr ? getGUI()->mainWindow() : nullptr )
		{
			connect( mainWindow, SIGNAL( periodicUpdate() ), this, SLOT( updateVuMeters() ) );
		}
		m_model = model;
		setPeak_L( 0 );
		setPeak_R( 0 );
	}



	~EqFader() override = default;


private slots:

	void updateVuMeters()
	{
		// cluster new-p21-150: the meters are fields of the controls object that also
		// owns this fader's model, and this dialog can still be open after it has been
		// destroyed. m_peakOwner is the weak reference that says so: stop reading the
		// meters - and drop the addresses, so nothing below can - instead of
		// exchanging into the memory of a deleted plugin.
		if( m_peakOwner.isNull() || m_lPeak == nullptr || m_rPeak == nullptr )
		{
			m_lPeak = nullptr;
			m_rPeak = nullptr;
			return;
		}
		const float opl = getPeak_L();
		const float opr = getPeak_R();
		const float fallOff = 1.07f;
		// Take the peak and clear the field in one atomic step: the old
		// plain read followed by a plain clear raced with the audio thread
		// and could republish or lose a peak written in between.
		const float l = m_lPeak->exchange(0.0f, std::memory_order_relaxed);
		if( l > opl )
		{
			setPeak_L( l );
		}
		else
		{
			setPeak_L( opl/fallOff );
		}

		const float r = m_rPeak->exchange(0.0f, std::memory_order_relaxed);
		if( r > opr )
		{
			setPeak_R( r );
		}
		else
		{
			setPeak_R( opr/fallOff );
		}
		update();
	}




private:
	//! The controls object the peak meters are fields of, cleared when it is destroyed
	//! (cluster new-p21-150): it is the model's parent, because the controls parent the
	//! models they build an EqFader from to themselves. Nothing else can tell that the
	//! addresses below have outlived their object.
	QPointer<QObject> m_peakOwner;
	std::atomic<float>* m_lPeak;
	std::atomic<float>* m_rPeak;
	FloatModel* m_model;

};


} // namespace lmms::gui

#endif // EQFADER_H
