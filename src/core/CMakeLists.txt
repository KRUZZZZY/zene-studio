# Ableton Link (WF-051, docs/LINK-SYNC.md). With the vendored library
# (LMMS_HAVE_ABLETON_LINK), src/core/AbletonLinkSession.cpp is compiled as its own
# static library in src/CMakeLists.txt so Link's asio configuration reaches that
# one translation unit only; without it, this stub implements the same header
# (include/AbletonLinkSession.h) and reports the library absent.
IF(NOT LMMS_HAVE_ABLETON_LINK)
	SET(LMMS_ABLETON_LINK_STUB_SRCS core/AbletonLinkSessionStub.cpp)
ENDIF()

# Offline stem separation (on by default, owner decision 14; see doc/STEM-SPLIT.md). The job
# manager and track builder are pure Qt and always available when the feature is enabled;
# the C++ ONNX Runtime backend is compiled only when the runtime was found.
IF(LMMS_HAVE_STEM_SPLIT)
	SET(LMMS_STEM_SRCS
		core/ExternalProcessStemSeparator.cpp
		core/StemJobManager.cpp
		core/StemModelStore.cpp
		core/StemPythonDiscovery.cpp
		# cluster 5399: the bound on the finished stem buffers a job manager keeps, in
		# its own translation unit for the file-length ratchet.
		core/StemResultRetention.cpp
		core/StemTrackBuilder.cpp
		# The agent surface of the same engine (feature row 26, task #653): the
		# socket-facing half - the instance's one job manager, its availability
		# probe and its result writer (ControlStemSupport.h) - the model-store
		# half of it, the WAV writer, and the `stem.*` group itself (its read +
		# job half and its model-store half). Inside the option because without
		# it there is no engine for any of them to drive; each file is split the
		# way this tree splits a group, for the file-length ratchet.
		core/ControlStemSupport.cpp
		core/ControlStemSource.cpp
		core/ControlStemModel.cpp
		core/ControlStemWav.cpp
		core/ControlCommandsStems.cpp
		core/ControlCommandsStemModel.cpp
		# Listed so that AUTOMOC finds the Q_OBJECT header (it lives in
		# include/StemSeparation/, not next to the .cpp).
		${CMAKE_SOURCE_DIR}/include/StemSeparation/StemJobManager.h
	)
	IF(LMMS_HAVE_ONNXRUNTIME)
		LIST(APPEND LMMS_STEM_SRCS core/OnnxRuntimeStemSeparator.cpp)
	ENDIF()
ENDIF()

# Opt-in telemetry (see docs/TELEMETRY-V1.md). The whole client is compiled only
# when the packager left the kill switch on. The consent model, the payload
# allowlist, the "what we send" builder and the networking transport are one
# client: -DZENE_TELEMETRY=OFF (the root CMakeLists.txt option) removes all of
# them from the build, so no translation unit of the client is compiled and the
# binary carries no telemetry symbol and no telemetry string. The sources are
# guarded by ZENE_TELEMETRY_ENABLED as well (see src/core/Telemetry.cpp and
# src/core/ControlCommandsTelemetry.cpp); this condition is what keeps the file
# - and its debug-info file name - out of the OFF build in the first place.
# Verified end to end by tests/telemetry-off-build.sh and
# docs/TELEMETRY-KILL-SWITCH.md.
SET(LMMS_TELEMETRY_SRCS)
IF(ZENE_TELEMETRY_ENABLED)
	LIST(APPEND LMMS_TELEMETRY_SRCS
		core/Telemetry.cpp
		core/TelemetryNetworkTransport.cpp
	)
ENDIF()

# Peer-to-peer collaboration (0.5.0 F6, WF-050/WF-052). The command group, its policy and the
# registry tap are always built (without Qt Network the ids refuse 'unavailable'); the TLS-PSK
# transport, the session and the hand-written port mapping need Qt Network.
SET(LMMS_COLLAB_SRCS
	core/CollabCommandTap.cpp
	core/CollabPolicy.cpp
	core/ControlCommandsCollab.cpp
	core/ControlReversibilityTableCollab.cpp
	# Q050-205: the OSC server's commands and its wire codec are always built; the UDP listener needs Qt Network.
	core/ControlCommandsOsc.cpp
	core/ControlReversibilityTableOsc.cpp
	core/OscBridge.cpp
)
IF(ZENE_HAVE_COLLAB)
	LIST(APPEND LMMS_COLLAB_SRCS
		core/CollabClient.cpp
		core/CollabHost.cpp
		core/CollabInvite.cpp
		core/CollabLink.cpp
		core/CollabSession.cpp
		core/CollabSessionSync.cpp
		core/PortMapping.cpp
		core/PortMappingCodec.cpp
		core/PortMappingPmp.cpp
		core/PortMappingUpnp.cpp
		core/OscServer.cpp
	)
ENDIF()

# The telemetry.* command group is the client's agent surface, so it travels with
# the client (SPEC A15). Kept in its own variable so the big source list below
# keeps the position it has always had.
# Q050-501: the update check, with its own packager switch (not telemetry's).
SET(LMMS_UPDATE_CHECK_SRCS)
IF(ZENE_UPDATE_CHECK_ENABLED)
	LIST(APPEND LMMS_UPDATE_CHECK_SRCS core/UpdateCheck.cpp core/ControlCommandsUpdateCheck.cpp)
ENDIF()
SET(LMMS_TELEMETRY_COMMAND_SRCS)
IF(ZENE_TELEMETRY_ENABLED)
	LIST(APPEND LMMS_TELEMETRY_COMMAND_SRCS core/ControlCommandsTelemetry.cpp)
ENDIF()

# The wasm.* command group is the WASM DSP sandbox's agent surface, so it travels
# with the sandbox (SPEC A11-A16, item #614). The engine half is
# src/wasm/WasmSandboxHost.{h,cpp}; this is the surface half. Kept in its own
# variable so the big source list below keeps the position it has always had, and
# registerControlCommands() guards its call with #ifdef LMMS_HAVE_WASM, so a build
# without wasmtime neither compiles these translation units nor advertises ids
# whose handler could not exist.
SET(LMMS_WASM_COMMAND_SRCS)
IF(WANT_WASM)
	LIST(APPEND LMMS_WASM_COMMAND_SRCS
		core/ControlWasmSupport.cpp
		core/ControlCommandsWasm.cpp
		core/ControlCommandsWasmEdit.cpp
		# CODE-5 (feature row 73): the pool's own state and the deterministic
		# offline render with its measured tolerance verdict.
		core/ControlCommandsWasmRender.cpp
	)
ENDIF()

# Session View data layer (native engine code since ARCH-4 S10 removed
# WANT_SESSION_VIEW). Pure Qt: the model, the clip slots and scenes, and the
# versioned <session> block.
SET(LMMS_SESSION_SRCS
		core/SessionClip.cpp
		core/SessionModel.cpp
		core/SessionScheduler.cpp
		# The published cell content + the render path's view (board card #597):
		# its own TU because SessionScheduler.h is AT the file-length limit, so
		# the new declarations' bodies cannot live beside their class.
		core/SessionPlayback.cpp
		# Q050-489: the one boundary that keeps the launcher in step with grid edits, undo, redo and pattern renumbering.
		core/SessionTransitions.cpp
		# The session.* control-surface group (SPEC A11-A16): always compiled
		# with the data layer since ARCH-4 S10 removed WANT_SESSION_VIEW.
		core/ControlCommandsSession.cpp
		core/ControlCommandsSessionLaunch.cpp
		core/ControlCommandsSessionPatterns.cpp
		# The Session View's completion halves (board task #641): Follow Actions
		# and Arrangement Record, each half in its own TU because the file-length
		# ratchet measures a file as a unit (the record group measured 518 lines
		# as one file) and because the pairing both halves share lives in
		# core/ControlCommandsSessionRecordInternal.h.
		core/SessionFollow.cpp
		core/SessionSceneFollow.cpp
		core/ControlCommandsSessionFollow.cpp
		core/ControlCommandsSessionSceneFollow.cpp
		core/ControlCommandsSessionRecord.cpp
		core/ControlCommandsSessionRecordLand.cpp
		# 0.5.0 L02 (WF-055): the audio take a launcher cell records (include/SessionAudioRecorder.h).
		core/SessionAudioRecorder.cpp
		# Q050-089.2: render.realtime's capture of the master mix (include/RealtimeExport.h).
		core/RealtimeExport.cpp
		# gui-1203: the memory the render thread touches is pinned in RAM (include/RealtimeMemory.h).
		core/RealtimeMemory.cpp
		# ...and a launched audio cell rendering its clip through its sample track (include/SessionAudioCells.h).
		core/SessionAudioCells.cpp
		core/SessionAudioBake.cpp
	)

