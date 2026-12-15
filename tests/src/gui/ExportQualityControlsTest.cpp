/*
 * ExportQualityControlsTest.cpp - the export dialog sets dither and resampling through the registry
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

/*! The export dialog's Render quality group, in the dialog itself: its Dither and Resampling
 *  combos start at the current selection. Dither is applied through export.set_dither (an atomic
 *  store). Resampling is staged in the combo and handed to this render's OutputSettings, so the
 *  expensive retained converter pool is only reconfigured while a render actually needs the
 *  choice - and put back when that render retires (cluster gui-1211). */

#include <QtTest>

#include <limits>
#include <type_traits>

#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QFormLayout>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>

#include "AudioResampler.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "ExportProjectDialog.h"
#include "ExportRenderSettings.h"
#include "Graph.h"
#include "OutputSettings.h"
#include "ProjectRenderer.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

QComboBox* comboNamed(QWidget& root, const QString& name)
{
	for (QComboBox* box : root.findChildren<QComboBox*>())
	{
		if (box->accessibleName() == name) { return box; }
	}
	return nullptr;
}

//! QLayoutItem::widget() is non-const in Qt 5 (qlayoutitem.h:78) and const in Qt 6 (qlayoutitem.h:42).
//! QFormLayout::itemAt hands back a mutable item, so it is read through a mutable pointer: a const
//! QLayoutItem compiles on the Qt 6 legs and breaks the Qt 5 one (CI run 47336841465).
QWidget* itemWidget(QLayoutItem* item)
{
	return item != nullptr ? item->widget() : nullptr;
}

//! The lines that declare a layout item through a const pointer: the defect CI run 47336841465 hit.
//! Qt 5 declares QLayoutItem::widget() non-const and Qt 6 declares it const, so such a declaration
//! compiles on every Qt 6 leg and breaks the Qt 5 one. A declaration is a line that also assigns.
QStringList constLayoutItemDeclarations(const QString& source)
{
	// Built from two pieces so this check cannot match its own text.
	const QString needle = QStringLiteral("const QLayout") + QStringLiteral("Item");
	QStringList offending;
	const QStringList lines = source.split(QLatin1Char('\n'));
	for (auto line = 0; line < lines.size(); ++line)
	{
		if (lines.at(line).contains(needle) && lines.at(line).contains(QStringLiteral(" = ")))
		{
			offending << QString::number(line + 1);
		}
	}
	return offending;
}

//! The form layout that holds the file format row: its first label names it.
QFormLayout* formatSettingsLayout(QWidget& root)
{
	for (QFormLayout* candidate : root.findChildren<QFormLayout*>())
	{
		if (candidate->rowCount() == 0) { continue; }
		auto* item = candidate->itemAt(0, QFormLayout::LabelRole);
		static_assert(!std::is_const_v<std::remove_pointer_t<decltype(item)>>, "Qt 5 requires a mutable layout item");
		const auto* label = qobject_cast<QLabel*>(itemWidget(item));
		if (label != nullptr && label->text() == QStringLiteral("File format:")) { return candidate; }
	}
	return nullptr;
}

//! The label of every row below the file format row, in order: the page the dialog shows.
QStringList pageRows(QFormLayout& layout)
{
	QStringList labels;
	for (auto row = 1; row < layout.rowCount(); ++row)
	{
		auto* item = layout.itemAt(row, QFormLayout::LabelRole);
		static_assert(!std::is_const_v<std::remove_pointer_t<decltype(item)>>, "Qt 5 requires a mutable layout item");
		const auto* label = qobject_cast<QLabel*>(itemWidget(item));
		labels << (label != nullptr ? label->text() : QString());
	}
	return labels;
}

//! The rows ExportProjectDialog::onFileFormatChanged must show for a format, in order.
QStringList expectedPageRows(ProjectRenderer::ExportFileFormat format)
{
	switch (format)
	{
	case ProjectRenderer::ExportFileFormat::Wave:
		return {QStringLiteral("Sampling rate:"), QStringLiteral("Bit depth:"), QStringLiteral("Channels:")};
	case ProjectRenderer::ExportFileFormat::Flac:
		return {QStringLiteral("Sampling rate:"), QStringLiteral("Bit depth:"), QStringLiteral("Compression level:")};
	case ProjectRenderer::ExportFileFormat::Ogg:
		return {QStringLiteral("Sampling rate:"), QStringLiteral("Bit rate:")};
	case ProjectRenderer::ExportFileFormat::MP3:
		return {QStringLiteral("Stereo mode:"), QStringLiteral("Bit rate:")};
	default:
		return {};
	}
}

