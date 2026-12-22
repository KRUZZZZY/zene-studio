/*
 * ControlRegistry.h - the in-app command registry behind menus, shortcuts and
 *                     the agent control surface (SPEC-zene-studio.md A11-A16).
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

#ifndef LMMS_CONTROL_REGISTRY_H
#define LMMS_CONTROL_REGISTRY_H

#include <functional>

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include "ControlRegistryGroups.h"
#include "ControlUndoCoalescing.h"
#include "ControlVocabulary.h"
#include "lmms_export.h"

class QTimer;

namespace lmms
{

//! Error kinds of the control protocol. Closed set, on the wire as
//! "not_found | requires | invalid_args | busy | refused | irreversible"
//! (AGENT-TOOLING.md #4; `irreversible` added by SPEC A16 so an undo attempt on
//! a command with no inverse FAILS, typed, instead of pretending).
enum class ControlErrorKind
{
	None,
	NotFound,
	Requires,
	InvalidArgs,
	Busy,
	Refused,
	//! control.undo refuses: the last recorded command has no inverse (or its
	//! inverse is a documented manual fallback only). The message names the
	//! command, its class and the fallback.
	Irreversible,
};

//! Wire name of \p kind; empty for None.
LMMS_EXPORT QString controlErrorKindName(ControlErrorKind kind);

//! The reply to one command: exactly one of result / error is populated.
struct ControlResult
{
	bool ok = true;
	QJsonObject result;
	ControlErrorKind errorKind = ControlErrorKind::None;
	QString errorMessage;

	static ControlResult success(QJsonObject result = QJsonObject());
	static ControlResult failure(ControlErrorKind kind, const QString& message);
};

//! One registered command (SPEC A11). Every user-facing action is one of these;
//! menus, shortcuts, Lua and the agent surface must all call this entry.
struct ControlCommand
{
	QString id;             //!< stable "group.verb"
	QString group;
	QString verb;
	QString description;
	//! subset of {"display","device","human","interface"}; empty means headless-safe (SPEC A13). "interface": the Qt
	//! main window (absent in serve mode, `zene --engine`; ControlInterfaceRequirement.h).
	//! "requires" is a C++20 keyword, so the field is named requiresDecl on the
	//! C++ side; it is serialised as "requires" on the wire.
	QStringList requiresDecl;
	//! JSON-schema subset for args; see ControlRegistry::validateArgs()
	QJsonObject argsSchema;
	QJsonObject resultSchema;
	//! records a transaction per SPEC A16
	bool mutating = false;
	//! A non-mutating wrapper joins the coalescing run of the nested command it names here (its row
	//! declares the target): a burst of its calls (arrangement.nudge -> clip.move) is one undo step.
	//! Empty for every other command.
	QString coalescesWrapped;
	//! false for the liveness and bookkeeping commands (control.*) that must answer
	//! even before the engine is initialised; those report readiness themselves.
	bool requiresEngine = true;
	std::function<ControlResult(const QJsonObject& args)> handler;
};

//! The single command registry (SPEC A11). Handlers always run on the UI thread.
class LMMS_EXPORT ControlRegistry : public QObject
{
	Q_OBJECT
public:
	//! What a mutating command recorded for reversibility (SPEC A16).
	struct Transaction
	{
		QString command;
		QJsonObject before;   //!< before-state snapshot
		QJsonObject inverse;  //!< the inverse operation, serialised
		bool reversible = false;
		QString mechanism;    //!< how it is reversed, or why it cannot be
		//! The contract table's class for \c command: "true_inverse",
		//! "snapshot", "irreversible" or "not_mutating". Stamped by the registry
		//! from ReversibilityTable, so the class has ONE definition and a
		//! command cannot declare itself out of it.
		QString cls;
		//! Serialised size of this record (before + inverse + mechanism), the
		//! quantity MaxTransactionBytes bounds.
		int bytes = 0;
		/*! How many commands this ONE record covers. 1 normally; more when the
		 *  coalescing rule merged a same-command-same-target run into one undo
		 *  step - a 200-step drag is one step, so one record with commands ==
		 *  200. `before`/`inverse` describe the state BEFORE the run. */
		int commands = 1;
		/*! The serial of the journal step this record describes, 0 when its
		 *  inverse is a command rather than a step (a file revision).
		 *  control.undo compares it against the stack's oldest retained serial:
		 *  a record whose step a bound evicted must REFUSE, typed. */
		quint64 step = 0;
	};

	static ControlRegistry* instance();
	static void destroy();

	void registerCommand(const ControlCommand& command);
	bool hasCommand(const QString& id) const;
	QStringList commandIds() const;
	const ControlCommand* command(const QString& id) const;
	int commandCount() const { return m_commands.size(); }

	//! Validate, check \c requires and the engine state, then run the handler on
	//! the UI thread.
	ControlResult invoke(const QString& id, const QJsonObject& args = QJsonObject());
	/*! The application's own window running a command in this process (Q050-059.1): the same validation,
	 *  handler, collaboration tap, journal step, coalescing and transaction record as invoke(), but an
	 *  engine command needs only the engine to exist. The readiness flag (setReady) belongs to the opt-in
	 *  agent socket and is never set when the program runs without one, so an edit made in a window must
	 *  not depend on it. A refusal leaves the project as it was, exactly as it does for invoke(). */
	ControlResult invokeInProcess(const QString& id, const QJsonObject& args = QJsonObject()) { return dispatch(id, args, true); }
	//! The class an aggregate record of several mutating children carries: the weakest of their classes
	//! ("irreversible" < "snapshot" < "true_inverse"), or "" when a child has no row or is not mutating.
	static QString aggregateClassOf(const QStringList& childClasses);

	//! Queue \p fn onto the UI thread and wait for its result.
	//! How many handlers are running right now (0 with no registry): tells an edit a command makes from one the
	//! interface makes directly (Q050-334.1).
	static int runningHandlers() { return s_instance != nullptr ? s_instance->m_depth : 0; }

	/*! Cluster 997: an internal undo-replay scope. control.undo dispatches a
	 *  recorded inverse command through invoke(), so a handler cannot tell a
	 *  replay from a direct call by its arguments (the args schema forbids an
	 *  extra marker). While a replay is in flight, undoReplayActive() is true
	 *  and a store-only inverse (a browser tag/category edit) may address its
	 *  file by path alone - the tag store never reads the audio file, so the
	 *  edit restores even after the file was deleted outside the app. Direct
	 *  calls keep the existence check. Handlers all run on the UI thread
	 *  (runOnUiThread), so the counter is only touched there; it is a count,
	 *  not a bool, so nested replays compose. */
	struct UndoReplayScope
	{
		UndoReplayScope();
		~UndoReplayScope();
		UndoReplayScope(const UndoReplayScope&) = delete;
		UndoReplayScope& operator=(const UndoReplayScope&) = delete;
	};
	static bool undoReplayActive();

	static ControlResult runOnUiThread(const std::function<ControlResult()>& fn);

	//! Empty string when \p args satisfies \p schema, else a human-readable reason.
	static QString validateArgs(const QJsonObject& schema, const QJsonObject& args);

	//! Payload of control.commands_list.
	QJsonObject describeAll() const;

	//! True when nobody can answer a dialog: an agent instance, or no display (offscreen/minimal/vnc platform).
	bool isHeadless() const { return m_headless; }
	//! Sets both flags: headless means no display here (a test's way to be on, or off, a display).
	void setHeadless(bool headless) { m_headless = headless; m_displayAvailable = !headless; }
	//! True when a window can be shown: what `requires: display` checks. Unlike isHeadless() it stays true in an
	//! agent instance on a real display, so a non-modal window command (app.help) runs there.
	bool isDisplayAvailable() const { return m_displayAvailable; }
	void setDisplayAvailable(bool available) { m_displayAvailable = available; }

	//! True once the GUI is fully constructed and the initial project exists.
	//! Commands return the typed 'busy' refusal until then, so a client cannot
	//! re-enter the engine while the application is still starting up.
	static bool isEngineReady();
	static void setReady(bool ready);
	//! True once startup has finished (the registry has been told the model is
	//! up), whether or not an engine came with it. readinessReport() uses it to
	//! tell "still starting" from "started without an engine".
	static bool startupComplete();

	//! What a client needs to understand a `busy` answer (task #626): whether the
	//! engine is addressable, and when it is not, WHY. `code` is a stable reason
	//! code and `message` is actionable. The audio fields come from the engine's
	//! own device state, so "the configured device failed to open" is never a
	//! bare false. Reason codes (closed set): engine_starting (poll
	//! control.ping) · audio_device_failed (the device could not open; the
	//! engine fell back to the dummy device and is addressable, but silent) ·
	//! engine_missing (startup finished without an engine - fatal) ·
	//! control_unsupported (not started with a usable config).
	struct ReadinessReport
	{
		bool ready = false;
		QString code;
		QString message;
		bool audioStarted = true;
		QString requestedDevice;
		QString actualDevice;
	};
	static ReadinessReport readinessReport();

	//! How the control surface answers the questions the GUI would ask a human.
	//! Ask is the unchanged interactive behaviour; control.quit sets one of the
	//! others so the shutdown completes with nobody there to click (task #626).
	enum class QuitPromptAnswer
	{
		Ask,      //!< ask a human (default)
		Discard,  //!< answer the "project was modified" question with Discard
		Save,     //!< answer it with Save
	};

	//! Record the shutdown intent and, once the instance is ready, ask the
	//! application to quit through its normal path. A request that arrives
	//! before the application is ready is remembered: main() applies it after
	//! startup with applyPendingQuit(), so a client that connects at once and
	//! quits still stops the process.
	static void requestQuit(QuitPromptAnswer answer);
	static bool quitPending();
	static QuitPromptAnswer quitPromptAnswer();
	static void setQuitPromptAnswer(QuitPromptAnswer answer);
	//! Apply a quit requested before readiness. Returns true when it did.
	static bool applyPendingQuit();
	//! Stop the last-resort guard: main() calls this the moment the event loop
	//! returns, so a slow but healthy teardown is never force-exited.
	static void cancelShutdownGuard();
	/*! Run synchronously by scheduleQuit() BEFORE the quit is posted: the main
	 *  window registers one that reattaches every detached editor. Under Qt6 a
	 *  quit closes every top-level window and ANY close that is ignored cancels it,
	 *  and a detached editor ignores its close (SubWindow::eventFilter reattaches
	 *  instead) - so window.detach_all then control.quit hung until the 10 s guard
	 *  forced exit 1 (measured by the agent-surface sweep, 2026-09-29). */
	static void setPreQuitHook(std::function<void()> hook);

	/*! 0.5.0 L04 (ED-056): told of every top-level mutating command that succeeded, with its arguments -
	 *  what the macro recorder listens to. One observer at a time; an empty function removes it. A command
	 *  another command runs inside itself is not reported (it is part of the outer one). */
	using CommandObserver = std::function<void(const QString& command, const QJsonObject& args)>;
	void setCommandObserver(CommandObserver observer) { m_observer = std::move(observer); }

	//! Milliseconds the last-resort shutdown guard waits before forcing an exit.
	//! Kept deliberately long: it must never fire on a healthy shutdown.
	static constexpr int ShutdownGuardMs = 10000;

	void recordTransaction(const Transaction& tx);
	//! Record a journal edit whose asynchronous command completed after invoke() returned.
	void recordCompletedEdit(const QString& commandId, const QJsonObject& args, const QJsonObject& before,
		const QJsonObject& report, quint64 step);
	/*! An ASYNCHRONOUS command's journal step arrived after its record was written
	 *  (`mastering.run` answers with an ACK and pushes the run's ACTION checkpoint when the
	 *  render child finishes). The record that declared `applies: "journal_later"` and had no
	 *  step takes \a step, and becomes the NEWEST record: the step it describes is the
	 *  journal's top, and control.undo reads the newest record to decide which step it is
	 *  unwinding - a record left below a command that ran in the meantime makes control.undo
	 *  report the run's own step as an "unrecorded edit" (cluster 3052).
	 *
	 *  False when no such deferred record for \a commandId is retained (nothing to adopt), or
	 *  \a step is 0 (the command left no step after all): a record whose step never arrived
	 *  keeps the honest shape the ACK gave it.
	 */
	bool adoptDeferredStep(const QString& commandId, quint64 step);
	QJsonArray transactions() const;

	//! The coalescing window in force, milliseconds (0 = grouping disabled),
	//! read by control.undo_depth and set by control.set_undo_coalescing.
	int coalesceWindowMs() const { return m_coalescer.windowMs(); }
	//! Sets it; false (and unchanged) outside [0, MaxUndoCoalesceWindowMs], which
	//! the caller reports as a typed refusal.
	bool setCoalesceWindowMs(int ms) { return m_coalescer.setWindowMs(ms); }
	//! control.transactions' payload: the records plus the bounds they live
	//! within (count/bytes caps, retained bytes, evicted count, `capped`, and
	//! `refused` - records that could not be made to fit and were not retained).
	QJsonObject transactionsReport() const;
	/*! The most recent transaction, or nullptr when there is none.
	 *
	 * control.undo reads this: the contract is "undo the LAST agent command, or
	 * refuse, typed" - never "silently undo an older one".
	 */
	const Transaction* lastTransaction() const;
	/*! Q050-520: the newest record whose journal step is \a step (a step's ORIGIN serial,
	 *  ProjectJournal::topStepOrigin), or nullptr. control.undo names the step it unwinds by it when the
	 *  newest record's own step was already undone, instead of calling a recorded edit "unrecorded". */
	const Transaction* transactionForStep(quint64 step) const;
	/*! The record \a depth places below the newest - 0 is lastTransaction(), 1 the one
	 *  before it - or nullptr past the oldest.
	 *
	 * control.history_jump's record walk reads this (ControlHistoryWalk.h): a step it
	 * dispatches may append a record of its own, and the next step must not mistake
	 * that record for the one the caller asked for. A pointer into m_transactions is
	 * only valid until the next append - read what you need (step, commands) first, as
	 * control.undo does, or copy the record.
	 */
	const Transaction* transactionBelow(int depth) const;
	//! How many records are retained right now: what a walk measures its own appends against.
	int transactionCount() const { return static_cast<int>(m_transactions.size()); }
	//! Retained records evicted by the two-sided cap since the last clear.
	int evictedCount() const { return m_evicted; }
	//! Serialised bytes the retained records currently occupy.
	int retainedTransactionBytes() const { return m_recordedBytes; }
	void clearTransactions();

	//! Identifies one registered shutdown hook; 0 is "no hook".
	using ShutdownHookId = quint64;

	/*! Register a hook the shutdown path runs so the control socket unlinks
	 *  itself whatever route the process leaves by ("the socket file is removed
	 *  on exit"). HOLD THE ID: a hook captures the object that registered it, and
	 *  an object destroyed before shutdown must un-register it rather than leave
	 *  a call on freed memory behind (CODE-8; ControlServer::close() and its
	 *  destructor are the only production callers). Hooks live in a PROCESS-lifetime
	 *  store, not in the registry instance, so they survive a destroyed-and-recreated one.
	 */
	ShutdownHookId addShutdownHook(std::function<void()> hook);
	//! Un-register \p id; false when unknown (including 0), so a caller may
	//! un-register unconditionally.
	static bool removeShutdownHook(ShutdownHookId id);
	//! How many hooks are registered right now.
	int shutdownHookCount() const;
	//! Runs every registered hook once, in registration order, and clears them.
	void runShutdownHooks();