set(LMMS_SRCS
	${LMMS_SRCS}

	core/AudioBuffer.cpp
	core/AudioBus.cpp
	core/AudioBusHandle.cpp
	core/AudioEngine.cpp
	# 0.5.0 L10 (Q050-156): the bounded input take recorded into a sampler (include/SamplerTakeRecorder.h).
	core/SamplerTakeRecorder.cpp
	# A record-armed sample track records into a clip when the transport records (include/ArmedTrackRecordClips.h).
	core/ArmedTrackRecordClips.cpp
	core/AudioEngineProfiler.cpp
	core/AudioEngineWorkerThread.cpp
	# The worker wake's platform half (Q050-167): compare-and-wait on the generation word,
	# with no mutex and no allocation on the render-side post.
	core/AudioWorkerWake.cpp
	core/AudioPortsModel.cpp
	core/AudioResampler.cpp
	# Pitch-preserving time stretch (0.3.0 feature-list row 30): WSOLA. The
	# DSP the warp/clip path selects when a clip asks for PreservePitch.
	core/AudioStretcher.cpp
	# The optional Rubber Band stretch (owner decision 12): always compiled, the
	# library calls only under LMMS_HAVE_RUBBERBAND.
	core/RubberBandStretch.cpp
	core/Appearance.cpp
	core/AutomatableModel.cpp
	core/AutomationClip.cpp
	core/AutomationClipTransforms.cpp
	core/AutomationNode.cpp
	core/AutomationRamp.cpp
	core/BandLimitedWave.cpp
	core/base64.cpp
	# Q050-486: the one bounded, validating loader for saved plug-in waveform data.
	core/WaveformData.cpp
	core/BrowserCatalog.cpp
	core/BrowserMetadata.cpp
	core/BrowserPeakCache.cpp
	core/PeakJobs.cpp
	core/BrowserSearch.cpp
	core/BrowserTagStore.cpp
	# Import detection (feature row 34 of docs/FEATURE-LIST-0.3.0.md): the Qt-free
	# arithmetic (a hand-rolled spectral-flux tempo estimate and a chroma key
	# estimate - no new dependency), the file + vocabulary half over the engine's
	# own SampleDecoder and the pre-existing ChordTable scale names, and the
	# project's detected-key field (the `<detected-key>` element a detect.apply
	# writes). No compile-time switch: all three are in every configuration.
	core/ImportDetectionDsp.cpp
	core/ImportDetectionKey.cpp
	core/ImportDetectionSpectrum.cpp
	core/ImportDetection.cpp
	core/ProjectKey.cpp
	core/BounceInPlace.cpp
	core/BounceOutputs.cpp
	core/BufferManager.cpp
	core/Clipboard.cpp
	core/ComboBoxModel.cpp
	core/ConfigManager.cpp
	core/CrashReporter.cpp
	# The arm/disarm path (crash.enable / crash.disable, board task #643) pays
	# for its room in core/CrashReporter.cpp (zero-line tolerance in the file-length
	# baseline) by splitting that file: the async-signal-safe formatters and the
	# Windows no-op half live in their own translation units.
	core/CrashReporterFormat.cpp
	# Q050-224.3: module attribution for the frames (table outside signals, rows in
	# the handler, names in the next process).
	core/CrashReporterModules.cpp
	# Q050-224.4: the report text read back as data, for crash.list_reports.
	core/CrashReporterContext.cpp
	core/CrashReporterWindows.cpp
	# Safe-start mode after a crash (feature row 77, board task #666): the crash
	# MARKER and the load-time predicate. Beside the crash reporter because it is
	# the same shape of module - a small C API over files in the working directory
	# on the main thread only - and the two lifecycles are driven together from
	# main.cpp.
	core/SafeStart.cpp
	core/ControlCommandsArrangement.cpp
	core/ControlCommandsAudioSlice.cpp
	core/ControlCommandsClip.cpp
	# clip.set_mute (0.5.0 Q050-040): the clip mute the song editor dispatches too.
	core/ControlCommandsClipMute.cpp
	core/ControlCommandsConsolidate.cpp
	core/ControlCommandsMonitor.cpp
	core/ControlCommandsPluginEditor.cpp
	# Q050-502: the Qt platform a Wayland desktop runs on, so plug-in editors can embed (XWayland).
	core/PluginWindowPlatform.cpp
	core/ControlBounceSupport.cpp
	core/ControlCommandsBounceLand.cpp
	core/ControlCommandsBrowserCollections.cpp
	core/ControlCommandsClipEdits.cpp
	core/ControlCommandsClipRecord.cpp
	core/ControlCommandsCollectMedia.cpp
	# clip.trim / clip.slip (0.3.0 verb wave): the clip group's edge-editing verbs.
	# Split into its own TU because ControlCommandsClipEdits.cpp is at the file
	# ratchet; see the header of the file for the design rule both verbs follow.
	core/ControlCommandsClipTrim.cpp
	# Linked / smart clips (feature-list row 6, board task #645): the relation
	# (include/ClipLinks.h: the group id on the clip, the mirror that propagates
	# an edit to every member), the clip.link_* commands that drive it, and the
	# helpers the group's two translation units share. See docs/LINKED-CLIPS.md
	# for the design decision and the edit-kind table.
	core/ClipLinks.cpp
	# A crossfade between a clip and one lying wholly inside it (owner decision 2026-10-08).
	core/ContainedCrossfade.cpp
	# Shared-content adjustments for linked clips: linked geometry remains per-instance (owner decision 2026-10-09).
	core/LinkedClipEdits.cpp
	core/ControlCommandsClipLink.cpp
	core/ControlCommandsClipLinkState.cpp
	# The destructive waveform editor's first slice (board card #706): the
	# sample.* group over SampleClip's non-destructive model - the generator,
	# the four bakers, the in-tree DSP they share, and their A16 row file
	# (the row file also joins ZENE_API_SRCS below, like every table file).
	core/ControlCommandsSample.cpp
	core/ControlCommandsSampleEdit.cpp
	core/SampleOperators.cpp
	core/ControlReversibilityTableSample.cpp
	# MIDI clock / MTC (0.3.0): the DAW as a clock master and as a clock slave.
	# The engine half is the MidiClock* sources below; this is the command group
	# that drives it. See docs/KNOWN-LIMITATIONS.md for the bound it states.
	core/ControlCommandsClock.cpp
	# Take lanes and the non-destructive composite (task #600): the take half,
	# the composite half, and the helpers the two share. See docs/COMPING.md.
	core/ControlCommandsComp.cpp
	core/ControlCommandsCompEdits.cpp
	core/ClipConsolidate.cpp
	core/InputMonitor.cpp
	core/ClipEdits.cpp
	core/ControlAutomationSupport.cpp
	core/ControlBrowserSupport.cpp
	core/ControlCommandsAutomation.cpp
	core/ControlCommandsAutomationEdit.cpp
	core/ControlCommandsAutomationRamp.cpp
	core/ControlCommandsBrowser.cpp
	core/ControlCommandsBrowserTags.cpp
	core/ControlCommandsControl.cpp
	core/ControlCompSupport.cpp
	core/ControlCommandsDsp.cpp
	core/ControlCommandsIdContract.cpp
	core/ControlCommandsMixer.cpp
	core/ControlCommandsMixerListen.cpp
	core/ControlCommandsMixerStrip.cpp
	core/ControlCommandsConsoleStrip.cpp
	core/ControlCommandsTrackOffset.cpp
	core/ControlCommandsInputMeters.cpp
	core/ControlCommandsMixerRename.cpp
	core/ControlCommandsDeviceCopy.cpp
	core/ControlCommandsDrumRack.cpp
	core/DrumPadState.cpp
	core/ControlCommandsHandoff.cpp
	core/ControlCommandsImportTracks.cpp
	core/ControlCommandsLaunchBindings.cpp
	core/ControlCommandsLowLatency.cpp
	core/ControlCommandsPluginOrganise.cpp
	core/ControlCommandsPluginPaths.cpp
	core/ControlCommandsRackWrap.cpp
	core/ControlCommandsRangeBounce.cpp
	core/ControlCommandsRecordingPass.cpp
	core/ControlCommandsSessionCapture.cpp
	core/ControlCommandsSessionAudioRecord.cpp
	# 0.5.0 L10 (Q050-156): record.sampler_capture / _stop / _status / _land - an input take into a sampler.
	core/ControlCommandsSamplerTake.cpp
	# 0.5.0 L10 (Q050-263): plugin.slice_get / plugin.slice_set - the per-slice SlicerT controls.
	core/ControlCommandsSlicerSlices.cpp
	core/ControlCommandsTrackPresets.cpp
	core/ControlCommandsRemote.cpp
	core/ControlDeviceMoves.cpp
	# The mixer group's routing verbs (mixer.route_to / send_to / sidechain_to /
	# route_remove) and the PDC / routing / bus / port groups - feature rows
	# 27-29 of docs/FEATURE-LIST-0.3.0.md. Separate translation units for the
	# reason the automation and warp groups are split: gate 7 measures a file.
	core/ControlMixerSupport.cpp
	core/ControlCommandsMixerRoutes.cpp
	core/ControlCommandsPdc.cpp
	core/ControlCommandsRouting.cpp
	core/ControlCommandsBus.cpp
	core/ControlCommandsPorts.cpp
	# The patcher node-graph group (feature row 69 of docs/FEATURE-LIST-0.3.0.md):
	# patcher.get_state / patcher.set_wiring, the read and the EDIT of a chain's
	# derived graph. The engine half is core/PatchWiring.cpp (the wiring as data)
	# and core/EffectChainPatcher.cpp (the rebuild that re-applies it);
	# docs/PATCHER-GRAPH.md is the design record and docs/KNOWN-LIMITATIONS.md the
	# stated bounds. Two translation units for the group itself - the read, then
	# the edit - for the reason the automation and plugin-scan groups have two:
	# gate 7 measures a file.
	core/ControlCommandsPatcher.cpp
	core/ControlCommandsPatcherEdit.cpp
	# Auto-mastering wave 1 (feature rows 25 and 72 of docs/FEATURE-LIST-0.3.0.md,
	# docs/AUTO-MASTERING.md): the group's read half and its one writing verb, each
	# its own translation unit for the reason above, plus the shared helpers (the
	# child run's report, the instance's last-run record and the bounded
	# output-directory capture SPEC A16's inverse is recorded from).
	core/ControlMasteringSupport.cpp
	core/ControlCommandsMastering.cpp
	core/ControlCommandsMasteringRun.cpp
	# 0.5.0 L12 (Q050-317.1): the release sequence of a mastering document - the model
	# (MasteringSequence.h, a ProjectSection) and the mastering.song_* commands that edit it.
	core/MasteringSequence.cpp
	core/ControlCommandsMasteringSequence.cpp
	# Import detection (feature row 34): detect.analyze (the SUGGESTION - one audio
	# file in, tempo + first transient + key out, nothing written), detect.apply
	# (the acceptance: the tempo into the tempo map and the key into the project's
	# own field, as ONE undoable step) and detect.get_state. No compile-time
	# switch.
	core/ControlDetectSupport.cpp
	core/ControlCommandsDetect.cpp
	core/ControlCommandsDetectApply.cpp
	# The loudness surface (feature row 24 of docs/FEATURE-LIST-0.3.0.md, "LUFS /
	# loudness metering"): the `meter.*` group - the live master tap and the file
	# measurement - and the passive tap it reads the master mix through
	# (include/MasterLoudnessTap.h). The measurement core itself is
	# core/LufsMeter.cpp and core/LoudnessReport.cpp, merged by earlier lanes and
	# untouched here: this group forks no DSP, it makes the merged meter
	# drivable.
	core/ControlCommandsMeter.cpp
	core/ControlCommandsMeterFile.cpp
	core/ControlCommandsMeterSpeech.cpp
	# ... which is also the group's shared JSON vocabulary and the target it
	# reports against (include/ControlMeterSupport.h), so the live readout and a
	# measured file cannot drift into two spellings of one number.
	core/MasterLoudnessTap.cpp
	# Standard MIDI File conductor interchange (feature row 33 of
	# docs/FEATURE-LIST-0.3.0.md, docs/SMF-INTERCHANGE.md): the tempo map written
	# as, and read back from, a format-1 conductor track another DAW can read.
	# Its own translation unit for the reason the automation and warp groups are
	# split - gate 7 measures a file, not a group.
	core/ControlCommandsInputTransform.cpp
	core/ControlCommandsInterchange.cpp
	# DAWproject import / export (feature row 37, docs/DAWPROJECT-INTERCHANGE.md):
	# the four dawproject.* ids. Its own translation unit for the same reason -
	# gate 7 measures a file, not a group.
	core/ControlCommandsDawProject.cpp
	# AAF import through LibAAF (WF-038): model, reader (library calls only under ZENE_HAVE_LIBAAF), builder, interchange.aaf_* ids.
	core/AafImportBuild.cpp
	core/AafImportModel.cpp
	core/AafImportRead.cpp
	core/ControlCommandsAafImport.cpp
	# The modulation layer (#602): the layer + LFO half, the route half, and the
	# per-note expression group (docs/MODULATION.md).
	core/ControlCommandsModulator.cpp
	core/ControlCommandsModulatorRoutes.cpp
	core/ControlCommandsNoteExpression.cpp
	core/ControlCommandsMidi.cpp
	core/ControlCommandsMidiTakes.cpp
	core/ControlCommandsLfoWave.cpp
	core/ControlCommandsMidiEntry.cpp
	core/ControlCommandsMidiTest.cpp
	core/ControlCommandsMidiReconnect.cpp
	core/ControlCommandsMidiReconnectEdit.cpp
	core/ControlCommandsNotes.cpp
	core/ControlCommandsNoteSelect.cpp
	# note.probability_set (0.3.0 verb wave): the MIDI-depth probability verb the
	# engine has carried since docs/MIDI-DEPTH.md and never got an id for.
	core/ControlCommandsNoteProbability.cpp
	# note.edit (0.5.0 note editor): a batch of note edits as one journal checkpoint.
	core/ControlCommandsNoteEdit.cpp
	# note.step_get_state / note.step_set (Q050-294.1): the melodic step grid view of a MIDI clip.
	core/ControlCommandsNoteStep.cpp
	# note.step_fill (Q050-294.3): a seeded shape or random fill of a clip's step columns, in the active scale.
	core/ControlCommandsNoteStepFill.cpp
	# note.step_input (Q050-211): step entry - one note or chord per call at the clip's step
	# cursor, the cursor advancing by the grid step, and the cursor store itself
	# (ControlStepInput.h): edit state, not project state.
	core/ControlCommandsNoteStepInput.cpp
	core/ControlStepInput.cpp
	# note.record_on / note.record_off / note.record_end (Q050-211): live recording's two MIDI
	# edges and the end of a take, with the take's held notes and its one undo step
	# (ControlNoteRecord.h).
	core/ControlCommandsNoteRecord.cpp
	core/ControlNoteRecord.cpp
	# The 0.3.0 note/scale/device wave (board task #648; feature-list rows 11, 66 and
	# 81): the note randomisation verbs (note.random_seed_get/_set, note.randomize),
	# the slide verbs (note.slide_set / note.slide_clear), the three note transforms,
	# the scale.* group (its shared vocabulary, its read half and its one clip-editing
	# verb) and the registry's first device.* group. Separate translation units for the
	# reason the automation, warp and mastering groups are split - Gate 7 measures a
	# file, not a group.
	core/ControlNoteShared.cpp
	core/ControlCommandsNoteRandom.cpp
	core/ControlCommandsNoteSlide.cpp
	core/ControlCommandsNoteTransform.cpp
	core/ControlScaleSupport.cpp
	core/ControlCommandsScale.cpp
	core/ControlCommandsScaleEdit.cpp
	core/ControlCommandsDevice.cpp
	core/ControlCommandsPlugin.cpp
	core/ControlCommandsPluginParams.cpp
	core/ControlCommandsPluginPreset.cpp
	core/ControlCommandsPluginState.cpp
# Cluster 2896: the host's own "absolute path" rule (plugin.state_save).
core/ControlPathRules.cpp
	# The crash reporter's agent surface (feature row 54) and the plugin scan
	# cache + quarantine group (feature row 46: the read half, then the edit
	# half). Separate translation units for the reason the automation and warp
	# groups are split - gate 7 measures a file, not a group.
	core/ControlCommandsCrash.cpp
	# The reporter's ARM pair (crash.enable / crash.disable, feature row 54, board
	# task #643), in its own TU: ControlCommandsCrash.cpp is at 476 lines.
	core/ControlCommandsCrashControl.cpp
	# Q050-224.4: the crash context (thread, fault address, frames, modules) in a
	# crash.list_reports entry.
	core/ControlCommandsCrashContext.cpp
	core/ControlCommandsPluginScan.cpp
	core/ControlCommandsPluginScanEdit.cpp
	# Q050-090: the background rescan's three commands (scan_start /
	# scan_status / scan_cancel) - their own TU for the reason the read and
	# edit halves have theirs (gate 7 measures a file, not a group).
	core/ControlCommandsPluginScanBackground.cpp
	# Safe-start mode's surface (feature row 77, board task #666): the marker, the
	# acknowledgement and the session-scoped half of the load-time predicate. Its
	# own translation unit for the reason the crash and scan groups have theirs -
	# gate 7 measures a file, not a group - and because the group is one group.
	core/ControlCommandsSafeStart.cpp
	# Its edit half (safestart.acknowledge / clear / set_skip), in its own
	# translation unit along the seam ControlCommandsAutomation.cpp /
	# ...AutomationEdit.cpp established: the read half and the pair's shared header
	# are the other two files of the same split.
	core/ControlCommandsSafeStartEdit.cpp
	# Out-of-process hosting's surface (feature row 80, board card #670): the
	# family table and the client-process record are the engine half
	# (core/OutOfProcessHosting.cpp), and the group's reads and writes are split
	# along the same seam as the safestart pair above. In LMMS_SRCS unconditionally
	# - the group exists in every configuration, because the table's whole job is
	# to say what THIS build can and cannot host out of process.
	core/ControlCommandsOutOfProcess.cpp
	core/ControlCommandsOutOfProcessEdit.cpp
	# ... and its helper half (the device resolution, the four-source state
	# resolution and the wire shapes), split off when the reads file crossed the
	# 500-line file ratchet with them in it.
	core/ControlCommandsOutOfProcessSupport.cpp
	core/OutOfProcessHosting.cpp
	# plugin.host_chunking (feature row 82, CODE-4): the chunking contract both
	# host paths keep and the counters their audio paths increment. In the core
	# because the hosts are plugin modules: this is what makes the property
	# observable from --control-socket. Two files on the usual seam - the
	# counters (no engine dependency, so the host tests compile them next to the
	# host sources) and the command itself.
	core/PluginHostChunking.cpp
	core/ControlCommandsHostChunking.cpp
	# plugin.host_notes (feature row 79, board task #669): the CLAP note path's
	# contract and the counters it increments - the note ports and audio layout
	# of the plug-in loaded last, and the events the MIDI route pushed,
	# delivered and had refused. The same seam as the chunking pair above, and
	# for the same reason: the host is a plugin module and the command is not.
	core/PluginHostNotes.cpp
	core/ControlCommandsHostNotes.cpp
	core/ControlCommandsArrangementState.cpp
	core/ControlCommandsProject.cpp
	core/ControlRenderJob.cpp
	core/ControlRenderStaging.cpp
	core/ControlCommandsProjectFiles.cpp
	# Cluster 1175: the session half of a revision restore. The ledger records which session state a restore that
	# undoes a project.save puts back; the steps file holds project.restore_revision's recorded undo/redo and its
	# transaction (split out so the handler stays inside the complexity and file-length gates).
	core/ControlSessionLedger.cpp
	core/ControlRestoreSteps.cpp
	# M3.2: the File menu / toolbar verbs the registry lacked (project.new, ...).
	core/ControlCommandsProjectLifecycle.cpp
	# The in-app revision timeline (feature-list row 76, OWNER-31 item 30): the
	# list/compare/restore surface over the revision artefacts the engine already
	# writes. Its engine half is include/RevisionTimeline.h, split across three
	# translation units - the timeline itself, its git half (the one child
	# process) and the structural comparison - and its A16 rows live in
	# ControlReversibilityTableRevisions.cpp.
	core/ControlCommandsRevisions.cpp
	core/RevisionTimeline.cpp
	core/RevisionTimelineGit.cpp
	core/RevisionTimelineCompare.cpp
	# render.stems (0.3.0 verb wave): per-track stem export through the CLI path the
	# product already ships (`lmms exportstems`), with the same declared bound every
	# render-running command carries - see the file header and docs/RENDER-CHILD-WAIT.md.
	core/ControlCommandsRenderStems.cpp
	# render.sections (0.5.0 L12, Q050-009): the song's named sections exported one
	# bounded file each, through render.render.
	core/ControlCommandsRenderSections.cpp
	# render.realtime (Q050-089.2): the project played through the device, so hardware inserts are heard.
	core/ControlCommandsRenderRealtime.cpp
	core/ControlCommandsRack.cpp
	core/ControlCommandsRackMacros.cpp
	core/ControlCommandsRackZones.cpp
	core/ControlCommandsScript.cpp
	# board card #708: the livecode.* group - schedule a Lua script for
	# evaluation on bar/beat/transport boundaries (the clock's surface).
	core/ControlCommandsLivecode.cpp
	core/ControlCommandsExport.cpp
	# The render/export preset store (feature row 70): the saved presets and the
	# settings the NEXT render is started with, plus the group's A16 rows. The
	# applied preset becomes the render CHILD's own command line
	# (controlExportPresetRenderArgs), so there is no second render path.
	core/ControlCommandsExportPresets.cpp
	core/ControlExportPresetSupport.cpp
	core/ControlRenderOptions.cpp
	# board card #709: the feedback.* group - the cycle-permitted
	# signal-graph submode (get_state / enable / disable) and its engine seam.
	core/ControlCommandsFeedback.cpp
	core/ControlCommandsFreeze.cpp
	# Q050-124: freeze.bus / freeze.unfreeze_bus and the bus's frozen take.
	core/ControlCommandsBusFreeze.cpp
	core/MixerBusFreeze.cpp
	# The session tempo/phase sync model and its wire (D11 "Ableton Link sync"):
	# the model, the transport seam, the UDP multicast transport, and the
	# link.* commands that make the whole of it drivable. See docs/LINK-SYNC.md.
	core/ControlCommandsLink.cpp
	core/ControlCommandsLinkAudio.cpp
	core/LinkAudioStream.cpp
	core/LinkAudioSocket.cpp
	core/LinkAudioCodec.cpp
	core/LinkSync.cpp
	core/LinkSyncWire.cpp
	core/LinkUdpTransport.cpp
	# The real Ableton Link backend (WF-051): the UI-thread bridge, the
	# audio-thread follower Song::processNextBuffer() calls, and the pure
	# phase-lock arithmetic it uses. They compile in every build - against the
	# stub session when the library is not (AbletonLinkSessionStub.cpp).
	core/AbletonLinkBridge.cpp
	core/LinkAudioFollower.cpp
	core/LinkPhaseLock.cpp
	core/ControlCommandsSettings.cpp
	core/ControlCommandsSurface.cpp
	# track.move: the structural half of track.* (task #664, feature row 75) - the
	# arrangement's ORDER as a drivable, undoable operation. Its own TU because
	# ControlCommandsArrangement.cpp is at the file-length ratchet.
	core/ControlCommandsStructure.cpp
	${LMMS_TELEMETRY_COMMAND_SRCS}
	${LMMS_UPDATE_CHECK_SRCS}
	core/ControlCommandsTransport.cpp
	core/ControlCommandsTrackChannel.cpp
	core/ControlCommandsTrackRouting.cpp
	core/ControlTrackRouting.cpp
	core/ControlCommandsTrackFolder.cpp
	core/ControlCommandsTrackRole.cpp
	core/ControlTrackRoleLinks.cpp
	core/ControlCommandsTrackFolderSets.cpp
	# VCA / mix-and-edit groups (OWNER-31 item 11): the group+entity half, the
	# mix half (fader/mute/solo/membership) and the phase-locked edit half, each
	# its own translation unit (the folder-track, session, warp, rack, comp and
	# automation groups' split, for the file-length ratchet).
	core/ControlCommandsVca.cpp
	core/ControlCommandsVcaMix.cpp
	core/ControlCommandsVcaNest.cpp
	core/ControlCommandsVcaEdit.cpp
	# R3.5: the phase-locked split, trim, slip and fade.
	core/ControlCommandsVcaEditMore.cpp
	core/ControlCommandsVcaEditSet.cpp
	core/TrackContainerFolders.cpp
	# The bounded-undo slice: the depth caps, the coalescing window, and the
	# commands that expose them (SPEC A16, task #623).
	core/ControlCommandsUndo.cpp
	core/ControlUndoRefusal.cpp
	core/SelfProcess.cpp
	core/ControlInterfaceRequirement.cpp
	core/ControlTransportEvents.cpp
	core/ControlControllerEvents.cpp
	# WF-033: the undo history saved with the project - the policy and section,
	# its two commands, and the journal's snapshot carriage.
	core/UndoHistory.cpp
	core/ControlCommandsUndoHistory.cpp
	core/ControlCommandsTransportMap.cpp
	core/ControlTempoMapState.cpp
	# Punch in/out (0.3.0): the transport's punch region, on the transport group.
	core/ControlCommandsPunch.cpp
	# Q050-521 (Rune E5): transport.loop_get / loop_set, and clip.get_state / clip.rename with clip.move's
	# move to another track.
	core/ControlCommandsTransportLoop.cpp
	core/ControlCommandsClipState.cpp
	# Rune engine gaps (2026-12-02): the project notes, also kept without the interface.
	core/ControlCommandsProjectNotes.cpp
	# Rune engine gaps (2026-12-02): one auditioned note.
	core/ControlCommandsNoteAudition.cpp
	# Rune engine gaps (2026-12-02): the Pattern Editor's own tracks.
	core/ControlCommandsPattern.cpp
	# Rune engine gaps (2026-12-03): a track's own knobs (volume, panning, pitch and the rest).
	core/ControlCommandsTrackParams.cpp
	# Rune engine gaps (2026-12-03): the song's LFO and peak controllers (the Controller Rack).
	core/ControlCommandsSongController.cpp
	core/ControlCommandsSongControllerConnect.cpp
	# Rune engine lane 3 (2026-12-21): the phase scope read and the file browser's favourites.
	core/ControlCommandsBrowserFavorites.cpp
	core/ControlCommandsMeterScope.cpp
	# Recording crash recovery (0.3.0): the take journal and the two halves of the
	# record.* group (the journalling verbs and the recovery verbs).
	core/ControlCommandsRecording.cpp
	core/ControlCommandsRecordingRecovery.cpp
	core/ControlCommandsRecordingPlace.cpp
	core/ControlRecordingSupport.cpp
	# The recording engine surface (0.3.0, feature rows 14/16/64): the capture
	# IN path's plan and live state, the N-channel staging stage between a
	# capture thread and the render thread, the retrospective AUDIO capture and
	# its ring, and the group's two new command halves (the arm/input verbs and
	# the retro-capture verbs). docs/RECORD-INPUTS.md is the design record.
	core/AudioInputPath.cpp
	core/AudioWideInputStage.cpp
	core/RetroAudioCapture.cpp
	core/ControlCommandsRecordingInput.cpp
	core/ControlCommandsRecordingRoutes.cpp
	core/ControlCommandsRecordingRetro.cpp
	core/ControlCommandsWarp.cpp
	core/ControlCommandsWarpEdit.cpp
	core/ControlCommandsWarpQuantize.cpp
	# The groove pool and quantise surface (docs/GROOVE-POOL.md): the engine
	# value type and its extraction/application arithmetic, the project's named
	# pool, the group's shared helpers, its read half and its two mutating
	# halves.
	core/GrooveTemplate.cpp
	core/GroovePool.cpp
	core/ControlGrooveSupport.cpp
	core/ControlCommandsGroove.cpp
	core/ControlCommandsGrooveEdit.cpp
	core/ControlCommandsGroovePool.cpp
	${LMMS_WASM_COMMAND_SRCS}
	core/ControlDeviceCatalogue.cpp
	core/ControlDeviceHosted.cpp
	core/ControlDeviceState.cpp
	core/ControlDevicePlacement.cpp
	core/ControlDeviceSupport.cpp
	# The VST3 half of the device catalogue (feature row 78, board task #668):
	# plugin.list enumerates the VST3 host's own classes and plugin.load loads
	# one onto a track, the same shape the LADSPA and LV2 halves have
	# (core/ControlDeviceHosted.cpp). Its own translation unit so neither of
	# those files grows for a format they do not own.
	core/ControlDeviceVst3.cpp
	core/ControlDeviceVst2.cpp
	core/LegacyVst2Conversion.cpp
	# The CLAP half of the device catalogue (feature row 79, board task #669):
	# plugin.list enumerates the CLAP hosts' own classes - the effect host's and
	# the instrument host's this lane adds - and plugin.load loads one onto a
	# track. Its own translation unit, the same rule as the VST3 half above.
	core/ControlDeviceClap.cpp
	# Q050-491: the Audio Unit half of the catalogue, and the format-neutral AU rules (component ids,
	# scan-cache records and quarantine, status names) it and the macOS-only hosts share.
	core/ControlDeviceAu.cpp
	core/AuComponent.cpp
	# The chain PRESET store and the chain.* group (the 0.3.0 ladder's
	# "plugin-chain presets", OWNER-31 item 2): the store, its read/capture half
	# and its edit half. A chain preset is NOT a rack chain - see
	# control/ControlCommandsChain.cpp.
	core/ControlChainPresetSupport.cpp
	core/PresetBindings.cpp
	core/ControllerScript.cpp
	core/ControlCommandsControllerScripts.cpp
	core/ControlCommandsChain.cpp
	core/ControlCommandsChainEdit.cpp
	# The chord engine (feature row 35): the read-only view over the piano roll's
	# existing ChordTable, the persistent chord track, the detector and the
	# seeded progression generator. No new vocabulary: every name comes from
	# InstrumentFunctionNoteStacking::ChordTable. See docs/CHORD-TRACK.md.
	core/ChordVocabulary.cpp
	core/ChordTrack.cpp
	core/ChordDetect.cpp
	core/ChordProgression.cpp
	# ... and its command group: the read half + the shared wire helpers, then
	# the track-editing verbs and the two generators (the automation, warp and
	# chain groups' split - and here the split is also the A16 seam: the track
	# verbs record an action checkpoint, the generators reverse through the
	# clip's own checkpoint).
	core/ControlChordSupport.cpp
	core/ControlCommandsChord.cpp
	core/ControlCommandsChordEdit.cpp
	core/ControlCommandsChordWrite.cpp
	core/ControlEditSupport.cpp
	core/ControlModulationSupport.cpp
	core/ControlRackSupport.cpp
	core/ControlRegistry.cpp
	core/ControlHandlerGuard.cpp
	core/ControlRegistryShutdown.cpp
	# The undo-record bookkeeping of nested and wrapped commands (aggregate records, merged runs).
	core/ControlRegistryRecords.cpp
	# The registry's COMPOSITION - which command groups exist and in what order -
	# split out of ControlRegistry.cpp when the vca group and the routing surface
	# were merged into the same train and pushed it over the file-length ratchet.
	core/ControlRegistryRegistrations.cpp
	core/ControlReversibility.cpp
	# The contract table's three blocks, split by what the inverse IS (a live
	# checkpoint / a bounded recorded state / nothing): see
	# include/ControlReversibility.h.
	core/ControlReversibilityTable.cpp
	# The live-checkpoint rows, split out of the join file when the wave-2
	# join entries took it to the file-length ratchet (a move, not a rewrite).
	core/ControlReversibilityTableLive.cpp
	core/ControlReversibilityTableAction.cpp
	# The sample-accurate automation group's two rows (feature row 9, board task
	# #646): a live-checkpoint row and a read, joined into reversibilityRowTable().
	core/ControlReversibilityTableAutomationRamp.cpp
	core/ControlReversibilityTableChain.cpp
	core/ControlReversibilityTableMidiReconnect.cpp
	# The STRUCTURAL group's four action rows - created / reordered / deleted
	# track, removed device (task #664, feature row 75). Its own TU for the same
	# reason as the chain rows: the action table was at the file ratchet.
	core/ControlReversibilityTableStructure.cpp
	core/ControlReversibilityTablePassive.cpp
	core/ControlReversibilityTableSnapshot.cpp
	core/ControlReversibilityTableTrackFolder.cpp
	core/ControlReversibilityTableVca.cpp
	# The routing surface's rows (feature rows 27-29 and the mixer group's
	# routing verbs): a GROUP's rows whatever their class, joined by
	# reversibilityRowTable() exactly as the folder-tracks group's are.
	core/ControlReversibilityTableRouting.cpp
	# The 0.3.0 verb wave's three LIVE-checkpoint rows (clip.trim, clip.slip,
	# note.probability_set). Its own TU because ControlReversibilityTable.cpp is at
	# the file ratchet; reversibilityRowTable() joins it, so the block keeps ONE
	# row count and each row's class still comes from the row.
	core/ControlReversibilityTableVerbs.cpp
	# Q050-521: the rows of transport.loop_*, clip.get_state and clip.rename.
	core/ControlReversibilityTableRuneLink.cpp
	# The plugin scan-cache and crash-reporter groups' rows (feature rows 46
	# and 54), in their own file for the reason the routing surface's rows are:
	# the passive block and the live block are both at the file-length cap.
	core/ControlReversibilityTableScanAndCrash.cpp
	# The safestart.* group's four rows (feature row 77, board task #666): one
	# not_mutating read and the group's three irreversible writers. A GROUP file on
	# the same seam as the scan-and-crash rows above - the class comes from each
	# row, not from the file - and its own TU because the files it would otherwise
	# join are both at the file-length ratchet.
	core/ControlReversibilityTableSafeStart.cpp
	# The oop.* group's five rows (feature row 80, board card #670): two
	# not_mutating reads and the three irreversible writers, each with its own
	# reason and fallback. A GROUP file on the same seam as the safestart rows
	# above, joined into reversibilityRowTable() by one entry.
	core/ControlReversibilityTableOutOfProcess.cpp
	# The auto-mastering group's three rows (feature rows 25 and 72): one
	# recorded-action true_inverse row and the group's two not_mutating
	# inspectors. A GROUP file on the same seam as the routing rows above.
	core/ControlReversibilityTableMastering.cpp
	# The import-detection group's three rows (feature row 34): one recorded-action
	# true_inverse row (detect.apply writes the tempo map AND the project's own
	# detected-key field, neither of which a live checkpoint reaches) and the two
	# not_mutating inspectors. A GROUP file on the same seam as the rows above.
	core/ControlReversibilityTableDetect.cpp
	# The 0.3.0 note/scale/device wave's A16 rows (board task #648): a GROUP file on the
	# same seam as the folder, vca, routing, scan-and-crash and mastering files - the
	# class comes from each row, not from the file.
	core/ControlReversibilityTableNoteScale.cpp
	# The `stem.*` group's seven not_mutating rows (feature row 26, task #653):
	# the offline stem engine's read verb, its four job verbs and its two
	# model-store verbs. ALWAYS compiled, like every other table file, and EMPTY
	# (a count of 0) when WANT_STEM_SPLIT is off and the ids do not exist - so
	# the join in ControlReversibility.cpp needs no guard and the release
	# configuration's row count is untouched.
	core/ControlReversibilityTableStems.cpp
	# The loudness feature's four rows (feature row 24): meter.get_state,
	# meter.measure_file, meter.arm and the same feature's render-path half,
	# export.set_loudness_report. A GROUP file on the same seam as the rows
	# above.
	core/ControlReversibilityTableMeter.cpp
	# The render/export preset store's rows (feature row 70): three
	# recorded-action true_inverse rows and the group's one not_mutating read. A
	# GROUP file on the same seam as the mastering and routing rows above.
	core/ControlReversibilityTableExportPresets.cpp
	core/ControlReversibilityTableRecording.cpp
	# The `revisions.*` group's THREE rows (feature-list row 76): two
	# not_mutating reads and the one recorded-action true_inverse restore. Its own
	# file because both the live block and the passive block sit at this fork's
	# 500-line file ratchet - the same reason the recording and meter files exist.
	core/ControlReversibilityTableRevisions.cpp
	# The interchange group's four rows (feature row 33: the Standard MIDI File
	# conductor track). A GROUP file on the same seam as the mastering rows
	# above, and it exists because ControlReversibilityTable.cpp is at 499 of the
	# 500 lines the file ratchet allows.
	core/ControlReversibilityTableInterchange.cpp
	# The dawproject.* group's four rows (feature row 37: the published DAWproject
	# format read and written; three not_mutating, one recorded-action
	# true_inverse for the whole-session import). A GROUP file on the same seam as
	# the interchange and chord rows above - the class comes from each row, not
	# from its file.
	core/ControlReversibilityTableDawProject.cpp
	# The chord group's nine rows (feature row 35): three not_mutating reads, four
	# recorded-action true_inverse rows for the track edits, two live-checkpoint
	# rows for the generators. A GROUP file on the same seam as the routing and
	# mastering rows above - the class comes from each row, not from its file.
	core/ControlReversibilityTableChord.cpp
	# The project-asset reference group's three rows (feature row 38): the two
	# not_mutating inspectors of a project FILE and the one recorded-action
	# true_inverse row the relink's file write needs. A GROUP file on the same
	# seam as the routing and mastering rows above.
	core/ControlReversibilityTableArchive.cpp
	# project.missing_assets / project.hash_assets / project.relink, the engine
	# half of feature row 38 split into its DOCUMENT, SCAN/HASH and WRITE
	# translation units (the automation/warp/vca/chain read-edit split, for the
	# file-length ratchet): reading the project document, scanning it and hashing
	# its media, and the relink rewrite, sharing
	# core/ControlProjectAssetsShared.h.
	core/ControlCommandsProjectArchive.cpp
	core/ControlProjectAssets.cpp
	core/ControlProjectAssetsDocument.cpp
	core/ControlProjectAssetsRelink.cpp
	# project.media_usage / project.media_cleanup (Q050-121): the Project Media inventory
	# (per-file usage counts, unused local assets, distinct missing/external states) and the
	# irreversible cleanup of selected still-unused files. Built on ControlProjectAssets' scan.
	core/ControlProjectMedia.cpp
	core/ControlCommandsProjectMedia.cpp
	core/ControlProjectTransplantChannels.cpp
	# The mmpz-git depth group (feature row 42, task #612): the control-surface
	# wrappers around tools/mmpz-git/mmpz_git.py.
	core/ControlCommandsProjectMmpzGit.cpp
	core/ControlReversibilityTableMmpzGit.cpp
	# The plugin.host_chunking row (feature row 82, CODE-4). One row in its own
	# file for the same reason: a file-length cap, not a group boundary.
	core/ControlReversibilityTableHostChunking.cpp
	# The plugin.host_notes row (feature row 79, board task #669): the CLAP note
	# path and the instrument's audio-output configuration. One row in its own
	# file for the same reason as the row above - a file-length cap, not a group
	# boundary.
	core/ControlReversibilityTableClapInstrument.cpp
	# The wasm.pool / wasm.render_offline rows (feature row 73, CODE-5), for the
	# same reason: the passive block that holds the rest of the wasm.* rows is at
	# the file-length cap.
	core/ControlReversibilityTableWasmRender.cpp
	# The automation-mode group's two rows (feature-list rows 10 and 63,
	# board task #647). A GROUP file on the same seam as the mastering and
	# routing rows above.
	core/ControlReversibilityTableAutomationModes.cpp
	# The Session View completion halves' six rows (board task #641, the #596
	# work): Follow Actions and Arrangement Record. A GROUP file on the same
	# seam, and it exists because the two files the other session.* rows live in
	# are at the file-length ratchet (include/ControlRegistry.h at 502 lines, and
	# the passive block at its limit). Joined into reversibilityRowTable() by ONE
	# entry. The rows are unconditional since ARCH-4 S10 removed
	# WANT_SESSION_VIEW (the wasm render rows keep their own wasmtime guard).
	core/ControlReversibilityTableSessionView.cpp

	# the controller.* group (feature row 19, board task #651): MIDI controller
	# soft-takeover, LED/feedback output and the mapping templates.
	core/ControlCommandsController.cpp
	# ... and its four FILE verbs (template save/list/apply/delete), split off at
	# the 500-line ratchet so both files stay under it.
	core/ControlCommandsControllerMap.cpp
	core/ControlCommandsControllerTemplates.cpp
	# The controller.* rows (feature row 19, board task #651): the MIDI controller
	# surface's soft-takeover, LED feedback and mapping templates. Two
	# not_mutating read verbs and five snapshot rows, in their own file so the
	# capped join file and the passive block both stay untouched.
	core/ControlReversibilityTableController.cpp
	# The livecode.* rows (board card #708): two snapshot rows and the
	# not_mutating read of the schedule clock, in their own group file.
	core/ControlReversibilityTableLivecode.cpp
	# board card #712: the session-wide dynamic-tuning table (mts.* group) -
	# the engine object (three TUs: the table, the .scl/.kbm parsers, the
	# MTS-ESP publication - split for the file-length ratchet), the group
	# itself, its A16 row file, and the vendored MTS-ESP master/client API the
	# table publishes through (thirdparty/mts-esp/, 0BSD - see the README
	# beside them; BOTH TUs compile, so the "these two files build in a
	# GPLv2 tree" claim is measured, not claimed).
	core/SessionTuning.cpp
	core/SessionTuningScala.cpp
	core/SessionTuningMtsEsp.cpp
	core/ControlCommandsMts.cpp
	core/ControlReversibilityTableMts.cpp
	# The window.* group's rows (040/survey-fixes); the group itself is src/gui.
	core/ControlReversibilityTableWindow.cpp
	core/ControlReversibilityTableCustomisation.cpp
	core/ControlReversibilityTableMixing.cpp
	core/ControlReversibilityTableDevices.cpp
	core/ControlReversibilityTableW3Custom.cpp
	core/ControlReversibilityTableW3Library.cpp
	core/ControlReversibilityTableW3Devices.cpp
	core/ControlReversibilityTableW3Engine.cpp
	core/ControlReversibilityTableArranger.cpp
	core/ControlReversibilityTableShell.cpp
	${CMAKE_SOURCE_DIR}/thirdparty/mts-esp/libMTSClient.cpp
	${CMAKE_SOURCE_DIR}/thirdparty/mts-esp/libMTSMaster.cpp
	# ControllerSurface.cpp - the mapping-template store of the controller
	# surface (feature row 19, board task #651). Missed by the lane's WIP commit
	# cbb717660: the file was written but never added to this list, so nothing
	# built it.
	core/ControllerSurface.cpp
	# The transaction record's accounting, and the rule that decides when two
	# commands are one undo step.
	core/ControlTransactions.cpp
	core/ControlUndoCoalescing.cpp
	core/ControlSchema.cpp
	core/ControlVocabulary.cpp
	core/ControlServer.cpp
	core/ControlRequestLine.cpp
	core/ControlServerSocket.cpp
	core/ControlServerEvents.cpp
	core/ControlEventHub.cpp
	core/ControlCommandsEvents.cpp
	# The one reader of a caller's sample array (include/ControlSampleArray.h):
	# the rules an 'input' array has to satisfy before a render or a process
	# is driven with it. Pure Qt and no wasmtime, so it is compiled in EVERY
	# configuration - the commands that read a caller's samples are the wasm.*
	# group's today, but the reader is the control layer's, and its regression
	# test has to run in a build without the wasmtime C API.
	core/ControlSampleArray.cpp
	# The shape rules a Windows pipe path must satisfy before listenWin32()
	# may report success (cluster 4083): pure Qt with no Win32 dependency, so
	# it compiles on every platform and the regression test drives the very
	# function the Windows listener calls.
	core/ControlPipePath.cpp
	# The Windows half of the control transport: the same JSON-RPC contract, the
	# same command ids, served over a named pipe (CODE-9, feature row 83). Named
	# here because LMMS_SRCS is an explicit list rather than a glob; on POSIX the
	# file preprocesses to nothing and the listener stays the AF_UNIX socket
	# ControlServerSocket.cpp binds.
	core/ControlServerWin32.cpp
	core/ControlDeferred.cpp
	# Q050-520: the `changes` object of structural clip edits' replies and events (before/after photographs).
	core/ControlChangeReport.cpp
	core/ControlSession.cpp
	# The inverse of a STRUCTURAL operation - a deleted track (with its clips), a
	# reordered track, a removed device (task #664, feature row 75). Its own TU:
	# the three paths that build such an inverse must be ONE implementation, and
	# ControlEditSupport.cpp is the structural-helpers file's neighbour, not its
	# home.
	core/ControlStructuralSupport.cpp
	# Listed so that AUTOMOC sees the Q_OBJECT headers (they live in include/).
	${CMAKE_SOURCE_DIR}/include/ControlEdit.h
	${CMAKE_SOURCE_DIR}/include/ControlRegistry.h
	${CMAKE_SOURCE_DIR}/include/ControlServer.h
	${CMAKE_SOURCE_DIR}/include/ControlPipePath.h
	core/Controller.cpp
	core/ControllerConnection.cpp
	core/DataFile.cpp
	${CMAKE_SOURCE_DIR}/include/XmlDepthGuard.h
	core/DrumSynth.cpp
	core/Effect.cpp
	core/EffectChain.cpp
	# The patcher half of EffectChain (feature row 69): the graph rebuild that
	# re-applies an AUTHORED wiring, the role-to-node resolution and the edit
	# entry point, in a fork TU because EffectChain.cpp is upstream-inherited and
	# carries a whole-tree file-length baseline row (Gate 7's tolerance is zero).
	core/EffectChainPatcher.cpp
	core/Engine.cpp
	core/EngineServe.cpp
	core/EnvelopeAndLfoParameters.cpp
	core/ExportDither.cpp
	# Noise-shaped TPDF requantisation for 16-bit export (040/dither, owner decision 13).
	core/ExportNoiseShaper.cpp
	core/ExportRenderSettings.cpp
	core/fft_helpers.cpp
	core/Mixer.cpp
	core/VcaGroup.cpp
	core/ImportFilter.cpp
	core/InlineAutomation.cpp
	core/Instrument.cpp
	core/InstrumentFunctions.cpp
	core/InstrumentPlayHandle.cpp
	core/InstrumentSoundShaping.cpp
	core/JournallingObject.cpp
	core/Keymap.cpp
	core/Ladspa2LMMS.cpp
	core/LadspaControl.cpp
	core/LatencyCompensation.cpp
	core/LoudnessReport.cpp
	core/LufsMeter.cpp
	core/MasteringChain.cpp
	core/MasteringJob.cpp
	# The auto-mastering run's report: the JSON document the CLI writes with
	# --report and the control surface reads back, plus the human table the CLI
	# prints (moved verbatim out of main.cpp, which an inherited file's line
	# ratchet may not grow).
	core/MasteringReport.cpp
	core/LadspaManager.cpp
	core/LaunchBindings.cpp
	core/LfoController.cpp
	core/LinkedModelGroups.cpp
	core/LocklessAllocator.cpp
	core/MeterModel.cpp
	core/Metronome.cpp
	core/MicroTimer.cpp
	core/Microtuner.cpp
	core/MidiLearn.cpp
	core/MidiClipControllers.cpp
	core/MidiInputTransform.cpp
	core/MidiClock.cpp
	core/MidiClockCapture.cpp
	core/MidiClockState.cpp
	core/MidiClockTracker.cpp
	core/MixHelpers.cpp
	core/MixerGroups.cpp
	core/MixerListen.cpp
	# 0.5.0 F1: hardware outputs, interface channels, cue mixes, hardware inserts (MX-040/041/036/061).
	core/AudioIoSetup.cpp
	core/ControlCommandsCueMix.cpp
	core/ControlCommandsHardwareInsert.cpp
	core/ControlCommandsHardwareIo.cpp
	core/ControlHardwareIoSupport.cpp
	core/HardwareInsert.cpp
	core/HardwareIo.cpp
	core/HardwareOutputBus.cpp
	# 0.5.0 F7: surround channels, the surround panner, the downmix (MX-060).
	core/MixerSurround.cpp
	core/MixerSurroundMix.cpp
	core/SurroundExport.cpp
	core/ControlCommandsMixerSurround.cpp
	# 0.5.0 F5: the video track through FFmpeg (ED-054); library calls only under ZENE_HAVE_FFMPEG.
	core/VideoReference.cpp
	core/VideoFfmpeg.cpp
	core/VideoDecoder.cpp
	core/VideoAudioExtract.cpp
	core/VideoFramePump.cpp
	core/ControlCommandsVideo.cpp
	core/ControlCommandsInterface.cpp
	core/ControlCommandsVideoFrame.cpp
	core/ControlFrontEnd.cpp
	core/ControlCommandsVideoRender.cpp
	core/ControlReversibilityTableVideo.cpp
	# 0.5.0 theme 24: the background task area's reporting API and task.* commands.
	core/TaskCenter.cpp
	core/ControlCommandsTask.cpp
	core/ControlReversibilityTableTask.cpp
	core/MixerSendPan.cpp
	core/MixerStrip.cpp
	core/ConsoleStrip.cpp
	core/StripMeters.cpp
	core/InputReadings.cpp
	core/Model.cpp
	core/ModelVisitor.cpp
	# Q050-016: scheduled playback of a note's MPE expression event streams -
	# the per-note pitch/pressure/timbre points, each sent at its own offset.
	core/MpeExpressionStreamPlayback.cpp
	core/MpeSynthExpression.cpp
	# ARCH-4 S1a: the document format's namespace table and the resolver that
	# reads it (design/specs/SPEC-ARCH-4-DOCUMENT-MODEL-DRAFT.md 1.3). Additive
	# on purpose - nothing in the load or save path consults it yet.
	core/NamespaceRegistry.cpp
	core/Note.cpp
	core/NotePlayHandle.cpp
	core/NoteRandom.cpp
	core/NoteTransform.cpp
	core/Oscillator.cpp
	# The authored wiring of a DERIVED routing graph (feature row 69, the
	# patcher node-graph): the roles a wiring addresses and the JSON a command
	# reads and writes, with no RoutingGraph and no EffectChain in sight.
	core/PatchWiring.cpp
	core/PathUtil.cpp
	core/PatternClip.cpp
	core/PatternStore.cpp
	core/PeakController.cpp
	core/PerfLog.cpp
	core/Piano.cpp
	core/PlayHandle.cpp
	core/Plugin.cpp
	core/PluginIssue.cpp
	core/PluginEditorHost.cpp
	core/PluginFactory.cpp
	# Q050-090: the background rescan's engine (one file per event-loop
	# turn) and the per-file steps both runs share with the synchronous one.
	core/PluginFactoryBackgroundScan.cpp
	core/PluginOrganiser.cpp
	core/PluginPaths.cpp
	core/PluginScanCache.cpp
	# The vendor each VST3 / CLAP class's own factory reports, recorded by the hosts' discovery.
	core/PluginVendors.cpp
	# Cluster stress-3: the reason a hosted plug-in module's entry point produced no plug-in.
	core/PluginInstantiationFailure.cpp
	# 0.5.0 Q050-018: the placeholders a project open could not load (name, format, vendor)
	core/MissingDevices.cpp
	core/PresetPreviewPlayHandle.cpp
	core/ProjectJournal.cpp
	# The undo stack's two-sided bound and its coalescing primitive, in their own
	# translation unit (include/ProjectJournal.h documents both).
	core/ProjectJournalBounds.cpp
	# The STRUCTURAL undo step: an inverse carried by a measured document - a
	# deleted track's own XML, a removed device's state (task #664, row 75). Its
	# own translation unit for the same reason as the bound above.
	core/ProjectJournalStructural.cpp
	core/ProjectJournalSnapshots.cpp
	core/ProjectRecovery.cpp
	# The take journal: what makes a recording in progress recoverable after an
	# abnormal exit (0.3.0, docs/KNOWN-LIMITATIONS.md for the stated bound).
	core/RecordingJournal.cpp
	core/ProjectIds.cpp
	core/OfflineRenderBarrier.cpp
	core/ProjectRenderer.cpp
	core/ProjectRevisionUndo.cpp
	core/ProjectRevisions.cpp
	core/ProjectVersion.cpp
	core/RecordOptions.cpp
	core/MusicalTime.cpp
	core/RemoteControls.cpp
	core/RenderDiagnostics.cpp
	core/AudioDeviceDiagnostics.cpp
	core/RemotePlugin.cpp
	core/Rack.cpp
	core/RackMacros.cpp
	core/RackNodes.cpp
	core/RackZones.cpp
	# 0.5.0 F2: multi-output instruments and MIDI parts (MX-114), instrument layers (MX-112),
	# per-voice and per-note modulation (MX-120).
	core/InstrumentOutputBuses.cpp
	core/InstrumentMidiParts.cpp
	core/InstrumentLayers.cpp
	core/InstrumentLayerZoneRemap.cpp
	core/ModulationVoices.cpp
	core/ControlCommandsPluginBuses.cpp
	core/ControlCommandsPluginParts.cpp
	core/ControlCommandsRackLayers.cpp
	core/ControlCommandsModulatorVoices.cpp
	core/RackZoneInputs.cpp
	core/RackZoneFeed.cpp
	core/RenderManager.cpp
	core/RetroMidiCapture.cpp
	core/RetroMidiCaptureSettings.cpp
	core/RetroMidiClipWriter.cpp
	core/RingBuffer.cpp
	core/RoutingChainNodes.cpp
	core/RoutingGraph.cpp
	core/RoutingNode.cpp
	core/RoutingNodes.cpp
	core/Sample.cpp
	core/SampleBuffer.cpp
	core/SampleBufferResample.cpp
	core/SampleClip.cpp
	core/SampleClipEffects.cpp
	core/SampleDecoder.cpp
	core/SamplePlayHandle.cpp
	core/SampleRecordHandle.cpp
	core/Scale.cpp
	core/ScriptApiVersion.cpp
	core/ScriptBindings.cpp
	core/ScriptCommandQueue.cpp
	# board card #708: the schedule clock - the Lua engine's idle/transport
	# hooks (bar, beat, transport edges) and the bounded fire behind livecode.*.
	core/ScriptClock.cpp
	core/ScriptCommandBridge.cpp
	core/ScriptConsole.cpp
	core/ScriptDawBindings.cpp
	core/ScriptDawEdit.cpp
	core/ScriptDawEffects.cpp
	core/ScriptEngine.cpp
	core/ScriptEngineAsync.cpp
	core/ScriptImport.cpp
	core/ScriptMidiOut.cpp
	core/ScriptPackage.cpp
	core/LmmsSemaphore.cpp
	core/SerializingObject.cpp
	core/Song.cpp
	core/SongSections.cpp
	core/SessionCheckpoint.cpp
	core/SongUndoSnapshot.cpp
	core/TempoMap.cpp
	# The Standard MIDI File conductor track (feature row 33): the encoder and
	# the bounds-checked reader behind the interchange.* group. Hand-written
	# rather than reusing plugins/MidiExport's note-oriented MidiFile.hpp or the
	# portsmf vendored behind plugins/MidiImport, neither of which is reachable
	# from src/core; the convention it writes and reads is recorded in
	# include/SmfInterchange.h and docs/SMF-INTERCHANGE.md. The reader is its own
	# translation unit because the file ratchet allows 500 lines and a reader has
	# to survive whatever a foreign program meant, which is not the writer's job.
	core/SmfInterchange.cpp
	core/SmfInterchangeReader.cpp
	# DAWproject import / export (feature row 37 of docs/FEATURE-LIST-0.3.0.md,
	# docs/DAWPROJECT-INTERCHANGE.md): the published format's container, the model,
	# and the four conversions a round trip is made of. The ZIP container is
	# hand-written: the writer stores its entries, the reader (DawProjectZipRead.cpp)
	# also inflates raw DEFLATE through zlib under a size bound (DataFile's
	# qUncompress is zlib's framed format and cannot read a raw DEFLATE stream);
	# the XML writer and reader are one translation unit each, the session
	# coupling is its own (a reader has to survive whatever a foreign program
	# meant, which is not the writer's job - the same split SmfInterchange.cpp /
	# SmfInterchangeReader.cpp uses), and every file stays inside gate 7's cap.
	core/DawProjectZip.cpp
	core/DawProjectZipRead.cpp
	core/DawProjectModel.cpp
	core/DawProjectWrite.cpp
	core/DawProjectWriteRefusal.cpp
	core/DawProjectRead.cpp
	core/DawProjectReadTracks.cpp
	core/DawProjectSession.cpp
	# The document index (ARCH-4 S2a; SPEC-ARCH-4 1.4): the <z:index> that names
	# and digests a document's sections so a reader can be asked for a subset of
	# them. One file, no new vocabulary - it reuses the interchange module's
	# sha256 rather than writing a second one. It reads the DOM only; whether a
	# document warrants an index is decided by the model
	# (Song::saveProjectFile, from the S1 preserved set) and the index is BUILT
	# and inserted by DataFile::write, because its section digests must be taken
	# after that writer's own prune. A digest is serialised in a canonical form
	# of this file's own - attributes sorted by name - because
	# QDomElement::save() orders attributes by a per-process-random hash seed,
	# and a value only the writing process can reproduce is not one a reader can
	# check. The additive rule (risk 2) is why the gate
	# exists at all: a document carrying no unclaimed section gets no index.
	core/DocumentIndex.cpp
	# The `.mmpz` v2 container (ARCH-4 S2c): a STORE ZIP holding the document
	# skeleton plus one entry per section, so a reader can address a section
	# without parsing its neighbours. It is a policy layer over the container
	# writer/reader already in the tree (DawProjectInterchange.h) - no new ZIP
	# code - and it decides the one thing the format cannot leave to chance:
	# which entry holds which section. Section names COLLIDE (two <track>
	# elements are two sections with one name), so the position is part of the
	# entry name and a repeated name is refused rather than merged. The shape
	# of a project's bytes is decided by CONTENT and never by the extension
	# (SPEC-ARCH-4 risk 5), because the extension is chosen by configuration.
	core/ProjectContainer.cpp
	# The `.mmpz` v2 document-level pair (ARCH-4 S2c part 2): the deriver that
	# turns a project document carrying <z:index> into the container's entries,
	# and the reassembler that builds the document back from them - the two
	# halves writeContainer/readContainer shipped without. A separate file from
	# ProjectContainer.cpp because that module's charter is "moves entries, does
	# not parse" (ProjectContainer.h) and this is the parsing half of the bridge;
	# it reuses DocumentIndex's measured range scanner and the container's entry
	# naming rules across their exported contracts rather than restating either.
	core/ProjectContainerEntries.cpp
	core/ModulationLayer.cpp
	core/ModulationLayerPublisher.cpp
	core/TempoSyncKnobModel.cpp
	core/ThreadPool.cpp
	core/ControlCommandsMcu.cpp
	core/McuProtocol.cpp
	core/McuSurface.cpp
	core/ArrangementEdits.cpp
	core/ControlCommandsAutomationLanes.cpp
	core/ControlCommandsClipArrange.cpp
	core/ControlCommandsClipControllers.cpp
	core/ControlCommandsControllerConvert.cpp
	core/ControlCommandsClipEnvelope.cpp
	core/ControlCommandsKeyNames.cpp
	core/ControlCommandsMarkers.cpp
	core/ControlCommandsNoteAcross.cpp
	core/ControlCommandsNoteCurves.cpp
	core/ControlCommandsNoteShape.cpp
	core/ControlCommandsNoteClipboard.cpp
	core/ControlCommandsRackMacroPair.cpp
	core/ControlCommandsNoteTools.cpp
	core/ControlCommandsNoteMelody.cpp
	core/ControlCommandsNoteMoves.cpp
	core/ControlCommandsNoteHarmony.cpp
	core/ControlCommandsNotePlayback.cpp
	core/ControlCommandsMixerTools.cpp
	core/ControlCommandsChainTools.cpp
	core/ControlCommandsSessionPerform.cpp
	core/ControlCommandsSessionSubScenes.cpp
	core/SessionSubScenes.cpp
	core/ControlCommandsCompGroup.cpp
	core/ControlCommandsRecordTools.cpp
	core/MetronomeOptions.cpp
	core/ControlCommandsArrangeTools.cpp
	core/FolderSummary.cpp
	core/ClipGroupEdits.cpp
	core/ControlCommandsFolderSpans.cpp
	core/ControlCommandsSections.cpp
	core/ArrangementSections.cpp
	core/ControlCommandsSampleTools.cpp
	core/ControlCommandsAutomationTools.cpp
	core/AutomationSwitches.cpp
	core/ControlCommandsAudioAnalysis.cpp
	core/SmfNoteRead.cpp
	core/ControlCommandsClipImportFile.cpp
	core/LoopImportWarp.cpp
	# 0.5.0 W3 L13 / L14: customisation and access.
	core/JsonFile.cpp
	core/TrackLooks.cpp
	core/ControlCommandsTrackLooks.cpp
	core/ControlCommandsAssistant.cpp
	core/ControlCommandsHistoryJump.cpp
	core/ViewMemory.cpp
	core/ControlCommandsSettingsPresets.cpp
	core/TunerTap.cpp
	core/PhaseScopeTap.cpp
	core/ControlCommandsTuner.cpp
	# 0.5.0 L11 / L12 (W3): mixer snapshots, project settings / metadata / document type, edit locks.
	core/ControlCommandsMixerSnapshots.cpp
	core/ControlCommandsProjectInfo.cpp
	# 0.5.0 F3: frame-exact cuts and zero-crossing snap (ED-021), track spacers (WF-107), the reference
	# project and quick switch (WF-042), per-type documents (WF-048).
	core/SampleFrameEdits.cpp
	core/ControlCommandsClipFrames.cpp
	core/TrackSpacers.cpp
	core/ControlCommandsTrackSpacers.cpp
	core/ReferenceProject.cpp
	core/ControlCommandsReference.cpp
	core/ControlCommandsDocuments.cpp
	core/MixerSnapshots.cpp
	core/ProjectInfo.cpp
	core/EditLocks.cpp
	# 0.5.0 L11 (W3): a clip into the library, the library index and similar sounds, thumbnails and the
	# matched preview, the browser's history and remembered sources.
	core/ControlCommandsLibraryClips.cpp
	# Q050-273.1: one launcher cell's source audio, saved to the library - bounded by DECODED size,
	# written atomically through QSaveFile (the decoded-memory hole the 512 MiB input check left).
	core/LibraryCellAudio.cpp
	core/ControlCommandsBrowserIndex.cpp
	# Q050-183.1: audio.test_tone / audio.test_tone_stop
	core/ControlCommandsAudioTestTone.cpp
	core/ControlCommandsBrowserMedia.cpp
	core/ControlCommandsBrowserNavigation.cpp
	core/BrowserIndex.cpp
	core/BrowserFeatures.cpp
	# 0.5.0 L12 (W3): the render queue, batch conversion and the task list; flattening a track.
	core/ControlCommandsRenderQueue.cpp
	core/ControlCommandsRenderBounce.cpp
	core/ControlCommandsTrackFlatten.cpp
	core/RenderQueue.cpp
	core/RenderQueueBounce.cpp
	# Q050-327: freeze.tracks - several tracks rendered concurrently, one task, one undo step.
	core/BatchFreeze.cpp
	core/ControlCommandsFreezeBatch.cpp
	core/ControlCommandsSubprojects.cpp
	core/ControlCommandsAlternatives.cpp
	core/ControlTrackCreation.cpp
	core/PitchTrack.cpp
	core/ControlCommandsSampleRange.cpp
	# Q050-106: the stereo pair - sample.split_stereo writes the two channels as mono WAVs.
	core/ControlCommandsSampleStereo.cpp
	# Q050-523 (Rune E7): ranged peaks (pyramid, worker build) and ranged sample reads, json/base64/handle-file transport.
	core/ControlCommandsSampleWaveform.cpp
	core/ControlSampleWaveform.cpp
	core/WaveformHandles.cpp
	core/WaveformPeaks.cpp
	core/WaveformPyramids.cpp
	core/ControlCommandDef.cpp
	core/ControlCommandsMixerMasking.cpp
	core/ControlCommandsMixerMeters.cpp
	core/PreviewOutput.cpp
	core/ControlRoom.cpp
	core/ControlCommandsTrackMidiOut.cpp
	core/ControlCommandsExternalDevice.cpp
	core/TrackVersions.cpp
	core/ControlCommandsTrackVersions.cpp
	core/ProjectSectionRegistry.cpp
	core/ProjectWorkspace.cpp
	core/ScoreExport.cpp
	core/ControlCommandsScoreExport.cpp
	core/AutomationLatency.cpp
	core/MixerPostInserts.cpp
	core/ClipPreFades.cpp
	# 0.5.0 ED-029 / ED-028: a sample clip's content looped and rotated inside the clip.
	core/ClipAudioLoop.cpp
	core/ControlCommandsW3Engine.cpp
	core/InputMeter.cpp
	core/RecorderTaps.cpp
	core/ControlCommandsDeviceTools.cpp
	core/ControlCommandsDeviceParams.cpp
	core/ControlCommandsModulatorTools.cpp
	core/ControlCommandsRecorder.cpp
	core/ControlCommandsClipProcess.cpp
	core/ModulationFormula.cpp
	core/DeltaTap.cpp
	core/DeviceOptions.cpp
	core/ParameterAliases.cpp
	core/ParameterControls.cpp
	core/RackSplit.cpp
	core/TakeRecorder.cpp
	core/MarkerActions.cpp
	core/MixerOptions.cpp
	core/ArticulationMap.cpp
	core/ArticulationRemap.cpp
	core/MidiPlayback.cpp
	core/MidiTakeCapture.cpp
	core/MidiTakeRecorder.cpp
	core/NoteConditions.cpp
	core/ControlCommandsRange.cpp
	core/ProjectMarkers.cpp
	core/Timeline.cpp
	core/TrackKeyNames.cpp
	core/TrackMixModels.cpp
	core/TimePos.cpp
	core/TakeLane.cpp
	core/TakeLanePersistence.cpp
	core/TakeLaneLookup.cpp
	core/CompSlip.cpp
	core/ToolPlugin.cpp
	core/Track.cpp
	core/TrackContainer.cpp
	core/UnattendedRun.cpp
	core/UpgradeExtendedNoteRange.h
	core/UpgradeExtendedNoteRange.cpp
	core/UnclaimedElements.cpp
	core/Clip.cpp
	core/ClipTransients.cpp
	core/TransientRepeat.cpp
	core/ValueBuffer.cpp
	core/VstSyncController.cpp
	core/StepRecorder.cpp

	core/audio/AudioAlsa.cpp
	core/audio/AudioDevice.cpp
	core/audio/AudioFileDevice.cpp
	core/audio/AudioFileMP3.cpp
	core/audio/AudioFileOgg.cpp
	core/audio/AudioFileFlac.cpp
	core/audio/AudioFileWave.cpp
	core/audio/AudioJack.cpp
	core/audio/AudioOss.cpp
	core/audio/AudioSndio.cpp
	core/audio/AudioPortAudio.cpp
	core/audio/AudioSoundIo.cpp
	core/audio/AudioPulseAudio.cpp
	core/audio/AudioSampleRecorder.cpp
	core/audio/AudioSdl.cpp
	core/audio/MultiTrackRecorder.cpp
	core/audio/TrackRecorder.cpp
	# (the capture path itself lives in core/audio/AudioAlsa.cpp, an inherited
	# file this fork already lists above)

	core/lv2/Lv2Basics.cpp
	core/lv2/Lv2ControlBase.cpp
	core/lv2/Lv2Evbuf.cpp
	core/lv2/Lv2Features.cpp
	core/lv2/Lv2Ports.cpp
	core/lv2/Lv2Proc.cpp
	core/lv2/Lv2Manager.cpp
	core/lv2/Lv2Options.cpp
	core/lv2/Lv2SubPluginFeatures.cpp
	core/lv2/Lv2UridCache.cpp
	core/lv2/Lv2UridMap.cpp
	core/lv2/Lv2Worker.cpp

	core/midi/MidiAlsaRaw.cpp
	core/midi/MidiAlsaSeq.cpp
	core/midi/MidiClient.cpp
	core/midi/MidiController.cpp
	core/midi/MidiEventToByteSeq.cpp
	core/midi/MidiJack.cpp
	core/midi/MidiOss.cpp
	core/midi/MidiSndio.cpp
	core/midi/MidiTest.cpp
	core/midi/MidiApple.cpp
	core/midi/MidiPort.cpp
	core/midi/MidiReconnect.cpp
	core/midi/MpeExpression.cpp
	core/midi/MpeStreamSnapshot.cpp
	core/midi/MidiWinMM.cpp

	# ARCH-4 slice S6 (SPEC-ARCH-4 1.9): the append-only <z:provenance>
	# section - the document-scoped change log ControlRegistry's record seam
	# appends to, Song::saveProjectFile writes and Song::restoreNamedSection
	# reads back. Its own translation unit for the usual reasons: the section
	# keeps the journal-shaped bound and the digesting, and neither belongs in
	# the registry dispatch or the song's writer/loader chain.
	core/ProvenanceSection.cpp

	${LMMS_STEM_SRCS}
	${LMMS_SESSION_SRCS}
	${LMMS_ABLETON_LINK_STUB_SRCS}

	${LMMS_TELEMETRY_SRCS}
	${LMMS_COLLAB_SRCS}
)

