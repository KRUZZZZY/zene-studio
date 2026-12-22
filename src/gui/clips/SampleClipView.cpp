/*
 * SampleClipView.cpp
 *
 * Copyright (c) 2005-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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
 
#include "SampleClipView.h"

#include "ClipEdits.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <span>

#include <QApplication>
#include <QHashFunctions>
#include <QActionGroup>
#include <QMenu>
#include <QPainter>
#include <QStatusBar>

#include "ArrangementEdits.h"
#include "ClipEditsMenu.h"
#include "ClipEffectsDialog.h"
#include "SampleEditorDialog.h"
#include "EffectChain.h"
#include "ClipTransients.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "EditLocks.h"
#include "FileDialog.h"
#include "FontHelper.h"
#include "GuiApplication.h"
#include "MainWindow.h"
#include "AutomationEditor.h"
#include "ArrangerOverlays.h"
#include "embed.h"
#include "PathUtil.h"
#include "lmmsconfig.h"
#include "SampleClip.h"
#include "SampleThumbnail.h"
#include "Song.h"
#include "SongEditor.h"
#ifdef LMMS_HAVE_STEM_SPLIT
#include "StemSplitController.h"
#endif
#include "StringPairDrag.h"
#include "WcagContrast.h"
#include "TextFloat.h"
#include "TrackContainerView.h"
#include "TrackView.h"

namespace lmms::gui
{

namespace
{

//! gui-1202: the name's plate is held this far clear of a fade handle, and the letters this far inside
//! their own plate.
constexpr int LabelHandleGap = 2;
constexpr int LabelTextInset = 3;
//! gui-1202: the narrowest plate worth a name. Below it the name is unreadable anyway and the clip's
//! tooltip still carries it (SampleClipView::updateSample).
constexpr int LabelMinWidth = 24;
//! gui-1202: what the name is held to against its plate - the AA bar the theme's own text pairs use
//! (tokens::contrastPairs, held by DesignTokensTest), measured with the one implementation of it.
constexpr qreal LabelContrastTarget = 4.5;

//! gui-1202: the widget's own font, fully hinted - the font the shared ClipView::paintTextLabel uses.
QFont labelFont(const QWidget& widget)
{
	QFont font = widget.font();
	font.setHintingPreference(QFont::PreferFullHinting);
	return font;
}

/*! gui-1202: @a colour as it is seen under a fade's shaded region - paintRamp paints the region above
 *  its curve with the ink at FadeShadeAlpha over whatever is already there. */
QColor shadedByFade(const QColor& colour, const QColor& ink)
{
	const qreal wash = FadeShadeAlpha / 255.0;
	return QColor::fromRgbF(colour.redF() * (1.0 - wash) + ink.redF() * wash,
		colour.greenF() * (1.0 - wash) + ink.greenF() * wash,
		colour.blueF() * (1.0 - wash) + ink.blueF() * wash);
}

/*! gui-1202: the opaque plate the clip's name is drawn on. It starts as the clip's own body colour and
 *  is moved away from the ink until the name reaches the AA ratio, so the letters read on the body of a
 *  selected or muted clip too (both are darker) and on any theme whose body is too close to its ink.
 *  @a underFade asks for the colour the plate will be SEEN as: where it is placed outside the two fade
 *  handles it lies in a fade's own region, and paintRamp's shade is painted over it (gui-1202 round 3),
 *  so the plate is taken far enough from the ink that the shaded plate still reaches the bar. */
QColor labelPlateColour(const QColor& body, const QColor& ink, bool underFade = false)
{
	const auto seen = [&ink, underFade](const QColor& plate) { return underFade ? shadedByFade(plate, ink) : plate; };
	QColor plate = body;
	plate.setAlpha(255);
	const bool awayIsLighter = a11y::relativeLuminance(ink) < a11y::relativeLuminance(plate);
	while (!a11y::meetsTextContrast(seen(plate), ink, LabelContrastTarget)
		&& plate.lightness() > 4 && plate.lightness() < 251)
	{
		plate = awayIsLighter ? plate.lighter(110) : plate.darker(110);
	}
	if (a11y::meetsTextContrast(seen(plate), ink, LabelContrastTarget)) { return plate; }
	// A body no shade of which reaches the bar (a degenerate sheet): the far end of the scale always does.
	return a11y::contrastRatio(Qt::white, ink) >= a11y::contrastRatio(Qt::black, ink) ? QColor(Qt::white)
		: QColor(Qt::black);
}

/*! gui-1202: one candidate interval of the clip's body for the name's plate - trimmed by
 *  LabelHandleGap and clamped to the body inside the clip's borders - or an empty rect when it cannot
 *  hold a name. */
QRect labelStrip(const ClipOverlayFrame& frame, const QFontMetrics& metrics, int left, int right)
{
	const int bodyLeft = frame.xOrigin + ClipView::BORDER_WIDTH;
	const int bodyRight = frame.xOrigin + frame.width - ClipView::BORDER_WIDTH - 1;
	const int from = std::max(left, bodyLeft);
	const int to = std::min(right, bodyRight);
	if (to - from + 1 < LabelMinWidth) { return QRect(); }
	return QRect(from, frame.top, to - from + 1, metrics.height() + 1);
}

/*! gui-1202: where the name's plate goes. The preferred place is the room BETWEEN the two fade handles -
 *  the placement this fix has always used, so every clip whose handles leave a name's width there is
 *  unchanged. The handles can be dragged until they meet, though, and a fade pair whose sum equals the
 *  clip's length is a valid clip (`clip.set_fade` refuses only a pair that does not fit end to end,
 *  ControlCommandsClipEdits.cpp:252-260): the room between them is then gone while the clip has plenty
 *  elsewhere. The plate therefore falls back to the wider of the two intervals left of the left handle
 *  and right of the right one - ties to the right, clear of the gain handle at the clip's left edge - and
 *  is suppressed only when no interval on the clip reaches LabelMinWidth. */
