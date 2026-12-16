/*
 * WasmEffectControlDialogLifetimeTest.cpp - the WASM status dialog does not outlive its controls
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
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

/*! cluster new-p9-543: WasmEffectControlDialog stores the WasmEffectControls it reads as a raw
 *  pointer and starts a 500 ms QTimer that calls refreshStatus(), which dereferences it. The
 *  dialog is NOT owned by the controls (the effect owns them; the window owns the dialog), so
 *  nothing in the dialog itself is destroyed when the effect and its controls go - a later tick
 *  reads freed memory.
 *
 *  This regression drives the shipping dialog source: it creates the dialog through the
 *  product's own WasmEffectControls::createView(), then destroys the controls and checks the
 *  status timer is stopped. Before the fix the timer keeps running against the destroyed
 *  object (the assertion fails); with the fix the dialog lets go of it.
 *
 *  The controls' module-hosting half needs the wasmtime C API, which this build tree does not
 *  have (WANT_WASM=OFF), so the test supplies the controls' non-hosting definitions itself -
 *  the same parameter models parented to the controls the shipping constructor makes. The
 *  dialog under test is the unmodified product source. */

#include <QtTest>

#include <QPointer>
#include <QTimer>

#include "Effect.h"
#include "GuiTestApplication.h"
#include "WasmEffectControlDialog.h"
#include "WasmEffectControls.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! A real Effect for the base EffectControls: EffectControlDialog's constructor reads effect()->displayName().
class ProbeEffect : public Effect
{
public:
	ProbeEffect() : Effect(&descriptor(), nullptr, nullptr) {}

	EffectControls* controls() override { return nullptr; }

	static const Plugin::Descriptor& descriptor()
	{
		static const Plugin::Descriptor value{
			"wasmdialogprobe", "Wasm dialog probe", "A device the dialog lifetime test stands on",
			"Zene Studio contributors", 0x0100, Plugin::Type::Effect, nullptr, nullptr, nullptr};
		return value;
	}

protected:
	ProcessStatus processImpl(SampleFrame*, const f_cnt_t) override { return ProcessStatus::Continue; }
};

//! The effect the stand-in controls are parented to while a test runs.
ProbeEffect* g_probeEffect = nullptr;

} // namespace

// The controls' hosting half (WasmEffectControls.cpp) is not compiled here: it needs the
// wasmtime C API. These definitions keep the class's real interface and its real parameter
// models so the dialog under test is exercised exactly as the product creates it.
WasmEffectControls::WasmEffectControls(WasmEffect*) :
	EffectControls(g_probeEffect)
{
	m_effect = nullptr;
	for (int i = 0; i < paramCount; ++i)
	{
		m_params[i] = new FloatModel(0.5f, 0.0f, 1.0f, 0.001f, this, tr("Param %1").arg(i + 1));
	}
}

FloatModel* WasmEffectControls::paramModel(int index)
{
	if (index < 0 || index >= paramCount) { return nullptr; }
	return m_params[index];
}

float WasmEffectControls::paramValue(int index) const
{
	if (index < 0 || index >= paramCount) { return 0.0f; }
	return m_params[index]->value();
}

bool WasmEffectControls::isModuleLoaded() const
{
	return !m_modulePath.isEmpty();
}

bool WasmEffectControls::loadModule(const QString& path)
{
	m_modulePath = path;
	return true;
}

QString WasmEffectControls::statusText() const
{
	return QStringLiteral("stand-in status");
}

void WasmEffectControls::saveSettings(QDomDocument&, QDomElement& parent)
{
	parent.setAttribute(QStringLiteral("module"), m_modulePath);
}

void WasmEffectControls::loadSettings(const QDomElement& element)
{
	m_modulePath = element.attribute(QStringLiteral("module"));
}

class WasmEffectControlDialogLifetimeTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		m_probeEffect = new ProbeEffect;
		g_probeEffect = m_probeEffect;
	}

	void cleanupTestCase()
	{
		g_probeEffect = nullptr;
		delete m_probeEffect;
		m_probeEffect = nullptr;
		Engine::destroy();
	}

	/*! The dialog is showing when its controls are destroyed (the effect was removed while the
	 *  window stayed): its status timer must be stopped before it can tick again. */
	void destroyingControlsStopsTheStatusTimer()
	{
		auto* controls = new WasmEffectControls(nullptr);
		QPointer<WasmEffectControlDialog> dialog =
			qobject_cast<WasmEffectControlDialog*>(controls->createView());
		QVERIFY2(dialog != nullptr, "the controls created no dialog");
		auto* timer = dialog->findChild<QTimer*>();
		QVERIFY2(timer != nullptr, "the dialog has no status timer");
		QVERIFY2(timer->isActive(), "the status timer was not running to begin with");

		delete controls;

		// Read the verdict while the dialog still exists (without the fix it is still alive),
		// then release it so the failed run leaves nothing behind.
		const bool stopped = !timer->isActive();
		delete dialog.data();

		QVERIFY2(stopped, "the status timer still runs after the controls it reads were destroyed");
	}

	/*! The ordinary order - the window goes first - must stay quiet: the lifetime link must not
	 *  call into a dialog that is already gone. */
	void aDialogDestroyedBeforeItsControlsLeavesThemAlone()
	{
		auto* controls = new WasmEffectControls(nullptr);
		QPointer<WasmEffectControlDialog> dialog =
			qobject_cast<WasmEffectControlDialog*>(controls->createView());
		QVERIFY2(dialog != nullptr, "the controls created no dialog");
		delete dialog.data();
		delete controls;
	}

private:
	QTemporaryDir m_home;
	ProbeEffect* m_probeEffect = nullptr;
};

QTEST_MAIN(WasmEffectControlDialogLifetimeTest)
#include "WasmEffectControlDialogLifetimeTest.moc"
