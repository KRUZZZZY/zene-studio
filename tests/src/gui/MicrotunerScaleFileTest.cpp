/*
 * MicrotunerScaleFileTest.cpp - the Microtuner dialog's own .scl file path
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
 * License along with this program (see COPYING); if not, write to
 * the Free Software Foundation, Inc., 51 Franklin Street,
 * Boston, MA 02110-1301 USA.
 *
 */

/*! The Microtuner dialog: its .scl file path and the geometry of its keymap range. A file
 *  that does not describe a scale - an empty one, or one that names a scale and never
 *  declares how many degrees it has - is REFUSED before the Song's scale is replaced or
 *  the session table is fed. The refused file used to clear the form and hand applyScale()
 *  an empty interval list, which built the 1/1 interval the apply code always starts with:
 *  a scale in which every key has the same pitch. A file that does describe a scale still
 *  loads. The lower-right keymap range must also fit the size hint the window is opened
 *  at, and each caption must fit the font it is painted in. */

#include <QtTest>

#include <cstddef>
#include <memory>

#include <QApplication>
#include <QCoreApplication>
#include <QFile>
#include <QFileDialog>
#include <QJsonObject>
#include <QGridLayout>
#include <QLayout>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTimer>

#include "ControlRegistry.h"
#include "DesignTokens.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "Keymap.h"
#include "LcdFloatSpinBox.h"
#include "LcdSpinBox.h"
#include "MainWindow.h"
#include "MicrotunerConfig.h"
#include "Scale.h"
#include "SessionTuning.h"
#include "Song.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! A .scl file, one line per entry.
bool writeScl(const QString& path, const QStringList& lines)
{
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) { return false; }
	for (const QString& line : lines) { file.write(line.toUtf8() + "\n"); }
	file.close();
	return true;
}

//! What the Song's first scale slot and the session table hold: the state a refused file
//! must not change.
struct ScaleState
{
	QString description;
	std::size_t intervals = 0;
	const Scale* fed = nullptr;

	bool operator==(const ScaleState& other) const
	{
		return description == other.description && intervals == other.intervals && fed == other.fed;
	}
};

ScaleState stateOfScaleZero()
{
	const auto scale = Engine::getSong()->getScale(0);
	ScaleState state;
	state.description = scale->getDescription();
	state.intervals = scale->getIntervals().size();
	state.fed = SessionTuning::instance()->scale().get();
	return state;
}

template <typename Widget>
Widget* accessibleChild(QWidget* parent, const QString& name)
{
	for (Widget* child : parent->findChildren<Widget*>())
	{
		if (child->accessibleName() == name) { return child; }
	}
	return nullptr;
}

QPushButton* applyScaleButton(QWidget* parent)
{
	for (QPushButton* button : parent->findChildren<QPushButton*>())
	{
		if (button->text() == QStringLiteral("Apply scale changes")) { return button; }
	}
	return nullptr;
}

void dismissValidationMessage(bool* dismissed)
{
	QTimer::singleShot(0, qApp, [dismissed] {
		auto* message = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
		if (message != nullptr)
		{
			*dismissed = true;
			message->accept();
		}
	});
}

//! The keymap column's Load button, named by the tooltip only it carries (both
//! columns have a button whose text is "Load").
QPushButton* keymapLoadButton(QWidget* parent)
{
	for (QPushButton* button : parent->findChildren<QPushButton*>())
	{
		if (button->toolTip() == QStringLiteral("Load key mapping definition from a file."))
		{
			return button;
		}
	}
	return nullptr;
}