QRect labelPlateRect(const ClipOverlayFrame& frame, const QFontMetrics& metrics, const QRect& fadeIn,
	const QRect& fadeOut)
{
	const bool inFirst = fadeIn.left() <= fadeOut.left();
	const QRect& left = inFirst ? fadeIn : fadeOut;
	const QRect& right = inFirst ? fadeOut : fadeIn;
	const QRect between = labelStrip(frame, metrics, left.right() + 1 + LabelHandleGap,
		right.left() - 1 - LabelHandleGap);
	if (!between.isEmpty()) { return between; }
	const QRect before = labelStrip(frame, metrics, frame.xOrigin + ClipView::BORDER_WIDTH,
		left.left() - 1 - LabelHandleGap);
	const QRect after = labelStrip(frame, metrics, right.right() + 1 + LabelHandleGap,
		frame.xOrigin + frame.width - ClipView::BORDER_WIDTH - 1);
	return after.width() >= before.width() ? after : before;
}

//! gui-1202: whether @a plate lies outside the two fade handles - in a fade's own region, where
//! paintRamp's shade is painted over it.
bool plateUnderFade(const QRect& plate, const QRect& fadeIn, const QRect& fadeOut)
{
	const int handlesLeft = std::min(fadeIn.left(), fadeOut.left());
	const int handlesRight = std::max(fadeIn.right(), fadeOut.right());
	return plate.left() < handlesLeft || plate.right() > handlesRight;
}

} // namespace



SampleClipView::SampleClipView( SampleClip * _clip, TrackView * _tv ) :
	ClipView( _clip, _tv ),
	m_clip( _clip ),
	m_paintPixmap(),
	m_paintPixmapXPosition(0)
{
	// update UI and tooltip
	updateSample();

	// track future changes of SampleClip
	connect(m_clip, SIGNAL(sampleChanged()), this, SLOT(updateSample()));

	connect(m_clip, SIGNAL(wasReversed()), this, SLOT(update()));
	// Q050-111: the "FX" badge follows the clip's own effects.
	connect(m_clip->clipEffects(), &EffectChain::dataChanged, this, [this] { update(); });

	setStyle( QApplication::style() );
}

void SampleClipView::updateSample()
{
	update();

	m_sampleThumbnail = SampleThumbnail{m_clip->m_sample};

	// set tooltip to filename so that user can see what sample this
	// sample-clip contains
	setToolTip(
		!m_clip->m_sample.sampleFile().isEmpty()
			? PathUtil::toAbsolute(m_clip->m_sample.sampleFile())
			: tr("Double-click to open sample")
	);
}




void SampleClipView::constructContextMenu(QMenu* cm)
{
	cm->addSeparator();

	/*contextMenu.addAction( embed::getIconPixmap( "record" ),
				tr( "Set/clear record" ),
						m_clip, SLOT(toggleRecord()));*/

	// gui-1201: the documented entry ("Sample Editor (a clip's menu, Sample Editor...)", manual)
	// on the menu a person actually right-clicks. The Inspector's clip menu calls the same
	// function, so both offer one entry.
	SampleEditorDialog::addOpenAction(cm, m_clip);

	cm->addAction(
		embed::getIconPixmap("flip_x"),
		tr("Reverse sample"),
		this,
		SLOT(reverseSample())
	);

	cm->addAction(
		embed::getIconPixmap("automation_ghost_note"),
		tr("Set as ghost in automation editor"),
		this,
		SLOT(setAutomationGhost())
	);

	// Clip gain, the gain envelope, the polarity, fade lengths and the fade shape
	// (clip.set_gain / clip.gain_envelope_set / clip.set_polarity / clip.set_fade).
	addClipEditsMenu(cm, m_clip);
	// The warp mode the clip renders its rate changes with (warp.stretch).
	addClipWarpModeMenu(cm, m_clip);
	// Arm the clip to take the input under Record while playing (clip.set_record).
	addClipRecordAction(cm, m_clip);
	// Trim to the playhead and slip the content by a beat (clip.trim / clip.slip).
	addClipTrimActions(cm, m_clip);
	// Q050-111: the clip's own realtime effects (plugin.* with the clip as the target).
	addClipEffectsAction(cm, m_clip);

#ifdef LMMS_HAVE_STEM_SPLIT
	// Split to stems at a chosen quality (stem.job_start's `quality`, Q050-062.2).
	StemSplitController::addSplitToStemsMenu(cm, m_clip);
#endif
	// Author warp markers directly over the waveform (warp.add / warp.move / warp.remove).
	addWarpEditMenu(cm);

}




#ifdef LMMS_HAVE_STEM_SPLIT
void SampleClipView::splitToStems()
{
	StemSplitController::instance()->splitClipToStems(m_clip);
}
#endif




void SampleClipView::dragEnterEvent( QDragEnterEvent * _dee )
{
	if( StringPairDrag::processDragEnterEvent( _dee,
					"samplefile,sampledata" ) == false )
	{
		ClipView::dragEnterEvent( _dee );
	}
}






void SampleClipView::dropEvent( QDropEvent * _de )
{
	if( StringPairDrag::decodeKey( _de ) == "samplefile" )
	{
		m_clip->setSampleFile( StringPairDrag::decodeValue( _de ) );
		// Cluster new-p14-262 BUG 6: a dropped file replaces the clip's source, so this is a
		// user edit the project must not lose silently - closing would otherwise not prompt.
		// The mark is HERE and not inside setSampleFile because project loading reaches that
		// setter too (SampleClip::loadSettings) and a loaded project must stay clean.
		Engine::getSong()->setModified();
		_de->accept();
	}
	else if( StringPairDrag::decodeKey( _de ) == "sampledata" )
	{
		m_clip->setSampleBuffer(SampleBuffer::fromBase64(StringPairDrag::decodeValue(_de)));
		m_clip->updateLength();
		update();
		_de->accept();
	}
	else
	{
		ClipView::dropEvent( _de );
	}
}




float SampleClipView::pixelsPerTickNow()
{
	const float ppb = fixedClips() ? (parentWidget()->width() - 2 * BORDER_WIDTH) / (float) m_clip->length().getBar() : pixelsPerBar();
	const float nom = Engine::getSong()->getTimeSigModel().getNumerator();
	const float den = Engine::getSong()->getTimeSigModel().getDenominator();
	return ppb / (DefaultTicksPerBar * nom / den);
}

ClipOverlayFrame SampleClipView::overlayFrame(int xOrigin)
{
	const int spacing = BORDER_WIDTH + 1;
	return {pixelsPerTickNow(), xOrigin, rect().width(), spacing, height() - 2 * spacing};
}