private:
	explicit ControlRegistry(QObject* parent = nullptr);
	QString checkRequires(const ControlCommand& command) const;
	//! invoke() and invokeInProcess(): they differ only in what makes an engine command addressable.
	ControlResult dispatch(const QString& id, const QJsonObject& args, bool inProcess);
	/*! Runs one handler with everything that has to happen around it: the
	 *  one-command-one-step merge, the coalescing rule and the transaction
	 *  record. Split out of invoke() so neither function carries the dispatch
	 *  and the bookkeeping (the complexity ratchet). */
	ControlResult runHandler(const std::function<ControlResult(const QJsonObject&)>& handler,
		const QString& commandId, bool mutating, const QJsonObject& args);
	//! ED-056: the observer hears a command that changed something, when no other command is running it.
	void notifyObserver(const QString& commandId, const QJsonObject& args, bool mutating, bool ok) const
	{
		if (m_observer && mutating && ok && m_depth == 0)
		{
			// Cluster new-p20-31: the edit is already recorded before this call, and the observer is a
			// best-effort recorder. Its failure must not rewrite the committed reply or skip the
			// collab/event notifications that follow, so an exception from it is swallowed here.
			try { m_observer(commandId, args); }
			catch (...) { }
		}
	}
	CommandObserver m_observer;
	int m_depth = 0;  //!< how many handlers are running (UI thread)
	int m_mutatingDepth = 0;  //!< how many MUTATING handlers are running (UI thread)
	int m_foldedNestedRecords = 0;  //!< nested mutating calls whose record was folded into an enclosing step
	int m_wrapperDepth = 0;  //!< how many NON-mutating handlers are running (wrappers and reads)
	//! A mutating call run by a non-mutating wrapper, held until the wrapper's journal step is known.
	struct NestedRecord
	{
		QString command;
		ControlResult result;  //!< the call's result, with its __transaction descriptor still in it
		QJsonObject args;      //!< the call's arguments (the coalescing key of the run it may join)
		quint64 step = 0;
	};
	QVector<NestedRecord> m_nestedRecords;
	//! Writes the held records of a wrapper: one record as itself, or ONE aggregate record for the
	//! whole merged journal step (the wrapper's name, listing the nested commands).
	void flushNestedRecords(const QString& wrapperId, const ControlResult& wrapper, quint64 step);
	//! Records, or holds for its wrapper, the step of one finished call (runHandler's tail).
	void recordCall(const QString& commandId, const QJsonObject& args, ControlResult* result, bool coalesced,
		quint64 step, bool mutating, bool changed, bool enclosedByMutating, bool enclosedByWrapper, int foldedBefore);
	//! The wrapper's one record for several held calls (two or more): the aggregate of flushNestedRecords.
	void recordAggregate(const QString& wrapperId, const ControlResult& wrapper, quint64 step,
		const QVector<NestedRecord>& held, const QStringList& nestedIds);
	//! Whether this finished call may join an earlier run (see runHandler): not a call a wrapper runs, not one a
	//! mutating call runs, and not a wrapper that joins its nested call's run instead (flushNestedRecords).
	bool mayCoalesce(const QString& commandId, bool enclosedByWrapper, bool enclosedByMutating) const;
	//! A coalescing wrapper's burst call joined the previous run: that run's record extends, not a new one.
	void extendForMergedStep(const NestedRecord& child, const ControlResult& wrapper, const QStringList& nestedIds);
	//! Stamps \a tx with the contract table's class for its command and refuses
	//! to let a handler claim an inverse the contract says does not exist.
	void stampContract(const QString& commandId, Transaction* tx) const;
	//! Records the transaction a successful mutating handler described, under
	//! the contract table's class. Split out of invoke() so one function does
	//! not carry the dispatch, the merge and the record (complexity ratchet).
	//! \a coalesced says the step was merged into the previous run's (then the
	//! record it belongs to is EXTENDED, not duplicated) and \a step is the
	//! serial of the journal step the call produced (0 when it produced none).
	void recordTransactionOf(const QString& commandId, ControlResult* result,
		bool coalesced, quint64 step);
	//! Drops the oldest records until both record caps hold. One definition,
	//! called by the append path, by a coalesced run's re-measurement and by a
	//! merged step's extension. Every record is BOUNDED before it is retained
	//! (boundRecord, ControlTransactions.cpp): its prose is counted in the budget,
	//! its inverse is kept whole when it fits and marked otherwise, and its
	//! before-state is truncated to what remains. The newest record is never
	//! dropped, so this function only has to hold the invariant it asserts - and a
	//! record that cannot be made to fit at all is refused, never retained over the
	//! cap (cluster 5020).
	void trimTransactions();
	/*! Applies the coalescing rule to the command that just ran (SPEC A16's
	 *  "undo depth and drag coalescing", task #623): merges its step into the
	 *  previous one when the contract table says this command coalesces on this
	 *  target and the run is inside the window. Defined in
	 *  ControlUndoCoalescing.cpp - this class's own member, kept out of
	 *  ControlRegistry.cpp for the file-length ratchet. */
	bool coalesceStepOf(ProjectJournal& journal, const QString& commandId,
		const QJsonObject& args, bool producedStep);
	//! The record covered one more command of the same run: the step it names is
	//! unchanged (that is what coalescing means), so the command count grows and
	//! the bytes are re-measured - and no second record is appended.
	void extendTopTransaction();

	//! Ask the application to quit through its normal path and arm the
	//! last-resort guard. Called by requestQuit() (immediately) and by
	//! applyPendingQuit() (after startup, for a request that arrived too early).
	static void scheduleQuit();

	static ControlRegistry* s_instance;
	static bool s_ready;
	static bool s_quitPending;
	static QuitPromptAnswer s_quitAnswer;
	static QTimer* s_quitGuard;
	//! Undo-replay scopes in flight (cluster 997); UI thread only.
	static int s_undoReplayDepth;

	QHash<QString, ControlCommand> m_commands;
	QVector<Transaction> m_transactions;
	//! The coalescing state of the control surface: the run in flight, and the
	//! window it is grouped in (control.set_undo_coalescing).
	control::UndoCoalescer m_coalescer;
	int m_recordedBytes = 0;
	int m_evicted = 0;
	//! Records that could not be made to fit the byte cap at all and were therefore not
	//! retained (cluster 5020): the cap is a cap, not a target.
	int m_refused = 0;
	bool m_headless;
	bool m_displayAvailable = true;
};

