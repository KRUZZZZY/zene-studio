/*
 * ControlPathRulesTest.cpp - the absolute-path rule control commands share
 *                            (cluster 2896)
 *
 * plugin.state_save refused every Windows drive and UNC path because it tested
 * for a leading '/'. The rule is a function of the path style, so both styles
 * are proven here on any host; no filesystem or clock is touched.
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

#include <QDir>
#include <QDomDocument>
#include <QFile>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QTemporaryDir>

#include "ControlDeviceSupport.h"
#include "ControlPathRules.h"
#include "ControlRegistry.h"
#include "Effect.h"
#include "EffectChain.h"
#include "EffectControls.h"
#include "Engine.h"
#include "Plugin.h"
#include "ReversibilityTestSupport.h"

using namespace lmms;

namespace
{

Plugin::Descriptor pathRulesEffectDescriptor{
	"path-rules-test-effect", "Path rules test effect", "", "", 1,
	Plugin::Type::Effect, nullptr, nullptr, nullptr};

class PathRulesTestControls final : public EffectControls
{
public:
	explicit PathRulesTestControls(Effect* effect) : EffectControls(effect) {}

	QString nodeName() const override { return QStringLiteral("PathRulesTestControls"); }
	gui::EffectControlDialog* createView() override { return nullptr; }
	int controlCount() override { return 0; }

protected:
	void saveSettings(QDomDocument&, QDomElement&) override {}
	void loadSettings(const QDomElement&) override {}
};

//! A real Effect built in the test, not loaded from the device catalogue: plugin.state_save
//! addresses it by its `fx-<n>` id, so no plugin module has to exist in the build tree.
class PathRulesTestEffect final : public Effect
{
public:
	explicit PathRulesTestEffect(Model* parent) :
		Effect(&pathRulesEffectDescriptor, parent, nullptr), m_controls(this) {}

	EffectControls* controls() override { return &m_controls; }

protected:
	ProcessStatus processImpl(SampleFrame*, f_cnt_t) override { return ProcessStatus::Continue; }

private:
	PathRulesTestControls m_controls;
};

//! Makes the control commands judge paths by another host's rule for one scope.
class PathStyleScope
{
public:
	explicit PathStyleScope(ControlPathStyle style) { controlSetHostPathStyleOverride(style); }
	~PathStyleScope() { controlSetHostPathStyleOverride(std::nullopt); }
	PathStyleScope(const PathStyleScope&) = delete;
	PathStyleScope& operator=(const PathStyleScope&) = delete;
};

//! The Windows-style paths plugin.state_save is driven with, and the real file each one names.
struct StateSaveFixture
{
	QStringList paths;  //!< what the command is given
	QStringList files;  //!< the file on disk each path resolves to (always inside the temp dir)
};

/*! POSIX hosts: the literal `C:\exports`, `D:/exports` and `\\server\share` strings. All three are
 *  relative names there, so they resolve inside the working directory (the temp dir, set by the
 *  caller). Windows hosts: the same three shapes (drive with backslashes, drive with slashes, UNC
 *  admin share) derived from the temp dir itself, so they are genuinely absolute and still never
 *  leave it.
 */
StateSaveFixture stateSaveFixture(const QTemporaryDir& dir)
{
	StateSaveFixture fixture;
#if defined(Q_OS_WIN)
	const auto native = [&dir](const QString& name) {
		return QDir::toNativeSeparators(dir.filePath(name));
	};
	const QString backslashes = native(QStringLiteral("exports/state.xpf"));
	const QString unc = native(QStringLiteral("exports/state-unc.xpf"));
	fixture.paths = QStringList{backslashes, dir.filePath(QStringLiteral("exports/state-slash.xpf")),
		QStringLiteral("\\\\localhost\\") + unc.at(0) + QStringLiteral("$") + unc.mid(2)};
	fixture.files = QStringList{backslashes, fixture.paths.at(1), unc};
#else
	fixture.paths = QStringList{QStringLiteral("C:\\exports\\state.xpf"), QStringLiteral("D:/exports/state.xpf"),
		QStringLiteral("\\\\server\\share\\state.xpf")};
	for (const QString& name : fixture.paths) { fixture.files.append(dir.filePath(name)); }
#endif
	return fixture;
}

} // namespace