void SampleClipView::clipNameLayout(QRect* plate, QString* shown, bool* underFade)
{
	plate->setRect(0, 0, 0, 0);
	shown->clear();
	if (underFade != nullptr) { *underFade = false; }
	const QString name = PathUtil::cleanName(m_clip->m_sample.sampleFile());
	if (name.trimmed().isEmpty()) { return; }  // no sample file: nothing to name, and nothing to cover
	const ClipOverlayFrame frame = overlayFrame(static_cast<int>(-m_paintPixmapXPosition));
	const int ticks = m_clip->length().getTicks();
	const ClipEdits& edits = shownEdits();
	const QFontMetrics metrics(labelFont(*this));
	const QRect fadeIn = fadeHandleRect(FadeHandle::In, edits, ticks, frame);
	const QRect fadeOut = fadeHandleRect(FadeHandle::Out, edits, ticks, frame);
	const QRect strip = labelPlateRect(frame, metrics, fadeIn, fadeOut);
	if (strip.isEmpty()) { return; }
	const QString elided = metrics.elidedText(name, Qt::ElideMiddle,
		strip.width() - 2 * LabelTextInset);
	if (elided.trimmed().isEmpty()) { return; }
	// The plate hugs the letters: the waveform keeps its room everywhere the name does not reach.
	const int width = std::min(strip.width(), metrics.horizontalAdvance(elided) + 2 * LabelTextInset);
	*plate = QRect(strip.left(), strip.top(), width, strip.height());
	*shown = elided;
	if (underFade != nullptr) { *underFade = plateUnderFade(*plate, fadeIn, fadeOut); }
}

void SampleClipView::paintNamePlate(QPainter& p, const QColor& body)
{
	QRect plate;
	QString shown;
	bool underFade = false;
	clipNameLayout(&plate, &shown, &underFade);
	if (plate.isEmpty()) { return; }
	p.fillRect(plate, labelPlateColour(body, textColor(), underFade));
}

void SampleClipView::paintNameLabel(QPainter& p)
{
	QRect plate;
	QString shown;
	clipNameLayout(&plate, &shown);
	if (plate.isEmpty()) { return; }
	const QFont font = labelFont(*this);
	const QRect text = plate.adjusted(LabelTextInset, 0, -LabelTextInset, 0);
	p.setRenderHint(QPainter::TextAntialiasing, true);
	p.setFont(font);
	p.setPen(textShadowColor());
	p.drawText(text.translated(1, 1), Qt::AlignLeft | Qt::AlignVCenter, shown);
	p.setPen(textColor());
	p.drawText(text, Qt::AlignLeft | Qt::AlignVCenter, shown);
}

const std::vector<int>& SampleClipView::transientTicks()
{
	// The analysis - the slow part - runs once per audio and window, not once per paint. The placement (the
	// clip's rate, tempo and warp map) only re-maps its frames to ticks: a marker edit moves every transient
	// after it (review L17 #6), and a tempo change no longer analyses the audio again (UX ux06 #31).
	// The analysed range is the clip's AUDIBLE window: a reversed clip sounds the MIRROR of its window
	// (Sample::render reverses the whole buffer), so the play direction is part of what was analysed. A
	// reversal therefore has to analyse the mirror again - the placement key below only re-maps the frames
	// the cache has, and those are the frames of the range the clip played BEFORE the reversal.
	const SampleWindow window = m_clip->audibleWindow();
	const QString audio = QStringLiteral("%1:%2:%3").arg(reinterpret_cast<quintptr>(m_clip->sample().data()))
		.arg(window.sourceIn).arg(window.sourceOut);
	if (audio != m_transientAudioKey)
	{
		m_transientFrames = clipTransientFrames(*m_clip);
		m_transientAudioKey = audio;
		m_transientKey.clear();
	}
	std::size_t warp = 0;
	// A cache key only, so any mix will do; qHashMulti is Qt 6 and the hosted Qt 5 job lacks it.
	const auto mix = [](std::size_t seed, std::size_t value) { return seed ^ (value + static_cast<std::size_t>(0x9e3779b9u) + (seed << 6) + (seed >> 2)); };
	for (const WarpMarker& marker : m_clip->warpMarkers().all())
	{
		warp = mix(mix(warp, static_cast<std::size_t>(marker.sourceFrame)), static_cast<std::size_t>(marker.offsetTicks));
	}
	const QString key = QStringLiteral("%1:%2:%3:%4:%5").arg(m_clip->length().getTicks()).arg(Engine::getSong()->getTempo())
		.arg(m_clip->clipFramesPerTick()).arg(warp).arg(m_clip->sample().reversed() ? 1 : 0);
	if (key != m_transientKey)
	{
		// As clipTransientTicks: ticks from the clip's start, where the clip plays each frame now.
		const tick_t origin = m_clip->startPosition().getTicks() + m_clip->startTimeOffset().getTicks();
		m_transientTicks.clear();
		for (const f_cnt_t frame : m_transientFrames) { m_transientTicks.push_back(m_clip->timelinePosAt(frame).getTicks() - origin); }
		m_transientKey = key;
	}
	return m_transientTicks;
}

ClipEdits SampleClipView::shownEdits() const
{
	if (m_gainDrag != GainDrag::None) { return m_dragEdits; }
	ClipEdits edits = m_clip->clipEdits();
	if (m_fadeDrag == FadeHandle::In) { edits.fadeInTicks = m_fadeDragTicks; }
	if (m_fadeDrag == FadeHandle::Out) { edits.fadeOutTicks = m_fadeDragTicks; }
	return withValidOffsetFades(edits, m_clip->length().getTicks());  // what renders: an offset fade is a pair
}

FadeHandle SampleClipView::fadeHandleUnder(const QPoint& pos)
{
	// A locked clip (or a clip of a locked track) has no fade to drag: clip.set_fade would refuse it (UX ux06 #25).
	if (EditLocks::instance().locks(m_clip)) { return FadeHandle::None; }
	return fadeHandleAt(withValidOffsetFades(m_clip->clipEdits(), m_clip->length().getTicks()), m_clip->length().getTicks(), overlayFrame(0), pos);
}

