/*
 * ClapEffectPrepareErrorTest.h - a plug-in that loads but refuses activate() must say so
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

// Definitions split from ClapEffectIntegrationTest.cpp (included there, inside namespace lmms).

namespace
{

//! The effect's prepare error, when the build has one. A ClapEffect without prepareError() yields a
//! sentinel that names no activation failure, so the assertions below fail instead of not compiling.
template <typename Effect> QString prepareErrorOf(Effect* effect)
{
	if constexpr (requires { effect->prepareError(); }) { return effect->prepareError(); }
	else { return QStringLiteral("<ClapEffect has no prepareError()>"); }
}

//! What the effect, its saved chain and its control dialog said at one moment.
struct PrepareSnapshot
{
	bool loaded = false;
	bool prepared = false;
	QString error;
	QString unavailable;
	bool stateSaved = false;
	bool labelFound = false;
	bool labelHidden = true;
	QString labelText;
	bool polled = true;
};

//! True when the chain writes a "clap" element with the plug-in's "state" child: the live controls
//! saved themselves, this is not the preserved-XML placeholder of a plug-in that is gone.
bool chainSavesLiveState(EffectChain& chain)
{
	QDomDocument doc;
	QDomElement root = doc.createElement(QStringLiteral("chain"));
	doc.appendChild(root);
	chain.saveSettings(doc, root);
	const QDomElement clap = root.elementsByTagName(QStringLiteral("clap")).at(0).toElement();
	return !clap.isNull() && !clap.firstChildElement(QStringLiteral("state")).isNull();
}

void snapshotEffect(ClapEffect* effect, EffectChain& chain, PrepareSnapshot& snapshot)
{
	snapshot.loaded = effect->plugin()->isLoaded();
	snapshot.prepared = effect->plugin()->isPrepared();
	snapshot.error = prepareErrorOf(effect);
	snapshot.unavailable = effect->unavailableReason();
	snapshot.stateSaved = chainSavesLiveState(chain);
}

void snapshotLabel(const QWidget* dialog, PrepareSnapshot& snapshot)
{
	const auto* label = dialog->findChild<QLabel*>(QStringLiteral("clapPrepareStatus"));
	snapshot.labelFound = label != nullptr;
	snapshot.labelHidden = label == nullptr || label->isHidden();
	snapshot.labelText = label != nullptr ? label->text() : QString{};
}

//! Empty when the refused effect looks as it should; otherwise the first thing that is wrong.
QString refusalProblem(const PrepareSnapshot& s)
{
	if (!s.loaded) { return QStringLiteral("the module did not load"); }
	if (s.prepared) { return QStringLiteral("the plug-in refused activate() yet the effect is prepared"); }
	if (s.error.isEmpty()) { return QStringLiteral("the refused activation left no prepare error"); }
	if (!s.error.contains(QStringLiteral("activate() failed")))
	{
		return QStringLiteral("the prepare error does not name the failed activate(): '%1'").arg(s.error);
	}
	if (!s.unavailable.isEmpty()) { return QStringLiteral("the effect is reported unavailable: '%1'").arg(s.unavailable); }
	if (!s.stateSaved) { return QStringLiteral("the chain did not save the effect's live clap state"); }
	return {};
}

//! Empty when the control dialog shows the prepare error; otherwise the first thing that is wrong.
QString labelProblem(const PrepareSnapshot& s)
{
	if (!s.labelFound) { return QStringLiteral("the dialog has no 'clapPrepareStatus' label"); }
	if (s.labelHidden) { return QStringLiteral("the 'clapPrepareStatus' label is hidden while the activation is refused"); }
	if (!s.labelText.contains(QStringLiteral("activate() failed")))
	{
		return QStringLiteral("the status label does not show the error: '%1'").arg(s.labelText);
	}
	return {};
}

//! Empty when the effect has recovered after the plug-in agreed to activate; otherwise what is wrong.
QString recoveryProblem(const PrepareSnapshot& s)
{
	if (!s.polled) { return QStringLiteral("the controls' poll slot could not be invoked"); }
	if (!s.prepared) { return QStringLiteral("reprepare() did not prepare the plug-in"); }
	if (!s.error.isEmpty()) { return QStringLiteral("the prepare error was not cleared: '%1'").arg(s.error); }
	if (!s.labelHidden) { return QStringLiteral("the status label still shows: '%1'").arg(s.labelText); }
	return {};
}

} // namespace

/*! cluster new-p17-248: a plug-in that loads but refuses clap_plugin.activate() used to look fine - the
 *  effect ignored the prepare result. It must stay loaded (the chain keeps saving its live state) and
 *  say why it is not processing: prepareError(), and a status label in its control dialog. A later
 *  successful reprepare() clears both. */
void ClapEffectIntegrationTest::testARefusedActivationIsReportedInTheEffectsStatus()
{
	qputenv("CLAP_TEST_GAIN_REFUSE_ACTIVATE", "1");
	EffectChain& master = Engine::mixer()->mixerChannel(0)->m_fxChain;
	const auto key = makeKey();
	auto* effect = new ClapEffect{&master, &key};
	qunsetenv("CLAP_TEST_GAIN_REFUSE_ACTIVATE");  // only the construction above needs the refusal
	master.appendEffect(effect);
	PrepareSnapshot refused;
	snapshotEffect(effect, master, refused);

	ControlRegistry::setReady(true);
	const bool headless = ControlRegistry::instance()->isHeadless();
	ControlRegistry::instance()->setHeadless(false);  // the offscreen platform is a display
	QWidget parent;
	gui::EffectControlDialog* dialog = effect->controls()->createView();
	dialog->setParent(&parent);
	snapshotLabel(dialog, refused);

	PrepareSnapshot recovered;
	effect->reprepare();
	recovered.polled = QMetaObject::invokeMethod(effect->controls(), "poll");
	snapshotEffect(effect, master, recovered);
	snapshotLabel(dialog, recovered);

	ControlRegistry::instance()->setHeadless(headless);
	ControlRegistry::setReady(false);
	master.removeEffect(effect);
	delete effect;
	const QString refusal = refusalProblem(refused);
	QVERIFY2(refusal.isEmpty(), qPrintable(refusal));
	const QString shown = labelProblem(refused);
	QVERIFY2(shown.isEmpty(), qPrintable(shown));
	const QString recovery = recoveryProblem(recovered);
	QVERIFY2(recovery.isEmpty(), qPrintable(recovery));
}
