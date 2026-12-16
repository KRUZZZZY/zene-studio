/*
 * LinkedModelGroupsTest.cpp - a LinkedModelGroup erases only the entry that
 * registers the model it is told about
 *
 * Both the destroyed-model callback and removeControl erase by name. A model
 * removed earlier can be destroyed after a replacement took its name, so each
 * erase must check that the entry still points at the model in question.
 * Everything here is synchronous: no timing, threads or audio engine.
 */


#include <QtTest>

#include "AutomatableModel.h"
#include "Engine.h"
#include "LinkedModelGroups.h"

using namespace lmms;

class LinkedModelGroupsTest : public QObject
{
	Q_OBJECT
private slots:
	void initTestCase() { Engine::init(true); }
	void cleanupTestCase() { Engine::destroy(); }

	//! Normal path: removing a model emits once; destroying it later emits nothing
	void removedModelDestroyedLaterEmitsNothing();

	//! Normal path: destroying a still-registered model erases its entry and emits once
	void destroyingRegisteredModelErasesIt();

	//! Bug: a model removed earlier, destroyed after a same-named replacement was
	//! registered, must not emit a removal or erase the replacement
	void staleDestroyKeepsSameNamedReplacement();

	//! The replacement still erases its own entry when it is destroyed
	void replacementCleansUpItsOwnEntry();

	//! Sibling path: removeControl must not erase a registered entry on behalf of
	//! a different model that merely shares its name
	void removeControlIgnoresAnotherModelWithSameName();

	//! A duplicate name is never registered, so destroying it must not erase the
	//! entry of the model that owns the name
	void destroyingUnregisteredDuplicateKeepsRegisteredModel();

	//! The entry is erased under the name it was registered with, even if the
	//! model was renamed afterwards (otherwise the group keeps a dangling pointer)
	void renamedModelIsErasedUnderRegisteredName();

	//! A cleared group announces every model it drops, before the entries go
	void clearModelsAnnouncesEveryRegisteredModel();

	//! Exhaustion: one clear of many models announces each of them exactly once
	void clearModelsAnnouncesManyModelsOnce();

	//! Sibling removal path: eraseModel announces the model it drops
	void eraseModelAnnouncesRemoval();

	//! A model a listener registers while the clear announces keeps its entry
	void modelRegisteredDuringClearSurvives();
};


namespace
{

//! Records every modelRemoved emission, in order
struct RemovalLog
{
	QList<AutomatableModel*> removed;
	void attach(LinkedModelGroup& group)
	{
		QObject::connect(&group, &LinkedModelGroup::modelRemoved,
			[this](AutomatableModel* m){ removed.append(m); });
	}
};

AutomatableModel* newModel()
{
	return new FloatModel(0.f, 0.f, 1.f, 0.1f);
}

} // namespace


void LinkedModelGroupsTest::removedModelDestroyedLaterEmitsNothing()
{
	LinkedModelGroup group(nullptr);
	RemovalLog log;
	log.attach(group);

	AutomatableModel* model = newModel();
	group.addModel(model, "x");
	group.removeControl(model);

	QCOMPARE(log.removed.size(), 1);
	QVERIFY(log.removed.first() == model);
	QVERIFY(!group.containsModel("x"));

	delete model;

	QCOMPARE(log.removed.size(), 1);
	QCOMPARE(group.modelNum(), std::size_t{0});
}


void LinkedModelGroupsTest::destroyingRegisteredModelErasesIt()
{
	LinkedModelGroup group(nullptr);
	RemovalLog log;
	log.attach(group);

	AutomatableModel* model = newModel();
	group.addModel(model, "x");
	QVERIFY(group.getModel("x") == model);

	delete model;

	QCOMPARE(log.removed.size(), 1);
	QCOMPARE(group.modelNum(), std::size_t{0});
	QVERIFY(!group.containsModel("x"));
}


void LinkedModelGroupsTest::staleDestroyKeepsSameNamedReplacement()
{
	LinkedModelGroup group(nullptr);
	RemovalLog log;
	log.attach(group);

	AutomatableModel* stale = newModel();
	group.addModel(stale, "x");
	group.removeControl(stale);

	AutomatableModel* replacement = newModel();
	group.addModel(replacement, "x");
	QVERIFY(group.getModel("x") == replacement);

	delete stale;

	// only the explicit removal above; the destroy must not report the stale model again
	QCOMPARE(log.removed.size(), 1);
	QVERIFY(group.getModel("x") == replacement);
	QCOMPARE(group.modelNum(), std::size_t{1});
}


void LinkedModelGroupsTest::replacementCleansUpItsOwnEntry()
{
	LinkedModelGroup group(nullptr);
	RemovalLog log;
	log.attach(group);

	AutomatableModel* stale = newModel();
	group.addModel(stale, "x");
	group.removeControl(stale);
	delete stale;

	AutomatableModel* replacement = newModel();
	group.addModel(replacement, "x");

	delete replacement;

	QCOMPARE(log.removed.size(), 2);
	QVERIFY(log.removed.last() == replacement);
	QCOMPARE(group.modelNum(), std::size_t{0});
}


