/*
 * MixerMeteringTest.cpp - 0.5.0 L08 metering: the meters' ballistics, the Selected channel filter,
 *                         the live input meters and the stereo phase view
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

/*! MX-128: the meters' fall-off and peak hold are view options (window.mixer_view, kept in ui/mixerview with
 *  the others) and the strips' meters move by them. MX-005: a "Selected" filter shows only the channels picked
 *  for it - by window.mixer_view, a Ctrl+click on a strip or the mode bar's picker. MX-134: Large Meters shows
 *  the engine's input live, with the mixer's ballistics. MX-137: a goniometer (window.phase_scope) shows one
 *  channel's stereo picture beside its correlation, fed by a realtime-safe tap (PhaseScopeTapTest holds the
 *  tap). Needs the real application (a Fader cannot be built without it). */

#include <QtTest>

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#include <thread>
#include <vector>

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QFont>
#include <QAccessible>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QHelpEvent>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QToolTip>
#include <QWindow>

#include "AccessibleWidgets.h"
#include "AudioEngine.h"
#include "ConfigManager.h"
#include "ControlMeterSupport.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "Fader.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "InputLevelMeter.h"
#include "InputMeter.h"
#include "MainWindow.h"
#include "MasterLoudnessTap.h"
#include "MeterSpeech.h"
#include "Mixer.h"
#include "MixerChannelView.h"
#include "MixerModeBar.h"
#include "MixerView.h"
#include "MixerViewOptions.h"
#include "MixerWindows.h"
#include "PeakIndicator.h"
#include "PhaseScopeTap.h"
#include "PhaseScopeView.h"
#include "SampleFrame.h"
#include "Shell.h"
#include "ShellSelection.h"
#include "SimpleTextFloat.h"
#include "Song.h"
#include "SongEditor.h"
#include "TextFloat.h"
#include "Track.h"
#include "TrackView.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The tooltip label Qt built for the last showText (a QTipLabel; the offscreen platform has no active window, so it
//! is not mapped, but it is the real label with the real text and size), or null if no tip was ever built.
QWidget* visibleTipLabel()
{
	for (QWidget* widget : QApplication::allWidgets())
	{
		if (QLatin1String(widget->metaObject()->className()) == QLatin1String("QTipLabel")) { return widget; }
	}
	return nullptr;
}

//! Evidence: with MIXER_PEAK_PROOF_PNG set, the master strip and the tooltip its peak number shows are written side by side.
bool savePeakTooltipProof(QWidget* strip, QWidget* tip)
{
	const QString path = qEnvironmentVariable("MIXER_PEAK_PROOF_PNG");
	if (path.isEmpty()) { return true; }
	if (tip == nullptr) { return false; }
	const QPixmap stripShot = strip->grab();
	const QPixmap tipShot = tip->grab();
	QPixmap out(stripShot.width() + tipShot.width() + 8, qMax(stripShot.height(), tipShot.height()));
	out.fill(Qt::black);
	QPainter painter(&out);
	painter.drawPixmap(0, 0, stripShot);
	painter.drawPixmap(stripShot.width() + 8, 0, tipShot);
	painter.end();
	return out.save(path, "PNG");
}

//! The view's half-second sync, now: a count change rebuilds the strips, the next pass applies the options.
void syncMixer()
{
	getGUI()->mixerView()->syncWithMixer();
	getGUI()->mixerView()->syncWithMixer();
}

/*! MX-021: run what is queued for the mixer view, and only that. No event-loop turn: the view's half-second sync
 *  timer cannot fire and mask a missing connection, and a deferred delete stays queued. */
void deliverQueuedRefresh()
{
	QCoreApplication::sendPostedEvents(getGUI()->mixerView(), QEvent::MetaCall);
}

/*! The arranger builds a view for a new track from a queued call. Deliver the queued calls only: a full event-loop
 *  turn also runs window activation, which the later shortcut test (speakMeter...) needs left alone. */
void buildTrackViews()
{
	QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
}

//! Leave the view as the other tests expect it: every channel shown, nothing picked, not following.
void restoreViewDefaults()
{
	const ControlResult reset = run(QStringLiteral("window.mixer_view"), {{QStringLiteral("selected_channels"), QJsonArray{}},
		{QStringLiteral("filter"), QStringLiteral("all")}, {QStringLiteral("follow_selection"), false}});
	QVERIFY2(reset.ok, qPrintable(reset.errorMessage));
	syncMixer();
}

/*! Remove a fixture track the way the arranger does: its view first, while the track it reads is alive
 *  (TrackContainerView::deleteTrackView; ~InstrumentTrackView reads its model). False when the track has no view:
 *  the arranger builds one a turn after the track is added, so a fixture turns the event loop once after adding. */
bool removeTrack(Track* track)
{
	SongEditor* arranger = getGUI()->songEditor()->m_editor;
	for (TrackView* trackView : arranger->trackViews())
	{
		if (trackView->getTrack() == track)
		{
			arranger->deleteTrackView(trackView);
			return true;
		}
	}
	return false;
}

//! One meter tick (the main window's 60 Hz periodicUpdate drives it).
void tick()
{
	QVERIFY(QMetaObject::invokeMethod(getGUI()->mixerView(), "updateFaders", Qt::DirectConnection));
}

QStringList s_emitted;

//! Stands in for the platform bridge: the text a screen reader would be given for an announcement.
void recordAccessibilityEvent(QAccessibleEvent* event)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
	if (event->type() == QAccessible::Announcement)
	{
		s_emitted << static_cast<QAccessibleAnnouncementEvent*>(event)->message();
	}
#else
	if (event->type() == QAccessible::Alert && event->accessibleInterface() != nullptr)
	{
		s_emitted << event->accessibleInterface()->text(QAccessible::Name);
	}
#endif
}

QString ch(int index) { return control::channelIdOf(Engine::mixer()->mixerChannel(index)); }

QJsonArray selection() { return run(QStringLiteral("window.mixer_view")).result.value(QStringLiteral("selected_channels")).toArray(); }

QJsonObject savedOptions()
{
	return QJsonDocument::fromJson(ConfigManager::inst()->value(QStringLiteral("ui"), QStringLiteral("mixerview")).toUtf8()).object();
}

//! gui-1201: the words a floating notice shows, or empty when no new one appeared.
QString noticeText(const QList<TextFloat*>& before)
{
	for (TextFloat* shown : getGUI()->mainWindow()->findChildren<TextFloat*>())
	{
		if (before.contains(shown) || !shown->isVisible()) { continue; }
		QStringList words;
		for (QLabel* label : shown->findChildren<QLabel*>())
		{
			if (!label->isHidden() && !label->text().isEmpty()) { words << label->text(); }
		}
		return words.join(QLatin1Char(' '));
	}
	return QString();
}

//! gui-1201: press Speak Meter as a person does - Ctrl+Shift+M and a strip's menu entry both trigger this one
//! action - and read the notice it leaves beside the mixer.
QString speakMeterAndReadNotice()
{
	QAction* action = getGUI()->mixerView()->speakMeterAction();
	if (action == nullptr) { return QString(); }
	const QList<TextFloat*> before = getGUI()->mainWindow()->findChildren<TextFloat*>();
	action->trigger();
	return noticeText(before);
}

//! Three seconds of a 1 kHz tone through the master loudness tap, so its short-term window is ready.
void feedTheShortTermWindow(MasterLoudnessTap* tap)
{
	const sample_rate_t rate = tap->sampleRate();
	std::vector<SampleFrame> signal(static_cast<std::size_t>(rate * 3) + 4096);
	for (std::size_t i = 0; i < signal.size(); ++i)
	{
		const auto value = static_cast<sample_t>(0.1 * std::sin(2.0 * M_PI * 1000.0 * static_cast<double>(i) / rate));
		signal[i] = SampleFrame(value, value);
	}
	for (std::size_t at = 0; at < signal.size(); at += 512)
	{
		tap->feed(signal.data() + at, static_cast<f_cnt_t>(std::min<std::size_t>(512, signal.size() - at)));
	}
}

//! Latch for the loudness tap's feed seam (below): the first feed to reach it holds still
//! until the test lets it go; later arrivals pass straight through. Synchronization only -
//! no sleeps and no wall-clock values anywhere in the test that uses it.
std::atomic<bool> s_feedEntered{false};
std::atomic<bool> s_feedReleased{false};

void holdTheFirstFeedInsideTheTap()
{
	if (s_feedEntered.exchange(true, std::memory_order_acq_rel)) { return; }
	while (!s_feedReleased.load(std::memory_order_acquire)) { std::this_thread::yield(); }
}

//! cluster new-p9-336: the goniometer has a point off its horizontal axis - the mono signal standing up the middle.
bool showsSignal(const PhaseScopeView* view)
{
	for (std::size_t i = 0; i < view->pointCount(); ++i)
	{
		if (std::abs(view->point(i).y()) > 1e-6) { return true; }
	}
	return false;
}

//! cluster new-p9-336: where the proof capture of the reopened Phase Scope is written (beside the test binary).
QString reopenedScopeShotPath()
{
	return QFileInfo(QDir(QStringLiteral(".")), QStringLiteral("phase-scope-reopened.png")).absoluteFilePath();
}

} // namespace

class MixerMeteringTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		ControlRegistry::setReady(true);
		getGUI()->mainWindow()->show();
		getGUI()->mainWindow()->revealPanel(QStringLiteral("mixer"));
		m_channel = Engine::mixer()->createChannel();
		syncMixer();
		QVERIFY(getGUI()->mixerView()->channelView(m_channel) != nullptr);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! MX-128: the defaults are the inherited ballistics - a 1.25 fall-off per tick, a 1.5 s hold.
	void theDefaultsAreTheInheritedBallistics()
	{
		const ControlResult state = run(QStringLiteral("window.mixer_view"));
		QVERIFY2(state.ok, qPrintable(state.errorMessage));
		QCOMPARE(state.result.value(QStringLiteral("meter_falloff")).toString(), QStringLiteral("fast"));
		QCOMPARE(state.result.value(QStringLiteral("peak_hold")).toString(), QStringLiteral("1.5s"));
		QCOMPARE(mixerviewoptions::meterFallOff(), 1.25f);
		syncMixer();
		QCOMPARE(fader()->peakHoldMs(), 1500);
	}

	//! MX-128: both are view options - set by window.mixer_view, answered, refused by a bad name, kept in ui/mixerview.
	void theBallisticsAreKeptWithTheViewOptions()
	{
		const ControlResult set = run(QStringLiteral("window.mixer_view"),
			{{QStringLiteral("meter_falloff"), QStringLiteral("slow")}, {QStringLiteral("peak_hold"), QStringLiteral("3s")}});
		QVERIFY2(set.ok, qPrintable(set.errorMessage));
		QCOMPARE(set.result.value(QStringLiteral("meter_falloff")).toString(), QStringLiteral("slow"));
		QCOMPARE(set.result.value(QStringLiteral("peak_hold")).toString(), QStringLiteral("3s"));
		QCOMPARE(savedOptions().value(QStringLiteral("meter_falloff")).toString(), QStringLiteral("slow"));
		QCOMPARE(savedOptions().value(QStringLiteral("peak_hold")).toString(), QStringLiteral("3s"));
		const ControlResult refused = run(QStringLiteral("window.mixer_view"), {{QStringLiteral("meter_falloff"), QStringLiteral("glacial")}});
		QVERIFY(!refused.ok);
		QCOMPARE(mixerviewoptions::options().meterFallOff, QStringLiteral("slow"));  // a refused call changes nothing
		syncMixer();
		QCOMPARE(fader()->peakHoldMs(), 3000);
	}

	//! new-p14-191: a saved mixer view with one bad enum keeps its valid fields instead of
	//! discarding them all (options() loads ui/mixerview through merge()); each bad enum
	//! falls back to the base value, an error is still reported, and a live window.mixer_view
	//! call carrying the same bad enum is still refused atomically.
	void aSavedMixerViewWithBadEnumsKeepsItsValidFields()
	{
		const QJsonObject saved{{QStringLiteral("strip_width"), QStringLiteral("wide")},
			{QStringLiteral("filter"), QStringLiteral("bogus")}, {QStringLiteral("show_pan"), false},
			{QStringLiteral("meter_scale"), QStringLiteral("db60")}, {QStringLiteral("meter_falloff"), QStringLiteral("glacial")}};
		mixerviewoptions::Options restored;
		restored.filter = QStringLiteral("used");
		restored.meterFallOff = QStringLiteral("slow");
		QString error;
		QVERIFY(!mixerviewoptions::merge(saved, &restored, &error));
		QVERIFY(!error.isEmpty());
		QCOMPARE(restored.width, QStringLiteral("wide"));
		QCOMPARE(restored.pan, false);
		QCOMPARE(restored.meterScale, QStringLiteral("db60"));
		QCOMPARE(restored.filter, QStringLiteral("used"));  // bad enum keeps the base value
		QCOMPARE(restored.meterFallOff, QStringLiteral("slow"));  // bad enum keeps the base value
		const QString widthBefore = mixerviewoptions::options().width;
		const QString filterBefore = mixerviewoptions::options().filter;
		const QString otherWidth = widthBefore == QLatin1String("narrow") ? QStringLiteral("wide") : QStringLiteral("narrow");
		const ControlResult refused = run(QStringLiteral("window.mixer_view"),
			{{QStringLiteral("strip_width"), otherWidth}, {QStringLiteral("filter"), QStringLiteral("bogus")}});
		QVERIFY(!refused.ok);  // a live command is still refused as a whole
		QCOMPARE(mixerviewoptions::options().width, widthBefore);
		QCOMPARE(mixerviewoptions::options().filter, filterBefore);
	}

	//! MX-128: the strip's meter falls by the chosen factor per tick, in the peak meter and the pre-fader one.
	void theMetersFallByTheChosenFallOff_data()
	{
		QTest::addColumn<QString>("falloff");
		QTest::addColumn<QString>("mode");
		for (const char* mode : {"peak", "pre_fader"})
		{
			for (const char* falloff : {"fast", "medium", "slow"})
			{
				QTest::addRow("%s/%s", mode, falloff) << QString::fromLatin1(falloff) << QString::fromLatin1(mode);
			}
		}
	}

	void theMetersFallByTheChosenFallOff()
	{
		QFETCH(QString, falloff);
		QFETCH(QString, mode);
		QVERIFY(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("meter_falloff"), falloff}, {QStringLiteral("meter_mode"), mode}}).ok);
		const float factor = mixerviewoptions::meterFallOff();
		QVERIFY(factor > 1.f);
		MixerChannel* channel = Engine::mixer()->mixerChannel(m_channel);
		feed(channel, mode, 1.f);
		tick();
		QCOMPARE(fader()->getPeak_L(), 1.f);
		feed(channel, mode, 0.f);
		tick();
		QVERIFY2(qAbs(fader()->getPeak_L() - 1.f / factor) < 1e-4f, qPrintable(QString::number(fader()->getPeak_L())));
		QVERIFY(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("meter_mode"), QStringLiteral("peak")}}).ok);
	}

	//! MX-128: the three fall-offs differ, the slowest slowest.
	void theFallOffsAreOrdered()
	{
		const auto factorOf = [](const char* name) {
			[[maybe_unused]] const bool ok = run(QStringLiteral("window.mixer_view"), {{QStringLiteral("meter_falloff"), QLatin1String(name)}}).ok;
			return mixerviewoptions::meterFallOff();
		};
		const float fast = factorOf("fast");
		const float medium = factorOf("medium");
		const float slow = factorOf("slow");
		QVERIFY(fast > medium);
		QVERIFY(medium > slow);
	}

	//! MX-128: the hold line - held for the chosen time, or (off) following the level down at once.
	void thePeakHoldIsTheChosenTime()
	{
		QVERIFY(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("peak_hold"), QStringLiteral("off")}}).ok);
		syncMixer();
		QCOMPARE(fader()->peakHoldMs(), 0);
		QCOMPARE(heldAfterADrop(), 0.5f);  // no hold: the line is the level
		for (const char* hold : {"1.5s", "3s", "6s"})
		{
			QVERIFY(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("peak_hold"), QLatin1String(hold)}}).ok);
			syncMixer();
			QVERIFY(fader()->peakHoldMs() >= 1500);
			QCOMPARE(heldAfterADrop(), 1.f);  // held
		}
	}

	//! MX-021: an older configuration has no followchannel key, which reads as off.
	void followSelectionDefaultsOff()
	{
		QCOMPARE(ConfigManager::inst()->value(QStringLiteral("ui"), QStringLiteral("followchannel")), QString());
		QVERIFY(!mixerviewoptions::followSelection());
		QCOMPARE(run(QStringLiteral("window.mixer_view")).result.value(QStringLiteral("follow_selection")).toBool(), false);
	}

	//! MX-021: the Selected filter follows the focused arranger track (or clip owner) when the preference is on;
	//! the manual set is kept while it follows and returns unchanged when it is turned off. Nothing here calls the
	//! view's sync between a selection and what is asserted about the strips: the selection's own queued refresh
	//! has to re-lay them (see deliverQueuedRefresh).
	void theSelectedFilterFollowsTheArrangerSelection()
	{
		m_other = Engine::mixer()->createChannel();
		const int secondChannel = Engine::mixer()->createChannel();
		Track* first = Track::create(Track::Type::Instrument, Engine::getSong());
		Track* second = Track::create(Track::Type::Instrument, Engine::getSong());
		first->mixerChannelModel()->setValue(m_channel);
		second->mixerChannelModel()->setValue(secondChannel);
		buildTrackViews();
		syncMixer();
		// A manual pick, then following: the pick is kept but not shown while a track is focused.
		QVERIFY(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("selected_channels"), QJsonArray{ch(m_other)}},
			{QStringLiteral("filter"), QStringLiteral("selected")}, {QStringLiteral("follow_selection"), false}}).ok);
		syncMixer();
		MixerView* view = getGUI()->mixerView();
		QVERIFY(view->channelView(m_other)->isVisibleTo(view));
		QVERIFY(!view->channelView(m_channel)->isVisibleTo(view));
		const ControlResult on = run(QStringLiteral("window.mixer_view"), {{QStringLiteral("follow_selection"), true}});
		QVERIFY2(on.ok, qPrintable(on.errorMessage));
		QCOMPARE(on.result.value(QStringLiteral("follow_selection")).toBool(), true);
		QCOMPARE(ConfigManager::inst()->value(QStringLiteral("ui"), QStringLiteral("followchannel")), QStringLiteral("1"));
		QVERIFY(mixerviewoptions::followSelection());
		deliverQueuedRefresh();  // the command's own refresh is not the one under test
		ShellSelection::instance()->setTrack(first);
		QVERIFY(!view->channelView(m_channel)->isVisibleTo(view));  // queued: nothing has moved yet
		deliverQueuedRefresh();
		QVERIFY(view->channelView(0)->isVisibleTo(view));  // the master always shows
		QVERIFY(view->channelView(m_channel)->isVisibleTo(view));
		QVERIFY(!view->channelView(m_other)->isVisibleTo(view));
		QCOMPARE(run(QStringLiteral("window.mixer_view")).result.value(QStringLiteral("visible_channels")).toArray(),
			(QJsonArray{ch(0), ch(m_channel)}));
		// A clip on another track focuses its owner's channel.
		Clip* clip = second->createClip(TimePos(0));
		ShellSelection::instance()->setClip(clip);
		QVERIFY(!view->channelView(secondChannel)->isVisibleTo(view));
		deliverQueuedRefresh();
		QVERIFY(view->channelView(secondChannel)->isVisibleTo(view));
		QVERIFY(!view->channelView(m_channel)->isVisibleTo(view));
		// Off: the manual set is still there, and arranger selection no longer moves the filter.
		QVERIFY(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("follow_selection"), false}}).ok);
		ShellSelection::instance()->setTrack(first);
		deliverQueuedRefresh();
		QVERIFY(view->channelView(m_other)->isVisibleTo(view));
		QVERIFY(!view->channelView(m_channel)->isVisibleTo(view));
		QVERIFY(!view->channelView(secondChannel)->isVisibleTo(view));
		QCOMPARE(run(QStringLiteral("window.mixer_view")).result.value(QStringLiteral("selected_channels")).toArray(),
			(QJsonArray{ch(m_other)}));
		// The mode bar's toggle is the same preference, through the same command.
		QPushButton* follow = view->modeBar()->followButton();
		QVERIFY(follow != nullptr);
		QCOMPARE(follow->property("controlCommand").toString(), QStringLiteral("window.mixer_view"));
		follow->click();
		QVERIFY(mixerviewoptions::followSelection());
		QCOMPARE(ConfigManager::inst()->value(QStringLiteral("ui"), QStringLiteral("followchannel")), QStringLiteral("1"));
		follow->click();
		QVERIFY(!mixerviewoptions::followSelection());
		QCOMPARE(ConfigManager::inst()->value(QStringLiteral("ui"), QStringLiteral("followchannel")), QStringLiteral("0"));
		ShellSelection::instance()->setTrack(nullptr);
		QVERIFY(removeTrack(first));
		QVERIFY(removeTrack(second));
		restoreViewDefaults();
	}

	//! MX-021: while following, nothing to follow shows the master alone (the manual set stays out of it); of
	//! selections made before the refresh runs the last one wins; a selected track or clip that is removed leaves
	//! no stale strip, and the manual set comes back when following is turned off.
	void theFollowedFilterSurvivesEmptyAndStaleSelections()
	{
		const int manual = Engine::mixer()->createChannel();  // the channel picked by hand
		const int firstChannel = Engine::mixer()->createChannel();
		const int secondChannel = Engine::mixer()->createChannel();
		Track* first = Track::create(Track::Type::Instrument, Engine::getSong());
		Track* second = Track::create(Track::Type::Instrument, Engine::getSong());
		Track* unmapped = Track::create(Track::Type::Instrument, Engine::getSong());
		Track* automation = Track::create(Track::Type::Automation, Engine::getSong());
		first->mixerChannelModel()->setValue(firstChannel);
		second->mixerChannelModel()->setValue(secondChannel);
		unmapped->mixerChannelModel()->setValue(0);
		buildTrackViews();
		ShellSelection* selection = ShellSelection::instance();
		selection->setTrack(first);
		QVERIFY(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("selected_channels"), QJsonArray{ch(manual)}},
			{QStringLiteral("filter"), QStringLiteral("selected")}, {QStringLiteral("follow_selection"), true}}).ok);
		syncMixer();
		MixerView* view = getGUI()->mixerView();
		const auto shown = [view](int index) { return view->channelView(index)->isVisibleTo(view); };
		QVERIFY(shown(firstChannel));
		deliverQueuedRefresh();
		const auto masterOnly = [&] { return shown(0) && !shown(manual) && !shown(firstChannel) && !shown(secondChannel); };

		selection->setTrack(nullptr);  // no selection
		deliverQueuedRefresh();
		QVERIFY(masterOnly());
		selection->setTrack(first);
		deliverQueuedRefresh();
		QVERIFY(shown(firstChannel));
		selection->setTrack(unmapped);  // plays straight into the master
		deliverQueuedRefresh();
		QVERIFY(masterOnly());
		selection->setTrack(first);
		deliverQueuedRefresh();
		QVERIFY(shown(firstChannel));
		selection->setTrack(automation);  // has no mixer channel at all
		QVERIFY(automation->mixerChannelModel() == nullptr);
		deliverQueuedRefresh();
		QVERIFY(masterOnly());

		selection->setTrack(first);  // rapid selections: only the last one counts
		selection->setTrack(unmapped);
		selection->setClip(second->createClip(TimePos(0)));
		deliverQueuedRefresh();
		QVERIFY(shown(secondChannel));
		QVERIFY(!shown(firstChannel));

		QVERIFY(removeTrack(second));  // the focused clip's owner goes: its pointers read as nothing selected
		QVERIFY(selection->track() == nullptr);
		QVERIFY(selection->clip() == nullptr);
		syncMixer();  // a removal is not a selection change: the view's periodic sync is what re-lays it
		QVERIFY(masterOnly());

		selection->setTrack(first);  // removed with its refresh still queued
		QVERIFY(removeTrack(first));
		deliverQueuedRefresh();
		QVERIFY(masterOnly());

		QVERIFY(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("follow_selection"), false}}).ok);
		deliverQueuedRefresh();
		QVERIFY(shown(manual));
		QVERIFY(removeTrack(unmapped));
		QVERIFY(removeTrack(automation));
		restoreViewDefaults();
	}

	//! MX-005: the Selected filter shows the master and the channels picked for it, nothing else.
	void theSelectedFilterShowsOnlyThePickedChannels()
	{
		m_other = Engine::mixer()->createChannel();
		syncMixer();
		const ControlResult set = run(QStringLiteral("window.mixer_view"),
			{{QStringLiteral("selected_channels"), QJsonArray{ch(m_channel)}}, {QStringLiteral("filter"), QStringLiteral("selected")}});
		QVERIFY2(set.ok, qPrintable(set.errorMessage));
		QCOMPARE(set.result.value(QStringLiteral("filter")).toString(), QStringLiteral("selected"));
		QCOMPARE(set.result.value(QStringLiteral("selected_channels")).toArray(), (QJsonArray{ch(m_channel)}));
		syncMixer();
		MixerView* view = getGUI()->mixerView();
		QVERIFY(view->channelView(0)->isVisibleTo(view));
		QVERIFY(view->channelView(m_channel)->isVisibleTo(view));
		QVERIFY(!view->channelView(m_other)->isVisibleTo(view));
		QVERIFY(mixerviewoptions::isSelected(m_channel));
		QVERIFY(!mixerviewoptions::isSelected(m_other));
	}

	//! MX-005: a channel that does not exist, or the master, is refused, typed, and the selection stays as it was.
	void anUnknownChannelIsRefused()
	{
		const ControlResult refused = run(QStringLiteral("window.mixer_view"), {{QStringLiteral("selected_channels"), QJsonArray{QStringLiteral("ch-9999")}}});
		QVERIFY(!refused.ok);
		QCOMPARE(refused.errorKind, ControlErrorKind::NotFound);  // the channel vocabulary's typed answer
		// The master always shows: it is never part of the selection.
		QCOMPARE(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("selected_channels"), QJsonArray{ch(0)}}}).errorKind,
			ControlErrorKind::InvalidArgs);
		QCOMPARE(selection(), (QJsonArray{ch(m_channel)}));
	}

	//! MX-005: the mode bar lists the filter and picks its channels through the command.
	void theModeBarOffersTheSelectedFilter()
	{
		QComboBox* filter = getGUI()->mixerView()->modeBar()->filterBox();
		const int row = filter->findData(QStringLiteral("selected"));
		QVERIFY(row >= 0);
		QCOMPARE(filter->itemText(row), QStringLiteral("Selected"));
		auto* pick = getGUI()->mixerView()->modeBar()->findChild<QPushButton*>(QStringLiteral("mixerModePickSelected"));
		QVERIFY(pick != nullptr);
		QCOMPARE(pick->property("controlCommand").toString(), QStringLiteral("window.mixer_view"));
		QVERIFY(!pick->accessibleName().isEmpty());
	}

	//! MX-005: Ctrl+click on a strip adds its channel to the selection and takes it out again; a plain click does not.
	void ctrlClickTogglesAStrip()
	{
		QVERIFY(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("filter"), QStringLiteral("all")}}).ok);
		syncMixer();
		MixerChannelView* other = getGUI()->mixerView()->channelView(m_other);
		QTest::mouseClick(other, Qt::LeftButton, Qt::NoModifier, QPoint(4, 4));
		QCOMPARE(selection().size(), 1);
		QTest::mouseClick(other, Qt::LeftButton, Qt::ControlModifier, QPoint(4, 4));
		QCOMPARE(selection(), (QJsonArray{ch(m_channel), ch(m_other)}));
		QTest::mouseClick(other, Qt::LeftButton, Qt::ControlModifier, QPoint(4, 4));
		QCOMPARE(selection(), (QJsonArray{ch(m_channel)}));
	}

	//! MX-005: the selection follows a channel, not a position - another channel's removal keeps it.
	void theSelectionFollowsTheChannel()
	{
		const int before = Engine::mixer()->createChannel();
		Engine::mixer()->moveChannelLeft(before);  // now sits in front of m_other
		syncMixer();
		QVERIFY(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("selected_channels"), QJsonArray{ch(m_other)}}}).ok);
		const QString id = ch(m_other);
		Engine::mixer()->deleteChannel(before);
		syncMixer();
		QCOMPARE(selection(), (QJsonArray{id}));
	}

	//! MX-134: the input meter takes each reading, falls by the mixer's fall-off and holds its peak line.
	void theInputMeterFollowsTheInput()
	{
		QVERIFY(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("meter_falloff"), QStringLiteral("medium")},
			{QStringLiteral("peak_hold"), QStringLiteral("6s")}}).ok);
		InputLevelMeter meter(nullptr);
		QCOMPARE(meter.accessibleName(), QStringLiteral("Input level"));
		meter.tick(0.5f, 0.25f);
		QCOMPARE(meter.level(0), 0.5f);
		QCOMPARE(meter.level(1), 0.25f);
		meter.tick(0.f, 0.f);
		QVERIFY2(qAbs(meter.level(0) - 0.5f / mixerviewoptions::meterFallOff()) < 1e-5f, qPrintable(QString::number(meter.level(0))));
		QCOMPARE(meter.held(0), 0.5f);  // a 6 s hold
		QVERIFY2(meter.accessibleDescription().contains(QStringLiteral("dB")), qPrintable(meter.accessibleDescription()));
		QVERIFY(!meter.clipped());
		meter.tick(1.f, 0.f);
		QVERIFY(meter.clipped());
		QVERIFY(meter.accessibleDescription().contains(QStringLiteral("clipped")));
		QTest::mouseClick(&meter, Qt::LeftButton);  // a click clears the clip light
		QVERIFY(!meter.clipped());
		QVERIFY(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("peak_hold"), QStringLiteral("off")}}).ok);
		meter.tick(0.f, 0.f);
		QCOMPARE(meter.held(0), meter.level(0));  // no hold: the line is the level
		QVERIFY(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("meter_falloff"), QStringLiteral("fast")},
			{QStringLiteral("peak_hold"), QStringLiteral("1.5s")}}).ok);
	}

	//! cluster new-p16-82: an infinite capture sample is not a meter level. The reading the poll gets is finite,
	//!  so the input meter falls back to silence; before, every silent tick computed infinity / fall-off, which
	//!  is still infinity, and the bar sat at full scale with an infinite dB reading for good.
	void anInfiniteInputFallsBackToSilence()
	{
		QVERIFY(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("meter_falloff"), QStringLiteral("fast")},
			{QStringLiteral("peak_hold"), QStringLiteral("1.5s")}}).ok);
		const auto infinity = std::numeric_limits<float>::infinity();
		std::array<SampleFrame, 256> frames{};
		for (auto& frame : frames) { frame = SampleFrame(infinity, -infinity); }
		inputmeter::measure(frames.data(), static_cast<f_cnt_t>(frames.size()));
		float left = -1.f;
		float right = -1.f;
		inputmeter::live(&left, &right);  // exactly what InputLevelMeter::poll() hands its tick
		QVERIFY(std::isfinite(left));
		QVERIFY(std::isfinite(right));
		InputLevelMeter meter(nullptr);
		meter.tick(left, right);
		QVERIFY2(std::isfinite(meter.level(0)), qPrintable(QString::number(meter.level(0))));
		QVERIFY2(std::isfinite(meter.level(1)), qPrintable(QString::number(meter.level(1))));
		QVERIFY(meter.level(0) < 1.f);  // full scale is where the bug left it, for good
		QVERIFY(meter.level(1) < 1.f);
		meter.tick(0.f, 0.f);  // the input is silent again
		QVERIFY(meter.level(0) < 1.f);  // and the bar falls back instead of staying at full scale
		QVERIFY(meter.level(1) < 1.f);
	}

	//! MX-134: Large Meters shows the input beside the master.
	void largeMetersShowTheInput()
	{
		QMenu menu;
		addMixerWindows(&menu);
		QAction* open = nullptr;
		for (QAction* action : menu.actions())
		{
			if (action->text() == QStringLiteral("Large Meters...")) { open = action; }
		}
		QVERIFY(open != nullptr);
		open->trigger();
		QDialog* meters = nullptr;
		for (QWidget* widget : QApplication::topLevelWidgets())
		{
			auto* dialog = qobject_cast<QDialog*>(widget);
			if (dialog != nullptr && dialog->windowTitle() == QStringLiteral("Large Meters") && dialog->isVisible()) { meters = dialog; }
		}
		QVERIFY(meters != nullptr);
		QVERIFY(meters->findChild<InputLevelMeter*>() != nullptr);
		meters->close();
	}

	//! Q050-100: Speak Meter reports the focused channel's post-fader peak and the
	//! master's LUFS-S, and does not arm the tap. The action and its Ctrl+Shift+M
	//! shortcut dispatch the same registered command.
	void speakMeterReportsTheFocusedChannelAndMasterLufs()
	{
		MasterLoudnessTap* tap = Engine::audioEngine()->masterLoudness();
		QVERIFY(tap != nullptr);
		AudioDevice* device = Engine::audioEngine()->audioDev();
		QVERIFY(device != nullptr);
		// The tap's contract (MasterLoudnessTap.h): the audio thread is its only writer, and
		// setEnabled waits a bounded 250 ms for it to go quiet. Feeding the tap from this
		// thread while the device runs races the audio thread's own feeds on the meter's
		// plain state (and the arming could time out unnoticed), which is how the
		// short-term reading intermittently stayed at -inf under load. Stop the device
		// first - stopProcessing waits out open callbacks - so this thread is the tap's
		// only writer, and check that the arming took. The guard restarts the device on
		// every exit path, including a QVERIFY return.
		device->stopProcessing();
		const auto restartDevice = qScopeGuard([device] { device->startProcessing(); });
		QVERIFY(tap->setEnabled(true));
		const sample_rate_t rate = tap->sampleRate();
		std::vector<SampleFrame> signal(static_cast<std::size_t>(rate * 3) + 4096);
		for (std::size_t i = 0; i < signal.size(); ++i)
		{
			const auto value = static_cast<sample_t>(0.1 * std::sin(2.0 * M_PI * 1000.0 * static_cast<double>(i) / rate));
			signal[i] = SampleFrame(value, value);
		}
		for (std::size_t at = 0; at < signal.size(); at += 512)
		{
			tap->feed(signal.data() + at, static_cast<f_cnt_t>(std::min<std::size_t>(512, signal.size() - at)));
		}
		const double expectedLufs = tap->snapshot().shortTermLufs;
		QVERIFY(std::isfinite(expectedLufs));
		MixerChannel* channel = Engine::mixer()->mixerChannel(m_channel);
		QVERIFY(channel != nullptr);
		// A real controlled signal through mixer processing, so the published post-fader peak is the mixer's own.
		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
		std::vector<SampleFrame> input(fpp, SampleFrame(0.5f, 0.25f));
		std::vector<SampleFrame> masterOut(fpp);
		SampleFrame* busData[1] = {input.data()};
		for (int period = 0; period < 2; ++period)
		{
			Engine::mixer()->mixToChannel(AudioBus{busData, 1, fpp}, static_cast<mix_ch_t>(m_channel));
			Engine::mixer()->prepareMasterMix();
			zeroSampleFrames(masterOut.data(), fpp);
			Engine::mixer()->masterMix(masterOut.data());
			AutomatableModel::incrementPeriodCounter();
		}
		getGUI()->mixerView()->setCurrentMixerChannel(m_channel);

		QVERIFY(run(QStringLiteral("view.announcements"), {{QStringLiteral("level"), QStringLiteral("all")}}).ok);
		const ControlResult spoken = run(QStringLiteral("meter.speak"), {{QStringLiteral("channel"), ch(m_channel)}});
		QVERIFY2(spoken.ok, qPrintable(spoken.errorMessage));
		QVERIFY(std::fabs(spoken.result.value(QStringLiteral("peak_db")).toDouble() - (-6.0206)) < 0.01);
		QVERIFY(spoken.result.value(QStringLiteral("master_lufs_available")).toBool());
		QVERIFY(std::fabs(spoken.result.value(QStringLiteral("master_lufs")).toDouble() - expectedLufs) < 0.001);
		QVERIFY(spoken.result.value(QStringLiteral("spoken")).toString().contains(QStringLiteral("Master short-term loudness")));
		QCOMPARE(a11y::lastAnnouncement(), spoken.result.value(QStringLiteral("spoken")).toString());
		QVERIFY(tap->enabled());  // a report never arms or resets the tap

		// The disarmed case says why, and reports null rather than a plausible zero.
		tap->setEnabled(false);
		const ControlResult unavailable = run(QStringLiteral("meter.speak"), {{QStringLiteral("channel"), ch(m_channel)}});
		QVERIFY(unavailable.ok);
		QVERIFY(!unavailable.result.value(QStringLiteral("master_lufs_available")).toBool());
		QVERIFY(unavailable.result.value(QStringLiteral("master_lufs")).isNull());
		QVERIFY(unavailable.result.value(QStringLiteral("spoken")).toString().contains(QStringLiteral("not armed")));

		// The strip's action and the shortcut both go through the real GUI control.
		QAction* action = getGUI()->mixerView()->speakMeterAction();
		QVERIFY(action != nullptr);
		QCOMPARE(action->shortcut(), QKeySequence(QStringLiteral("Ctrl+Shift+M")));
		QCOMPARE(action->property("controlCommand").toString(), QStringLiteral("meter.speak"));
		getGUI()->mainWindow()->revealPanel(QStringLiteral("mixer"));
		getGUI()->mainWindow()->show();
		QApplication::setActiveWindow(getGUI()->mainWindow());
		getGUI()->mixerView()->channelView(m_channel)->setFocus();
		QTest::qWait(50);
		QSignalSpy triggered(action, &QAction::triggered);
		QTest::keySequence(getGUI()->mixerView()->channelView(m_channel), action->shortcut());
		QTRY_COMPARE(triggered.count(), 1);
		action->trigger();
		QTRY_COMPARE(triggered.count(), 2);
		tap->setEnabled(false);  // the guard above restarts the device
	}

	//! Q050-100: one announcement per rising crossing for input and master; staying
	//! above says nothing, falling below re-arms, and view.announcements gates it.
	void peakWatchAnnouncesOncePerCrossingAndHonoursTheLevel()
	{
		QVERIFY(run(QStringLiteral("view.announcements"), {{QStringLiteral("level"), QStringLiteral("all")}}).ok);
		QVERIFY(run(QStringLiteral("meter.set_peak_watch"), {{QStringLiteral("enabled"), true},
			{QStringLiteral("threshold_dbfs"), -6}}).ok);
		meterspeech::reset();
		a11y::announceStatus(getGUI()->mainWindow(), QStringLiteral("peak watch marker zero"));
		a11y::announceStatus(getGUI()->mainWindow(), QStringLiteral("peak watch marker one"));
		const QString marker = a11y::lastAnnouncement();
		meterspeech::observe(0.25f, 0.0f);  // below -12 dBFS
		QCOMPARE(a11y::lastAnnouncement(), marker);
		meterspeech::observe(0.6f, 0.0f);  // input rises through -6
		QVERIFY2(a11y::lastAnnouncement().startsWith(QStringLiteral("Input peak")), qPrintable(a11y::lastAnnouncement()));
		const QString firstCrossing = a11y::lastAnnouncement();
		meterspeech::observe(0.7f, 0.0f);  // still above: no second word
		QCOMPARE(a11y::lastAnnouncement(), firstCrossing);
		meterspeech::observe(0.0f, 0.0f);  // falls below: re-arms
		meterspeech::observe(0.0f, 0.6f);  // master rises
		QVERIFY2(a11y::lastAnnouncement().startsWith(QStringLiteral("Master peak")), qPrintable(a11y::lastAnnouncement()));
		const QString masterCrossing = a11y::lastAnnouncement();
		meterspeech::observe(0.0f, 0.7f);
		QCOMPARE(a11y::lastAnnouncement(), masterCrossing);

		// The strip menu sets the same preference through meter.set_peak_watch.
		QMenu watch;
		getGUI()->mixerView()->populatePeakWatchMenu(&watch);
		QAction* minus12 = watch.findChild<QAction*>(QStringLiteral("peakWatchMinus12"));
		QVERIFY(minus12 != nullptr);
		minus12->trigger();
		QVERIFY(control::meterPeakWatchEnabled());
		QCOMPARE(control::meterPeakWatchThresholdDbfs(), -12.0);
		QAction* off = watch.findChild<QAction*>(QStringLiteral("peakWatchOff"));
		QVERIFY(off != nullptr);
		off->trigger();
		QVERIFY(!control::meterPeakWatchEnabled());

		// Put the watch back for the level checks below.
		QVERIFY(run(QStringLiteral("meter.set_peak_watch"), {{QStringLiteral("enabled"), true},
			{QStringLiteral("threshold_dbfs"), -6}}).ok);

		// errors: an ordinary peak crossing is suppressed; off: nothing is spoken.
		QVERIFY(run(QStringLiteral("view.announcements"), {{QStringLiteral("level"), QStringLiteral("errors")}}).ok);
		meterspeech::reset();
		a11y::announceStatus(getGUI()->mainWindow(), QStringLiteral("peak watch marker two"));
		const QString errorsMarker = a11y::lastAnnouncement();
		meterspeech::observe(0.8f, 0.8f);
		QCOMPARE(a11y::lastAnnouncement(), errorsMarker);
		QVERIFY(!meterspeech::lastMessage().isEmpty());  // the crossing was evaluated, just not spoken
		QVERIFY(run(QStringLiteral("view.announcements"), {{QStringLiteral("level"), QStringLiteral("off")}}).ok);
		meterspeech::reset();
		a11y::announceStatus(getGUI()->mainWindow(), QStringLiteral("peak watch marker three"));
		const QString offMarker = a11y::lastAnnouncement();
		meterspeech::observe(0.9f, 0.9f);
		QCOMPARE(a11y::lastAnnouncement(), offMarker);

		// Threshold changes are one undo step and restore both values.
		QVERIFY(run(QStringLiteral("view.announcements"), {{QStringLiteral("level"), QStringLiteral("all")}}).ok);
		const ControlResult set = run(QStringLiteral("meter.set_peak_watch"), {{QStringLiteral("enabled"), true},
			{QStringLiteral("threshold_dbfs"), -3}});
		QVERIFY2(set.ok, qPrintable(set.errorMessage));
		QCOMPARE(set.result.value(QStringLiteral("threshold_dbfs")).toDouble(), -3.0);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		const ControlResult afterUndo = run(QStringLiteral("meter.set_peak_watch"));
		QVERIFY(afterUndo.ok);
		QCOMPARE(afterUndo.result.value(QStringLiteral("threshold_dbfs")).toDouble(), -6.0);  // the value before the set
		QVERIFY(run(QStringLiteral("meter.set_peak_watch"), {{QStringLiteral("enabled"), false},
			{QStringLiteral("threshold_dbfs"), -6}}).ok);
	}

	//! Q050-100: the REAL master tap drives the watch, not only the observe() seam: a loud period
	//! crosses, a quiet one lets the latch fall, and a later loud period crosses again. This is the
	//! property that a held-maximum sample peak would fail.
	void theRealMasterTapReArmsTheWatch()
	{
		MasterLoudnessTap* tap = Engine::audioEngine()->masterLoudness();
		QVERIFY(tap != nullptr);
		AudioDevice* device = Engine::audioEngine()->audioDev();
		QVERIFY(device != nullptr);
		device->stopProcessing();
		QVERIFY(run(QStringLiteral("view.announcements"), {{QStringLiteral("level"), QStringLiteral("all")}}).ok);
		QVERIFY(run(QStringLiteral("meter.set_peak_watch"), {{QStringLiteral("enabled"), true},
			{QStringLiteral("threshold_dbfs"), -6}}).ok);
		QVERIFY(tap->setEnabled(false));  // device stopped above: the tap is already quiet
		QVERIFY(tap->reset());
		float left = 0.f;
		float right = 0.f;
		inputmeter::watch(&left, &right);  // drain any input peak from the engine
		meterspeech::reset();
		const auto feed = [tap](float peak) {
			std::vector<SampleFrame> block(512);
			for (std::size_t i = 0; i < block.size(); ++i)
			{
				const auto value = static_cast<sample_t>(i % 2 == 0 ? peak : -peak);
				block[i] = SampleFrame(value, value);
			}
			tap->feed(block.data(), static_cast<f_cnt_t>(block.size()));
			meterspeech::poll();
		};
		feed(0.6f);
		QVERIFY2(a11y::lastAnnouncement().startsWith(QStringLiteral("Master peak")), qPrintable(a11y::lastAnnouncement()));
		const QString first = a11y::lastAnnouncement();
		feed(0.0f);  // below: re-arms, says nothing
		QCOMPARE(a11y::lastAnnouncement(), first);
		const int spokenBefore = a11y::announcementCount();
		feed(0.6f);  // the SAME peak, well inside the repeat window: a new crossing is still spoken
		QCOMPARE(a11y::lastAnnouncement(), first);
		QCOMPARE(a11y::announcementCount(), spokenBefore + 1);
		feed(0.6f);  // still above: no further word
		QCOMPARE(a11y::announcementCount(), spokenBefore + 1);
		QVERIFY(run(QStringLiteral("meter.set_peak_watch"), {{QStringLiteral("enabled"), false},
			{QStringLiteral("threshold_dbfs"), -6}}).ok);
		device->startProcessing();
	}

	//! The loudness meter is single-writer: a feed that arrives while another feed is inside
	//! the tap must be refused before it touches the meter, or the two writers interleave on
	//! the meter's plain state and the short-term window can stay at -inf (the original
	//! flake). The feed seam holds the first writer inside the tap on a latch while this
	//! thread feeds a second block, so the interleaving is exact, not timed.
	void aSecondConcurrentFeedIsDroppedBeforeItTouchesTheMeter()
	{
		MasterLoudnessTap* tap = Engine::audioEngine()->masterLoudness();
		QVERIFY(tap != nullptr);
		AudioDevice* device = Engine::audioEngine()->audioDev();
		QVERIFY(device != nullptr);
		device->stopProcessing();
		const auto restartDevice = qScopeGuard([device] { device->startProcessing(); });
		QVERIFY(tap->setEnabled(true));

		const std::vector<SampleFrame> block(512, SampleFrame(0.1f, 0.1f));
		s_feedEntered.store(false, std::memory_order_relaxed);
		s_feedReleased.store(false, std::memory_order_relaxed);
		setMasterLoudnessTapFeedHookForTesting(&holdTheFirstFeedInsideTheTap);
		std::thread feeder([tap, &block] { tap->feed(block.data(), static_cast<f_cnt_t>(block.size())); });
		while (!s_feedEntered.load(std::memory_order_acquire)) { std::this_thread::yield(); }
		tap->feed(block.data(), static_cast<f_cnt_t>(block.size()));  // the second writer, refused
		s_feedReleased.store(true, std::memory_order_release);
		feeder.join();
		setMasterLoudnessTapFeedHookForTesting(nullptr);

		QCOMPARE(tap->snapshot().framesFed, std::uint64_t{512});  // only the first block was measured
		feedTheShortTermWindow(tap);
		QVERIFY2(std::isfinite(tap->snapshot().shortTermLufs), "the meter was harmed by the refused feed");
		QVERIFY(tap->setEnabled(false));
	}

	//! Q050-100: the policy's repeat window drops a re-sent status but not an explicit event.
	void aRepeatCanBeAllowedPastTheDebounce()
	{
		QVERIFY(run(QStringLiteral("view.announcements"), {{QStringLiteral("level"), QStringLiteral("all")}}).ok);
		const QString text = QStringLiteral("repeat policy marker");
		const int before = a11y::announcementCount();
		QVERIFY(a11y::shouldAnnounce(text, a11y::Politeness::Polite));
		QVERIFY(!a11y::shouldAnnounce(text, a11y::Politeness::Polite));
		QVERIFY(a11y::shouldAnnounce(text, a11y::Politeness::Polite, a11y::Repeat::Allow));
		QCOMPARE(a11y::announcementCount(), before + 2);
	}

	//! Q050-100/Q050-320: on Qt before 6.8 the alert is raised on a source whose accessible name is the message,
	//! so the screen reader reads the text; a source that already shows the message is used as it is.
	void theAlertSourceCarriesTheMessage()
	{
		getGUI()->mainWindow()->show();
		QApplication::setActiveWindow(getGUI()->mainWindow());
		const QString message = QStringLiteral("Input peak -3.0 dBFS crossed the -6.0 dBFS threshold.");
		QObject* source = a11y::announcementSource(QCoreApplication::instance(), message);
		QVERIFY(source != nullptr);
		QVERIFY(source != QCoreApplication::instance());
		QAccessibleInterface* iface = QAccessible::queryAccessibleInterface(source);
		QVERIFY(iface != nullptr);
		QCOMPARE(iface->text(QAccessible::Name), message);
		// The next message re-names the same region.
		const QString next = QStringLiteral("Master peak -2.0 dBFS crossed the -6.0 dBFS threshold.");
		QCOMPARE(a11y::announcementSource(QCoreApplication::instance(), next), source);
		QCOMPARE(QAccessible::queryAccessibleInterface(source)->text(QAccessible::Name), next);
		// A label that already shows the message is its own source.
		QLabel shown(next);
		QCOMPARE(a11y::announcementSource(&shown, next), static_cast<QObject*>(&shown));
	}

	//! Q050-100: the Speak Meter shortcut speaks the strip that has keyboard focus, even when a different
	//! strip is the selected one (focus moves by keyboard, only a mouse press selects).
	void theShortcutSpeaksTheFocusedStrip()
	{
		QVERIFY(run(QStringLiteral("view.announcements"), {{QStringLiteral("level"), QStringLiteral("all")}}).ok);
		QVERIFY(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("filter"), QStringLiteral("all")}}).ok);
		syncMixer();
		MixerView* view = getGUI()->mixerView();
		getGUI()->mainWindow()->revealPanel(QStringLiteral("mixer"));
		getGUI()->mainWindow()->show();
		QApplication::setActiveWindow(getGUI()->mainWindow());
		view->setCurrentMixerChannel(m_channel);
		MixerChannelView* focused = view->channelView(m_other);
		focused->setFocus();
		QTest::qWait(50);
		QCOMPARE(view->currentMixerChannel(), view->channelView(m_channel));
		QCOMPARE(view->focusedChannelView(), focused);
		a11y::announceStatus(getGUI()->mainWindow(), QStringLiteral("focused strip marker"));
		QTest::keySequence(focused, view->speakMeterAction()->shortcut());
		const QString expected = QStringLiteral("Channel %1 peak").arg(Engine::mixer()->mixerChannel(m_other)->m_name);
		QTRY_VERIFY2(a11y::lastAnnouncement().startsWith(expected), qPrintable(a11y::lastAnnouncement()));
	}

	//! gui-1201: the meter sentence is spoken only when an assistive technology is listening, so Speak Meter
	//! shows the same words beside the mixer - the peak and the master's LUFS-S, or why it is unavailable -
	//! and says them once, not twice (the notice repeats the command's own sentence).
	void theMeterSentenceIsShownBesideTheMixer()
	{
		QVERIFY(run(QStringLiteral("view.announcements"), {{QStringLiteral("level"), QStringLiteral("all")}}).ok);
		QVERIFY(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("filter"), QStringLiteral("all")}}).ok);
		syncMixer();
		MixerView* view = getGUI()->mixerView();
		getGUI()->mainWindow()->revealPanel(QStringLiteral("mixer"));
		getGUI()->mainWindow()->show();
		view->setCurrentMixerChannel(view->channelView(m_channel));
		const MixerChannelView* strip = view->focusedChannelView();
		QVERIFY(strip != nullptr);
		MixerChannel* channel = Engine::mixer()->mixerChannel(strip->channelIndex());
		QVERIFY(channel != nullptr);
		MasterLoudnessTap* tap = Engine::audioEngine()->masterLoudness();
		QVERIFY(tap != nullptr);
		AudioDevice* device = Engine::audioEngine()->audioDev();
		QVERIFY(device != nullptr);
		// As in speakMeterReportsTheFocusedChannelAndMasterLufs: feed the tap only with
		// the device stopped, so this thread is its only writer and the arming cannot
		// time out unnoticed; the guard restarts the device on every exit path.
		device->stopProcessing();
		const auto restartDevice = qScopeGuard([device] { device->startProcessing(); });
		QVERIFY(tap->setEnabled(true));
		feedTheShortTermWindow(tap);
		QVERIFY(std::isfinite(tap->snapshot().shortTermLufs));

		// The tap's window is ready: the notice carries the peak and the LUFS value, as the speech does.
		const int announcedBefore = a11y::announcementCount();
		const QString shown = speakMeterAndReadNotice();
		QVERIFY2(!shown.isEmpty(), "Speak Meter left nothing beside the mixer");
		QVERIFY2(shown.startsWith(QStringLiteral("Channel %1 peak").arg(channel->m_name)), qPrintable(shown));
		QVERIFY2(shown.contains(QStringLiteral("dBFS")), qPrintable(shown));
		QVERIFY2(shown.contains(QStringLiteral("Master short-term loudness")), qPrintable(shown));
		QVERIFY2(shown.contains(QStringLiteral("LUFS")), qPrintable(shown));
		// One announcement per press: the notice's own repeat of the sentence is dropped.
		QCOMPARE(a11y::announcementCount(), announcedBefore + 1);
		QCOMPARE(a11y::lastAnnouncement(), shown);

		// Disarmed: the notice reports the loudness unavailable instead of a plausible zero.
		tap->setEnabled(false);
		const QString unavailable = speakMeterAndReadNotice();
		QVERIFY2(!unavailable.isEmpty(), "Speak Meter left nothing beside the mixer when the tap was disarmed");
		QVERIFY2(unavailable.contains(QStringLiteral("unavailable")), qPrintable(unavailable));
		QVERIFY2(!unavailable.contains(QStringLiteral("0.0 LUFS")), qPrintable(unavailable));
		QCOMPARE(a11y::lastAnnouncement(), unavailable);
	}

	//! Q050-100: the live input handoff. Audio-thread measure() -> the poller's read of the watch pair ->
	//! one announcement per rising crossing; held above says nothing; a quiet period re-arms.
	void theLiveInputPeakReachesThePollerAndReArms()
	{
		AudioDevice* device = Engine::audioEngine()->audioDev();
		QVERIFY(device != nullptr);
		device->stopProcessing();
		QVERIFY(run(QStringLiteral("view.announcements"), {{QStringLiteral("level"), QStringLiteral("all")}}).ok);
		QVERIFY(run(QStringLiteral("meter.set_peak_watch"), {{QStringLiteral("enabled"), true},
			{QStringLiteral("threshold_dbfs"), -6}}).ok);
		Engine::audioEngine()->masterLoudness()->setEnabled(false);
		meterspeech::poll();  // drain whatever the engine measured before
		meterspeech::reset();
		const auto measure = [](float peak) {
			std::vector<SampleFrame> block(256, SampleFrame(peak, 0.f));
			inputmeter::measure(block.data(), static_cast<f_cnt_t>(block.size()));
			meterspeech::poll();
		};
		const int before = a11y::announcementCount();
		measure(0.25f);  // below -6 dBFS
		QCOMPARE(a11y::announcementCount(), before);
		measure(0.6f);  // rises through -6
		QCOMPARE(a11y::announcementCount(), before + 1);
		QVERIFY2(a11y::lastAnnouncement().startsWith(QStringLiteral("Input peak")), qPrintable(a11y::lastAnnouncement()));
		measure(0.7f);  // held above
		QCOMPARE(a11y::announcementCount(), before + 1);
		meterspeech::poll();  // a quiet period: the latch falls
		measure(0.6f);  // rises again, same text as the first crossing
		QCOMPARE(a11y::announcementCount(), before + 2);
		QVERIFY(run(QStringLiteral("meter.set_peak_watch"), {{QStringLiteral("enabled"), false},
			{QStringLiteral("threshold_dbfs"), -6}}).ok);
		device->startProcessing();
	}

	//! Q050-100/Q050-320: the dynamic message reaches Qt's accessibility layer. A test update handler stands in
	//! for the platform bridge and records what a screen reader would be given.
	void theAnnouncementIsEmittedToTheAccessibilityLayer()
	{
		QVERIFY(run(QStringLiteral("view.announcements"), {{QStringLiteral("level"), QStringLiteral("all")}}).ok);
		getGUI()->mainWindow()->show();
		QApplication::setActiveWindow(getGUI()->mainWindow());
		const bool wasActive = QAccessible::isActive();
		QAccessible::setActive(true);
		s_emitted.clear();
		const QAccessible::UpdateHandler previous = QAccessible::installUpdateHandler(&recordAccessibilityEvent);
		const QString message = QStringLiteral("Master peak -3.0 dBFS crossed the -6.0 dBFS threshold.");
		a11y::announceStatus(QCoreApplication::instance(), message, a11y::Politeness::Polite, a11y::Repeat::Allow);
		QAccessible::installUpdateHandler(previous);
		QAccessible::setActive(wasActive);
		QCOMPARE(s_emitted, QStringList{message});
	}

	//! MX-137: the goniometer turns the stereo picture 45 degrees - mono stands up the middle, out of phase lies flat.
	void theGoniometerShowsMonoUprightAndOutOfPhaseFlat()
	{
		PhaseScopeView view(nullptr);
		const std::vector<float> left{0.5f, -0.25f, 0.1f};
		view.setFrames(left.data(), left.data(), left.size());
		QCOMPARE(view.pointCount(), left.size());
		for (std::size_t i = 0; i < left.size(); ++i)
		{
			QVERIFY(qAbs(view.point(i).x()) < 1e-6);
			QVERIFY(qAbs(view.point(i).y()) > 0.01);
		}
		const std::vector<float> inverted{-0.5f, 0.25f, -0.1f};
		view.setFrames(left.data(), inverted.data(), left.size());
		for (std::size_t i = 0; i < left.size(); ++i)
		{
			QVERIFY(qAbs(view.point(i).y()) < 1e-6);
			QVERIFY(qAbs(view.point(i).x()) > 0.01);
		}
		// Left only leans one way, right only the other.
		const std::vector<float> silent(left.size(), 0.f);
		view.setFrames(left.data(), silent.data(), 1);
		const double leftLean = view.point(0).x();
		view.setFrames(silent.data(), left.data(), 1);
		QVERIFY(leftLean * view.point(0).x() < 0.0);
	}

	//! MX-137: window.phase_scope opens the view on a channel and points the tap at it; closing it lets go.
	void thePhaseScopeListensToTheChosenChannel()
	{
		const ControlResult opened = run(QStringLiteral("window.phase_scope"), {{QStringLiteral("channel"), ch(m_channel)}});
		QVERIFY2(opened.ok, qPrintable(opened.errorMessage));
		QVERIFY(opened.result.value(QStringLiteral("shown")).toBool());
		QCOMPARE(opened.result.value(QStringLiteral("channel")).toString(), ch(m_channel));
		QVERIFY(opened.result.value(QStringLiteral("correlation")).isDouble());
		QVERIFY(opened.result.value(QStringLiteral("frames_seen")).isDouble());
		QCOMPARE(PhaseScopeTap::instance().channel(), m_channel);
		auto* window = getGUI()->mainWindow()->findChild<PhaseScopeWindow*>();
		QVERIFY(window != nullptr);
		QCOMPARE(window->channel(), m_channel);
		QCOMPARE(run(QStringLiteral("window.phase_scope"), {{QStringLiteral("channel"), QStringLiteral("ch-9999")}}).errorKind,
			ControlErrorKind::NotFound);
		QCOMPARE(window->channel(), m_channel);  // a refused call moves nothing
		// The master, by default; the real mixer feeds the tap from its workers.
		const ControlResult master = run(QStringLiteral("window.phase_scope"), {{QStringLiteral("channel"), ch(0)}});
		QVERIFY(master.ok);
		QCOMPARE(PhaseScopeTap::instance().channel(), 0);
		QTRY_VERIFY_WITH_TIMEOUT(PhaseScopeTap::instance().written() > 0, 5000);
		// Asked again (no channel: the open one's), it keeps its picture and its count.
		QVERIFY(run(QStringLiteral("window.phase_scope")).result.value(QStringLiteral("frames_seen")).toDouble() > 0);
		QVERIFY(!window->refresh().isEmpty());
		delete window;
		QCOMPARE(PhaseScopeTap::instance().channel(), PhaseScopeTap::Off);  // nothing left to look at
	}

	//! cluster new-p9-336: a closed Phase Scope waits for its deferred delete, so a scope opened again before that
	//! delete is delivered coexists with it. The closed window's destructor must not turn the open window's tap off.
	void aClosedPhaseScopeLeavesTheOneOpenedAfterItAlone()
	{
		QVERIFY(m_channel != 0);
		QVERIFY2(run(QStringLiteral("window.phase_scope"), {{QStringLiteral("channel"), ch(m_channel)}}).ok,
			"the scope opens on the channel");
		QPointer<PhaseScopeWindow> closed = openPhaseScope();
		QVERIFY(closed != nullptr);
		QCOMPARE(PhaseScopeTap::instance().channel(), m_channel);
		QVERIFY(closed->close());  // WA_DeleteOnClose: hidden now, the delete queued behind this turn of the event loop
		QVERIFY(!closed->isVisible());
		QVERIFY(openPhaseScope() == nullptr);  // a closed window is not the open one
		// Opened again at once, on another channel, before the queued delete is delivered.
		QVERIFY2(run(QStringLiteral("window.phase_scope"), {{QStringLiteral("channel"), ch(0)}}).ok, "the scope opens again");
		QPointer<PhaseScopeWindow> opened = openPhaseScope();
		QVERIFY(opened != nullptr);
		QVERIFY(opened.data() != closed.data());
		QCOMPARE(PhaseScopeTap::instance().channel(), 0);
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);  // the closed window's destructor runs
		QVERIFY(closed.isNull());
		QCOMPARE(PhaseScopeTap::instance().channel(), 0);  // the open window's channel still, not Off
		QCOMPARE(opened->channel(), 0);
		// A closed window's poll does not take the tap back either; shown again, it follows it.
		opened->hide();
		PhaseScopeTap::instance().setChannel(m_channel);
		QVERIFY(!opened->refresh().isEmpty());
		QCOMPARE(PhaseScopeTap::instance().channel(), m_channel);
		opened->show();
		QVERIFY(!opened->refresh().isEmpty());
		QCOMPARE(PhaseScopeTap::instance().channel(), 0);
		// The other way round: what is closed now was the one opened on the master.
		opened->close();
		QVERIFY2(run(QStringLiteral("window.phase_scope"), {{QStringLiteral("channel"), ch(m_channel)}}).ok, "a third one opens");
		QPointer<PhaseScopeWindow> again = openPhaseScope();
		QVERIFY(again != nullptr);
		QVERIFY(again.data() != opened.data());
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY(opened.isNull());
		QCOMPARE(PhaseScopeTap::instance().channel(), m_channel);
		delete again;
		QCOMPARE(PhaseScopeTap::instance().channel(), PhaseScopeTap::Off);  // nothing left to look at
	}

	//! cluster new-p9-336 (evidence): the same walk as the regression above - close the Phase Scope, open it again
	//! before the closed window's deferred delete is delivered, deliver it - and photograph the reopened window with
	//! the control socket's window.screenshot. The picture is filled from the mixer's own master by audio.test_tone;
	//! that wait is bounded and nothing here decides the fix (the regression above does).
	void theReopenedPhaseScopeIsCapturedAfterTheClosedOneIsGone()
	{
		QVERIFY2(run(QStringLiteral("window.phase_scope"), {{QStringLiteral("channel"), ch(0)}}).ok, "the scope opens on the master");
		QPointer<PhaseScopeWindow> closed = openPhaseScope();
		QVERIFY(closed != nullptr);
		QVERIFY(closed->close());  // hidden, its delete queued: a second window can be opened over it
		QVERIFY2(run(QStringLiteral("window.phase_scope"), {{QStringLiteral("channel"), ch(0)}}).ok,
			"the scope opens again before the delete is delivered");
		QPointer<PhaseScopeWindow> opened = openPhaseScope();
		QVERIFY(opened != nullptr);
		QVERIFY(opened.data() != closed.data());
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);  // the closed window's destructor runs
		QVERIFY(closed.isNull());
		QCOMPARE(PhaseScopeTap::instance().channel(), 0);  // the reopened window still looks at the master
		auto* view = opened->findChild<PhaseScopeView*>();
		QVERIFY(view != nullptr);
		QVERIFY2(run(QStringLiteral("audio.test_tone"), {{QStringLiteral("seconds"), 5.0}}).ok,
			"the test tone plays through the master");
		for (int attempt = 0; attempt < 100 && !showsSignal(view); ++attempt)
		{
			QTest::qWait(20);
			opened->refresh();
		}
		QApplication::setActiveWindow(opened);  // the window a person would have clicked into
		const QString path = reopenedScopeShotPath();
		const ControlResult shot = run(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
		QVERIFY2(shot.ok, qPrintable(shot.errorMessage));
		QCOMPARE(shot.result.value(QStringLiteral("width")).toInt(), opened->width());  // the dialog, not the main window
		QCOMPARE(shot.result.value(QStringLiteral("height")).toInt(), opened->height());
		QVERIFY(QFileInfo::exists(path));
		delete opened;
		QApplication::setActiveWindow(getGUI()->mainWindow());
		QCOMPARE(PhaseScopeTap::instance().channel(), PhaseScopeTap::Off);
	}

	//! MX-137: the Mixer View menu opens it, beside Large Meters, declaring its command.
	void theMixerMenuOffersThePhaseScope()
	{
		QMenu menu;
		addMixerWindows(&menu);
		QAction* scope = nullptr;
		for (QAction* action : menu.actions())
		{
			if (action->text() == QStringLiteral("Phase Scope...")) { scope = action; }
		}
		QVERIFY(scope != nullptr);
		QCOMPARE(scope->property("controlCommand").toString(), QStringLiteral("window.phase_scope"));
	}

	//! MX-005: a project cleared from under the mixer forgets the selection (the ids start again).
	void clearingTheMixerForgetsTheSelection()
	{
		getGUI()->mixerView()->clear();
		QVERIFY(selection().isEmpty());
	}

	//! A non-finite peak (+inf, NaN) must not latch the readout: it reads "-inf", and finite peaks still show.
	void anInfinitePeakDoesNotLatchTheIndicator()
	{
		PeakIndicator indicator(nullptr);
		indicator.updatePeak(std::numeric_limits<float>::infinity());
		QCOMPARE(indicator.text(), QStringLiteral("-inf"));
		indicator.updatePeak(0.5f);
		QCOMPARE(indicator.text(), QStringLiteral("-6.0"));
		indicator.updatePeak(std::numeric_limits<float>::quiet_NaN());
		indicator.updatePeak(2.0f);
		QCOMPARE(indicator.text(), QStringLiteral("6.0"));
	}

	//! D-VAL1 (gui-1201 session-a-mixer-fader-and-meter): the bare number above the fader is the held peak, and it
	//! was read as the fader's value. Hovering it names the quantity and its unit, for -inf and for a finite peak.
	void thePeakNumberBesideTheFaderNamesItsUnitOnHover()
	{
		PeakIndicator indicator(nullptr);
		QVERIFY2(indicator.toolTip().contains(QStringLiteral("dBFS")), qPrintable(indicator.toolTip()));
		QVERIFY2(indicator.toolTip().contains(QStringLiteral("-inf")), qPrintable(indicator.toolTip()));
		indicator.updatePeak(2.0f);
		QCOMPARE(indicator.text(), QStringLiteral("6.0"));  // the visible text is unchanged
		QVERIFY2(indicator.toolTip().contains(QStringLiteral("6.0 dBFS")), qPrintable(indicator.toolTip()));
		indicator.resetPeakToMinusInf();
		QVERIFY2(indicator.toolTip().contains(QStringLiteral("-inf dBFS")), qPrintable(indicator.toolTip()));
	}

	//! D-VAL1 through the real strip: the master strip's peak number, hovered, shows a tooltip naming dBFS. The hover is
	//! the ToolTip event Qt sends when the pointer rests on the label, delivered to the strip's own PeakIndicator.
	void hoveringTheMasterStripsPeakNumberShowsItsUnit()
	{
		syncMixer();
		MixerChannelView* master = getGUI()->mixerView()->channelView(0);
		QVERIFY(master != nullptr);
		auto* indicator = master->findChild<PeakIndicator*>();
		QVERIFY(indicator != nullptr);
		indicator->resetPeakToMinusInf();
		master->fader()->setPeak_L(2.0f);  // +6.0 dBFS, told apart from the fader's own -x.xx dB
		QCOMPARE(indicator->text(), QStringLiteral("6.0"));
		const bool fading = QApplication::isEffectEnabled(Qt::UI_FadeTooltip);
		QApplication::setEffectEnabled(Qt::UI_FadeTooltip, false);  // no fade animation: the tip appears at once
		QToolTip::hideText();
		QHelpEvent help(QEvent::ToolTip, QPoint(4, 4), indicator->mapToGlobal(QPoint(4, 4)));
		QApplication::sendEvent(indicator, &help);
		QApplication::processEvents();
		QVERIFY2(QToolTip::text().contains(QStringLiteral("6.0 dBFS")), qPrintable(QToolTip::text()));
		const bool saved = savePeakTooltipProof(master, visibleTipLabel());
		QToolTip::hideText();
		QApplication::setEffectEnabled(Qt::UI_FadeTooltip, fading);
		QVERIFY(saved);
	}

	//! Cluster new-p17-122-port: a right-click that arrives while the left button is held must not reset the
	//! peak. Pressing the right button is not the reset gesture; only a press causally from the left button
	//! itself is. Sending a QMouseEvent with button=RightButton, buttons=LeftButton|RightButton exercises
	//! the distinction directly - no wall-clock timing, sleeps or races (the event is delivered synchronously).
	void aRightClickWhileLeftIsHeldDoesNotResetThePeak()
	{
		PeakIndicator indicator(nullptr);
		const auto press = [&indicator](Qt::MouseButton button, Qt::MouseButtons buttons) {
			QMouseEvent event(QEvent::MouseButtonPress, QPointF(2, 2), QPointF(2, 2), button, buttons, Qt::NoModifier);
			QApplication::sendEvent(&indicator, &event);
		};
		indicator.updatePeak(2.0f);
		QCOMPARE(indicator.text(), QStringLiteral("6.0"));
		press(Qt::RightButton, Qt::LeftButton | Qt::RightButton);
		QCOMPARE(indicator.text(), QStringLiteral("6.0"));
		press(Qt::MiddleButton, Qt::LeftButton | Qt::MiddleButton);
		QCOMPARE(indicator.text(), QStringLiteral("6.0"));
		press(Qt::LeftButton, Qt::LeftButton);
		QCOMPARE(indicator.text(), QStringLiteral("-inf"));
		indicator.updatePeak(2.0f);
		press(Qt::RightButton, Qt::RightButton);
		QCOMPARE(indicator.text(), QStringLiteral("6.0"));
		savePeakClickProof(&indicator);
	}

	//! Visual proof for the test above (MIXER_PEAK_PRESS_PROOF_PNG): the indicator's peak, the same peak
	//! after a right-press-while-left-held (unchanged), and after a left-press (reset to -inf).
	void savePeakClickProof(PeakIndicator* indicator)
	{
		const QString path = qEnvironmentVariable("MIXER_PEAK_PRESS_PROOF_PNG");
		if (path.isEmpty()) { return; }
		indicator->updatePeak(2.0f);
		indicator->setFont(QFont(QStringLiteral("Sans"), 48));
		indicator->resize(640, 200);
		const QPixmap before = indicator->grab();
		QMouseEvent other(QEvent::MouseButtonPress, QPointF(3, 3), QPointF(3, 3),
			Qt::RightButton, Qt::LeftButton | Qt::RightButton, Qt::NoModifier);
		QApplication::sendEvent(indicator, &other);
		const QPixmap kept = indicator->grab();
		QMouseEvent left(QEvent::MouseButtonPress, QPointF(3, 3), QPointF(3, 3),
			Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
		QApplication::sendEvent(indicator, &left);
		const QPixmap reset = indicator->grab();
		QPixmap out(before.width(), before.height() + kept.height() + reset.height() + 16);
		out.fill(Qt::black);
		QPainter painter(&out);
		painter.drawPixmap(0, 0, before);
		painter.drawPixmap(0, before.height() + 8, kept);
		painter.drawPixmap(0, before.height() + kept.height() + 16, reset);
		painter.end();
		QVERIFY(out.save(path, "PNG"));
	}

	//! A non-finite channel peak must not latch the strip's meter either: the strip reads on from the next finite peak.
	void anInfiniteChannelPeakDoesNotLatchTheStripMeter()
	{
		QVERIFY(run(QStringLiteral("window.mixer_view"), {{QStringLiteral("peak_hold"), QStringLiteral("off")},
			{QStringLiteral("meter_mode"), QStringLiteral("peak")}, {QStringLiteral("meter_falloff"), QStringLiteral("fast")}}).ok);
		const int index = Engine::mixer()->createChannel();
		syncMixer();
		MixerView* view = getGUI()->mixerView();
		MixerChannelView* strip = view->channelView(index);
		QVERIFY(strip != nullptr);
		Fader* stripFader = strip->fader();
		auto* indicator = strip->findChild<PeakIndicator*>();
		QVERIFY(stripFader != nullptr);
		QVERIFY(indicator != nullptr);
		QCOMPARE(stripFader->peakHoldMs(), 0);
		stripFader->setPeak_L(0.f);
		stripFader->setPeak_R(0.f);
		indicator->resetPeakToMinusInf();
		feed(Engine::mixer()->mixerChannel(index), QStringLiteral("peak"), 0.5f);
		tick();
		QCOMPARE(indicator->text(), QStringLiteral("-6.0"));
		feed(Engine::mixer()->mixerChannel(index), QStringLiteral("peak"), std::numeric_limits<float>::infinity());
		tick();
		feed(Engine::mixer()->mixerChannel(index), QStringLiteral("peak"), 0.8f);
		tick();
		QCOMPARE(indicator->text(), QStringLiteral("-1.9"));
	}

	/*! Cluster gui-1129: the Mixer popped out into its own window, its Master fader dragged. The gain readout is the
	 *  shared SimpleTextFloat; it must read the gain, change with the drag, and stack above the Mixer's window (not
	 *  the main window it is parented to). With ZENE_TEXTFLOAT_SHOT_DIR set, the screen is written after the press
	 *  and after the move (a real display grab: on a real platform, not offscreen). */
	void draggingThePoppedOutMixerFaderShowsItsGainAboveTheMixer()
	{
		Shell* shell = getGUI()->mainWindow()->shell();
		QVERIFY(shell->detachPanel(QStringLiteral("mixer")));
		QWidget* popOut = shell->floatingWindow(QStringLiteral("mixer"));
		QVERIFY(popOut != nullptr);
		popOut->show();
		placeOnScreenForShot(popOut);
		syncMixer();
		Fader* masterFader = getGUI()->mixerView()->channelView(0)->fader();
		QVERIFY(masterFader->window() == popOut);

		QTest::mousePress(masterFader, Qt::LeftButton, Qt::NoModifier, QPoint(masterFader->width() / 2, masterFader->height() / 4));
		SimpleTextFloat* readout = visibleReadout();
		QVERIFY(readout != nullptr);
		QCOMPARE(readout->windowHandle()->transientParent(), popOut->windowHandle());
		const QString atFirst = readout->findChild<QLabel*>()->text();
		QVERIFY(atFirst.contains(QStringLiteral("dB")));
		writeScreen(QStringLiteral("mixer-fader-drag-1.png"), popOut, readout);

		QTest::mouseMove(masterFader, QPoint(masterFader->width() / 2, masterFader->height() * 3 / 4));
		QVERIFY(readout->findChild<QLabel*>()->text() != atFirst);
		writeScreen(QStringLiteral("mixer-fader-drag-2.png"), popOut, readout);

		QTest::mouseRelease(masterFader, Qt::LeftButton, Qt::NoModifier, QPoint(masterFader->width() / 2, masterFader->height() * 3 / 4));
		QVERIFY(!readout->isVisible());
		QVERIFY(shell->attachPanel(QStringLiteral("mixer")));
		syncMixer();
	}

	/*! Cluster gui-1203: the gain readout in the reported path - the Mixer docked in the main window, its Master
	 *  fader dragged. On the press the readout beside the fader reads the channel's volume in dB, a move reads a
	 *  new value, and the release takes it away. The number under the meter is the channel's held peak
	 *  (PeakIndicator), not its gain, and a drag does not touch it. With ZENE_TEXTFLOAT_SHOT_DIR set, the screen
	 *  is written after the press and after the move (a real display grab: on a real platform, not offscreen). */
	void draggingTheDockedMixerFaderShowsItsGain()
	{
		Fader* masterFader = getGUI()->mixerView()->channelView(0)->fader();
		QVERIFY(masterFader != nullptr);
		QVERIFY2(masterFader->window() == getGUI()->mainWindow(), "the Mixer must be docked for this path");
		// A shallow window clips the strip and leaves the fader a few pixels of travel; the drag needs room to move.
		masterFader->resize(masterFader->width(), qMax(120, masterFader->height()));

		QTest::mousePress(masterFader, Qt::LeftButton, Qt::NoModifier, faderPoint(masterFader, 1, 4));
		SimpleTextFloat* readout = readoutShowingFor(masterFader);
		QVERIFY(readout != nullptr);
		const QString atPress = readout->findChild<QLabel*>()->text();
		QVERIFY2(atPress.contains(QStringLiteral("dB")), qPrintable(atPress));
		writeScreen(QStringLiteral("mixer-docked-fader-drag-1.png"), getGUI()->mainWindow(), readout);

		QTest::mouseMove(masterFader, faderPoint(masterFader, 3, 4));
		QVERIFY(readoutShowingFor(masterFader) == readout);  // still up, still this fader's
		const QString afterMove = readout->findChild<QLabel*>()->text();
		QVERIFY2(afterMove != atPress, qPrintable(atPress + QStringLiteral(" -> ") + afterMove));
		writeScreen(QStringLiteral("mixer-docked-fader-drag-2.png"), getGUI()->mainWindow(), readout);

		QTest::mouseRelease(masterFader, Qt::LeftButton, Qt::NoModifier, faderPoint(masterFader, 3, 4));
		QVERIFY(!readout->isVisible());
	}

private:
	//! A point on @a fader at @a numerator / @a denominator of its height, the width's centre.
	static QPoint faderPoint(const QWidget* fader, int numerator, int denominator)
	{
		return QPoint(fader->width() / 2, fader->height() * numerator / denominator);
	}

	//! The shared gain readout, when it is showing for @a source.
	static SimpleTextFloat* readoutShowingFor(const QObject* source)
	{
		for (QWidget* widget : QApplication::topLevelWidgets())
		{
			auto* candidate = qobject_cast<SimpleTextFloat*>(widget);
			if (candidate != nullptr && candidate->source() == source && candidate->isVisible()) { return candidate; }
		}
		return nullptr;
	}

	static SimpleTextFloat* visibleReadout()
	{
		for (QWidget* widget : QApplication::topLevelWidgets())
		{
			auto* candidate = qobject_cast<SimpleTextFloat*>(widget);
			if (candidate != nullptr && candidate->isVisible()) { return candidate; }
		}
		return nullptr;
	}

	//! A screenshot run (a small real display, no window manager): the pop-out where its fader is on screen.
	static void placeOnScreenForShot(QWidget* popOut)
	{
		if (qEnvironmentVariableIsEmpty("ZENE_TEXTFLOAT_SHOT_DIR")) { return; }
		popOut->setGeometry(420, 40, 760, 920);
		QApplication::processEvents();
	}

	//! The whole screen as the platform shows it (no compositing here); only when the run asks for it.
	static void writeScreen(const QString& name, QWidget* popOut, QWidget* readout)
	{
		const QString dir = qEnvironmentVariable("ZENE_TEXTFLOAT_SHOT_DIR");
		if (dir.isEmpty()) { return; }
		// Both windows must be on screen and painted before the platform is asked for its pixels.
		QVERIFY(QTest::qWaitForWindowExposed(popOut));
		QVERIFY(QTest::qWaitForWindowExposed(readout));
		QGuiApplication::sync();
		QCoreApplication::sendPostedEvents();
		QApplication::processEvents();
		const QPixmap screen = QGuiApplication::primaryScreen()->grabWindow(0);
		QVERIFY(!screen.isNull());
		QVERIFY(screen.save(dir + QLatin1Char('/') + name, "PNG"));
	}

	Fader* fader() const { return getGUI()->mixerView()->channelView(m_channel)->fader(); }

	//! What the meter reads, by the mode the strips show.
	static void feed(MixerChannel* channel, const QString& mode, float level)
	{
		if (mode == QLatin1String("pre_fader"))
		{
			channel->m_preMeterLeft.set(level);
			channel->m_preMeterRight.set(level);
			return;
		}
		channel->m_peakLeft = level;
		channel->m_peakRight = level;
	}

	//! The last held level the fader announced after a full-scale peak and a drop to half.
	float heldAfterADrop()
	{
		fader()->setPeak_L(0.f);
		fader()->setPeak_R(0.f);
		QSignalSpy spy(fader(), &Fader::peakChanged);
		fader()->setPeak_L(1.f);
		fader()->setPeak_L(0.5f);
		return spy.isEmpty() ? -1.f : spy.last().at(0).toFloat();
	}

	QTemporaryDir m_home;
	int m_channel = -1;
	int m_other = -1;
};

QTEST_MAIN(MixerMeteringTest)
#include "MixerMeteringTest.moc"
