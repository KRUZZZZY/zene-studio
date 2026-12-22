/*
 * CustomAccessTest.cpp - the 0.5.0 W3 L13 / L14 project and engine commands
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

// Complete fixture method definitions; included once after the fixture declaration.

void CustomAccessTest::workflowsAreKeptWithTheProjectWhenChosen() {
	const auto count = [] { return run(QStringLiteral("workflow.list")).result.value(QStringLiteral("count")).toInt(); };
	const QString bare = m_dir.filePath(QStringLiteral("noworkspace.mmp"));
	QVERIFY(Engine::getSong()->saveProjectFile(bare));
	QVERIFY2(!fileText(bare).contains(QStringLiteral("<workspace")), "a project that keeps nothing wrote <workspace>");
	const QJsonArray steps{QJsonObject{{QStringLiteral("command"), QStringLiteral("track.add")},
		{QStringLiteral("args"), QJsonObject{{QStringLiteral("type"), QStringLiteral("sample")}}}}};
	QVERIFY(run(QStringLiteral("workflow.save"), {{QStringLiteral("name"), QStringLiteral("shared one")}, {QStringLiteral("steps"), steps}}).ok);
	QCOMPARE(run(QStringLiteral("workflow.list")).result.value(QStringLiteral("scope")).toString(), QStringLiteral("shared"));
	QVERIFY(run(QStringLiteral("workflow.set_scope"), {{QStringLiteral("scope"), QStringLiteral("project")}}).result
		.value(QStringLiteral("changed")).toBool());
	QCOMPARE(count(), 0);  // the project's own library: the shared one is not in it
	const ControlResult kept = run(QStringLiteral("workflow.save"), {{QStringLiteral("name"), QStringLiteral("song one")}, {QStringLiteral("steps"), steps}});
	QVERIFY2(kept.ok, qPrintable(kept.errorMessage));
	QCOMPARE(kept.result.value(QStringLiteral("scope")).toString(), QStringLiteral("project"));
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(count(), 0);
	QVERIFY(run(QStringLiteral("control.redo")).ok);
	QCOMPARE(count(), 1);
	const QString with = m_dir.filePath(QStringLiteral("workspace.mmp"));
	QVERIFY(Engine::getSong()->saveProjectFile(with));
	const QString text = fileText(with);
	QVERIFY2(text.contains(QStringLiteral("<workspace")) && text.contains(QStringLiteral("song one")), "the project's workflows were not saved");
	QVERIFY2(!text.contains(QStringLiteral("shared one")), "a shared workflow travelled in the project");
	// Read back from the file: the element is the project's library again.
	ProjectWorkspace::instance().clear();
	QCOMPARE(count(), 0);
	QDomDocument doc;
	QVERIFY(doc.setContent(text));
	ProjectWorkspace::instance().load(doc.elementsByTagName(QStringLiteral("workspace")).at(0).toElement());
	QCOMPARE(run(QStringLiteral("workflow.list")).result.value(QStringLiteral("workflows")).toArray().first().toObject()
		.value(QStringLiteral("name")).toString(), QStringLiteral("song one"));
	// Shared again: the shared library comes back as it was; the project keeps its own.
	QVERIFY(run(QStringLiteral("workflow.set_scope"), {{QStringLiteral("scope"), QStringLiteral("shared")}}).ok);
	QCOMPARE(run(QStringLiteral("workflow.list")).result.value(QStringLiteral("workflows")).toArray().first().toObject()
		.value(QStringLiteral("name")).toString(), QStringLiteral("shared one"));
	QVERIFY(run(QStringLiteral("workflow.remove"), {{QStringLiteral("name"), QStringLiteral("shared one")}}).ok);
	// The project's own layout without an interface: forgetting none is NotFound, remembering needs the shell.
	ProjectWorkspace::instance().clear();
	QCOMPARE(run(QStringLiteral("window.layout_project_clear")).errorKind, ControlErrorKind::NotFound);
	QCOMPARE(run(QStringLiteral("window.layout_project_save")).errorKind, ControlErrorKind::Requires);
	QVERIFY(!run(QStringLiteral("window.layout_list")).result.value(QStringLiteral("project_layout")).toBool());
}

void CustomAccessTest::aStoppedWorkflowSaysWhereAndResumes() {
	const auto step = [](const char* command, const QJsonObject& args) {
		return QJsonObject{{QStringLiteral("command"), QLatin1String(command)}, {QStringLiteral("args"), args}};
	};
	const QJsonArray steps{step("track.list", {}), step("track.remove", {{QStringLiteral("track"), QStringLiteral("no-such-track")}}),
		step("track.list", {})};
	QVERIFY(run(QStringLiteral("workflow.save"), {{QStringLiteral("name"), QStringLiteral("stops")}, {QStringLiteral("steps"), steps}}).ok);
	const auto done = [] { return run(QStringLiteral("workflow.status")).result.value(QStringLiteral("state")).toString() == QStringLiteral("done"); };
	QVERIFY(run(QStringLiteral("workflow.run"), {{QStringLiteral("name"), QStringLiteral("stops")}}).ok);
	QTRY_VERIFY(done());
	QJsonObject status = run(QStringLiteral("workflow.status")).result;
	QCOMPARE(status.value(QStringLiteral("stopped_at")).toInt(), 1);
	QCOMPARE(status.value(QStringLiteral("failed")).toObject().value(QStringLiteral("step")).toInt(), 2);
	QVERIFY(!status.value(QStringLiteral("failed")).toObject().value(QStringLiteral("error")).toString().isEmpty());
	QCOMPARE(status.value(QStringLiteral("applied_steps")).toArray(), QJsonArray{1});
	QCOMPARE(status.value(QStringLiteral("not_run")).toArray(), QJsonArray{3});
	QVERIFY(status.value(QStringLiteral("message")).toString().contains(QStringLiteral("stopped at step 2 of 3")));

	QCOMPARE(run(QStringLiteral("workflow.resume")).result.value(QStringLiteral("retried")).toInt(), 2);
	QTRY_VERIFY(done());
	QCOMPARE(run(QStringLiteral("workflow.status")).result.value(QStringLiteral("stopped_at")).toInt(), 1);  // it fails again
	QCOMPARE(run(QStringLiteral("workflow.resume"), {{QStringLiteral("skip"), true}}).result.value(QStringLiteral("skipped")).toInt(), 2);
	QTRY_VERIFY(done());
	status = run(QStringLiteral("workflow.status")).result;
	QCOMPARE(status.value(QStringLiteral("stopped_at")).toInt(), -1);
	QCOMPARE(status.value(QStringLiteral("applied_steps")).toArray(), (QJsonArray{1, 3}));
	QCOMPARE(status.value(QStringLiteral("skipped_steps")).toArray(), QJsonArray{2});
	QCOMPARE(run(QStringLiteral("workflow.resume")).errorKind, ControlErrorKind::Refused);
	QVERIFY(run(QStringLiteral("workflow.remove"), {{QStringLiteral("name"), QStringLiteral("stops")}}).ok);
}
void CustomAccessTest::retryingADeletedFinalWorkflowStepIsRefused() {
	const auto step = [](const char* command, const QJsonObject& args) {
		return QJsonObject{{QStringLiteral("command"), QLatin1String(command)}, {QStringLiteral("args"), args}};
	};
	const QJsonArray steps{step("track.list", {}), step("track.list", {}),
		step("track.remove", {{QStringLiteral("track"), QStringLiteral("no-such-track")}})};
	const QString name = QStringLiteral("shrinking-final-step");
	QVERIFY2(run(QStringLiteral("workflow.save"), {{QStringLiteral("name"), name}, {QStringLiteral("steps"), steps}}).ok,
		"could not save the workflow under test");
	const auto done = [] { return run(QStringLiteral("workflow.status")).result.value(QStringLiteral("state")).toString() == QStringLiteral("done"); };
	QVERIFY(run(QStringLiteral("workflow.run"), {{QStringLiteral("name"), name}}).ok);
	QTRY_VERIFY(done());
	QCOMPARE(run(QStringLiteral("workflow.status")).result.value(QStringLiteral("stopped_at")).toInt(), 2);

	const QJsonArray shortened{steps.at(0), steps.at(1)};
	QVERIFY(run(QStringLiteral("workflow.save"), {{QStringLiteral("name"), name}, {QStringLiteral("steps"), shortened}}).ok);
	const ControlResult retried = run(QStringLiteral("workflow.resume"));
	QCOMPARE(retried.errorKind, ControlErrorKind::InvalidArgs);
	QCOMPARE(run(QStringLiteral("workflow.status")).result.value(QStringLiteral("stopped_at")).toInt(), 2);

	// A failed step that is still the saved workflow's final step can still be skipped to the end.
	QVERIFY(run(QStringLiteral("workflow.save"), {{QStringLiteral("name"), name}, {QStringLiteral("steps"), steps}}).ok);
	QVERIFY(run(QStringLiteral("workflow.run"), {{QStringLiteral("name"), name}}).ok);
	QTRY_VERIFY(done());
	const ControlResult skipped = run(QStringLiteral("workflow.resume"), {{QStringLiteral("skip"), true}});
	QVERIFY2(skipped.ok, qPrintable(skipped.errorMessage));
	QCOMPARE(skipped.result.value(QStringLiteral("skipped")).toInt(), 3);
	QTRY_VERIFY(done());
	const QJsonObject status = run(QStringLiteral("workflow.status")).result;
	QCOMPARE(status.value(QStringLiteral("stopped_at")).toInt(), -1);
	QCOMPARE(status.value(QStringLiteral("skipped_steps")).toArray(), QJsonArray{3});
	QVERIFY(run(QStringLiteral("workflow.remove"), {{QStringLiteral("name"), name}}).ok);
}

//! Luna new-p22-91 (defined here, not in Parts1, which is at the 500-code-line ratchet): the
//! implicit path of selection.save (no 'clips') takes the current selection - headless, the
//! control surface's selected clip, which deleting its clip does not clear - so a stale id
//! there must be dropped, not persisted. The explicit-'clips' refusal is the Parts1 case
//! aClipIdThatNamesNoClipIsRefusedByTheValidator.
void CustomAccessTest::anImplicitlySelectedClipThatNoLongerExistsIsNotSaved() {
	QVERIFY(run(QStringLiteral("range.set"), {{QStringLiteral("start"), 0}, {QStringLiteral("end"), 0}}).ok);
	QVERIFY(run(QStringLiteral("clip.select"), {{QStringLiteral("clip"), QString()}}).ok);
	const ControlResult added = run(QStringLiteral("clip.add"),
		{{QStringLiteral("track"), control::trackIdOf(m_track)}, {QStringLiteral("position"), 0}, {QStringLiteral("length"), 192}});
	QVERIFY2(added.ok, qPrintable(added.errorMessage));
	const QString clip = added.result.value(QStringLiteral("clip")).toString();
	QVERIFY(!clip.isEmpty());
	QVERIFY(run(QStringLiteral("clip.select"), {{QStringLiteral("clip"), clip}}).ok);
	// Normal path: a live selection is saved by the implicit path, clip included.
	const ControlResult live = run(QStringLiteral("selection.save"), {{QStringLiteral("name"), QStringLiteral("implicit-live")}});
	QVERIFY2(live.ok, qPrintable(live.errorMessage));
	QCOMPARE(live.result.value(QStringLiteral("clips")).toArray(), QJsonArray{clip});
	QVERIFY(run(QStringLiteral("selection.remove"), {{QStringLiteral("name"), QStringLiteral("implicit-live")}}).ok);
	const int kept = run(QStringLiteral("selection.list")).result.value(QStringLiteral("count")).toInt();
	// The clip goes away; the surface selection still names it.
	const ControlResult deleted = run(QStringLiteral("clip.delete"), {{QStringLiteral("clip"), clip}});
	QVERIFY2(deleted.ok, qPrintable(deleted.errorMessage));
	// With nothing else selected, the stale id alone is not a selection: refused, nothing stored.
	const ControlResult stale = run(QStringLiteral("selection.save"), {{QStringLiteral("name"), QStringLiteral("implicit-stale")}});
	QVERIFY2(!stale.ok, "a stale implicitly selected clip was saved as a selection");
	QCOMPARE(stale.errorKind, ControlErrorKind::Refused);
	QCOMPARE(run(QStringLiteral("selection.list")).result.value(QStringLiteral("count")).toInt(), kept);
	for (const QJsonValue& entry : run(QStringLiteral("selection.list")).result.value(QStringLiteral("selections")).toArray())
	{
		QVERIFY2(entry.toObject().value(QStringLiteral("name")).toString() != QStringLiteral("implicit-stale"),
			"the stale clip id was persisted");
	}
	// With a range selected, the stale clip is dropped and the range alone is saved - the same
	// selection an empty surface selection would have saved.
	QVERIFY(run(QStringLiteral("range.set"), {{QStringLiteral("start"), 0}, {QStringLiteral("end"), 1920}}).ok);
	const ControlResult ranged = run(QStringLiteral("selection.save"), {{QStringLiteral("name"), QStringLiteral("implicit-stale")}});
	QVERIFY2(ranged.ok, qPrintable(ranged.errorMessage));
	QVERIFY2(ranged.result.value(QStringLiteral("clips")).toArray().isEmpty(), "the stale clip id rode along with the range");
	QVERIFY(ranged.result.value(QStringLiteral("captures")).toArray().contains(QStringLiteral("range")));
	QVERIFY(!ranged.result.value(QStringLiteral("captures")).toArray().contains(QStringLiteral("clips")));
	QVERIFY(run(QStringLiteral("selection.remove"), {{QStringLiteral("name"), QStringLiteral("implicit-stale")}}).ok);
	QVERIFY(run(QStringLiteral("range.set"), {{QStringLiteral("start"), 0}, {QStringLiteral("end"), 0}}).ok);
	QVERIFY(run(QStringLiteral("clip.select"), {{QStringLiteral("clip"), QString()}}).ok);
}