void LinkedModelGroupsTest::removeControlIgnoresAnotherModelWithSameName()
{
	LinkedModelGroup group(nullptr);
	RemovalLog log;
	log.attach(group);

	AutomatableModel* registered = newModel();
	group.addModel(registered, "x");

	FloatModel stranger(0.f, 0.f, 1.f, 0.1f);
	stranger.setObjectName("x");
	group.removeControl(&stranger);

	QVERIFY(group.getModel("x") == registered);
	QCOMPARE(log.removed.size(), 0);
	QCOMPARE(group.modelNum(), std::size_t{1});

	delete registered;
}


void LinkedModelGroupsTest::destroyingUnregisteredDuplicateKeepsRegisteredModel()
{
	LinkedModelGroup group(nullptr);
	RemovalLog log;
	log.attach(group);

	AutomatableModel* first = newModel();
	group.addModel(first, "x");

	AutomatableModel* duplicate = newModel();
	group.addModel(duplicate, "x");
	QVERIFY(group.getModel("x") == first);

	delete duplicate;

	QVERIFY(group.getModel("x") == first);
	QCOMPARE(log.removed.size(), 0);
	QCOMPARE(group.modelNum(), std::size_t{1});

	delete first;
}


void LinkedModelGroupsTest::renamedModelIsErasedUnderRegisteredName()
{
	LinkedModelGroup group(nullptr);
	RemovalLog log;
	log.attach(group);

	AutomatableModel* model = newModel();
	group.addModel(model, "x");
	model->setObjectName("y");

	delete model;

	QCOMPARE(log.removed.size(), 1);
	QCOMPARE(group.modelNum(), std::size_t{0});
}


void LinkedModelGroupsTest::clearModelsAnnouncesEveryRegisteredModel()
{
	LinkedModelGroup group(nullptr);
	RemovalLog log;
	log.attach(group);

	AutomatableModel* a = newModel();
	AutomatableModel* b = newModel();
	AutomatableModel* c = newModel();
	group.addModel(a, "a");
	group.addModel(b, "b");
	group.addModel(c, "c");

	group.clearModels();

	QCOMPARE(log.removed.size(), 3);
	QVERIFY(log.removed.at(0) == a);
	QVERIFY(log.removed.at(1) == b);
	QVERIFY(log.removed.at(2) == c);
	QCOMPARE(group.modelNum(), std::size_t{0});
	QVERIFY(!group.containsModel("a"));
	QVERIFY(!group.containsModel("b"));
	QVERIFY(!group.containsModel("c"));

	// the clear already reported them; destroying them later reports nothing more
	delete a;
	delete b;
	delete c;
	QCOMPARE(log.removed.size(), 3);

	// a second clear has nothing left to announce
	group.clearModels();
	QCOMPARE(log.removed.size(), 3);
}


void LinkedModelGroupsTest::clearModelsAnnouncesManyModelsOnce()
{
	LinkedModelGroup group(nullptr);
	RemovalLog log;
	log.attach(group);

	const int count = 64;
	QList<AutomatableModel*> models;
	for (int i = 0; i < count; ++i)
	{
		auto model = newModel();
		models.append(model);
		group.addModel(model, QStringLiteral("m%1").arg(i));
	}
	QCOMPARE(group.modelNum(), static_cast<std::size_t>(count));

	group.clearModels();

	QCOMPARE(log.removed.size(), count);
	QCOMPARE(group.modelNum(), std::size_t{0});
	for (AutomatableModel* model : models) { delete model; }
	QCOMPARE(log.removed.size(), count);
}


void LinkedModelGroupsTest::eraseModelAnnouncesRemoval()
{
	LinkedModelGroup group(nullptr);
	RemovalLog log;
	log.attach(group);

	AutomatableModel* model = newModel();
	group.addModel(model, "x");

	QVERIFY(group.eraseModel("x"));

	QCOMPARE(log.removed.size(), 1);
	QVERIFY(log.removed.first() == model);
	QCOMPARE(group.modelNum(), std::size_t{0});
	QVERIFY(!group.containsModel("x"));

	// a name the group does not hold removes nothing and reports nothing
	QVERIFY(!group.eraseModel("x"));
	QCOMPARE(log.removed.size(), 1);

	delete model;
	QCOMPARE(log.removed.size(), 1);
}


void LinkedModelGroupsTest::modelRegisteredDuringClearSurvives()
{
	LinkedModelGroup group(nullptr);
	QList<AutomatableModel*> removed;
	AutomatableModel* late = newModel();
	QObject::connect(&group, &LinkedModelGroup::modelRemoved,
		[&group, &removed, late](AutomatableModel* model){
			removed.append(model);
			// a listener may register a model while the clear is announcing
			if (model->objectName() == QStringLiteral("a"))
			{
				group.addModel(late, "late");
			}
		});

	AutomatableModel* first = newModel();
	AutomatableModel* second = newModel();
	group.addModel(first, "a");
	group.addModel(second, "b");

	group.clearModels();

	// the clear announced the models it was called with, then stopped
	QCOMPARE(removed.size(), 2);
	QVERIFY(group.getModel("late") == late);
	QCOMPARE(group.modelNum(), std::size_t{1});

	delete late;
	QCOMPARE(removed.size(), 3);
	delete first;
	delete second;
	QCOMPARE(removed.size(), 3);
}


QTEST_GUILESS_MAIN(LinkedModelGroupsTest)
#include "LinkedModelGroupsTest.moc"