bool SampleClipView::startFadeDrag(QMouseEvent* me)
{
	// 0.5.0 L05 (ED-173): a plain press on a fade handle drags that fade (clip.set_fade on release).
	if (me->button() != Qt::LeftButton || me->modifiers() != Qt::NoModifier) { return false; }
	const FadeHandle handle = fadeHandleUnder(me->pos());
	if (handle == FadeHandle::None) { return false; }
	m_fadeDrag = handle;
	m_fadeDragTicks = handle == FadeHandle::In ? m_clip->clipEdits().fadeInTicks : m_clip->clipEdits().fadeOutTicks;
	return true;
}

bool SampleClipView::startGainDrag(QMouseEvent* me)
{
	// Q050-125: the same plain-press rule as a fade handle - a locked clip takes neither (the command
	// would refuse it), and a modified press keeps its inherited meaning (copy, unquantized, range).
	if (me->button() != Qt::LeftButton || me->modifiers() != Qt::NoModifier) { return false; }
	if (EditLocks::instance().locks(m_clip)) { return false; }
	const ClipEdits edits = withValidOffsetFades(m_clip->clipEdits(), m_clip->length().getTicks());
	const ClipOverlayFrame frame = overlayFrame(0);
	m_dragEdits = edits;
	m_gainDragMoved = false;
	const bool onHandle = clipGainHandleAt(edits, frame, me->pos());
	const int point = onHandle ? -1 : gainPointAt(edits, frame, me->pos());
	if (!onHandle && point < 0) { return false; }
	if (onHandle)
	{
		m_gainDrag = GainDrag::Handle;
		m_gainDragStartDb = gainLinearToDb(edits.gain);
		m_gainDragPress = me->pos();
	}
	else
	{
		// A point drag is the MOVE gesture for an existing point; the ADD is the curve press in
		// mousePressEvent. A press on empty waveform away from the curve is still the clip's move.
		m_gainDrag = GainDrag::Point;
		m_gainDragPoint = point;
		m_gainDragStartDb = edits.envelope[point].gainDb;
		m_gainDragPress = me->pos();
	}
	return true;
}

void SampleClipView::finishGainDrag()
{
	if (m_gainDrag == GainDrag::None) { return; }
	const GainDrag kind = m_gainDrag;
	const ClipEdits after = m_dragEdits;
	m_gainDrag = GainDrag::None;
	m_gainDragPoint = -1;
	setNeedsUpdate(true);
	update();
	// A gesture that did not change the stored value sends no command: a checkpoint that changes
	// nothing would shadow the edit before it, so the user's next undo would appear to do nothing.
	// Two cases both count as "no change": the pointer never moved (only its movement is a drag - the
	// pixel under a stationary press need not be the point's exact stored dB), and a drag that came
	// back to where it started. A pure add always changes the point count.
	const bool moved = m_gainDragMoved;
	m_gainDragMoved = false;
	if (kind == GainDrag::Handle)
	{
		if (!moved || after.gain == m_clip->clipEdits().gain) { return; }
		ControlRegistry::instance()->invoke(QStringLiteral("clip.set_gain"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)},
			{QStringLiteral("gain_db"), static_cast<double>(gainLinearToDb(after.gain))}});
		return;
	}
	{
		const ClipEdits& current = m_clip->clipEdits();
		const bool same = after.envelopeCount == current.envelopeCount
			&& std::equal(after.envelope.begin(), after.envelope.begin() + after.envelopeCount, current.envelope.begin(),
				[](const GainPoint& a, const GainPoint& b) { return a.tick == b.tick && a.gainDb == b.gainDb; });
		if (!moved || same) { return; }
	}
	QJsonArray points;
	for (int i = 0; i < gainPointCount(after); ++i)
	{
		points.append(QJsonObject{{QStringLiteral("tick"), after.envelope[i].tick},
			{QStringLiteral("gain_db"), static_cast<double>(after.envelope[i].gainDb)}});
	}
	// The envelope command replaces the WHOLE list, which is what the drag previewed: `point` (the
	// index the gesture started on) is not part of the wire format, so the sorted list is the edit.
	ControlRegistry::instance()->invoke(QStringLiteral("clip.gain_envelope_set"),
		{{QStringLiteral("clip"), control::clipIdOf(m_clip)}, {QStringLiteral("points"), points}});
}

float SampleClipView::gainAtNormalised(float t)
{
	// The effective multiplier the waveform is drawn with at @a t: the drawn edits' curve - clip gain,
	// envelope and fades - times the polarity sign, both of which the AUDIO applies. The mapping is in
	// TICKS from the clip's start (the axis the envelope overlay and clip.gain_envelope_set use), so the
	// drawn amplitude does not depend on which part of the view a repaint happened to cover.
	const ClipEdits edits = shownEdits();
	return gui::drawnGainAt(edits, m_clip->length().getTicks(), m_clip->startTimeOffset().getTicks(),
		m_clip->sampleLength().getTicks(), t);
}

