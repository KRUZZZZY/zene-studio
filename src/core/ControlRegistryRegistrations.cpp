/*
 * ControlRegistryRegistrations.cpp - the registry's COMPOSITION: which command
 *                                    groups registerControlCommands() brings up,
 *                                    and in what order.
 *
 * WHY IT IS ITS OWN TRANSLATION UNIT. registerControlCommands() is the one
 * function that knows the whole surface, so every command-group lane appends a
 * call - and usually a rationale comment - to it. The train that merged the
 * `vca.*` group and the routing surface into release/0.3.0 appended both at
 * once and the file crossed the 500-line file ratchet (502 lines, 494 before
 * the merge), so the composition MOVED here, verbatim, rather than the ratchet
 * moving for it. The seam is real: this file answers "which groups exist in
 * this configuration", ControlRegistry.cpp answers "what a command is and what
 * the registry does with one".
 *
 * The rationale for each group is on its declaration in
 * include/ControlRegistryGroups.h (which ControlRegistry.h includes); the
 * #ifdef blocks below are the only place that decides which groups a
 * configuration gets, so a group whose handler could not exist in this build is
 * never registered.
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

#include "CollabCommands.h"
#include "OscCommands.h"
#include "ControlFrontEnd.h"
#include "ControllerScript.h"
#include "ControlHardwareIoSupport.h"
#include "ControlRegistry.h"
#include "ControlWindowCommands.h"
#include "TaskCommands.h"
#include "VideoCommands.h"

// The #ifdef block in registerControlCommands() below uses the macro the build
// sets (ZENE_TELEMETRY_ENABLED); it lives in lmmsconfig.h, which reached
// ControlRegistry.cpp transitively and did NOT reach this file. Without this
// include a telemetry build would silently register neither group - the failure
// was measured (ReversibilityContractTest: "session.clear is in the table but
// not registered") and this include is the fix. Included by name rather than
// relying on another header's chain. (The session.* registrations used to sit
// behind LMMS_HAVE_SESSION_VIEW as well; ARCH-4 S10 removed that option and the
// group is unconditional now.)
#include "lmmsconfig.h"

namespace lmms
{

void registerControlCommands(ControlRegistry& registry)
{
	registerControlGroupCommands(registry);
	registerTransportCommands(registry);
	// The structural half of track.* (task #664): track.move, the arrangement's
	// order. Registered beside the transport/track group it extends, for the
	// same reason the tempo map's unit is: one group, several TUs.
	registerTrackStructureCommands(registry);
	registerTransportTempoMapCommands(registry);
	registerTransportPunchCommands(registry);
	registerTransportLoopCommands(registry);  // Q050-521: the arrangement loop
	registerRecordingCommands(registry);
	registerRecordingRecoveryCommands(registry);
	registerRecordingPlaceCommand(registry);
	// The capture-IN half of the `record.` group (0.3.0, feature rows 14 and
	// 64) and the retrospective AUDIO capture half (row 16), each its own
	// translation unit. No compile-time switch: the input path's plan is a
	// config value and the recorder is a member of the engine in every
	// configuration, so the ids are honest in every one (a build with no
	// capture device says so in record.input_get_state rather than hiding the
	// command).
	registerRecordingInputCommands(registry);
	registerRecordingRouteCommands(registry);
	registerRecordingRetroCommands(registry);
	registerMixerCommands(registry);
	registerProjectCommands(registry);
	registerProjectLifecycleCommands(registry);
	// The project-asset reference group (feature row 38): detection, hashing and
	// relink over a project FILE.
	registerProjectArchiveCommands(registry);
	registerProjectMediaCommands(registry);
	// The mmpz-git depth group (feature row 42, task #612): 3-way merge, diff,
	// conflict reporter and audible-diff wrappers around tools/mmpz-git/mmpz_git.py.
	registerProjectMmpzGitCommands(registry);

	registerSurfaceCommands(registry);
	registerMarkerCommands(registry);
	registerRangeCommands(registry);
	registerClipEnvelopeCommands(registry);
	registerClipControllerCommands(registry);
	registerClipControllerConvertCommands(registry);
	registerInputTransformCommands(registry);
	registerWarpQuantizeCommand(registry);
	registerNoteCurveCommands(registry);
	registerNoteAcrossCommand(registry);
	registerAudioSliceCommands(registry);
	registerControllerMapCommands(registry);
	registerMixerListenCommands(registry);
	registerMixerStripCommands(registry);
	registerConsoleStripCommand(registry);  // Q050-088
	registerTrackOffsetCommand(registry);  // Q050-339
	registerInputMetersCommand(registry);  // Q050-340
	registerMixerRenameCommands(registry);  // 0.5.0 theme 13: mixer.rename_channel
	registerDeviceCopyCommands(registry);
	registerPluginOrganiseCommands(registry);
	registerPluginPathsCommands(registry);
	registerRackWrapCommand(registry);
	registerRemoteCommands(registry);
	registerDrumRackCommand(registry);
	registerRecordingPassCommands(registry);
	registerMidiTakeCommands(registry);
	registerLaunchBindingCommands(registry);
	registerSessionCaptureCommand(registry);
	registerSessionAudioRecordCommands(registry);
	registerSamplerTakeCommands(registry);
	registerSlicerSliceCommands(registry);
	registerLowLatencyCommand(registry);
	registerBrowserCollectionCommands(registry);
	registerTrackPresetCommands(registry);
	registerRangeBounceCommand(registry);
	registerImportTracksCommand(registry);
	registerHandoffCommand(registry);
	registerClipArrangeCommands(registry);
	registerAutomationLaneCommands(registry);
	registerNoteShapeCommands(registry);
	registerKeyNameCommands(registry);
	registerNoteToolCommands(registry);
	registerNoteMelodyCommands(registry);
	registerNoteMoveCommands(registry);
	registerNoteHarmonyCommands(registry);
	registerNotePlaybackCommands(registry);
	registerMixerToolCommands(registry);
	registerChainToolCommands(registry);
	registerSessionPerformCommands(registry);
	registerSessionSubSceneCommands(registry);
	registerCompGroupCommands(registry);
	registerRecordToolCommands(registry);
	registerArrangeToolCommands(registry);
	registerSectionCommands(registry);
	registerFolderSpanCommands(registry);
	registerSampleToolCommands(registry);
	registerAutomationToolCommands(registry);
	registerAudioAnalysisCommands(registry);
	registerClipImportFileCommands(registry);  // 0.5.0 L04 (Q050-031)
	registerSampleRangeCommands(registry);
	registerSampleStereoCommands(registry);  // 0.5.0 L05 (Q050-106): sample.split_stereo
	registerSampleWaveformCommands(registry);  // Q050-523 (Rune E7): sample.peaks / read / release
	registerMixerMeterCommands(registry);
	registerMixerMaskingCommands(registry);  // 0.5.0 L08 (Q050-231.1)
	registerHardwareIoCommands(registry);  // 0.5.0 F1: audio.io_*, mixer.hardware_*, mixer.cue_*
	registerTrackMidiOutCommands(registry);
	registerExternalDeviceCommands(registry);  // 0.5.0 L09 (Q050-252.1): device.external_*
	registerTrackVersionCommands(registry);
	registerScoreExportCommands(registry);
	registerThemeCommands(registry);
	registerTrackLookCommands(registry);
	registerAssistantCommands(registry);
#ifdef ZENE_UPDATE_CHECK_ENABLED
	registerUpdateCheckCommands(registry);
	registerUpdateCheckWindowCommands(registry);
#endif
	registerWorkspaceCommands(registry);
	registerViewMemoryCommands(registry);
	registerHistoryJumpCommand(registry);
	registerSettingsPresetCommands(registry);
	registerTunerCommands(registry);
	registerMixerSnapshotCommands(registry);
	registerProjectInfoCommands(registry);
	registerLibraryClipCommands(registry);
	registerBrowserIndexCommands(registry);
	registerBrowserMediaCommands(registry);
	registerBrowserNavigationCommands(registry);
	registerRenderQueueCommands(registry);
	registerTrackFlattenCommands(registry);
	registerSubprojectCommands(registry);
	registerAlternativeCommands(registry);
	registerDeviceToolCommands(registry);
	registerDeviceParamCommands(registry);
	registerModulatorToolCommands(registry);
	registerRecorderCommands(registry);
	registerClipProcessCommand(registry);
	registerW3EngineCommands(registry);
	registerVideoCommands(registry);  // 0.5.0 F5 (ED-054)
	registerTaskCommands(registry);  // 0.5.0 theme 24: the background task area
	registerCollabCommands(registry);  // 0.5.0 F6 (WF-050/WF-052)
	registerOscCommands(registry);  // Q050-205: the opt-in OSC control server
	registerControllerScriptCommands(registry);  // Q050-081: Lua control-surface scripts
#ifdef ZENE_TELEMETRY_ENABLED
	// The telemetry.* group travels with the client. -DZENE_TELEMETRY=OFF
	// removes the client, so the registry must not carry ids that would
	// describe commands no handler in this binary could answer.
	registerTelemetryCommands(registry);
#endif

	registerArrangementCommands(registry);
	registerClipCommands(registry);
	// 0.5.0 Q050-040: the song editor's clip mute and the agents' share one command.
	registerClipMuteCommands(registry);
	registerClipEditsCommands(registry);
	registerClipConsolidateCommands(registry);
	registerTrackMonitorCommands(registry);
	registerPluginEditorCommands(registry);
	registerClipTrimCommands(registry);
	registerClipStateCommands(registry);  // Q050-521: clip.get_state, clip.rename
	registerProjectNotesCommands(registry);  // Rune engine gaps: project.notes_get, project.notes_set
	registerNoteAuditionCommands(registry);  // Rune engine gaps: note.audition_start, note.audition_stop
	registerPatternCommands(registry);  // Rune engine gaps: pattern.get_state, pattern.track_add, pattern.track_remove
	registerTrackParamCommands(registry);  // Rune engine gaps: track.param_list, track.param_get, track.param_set
	registerSongControllerCommands(registry);  // Rune engine gaps: songcontroller.* (the Controller Rack's controllers)
	registerMeterScopeCommand(registry);  // Rune engine lane 3: meter.scope
	registerMidiTestCommands(registry);  // Rune engine lane 3: midi.test_*
	registerLfoWaveCommands(registry);  // Rune engine lane 3: songcontroller.wave_set, track.lfo_wave_set
	registerMidiEntryCommands(registry);  // Rune engine lane 3: midi.learn_start, note.step_input_set
	registerBrowserFavoriteCommands(registry);  // Rune engine lane 3: browser.favorites_*
	// The destructive waveform editor's first slice (board card #706): the
	// sample.* group over SampleClip's non-destructive model - the generator,
	// then the four bakers - each its own translation unit. No compile-time
	// switch: the DSP is in-tree arithmetic, so the ids are honest in every
	// configuration. The interface reaches them too: a sample track's More menu
	// runs the generator as Insert Test Signal..., and a sample clip's Process
	// menu runs the bakers (docs/KNOWN-LIMITATIONS.md).
	registerSampleCommands(registry);
	registerSampleEditCommands(registry);
	registerNoteCommands(registry);
	registerNoteProbabilityCommands(registry);
	registerNoteEditCommands(registry);
	registerNoteStepCommands(registry);
	registerNoteStepFillCommands(registry);
	// Q050-211: note.step_input - step entry from a MIDI keyboard or the computer keys, one note
	// (or chord) per call, the cursor advancing by the grid step.
	registerNoteStepInputCommands(registry);
	// Q050-211: live recording - the MIDI note-on / note-off pair and the end of a take, one
	// MidiClip checkpoint per take (the note editor's Record button sends the same three).
	registerNoteRecordCommands(registry);
	registerTrackChannelCommands(registry);
	registerTrackRoutingCommands(registry);
	registerCollectMediaCommand(registry);
	registerBounceLandCommand(registry);
	registerRenderStemsCommands(registry);
	// render.sections - the song's named sections exported one file each
	// (0.5.0 L12, Q050-009). Registered beside render.stems: it renders through
	// render.render, so it belongs to the same render group.
	registerRenderSectionsCommands(registry);
	registerPluginCommands(registry);
	registerDspCommands(registry);
	registerSettingsCommands(registry);
	registerAudioTestToneCommands(registry);
	registerMidiRetroCaptureCommands(registry);
	// The MIDI controller auto-reconnection surface (0.3.0 feature-list row 18,
	// OWNER-31 item 7): the re-connection memory the MIDI clients keep, and the
	// two writes over it.
	registerMidiReconnectReadCommands(registry);
	registerMidiReconnectEditCommands(registry);
	// The controller-surface group (feature row 19): soft-takeover, LED/feedback
	// output and the mapping templates, on top of the MIDI-learn path above.
	registerControllerSurfaceCommands(registry);
	registerAutomationCommands(registry);
	registerAutomationEditCommands(registry);
	registerAutomationRampCommands(registry);
	registerWarpCommands(registry);
	// The groove pool and quantise surface (docs/GROOVE-POOL.md): no
	// compile-time switch, because the pool is a plain value on Song and the
	// arithmetic is a function over a note list, so its ids are honest in every
	// configuration.
	registerGrooveCommands(registry);
	registerScriptCommands(registry);
	// board card #708: the schedule clock beside the script group - the same
	// ScriptEngine, reached through hooks (bar/beat/transport) instead of only
	// an explicit run.
	registerLivecodeCommands(registry);
	// Q050-334.1: ordered, bounded project-change events for local control clients.
	registerEventsCommands(registry);
	registerInterfaceCommands(registry);
	// board card #712: the session-wide dynamic-tuning table (MTS-ESP
	// host-wide tuning) - the mts.* group over include/SessionTuning.h.
	registerMtsCommands(registry);
	// The session.* group: the grid is native project state since ARCH-4 S10
	// removed WANT_SESSION_VIEW, so these ids register unconditionally (the
	// groove-pool rule stated above: ids whose handlers always exist are honest
	// in every configuration). The A16 tables carry their session rows ungated
	// to match.
	registerSessionCommands(registry);
	registerSessionLaunchCommands(registry);
	// The Session View's completion halves (board task #641): the Follow Action
	// evaluation and the Arrangement Record ring, each with its own ids
	// (src/core/ControlCommandsSessionFollow.cpp, ...SessionRecord.cpp). They
	// register under the same unconditional rule as the two above.
	registerSessionFollowCommands(registry);
	registerSessionSceneFollowCommands(registry);
	registerSessionPatternCommands(registry);
	registerMcuCommands(registry);
	registerSessionRecordCommands(registry);
	registerExportCommands(registry);
	// The render/export presets (feature row 70) - the saved store and the
	// selection the next render is started with. No compile-time switch: the
	// store is a directory in the user preset tree and the applied selection is
	// a plain value, so its ids are honest in every configuration.
	registerExportPresetCommands(registry);
	registerRackCommands(registry);
	// The chain-preset group: the store and its read/capture half, then the
	// edit half (chain.apply / rename / remove), each its own translation unit.
	registerChainReadCommands(registry);
	registerChainEditCommands(registry);
	// The browser group carries no compile-time switch: it reads directories and
	// a JSON file in the config directory, both of which exist in every
	// configuration, so its ids are always honest.
	registerBrowserCommands(registry);
	// Take lanes and the composite (comping, task #600): the take half and the
	// composite half, each its own translation unit.
	registerCompCommands(registry);
	registerCompEditCommands(registry);
#ifdef LMMS_HAVE_WASM
	// The wasm.* group travels with the WASM DSP sandbox: without LMMS_HAVE_WASM
	// there is no wasmtime to host a module in, and the registry must not carry
	// ids whose handler could not exist (the rule the telemetry.* and session.*
	// groups above follow). The A16 table guards its eight rows with the same
	// #ifdef, so the two stay consistent in both directions.
	registerWasmCommands(registry);
#endif // LMMS_HAVE_WASM
	// The stem.* group travels with the offline stem-separation engine, the
	// same rule again: without LMMS_HAVE_STEM_SPLIT there is no StemJobManager,
	// no backend and no model store, so a build that configured the option OFF
	// (it defaults ON at CMakeLists.txt:130, owner decision 14) must not carry
	// these ids. The A16 table guards its seven stem rows with the same #ifdef.
#ifdef LMMS_HAVE_STEM_SPLIT
	registerStemCommands(registry);
#endif // LMMS_HAVE_STEM_SPLIT
	// The modulation layer (#602): the layer + LFO half, the route half, and the
	// per-note expression group. No compile-time switch - the layer is a plain
	// value on Song and a Note field, so its ids are honest in every
	// configuration.
	registerModulatorCommands(registry);
	registerModulatorRouteCommands(registry);
	registerNoteExpressionCommands(registry);
	// Session tempo/phase sync (D11 "Ableton Link sync"): the model in
	// include/LinkSync.h, its UDP multicast transport, and the link.* commands.
	// No compile-time switch: the model needs no audio device, no project and no
	// display, and reports its own transport's availability, so its ids are
	// honest in every configuration (docs/LINK-SYNC.md).
	registerLinkCommands(registry);
	registerLinkAudioCommands(registry);  // Q050-024: the PCM stream, apart from tempo/phase sync
	// Freeze / bounce-in-place: the offline render (include/BounceInPlace.h) and
	// the frozen take a track then plays instead of its clips. No compile-time
	// switch: the render is the product's own CLI render path and the take is a
	// plain value on Track, so its ids are honest in every configuration.
	registerFreezeCommands(registry);
	registerBusFreezeCommands(registry);  // Q050-124: the same verbs for a mixer bus
	// Folder tracks (owner items 3+20+21): a Track subclass that references its
	// children, its two modes and the named visibility sets. No compile-time
	// switch - a folder is a plain Track type and the sets are container state,
	// so its ids are honest in every configuration.
	registerTrackFolderCommands(registry);
	registerTrackRoleCommands(registry);
	// MIDI clock (0.3.0): the DAW as a clock master and as a clock slave. No
	// compile-time switch; the bound it states is in docs/KNOWN-LIMITATIONS.md.
	registerClockCommands(registry);
	// VCA / mix-and-edit groups (OWNER-31 item 11): one fader over member mixer
	// channels, plus the phase-locked multitrack edit set. No compile-time
	// switch - a group is a plain entity on the Mixer and its edit set is a list
	// of stable track ids, so its ids are honest in every configuration.
	registerVcaCommands(registry);
	// The routing surface (feature rows 27-29) and the mixer's routing verbs; the
	// rationale for each group is on its declaration in ControlRegistryGroups.h.
	registerRoutingSurfaceCommands(registry);
	// The cycle-permitted signal-graph submode (board card #709): the mixer's
	// cycle rule made optional, with PDC suspended for the loop and stated at
	// every point of use. Rationale on its declaration.
	registerFeedbackCommands(registry);
	// The editors' windows (include/ControlWindowCommands.h): the View menu's and the
	// window toolbar's toggles, which dispatch through these ids.
	registerWindowCommands(registry);
	registerShellCommands(registry);
	// The patcher node graph (feature row 69): the same graph routing.get_state
	// reads, addressed by ROLE and EDITABLE. Its own group because it writes
	// where routing.* is an inspector by decision; the rationale, the threading
	// argument and the bounds are on its declaration and in docs/PATCHER-GRAPH.md.
	registerPatcherCommands(registry);
	// The plugin scan cache and its quarantine list (feature row 46): the read
	// half, then the edit half, each its own translation unit.
	registerPluginScanCommands(registry);
	registerPluginScanEditCommands(registry);
	// Q050-090: the background rescan (scan_start / scan_status /
	// scan_cancel), its own translation unit for the same reason.
	registerPluginScanBackgroundCommands(registry);
	// CODE-4 (feature row 82): the chunking contract both plugin host paths
	// keep, and the counters their audio paths increment. The hosts are plugin
	// modules, so the counters and the command live in the core
	// (src/core/PluginHostChunking.cpp) and the modules write into them.
	registerPluginHostChunkingCommands(registry);
	// feature row 79 (board task #669): the CLAP note path and the CLAP
	// instrument's audio-output configuration - the note ports of the plug-in
	// loaded last and what the note route has carried. Same seam as the
	// chunking pair above: the counters are core-side (src/core/PluginHostNotes.cpp)
	// because the host is a plugin module.
	registerPluginHostNotesCommands(registry);
	// The crash reporter (feature row 54). No compile-time switch: the module is
	// a no-op on Windows rather than compiled out, and its read answers in every
	// configuration (reporting no directory there), so the ids are honest either
	// way and the two writers refuse, typed, when the reporter is not installed.
	registerCrashReporterCommands(registry);
	// The crash reporter's ARM pair (feature row 54, board task #643): enable and
	// disable. Same module, same no-compile-time-switch rule - on Windows nothing
	// is ever armed, install() returns false, and crash.enable refuses with that
	// reason rather than reporting an arming that did not happen.
	registerCrashControlCommands(registry);
	// Auto-mastering, wave 1 (feature rows 25 and 72; docs/AUTO-MASTERING.md):
	// the read half (the candidate set the engine generates and the last run's
	// report) and the one writer, which runs the shipped CLI action in a child
	// process. No compile-time switch: the chain, the job and the BS.1770-4
	// meter are in every configuration, so its ids are honest in every one.
	registerMasteringCommands(registry);
	registerMasteringRunCommands(registry);
	// The mastering release sequence (Q050-317.1): the ordered songs of a release with their
	// processing, fades and gaps. No compile-time switch - the candidate set it names is in
	// every configuration.
	registerMasteringSequenceCommands(registry);
	// Import detection (feature row 34: transient / BPM / key detection on
	// import). No compile-time switch: the engine's own decoder, the Qt-free
	// arithmetic and the project's `<detected-key>` field are in every
	// configuration, so its three ids are honest in every one. detect.analyze is
	// the SUGGESTION and detect.apply the acceptance (BACKLOG.md item 10's
	// "never applied silently").
	registerDetectCommands(registry);
	// The 0.3.0 note/scale/device wave (board task #648; feature-list rows 11, 66 and
	// 81): the note randomisation, transform and slide verbs, the scale.* group (read
	// half, the two context writers and the one clip-editing verb) and the registry's
	// first device.* group. No compile-time switch - every engine they drive
	// (NoteRandom, NoteTransform, ChordTable, MpeExpression) is in src/core in every
	// configuration, so their ids are honest in every one.
	registerNoteRandomCommands(registry);
	registerNoteSlideCommands(registry);
	registerNoteTransformCommands(registry);
	registerScaleCommands(registry);
	registerScaleEditCommands(registry);
	registerDeviceCommands(registry);
	// The loudness surface (feature row 24, "LUFS / loudness metering"): the live
	// master tap and the file measurement, plus the render-path report that
	// export.get_settings exposes. No compile-time switch: the BS.1770-4 meter,
	// the report and the tap are in every configuration, so its three ids are
	// honest in every one.
	registerMeterCommands(registry);
	// Linked / smart clips (feature-list row 6, board task #645): two clips that
	// share one source, so an edit to one is seen by all of them. No compile-time
	// switch - the relation is a clip attribute and the content channel is the
	// clip's own note list, so its ids are honest in every configuration. The
	// group's four ids are two translation units (the read/repair half is
	// registered by the same call chain, at its declaration).
	registerClipLinkCommands(registry);
	// Safe-start mode after a crash (feature row 77, board task #666): the crash
	// marker, the acknowledgement that says the next launch is the normal one, and
	// the load-time predicate Plugin::instantiate consults to skip third-party
	// plugin instances for the session that follows an unclean exit. Registered
	// beside the crash reporter and the scan cache because it is built on both -
	// and no compile-time switch: the module is a plain C API over files in the
	// working directory, so its ids are honest in every configuration.
	registerSafeStartCommands(registry);
	// Out-of-process hosting beyond ZynAddSubFx (feature row 80, board card #670):
	// the family table and the client-process record are the engine half
	// (include/OutOfProcessHosting.h), this group is the only surface that reads
	// them and the only way a headless instance chooses a device's hosting mode.
	// Registered unconditionally: the table answers for EVERY configuration (a
	// build with no client executable at all reports that, family by family),
	// so there is no #ifdef here and no id whose handler could not exist.
	registerOutOfProcessCommands(registry);
	// The in-app revision timeline (feature row 76, OWNER-31 item 30): list the
	// revisions a project already has - the keep-3 rotation, the interface save's
	// `<file>.bak`, the autosave and its sidecar, the project's own git history -
	// compare two of them structurally, and restore one. No compile-time switch:
	// every artefact is a file the engine already reads and writes, so its three
	// ids are honest in every configuration. The engine half is
	// include/RevisionTimeline.h; the rationale is on the declaration.
	registerRevisionsCommands(registry);
	// Standard MIDI File conductor interchange (feature row 33 of
	// docs/FEATURE-LIST-0.3.0.md): the tempo map written as, and read back
	// from, a format-1 conductor track another DAW can read. No compile-time
	// switch - the encoder and the reader are plain value code over Song's
	// tempo map and a file, both of which exist in every configuration, so
	// its ids are honest in every one.
	registerInterchangeCommands(registry);
	// DAWproject import / export (feature row 37, docs/DAWPROJECT-INTERCHANGE.md):
	// the published format read and written - tracks, clips, the tempo map and the
	// mixer, with the losses reported. No compile-time switch - the writer, the
	// reader and the ZIP container are plain value code over the session and a
	// file, both of which exist in every configuration, so its ids are honest in
	// every one.
	registerDawProjectCommands(registry);
	// The chord track, its detection and its generators (feature row 35). No
	// compile-time switch: the track is plain project state on the Song, the
	// vocabulary is the piano roll's own ChordTable and the arithmetic is a
	// function over a note list, so its ids are honest in every configuration
	// (docs/CHORD-TRACK.md, include/ControlRegistryGroups.h).
	registerChordCommands(registry);
}

} // namespace lmms
