/*
 * AudioFileProcessor.cpp - instrument for using audio files
 *
 * Copyright (c) 2004-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#include "AudioFileProcessorView.h"

#include "AudioFileProcessor.h"
#include "AudioFileProcessorWaveView.h"

#include <QPainter>
#include <QPushButton>
#include <QTimer>

#include "ComboBox.h"
#include "DataFile.h"
#include "DesignTokens.h"
#include "FileDialog.h"
#include "FontHelper.h"
#include "Knob.h"
#include "LcdSpinBox.h"
#include "InstrumentTrack.h"
#include "PixmapButton.h"
#include "SamplerTakeButton.h"
#include "Song.h"
#include "StringPairDrag.h"
#include "Track.h"
#include "Clipboard.h"


namespace lmms
{

namespace gui
{

AudioFileProcessorView::AudioFileProcessorView(Instrument* instrument,
							QWidget* parent) :
	InstrumentViewFixedSize(instrument, parent)
{
	m_openAudioFileButton = new PixmapButton(this);
	m_openAudioFileButton->setCursor(Qt::PointingHandCursor);
	m_openAudioFileButton->move(227, 72);
	m_openAudioFileButton->setActiveGraphic(PLUGIN_NAME::getIconPixmap(
							"select_file"));
	m_openAudioFileButton->setInactiveGraphic(PLUGIN_NAME::getIconPixmap(
							"select_file"));
	connect(m_openAudioFileButton, SIGNAL(clicked()),
					this, SLOT(openAudioFile()));
	m_openAudioFileButton->setToolTip(tr("Open sample"));

	// Q050-156: record the input straight into this sampler - the same registered
	// record.sampler_capture* commands an agent runs (SamplerTakeButton.h).
	m_recordTakeButton = new QPushButton(tr("Record take"), this);
	m_recordTakeButton->setObjectName(QStringLiteral("audioFileProcessorRecordTake"));
	m_recordTakeButton->setGeometry(5, 148, 90, 20);
	m_recordTakeButton->setToolTip(tr("Record the input into this sampler; click again to stop"));
	connect(m_recordTakeButton, &QPushButton::clicked, this, &AudioFileProcessorView::recordTake);

	m_reverseButton = new PixmapButton(this);
	m_reverseButton->setCheckable(true);
	m_reverseButton->move(164, 105);
	m_reverseButton->setActiveGraphic(PLUGIN_NAME::getIconPixmap(
							"reverse_on"));
	m_reverseButton->setInactiveGraphic(PLUGIN_NAME::getIconPixmap(
							"reverse_off"));
	m_reverseButton->setToolTip(tr("Reverse sample"));

// loop button group

	auto m_loopOffButton = new PixmapButton(this);
	m_loopOffButton->setCheckable(true);
	m_loopOffButton->move(190, 105);
	m_loopOffButton->setActiveGraphic(PLUGIN_NAME::getIconPixmap(
							"loop_off_on"));
	m_loopOffButton->setInactiveGraphic(PLUGIN_NAME::getIconPixmap(
							"loop_off_off"));
	m_loopOffButton->setToolTip(tr("Disable loop"));

	auto m_loopOnButton = new PixmapButton(this);
	m_loopOnButton->setCheckable(true);
	m_loopOnButton->move(190, 124);
	m_loopOnButton->setActiveGraphic(PLUGIN_NAME::getIconPixmap(
							"loop_on_on"));
	m_loopOnButton->setInactiveGraphic(PLUGIN_NAME::getIconPixmap(
							"loop_on_off"));
	m_loopOnButton->setToolTip(tr("Enable loop"));

	auto m_loopPingPongButton = new PixmapButton(this);
	m_loopPingPongButton->setCheckable(true);
	m_loopPingPongButton->move(216, 124);
	m_loopPingPongButton->setActiveGraphic(PLUGIN_NAME::getIconPixmap(
							"loop_pingpong_on"));
	m_loopPingPongButton->setInactiveGraphic(PLUGIN_NAME::getIconPixmap(
							"loop_pingpong_off"));
	m_loopPingPongButton->setToolTip(tr("Enable ping-pong loop"));

	m_loopGroup = new AutomatableButtonGroup(this);
	m_loopGroup->addButton(m_loopOffButton);
	m_loopGroup->addButton(m_loopOnButton);
	m_loopGroup->addButton(m_loopPingPongButton);

	m_stutterButton = new PixmapButton(this);
	m_stutterButton->setCheckable(true);
	m_stutterButton->move(164, 124);
	m_stutterButton->setActiveGraphic(PLUGIN_NAME::getIconPixmap(
								"stutter_on"));
	m_stutterButton->setInactiveGraphic(PLUGIN_NAME::getIconPixmap(
								"stutter_off"));
	m_stutterButton->setToolTip(
		tr("Continue sample playback across notes"));

	m_ampKnob = new VolumeKnob(KnobType::Bright26, this);
	m_ampKnob->move(5, 108);
	m_ampKnob->setHintText(tr("Amplify:"), "%");

	m_startKnob = new AudioFileProcessorWaveView::knob(this);
	m_startKnob->move(50, 108);
	m_startKnob->setHintText(tr("Start point:"), "");

	m_endKnob = new AudioFileProcessorWaveView::knob(this);
	m_endKnob->move(130, 108);
	m_endKnob->setHintText(tr("End point:"), "");

	m_loopKnob = new AudioFileProcessorWaveView::knob(this);
	m_loopKnob->move(90, 108);
	m_loopKnob->setHintText(tr("Loopback point:"), "");

// interpolation selector
	m_interpBox = new ComboBox(this);
	m_interpBox->setGeometry(142, 62, 82, ComboBox::DEFAULT_HEIGHT);

// attack / release (ms) and the voice limit - the strip between the logo and the file name
	m_attackKnob = new Knob(KnobType::Small17, this);
	m_attackKnob->move(10, 62);
	m_attackKnob->setHintText(tr("Attack:"), " ms");

	m_releaseKnob = new Knob(KnobType::Small17, this);
	m_releaseKnob->move(52, 62);
	m_releaseKnob->setHintText(tr("Release:"), " ms");

	m_voiceLimitBox = new LcdSpinBox(2, this, "Voice limit");
	m_voiceLimitBox->move(94, 63);
	m_voiceLimitBox->setToolTip(tr("Voice limit: at this many sounding notes a new note takes over the voice that was released the longest ago, or else the oldest held one"));

// wavegraph
	m_waveView = 0;
	newWaveView();

	connect(castModel<AudioFileProcessor>(), SIGNAL(isPlaying(lmms::f_cnt_t)),
			m_waveView, SLOT(isPlaying(lmms::f_cnt_t)));

	// Cluster p12-315: the playhead leaves the render thread through a single
	// polling timer, so render periods never post GUI events or allocate for
	// playhead updates. The view polls; the model publishes from the render path.
	auto* const playheadPoll = new QTimer(this);
	playheadPoll->setObjectName(QStringLiteral("audioFileProcessorPlayheadPoll"));
	connect(playheadPoll, &QTimer::timeout, castModel<AudioFileProcessor>(), &AudioFileProcessor::pollPlayhead);
	playheadPoll->start(20);

	qRegisterMetaType<lmms::f_cnt_t>("lmms::f_cnt_t");

	setAcceptDrops(true);
}

void AudioFileProcessorView::dragEnterEvent(QDragEnterEvent* dee)
{
	// For mimeType() and MimeType enum class
	using namespace Clipboard;

	if (dee->mimeData()->hasFormat(mimeType(MimeType::StringPair)))
	{
		QString txt = dee->mimeData()->data(
						mimeType(MimeType::StringPair));
		if (txt.section(':', 0, 0) == QString("clip_%1").arg(
							static_cast<int>(Track::Type::Sample)))
		{
			dee->acceptProposedAction();
		}
		else if (txt.section(':', 0, 0) == "samplefile")
		{
			dee->acceptProposedAction();
		}
		else
		{
			dee->ignore();
		}
	}
	else
	{
		dee->ignore();
	}
}

void AudioFileProcessorView::newWaveView()
{
	if (m_waveView)
	{
		delete m_waveView;
		m_waveView = 0;
	}
	m_waveView = new AudioFileProcessorWaveView(this, 245, 75, &castModel<AudioFileProcessor>()->sample(),
		dynamic_cast<AudioFileProcessorWaveView::knob*>(m_startKnob),
		dynamic_cast<AudioFileProcessorWaveView::knob*>(m_endKnob),
		dynamic_cast<AudioFileProcessorWaveView::knob*>(m_loopKnob));
	m_waveView->move(2, 172);
	
	m_waveView->show();
}

void AudioFileProcessorView::dropEvent(QDropEvent* de)
{
	const auto type = StringPairDrag::decodeKey(de);
	const auto value = StringPairDrag::decodeValue(de);

	if (type == "samplefile") { castModel<AudioFileProcessor>()->setAudioFile(value); }
	else if (type == QString("clip_%1").arg(static_cast<int>(Track::Type::Sample)))
	{
		DataFile dataFile(value.toUtf8());
		castModel<AudioFileProcessor>()->setAudioFile(dataFile.content().firstChild().toElement().attribute("src"));
	}
	else
	{
		de->ignore();
		return;
	}

	m_waveView->updateSampleRange();
	Engine::getSong()->setModified();
	de->accept();
}

void AudioFileProcessorView::paintEvent(QPaintEvent*)
{
	QPainter p(this);

	static auto s_artwork = PLUGIN_NAME::getIconPixmap("artwork");
	p.drawPixmap(0, 0, s_artwork);

	auto a = castModel<AudioFileProcessor>();

	QString file_name = "";

	int idx = a->sample().sampleFile().length();

	p.setFont(adjustedToPixelSize(font(), SMALL_FONT_SIZE));

	QFontMetrics fm(p.font());

	// simple algorithm for creating a text from the filename that
	// matches in the white rectangle
	while(idx > 0 &&
		fm.size(Qt::TextSingleLine, file_name + "...").width() < 210)
	{
		file_name = a->sample().sampleFile()[--idx] + file_name;
	}

	if (idx > 0)
	{
		file_name = "..." + file_name;
	}

	p.setPen(QColor(255, 255, 255));
	p.drawText(8, 99, file_name);

	// captions of the attack / release / voice controls
	// Cluster gui-1201-session-b-audio-file-processor-attack-re-e7d694fc07a6: the captions get a
	// strip of their own instead of being painted straight on the artwork. The artwork's note
	// graphic fills this row on the left, so ATTACK was light grey on a near-white graphic
	// (1.35:1) and the two captions on the artwork's greys measured 3.88:1 and 3.77:1 - all
	// three under WCAG AA's 4.5:1 for text. The strip is the theme's own caption pair (the
	// panel surface behind textMuted), which DesignTokensTest holds to that minimum.
	p.fillRect(QRect(2, 51, 139, 10), tokens::palette().panel);
	p.setPen(tokens::palette().textMuted);
	p.drawText(6, 59, tr("ATTACK"));
	p.drawText(48, 59, tr("RELEASE"));
	p.drawText(96, 59, tr("VOICES"));
}

void AudioFileProcessorView::sampleUpdated()
{
	m_waveView->updateSampleRange();
	m_waveView->update();
	update();
}

void AudioFileProcessorView::openAudioFile()
{
	QString af = FileDialog::openAudioFile();
	if (af.isEmpty()) { return; }

	castModel<AudioFileProcessor>()->setAudioFile(af);
	Engine::getSong()->setModified();
	m_waveView->updateSampleRange();
}

void AudioFileProcessorView::recordTake()
{
	samplerTakeButtonStep(m_recordTakeButton,
		QStringLiteral("trk-%1").arg(castModel<AudioFileProcessor>()->instrumentTrack()->id()));
}

void AudioFileProcessorView::modelChanged()
{
	auto a = castModel<AudioFileProcessor>();
	connect(a, &AudioFileProcessor::sampleUpdated, this, &AudioFileProcessorView::sampleUpdated);
	m_ampKnob->setModel(&a->ampModel());
	m_startKnob->setModel(&a->startPointModel());
	m_endKnob->setModel(&a->endPointModel());
	m_loopKnob->setModel(&a->loopPointModel());
	m_reverseButton->setModel(&a->reverseModel());
	m_loopGroup->setModel(&a->loopModel());
	m_stutterButton->setModel(&a->stutterModel());
	m_interpBox->setModel(&a->interpolationModel());
	m_attackKnob->setModel(&a->attackModel());
	m_releaseKnob->setModel(&a->releaseModel());
	m_voiceLimitBox->setModel(&a->voiceLimitModel());
	sampleUpdated();
}

} // namespace gui

} // namespace lmms