void SampleClipView::mouseMoveEvent(QMouseEvent* me)
{
	if (m_gainDrag != GainDrag::None)
	{
		// A hover move that lands on the press pixel (Qt delivers one on some platforms) is not a drag.
		m_gainDragMoved = m_gainDragMoved || me->pos() != m_gainDragPress;
		const ClipOverlayFrame frame = overlayFrame(0);
		if (m_gainDrag == GainDrag::Handle)
		{
			// The handle follows the pointer: its level moves by the drag's own distance from the press,
			// not by where on the line the press landed.
			const float db = clipGainDraggedDb(m_gainDragStartDb, me->pos().y() - m_gainDragPress.y(), frame);
			m_dragEdits.gain = gainDbToLinear(std::clamp(db, -60.f, 24.f));
		}
		else
		{
			// A point moves in both axes: its tick from the pointer's x, its gain from the pointer's y -
			// the envelope's own -60..+24 scale, so the drawn dot sits under the pointer.
			const int clipTicks = m_clip->length().getTicks();
			const int tick = std::clamp(gainTickAtX(me->pos().x(), frame), 0, clipTicks);
			const float db = gainDbAtY(me->pos().y(), frame);
			if (!withGainPoint(&m_dragEdits, m_gainDragPoint, tick, db, clipTicks, &m_gainDragPoint))
			{
				// Out of range or full: the drag keeps showing the last accepted position.
				return;
			}
		}
		setNeedsUpdate(true);
		update();
		return;
	}
	if (m_fadeDrag == FadeHandle::None)
	{
		if (m_warpDrag >= 0) { dragWarpMarker(me); return; }
		ClipView::mouseMoveEvent(me);
		// Over a fade handle the pointer shows that it drags sideways, as over a resize edge (UX ux06 #27);
		// over the clip-gain handle or an envelope point it shows that it drags a level.
		if (!me->buttons())
		{
			if (fadeHandleUnder(me->pos()) != FadeHandle::None) { setCursor(Qt::SizeHorCursor); }
			else if (!EditLocks::instance().locks(m_clip) && clipGainHandleAt(shownEdits(), overlayFrame(0), me->pos()))
			{
				setCursor(Qt::SizeVerCursor);
			}
			// Anywhere else the clip keeps the cursor it already had (the inherited move cursor).
		}
		return;
	}
	// fade_in + fade_out must fit in the clip (clip.set_fade refuses more), so a fade stops where the other begins.
	const int clipTicks = m_clip->length().getTicks();
	// With an offset fade (a crossfade into a contained clip) the ramps sit apart, each only bounded by the clip.
	const ClipEdits edits = withValidOffsetFades(m_clip->clipEdits(), clipTicks);
	const bool offsets = edits.fadeInOffsetTicks != 0 || edits.fadeOutOffsetTicks != 0;
	const int offset = m_fadeDrag == FadeHandle::In ? edits.fadeInOffsetTicks : edits.fadeOutOffsetTicks;
	const int other = m_fadeDrag == FadeHandle::In ? edits.fadeOutTicks : edits.fadeInTicks;
	const int room = offsets ? clipTicks - offset : clipTicks - other;
	m_fadeDragTicks = std::max(0, std::min(fadeTicksAt(m_fadeDrag, me->pos().x(), clipTicks, overlayFrame(0), offset), room));
	setNeedsUpdate(true);
	update();
}

void SampleClipView::mousePressEvent( QMouseEvent * _me )
{
	if (startWarpDrag(_me)) { return; }
	if (startFadeDrag(_me)) { return; }
	// The Smart tool already owns a left press in a clip's upper half for range selection. Let its
	// hand-off run before the new gain handle and envelope targets can consume that same press.
	auto* overlay = m_trackView->trackContainerView()->findChild<ArrangerRangeOverlay*>();
	if (overlay != nullptr && overlay->tool() == ArrangerRangeOverlay::Tool::Smart
		&& _me->button() == Qt::LeftButton && _me->pos().y() < height() / 2)
	{
		ClipView::mousePressEvent(_me);
		return;
	}
	// A press on an existing point or on the clip-gain handle takes that gesture FIRST: the handle sits
	// on the level line, so the curve's own add gesture must not win over it.
	if (startGainDrag(_me)) { return; }
	// Q050-125: a plain press ON the drawn level curve adds an envelope point there and starts dragging
	// it. The curve is the visible target, so this gesture needs NO modifier: Alt and Ctrl keep their
	// arranger meaning (unsnapped move/resize, and copy on Apple). A plain press anywhere else is still
	// the clip's move gesture, which is why this runs after the handles and before ClipView's press.
	if (_me->button() == Qt::LeftButton && _me->modifiers() == Qt::NoModifier && !EditLocks::instance().locks(m_clip)
		&& gainCurveAt(shownEdits(), overlayFrame(0), _me->pos()))
	{
		const ClipOverlayFrame frame = overlayFrame(0);
		const ClipEdits edits = withValidOffsetFades(m_clip->clipEdits(), m_clip->length().getTicks());
		const int tick = std::clamp(gainTickAtX(_me->pos().x(), frame), 0, m_clip->length().getTicks());
		const float db = gainDbAtY(_me->pos().y(), frame);
		m_dragEdits = edits;
		m_gainDragPress = _me->pos();
		// The curve press IS the edit: releasing without moving still writes the point.
		m_gainDragMoved = true;
		int written = -1;
		if (withGainPoint(&m_dragEdits, gainPointCount(edits), tick, db, m_clip->length().getTicks(), &written))
		{
			m_gainDrag = GainDrag::Point;
			// The point's index AFTER the sort, not the end it was appended at: a press in the middle
			// of an existing envelope must drag the point it just added, not another one.
			m_gainDragPoint = written;
			m_gainDragStartDb = db;
			setNeedsUpdate(true);
			update();
			return;
		}
	}
	if( _me->button() == Qt::LeftButton &&
		_me->modifiers() & Qt::ControlModifier &&
		_me->modifiers() & Qt::ShiftModifier )
	{
		m_clip->toggleRecord();
	}
	else
	{
		if( _me->button() == Qt::MiddleButton && _me->modifiers() == Qt::ControlModifier )
		{
			auto sClip = dynamic_cast<SampleClip*>(getClip());
			if( sClip )
			{
				sClip->updateTrackClips();
			}
		}
		ClipView::mousePressEvent( _me );
	}
}




void SampleClipView::mouseReleaseEvent(QMouseEvent *_me)
{
	if (m_gainDrag != GainDrag::None)
	{
		finishGainDrag();
		return;
	}
	if (m_fadeDrag != FadeHandle::None)
	{
		const QString key = m_fadeDrag == FadeHandle::In ? QStringLiteral("fade_in") : QStringLiteral("fade_out");
		m_fadeDrag = FadeHandle::None;
		ControlRegistry::instance()->invoke(QStringLiteral("clip.set_fade"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)},
			{key, m_fadeDragTicks}});
		setNeedsUpdate(true);
		update();
		return;
	}
	if (m_warpDrag >= 0)
	{
		finishWarpDrag();
		return;
	}
	if( _me->button() == Qt::MiddleButton && !_me->modifiers() )
	{
		auto sClip = dynamic_cast<SampleClip*>(getClip());
		if( sClip )
		{
			sClip->playbackPositionChanged();
		}
	}
	ClipView::mouseReleaseEvent( _me );
}