//! Register every command of the first control-surface slice (SPEC A12/A16).
LMMS_EXPORT void registerControlCommands(ControlRegistry& registry);
//! control.* — ping, version, commands_list, undo, redo, quit.
LMMS_EXPORT void registerControlGroupCommands(ControlRegistry& registry);
/*! control.undo_depth (read the depth, both caps, the retained bytes and the
 *  coalescing rule), control.set_undo_depth (set the caps) and
 *  control.set_undo_coalescing (set the window). The bounded-undo slice of
 *  SPEC A16's obligation; registered by registerControlGroupCommands so the
 *  group stays one group. */
LMMS_EXPORT void registerUndoBoundsCommands(ControlRegistry& registry);
//! transport.* and track.*
LMMS_EXPORT void registerTransportCommands(ControlRegistry& registry);
/*! transport.tempo_map_get / add / remove / clear / set_active - the tempo
 *  map's half of the transport group (D11, docs/TEMPO-MAP.md). It is a separate
 *  translation unit, NOT a separate group: every id keeps the `transport.`
 *  prefix, so an agent finds the map where it finds the tempo. */
LMMS_EXPORT void registerTransportTempoMapCommands(ControlRegistry& registry);
/*! transport.punch_set / punch_clear / punch_get_state - the punch in/out region
 *  of the transport (0.3.0). The engine half is Timeline's punch range
 *  (include/Timeline.h): a tick range plus an arm flag, saved with the timeline
 *  so it survives save/load, and gated by Timeline::punchCapturesAt(). The ids
 *  keep the `transport.` prefix for the same reason the tempo map's half does:
 *  a punch region belongs to the transport, and an agent finds it where it
 *  finds the transport. The AUDIO-SIDE GATE is not wired in 0.3.0 - the region
 *  and the predicate are real, and no capture path consults them yet
 *  (docs/KNOWN-LIMITATIONS.md). */
