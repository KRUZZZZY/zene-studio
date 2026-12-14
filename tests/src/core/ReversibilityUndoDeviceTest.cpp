/*
 * ReversibilityUndoDeviceTest.cpp - the DEVICE half of the SPEC A16 undo proofs:
 *                                   plugin.bypass, plugin.unload and the
 *                                   device-state restore, each applied, undone
 *                                   and read back against the pre-command state.
 *
 * These cases were moved here unchanged from ReversibilityUndoTest.cpp to keep
 * that file under the file-length ratchet. They share its fixture (the same
 * initTestCase/cleanupTestCase) and its contract: every case here SKIPs on a
 * build that exposes no loadable effect, exactly as before the move.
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
 */

#include <QtTest>

#include <memory>

#include <QDomDocument>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QVector>

#include "AudioEngine.h"
#include "ControlDeviceSupport.h"
#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "ControlStructuralSupport.h"
#include "ControlVocabulary.h"
#include "Effect.h"
#include "EffectControls.h"
#include "EffectChain.h"
#include "Engine.h"
#include "Plugin.h"
#include "ProjectJournal.h"
#include "ReversibilityTestSupport.h"

using namespace lmms;
using namespace revtest;

namespace
{

Plugin::Descriptor oversizedSnapshotTestDescriptor{
	"oversized-snapshot-test", "Oversized snapshot test", "", "", 1,
	Plugin::Type::Effect, nullptr, nullptr, nullptr};

class OversizedSnapshotTestControls final : public EffectControls
{
public:
	explicit OversizedSnapshotTestControls(Effect* effect) : EffectControls(effect) {}

	QString nodeName() const override { return QStringLiteral("OversizedSnapshotTestControls"); }
	gui::EffectControlDialog* createView() override { return nullptr; }
	int controlCount() override { return 0; }

protected:
	void saveSettings(QDomDocument&, QDomElement&) override {}
	void loadSettings(const QDomElement&) override {}
};

class OversizedSnapshotTestEffect final : public Effect
{
public:
	explicit OversizedSnapshotTestEffect(Model* parent) :
		Effect(&oversizedSnapshotTestDescriptor, parent, nullptr), m_controls(this) {}

	EffectControls* controls() override { return &m_controls; }

	void saveSettings(QDomDocument& doc, QDomElement& element) override
	{
		Effect::saveSettings(doc, element);
		element.setAttribute(QStringLiteral("payload"), QString(65537, QLatin1Char('x')));
	}

protected:
	ProcessStatus processImpl(SampleFrame*, f_cnt_t) override { return ProcessStatus::Continue; }

private:
	OversizedSnapshotTestControls m_controls;
};

/*! A real Effect, built here rather than LOADED from the device catalogue.
 *
 *  plugin.bypass addresses an Effect by its `fx-<n>` id and calls
 *  setEnabled()/isEnabled() on it (ControlCommandsPlugin.cpp's
 *  registerPluginBypass), so the catalogue is not involved - only the chain and
 *  the id. This build exposes no loadable built-in effect (the device modules
 *  are found through LMMS_PLUGIN_DIR, which these tests must not export), so
 *  firstLoadableEffect() is empty here and every slot built on it SKIPs. The
 *  enabled flag is the whole subject of the case below, and this effect owns one
 *  exactly as a loaded device does.
 */
class RevtestBypassEffect : public Effect
{
public:
	RevtestBypassEffect(Model* parent) : Effect{&s_descriptor, parent, nullptr} {}

	EffectControls* controls() override { return nullptr; }

protected:
	ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override
	{
		(void)buf;
		(void)frames;
		return ProcessStatus::Continue;
	}

private:
	static const Plugin::Descriptor s_descriptor;
};

const Plugin::Descriptor RevtestBypassEffect::s_descriptor
{
	"revtestbypasseffect",
	"ReversibilityUndoTest bypass flag effect",
	"A pass-through effect whose only state is the enabled flag plugin.bypass drives",
	"LMMS",
	0x0100,
	Plugin::Type::Effect,
	nullptr,
	nullptr,
	nullptr
};

//! How many transactions the registry has recorded so far.
int transactionCount()
{
	return run(QStringLiteral("control.transactions")).result.value(QStringLiteral("count")).toInt();
}

//! The args of one plugin.bypass call on @a fx of @a target.
QJsonObject bypassArgs(const QString& target, const QString& fx, bool bypass)
{
	return {{QStringLiteral("target"), target}, {QStringLiteral("plugin"), fx},
		{QStringLiteral("bypass"), bypass}};
}

} // namespace

