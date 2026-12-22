/*
 * SessionSchedulerTestParts.h - Session View scheduler release-settings pin tests
 * Copyright (c) 2026 Zene Studio contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

//! Cluster new-p8-141: the mode and quantisation of the press govern a later
//! release. A Gate/None press released with changed Trigger/Bar settings must
//! stop immediately (the stored Gate/None), not be ignored as a Trigger or
//! wait for the bar. Same-thread scheduler, explicit processAudio() calls.
void SessionSchedulerTest::gateReleaseUsesThePressModeNotTheChangedTriggerRelease()
{
	SessionScheduler scheduler;
	scheduler.requestLaunch( 0, 0, LaunchMode::Gate, LaunchQuantisation::None );
	scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
	QCOMPARE( int( scheduler.slotPhase( 0, 0 ) ), int( SlotPhase::Playing ) );
	QCOMPARE( int( scheduler.columnState( 0 ).phase ), int( SlotPhase::Playing ) );

	scheduler.requestRelease( 0, 0, LaunchMode::Trigger, LaunchQuantisation::Bar );
	scheduler.processAudio( clock( 4 ), kFramesPerPeriod );
	QCOMPARE( int( scheduler.slotPhase( 0, 0 ) ), int( SlotPhase::Idle ) );
	QCOMPARE( int( scheduler.columnState( 0 ).phase ), int( SlotPhase::Idle ) );
}

//! Cluster new-p8-141, the other direction: a Trigger/None press released with
//! changed Gate/None settings remains Playing - Trigger ignores its release.
void SessionSchedulerTest::triggerReleaseUsesThePressModeNotTheChangedGateRelease()
{
	SessionScheduler scheduler;
	scheduler.requestLaunch( 0, 0, LaunchMode::Trigger, LaunchQuantisation::None );
	scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
	QCOMPARE( int( scheduler.slotPhase( 0, 0 ) ), int( SlotPhase::Playing ) );
	QCOMPARE( int( scheduler.columnState( 0 ).phase ), int( SlotPhase::Playing ) );

	scheduler.requestRelease( 0, 0, LaunchMode::Gate, LaunchQuantisation::None );
	scheduler.processAudio( clock( 4 ), kFramesPerPeriod );
	QCOMPARE( int( scheduler.slotPhase( 0, 0 ) ), int( SlotPhase::Playing ) );
	QCOMPARE( int( scheduler.columnState( 0 ).phase ), int( SlotPhase::Playing ) );
}

//! Cluster new-p8-141: a Gate/None press released with Gate/Bar settings stops
//! immediately at the press's None quantisation, not StopPending for the bar.
void SessionSchedulerTest::gateReleaseUsesThePressQuantisationNotTheChangedBarRelease()
{
	SessionScheduler scheduler;
	scheduler.requestLaunch( 0, 0, LaunchMode::Gate, LaunchQuantisation::None );
	scheduler.processAudio( clock( 0 ), kFramesPerPeriod );
	QCOMPARE( int( scheduler.slotPhase( 0, 0 ) ), int( SlotPhase::Playing ) );
	QCOMPARE( int( scheduler.columnState( 0 ).phase ), int( SlotPhase::Playing ) );

	scheduler.requestRelease( 0, 0, LaunchMode::Gate, LaunchQuantisation::Bar );
	scheduler.processAudio( clock( 4 ), kFramesPerPeriod );
	QCOMPARE( int( scheduler.slotPhase( 0, 0 ) ), int( SlotPhase::Idle ) );
	QCOMPARE( int( scheduler.columnState( 0 ).phase ), int( SlotPhase::Idle ) );
}