//! Answers the next file dialog with @a path, naming it in the dialog's own
//! file-name field the way a person does (AafImportMenuTest's pattern): the
//! answer is armed before the click, so it runs inside the dialog's modal loop.
void answerNextFileDialog(const QString& path, int* answered, int triesLeft = 100)
{
	QTimer::singleShot(10, [path, answered, triesLeft] {
		if (auto* message = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
		{
			// applyKeymap() warns modally when the base key is unmapped - which is
			// exactly the pre-fix state this slot must FAIL in, not hang in.
			message->accept();
			answerNextFileDialog(path, answered, triesLeft);
			return;
		}
		auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
		if (dialog == nullptr)
		{
			if (triesLeft > 0) { answerNextFileDialog(path, answered, triesLeft - 1); }
			return;
		}
		if (auto* field = dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit")))
		{
			field->setText(path);
		}
		else
		{
			dialog->selectFile(path);
		}
		static_cast<QDialog*>(dialog)->accept();
		if (dialog->isVisible())
		{
			// accept() left the dialog open because no file was named: close it so the
			// caller fails on the count instead of waiting in the modal loop for ever.
			static_cast<QDialog*>(dialog)->done(QDialog::Rejected);
			return;
		}
		++*answered;
	});
}

//! Dismisses the modal warning applyKeymap() raises when the base key is
//! unmapped - the pre-fix state, where this slot must FAIL, not hang. Polled
//! on its own timer because that warning opens after the file dialog closes,
//! when the file-answering timer has already spent itself.
void dismissNextMessageBox(int triesLeft = 300)
{
	QTimer::singleShot(10, [triesLeft] {
		if (auto* message = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
		{
			message->accept();
		}
		if (triesLeft > 0) { dismissNextMessageBox(triesLeft - 1); }
	});
}

//! new-p10-395 evidence: ZENE_KBM_SENTINEL_SHOT=<png> renders @a config after
//! the load, through the product's own window.screenshot where this platform
//! names it active, else the widget's own grab() (offscreen keeps no active
//! window). Nothing is written unless the variable names a path.
bool saveKbmShotIfAsked(QWidget* config)
{
	const QString path = qEnvironmentVariable("ZENE_KBM_SENTINEL_SHOT");
	if (path.isEmpty()) { return true; }
	config->show();
	config->raise();
	config->activateWindow();
	QCoreApplication::processEvents();
	if (QApplication::activeWindow() == config)
	{
		const ControlResult taken = ControlRegistry::instance()->invoke(
			QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
		if (taken.ok)
		{
			qInfo().noquote() << "captured the Microtuner dialog with window.screenshot window=active:" << path;
			return true;
		}
	}
	qInfo().noquote() << "captured the Microtuner dialog with its own grab() (no active window here):" << path;
	return config->grab().save(path, "PNG");
}

} // namespace

class MicrotunerScaleFileTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		getGUI()->mainWindow()->show();
		m_config = new MicrotunerConfig();
	}

	void cleanupTestCase()
	{
		if (Engine::getSong() != nullptr) { Engine::destroy(); }
	}

	void anEmptyScaleFileIsRefused()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = dir.filePath(QStringLiteral("empty.scl"));
		QFile file(path);
		QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
		file.close();

		const ScaleState before = stateOfScaleZero();
		QString error;
		const bool loaded = m_config->loadScaleFile(path, &error);

		QVERIFY2(!loaded, "the empty .scl was accepted: it built a one-interval scale whose "
			"every key has the same pitch");
		QVERIFY2(!error.isEmpty(), "the refusal carried no reason");
		QCOMPARE(stateOfScaleZero(), before);
	}

	void aScaleFileWithoutADegreeCountIsRefused()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = dir.filePath(QStringLiteral("name-only.scl"));
		QVERIFY(writeScl(path, {QStringLiteral("a scale with no degree count")}));

		const ScaleState before = stateOfScaleZero();
		QString error;
		const bool loaded = m_config->loadScaleFile(path, &error);

		QVERIFY2(!loaded, "the .scl without a degree count was accepted: it built a "
			"one-interval scale whose every key has the same pitch");
		QVERIFY2(!error.isEmpty(), "the refusal carried no reason");
		QCOMPARE(stateOfScaleZero(), before);
	}

	void manualApplyRejectsInvalidIntervals()
	{
		QLineEdit* name = accessibleChild<QLineEdit>(m_config, QStringLiteral("Scale description"));
		QPlainTextEdit* intervals = accessibleChild<QPlainTextEdit>(m_config, QStringLiteral("Scale intervals"));
		QPushButton* apply = applyScaleButton(m_config);
		QVERIFY(name != nullptr);
		QVERIFY(intervals != nullptr);
		QVERIFY(apply != nullptr);

		for (const QString& invalid : {QStringLiteral("abc"), QStringLiteral("1000000.0")})
		{
			Song* song = Engine::getSong();
			QVERIFY(song != nullptr);
			const auto previousScale = song->getScale(0);
			const auto previousSessionScale = SessionTuning::instance()->scale();
			const ScaleState before = stateOfScaleZero();

			name->setText(QStringLiteral("invalid manual scale"));
			intervals->setPlainText(invalid);
			bool dismissed = false;
			dismissValidationMessage(&dismissed);
			apply->click();
			QCoreApplication::processEvents();
			const bool unchanged = stateOfScaleZero() == before;

			// Keep the next case independent when running against a build without the guard.
			song->setScale(0, std::const_pointer_cast<Scale>(previousScale));
			SessionTuning::instance()->feedScale(previousSessionScale, before.description);
			m_config->updateScaleForm();

			QVERIFY2(dismissed, "invalid manual input did not open the scale validation message");
			QVERIFY2(unchanged, "invalid manual input changed the Song scale or session scale");
		}
	}

	void aValidScaleFileStillLoads()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = dir.filePath(QStringLiteral("ji3.scl"));
		QVERIFY(writeScl(path, {QStringLiteral("! a just scale"), QStringLiteral("JI three"),
			QStringLiteral("3"), QStringLiteral("100.0"), QStringLiteral("200.0"),
			QStringLiteral("300.0")}));

		QString error;
		QVERIFY2(m_config->loadScaleFile(path, &error),
			qPrintable(QStringLiteral("a valid .scl was refused: %1").arg(error)));

		const auto scale = Engine::getSong()->getScale(0);
		QCOMPARE(scale->getDescription(), QStringLiteral("JI three"));
		// the 1/1 the apply code always starts with, plus the file's three degrees
		QCOMPARE(scale->getIntervals().size(), std::size_t{4});
		QVERIFY(SessionTuning::instance()->scale() != nullptr);
		QCOMPARE(SessionTuning::instance()->scale()->getDescription(), QStringLiteral("JI three"));
	}

	void keymapRangeControlsFitTheSizeHint()
	{
		// MainWindow sizes the window this dialog is created in from sizeHint(). The
		// hint used to be a fixed 300x400, smaller than the layout's own minimum, so
		// the lower-right keymap range was laid out past the right edge and clipped.
		const QSize hint = m_config->sizeHint();
		QVERIFY2(hint.isValid(), "the Microtuner has no initial size");

		auto* grid = qobject_cast<QGridLayout*>(m_config->layout());
		QVERIFY(grid != nullptr);
		const QSize minimum = grid->minimumSize();
		QVERIFY2(hint.width() >= minimum.width() && hint.height() >= minimum.height(),
			qPrintable(QStringLiteral("the Microtuner's size hint %1x%2 is below its layout minimum %3x%4")
				.arg(hint.width()).arg(hint.height())
				.arg(minimum.width()).arg(minimum.height())));

		m_config->resize(hint);
		m_config->layout()->activate();
		QLayoutItem* rangeItem = grid->itemAtPosition(5, 2);
		QVERIFY2(rangeItem != nullptr && rangeItem->layout() != nullptr,
			"the keymap range controls are not in the expected lower-right cell");
		QLayout* range = rangeItem->layout();
		QCOMPARE(range->count(), 5);

		const QRect contents = m_config->contentsRect();
		QStringList outside;
		for (int i = 0; i < range->count(); ++i)
		{
			QWidget* control = range->itemAt(i)->widget();
			QVERIFY(control != nullptr);
			const QRect rect(control->mapTo(m_config, QPoint(0, 0)), control->size());
			if (!contents.contains(rect))
			{
				outside << QStringLiteral("%1 at %2,%3 %4x%5")
					.arg(i).arg(rect.x()).arg(rect.y()).arg(rect.width()).arg(rect.height());
			}
		}
		QVERIFY2(outside.isEmpty(),
			qPrintable(QStringLiteral("keymap range controls lie outside the %1x%2 dialog "
				"(contents %3x%4): %5")
				.arg(hint.width()).arg(hint.height())
				.arg(contents.width()).arg(contents.height())
				.arg(outside.join(QStringLiteral(", ")))));
	}

	void keymapLabelsReserveTheirFontMetrics()
	{
		// The range's captions are painted in the interface font below each field. The
		// controls must reserve that caption's width and line height: "BASE NOTE FREQ"
		// used to be drawn wider than its control and clipped at both edges.
		auto* grid = qobject_cast<QGridLayout*>(m_config->layout());
		QVERIFY(grid != nullptr);
		QLayoutItem* rangeItem = grid->itemAtPosition(5, 2);
		QVERIFY(rangeItem != nullptr && rangeItem->layout() != nullptr);
		QLayout* range = rangeItem->layout();
		const QStringList labels{QStringLiteral("FIRST"), QStringLiteral("LAST"),
			QStringLiteral("MIDDLE"), QStringLiteral("BASE N."), QStringLiteral("BASE NOTE FREQ")};
		QCOMPARE(range->count(), labels.size());

		const QFontMetrics caption(tokens::font(tokens::TextRole::Caption));
		QStringList clipped;
		for (int i = 0; i < range->count(); ++i)
		{
			QWidget* control = range->itemAt(i)->widget();
			QVERIFY(control != nullptr);
			int fieldHeight = 0;
			if (auto* lcd = qobject_cast<LcdSpinBox*>(control)) { fieldHeight = lcd->cellHeight(); }
			else if (qobject_cast<LcdFloatSpinBox*>(control) != nullptr) { fieldHeight = tokens::size::target; }
			else { QFAIL("unexpected control in the keymap range"); }

			const QSize needed(caption.horizontalAdvance(labels[i]), fieldHeight + caption.height());
			if (control->width() < needed.width() || control->height() < needed.height())
			{
				clipped << QStringLiteral("%1 needs %2x%3, control is %4x%5")
					.arg(labels[i]).arg(needed.width()).arg(needed.height())
					.arg(control->width()).arg(control->height());
			}
		}
		QVERIFY2(clipped.isEmpty(), qPrintable(clipped.join(QStringLiteral("; "))));
	}

	//! new-p10-395 (dialog sibling): the Microtuner dialog's own .kbm loader fed
	//! the -1 bounds straight into spin models ranged 0..127, so a -1 last key
	//! collapsed to 0 and the applied keymap mapped only key 0. Driven the way
	//! a person drives it: the keymap Load button, the file dialog answered
	//! with a file whose first and last bounds are both -1.
	void aKeymapFileWithSentinelBoundsLoadsAsTheFullRange()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QStringList lines{QStringLiteral("! sentinel bounds"), QStringLiteral("12"),
			QStringLiteral("-1"), QStringLiteral("-1"), QStringLiteral("60"),
			QStringLiteral("69"), QStringLiteral("440.0"), QStringLiteral("12")};
		for (int degree = 0; degree < 12; ++degree)
		{
			lines.append(QString::number(degree));
		}
		const QString path = dir.filePath(QStringLiteral("sentinel-bounds.kbm"));
		QVERIFY(writeScl(path, lines));

		QPushButton* load = keymapLoadButton(m_config);
		QVERIFY(load != nullptr);
		int answered = 0;
		dismissNextMessageBox();
		answerNextFileDialog(path, &answered);
		load->click();
		QCOMPARE(answered, 1);

		const auto keymap = Engine::getSong()->getKeymap(0);
		QVERIFY(keymap != nullptr);
		QCOMPARE(keymap->getFirstKey(), 0);
		QCOMPARE(keymap->getLastKey(), NumKeys - 1);
		QVERIFY2(keymap->getDegree(NumKeys - 1) != -1,
			"the top key is unmapped: the -1 last bound collapsed to key 0");
		QVERIFY2(saveKbmShotIfAsked(m_config), "the sentinel screenshot could not be written");
	}

	void zLoadingScaleWithoutSongReportsFailureAndPreservesForm()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = dir.filePath(QStringLiteral("ji3.scl"));
		QVERIFY(writeScl(path, {QStringLiteral("JI three"), QStringLiteral("3"),
			QStringLiteral("100.0"), QStringLiteral("200.0"), QStringLiteral("300.0")}));

		QLineEdit* name = accessibleChild<QLineEdit>(m_config, QStringLiteral("Scale description"));
		QPlainTextEdit* intervals = accessibleChild<QPlainTextEdit>(m_config, QStringLiteral("Scale intervals"));
		QVERIFY(name != nullptr);
		QVERIFY(intervals != nullptr);
		const QString previousName = name->text();
		const QString previousIntervals = intervals->toPlainText();
		Engine::destroy();
		QVERIFY(Engine::getSong() == nullptr);

		QString error;
		const bool loaded = m_config->loadScaleFile(path, &error);
		const bool formPreserved = name->text() == previousName && intervals->toPlainText() == previousIntervals;

		QVERIFY2(!loaded, "a scale was applied without an active Song");
		QVERIFY2(!error.isEmpty(), "the failed application carried no reason");
		QVERIFY2(formPreserved, "the failed application replaced the scale form");
	}

private:
	QTemporaryDir m_home;
	MicrotunerConfig* m_config = nullptr;
};

QTEST_MAIN(MicrotunerScaleFileTest)
#include "MicrotunerScaleFileTest.moc"