void SampleClipView::mouseDoubleClickEvent( QMouseEvent * me )
{
	// gui-1211: enabled warp editing wins over the Knife guard. The guard exists so a knife click does not
	// also open the sample picker / editor, but it ran first here, so with Knife active a double-click added
	// and removed nothing even though Edit warp markers was on.
	if (m_warpEditing)
	{
		if (me->button() != Qt::LeftButton) { return; }
		if (warpGuideAt(warpGuides(m_clip->warpMarkers(), warpShift()), overlayFrame(0), me->pos()) >= 0) { removeWarpMarkerAt(me->pos()); }
		else { addWarpMarkerAt(me->pos().x()); }
		return;
	}

	if (m_trackView->trackContainerView()->knifeMode()) { return; }

	const QString selectedAudioFile = FileDialog::openAudioFile();

	if (selectedAudioFile.isEmpty()) { return; }
	
	if (!m_clip->hasSampleFileLoaded(selectedAudioFile))
	{
		auto sampleBuffer = SampleBuffer::fromFile(selectedAudioFile);
		if (sampleBuffer != SampleBuffer::emptyBuffer())
		{
			m_clip->setSampleBuffer(sampleBuffer);
		}
	}
	m_clip->updateLength();
}




void SampleClipView::paintEvent( QPaintEvent * pe )
{
	QPainter painter( this );

	if( !needsUpdate() )
	{
		painter.drawPixmap(m_paintPixmapXPosition, 0, m_paintPixmap);
		return;
	}

	setNeedsUpdate( false );

	const auto trackViewWidth = getTrackView()->rect().width();

	// Use the clip's height to avoid artifacts when rendering while something else is overlaying the clip.
	const auto viewPortRect = QRect(0, 0, trackViewWidth * 2, rect().height());

	m_paintPixmapXPosition = std::max(0, pe->rect().x() - trackViewWidth);

	if (m_paintPixmap.isNull() || m_paintPixmap.size() != viewPortRect.size())
	{
		m_paintPixmap = QPixmap(viewPortRect.size());
	}

	QPainter p( &m_paintPixmap );

	bool muted = m_clip->getTrack()->isMuted() || m_clip->isMuted();
	bool selected = isSelected();

	QLinearGradient lingrad(0, 0, 0, height());
	QColor c = painter.background().color();
	if (muted) { c = c.darker(150); }
	// The selected body is darkened less than a muted one (120, not 150): the waveform is the clip's
	// content and has to stay legible ON that body, and at 150 the theme's clip ink reaches only 2.2:1
	// there, 3.0:1 at 130 (GUI SWEEP 050/m0-train-56). Still darker than an unselected clip, so
	// selection reads, and muted clips keep their own, deader shade.
	if (selected) { c = c.darker(120); }

	lingrad.setColorAt( 1, c.darker( 300 ) );
	lingrad.setColorAt( 0, c );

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

	auto clipColor = m_clip->color().value_or(m_clip->getTrack()->color().value_or(painter.pen().brush().color()));

	p.setPen(clipColor);

	if (muted)
	{
		QColor penColor = p.pen().brush().color();
		penColor.setHsv(penColor.hsvHue(), penColor.hsvSaturation() / 4, penColor.value());
		p.setPen(penColor.darker(250));
	}
	// A selected clip's body above is already darker than an unselected one. Darkening the waveform's
	// ink WITH it (the inherited behaviour) moves the content towards its own background and was the
	// second half of the sweep failure, so the ink keeps the colour it has on an unselected clip.

	const int spacing = BORDER_WIDTH + 1;
	const float ppb = fixedClips() ?
			( parentWidget()->width() - 2 * BORDER_WIDTH )
					/ (float) m_clip->length().getBar() :
								pixelsPerBar();

	float nom = Engine::getSong()->getTimeSigModel().getNumerator();
	float den = Engine::getSong()->getTimeSigModel().getDenominator();
	float ticksPerBar = DefaultTicksPerBar * nom / den;
	float offsetStart = m_clip->startTimeOffset() / ticksPerBar * pixelsPerBar();
	float sampleLength = m_clip->sampleLength() * ppb / ticksPerBar;

	const auto& sample = m_clip->m_sample;

	const auto sampleRextX = static_cast<int>(offsetStart) - m_paintPixmapXPosition;

	if (sample.sampleSize() > 0)
	{
		const auto param = SampleThumbnail::VisualizeParameters{
			.sampleRect = QRect(sampleRextX, spacing, sampleLength, height() - spacing),
			.viewportRect = viewPortRect,
			.amplification = sample.amplification(),
			.reversed = sample.reversed(),
			// Q050-125: the drawn amplitude follows the effective gain (clip gain, envelope, fades)
			// and the polarity sign, so the waveform shows the level the clip renders at.
			.gainAt = [this](float t) { return gainAtNormalised(t); },
			.envelopeOutline = true  // gui-1201: a steady tone keeps its peak edges instead of one flat slab
		};

		// Q050-063: a warped clip draws each stretch between markers at its own width (SampleClipWarpEdit.cpp).
		if (!paintWarpedWaveform(p, viewPortRect, spacing, -m_paintPixmapXPosition)) { m_sampleThumbnail.visualize(param, p); }
	}
	// gui-1202 (flip b-split-to-stems-quality-menu, D-WAV "illegible name"): the name's plate lies over the
	// waveform BEFORE the overlays, so the clip's own content never runs under the letters while the fade
	// and gain handles stay on top of it - and stay grabbable where they are drawn. The letters follow the
	// overlays below, so a gain line or a warp guide cannot bury them.
	paintNamePlate(p, c);
	// The gain envelope, the clip-gain line and handle, the fades and their handles (SampleClipOverlays.cpp).
	const ClipOverlayFrame frame = overlayFrame(static_cast<int>(-m_paintPixmapXPosition));
	paintClipGain(p, shownEdits(), frame, textColor());  // Q050-125: the level line and its drag handle
	paintGainEnvelope(p, shownEdits(), frame, textColor());
	paintFades(p, shownEdits(), m_clip->length().getTicks(), frame, textColor());
	if (arrangement::modes().showTransients) { paintTransients(p, transientTicks(), frame, textColor()); }
	paintSnapPoint(p, shownEdits(), frame, textColor());  // ED-022
	paintWarpGuides(p, shownWarpGuides(), frame, QColor(0xff, 0xb0, 0x00), m_warpDrag);  // Q050-063

	paintNameLabel(p);

	// disable antialiasing for borders, since its not needed
	p.setRenderHint( QPainter::Antialiasing, false );

	// inner border
	p.setPen( c.lighter( 135 ) );
	p.drawRect(
		-m_paintPixmapXPosition + 1,
		1,
		rect().right() - BORDER_WIDTH,
		rect().bottom() - BORDER_WIDTH );

	// outer border
	p.setPen( c.darker( 200 ) );
	p.drawRect(-m_paintPixmapXPosition, 0, rect().right(), rect().bottom());

	// draw the 'muted' pixmap only if the clip was manually muted
	if( m_clip->isMuted() )
	{
		const int spacing = BORDER_WIDTH;
		const int size = 14;
		p.drawPixmap( spacing, height() - ( size + spacing ),
			embed::getIconPixmap( "muted", size, size ) );
	}

	if ( m_marker )
	{
		p.setPen(markerColor());
		p.drawLine(m_markerPos, rect().bottom(), m_markerPos, rect().top());
	}
	// A clip armed to record (clip.set_record) says so until its take lands: recording a sample
	// track works since R2.2 / BUGS_FOUND 11.8 and 11.17, which is why upstream's badge is back.
	if( m_clip->isRecord() )
	{
		p.setFont( adjustedToPixelSize( p.font(), SMALL_FONT_SIZE ) );

		p.setPen( textShadowColor() );
		p.drawText( 10, p.fontMetrics().height()+1, "Rec" );
		p.setPen( textColor() );
		p.drawText( 9, p.fontMetrics().height(), "Rec" );

		p.setBrush( QBrush( textColor() ) );
		p.drawEllipse( 4, 5, 4, 4 );
	}

	// Q050-111: a clip with effects of its own says so, bottom right.
	paintClipEffectsBadge(p, rect(), *m_clip, textColor(), textShadowColor());

	p.end();

	painter.drawPixmap(m_paintPixmapXPosition, 0, m_paintPixmap);
}