LMMS_EXPORT void registerTransportPunchCommands(ControlRegistry& registry);
/*! record.journal_begin / journal_update / journal_finish - the take journal
 *  that makes a recording in progress recoverable after an abnormal exit
 *  (0.3.0). The engine half is include/RecordingJournal.h plus TrackRecorder's
 *  own arm()/disarm() wiring; this half is the journalling verbs of the
 *  `record.` family AGENT-TOOLING.md's boarded list names. */
LMMS_EXPORT void registerRecordingCommands(ControlRegistry& registry);
/*! record.recovery_get_state / recovery_restore / recovery_discard - the
 *  recovery half of the same group, in its own translation unit (the automation
 *  and warp groups' split). What the next start does with a journal an abnormal
 *  exit left behind, and the BOUND each offer states. */
LMMS_EXPORT void registerRecordingRecoveryCommands(ControlRegistry& registry);
LMMS_EXPORT void registerRecordingPlaceCommand(ControlRegistry& registry);  //!< record.recovery_place: the take placed on a new sample track, one undo step (Q050-046)
LMMS_EXPORT void registerRecordingInputCommands(ControlRegistry& registry);  //!< record.* capture-IN half: input_get_state/set, get_state, arm_track, disarm_track/disarm_all (0.3.0, rows 14/64; docs/RECORD-INPUTS.md)
LMMS_EXPORT void registerRecordingRetroCommands(ControlRegistry& registry);  //!< record.* retro AUDIO half: retro_capture_arm/status/to_take (0.3.0, row 16; docs/RETRO-AUDIO-CAPTURE.md)
//! mixer.*
LMMS_EXPORT void registerMixerCommands(ControlRegistry& registry);
//! project.open and render.render
LMMS_EXPORT void registerProjectCommands(ControlRegistry& registry);
//! M3.2: project.new / save_as_template / import / export_midi and transport.set_metronome.
LMMS_EXPORT void registerProjectLifecycleCommands(ControlRegistry& registry);
//! project.save / project.restore_revision / project.get_state - the file-level
//! commands, whose inverse is a retained file revision rather than an object.
LMMS_EXPORT void registerProjectFilesCommands(ControlRegistry& registry);
//! track.set_arm and arrangement.get_state.
LMMS_EXPORT void registerArrangementStateCommands(ControlRegistry& registry);
//! control.surface_report - the live menu/toolbar reflection (SPEC A15).
LMMS_EXPORT void registerSurfaceCommands(ControlRegistry& registry);
//! telemetry.consent (display+human, opens the consent screen) and
//! telemetry.status (read-only: is it compiled in, is consent on, what would
//! be sent). Declared here whatever -DZENE_TELEMETRY says, but DEFINED, and
//! registered, only when the client is compiled in (ZENE_TELEMETRY_ENABLED).
LMMS_EXPORT void registerTelemetryCommands(ControlRegistry& registry);
/*! Open the telemetry consent screen - the ONE implementation behind both the
 *  Help menu's "Telemetry - what we send..." action (which declares
 *  telemetry.consent via the dynamic property "controlCommand") and that
 *  command's registry handler. SPEC A11: one action, one implementation.
 *
 *  Refuses, typed, only where no person can answer it: a platform with no
 *  display ("requires: display", include/UnattendedRun.h). An agent instance
 *  (--control-socket) on a visible display must open it from the menu - the
 *  person clicked - while socket callers are refused in the registry
 *  (`requires: human`) before this handler runs, so consent stays a human act.
 */