class ReversibilityUndoDeviceTest : public QObject
{
	Q_OBJECT
private slots:

	void initTestCase()
	{
		// The built-in device modules live in the build tree, and the plugin
		// factory finds them through LMMS_PLUGIN_DIR - the same setup
		// ControlDeviceCatalogueTest uses, because the device commands these
		// tests exercise (plugin.load/param_set/bypass, automation.add_point)
		// need a real device to drive.
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! The device commands: bypass and param_set are model checkpoints, and a
	//! state load is an action step that restores the captured XML.
	void deviceCommandsUndoToTheirPreCommandState()
	{
		const QString device = firstLoadableEffect();
		if (device.isEmpty()) { QSKIP("this build exposes no loadable built-in effect"); }
		const QString track = addInstrumentTrack();
		if (track.isEmpty()) { QSKIP("this build exposes no loadable built-in instrument"); }

		const ControlResult loaded = run(QStringLiteral("plugin.load"),
			{{QStringLiteral("target"), track}, {QStringLiteral("device"), device}});
		QVERIFY2(loaded.ok, qPrintable(loaded.errorMessage));
		QCOMPARE(loaded.result.value(QStringLiteral("kind")).toString(), QStringLiteral("effect"));
		const QString fx = loaded.result.value(QStringLiteral("id")).toString();
		const int devicesAfterLoad = deviceCount(track);

		QVERIFY(run(QStringLiteral("plugin.bypass"),
			{{QStringLiteral("target"), track}, {QStringLiteral("plugin"), fx},
				{QStringLiteral("bypass"), true}}).ok);
		QVERIFY(!deviceEnabled(track, fx));
		REV_UNDO_OR_FAIL();
		QVERIFY(deviceEnabled(track, fx));

		// The param write is only meaningful when the device exposes one.
		const QJsonArray parameters = deviceParameters(track, fx);
		if (parameters.isEmpty()) { QSKIP("the loaded effect exposes no parameter"); }
		const QJsonObject parameter = parameters.first().toObject();
		const double previous = parameter.value(QStringLiteral("value")).toDouble();
		const double wanted = parameter.value(QStringLiteral("min")).toDouble() != previous
			? parameter.value(QStringLiteral("min")).toDouble()
			: parameter.value(QStringLiteral("max")).toDouble();
		QVERIFY(run(QStringLiteral("plugin.param_set"),
			{{QStringLiteral("target"), track}, {QStringLiteral("plugin"), fx},
				{QStringLiteral("index"), parameter.value(QStringLiteral("index")).toInt()},
				{QStringLiteral("value"), wanted}}).ok);
		QCOMPARE(deviceParameterValue(track, fx, parameter.value(QStringLiteral("index")).toInt()), wanted);
		REV_UNDO_OR_FAIL();
		QCOMPARE(deviceParameterValue(track, fx, parameter.value(QStringLiteral("index")).toInt()), previous);

		// The append itself is one step: undo unloads the device it created.
		QCOMPARE(deviceCount(track), devicesAfterLoad);
		const QJsonObject loadTx = stateOf(QStringLiteral("plugin.load"));
		QCOMPARE(loadTx.value(QStringLiteral("reversible")).toBool(), true);

		// ... and the state load restores the settings it replaced.
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString file = dir.path() + QStringLiteral("/state.xml");
		QVERIFY(run(QStringLiteral("plugin.state_save"),
			{{QStringLiteral("target"), track}, {QStringLiteral("plugin"), fx},
				{QStringLiteral("path"), file}}).ok);
		QVERIFY(QFileInfo::exists(file));
		QVERIFY(run(QStringLiteral("plugin.param_set"),
			{{QStringLiteral("target"), track}, {QStringLiteral("plugin"), fx},
				{QStringLiteral("index"), parameter.value(QStringLiteral("index")).toInt()},
				{QStringLiteral("value"), wanted}}).ok);
		QCOMPARE(deviceParameterValue(track, fx, parameter.value(QStringLiteral("index")).toInt()), wanted);
		QVERIFY(run(QStringLiteral("plugin.state_load"),
			{{QStringLiteral("target"), track}, {QStringLiteral("plugin"), fx},
				{QStringLiteral("path"), file}}).ok);
		QCOMPARE(deviceParameterValue(track, fx, parameter.value(QStringLiteral("index")).toInt()), previous);
		REV_UNDO_OR_FAIL();
		QCOMPARE(deviceParameterValue(track, fx, parameter.value(QStringLiteral("index")).toInt()), wanted);
	}


	/*! Luna cluster 4865: plugin.bypass's recorded INVERSE must be replayable, and
	 *  replaying it must restore the state the command found.
	 *
	 *  The two flags have OPPOSITE meanings and the inverse had them the wrong way
	 *  round: the handler applies `setEnabled(!bypass)`, but the inverse stored
	 *  `previouslyEnabled` AS the `bypass` argument. So an effect that was enabled
	 *  and got bypassed recorded an inverse that bypasses it again, and one that
	 *  was disabled recorded an inverse that leaves it enabled - the inverse
	 *  re-applied the change instead of undoing it. control.undo never noticed,
	 *  because this command's record is journal-class (an Effect enabled-model
	 *  checkpoint) and undoes through the ProjectJournal, not through these
	 *  args: the payload was only ever wrong for a caller that FOLLOWS it, which
	 *  is exactly what `__transaction.inverse` promises a caller it can.
	 */
	void theBypassInverseReplaysToTheStateBeforeTheCommand()
	{
		const QString track = addTrack(QStringLiteral("instrument"));
		QVERIFY2(!track.isEmpty(), "track.add refused: this case cannot be measured");
		ControlTarget target;
		ControlResult error;
		QVERIFY2(resolveControlTarget(track, &target, &error),
			qPrintable(error.errorMessage));
		Effect* effect = new RevtestBypassEffect(target.chain);
		target.chain->appendEffect(effect);
		const QString fx = control::effectId(effect->id());

		// (a) An ENABLED effect, bypassed: the inverse must re-enable it.
		QVERIFY(effect->isEnabled());
		const ControlResult bypassed = run(QStringLiteral("plugin.bypass"),
			{{QStringLiteral("target"), track}, {QStringLiteral("plugin"), fx},
				{QStringLiteral("bypass"), true}});
		QVERIFY2(bypassed.ok, qPrintable(bypassed.errorMessage));
		QVERIFY(!effect->isEnabled());

		const QJsonObject inverse = stateOf(QStringLiteral("plugin.bypass"))
			.value(QStringLiteral("inverse")).toObject();
		QCOMPARE(inverse.value(QStringLiteral("op")).toString(), QStringLiteral("plugin.bypass"));
		const QJsonObject inverseArgs = inverse.value(QStringLiteral("args")).toObject();
		QVERIFY2(!inverseArgs.isEmpty(), "plugin.bypass recorded an inverse with no args");
		QVERIFY2(inverseArgs.value(QStringLiteral("bypass")).toBool() == false,
			"the inverse of bypassing an enabled effect asks to bypass it AGAIN "
			"(bypass=true re-applies the change instead of undoing it)");
		QVERIFY2(run(inverse.value(QStringLiteral("op")).toString(), inverseArgs).ok,
			"the recorded inverse is not replayable");
		QVERIFY2(effect->isEnabled(),
			"replaying the recorded inverse did not put the effect back in the state "
			"plugin.bypass found it in");

		// (b) The other direction: un-bypassing a DISABLED effect records an inverse
		// that bypasses it again, and the replay puts it back to disabled. The
		// effect is disabled first on purpose - (a) left it enabled, and running
		// bypass=false from there is a no-op that records nothing about the disabled
		// state this half is about.
		QVERIFY2(run(QStringLiteral("plugin.bypass"),
			{{QStringLiteral("target"), track}, {QStringLiteral("plugin"), fx},
				{QStringLiteral("bypass"), true}}).ok, "probe (b)");
		QVERIFY(!effect->isEnabled());
		QVERIFY(run(QStringLiteral("plugin.bypass"),
			{{QStringLiteral("target"), track}, {QStringLiteral("plugin"), fx},
				{QStringLiteral("bypass"), false}}).ok);
		QVERIFY(effect->isEnabled());
		const QJsonObject undoArgs = stateOf(QStringLiteral("plugin.bypass"))
			.value(QStringLiteral("inverse")).toObject().value(QStringLiteral("args")).toObject();
		QVERIFY2(undoArgs.value(QStringLiteral("bypass")).toBool() == true,
			"the inverse of un-bypassing a disabled effect asks to un-bypass it AGAIN "
			"(bypass=false leaves the effect enabled instead of restoring it disabled)");
		QVERIFY(run(QStringLiteral("plugin.bypass"), undoArgs).ok);
		QVERIFY2(!effect->isEnabled(),
			"replaying the second inverse did not restore the disabled state");

		target.chain->removeEffect(effect);
		effect->deleteLater();
	}


	/*! BUG-CTL-1 (SPEC A16): the undo of plugin.unload must NOT report success when
	 *  the recreated device could not be given its captured settings. Before the fix
	 *  recreateEffectFromState() discarded controlRestoreEffectState()'s result, so
	 *  the undo answered `undone: true` over a device sitting at its DEFAULTS.
	 *
	 *  Cluster 5281: the undo exercised here is the step plugin.unload ITSELF
	 *  recorded. The earlier shape pushed a separate structural step after the
	 *  command and undid that instead, so a command inverse that reported success
	 *  over a failed restore was never run - and the assertion could not see it.
	 *
	 *  The refusal is injected where the PRODUCTION recorded step reaches it: the
	 *  attach half of the rebuild registers the recreated device's automation
	 *  models, and the audio engine's own test seam refuses that registration. A
	 *  document the device refuses is NOT usable for this: a captured document is
	 *  always restorable by the same engine, so plugin.unload's step cannot fail
	 *  that way.
	 */
	void unloadUndoRefusesWhenTheDeviceCannotBeRestored()
	{
		const QString device = firstLoadableEffect();
		if (device.isEmpty()) { QSKIP("this build exposes no loadable built-in effect"); }
		const QString track = addInstrumentTrack();
		if (track.isEmpty()) { QSKIP("this build exposes no loadable built-in instrument"); }
		ControlTarget target; ControlResult error;
		QVERIFY2(resolveControlTarget(track, &target, &error), qPrintable(error.errorMessage));

		const ControlResult loaded = run(QStringLiteral("plugin.load"),
			{{QStringLiteral("target"), track}, {QStringLiteral("device"), device}});
		QVERIFY2(loaded.ok, qPrintable(loaded.errorMessage));
		const QString fx = loaded.result.value(QStringLiteral("id")).toString();
		const QString pluginName = loaded.result.value(QStringLiteral("plugin")).toString();

		// A non-default setting, so "the device came back" means its SETTINGS came
		// back, not merely that an instance with the same name is in the chain.
		const int parameter = firstParameterIndexOfType(track, fx, QStringLiteral("number"));
		QVERIFY2(parameter >= 0, "the loaded effect exposes no numeric parameter");
		const double previous = deviceParameterValue(track, fx, parameter);
		const QJsonObject parameterJson = deviceParameters(track, fx).at(parameter).toObject();
		const double wanted = parameterJson.value(QStringLiteral("min")).toDouble() != previous
			? parameterJson.value(QStringLiteral("min")).toDouble()
			: parameterJson.value(QStringLiteral("max")).toDouble();
		QVERIFY(run(QStringLiteral("plugin.param_set"),
			{{QStringLiteral("target"), track}, {QStringLiteral("plugin"), fx},
				{QStringLiteral("index"), parameter}, {QStringLiteral("value"), wanted}}).ok);

		// The happy path is untouched: the COMMAND's own recorded step puts the
		// device back, with the setting it carried when it was removed.
		QVERIFY(run(QStringLiteral("plugin.unload"),
			{{QStringLiteral("target"), track}, {QStringLiteral("plugin"), fx}}).ok);
		QCOMPARE(deviceCount(track), 0);
		const ControlResult happy = run(QStringLiteral("control.undo"));
		QVERIFY2(happy.ok, qPrintable(happy.errorMessage));
		QCOMPARE(happy.result.value(QStringLiteral("undone_command")).toString(),
			QStringLiteral("plugin.unload"));
		QCOMPARE(deviceCount(track), 1);
		const QString restored = deviceIdAt(track, 0);
		QVERIFY2(!restored.isEmpty(), "the undo rebuilt no device");
		QCOMPARE(deviceEntry(track, restored).value(QStringLiteral("plugin")).toString(), pluginName);
		QCOMPARE(deviceParameterValue(track, restored, parameter), wanted);

		// Remove the device again through the REAL command, so the record
		// control.undo consults is plugin.unload's own.
		QVERIFY(run(QStringLiteral("plugin.unload"),
			{{QStringLiteral("target"), track}, {QStringLiteral("plugin"), restored}}).ok);
		QCOMPARE(deviceCount(track), 0);

		// The defect: the recorded step's rebuild cannot attach the device.
		Engine::audioEngine()->setAutomatableModelRegistrationFailureForTest(true);
		const auto restoreSeam = qScopeGuard(
			[] { Engine::audioEngine()->setAutomatableModelRegistrationFailureForTest(false); });

		// (1) the undo must NOT report success - `undone: true` here was the lie ...
		const ControlResult undo = run(QStringLiteral("control.undo"));
		QVERIFY2(!undo.ok, "control.undo reported SUCCESS although the device was not restored "
			"(BUG-CTL-1): the recreated instance sat at its defaults");
		QVERIFY(undo.errorKind == ControlErrorKind::InvalidArgs
			|| undo.errorKind == ControlErrorKind::Refused);
		QVERIFY2(undo.errorMessage.contains(QStringLiteral("NOT restored")), qPrintable(undo.errorMessage));
		QCOMPARE(deviceCount(track), 0);  // (2) no half-restored device left behind

		// (3) ... and the command's own step is what ran: redo of the failed
		// restore resurrects nothing (the undo built no device). No depth delta
		// is asserted: undo_depth also counts the chain's own enabled-flag
		// checkpoints (appendEffect/removeEffect), a pre-existing EffectChain
		// behaviour the happy path has too.
		QVERIFY(run(QStringLiteral("control.redo")).ok);
		QCOMPARE(deviceCount(track), 0);
		QVERIFY(run(QStringLiteral("track.list")).ok);
	}


	/*! Luna cluster new-p14-82: a removal whose document is NOT a device document
	 *  must not be recorded as an inverse.
	 *
	 *  journalRemovalDocument() checked only that the document was non-empty and
	 *  under the size cap, so a caller that passed MALFORMED XML got "true" - the
	 *  helper claimed an inverse it could not replay. The undo then had no device
	 *  to rebuild, and the removal looked reversible while it was not. The
	 *  validator now holds the document to the rules the restore itself applies.
	 *
	 *  The device's OWN document is still recorded: a check that refuses more than
	 *  the broken documents would break every real removal.
	 */
	void aRemovalWithAnUnusableDocumentIsNotRecorded()
	{
		const QString device = firstLoadableEffect();
		if (device.isEmpty()) { QSKIP("this build exposes no loadable built-in effect"); }
		const QString track = addTrack();
		QVERIFY(!track.isEmpty());
		ControlTarget target; ControlResult error;
		QVERIFY2(resolveControlTarget(track, &target, &error), qPrintable(error.errorMessage));
		const ControlResult loaded = run(QStringLiteral("plugin.load"),
			{{QStringLiteral("target"), track}, {QStringLiteral("device"), device}});
		QVERIFY2(loaded.ok, qPrintable(loaded.errorMessage));
		const QString fx = loaded.result.value(QStringLiteral("id")).toString();
		Effect* live = resolveControlEffect(target, fx, &error);
		QVERIFY2(live != nullptr, qPrintable(error.errorMessage));
		const int depthBefore = Engine::projectJournal()->undoDepth();

		// (1) Not XML at all.
		QVERIFY2(!control::journalRemovalDocument(target.chain, live, 0,
			QStringLiteral("<zenepluginstate version=\"1\" plugin=\"amplifier\">")),
			"a document that does not parse was recorded as an inverse (new-p14-82)");
		// (2) XML, but not a device document.
		QVERIFY2(!control::journalRemovalDocument(target.chain, live, 0,
			QStringLiteral("<song><track/></song>")),
			"a document that is not a device document was recorded as an inverse (new-p14-82)");
		// (3) A device document that names no plugin: nothing to rebuild.
		QVERIFY2(!control::journalRemovalDocument(target.chain, live, 0,
			QStringLiteral("<zenepluginstate version=\"1\"><effect/></zenepluginstate>")),
			"a device document that names no plugin was recorded as an inverse (new-p14-82)");
		// (4) A well-formed envelope with NO device body: the restore loads the
		// settings from the effect's own element, so a document without it names
		// no device at all.
		const QString missingBody = QStringLiteral("<zenepluginstate version=\"1\" plugin=\"%1\"/>")
			.arg(QString::fromUtf8(live->descriptor()->name));
		const bool missingBodyRecorded = control::journalRemovalDocument(target.chain, live, 0, missingBody);
		if (missingBodyRecorded)
		{
			Engine::projectJournal()->undo();
			(void)control::takeStructuralRestoreFailure();
		}
		QVERIFY2(!missingBodyRecorded,
			"a device envelope with no restorable body was recorded as an inverse (new-p14-82)");
		// (5) A document whose HOSTED identity is not the removed device's: the
		// restore rebuilds the device and then compares the document's hosted_id
		// with the key it was given - a snapshot of ANOTHER device cannot restore
		// this one.
		QDomDocument mismatchedHostedDocument;
		QVERIFY(mismatchedHostedDocument.setContent(controlEffectStateXml(live)));
		mismatchedHostedDocument.documentElement().setAttribute(QStringLiteral("hosted_id"),
			live->key().attributes.value(QStringLiteral("plugin")) + QStringLiteral("-wrong"));
		const bool mismatchedHostedRecorded = control::journalRemovalDocument(target.chain, live, 0,
			mismatchedHostedDocument.toString());
		if (mismatchedHostedRecorded)
		{
			Engine::projectJournal()->undo();
			(void)control::takeStructuralRestoreFailure();
		}
		QVERIFY2(!mismatchedHostedRecorded,
			"a snapshot for a different hosted device was recorded as an inverse (new-p14-82)");
		// (6) A document that names ANOTHER plugin: the undo would rebuild that
		// other plugin in this chain.
		const QString otherPlugin = QStringLiteral("<zenepluginstate version=\"1\" plugin=\"not-this-device\">"
			"<effect/></zenepluginstate>");
		QVERIFY2(!control::journalRemovalDocument(target.chain, live, 0, otherPlugin),
			"a document for another device was recorded as an inverse (new-p14-82)");
		// None of them left a step behind.
		QCOMPARE(Engine::projectJournal()->undoDepth(), depthBefore);

		// (7) The device's own document is still recorded - the check refuses the
		// broken documents only.
		QVERIFY2(control::journalRemovalDocument(target.chain, live, 0,
			controlEffectStateXml(live)),
			"the device's own document was refused (new-p14-82): every real removal "
			"would lose its inverse");
		QCOMPARE(Engine::projectJournal()->undoDepth(), depthBefore + 1);
		// The recorded step is dropped again, and the device its undo rebuilt is
		// taken out of the chain with it.
		Engine::projectJournal()->undo();
		const std::vector<Effect*> effects = target.chain->effects();
		if (effects.size() > 1)
		{
			Effect* rebuilt = effects.back();
			target.chain->removeEffect(rebuilt);
			rebuilt->deleteLater();
		}
	}

	/*! Luna cluster new-p16-50: the restore must read the WRAPPER'S host key, not
	 *  a <key> element the plugin's own saved state carries.
	 *
	 *  deviceKeyFromState() searched the whole document with elementsByTagName()
	 *  and took the FIRST <key> it found. A plugin whose own state carries a
	 *  <key> of its own - in front of the wrapper's key, which
	 *  controlEffectStateXml() appends LAST - had that one read as the host key:
	 *  the undo then rebuilt the wrong sub-plugin variant, or none at all.
	 *
	 *  The document below is a live device's own document with two keys in it:
	 *  the wrapper's own key (appended last, the way the writer writes it) and a
	 *  decoy nested in the plugin's own state, in front of it. The restore must
	 *  use the wrapper's key - and it says which one it used through the device
	 *  it rebuilt: that device's key is the one the document's hosted_id names.
	 */
	void theRestoreReadsTheWrappersHostKeyAndNotThePluginsNestedOne()
	{
		const QString device = firstLoadableEffect();
		if (device.isEmpty()) { QSKIP("this build exposes no loadable built-in effect"); }
		const QString track = addTrack();
		QVERIFY(!track.isEmpty());
		ControlTarget target; ControlResult error;
		QVERIFY2(resolveControlTarget(track, &target, &error), qPrintable(error.errorMessage));
		const ControlResult loaded = run(QStringLiteral("plugin.load"),
			{{QStringLiteral("target"), track}, {QStringLiteral("device"), device}});
		QVERIFY2(loaded.ok, qPrintable(loaded.errorMessage));
		const QString fx = loaded.result.value(QStringLiteral("id")).toString();
		Effect* live = resolveControlEffect(target, fx, &error);
		QVERIFY2(live != nullptr, qPrintable(error.errorMessage));

		QDomDocument document;
		QVERIFY(document.setContent(controlEffectStateXml(live)));
		QDomElement root = document.documentElement();
		QDomElement body = root.firstChildElement(live->nodeName());
		QVERIFY2(!body.isNull(), "the captured device document carries no body");

		// The DECOY: a key of the plugin's own state, in front of the wrapper's.
		QDomElement decoy = document.createElement(QStringLiteral("key"));
		QDomElement decoyAttribute = document.createElement(QStringLiteral("attribute"));
		decoyAttribute.setAttribute(QStringLiteral("name"), QStringLiteral("plugin"));
		decoyAttribute.setAttribute(QStringLiteral("value"), QStringLiteral("decoy"));
		decoy.appendChild(decoyAttribute);
		QDomElement nested = document.createElement(QStringLiteral("pluginstate"));
		nested.appendChild(decoy);
		body.insertBefore(nested, body.firstChild());

		// The WRAPPER's own key, appended last - the shape the writer writes.
		QDomElement wrapperKey = document.createElement(QStringLiteral("key"));
		QDomElement wrapperAttribute = document.createElement(QStringLiteral("attribute"));
		wrapperAttribute.setAttribute(QStringLiteral("name"), QStringLiteral("plugin"));
		wrapperAttribute.setAttribute(QStringLiteral("value"), QStringLiteral("real"));
		wrapperKey.appendChild(wrapperAttribute);
		body.appendChild(wrapperKey);
		root.setAttribute(QStringLiteral("hosted_id"), QStringLiteral("real"));

		Effect* restored = control::instantiateRecordedDevice(target.chain, document.toString());
		QVERIFY2(restored != nullptr, "the restore refused a document that names a device, "
			"because it read the plugin's nested <key> as the host key (new-p16-50)");
		if (restored == nullptr) { return; }
		QCOMPARE(restored->key().attributes.value(QStringLiteral("plugin")), QStringLiteral("real"));
		restored->deleteLater();
	}

	//! An over-limit unload must not advertise truncated XML as a restorable snapshot.
	void unloadOverLimitSnapshotIsNotPresentedAsRestorableXml()
	{
		const QString track = addTrack();
		QVERIFY(!track.isEmpty());
		ControlTarget target; ControlResult error;
		QVERIFY2(resolveControlTarget(track, &target, &error), qPrintable(error.errorMessage));

		auto* effect = new OversizedSnapshotTestEffect(target.chain);
		target.chain->appendEffect(effect);
		const QString fx = QStringLiteral("fx-%1").arg(effect->id());
		const QString xml = controlEffectStateXml(effect);
		QVERIFY(xml.size() > 65536);
		QDomDocument completeDocument;
		QVERIFY(completeDocument.setContent(xml));

		const ControlResult unloaded = run(QStringLiteral("plugin.unload"),
			{{QStringLiteral("target"), track}, {QStringLiteral("plugin"), fx}});
		QVERIFY2(unloaded.ok, qPrintable(unloaded.errorMessage));

		const QJsonObject tx = stateOf(QStringLiteral("plugin.unload"));
		const QJsonObject before = tx.value(QStringLiteral("before")).toObject();
		QCOMPARE(before.value(QStringLiteral("state_truncated")).toBool(), true);
		QVERIFY2(before.value(QStringLiteral("state_xml")).toString().isEmpty(),
			"plugin.unload exposed truncated XML as a usable snapshot");
		QCOMPARE(tx.value(QStringLiteral("reversible")).toBool(), false);
		const QString note = tx.value(QStringLiteral("inverse")).toObject()
			.value(QStringLiteral("args")).toObject().value(QStringLiteral("note")).toString();
		QVERIFY(note.contains(QStringLiteral("no usable state snapshot")));

		const ControlCommand* unloadCommand = ControlRegistry::instance()->command(QStringLiteral("plugin.unload"));
		QVERIFY(unloadCommand != nullptr);
		QVERIFY(unloadCommand->description.contains(QStringLiteral("'state_xml' is empty")));
		QVERIFY(unloadCommand->description.contains(QStringLiteral("'state_truncated' is true")));
		QVERIFY(unloadCommand->description.contains(QStringLiteral("cannot be manually restored from that snapshot")));
	}

	/*! new-p23-15: a plugin.bypass that leaves the enabled state exactly as it
	 *  found it must record NOTHING.
	 *
	 *  The handler applied setEnabled(!bypass) and returned a `__transaction`
	 *  descriptor in EVERY case. The enabled MODEL refuses an equal value before
	 *  it writes (AutomatableModel::setValue returns ahead of
	 *  addJournalCheckPoint), so such a call pushes no journal step - but the
	 *  descriptor still made ControlRegistry record a transaction, because its
	 *  no-op rule (changedNothing(), ControlRegistry.cpp:322) only fires for a
	 *  call that supplies none. The record describes no step, so the registry
	 *  downgrades it to reversible:false, and control.undo reads the NEWEST
	 *  record first: it REFUSED 'irreversible' while the real edit underneath
	 *  stayed in place. One no-op bypass shadowed the edit the caller meant to
	 *  take back.
	 *
	 *  The seams are the registry's own - the count from control.transactions,
	 *  the record's reversible flag, and control.undo itself - so nothing here
	 *  reads a clock, sleeps or waits for anything.
	 */
	void aBypassThatChangesNothingRecordsNoUndoStep()
	{
		const QString track = addTrack(QStringLiteral("instrument"));
		QVERIFY2(!track.isEmpty(), "track.add refused: this case cannot be measured");
		ControlTarget target;
		ControlResult error;
		QVERIFY2(resolveControlTarget(track, &target, &error), qPrintable(error.errorMessage));
		Effect* effect = new RevtestBypassEffect(target.chain);
		target.chain->appendEffect(effect);
		const auto removeEffect = qScopeGuard([&] {
			target.chain->removeEffect(effect);
			effect->deleteLater();
		});
		const QString fx = control::effectId(effect->id());

		// (1) A REAL change: one record, and it claims the inverse it has.
		const int records = transactionCount();
		QVERIFY2(run(QStringLiteral("plugin.bypass"), bypassArgs(track, fx, true)).ok,
			"plugin.bypass refused");
		QVERIFY(!effect->isEnabled());
		QCOMPARE(transactionCount(), records + 1);
		QCOMPARE(stateOf(QStringLiteral("plugin.bypass")).value(QStringLiteral("reversible")).toBool(), true);

		// (2) The SAME value again changed nothing: no second record.
		QVERIFY2(run(QStringLiteral("plugin.bypass"), bypassArgs(track, fx, true)).ok,
			"the repeated plugin.bypass refused");
		QVERIFY2(!effect->isEnabled(), "a repeated bypass switched the effect back on");
		QCOMPARE(transactionCount(), records + 1);

		// (3) ... so the real change is still the one control.undo takes back.
		const ControlResult undo = run(QStringLiteral("control.undo"));
		QVERIFY2(undo.ok, qPrintable(QStringLiteral("the no-op bypass shadowed the real edit: %1")
			.arg(undo.errorMessage)));
		QCOMPARE(undo.result.value(QStringLiteral("undone_command")).toString(),
			QStringLiteral("plugin.bypass"));
		QVERIFY2(effect->isEnabled(), "control.undo did not restore the enabled state");

		// (4) The other direction: un-bypassing an ENABLED effect is a no-op too.
		QVERIFY2(run(QStringLiteral("plugin.bypass"), bypassArgs(track, fx, false)).ok,
			"plugin.bypass refused");
		QVERIFY(effect->isEnabled());
		QCOMPARE(transactionCount(), records + 1);
	}
};

QTEST_GUILESS_MAIN(ReversibilityUndoDeviceTest)
#include "ReversibilityUndoDeviceTest.moc"
