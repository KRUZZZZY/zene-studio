/*
 * ProjectSectionTest.cpp - a registered ProjectSection is saved, loaded and cleared with the project
 *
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

/*! A project-level element that lives outside Song registers itself once (ProjectSection::registerSection,
 *  idempotent); Song then writes it only when it holds something, reads it back by its element name and
 *  empties it whenever the project is cleared. Driven here with a section of the test's own through the real
 *  Song save/load, so a project without the element loads into an empty section (reset-on-absence). */

#include <QtTest>

#include <QDir>
#include <QDomDocument>
#include <QDomElement>
#include <QFile>
#include <QSet>
#include <QTemporaryDir>

#include <algorithm>

#include "Engine.h"
#include "ProjectSection.h"
#include "Song.h"

using namespace lmms;

namespace
{

//! A section holding one integer, written as <coverage-test-section value="..."/> only while it is non-zero.
class CounterSection : public ProjectSection
{
public:
	explicit CounterSection(const QString& name = QStringLiteral("coverage-test-section")) : m_name(name) {}

	int value = 0;
	int clears = 0;

	QString elementName() const override { return m_name; }
	bool shouldPersist() const override { return value != 0; }
	void save(QDomDocument& doc, QDomElement& parent) const override
	{
		QDomElement element = doc.createElement(elementName());
		element.setAttribute(QStringLiteral("value"), value);
		parent.appendChild(element);
	}
	void load(const QDomElement& element) override { value = element.attribute(QStringLiteral("value")).toInt(); }
	void clear() override
	{
		value = 0;
		++clears;
	}

private:
	QString m_name;
};

bool fileHasElement(const QString& path, const QString& name)
{
	QFile file(path);
	return file.open(QIODevice::ReadOnly) && file.readAll().contains(('<' + name).toUtf8());
}

//! How many times <@a name ...> opens an element in the saved file (the loader's unit: one element per section).
int countElementsInFile(const QString& path, const QString& name)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) { return -1; }
	const QByteArray contents = file.readAll();
	const QByteArray marker = ('<' + name).toUtf8();
	int count = 0;
	for (int at = contents.indexOf(marker); at >= 0; at = contents.indexOf(marker, at + 1)) { ++count; }
	return count;
}

} // namespace

class ProjectSectionTest : public QObject
{
	Q_OBJECT

private:
	bool m_sawLaunch = false;
	bool m_mixerOptionsRegisteredAtLaunch = false;
	bool m_automationSwitchesRegisteredAtLaunch = false;

	//! Whether the registry already holds a section with this element name (never builds one itself).
	static bool isRegistered(const QString& elementName)
	{
		const auto& all = ProjectSection::sections();
		return std::any_of(all.begin(), all.end(), [&elementName](const ProjectSection* section) {
			return section->elementName() == elementName;
		});
	}

private slots:
	void initTestCase()
	{
		// Engine::init emits this message right before startProcessing(), so no audio thread exists yet:
		// a deterministic point to look at the registry (a direct connection, same thread).
		const QMetaObject::Connection connection
			= connect(Engine::inst(), &Engine::initProgress, this, [this](const QString& message) {
				  if (message != QStringLiteral("Launching audio engine threads")) { return; }
				  m_sawLaunch = true;
				  m_mixerOptionsRegisteredAtLaunch = isRegistered(QStringLiteral("mixer-options"));
				  m_automationSwitchesRegisteredAtLaunch = isRegistered(QStringLiteral("automation-switches"));
			  }, Qt::DirectConnection);
		Engine::init(true);
		disconnect(connection);
	}
	void cleanupTestCase() { Engine::destroy(); }

	/*! new-p20-81: MixerOptions registers itself lazily; it must already be in ProjectSection::sections() when
	 *  the audio engine is about to start, not be created by the mixer's first period on the audio thread. */
	void mixerOptionsIsRegisteredBeforeTheAudioEngineStarts()
	{
		QVERIFY(m_sawLaunch);
		QVERIFY2(m_mixerOptionsRegisteredAtLaunch,
			"MixerOptions must be created on the main thread before startProcessing, "
			"not lazily by the mixer's first period");
	}

	/*! new-p14-408: `AutomationSwitches::writesAt()` is documented as an audio-thread call
	 *  (include/AutomationSwitches.h), and Song::processAutomations reaches it on the render thread through
	 *  `AutomationSwitches::instance().writesAt()` (src/core/Song.cpp:826). instance() builds the object and
	 *  registers a project section, so the singleton must already exist when the audio engine starts;
	 *  otherwise the session's first automation write would build and register it on the audio thread. */
	void automationSwitchesIsRegisteredBeforeTheAudioEngineStarts()
	{
		QVERIFY(m_sawLaunch);
		QVERIFY2(m_automationSwitchesRegisteredAtLaunch,
			"AutomationSwitches must be created on the main thread before startProcessing, "
			"not lazily by the first automation write on the audio thread");
	}