LMMS_EXPORT ControlResult openTelemetryConsentScreen();

//! track.add/remove/rename/set_mute/set_solo/set_arm and arrangement.get_state
LMMS_EXPORT void registerArrangementCommands(ControlRegistry& registry);
//! clip.add/move/resize/split/delete/duplicate/select
LMMS_EXPORT void registerClipCommands(ControlRegistry& registry);
//! clip.set_fade/set_gain/crossfade - the same group's fade, crossfade and
//! clip-gain commands (the fade/crossfade/clip-gain wave).
LMMS_EXPORT void registerClipEditsCommands(ControlRegistry& registry);
LMMS_EXPORT void registerClipConsolidateCommands(ControlRegistry& registry);
LMMS_EXPORT void registerTrackMonitorCommands(ControlRegistry& registry);
LMMS_EXPORT void registerPluginEditorCommands(ControlRegistry& registry);
//! clip.trim / clip.slip - the same group's EDGE-editing verbs: a head trim that
//! holds the audio still on the timeline, and a slip that moves the audio inside
//! a fixed clip rectangle. Split out of registerClipCommands' file because the
//! file ratchet is not moved for a new feature.
LMMS_EXPORT void registerClipTrimCommands(ControlRegistry& registry);
//! note.probability_set - the MIDI-depth probability verb (docs/MIDI-DEPTH.md).
LMMS_EXPORT void registerNoteProbabilityCommands(ControlRegistry& registry);
//! note.step_get_state / note.step_set - the melodic step grid view of a MIDI clip (Q050-294.1).
LMMS_EXPORT void registerNoteStepCommands(ControlRegistry& registry);
//! note.edit - several notes' position/key/length/velocity/pan/probability as one edit and
//! one undo step (the 0.5.0 note editor's gestures; docs/NOTE-EDITOR.md).
LMMS_EXPORT void registerNoteEditCommands(ControlRegistry& registry);
//! track.set_mixer_channel - which mixer channel a track plays into (0.5.0 L01).
LMMS_EXPORT void registerTrackChannelCommands(ControlRegistry& registry);
LMMS_EXPORT void registerTrackRoutingCommands(ControlRegistry& registry);
//! project.collect_media - a project's media copied beside it, references made relative (L01 E28).
LMMS_EXPORT void registerCollectMediaCommand(ControlRegistry& registry);
//! bounce.land - a track rendered onto a new audio track, the source muted (L01).
LMMS_EXPORT void registerBounceLandCommand(ControlRegistry& registry);
//! render.stems - per-track stem export through the shipped `exportstems` CLI
//! (docs/STEM-EXPORT.md).
LMMS_EXPORT void registerRenderStemsCommands(ControlRegistry& registry);
//! render.sections - the song's named sections, one bounded file each, through
//! render.render (0.5.0 L12, Q050-009).
LMMS_EXPORT void registerRenderSectionsCommands(ControlRegistry& registry);
//! note.add/remove/move/resize/velocity_set/select and roll.get_state
LMMS_EXPORT void registerNoteCommands(ControlRegistry& registry);
//! plugin.* and dsp.get_state - the device catalogue, load/unload/bypass,
//! parameters, plugin state files and presets.
LMMS_EXPORT void registerPluginCommands(ControlRegistry& registry);
//! plugin.list / load / unload / bypass.
LMMS_EXPORT void registerPluginDeviceCommands(ControlRegistry& registry);
//! plugin.param_get / plugin.param_set for a device instance or an instrument.
LMMS_EXPORT void registerPluginParameterCommands(ControlRegistry& registry);
//! plugin.state_save / state_load and plugin.preset_list / preset_load / preset_save.
LMMS_EXPORT void registerPluginStateCommands(ControlRegistry& registry);
//! plugin.preset_list / plugin.preset_load / plugin.preset_save.
LMMS_EXPORT void registerPluginPresetCommands(ControlRegistry& registry);
//! dsp.get_state - the device-chain read-back (SPEC A14).
LMMS_EXPORT void registerDspCommands(ControlRegistry& registry);
//! settings.*, audio.*, midi.* and app.version.
LMMS_EXPORT void registerSettingsCommands(ControlRegistry& registry);
//! midi.reconnect_status / midi.clients_list - the controller-assignment
//! memory the engine keeps by IDENTITY, and the live ports it is matched
//! against (0.3.0 feature-list row 18, OWNER-31 item 7).
LMMS_EXPORT void registerMidiReconnectReadCommands(ControlRegistry& registry);
//! midi.reconnect_arm / midi.reconnect_set - the mode switch and the manual
//! binding the automatic re-connection then remembers.
LMMS_EXPORT void registerMidiReconnectEditCommands(ControlRegistry& registry);
//! automation.get_state and automation.mode_set.
LMMS_EXPORT void registerAutomationCommands(ControlRegistry& registry);
//! automation.add_point / automation.remove_point / automation.clear.
LMMS_EXPORT void registerAutomationEditCommands(ControlRegistry& registry);
//! script.run and script.list.
LMMS_EXPORT void registerScriptCommands(ControlRegistry& registry);
//! warp.list/add/move/remove/set - the warp-marker editing surface of a
//! SampleClip (#597). The engine half is include/WarpMarkers.h and
//! SampleClip's own accessors; this group is what makes it drivable.
LMMS_EXPORT void registerWarpCommands(ControlRegistry& registry);
//! warp.add / warp.move / warp.remove / warp.set - the mutating half of the
//! group, in its own translation unit (the automation group's split).
LMMS_EXPORT void registerWarpEditCommands(ControlRegistry& registry);
/*! groove.list / groove.extract plus the two mutating halves - the groove pool
 *  and quantise surface (docs/GROOVE-POOL.md). The engine half is
 *  include/GrooveTemplate.h, include/GroovePool.h and NoteTransform's
 *  quantizeNotes(); this group is what makes any of it drivable: without it a
 *  groove could only be captured by editing the project file by hand, which is
 *  the gap AGENT-TOOLING.md section 1 makes a defect. */