void SampleClipView::reverseSample()
{
	// Cluster 1652: the reversal (the flag and the mirrored start offset below) is one
	// user edit, so it is ONE journal step. The clip's checkpoint captures both values
	// (SampleClip::saveSettings writes `off` and the `reversed` attribute, and
	// loadSettings reads both back), so a single pre-change checkpoint undoes the
	// whole action.
	m_clip->addJournalCheckPoint();
	m_clip->m_sample.setReversed(!m_clip->m_sample.reversed());
	// The direction decides WHICH audio the clip plays, so the analysed range moves with it: the
	// analysis cache is dropped and the next paint analyses the new audible window (the mirror of
	// the window for a reversed clip). Without this the overlay kept the transients of the range
	// the clip played before the reversal, and only re-mapped them.
	m_transientAudioKey.clear();
	m_transientKey.clear();
	m_clip->setStartTimeOffset(m_clip->length() - m_clip->startTimeOffset() - m_clip->sampleLength());
	// Q050-162: the clip's own announcement of a direction change (the one its load
	// path already makes), so a Repeat / Gate clip re-reads its transients.
	emit m_clip->wasReversed();
	Engine::getSong()->setModified();
	update();
}



void SampleClipView::setAutomationGhost()
{
	auto aEditor = gui::getGUI()->automationEditor();
	aEditor->setGhostSample(m_clip);
	gui::getGUI()->mainWindow()->revealPanel(QStringLiteral("automation"));
}

int SampleClipView::warpShift() const
{
	return m_clip->startTimeOffset().getTicks();
}

namespace
{

/*! A warp gesture the engine refused: the command's own words, on the status bar and floating over the editor.
 *  The gesture handlers used to drop the command's result, so a refusal left the musician with no marker and no
 *  reason (cluster gui-1201). GUI thread only. */
void reportWarpRefusal(const QString& title, const ControlResult& result)
{
	if (result.ok || getGUI() == nullptr || getGUI()->mainWindow() == nullptr) { return; }
	getGUI()->mainWindow()->statusBar()->showMessage(result.errorMessage, 8000);
	TextFloat::displayMessage(title, result.errorMessage, embed::getIconPixmap("error", 24, 24), 6000);
}

} // namespace

void SampleClipView::setWarpEditing(bool editing)
{
	m_warpEditing = editing;
	m_warpDrag = -1;
	setNeedsUpdate(true);
	update();
}

WarpMarkers SampleClipView::shownWarpMap() const
{
	WarpMarkers shown = m_clip->warpMarkers();
	if (m_warpDrag < 0 || m_warpDrag >= shown.size()) { return shown; }
	std::array<WarpMarker, WarpMarkers::MaxMarkers> moved{};
	for (int i = 0; i < shown.size(); ++i) { moved[static_cast<std::size_t>(i)] = shown[i]; }
	moved[static_cast<std::size_t>(m_warpDrag)].offsetTicks = m_warpDragOffset;
	WarpMarkers preview;
	// The drag keeps the marker between its neighbours, so this holds; if it ever did not, the committed map is shown.
	return preview.set(std::span<const WarpMarker>(moved.data(), static_cast<std::size_t>(shown.size()))) ? preview : shown;
}

std::vector<WarpGuide> SampleClipView::shownWarpGuides() const
{
	return warpGuides(shownWarpMap(), warpShift());
}

std::vector<WarpWaveformSegment> SampleClipView::shownWarpSegments(int xOrigin)
{
	const WarpMarkers map = shownWarpMap();
	if (map.empty() || m_clip->sample().reversed()) { return {}; }
	const SampleWindow window = m_clip->sampleWindow();
	ClipOverlayFrame frame = overlayFrame(xOrigin);
	return warpWaveformSegments(map, window.sourceIn, window.sourceOut, static_cast<f_cnt_t>(m_clip->sample().sampleSize()),
		m_clip->clipFramesPerTick(), warpShift(), frame);
}