class ControlPathRulesTest : public QObject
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
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! The reported paths: a drive path and a UNC share are absolute on Windows.
	void windowsDriveAndUncPathsAreAbsolute()
	{
		const ControlPathStyle win = ControlPathStyle::Windows;
		QVERIFY(controlIsAbsoluteFilePath(QStringLiteral("C:\\exports\\state.xpf"), win));
		QVERIFY(controlIsAbsoluteFilePath(QStringLiteral("c:/exports/state.xpf"), win));
		QVERIFY(controlIsAbsoluteFilePath(QStringLiteral("\\\\server\\share\\state.xpf"), win));
		QVERIFY(controlIsAbsoluteFilePath(QStringLiteral("//server/share/state.xpf"), win));
	}

	//! A leading '/' was accepted before the Windows forms were added and stays accepted.
	void windowsKeepsTheLeadingSlashRule()
	{
		const ControlPathStyle win = ControlPathStyle::Windows;
		QVERIFY(controlIsAbsoluteFilePath(QStringLiteral("/exports/state.xpf"), win));
		QVERIFY(controlIsAbsoluteFilePath(QStringLiteral("/"), win));
	}

	//! What is not absolute on Windows stays refused.
	void windowsRelativeFormsAreRefused()
	{
		const ControlPathStyle win = ControlPathStyle::Windows;
		QVERIFY(!controlIsAbsoluteFilePath(QString(), win));
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral("state.xpf"), win));
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral("C:state.xpf"), win));      // drive-relative
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral("C:"), win));
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral("\\exports\\state.xpf"), win)); // no drive
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral("\\\\server"), win));       // no share
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral("\\\\server\\"), win));
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral("\\\\\\share\\x"), win));   // no server
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral(":/state.xpf"), win));      // Qt resource
	}

	//! POSIX keeps its old meaning exactly: a leading '/', nothing else.
	void posixRuleIsUnchanged()
	{
		const ControlPathStyle posix = ControlPathStyle::Posix;
		QVERIFY(controlIsAbsoluteFilePath(QStringLiteral("/tmp/state.xpf"), posix));
		QVERIFY(!controlIsAbsoluteFilePath(QString(), posix));
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral("state.xpf"), posix));
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral("C:\\exports\\state.xpf"), posix));
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral("\\\\server\\share\\x"), posix));
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral(":/state.xpf"), posix));    // Qt resource
	}

	//! The override seam: the host form follows it, and an empty optional restores the build's own style.
	void overrideSeamSwitchesTheHostStyle()
	{
		const ControlPathStyle own = controlHostPathStyle();
		controlSetHostPathStyleOverride(ControlPathStyle::Windows);
		const bool winForm = controlIsAbsoluteFilePath(QStringLiteral("C:\\x\\y"));
		controlSetHostPathStyleOverride(ControlPathStyle::Posix);
		const bool posixForm = controlIsAbsoluteFilePath(QStringLiteral("C:\\x\\y"));
		controlSetHostPathStyleOverride(std::nullopt);
		QVERIFY(winForm);
		QVERIFY(!posixForm);
		QCOMPARE(controlHostPathStyle(), own);
	}

	//! The one-argument form is the host's style, which is what commands call.
	void hostFormUsesHostStyle()
	{
#if defined(Q_OS_WIN)
		QCOMPARE(controlHostPathStyle(), ControlPathStyle::Windows);
		QVERIFY(controlIsAbsoluteFilePath(QStringLiteral("C:\\exports\\state.xpf")));
#else
		QCOMPARE(controlHostPathStyle(), ControlPathStyle::Posix);
		QVERIFY(controlIsAbsoluteFilePath(QStringLiteral("/tmp/state.xpf")));
#endif
		QVERIFY(!controlIsAbsoluteFilePath(QStringLiteral("relative/state.xpf")));
	}

	//! plugin.state_save refused every Windows drive/UNC path because it tested for a leading '/'.
	//! Driven through the real command on a real effect, under the Windows rule it must take
	//! `C:\\exports\\state.xpf` as absolute. Each target is planted in a private working directory
	//! first, so an accepted path ends in the "already exists" refusal (Refused, nothing written)
	//! while a path judged relative ends in InvalidArgs; under the explicit POSIX style the same paths are
	//! InvalidArgs on every host (none of them starts with '/'), and
	//! a leading '/' is accepted under the Windows rule too (it always was).
	void theStateSaveAcceptsWindowsAbsolutePaths()
	{
		const QString track = revtest::addTrack();
		QVERIFY(!track.isEmpty());
		ControlTarget target;
		ControlResult error;
		QVERIFY2(resolveControlTarget(track, &target, &error), qPrintable(error.errorMessage));
		auto* effect = new PathRulesTestEffect(target.chain);
		target.chain->appendEffect(effect);
		const QString fx = QStringLiteral("fx-%1").arg(effect->id());
		const auto save = [track, fx](const QString& path) {
			return revtest::run(QStringLiteral("plugin.state_save"),
				{{QStringLiteral("target"), track}, {QStringLiteral("plugin"), fx},
					{QStringLiteral("path"), path}});
		};

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString previousDir = QDir::currentPath();
		QVERIFY(QDir::setCurrent(dir.path()));
		const StateSaveFixture fixture = stateSaveFixture(dir);
		const int count = int(fixture.paths.size());
		bool planted = QDir(dir.path()).mkpath(QStringLiteral("exports"))
			&& QDir(dir.path()).mkpath(QStringLiteral("D:/exports"));
		for (const QString& file : fixture.files)
		{
			QFile planting(file);
			planted = planted && planting.open(QIODevice::WriteOnly) && planting.write("keep") == 4;
		}
		QVector<ControlResult> accepted(count);
		QVector<ControlResult> posixRule(count);
		ControlResult leadingSlash;
		{
			const PathStyleScope windows(ControlPathStyle::Windows);
			for (int i = 0; i < count; ++i) { accepted[i] = save(fixture.paths.at(i)); }
			// A leading '/' on POSIX hosts; on Windows hosts the temp dir's own absolute path.
			leadingSlash = save(dir.filePath(QStringLiteral("slash.xml")));
		}
		{
			const PathStyleScope posix(ControlPathStyle::Posix);
			for (int i = 0; i < count; ++i) { posixRule[i] = save(fixture.paths.at(i)); }
		}
		QDir::setCurrent(previousDir);

		QVERIFY2(planted, "the fixture files could not be planted");
		for (int i = 0; i < count; ++i)
		{
			QVERIFY2(!accepted[i].ok && accepted[i].errorKind == ControlErrorKind::Refused,
				qPrintable(fixture.paths.at(i) + QStringLiteral(" was not taken as absolute under the Windows rule")));
			QFile kept(fixture.files.at(i));
			QVERIFY(kept.open(QIODevice::ReadOnly));
			QCOMPARE(kept.readAll(), QByteArray("keep"));
			QVERIFY(!posixRule[i].ok);
			QCOMPARE(posixRule[i].errorKind, ControlErrorKind::InvalidArgs);
		}
		QVERIFY2(leadingSlash.ok, "a leading-slash path must stay accepted under the Windows rule");
	}
};

QTEST_GUILESS_MAIN(ControlPathRulesTest)
#include "ControlPathRulesTest.moc"