# The list is handed to the parent scope at the END of this file, after the
# zene::api boundary's removal below. That ordering is load-bearing and was
# measured: `set(... PARENT_SCOPE)` does not set the variable in THIS scope, so
# a set() that carries PARENT_SCOPE cannot be edited afterwards - the first
# build of this lane did exactly that and the object library ended up with an
# EMPTY source list (every moc symbol undefined at link).

# ---------------------------------------------------------------------------
# The zene::api boundary (ARCH-2, board card #672). The control registry and its
# contract tables compile in their OWN target (defined in src/CMakeLists.txt)
# with no Qt widget include reachable - a widget include in any file below is a
# compile error in every CI job, and the registered ZeneApiBoundary ctest
# (tests/zene-api-boundary.py) re-measures the include closure and the objects.
#
# Measured before the split (2026-09-17): all 42 translation units below compile
# with the QtWidgets include directory removed, and no widget header appears in
# any of their include closures. The entries are ALSO named in the LMMS_SRCS
# list above (with their own comments); LIST(REMOVE_ITEM) takes them out of it,
# so ONE list drives both the compilation and the split and the two cannot
# drift apart.
#
# The display-side command groups stay in the object library on purpose: they
# reach QtWidgets through SongEditor.h / TrackView.h / MainWindow.h (clip and
# note selection sync, the controller surface's view half, the live menu/toolbar
# reflection, the telemetry consent screen), so they are outside this boundary
# and register into the same registry from there.
SET(ZENE_API_SRCS
	core/ControlRegistry.cpp
	core/ControlHandlerGuard.cpp
	core/ControlRegistryShutdown.cpp
	# The undo-record bookkeeping of nested and wrapped commands (aggregate records, merged runs).
	core/ControlRegistryRecords.cpp
	core/ControlRegistryRegistrations.cpp
	core/ControlReversibility.cpp
	core/ControlTransactions.cpp
	core/ControlUndoCoalescing.cpp
	core/ControlSchema.cpp
	core/ControlVocabulary.cpp
	core/ControlReversibilityTable.cpp
	core/ControlReversibilityTableAction.cpp
	core/ControlReversibilityTableArchive.cpp
	core/ControlReversibilityTableAutomationModes.cpp
	core/ControlReversibilityTableAutomationRamp.cpp
	core/ControlReversibilityTableChain.cpp
	core/ControlReversibilityTableChord.cpp
	core/ControlReversibilityTableClapInstrument.cpp
	core/ControlReversibilityTableController.cpp
	core/ControlReversibilityTableDawProject.cpp
	core/ControlReversibilityTableDetect.cpp
	core/ControlReversibilityTableExportPresets.cpp
	core/ControlReversibilityTableHostChunking.cpp
	core/ControlReversibilityTableInterchange.cpp
	core/ControlReversibilityTableLive.cpp
	core/ControlReversibilityTableMastering.cpp
	core/ControlReversibilityTableMeter.cpp
	core/ControlReversibilityTableMidiReconnect.cpp
	core/ControlReversibilityTableMmpzGit.cpp
	# The mts.* rows (board card #712): five snapshot rows, the master's
	# action true_inverse and the read - the row file joins the boundary like
	# every table file.
	core/ControlReversibilityTableMts.cpp
	core/ControlReversibilityTableNoteScale.cpp
	core/ControlReversibilityTableOutOfProcess.cpp
	core/ControlReversibilityTablePassive.cpp
	core/ControlReversibilityTableRecording.cpp
	core/ControlReversibilityTableRevisions.cpp
	core/ControlReversibilityTableRouting.cpp
	core/ControlReversibilityTableSafeStart.cpp
	core/ControlReversibilityTableSample.cpp
	core/ControlReversibilityTableScanAndCrash.cpp
	core/ControlReversibilityTableSessionView.cpp
	core/ControlReversibilityTableSnapshot.cpp
	core/ControlReversibilityTableStems.cpp
	core/ControlReversibilityTableStructure.cpp
	core/ControlReversibilityTableTrackFolder.cpp
	core/ControlReversibilityTableVca.cpp
	core/ControlReversibilityTableVerbs.cpp
	core/ControlReversibilityTableWasmRender.cpp
	core/ControlReversibilityTableWindow.cpp
	core/ControlReversibilityTableCustomisation.cpp
	core/ControlReversibilityTableMixing.cpp
	core/ControlReversibilityTableDevices.cpp
	core/ControlReversibilityTableW3Custom.cpp
	core/ControlReversibilityTableW3Library.cpp
	core/ControlReversibilityTableW3Devices.cpp
	core/ControlReversibilityTableW3Engine.cpp
	core/ControlReversibilityTableArranger.cpp
	core/ControlReversibilityTableShell.cpp
	core/ControlReversibilityTableVideo.cpp
	core/ControlReversibilityTableCollab.cpp
	core/CollabCommandTap.cpp
	core/ControlReversibilityTableTask.cpp
	core/ControlReversibilityTableRuneLink.cpp
)

# The boundary is what the registry is compiled by: every file named above is
# removed from the object library's list here, and the result is handed to the
# parent scope (src/CMakeLists.txt) by the SET below.
LIST(REMOVE_ITEM LMMS_SRCS ${ZENE_API_SRCS})
SET(LMMS_SRCS ${LMMS_SRCS} PARENT_SCOPE)

# The proof test (registered in tests/CMakeLists.txt) reads the boundary's
# expected translation-unit list from this file: absolute paths, one per line.
SET(ZENE_API_SRCS_ABS "")
FOREACH(_zene_api_src IN LISTS ZENE_API_SRCS)
	LIST(APPEND ZENE_API_SRCS_ABS "${CMAKE_SOURCE_DIR}/src/${_zene_api_src}")
ENDFOREACH()
STRING(REPLACE ";" "\n" _zene_api_srcs_text "${ZENE_API_SRCS_ABS}")
FILE(WRITE "${CMAKE_BINARY_DIR}/zene-api-sources.txt"
	"# The zene::api boundary's translation units (ARCH-2), written by src/core/CMakeLists.txt.\n"
	"${_zene_api_srcs_text}\n")

SET(ZENE_API_SRCS ${ZENE_API_SRCS} PARENT_SCOPE)