//! Review evidence only: with ZENE_EXPORT_DIALOG_SHOT set, writes the shown dialog there through
//! the product's window.screenshot (the dialog's own grab() offscreen, where no window is
//! "active"). Without it nothing is written, so a normal run leaves no file behind.
void captureDialogIfAsked(ExportProjectDialog& dialog)
{
	const QString shot = qEnvironmentVariable("ZENE_EXPORT_DIALOG_SHOT");
	if (shot.isEmpty()) { return; }
	dialog.show();
	dialog.activateWindow();
	QCoreApplication::processEvents();
	const ControlResult taken = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
		{{QStringLiteral("path"), shot}, {QStringLiteral("window"), QStringLiteral("active")}});
	const QSize takenSize(taken.result.value(QStringLiteral("width")).toInt(),
		taken.result.value(QStringLiteral("height")).toInt());
	if (!taken.ok || takenSize != dialog.size()) { dialog.grab().save(shot, "PNG"); }
}

} // namespace

class ExportQualityControlsTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ExportRenderSettings::reset();
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void theDialogSetsDitherAndResampling()
	{
		ExportRenderSettings::reset();
		ExportProjectDialog dialog(QStringLiteral("/tmp/unused.wav"), ExportProjectDialog::Mode::ExportProject);
		QComboBox* dither = comboNamed(dialog, QStringLiteral("Dither"));
		QComboBox* resampling = comboNamed(dialog, QStringLiteral("Resampling"));
		QVERIFY(dither != nullptr && resampling != nullptr);
		QCOMPARE(dither->currentData().toString(), QStringLiteral("off"));
		QCOMPARE(resampling->currentData().toString(), QStringLiteral("linear"));
		QVERIFY(dither->count() >= 3);
		QVERIFY(resampling->count() >= 4);

		dither->setCurrentIndex(dither->findData(QStringLiteral("noise_shaped")));
		resampling->setCurrentIndex(resampling->findData(QStringLiteral("sinc_best")));

		// Dither is applied at once (an atomic store); the Resampling choice is only remembered.
		const QJsonObject settings = ControlRegistry::instance()->invoke(QStringLiteral("export.get_settings"), QJsonObject{}).result;
		QCOMPARE(settings.value(QStringLiteral("dither_mode")).toString(), QStringLiteral("noise_shaped"));
		QCOMPARE(settings.value(QStringLiteral("src_quality_staged")).toString(), QStringLiteral("sinc_best"));

		// The next render's settings, built the way the dialog builds them, inherit the dither.
		const OutputSettings next(44100, 160, OutputSettings::BitDepth::Depth16Bit);
		QCOMPARE(next.ditherMode(), ExportRenderSettings::ditherMode());
		QVERIFY(next.dither());

		// This dialog's render carries the staged resampling choice.
		QCOMPARE(dialog.exportSettings().srcQuality(), SrcQuality::SincBest);
		QCOMPARE(dialog.exportSettings().ditherMode(), DitherMode::NoiseShaped);

		// A second dialog opens on the selection, not on the defaults.
		ExportProjectDialog again(QStringLiteral("/tmp/unused.wav"), ExportProjectDialog::Mode::ExportProject);
		QCOMPARE(comboNamed(again, QStringLiteral("Resampling"))->currentData().toString(), QStringLiteral("sinc_best"));
	}

	/*! Choosing in the dialog must not reconfigure the live converter pool (cluster gui-1211): the
	 *  expensive Sinc-best pool is built only while a render needs it and retired with it. The sweep
	 *  saw +300 MB RSS that never came back because the dialog applied the choice eagerly and the
	 *  render then captured it as its pre-render selection. */
	void choosingResamplingDoesNotReconfigureThePool()
	{
		ExportRenderSettings::reset();
		ExportProjectDialog dialog(QStringLiteral("/tmp/unused.wav"), ExportProjectDialog::Mode::ExportProject);
		QComboBox* resampling = comboNamed(dialog, QStringLiteral("Resampling"));
		QVERIFY(resampling != nullptr);
		resampling->setCurrentIndex(resampling->findData(QStringLiteral("sinc_best")));

		const QJsonObject settings = ControlRegistry::instance()->invoke(QStringLiteral("export.get_settings"), QJsonObject{}).result;
		QCOMPARE(settings.value(QStringLiteral("src_quality")).toString(), QStringLiteral("linear"));
		QCOMPARE(ExportRenderSettings::srcQuality(), SrcQuality::Linear);
		const AudioResampler voice(AudioResampler::RealtimeVoiceTag{});
		QCOMPARE(voice.mode(), AudioResampler::Mode::Linear);
	}

	//! export.stage_src_quality only remembers the choice, and refuses a name it does not know.
	void stagingASrcQualityIsRememberedNotApplied()
	{
		ExportRenderSettings::reset();
		const ControlResult staged = ControlRegistry::instance()->invoke(
			QStringLiteral("export.stage_src_quality"), {{QStringLiteral("src_quality"), QStringLiteral("sinc_medium")}});
		QVERIFY2(staged.ok, "export.stage_src_quality refused a valid quality");
		QCOMPARE(staged.result.value(QStringLiteral("src_quality_staged")).toString(), QStringLiteral("sinc_medium"));
		QCOMPARE(staged.result.value(QStringLiteral("src_quality")).toString(), QStringLiteral("linear"));
		QCOMPARE(ExportRenderSettings::srcQuality(), SrcQuality::Linear);

		const ControlResult bad = ControlRegistry::instance()->invoke(
			QStringLiteral("export.stage_src_quality"), {{QStringLiteral("src_quality"), QStringLiteral("bogus")}});
		QVERIFY(!bad.ok);
		const QJsonObject settings = ControlRegistry::instance()->invoke(QStringLiteral("export.get_settings"), QJsonObject{}).result;
		QCOMPARE(settings.value(QStringLiteral("src_quality_staged")).toString(), QStringLiteral("sinc_medium"));

		ExportRenderSettings::reset();
		const QJsonObject cleared = ControlRegistry::instance()->invoke(QStringLiteral("export.get_settings"), QJsonObject{}).result;
		QCOMPARE(cleared.value(QStringLiteral("src_quality_staged")).toString(), QStringLiteral("linear"));
	}

	//! A render handed the dialog's staged choice publishes it for its
	//! lifetime and retires it back to the pre-render quality afterwards.
	void aDialogStagedChoiceAppliesOnlyDuringItsRender()
	{
		ExportRenderSettings::reset();
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		ExportProjectDialog dialog(dir.filePath(QStringLiteral("staged.wav")),
			ExportProjectDialog::Mode::ExportProject);
		QComboBox* resampling = comboNamed(dialog, QStringLiteral("Resampling"));
		QVERIFY(resampling != nullptr);
		resampling->setCurrentIndex(resampling->findData(QStringLiteral("sinc_best")));
		QCOMPARE(ExportRenderSettings::srcQuality(), SrcQuality::Linear);
		captureDialogIfAsked(dialog);

		auto renderer = std::make_unique<ProjectRenderer>(dialog.exportSettings(),
			ProjectRenderer::ExportFileFormat::Wave, dir.filePath(QStringLiteral("staged.wav")));
		QVERIFY(renderer->isReady());
		QCOMPARE(ExportRenderSettings::srcQuality(), SrcQuality::SincBest);
		{
			const AudioResampler voice(AudioResampler::RealtimeVoiceTag{});
			QCOMPARE(voice.mode(), AudioResampler::Mode::SincBest);
		}

		renderer.reset();
		QCOMPARE(ExportRenderSettings::srcQuality(), SrcQuality::Linear);
		{
			const AudioResampler voice(AudioResampler::RealtimeVoiceTag{});
			QCOMPARE(voice.mode(), AudioResampler::Mode::Linear);
		}
	}


	/*! Cluster 2252: the quality controls must not change an active render. Dither and Resampling set
	 *  process-wide settings (export.set_dither / export.set_src_quality) that an in-flight render uses and
	 *  that ProjectRenderer's destructor later restores, so once Start is clicked the Render quality group
	 *  has to be disabled. onStartButtonClicked runs synchronously inside click(), so the check needs no
	 *  event loop; the render is aborted (and its thread joined) before anything is asserted. */
	void theQualityControlsLockWhileRendering()
	{
		ExportRenderSettings::reset();
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		ExportProjectDialog dialog(dir.filePath(QStringLiteral("locked.wav")), ExportProjectDialog::Mode::ExportProject);

		QCheckBox* report = dialog.findChild<QCheckBox*>(QStringLiteral("exportLoudnessReport"));
		QVERIFY(report != nullptr);
		report->setChecked(false);

		QComboBox* dither = comboNamed(dialog, QStringLiteral("Dither"));
		QComboBox* resampling = comboNamed(dialog, QStringLiteral("Resampling"));
		QVERIFY(dither != nullptr && resampling != nullptr);
		QVERIFY(dither->isEnabled() && resampling->isEnabled());

		QPushButton* start = nullptr;
		for (QPushButton* candidate : dialog.findChildren<QPushButton*>())
		{
			if (candidate->text() == QStringLiteral("Start")) { start = candidate; }
		}
		QVERIFY2(start != nullptr, "the dialog has no Start button");

		start->click();
		const bool ditherEnabled = dither->isEnabled();
		const bool resamplingEnabled = resampling->isEnabled();

		// reject() is private in ExportProjectDialog; it aborts the render and waits for its thread.
		static_cast<QDialog&>(dialog).reject();
		ExportRenderSettings::reset();

		QVERIFY2(!resamplingEnabled, "the Resampling combo is still enabled while a render runs");
		QVERIFY2(!ditherEnabled, "the Dither combo is still enabled while a render runs");
	}

	void compressionLevelStaysInItsLegalRange()
	{
		// The default (5/8, the dialog's default) and every level inside [0.0, 1.0] are kept exactly.
		OutputSettings settings(44100, 160, OutputSettings::BitDepth::Depth16Bit);
		QCOMPARE(settings.getCompressionLevel(), 0.625);
		settings.setCompressionLevel(0.0);
		QCOMPARE(settings.getCompressionLevel(), 0.0);
		settings.setCompressionLevel(1.0);
		QCOMPARE(settings.getCompressionLevel(), 1.0);

		// Outside the range it is clamped to the nearer bound before the encoder sees it.
		settings.setCompressionLevel(7.0);
		QCOMPARE(settings.getCompressionLevel(), 1.0);
		settings.setCompressionLevel(-0.5);
		QCOMPARE(settings.getCompressionLevel(), 0.0);

		// NaN is not a level at all: the current one stays.
		settings.setCompressionLevel(0.25);
		settings.setCompressionLevel(std::numeric_limits<double>::quiet_NaN());
		QCOMPARE(settings.getCompressionLevel(), 0.25);
	}

	void changingFormatKeepsDetachedWidgetsOwnedByDialog()
	{
		QPointer<QComboBox> compressionLevel;
		{
			ExportProjectDialog dialog(QStringLiteral("/tmp/unused.wav"), ExportProjectDialog::Mode::ExportProject);
			QFormLayout* settingsLayout = nullptr;
			for (QFormLayout* candidate : dialog.findChildren<QFormLayout*>())
			{
				const auto* label = qobject_cast<QLabel*>(candidate->itemAt(0, QFormLayout::LabelRole)->widget());
				if (label != nullptr && label->text() == QStringLiteral("File format:"))
				{
					settingsLayout = candidate;
					break;
				}
			}
			QVERIFY(settingsLayout != nullptr);

			auto* formatCombo = qobject_cast<QComboBox*>(settingsLayout->itemAt(0, QFormLayout::FieldRole)->widget());
			QVERIFY(formatCombo != nullptr);
			const auto flacIndex = formatCombo->findData(static_cast<int>(ProjectRenderer::ExportFileFormat::Flac));
			QVERIFY(flacIndex >= 0);
			formatCombo->setCurrentIndex(flacIndex);

			for (auto row = 1; row < settingsLayout->rowCount(); ++row)
			{
				const auto* label = qobject_cast<QLabel*>(settingsLayout->itemAt(row, QFormLayout::LabelRole)->widget());
				if (label != nullptr && label->text() == QStringLiteral("Compression level:"))
				{
					compressionLevel = qobject_cast<QComboBox*>(settingsLayout->itemAt(row, QFormLayout::FieldRole)->widget());
					break;
				}
			}
			QVERIFY(compressionLevel != nullptr);

			const auto waveIndex = formatCombo->findData(static_cast<int>(ProjectRenderer::ExportFileFormat::Wave));
			QVERIFY(waveIndex >= 0);
			formatCombo->setCurrentIndex(waveIndex);
			QVERIFY(compressionLevel != nullptr);
		}

		QVERIFY(compressionLevel.isNull());
	}

	//! The page under the file format belongs to the SELECTED ITEM, not to the position it sits
	//! at. The dialog lists the available encoders only (the constructor skips an unavailable
	//! one) and each item carries its ProjectRenderer::ExportFileFormat in its item data, so a
	//! skipped encoder leaves every format behind it at an index that no longer names its enum.
	//! Every item is selected in turn and the whole page is read back: its labels, their order
	//! and their count, so a page left standing by the previous selection fails as well. The
	//! file-format list is then cut exactly as the constructor cuts it for an unavailable
	//! encoder, and every item is selected again.
	void theFormatPageFollowsTheItemDataNotItsPosition()
	{
		ExportProjectDialog dialog(QStringLiteral("/tmp/unused.wav"), ExportProjectDialog::Mode::ExportProject);
		QFormLayout* layout = formatSettingsLayout(dialog);
		QVERIFY2(layout != nullptr, "the dialog has no file-format settings layout");
		auto* format = qobject_cast<QComboBox*>(layout->itemAt(0, QFormLayout::FieldRole)->widget());
		QVERIFY2(format != nullptr, "the file-format row holds no combo box");
		QVERIFY2(format->count() >= 2, "the dialog lists fewer encoders than the two unconditional ones");

		verifyEveryFormatPage(dialog, layout, format, QStringLiteral("every encoder available"));

		// An encoder this build links is dropped from the list: that is the widget state the
		// constructor produces when the device is unavailable (it skips it, so the formats behind
		// it move down one item). An optional encoder is preferred, and never the last item, so the
		// formats after it really do shift; a build that offers neither drops the first item, and
		// its successor then sits where it was carrying the next format. (With only the two
		// unconditional encoders one item is left and the index cannot change again, so that
		// configuration only exercises the loop above.)
		const int ogg = format->findData(static_cast<int>(ProjectRenderer::ExportFileFormat::Ogg));
		const int mp3 = format->findData(static_cast<int>(ProjectRenderer::ExportFileFormat::MP3));
		int skipped = 0;
		if (ogg >= 0 && ogg + 1 < format->count()) { skipped = ogg; }
		else if (mp3 >= 0 && mp3 + 1 < format->count()) { skipped = mp3; }
		format->removeItem(skipped);

		verifyEveryFormatPage(dialog, layout, format, QStringLiteral("an encoder unavailable"));
	}

	/*! CI run 47336841465 built this file against Qt 5 and stopped on "passing 'const QLayoutItem' as
	 *  'this' argument discards qualifiers": QLayoutItem::widget() is non-const in Qt 5 and const in
	 *  Qt 6, so an item read through a const pointer compiles on the Qt 6 legs and breaks the Qt 5 one.
	 *  Both helpers read their item through itemWidget, which keeps the item mutable and refuses a
	 *  const one, so putting the const back fails here instead of on the Qt 5 leg. */
	void layoutItemsAreOnlyReadThroughMutablePointers()
	{
		static_assert(!std::is_invocable_v<decltype(&itemWidget), const QLayoutItem*>,
			"Qt 5 declares QLayoutItem::widget() non-const (qlayoutitem.h:78): keep the item mutable");

		ExportProjectDialog dialog(QStringLiteral("/tmp/unused.wav"), ExportProjectDialog::Mode::ExportProject);
		QFormLayout* layout = formatSettingsLayout(dialog);
		QVERIFY2(layout != nullptr, "the dialog has no file-format settings layout");
		const auto* label = qobject_cast<QLabel*>(itemWidget(layout->itemAt(0, QFormLayout::LabelRole)));
		QVERIFY2(label != nullptr, "the file-format row holds no label");
		QCOMPARE(label->text(), QStringLiteral("File format:"));
		QVERIFY2(!pageRows(*layout).isEmpty(), "the file format row shows no page below it");
	}

	/*! Neither helper may hold its layout item const again: Qt 5 declares QLayoutItem::widget()
	 *  non-const and Qt 6 declares it const, so the original reads compiled on every Qt 6 leg and
	 *  broke the Qt 5 one (CI run 47336841465). itemWidget refuses a const item and each helper asserts
	 *  that the item it holds is mutable, but both of those live inside the helper bodies, so restoring
	 *  the original hunk deletes them in the same edit. This walks the file itself, and catches the
	 *  const declaration wherever it comes back. */
	void noLayoutItemIsDeclaredConst()
	{
		const QString path = QFINDTESTDATA("ExportQualityControlsTest.cpp");
		QVERIFY2(!path.isEmpty(), "the test source file was not found");
		QFile source(path);
		QVERIFY2(source.open(QIODevice::ReadOnly | QIODevice::Text), "the test source cannot be read");
		const QStringList offending = constLayoutItemDeclarations(QString::fromUtf8(source.readAll()));
		QVERIFY2(offending.isEmpty(), qPrintable(QStringLiteral(
			"line(s) %1 declare a layout item through a const pointer: Qt 5's QLayoutItem::widget() is "
			"non-const, so read the mutable item QFormLayout::itemAt returns")
			.arg(offending.join(QStringLiteral(", ")))));
	}

	void shiftClicksStayWithinGraphSamples()
	{
		Graph graph(nullptr, Graph::Style::LinearNonCyclic, 20, 40);
		graph.show();
		QSignalSpy changes(graph.model(), &graphModel::samplesChanged);
		QVERIFY(changes.isValid());

		QTest::mouseClick(&graph, Qt::LeftButton, Qt::NoModifier, QPoint(8, 20));
		changes.clear();
		QTest::mouseClick(&graph, Qt::LeftButton, Qt::ShiftModifier, QPoint(0, 20));
		QCOMPARE(changes.size(), 1);
		QCOMPARE(changes.constFirst().at(0).toInt(), 0);
		QCOMPARE(changes.constFirst().at(1).toInt(), 55);

		changes.clear();
		QTest::mouseClick(&graph, Qt::LeftButton, Qt::ShiftModifier, QPoint(19, 20));
		QCOMPARE(changes.size(), 1);
		QCOMPARE(changes.constFirst().at(0).toInt(), 0);
		QCOMPARE(changes.constFirst().at(1).toInt(), graph.model()->length() - 1);
	}

	void plainClicksStayWithinGraphSamples()
	{
		Graph graph(nullptr, Graph::Style::LinearNonCyclic, 20, 40);
		graph.show();
		QSignalSpy changes(graph.model(), &graphModel::samplesChanged);
		QVERIFY(changes.isValid());
		const auto last = graph.model()->length() - 1;

		// a plain press on the left border computes a negative index, on the right border one past the end
		QTest::mouseClick(&graph, Qt::LeftButton, Qt::NoModifier, QPoint(0, 20));
		QCOMPARE(changes.size(), 1);
		QCOMPARE(changes.constFirst().at(0).toInt(), 0);
		QCOMPARE(changes.constFirst().at(1).toInt(), 0);

		changes.clear();
		QTest::mouseClick(&graph, Qt::LeftButton, Qt::NoModifier, QPoint(19, 20));
		QCOMPARE(changes.size(), 1);
		QCOMPARE(changes.constFirst().at(0).toInt(), last);
		QCOMPARE(changes.constFirst().at(1).toInt(), last);
	}