	void registeringIsIdempotentAndListed()
	{
		CounterSection section;
		const auto before = ProjectSection::sections().size();
		ProjectSection::registerSection(&section);
		ProjectSection::registerSection(&section);
		QCOMPARE(ProjectSection::sections().size(), before + 1);
		const auto& all = ProjectSection::sections();
		QVERIFY(std::find(all.begin(), all.end(), &section) != all.end());

		section.value = 7;
		ProjectSection::clearAll();
		QCOMPARE(section.value, 0);
		QCOMPARE(section.clears, 1);
		// The registry holds the pointer for the life of the process: take it out again so the later
		// destruction of this stack object leaves nothing dangling for the other cases.
		auto& mutableAll = const_cast<std::vector<ProjectSection*>&>(ProjectSection::sections());
		mutableAll.erase(std::remove(mutableAll.begin(), mutableAll.end(), &section), mutableAll.end());
	}

	void aSectionIsSavedLoadedAndClearedWithTheProject()
	{
		static CounterSection* section = [] {
			auto* made = new CounterSection();
			ProjectSection::registerSection(made);
			return made;
		}();
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		Song* song = Engine::getSong();

		// Empty: the element is not written at all (a project that never used it re-saves byte for byte).
		section->value = 0;
		const QString empty = QDir(dir.path()).filePath(QStringLiteral("empty.mmp"));
		QVERIFY(song->saveProjectFile(empty));
		QVERIFY(!fileHasElement(empty, QStringLiteral("coverage-test-section")));

		// Holding something: written, and read back into a cleared section by its element name.
		section->value = 42;
		const QString full = QDir(dir.path()).filePath(QStringLiteral("full.mmp"));
		QVERIFY(song->saveProjectFile(full));
		QVERIFY(fileHasElement(full, QStringLiteral("coverage-test-section")));
		section->value = 0;
		song->loadProject(full);
		QCOMPARE(section->value, 42);

		// Reset on absence: loading the project saved without the element empties the section.
		song->loadProject(empty);
		QCOMPARE(section->value, 0);

		// Clearing the project empties it too.
		section->value = 9;
		const int clearsBefore = section->clears;
		song->clearProject();
		QCOMPARE(section->value, 0);
		QVERIFY(section->clears > clearsBefore);
	}

	/*! The registry holds one section per element name, because the loader stops at the first section whose
	 *  element name matches (SongSections.cpp:191-196). A second section for a name already taken would be
	 *  saved as a duplicate element and never restored: its state written and lost silently. Registration
	 *  must refuse it, and the project must keep the one element the loader can read back. */
	void aSecondSectionForAnElementNameIsRefused()
	{
		// The rule refuses nothing the product registers: every registered section's name is distinct.
		QSet<QString> names;
		for (const ProjectSection* registered : ProjectSection::sections())
		{
			QVERIFY2(!names.contains(registered->elementName()),
				qPrintable(QStringLiteral("two registered sections answer to <%1>").arg(registered->elementName())));
			names.insert(registered->elementName());
		}

		CounterSection* first = new CounterSection(QStringLiteral("duplicate-name-section"));
		CounterSection* second = new CounterSection(QStringLiteral("duplicate-name-section"));
		ProjectSection::registerSection(first);
		const auto before = ProjectSection::sections().size();
		ProjectSection::registerSection(second);

		const auto& all = ProjectSection::sections();
		QCOMPARE(static_cast<int>(all.size()), static_cast<int>(before));
		QCOMPARE(static_cast<int>(std::count_if(all.begin(), all.end(), [](const ProjectSection* section) {
			return section->elementName() == QStringLiteral("duplicate-name-section");
		})), 1);

		// Both hold something. The file must carry ONE element of that name: two would mean the second
		// section's state is written into an element the loader never reads back.
		first->value = 3;
		second->value = 5;
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = QDir(dir.path()).filePath(QStringLiteral("duplicate-name.mmp"));
		Song* song = Engine::getSong();
		QVERIFY(song->saveProjectFile(path));
		QCOMPARE(countElementsInFile(path, QStringLiteral("duplicate-name-section")), 1);

		// ... and loading restores the state the section that wrote it holds.
		first->value = 0;
		song->loadProject(path);
		QCOMPARE(first->value, 3);
		// The registry holds the pointers for the life of the process (as it does for the product's own
		// sections), so leaving them registered cannot dangle; empty them so no later save writes them.
		second->value = 0;
		first->value = 0;
	}
};

QTEST_GUILESS_MAIN(ProjectSectionTest)
#include "ProjectSectionTest.moc"