LMMS_EXPORT void registerGrooveCommands(ControlRegistry& registry);
//! groove.apply / groove.quantize - the CLIP-editing verbs, whose inverse is
//! the clip's own journal checkpoint.
LMMS_EXPORT void registerGrooveEditCommands(ControlRegistry& registry);
//! groove.set / groove.remove / groove.rename - the POOL-editing verbs, whose
//! inverse is a recorded action checkpoint (the pool is project state the Song
//! checkpoint does not carry).
LMMS_EXPORT void registerGroovePoolCommands(ControlRegistry& registry);
/*! session.get_state / set_grid / set_quantisation / set_scene / set_slot /
 *  clear_slot / clear - the Session View grid, its cells and its scenes
 *  (SPEC-zene-studio A1). Unconditional since ARCH-4 S10 removed
 *  WANT_SESSION_VIEW: the data layer is native engine code, so every build
 *  advertises these commands. */
LMMS_EXPORT void registerSessionCommands(ControlRegistry& registry);
//! session.launch_slot / launch_scene / stop_slot / stop_all - the launch
//! requests, which queue into the audio thread's scheduler and write no project
//! state (SPEC-zene-studio A2/A3).
LMMS_EXPORT void registerSessionLaunchCommands(ControlRegistry& registry);
//! export.get_settings / export.set_dither / export.set_src_quality - the
//! render settings that outlive one OutputSettings (dither, SRC quality).
LMMS_EXPORT void registerExportCommands(ControlRegistry& registry);
//! rack.get_state/add_chain/remove_chain/set_selected, plus the macro and zone
//! halves (#599's macros and key/velocity zones). The engine half is
//! include/Rack.h, include/RackMacros.h and include/RackZones.h; this group is
//! what makes any of it drivable, and it is the ONLY way to reach a rack (the
//! engine lane's report, docs/RACKS.md section 5).
LMMS_EXPORT void registerRackCommands(ControlRegistry& registry);
//! rack.macro_add / macro_remove / macro_target_add / macro_target_remove /
//! macro_set - the macro half, in its own translation unit (the automation and
//! warp groups' split).
LMMS_EXPORT void registerRackMacroCommands(ControlRegistry& registry);
//! rack.zone_add / zone_remove / zone_resolve - the key/velocity zone half.
LMMS_EXPORT void registerRackZoneCommands(ControlRegistry& registry);
//! The command-group registration points the 0.3.0-alpha wave's last merges
//! appended - comp.*, the guard-compiled wasm.*, browser.*, modulator.* and
//! note.expression_*, and link.* - plus the retrospective MIDI capture group
//! and the two chain-preset halves, whose declarations moved there when this
//! header crossed the 500-line ratchet in the merge that brought the
//! chain-preset lane in - are declared in include/ControlRegistryGroups.h, which
//! this header includes. Same namespace and the same signatures: a caller
//! includes this header exactly as before.
//! They are the block those merges appended, taken verbatim.

//! Shared helpers for the command groups.
namespace control
{
// The id formatters and idToIndex() (trackId, clipId, noteId, channelId,
// deviceId, effectId) live in ControlVocabulary.h - one definition for the
// whole surface. See that header's comment for why.
//! A fresh "mutating command is not undone by itself" transaction record.
ControlRegistry::Transaction makeTransaction(const QString& command, QJsonObject before,
	QJsonObject inverse, bool reversible, const QString& mechanism);
//! The serialised size of one transaction record, in bytes - the quantity
//! MaxTransactionBytes bounds. ONE definition: the append path and a coalesced
//! run's re-measurement both call it, so the byte accounting cannot drift.
LMMS_EXPORT int serialisedRecordBytes(const ControlRegistry::Transaction& tx);
} // namespace control

} // namespace lmms

#endif // LMMS_CONTROL_REGISTRY_H
