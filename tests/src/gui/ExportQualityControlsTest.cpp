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
 *  combos start at the current selection, and choosing sets it through export.set_dither /
 *  export.set_src_quality - what export.get_settings reports and what the next render's
 *  OutputSettings inherits (ExportRenderSettings). */

#include <QtTest>

#include <limits>

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>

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
		const QJsonObject settings = ControlRegistry::instance()->invoke(QStringLiteral("export.get_settings"), QJsonObject{}).result;
		QCOMPARE(settings.value(QStringLiteral("dither_mode")).toString(), QStringLiteral("noise_shaped"));
		QCOMPARE(settings.value(QStringLiteral("src_quality")).toString(), QStringLiteral("sinc_best"));

		// The next render's settings, built the way the dialog builds them, inherit the choice.
		const OutputSettings next(44100, 160, OutputSettings::BitDepth::Depth16Bit);
		QCOMPARE(next.ditherMode(), ExportRenderSettings::ditherMode());
		QVERIFY(next.dither());

		// A second dialog opens on the selection, not on the defaults.
		ExportProjectDialog again(QStringLiteral("/tmp/unused.wav"), ExportProjectDialog::Mode::ExportProject);
		QCOMPARE(comboNamed(again, QStringLiteral("Resampling"))->currentData().toString(), QStringLiteral("sinc_best"));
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
};

QTEST_MAIN(ExportQualityControlsTest)
#include "ExportQualityControlsTest.moc"
