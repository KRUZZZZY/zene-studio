/*
 * ControlEffectStateIdentityTest.cpp - a saved effect state is restored only onto
 *                                      the hosted plugin it was saved from
 *                                      (cluster 4983)
 *
 * controlEffectStateXml() writes hosted_file / hosted_id / hosted_uri, but the
 * restore compared only hosted_id (the LADSPA label under the "plugin" key) and
 * hosted_uri (LV2). A VST3 key is (file, class) and a CLAP key is (file, id), so
 * neither of those fields was set: state saved from VST3 class A was loaded into
 * class B of the same bundle, and into the same class of another bundle.
 *
 * The effects here are built in the test with the key a VST3 or CLAP host gives
 * them, so no plugin module has to exist in the build tree.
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

#include <QDomDocument>
#include <QString>

#include "ControlDeviceSupport.h"
#include "ControlRegistry.h"
#include "Effect.h"
#include "EffectControls.h"
#include "Engine.h"
#include "Plugin.h"

using namespace lmms;

namespace
{

Plugin::Descriptor hostedIdentityDescriptor{
	"hosted-identity-test", "Hosted identity test", "", "", 1,
	Plugin::Type::Effect, nullptr, nullptr, nullptr};

using Key = Plugin::Descriptor::SubPluginFeatures::Key;

class IdentityTestControls final : public EffectControls
{
public:
	explicit IdentityTestControls(Effect* effect) : EffectControls(effect) {}

	QString nodeName() const override { return QStringLiteral("IdentityTestControls"); }
	gui::EffectControlDialog* createView() override { return nullptr; }
	int controlCount() override { return 0; }

protected:
	void saveSettings(QDomDocument&, QDomElement&) override {}
	void loadSettings(const QDomElement&) override {}
};

//! An effect that carries a hosted key, the way a VST3 / CLAP device does.
class IdentityTestEffect final : public Effect
{
public:
	explicit IdentityTestEffect(const Key& key) :
		Effect(&hostedIdentityDescriptor, nullptr, &key), m_controls(this) {}

	EffectControls* controls() override { return &m_controls; }

protected:
	ProcessStatus processImpl(SampleFrame*, f_cnt_t) override { return ProcessStatus::Continue; }

private:
	IdentityTestControls m_controls;
};

Key makeKey(const QString& file, const QString& idName, const QString& idValue)
{
	Key::AttributeMap attributes;
	attributes.insert(QStringLiteral("file"), file);
	attributes.insert(idName, idValue);
	attributes.insert(QStringLiteral("name"), idValue);
	return Key(&hostedIdentityDescriptor, idValue, attributes);
}

//! Saves a state from a device with \a saved's key and restores it onto one with \a target's.
ControlResult restoreAcross(const Key& saved, const Key& target)
{
	IdentityTestEffect source(saved);
	IdentityTestEffect destination(target);
	return controlRestoreEffectState(&destination, controlEffectStateXml(&source).toUtf8());
}

//! The device-document a project saved before the embedded key and hosted_file existed.
QByteArray legacyDocument(const Key& saved)
{
	IdentityTestEffect source(saved);
	QDomDocument doc;
	doc.setContent(controlEffectStateXml(&source));
	QDomElement root = doc.documentElement();
	root.removeAttribute(QStringLiteral("hosted_file"));
	QDomElement body = root.firstChildElement(source.nodeName());
	body.removeChild(body.lastChildElement(QStringLiteral("key")));
	return doc.toString().toUtf8();
}

} // namespace

class ControlEffectStateIdentityTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase() { Engine::init(true); }
	void cleanupTestCase() { Engine::destroy(); }

	void restoreRefusesAnotherHostedPlugin_data()
	{
		const QString bundle = QStringLiteral("/plugins/Synth.vst3");
		const QString clap = QStringLiteral("/plugins/Gain.clap");
		QTest::addColumn<QString>("savedFile");
		QTest::addColumn<QString>("idName");
		QTest::addColumn<QString>("savedId");
		QTest::addColumn<QString>("targetFile");
		QTest::addColumn<QString>("targetId");
		QTest::newRow("vst3 class A onto class B of the same bundle")
			<< bundle << "class" << "ClassA" << bundle << "ClassB";
		QTest::newRow("vst3 same class of another bundle")
			<< bundle << "class" << "ClassA" << QStringLiteral("/other/Synth.vst3") << "ClassA";
		QTest::newRow("clap plugin A onto plugin B of the same file")
			<< clap << "id" << "com.example.a" << clap << "com.example.b";
		QTest::newRow("clap same id in another file")
			<< clap << "id" << "com.example.a" << QStringLiteral("/other/Gain.clap") << "com.example.a";
	}

	void restoreRefusesAnotherHostedPlugin()
	{
		QFETCH(QString, savedFile);
		QFETCH(QString, idName);
		QFETCH(QString, savedId);
		QFETCH(QString, targetFile);
		QFETCH(QString, targetId);
		const ControlResult result = restoreAcross(makeKey(savedFile, idName, savedId),
			makeKey(targetFile, idName, targetId));
		QVERIFY2(!result.ok, "state saved from one hosted plugin was loaded into another");
		QCOMPARE(result.errorKind, ControlErrorKind::Refused);
	}

	void restoreAcceptsTheSameHostedPlugin()
	{
		const QString bundle = QStringLiteral("/plugins/Synth.vst3");
		const ControlResult vst3 = restoreAcross(makeKey(bundle, QStringLiteral("class"), QStringLiteral("ClassA")),
			makeKey(bundle, QStringLiteral("class"), QStringLiteral("ClassA")));
		QVERIFY2(vst3.ok, qPrintable(vst3.errorMessage));
		const QString clap = QStringLiteral("/plugins/Gain.clap");
		const ControlResult clapResult = restoreAcross(makeKey(clap, QStringLiteral("id"), QStringLiteral("a")),
			makeKey(clap, QStringLiteral("id"), QStringLiteral("a")));
		QVERIFY2(clapResult.ok, qPrintable(clapResult.errorMessage));
	}

	void restoreAcceptsChangedVst2Maker()
	{
		Key saved = makeKey(QStringLiteral("/plugins/Gain.so"), QStringLiteral("uniqueid"), QStringLiteral("123"));
		Key target = saved;
		saved.attributes.insert(QStringLiteral("maker"), QStringLiteral("Old vendor"));
		target.attributes.insert(QStringLiteral("maker"), QStringLiteral("New vendor"));
		const ControlResult result = restoreAcross(saved, target);
		QVERIFY2(result.ok, qPrintable(result.errorMessage));
	}

	//! A state file written before hosted_file and the embedded key existed still loads.
	void restoreAcceptsADocumentWithoutTheNewIdentity()
	{
		const Key key = makeKey(QStringLiteral("/plugins/Synth.vst3"), QStringLiteral("class"), QStringLiteral("ClassA"));
		IdentityTestEffect destination(key);
		const ControlResult result = controlRestoreEffectState(&destination, legacyDocument(key));
		QVERIFY2(result.ok, qPrintable(result.errorMessage));
	}
};

QTEST_GUILESS_MAIN(ControlEffectStateIdentityTest)
#include "ControlEffectStateIdentityTest.moc"