bool SampleClipView::paintWarpedWaveform(QPainter& p, const QRect& viewPortRect, int spacing, int xOrigin)
{
	const std::vector<WarpWaveformSegment> segments = shownWarpSegments(xOrigin);
	if (segments.empty()) { return false; }
	const auto& sample = m_clip->m_sample;
	for (const WarpWaveformSegment& segment : segments)
	{
		// The whole buffer's rectangle at this stretch's scale; the viewport cuts out the stretch itself.
		const double whole = (segment.x1 - segment.x0) / (segment.end - segment.start);
		if (whole > 1.0e8) { continue; }  // a few frames stretched across the clip: nothing to draw but a smear
		const int left = segment.x0 - static_cast<int>(std::lround(segment.start * whole));
		const auto param = SampleThumbnail::VisualizeParameters{
			.sampleRect = QRect(left, spacing, static_cast<int>(std::lround(whole)), height() - spacing),
			.viewportRect = QRect(segment.x0, viewPortRect.y(), segment.x1 - segment.x0, viewPortRect.height()),
			.amplification = sample.amplification(),
			.reversed = false,
			.gainAt = {},
			.envelopeOutline = true  // gui-1201: the same look as the unwarped waveform
		};
		m_sampleThumbnail.visualize(param, p);
	}
	return true;
}

void SampleClipView::addWarpEditMenu(QMenu* cm)
{
	QMenu* warp = cm->addMenu(tr("Warp markers"));
	QAction* editing = warp->addAction(tr("Edit warp markers"));
	editing->setCheckable(true);
	editing->setChecked(m_warpEditing);
	editing->setToolTip(tr("Double-click the waveform to add a marker, drag one to move it, double-click one to remove it"));
	connect(editing, &QAction::toggled, this, &SampleClipView::setWarpEditing);

	warp->addSeparator();
	auto* group = new QActionGroup(warp);
	const std::pair<QString, WarpSnap> choices[] = {
		{tr("Snap to grid"), WarpSnap::Grid}, {tr("Snap to transients"), WarpSnap::Transient}, {tr("No snap"), WarpSnap::Off}};
	for (const auto& [text, snap] : choices)
	{
		QAction* action = warp->addAction(text);
		action->setCheckable(true);
		action->setChecked(m_warpSnap == snap);
		group->addAction(action);
		connect(action, &QAction::triggered, this, [this, snap = snap]() { m_warpSnap = snap; });
	}
}

bool SampleClipView::startWarpDrag(QMouseEvent* me)
{
	if (!m_warpEditing || me->button() != Qt::LeftButton || EditLocks::instance().locks(m_clip)) { return false; }
	const std::vector<WarpGuide> guides = warpGuides(m_clip->warpMarkers(), warpShift());
	const int index = warpGuideAt(guides, overlayFrame(0), me->pos());
	if (index < 0) { return false; }
	m_warpDrag = index;
	m_warpDragFrame = guides[static_cast<std::size_t>(index)].sourceFrame;
	m_warpDragStart = m_warpDragOffset = guides[static_cast<std::size_t>(index)].offsetTicks;
	setNeedsUpdate(true);
	update();
	return true;
}

void SampleClipView::dragWarpMarker(QMouseEvent* me)
{
	const WarpMarkers& committed = m_clip->warpMarkers();
	// A marker stays strictly between its neighbours in timeline position - warp.move's own rule.
	const tick_t low = m_warpDrag > 0 ? committed[m_warpDrag - 1].offsetTicks + 1 : std::numeric_limits<tick_t>::min();
	const tick_t high = m_warpDrag + 1 < committed.size() ? committed[m_warpDrag + 1].offsetTicks - 1
		: std::numeric_limits<tick_t>::max();
	const ClipOverlayFrame frame = overlayFrame(0);
	const tick_t wanted = warpOffsetAtX(me->pos().x(), frame, warpShift());
	// Alt drags without snapping, as it does for a clip's own move.
	const WarpSnap snap = me->modifiers() & Qt::AltModifier ? WarpSnap::Off : m_warpSnap;
	const float snapBars = getGUI()->songEditor()->m_editor->getSnapSize();
	const int gridTicks = std::max(1, static_cast<int>(std::lround(snapBars * TimePos::ticksPerBar())));
	const tick_t origin = m_clip->startPosition().getTicks() + warpShift();
	const int reach = static_cast<int>(8 / std::max(0.001f, frame.pixelsPerTick));  // eight pixels
	m_warpDragOffset = snapWarpOffset(wanted, snap, origin, gridTicks, snap == WarpSnap::Transient ? transientTicks() : std::vector<int>(),
		reach, low, high);
	setNeedsUpdate(true);
	update();
}

void SampleClipView::finishWarpDrag()
{
	const tick_t offset = m_warpDragOffset;
	const bool moved = offset != m_warpDragStart;
	// Keep showing the dragged position until the command has landed: the map it writes is the one shown.
	if (moved)
	{
		const ControlResult result = ControlRegistry::instance()->invoke(QStringLiteral("warp.move"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)},
			{QStringLiteral("source_frame"), static_cast<qint64>(m_warpDragFrame)}, {QStringLiteral("offset_ticks"), static_cast<qint64>(offset)}});
		reportWarpRefusal(tr("Warp marker not moved"), result);
	}
	m_warpDrag = -1;
	setNeedsUpdate(true);
	update();
}

void SampleClipView::addWarpMarkerAt(int x)
{
	if (EditLocks::instance().locks(m_clip)) { return; }
	// The marker pins the frame heard at the click, where it is heard: adding changes no sound, dragging then does.
	const tick_t offset = warpOffsetAtX(x, overlayFrame(0), warpShift());
	const f_cnt_t frame = m_clip->sourceFrameAt(TimePos(m_clip->startPosition().getTicks() + warpShift() + static_cast<int>(offset)));
	const ControlResult added = ControlRegistry::instance()->invoke(QStringLiteral("warp.add"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)},
		{QStringLiteral("source_frame"), static_cast<qint64>(frame)}, {QStringLiteral("offset_ticks"), static_cast<qint64>(offset)}});
	reportWarpRefusal(tr("Warp marker not added"), added);
}

void SampleClipView::removeWarpMarkerAt(const QPoint& pos)
{
	const std::vector<WarpGuide> guides = warpGuides(m_clip->warpMarkers(), warpShift());
	const int index = warpGuideAt(guides, overlayFrame(0), pos);
	if (index < 0 || EditLocks::instance().locks(m_clip)) { return; }
	const ControlResult removed = ControlRegistry::instance()->invoke(QStringLiteral("warp.remove"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)},
		{QStringLiteral("source_frame"), static_cast<qint64>(guides[static_cast<std::size_t>(index)].sourceFrame)}});
	reportWarpRefusal(tr("Warp marker not removed"), removed);
}

} // namespace lmms::gui