private:
	//! Selects every item of the format picker and checks the page is the one THAT ITEM carries.
	//! The first item visited is the one after the current one, so every selection changes the
	//! index and no page can survive from before the call. A failed check returns from this
	//! helper; the test it was called from is already failed.
	void verifyEveryFormatPage(ExportProjectDialog& dialog, QFormLayout* layout, QComboBox* format,
		const QString& when)
	{
		const int count = format->count();
		const int first = count > 0 ? (format->currentIndex() + 1) % count : 0;
		for (int n = 0; n < count; ++n)
		{
			const int i = (first + n) % count;
			format->setCurrentIndex(i);
			const auto chosen = static_cast<ProjectRenderer::ExportFileFormat>(format->itemData(i).toInt());
			const QStringList expected = expectedPageRows(chosen);
			QVERIFY2(!expected.isEmpty(),
				qPrintable(QStringLiteral("%1: item %2 carries no known format").arg(when).arg(i)));
			QCOMPARE(static_cast<int>(dialog.exportFormat()), static_cast<int>(chosen));
			const QStringList shown = pageRows(*layout);
			QVERIFY2(shown == expected,
				qPrintable(QStringLiteral("%1: item %2 carries format %3 but the page shows [%4], not [%5]")
					.arg(when).arg(i).arg(static_cast<int>(chosen))
					.arg(shown.join(QStringLiteral(", ")), expected.join(QStringLiteral(", ")))));
			QCOMPARE(layout->rowCount(), 1 + int(expected.size()));
		}
	}
};

QTEST_MAIN(ExportQualityControlsTest)
#include "ExportQualityControlsTest.moc"
