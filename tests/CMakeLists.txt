include(CTest)

# Hundreds of test artifacts duplicate the static core's DWARF on hosted Linux.
# This directory option preserves production binaries and debug-bearing objects.
option(ZENE_TEST_STRIP_DEBUG "Omit duplicate debug sections from Linux test artifacts" OFF)
if(ZENE_TEST_STRIP_DEBUG AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
	add_link_options(-Wl,--strip-debug)
endif()

# The production objects are also linked into these white-box regression tests.
# Compile conditional test seams into that object target only when tests are enabled.
if(BUILD_TESTING)
	target_compile_definitions(lmmsobjs PRIVATE LMMS_TESTING)
endif()

set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_AUTOMOC ON)

# Python is used by several CTests registered throughout this file (the agent control
# surface, the NAM portability checks, the docs gates). Discover it HERE, before the first
# `if(... AND PYTHON3_EXECUTABLE)` - a condition that runs before discovery is false on a
# fresh configure (the cache only hides it in a warm tree) and silently drops the test it
# guards. `tests/nam-portability-registration-check.py` enforces that order.
find_program(PYTHON3_EXECUTABLE NAMES python3 python3.exe python)

# --- MSVC + Ninja: ONE link at a time in THIS directory ----------------------
# Every target built from this file - the ~75 test executables the LMMS_TESTS
# loop creates, FakeRemotePluginClient, the partc_ref_* reference MODULEs, the
# plugin/CLAP/VST3 integration binaries and synthetic_audio_plugin - lands in
# build\tests, and every one of them links with the vcpkg toolchain's
# `vcpkg z-applocal` post-link step chained into its link rule (vcpkg.cmake's
# add_library/add_executable wrappers). z-applocal copies the imported vcpkg
# dependency DLLs into the binary's own directory. Two of those copies racing
# over the same destination file is a Win32 sharing violation, `Access is
# denied.`, reported against an edge whose own link succeeded - documented for
# partc_ref_bassbooster.dll (run 34748733618) and again for
# tests\RoutingGraphTest.exe (run 34794059702), the latter on an edge with no
# LNK/C diagnostic of any kind.
#
# A Ninja link pool of depth one orders these links, and with them their
# post-link steps, against each other and nothing else; it cannot hide a real
# link error, because every link still runs and still fails on a real failure.
# vcpkg's own knob for this class, X_VCPKG_APPLOCAL_DEPS_SERIALIZED, is NOT the
# tool: it passes USES_TERMINAL only from the toolchain's add_executable
# wrapper, never for a MODULE target.
#
# DECLARED AND APPLIED HERE, before the first target in this file is created,
# and deliberately not beside the long note that documents the race: CMake's
# CMAKE_JOB_POOL_LINK variable only initialises the JOB_POOL_LINK property of
# the targets created AFTER it is set, so a pool set next to the partc_ref loop
# would cover that loop and nothing else - one site fixed and the rest left.
# The pool is a GLOBAL property and the name travels with it: ninja errors if a
# rule names a pool JOB_POOLS does not declare. It is a Ninja-only mechanism
# (ignored by the other generators), which is why it is scoped to the
# toolchains that need it, the same way the partc_ref loop scopes its own.
if(MSVC)
	set_property(GLOBAL APPEND PROPERTY JOB_POOLS zene_tests_link=1)
	set(CMAKE_JOB_POOL_LINK zene_tests_link)
endif()

set(LMMS_TESTS
	# The allocation probe's own proof, for tests/src/core/AllocationProbe.h: an operator new
	# made inside lmmsobjs, the library every realtime test exists to check, is counted.
	# Until 2026-10-07 the probe's replacement functions were `inline` and counted only
	# the test's own file; this test failed on that probe and passes on the fixed one.
	src/core/AllocationProbeTest.cpp
	src/plugins/LadspaChannelCountsTest.cpp
	src/plugins/RnnoiseDenoiserEffectTest.cpp
	# cluster new-p14-85: bypassing the de-esser must clear its envelope and gain, so un-bypassing on
	# a quiet signal is not turned down by the attenuation the loud signal left behind.
	src/plugins/DeEsserBypassTest.cpp
	src/plugins/VstEffectControlsTest.cpp
	src/core/LegacyVst2ConversionTest.cpp
	src/core/ArrayVectorTest.cpp
	# Short ALSA writes must advance through every remaining frame in a period.
	src/core/AudioAlsaWriteTest.cpp
	src/core/AudioBufferTest.cpp
	# Q050-491: the format-neutral half of Audio Unit hosting (component keys, the scan cache and its
	# quarantine, status names) - every build; the macOS-only half is AuHostingTest.
	src/core/AuComponentTest.cpp
	# Q050-491 review round 1: an AU parameter's automation reaches the unit in the same render block with no
	# dataChanged() on the render thread (the hosts' parameter models, compiled in with a stand-in unit).
	src/plugins/AuParameterHandoffTest.cpp
	src/core/AudioOssWriteTest.cpp
	src/core/AudioBusHandleTest.cpp
	src/core/AudioBusTest.cpp
	src/core/AudioEngineTeardownTest.cpp
	# cluster null-1: an offline render of a unity sample clip at position 0 must
	# BE its source frame for frame, at 44.1 and 48 kHz, with no alignment.
	src/core/AudioEngineNullRenderTest.cpp
	src/core/AudioEngineProfilerTest.cpp
	# Cluster new-p23-89: a stalled period's percent saturates instead of
	# overflowing to infinity in DspLoadProbe and SynthesisLoad::fold.
	src/core/DspLoadProbeTest.cpp
	# The flanger delay buffer is allocated as an array, so both release sites
	# must use array delete.
	src/core/MonoDelayTest.cpp
	src/core/AudioPortsModelTest.cpp
	src/core/AudioPortsTest.cpp
	# Pitch-preserving time stretch (0.3.0 feature-list row 30): the WSOLA DSP
	# on its own - the same input through the resampler and through the
	# stretcher, with the pitch MEASURED at both (a Goertzel bin per tone), and
	# the streaming/I8/parameter contract the render path depends on.
	src/core/AudioStretcherTest.cpp
	src/core/AudioResamplerRatioTest.cpp
	src/core/AudioResamplerPoolMemoryTest.cpp
	# cluster new-p10-520: zero sample rate must not poison BasicFilters'
	# m_sampleRatio (constructor) or survive setSampleRate.
	src/core/BasicFiltersSampleRateTest.cpp
	src/core/AutomatableModelTest.cpp
	# cluster new-p15-99: a LinkedModelGroup erases only the entry that registers
	# the model it is asked about (destroy callback and removeControl).
	src/core/LinkedModelGroupsTest.cpp
	# cluster new-p12-279: EffectControls::m_viewVisible must be atomic because
	# processImpl() reads it on the audio thread while the GUI writes it.
	src/core/EffectControlsVisibilityTest.cpp
	# cluster new-p10-284: a ParameterControls key names one parameter in the save file, so a
	# duplicate key is refused at registration and never overwrites another model's saved value.
	src/core/ParameterControlsTest.cpp
	src/core/AutomationModesTest.cpp
	# cluster new-p16-100: LocaleHelper::toFloat must reject every non-finite parse with ok=false and
	# 0.0f, and a project load must keep a saved nan/inf out of the model.
	src/core/LocaleHelperTest.cpp
	# Q050-037: the pre-first-point contract of an automation clip - times
	# before the first node read the authored parameter's initial value (or an
	# explicit point at the clip's start) rather than zero, on the map read AND
	# on the ramp Song::buildAutomationRamps publishes, deterministically across
	# a start/stop/return and through a whole-project save/reload.
	src/core/AutomationPreFirstValueTest.cpp
	# cluster new-p12-248: the per-block ramp publish, the per-tick read and a whole render period
	# take an automation clip's lock without waiting, so a control-thread edit never stalls playback.
	src/core/AutomationRenderLockTest.cpp
	# Sample-accurate automation (feature-list row 9, board task #646): renders
	# real blocks through Song::processNextBuffer() and measures the per-sample
	# buffer the audio path reads against the clip's own curve, frame by frame -
	# in `sample` mode and in `block` mode, which is the negative control that
	# makes the measurement non-vacuous - plus a zero-allocation probe over 64
	# blocks of the ramp path and the ramp's own fixed-capacity refusals.
	src/core/SampleAccurateAutomationTest.cpp
	# cluster new-p11-66: a loop wrap inside a block rebuilds the published ramps for
	# the frames after it, rendered through Song::processNextBuffer().
	src/core/AutomationRampJumpTest.cpp
	# cluster new-p11-66: seeks inside a block (and at its last stretch) follow the destination from the
	# next stretch on, rendered through Song::processNextBuffer() with the tick-stretch probe.
	src/core/AutomationRampSeekTest.cpp
	# The browser's engine half (W8 tag/metadata search + the waveform peak
	# cache): the metadata probe against a byte-written RIFF/WAVE, the tag
	# store's round-trip through its file, and the peak cache's hit/miss
	# behaviour. Headless: no Engine, no window, no audio device.
	# The query half of the browser engine (name/tag/metadata match, the walk's
	# scan and depth bounds, the probe budget), split out of BrowserCatalogTest to
	# keep both files under the file-length ratchet. Headless, like its sibling.
	src/core/BrowserCatalogQueryTest.cpp
	# 0.5.0 L11 (Q050-316.1): the tempo and key facets - the measured-only rule,
	# the shared predicate both searches call, the walk and the index answering
	# the same files, the wire form, an old index store, typed refusals and a
	# collection that keeps the facets. Headless: writes its own index store.
	src/core/BrowserTempoKeyTest.cpp
	# cluster new-p14-424: `ext:` answers the compound preset extension the browser
	# itself lists (*.cs.xml), so `ext:cs.xml` finds standard.cs.xml - and the final
	# dot-part still answers, so `ext:xml` finds it as before. Headless, like its siblings.
	src/core/BrowserSearchTest.cpp
	src/core/BrowserCatalogTest.cpp
	# The trim half of a bounce (the render half is a child process, so it is not
	# reachable from a test): a range copied to another file, and the refusal
	# that keeps a self-trim from truncating the file it is reading.
	src/core/BounceInPlaceTest.cpp
	# Cluster new-p14-421: what a bounce's callers report when the previous output cannot be put back -
	# freeze.tracks collects `trk-<id>: <reason>` per failed target, the queued bounce names the backup.
	src/core/BounceOutputsTest.cpp
	# Default bounce paths must keep separate unsaved projects from replacing each other's files.
	src/core/ControlBounceSupportTest.cpp
	# Cluster new-p14-49: what a queued bounce's mixer dependency set covers, case by case (an output bus, an
	# upstream sender's latency, a switched-off send, strip metadata, an independent VCA group).
	src/core/BounceMixerDependencyTest.cpp
	# The single-track arm (track.set_arm) and its batch sibling: the capture writes a take
	# that outlives it, so control.undo refuses both instead of disarming and leaving the
	# take behind.
	src/core/ControlArmReversibilityTest.cpp
	# gui-1129: the transport's Record gives a record-armed sample track a clip to record into.
	src/core/ArmedTrackRecordClipTest.cpp
	# Cluster new-p21-6: the record-arm query and the track resolver with no song container (Engine::destroy).
	src/core/ControlTrackRouteNoSongTest.cpp
	# Cluster new-p21-79: location.save/remove and selection.remove reach storeEntries with no song container
	# (Engine::destroy), where Engine::getSong()->setModified() was unguarded.
	src/core/ControlViewMemoryNoSongTest.cpp
	# Coverage lane (M0): bounce.land, track.flatten, range.bounce and the subproject verbs through a stand-in render child.
	src/core/ControlBounceRenderTest.cpp
	# Cluster 4835: render.render's `frames` is the WAV data chunk's audio, never a
	# trailing LIST/INFO chunk or the RIFF pad byte. The stand-in render child writes
	# the WAV shapes the bug needs; the command, staging and reply are the product's.
	src/core/ControlRenderFrameCountTest.cpp
	# Cluster 917: cancellable bounce jobs apply edits on the main thread after stale-target checks.
	src/core/ControlRenderJobTest.cpp
	# Cluster new-p14-51: a queued region freeze whose take cannot be opened refuses before any cut or journal step.
	src/core/RenderQueueFreezeRefusalTest.cpp
	# Cluster new-p21-56: a bounce refused by a full render queue discards its staged file and scratch dir.
	src/core/RenderQueueFullRefusalTest.cpp
	# Q050-327: freeze.tracks - concurrent renders behind one task, one undo step, cancel/failure/stale restore, and the menu.
	src/core/BatchFreezeTest.cpp
	# Q050-010: a render followed and cancelled through app.tasks, under the id its start reply named.
	src/core/RenderTaskLifecycleTest.cpp
	# Cluster new-p16-186: a render queued onto its own source project is refused, and the project kept.
	src/core/RenderSourceGuardTest.cpp
	src/core/ControlSessionRecordLandTest.cpp
	src/core/ControlMidiReconnectSharedTest.cpp
	src/core/ControlPluginBusesTest.cpp
	# Cluster new-p8-90: a route's undo puts the bus activation back, command path, sparse layout.
	src/core/ControlPluginBusActivationTest.cpp
	src/core/ControlHostedDeviceCatalogueTest.cpp
	src/core/RackZoneFeedRunTest.cpp
	# new-p20-104: a rack zone sample's release fade (same-period note-off, fade past a short release).
	src/core/RackZoneReleaseTest.cpp
	src/core/ScriptDawEffectsTest.cpp
	src/core/ClipEditsTest.cpp
	src/core/ClipFadesRenderTest.cpp
	# Q050-111: an audio clip's own realtime effects - only that clip's audio changes (a render with an
	# overlapping sibling), save/reopen, the plugin.* commands on a clip-<n> target, no allocation per period.
	src/core/ClipEffectsTest.cpp
	# Q050-125: a clip's polarity - its rendered sign, the source left alone, and the gain curve the
	# waveform is drawn with is the multiplier the render got.
	src/core/ClipPolarityTest.cpp
	# Owner decision 2026-10-08: the offset fade - a crossfade into a contained clip fades the container where that clip is.
	src/core/ClipOffsetFadeTest.cpp
	# Cluster new-p10-13: pre-fade lead/tail tick counts past INT_MAX must not narrow.
	src/core/ClipPreFadeWideTest.cpp
	# Round 3: an offset fade is a pair; a crossfade a clip is too short for is reported.
	src/core/ClipOffsetFadePairTest.cpp
	# Linked / smart clips (feature-list row 6, task #645): the relation, an edit
	# that propagates across it, an unlink, and the relation surviving a
	# save/reload round trip - all driven through the control surface.
	src/core/ClipLinkTest.cpp
	# The same feature's other half: the save/reload round trip (the row's
	# acceptance criterion) and the typed refusals. Two binaries because the
	# file-length ratchet is not moved for a new feature; the fixtures both use
	# are src/core/ClipLinkTestSupport.h.
	src/core/ClipLinkPersistenceTest.cpp
	# Owner decision 2026-10-08: a trim or a split of one member of a link group applies to every member.
	src/core/LinkedClipEditsTest.cpp
	# Round 2: resize, range split, phase-locked edits, one undo step, refusals.
	src/core/LinkedClipGroupEditsTest.cpp
	# Cluster new-p20-71: Reverse Notes / both Split tools / Clear on a linked clip are ONE undo
	# step over the whole link group (docs/LINKED-CLIPS.md, "the rules" 4), not one for the
	# edited clip plus one for the peers the mirror rewrites.
	src/core/MidiClipLinkedNoteToolsUndoTest.cpp
	src/core/ClipSerialisationTest.cpp
	src/core/SerializingObjectHookTest.cpp
	# ARCH-4 slice S4 (SPEC-ARCH-4 1.7 Requirement 6): the write-refusal gate -
	# the one-writer rule made mechanical. It reads the write path as text and
	# fails on a setter called for a value it does not own (the shape
	# tests/rt-safety-scope.txt and the file-length ratchets already use), and
	# refuses to let a value marked derived-and-not-written reach the file at
	# all. Registered right after the serialiser it protects; text scan only, no
	# Engine and no socket, so it runs wherever a binary runs.
	src/core/WriteRefusalGateTest.cpp
	src/core/ClipWarpPersistenceTest.cpp
	# Q050-063: warp markers authored over the waveform - double-click adds, drag moves with snap and a live preview.
	src/gui/Warp/SampleClipWarpEditTest.cpp
	# cluster gui-1201: a warp gesture the engine refuses says why rather than leaving no marker and no reason.
	src/gui/Warp/SampleClipWarpRefusalTest.cpp
	src/core/ConfigMigrationTest.cpp
	src/core/ControlAutomationScriptTest.cpp
	# The automation MODES' own proof (feature-list rows 10 and 63, board task
	# #647): the mode round trip for all five modes through automation.get_state,
	# and THE no-destruction property through the command surface - a curve
	# recorded with automation.add_point, the mode set to read, the control ridden
	# with plugin.param_set while this harness drives Song::processNextBuffer(),
	# and the clip compared node for node - with a write-mode leg that must change
	# it. A second binary because the file-length ratchet is not moved for a new
	# feature.
	src/core/ControlAutomationModesTest.cpp
	# The browser.* command surface (W8): the ids, the schemas, the typed
	# refusals the agent-surface sweep needs, and the A16 undo proof - a tag's
	# inverse is the paired COMMAND, so control.undo dispatches it.
	src/core/ControlBrowserCommandsTest.cpp
	# Cluster 997: undoing a browser tag/category edit whose audio file was
	# deleted outside the app still restores the tag store (both directions,
	# both undo steps, direct calls still refusing NotFound). A second binary
	# because the file-length ratchet is not moved for a bug fix.
	src/core/ControlBrowserTagUndoTest.cpp
	# The chain-preset group (the 0.3.0 ladder's "plugin-chain presets", OWNER-31
	# item 2): the six ids and their schemas, the six contract rows, the store's
	# name rule and location, and the MEASURED effect of an apply - the second
	# track's device order and parameter values read back through dsp.get_state.
	# The socket proof of the same claim is the registered ctest
	# ControlChainPresets (tests/control-chain-presets.py).
	src/core/ControlChainPresetTest.cpp
	# Q050-081: Lua control-surface scripts on a bound MIDI port.
	src/core/ControllerScriptTest.cpp
	# Q050-331: controller bindings saved with track and chain presets, on real devices.
	src/core/PresetBindingsTest.cpp
	# Q050-214: the queue that carries a plug-in's gesture marks from its thread to the GUI poll.
	src/core/PluginParamGestureTest.cpp
	# Out-of-process plugin hosting BEYOND ZynAddSubFx (feature row 80 of
	# docs/FEATURE-LIST-0.3.0.md, board card #670): the family table
	# (include/OutOfProcessHosting.h), the client-process record it keys the
	# crash-loop refusal on, and the `oop.*` group's five ids driven through the
	# registry - including, where this build ships both executables, a real
	# client process hosted, SIGKILLed, counted, restarted and finally refused.
	src/core/OutOfProcessHostTest.cpp
	# Cluster new-p9-50: oop.restart/oop.set_mode must re-resolve the device
	# after the plugin's reload, never read the pre-reload snapshot.
	src/core/OutOfProcessRestartStaleDeviceTest.cpp
	# The same feature's other binary: the whole loop on a REAL client process
	# (hosted through oop.set_mode, SIGKILLed, counted, restarted, refused at the
	# crash-loop bound and drivable again after oop.reset_crashes). A second
	# binary because the file-length ratchet is not moved for a new feature - the
	# ClipLink / SmfInterchange pairs in this directory are the same shape.
	src/core/OutOfProcessHostClientLoopTest.cpp
	# The chord track, its detection and its generators (feature row 35,
	# docs/CHORD-TRACK.md): the engine half (the track's ordering, bounds and
	# <chord-track> element; the detection on known note sets; the catalogue and
	# the generator's SEEDED repeatability pair - same seed identical, different
	# seed different) and the surface half (the nine ids, their schemas, the six
	# contract rows, both kinds of inverse, and the project file).
	src/core/ChordTrackTest.cpp
	src/core/ChordDetectTest.cpp
	src/core/ChordProgressionTest.cpp
	src/core/ControlChordCommandsTest.cpp
	# The write half of the same surface, in its own binary: the two generators
	# (the seeded repeatability pair read off the wire), the track's write-out
	# into a clip, and the chord track's round trip through the project file -
	# the element present when the track holds a chord, ABSENT when it does not.
	src/core/ControlChordWriteTest.cpp
	src/core/ControlDeviceCatalogueTest.cpp
	# Q050-090: plugin.list's `vendor` is the device picker's vendor. The
	# proof lived in ControlDeviceCatalogueTest.cpp and grew it past the
	# file-length ratchet, so it is its own binary now - same registry read,
	# same picker comparison, same built-in amplifier naming Zene Studio.
	src/core/ControlDeviceVendorTest.cpp
	# cluster new-p11-60: a device preset folder derived from the device
	# itself (a LADSPA label, a hosted identity, an instrument display name,
	# or the legacy shared folder) must not escape the preset directory
	# plugin.preset_* reads and writes.
	src/core/ControlDevicePresetDirTest.cpp
# Cluster 2896: the absolute-path rule control commands share (Windows drive/UNC vs POSIX).
src/core/ControlPathRulesTest.cpp
	# Cluster stress-3: plug-ins whose bus layout is not one stereo in + one stereo out (an odd channel
	# count: mono x4 mixers, a mono side-chain) are hosted; one with no audio port is refused with why.
	src/core/ControlHostedBusLayoutTest.cpp
	# Cluster 4983: a saved effect state restores only onto the hosted plugin it was saved from (VST3 file+class, CLAP file+id).
	src/core/ControlEffectStateIdentityTest.cpp
	src/core/ControlEditCommandsTest.cpp
	# The control selection store keeps the SELECTED NOTES' ids, so a removal
	# cannot shift the selection onto another note (cluster new-p12-53-port).
	src/core/NoteSelectionIdentityTest.cpp
	# The session-sync surface (D11 "Ableton Link sync"): the five link.*
	# commands, the typed refusals, the A16 inverses through control.undo, and
	# the model's own arithmetic - the revision total order and the phase a
	# peer's announcement implies. docs/LINK-SYNC.md.
	src/core/ControlLinkCommandsTest.cpp
	# The revision field's range and the counter behind it, split out of the
	# binary above for the file-length ratchet (Gate 7): a revision past 2^31
	# crosses the wire intact, the field refuses what it cannot represent
	# instead of clamping it to zero, and the counter saturates rather than
	# wrapping (cluster 5094).
	src/core/LinkRevisionRangeTest.cpp
	# The project-asset reference group (feature row 38: project collection /
	# archive, hashing, relink): the three ids with their schemas and their
	# mutating flags, the three A16 contract rows, the missing-asset DETECTION
	# with its negative control (an intact project reports no missing assets),
	# content HASHING measured against the files' own sha256, and the RELINK with
	# its inverse proved for real - relink, read the document back, control.undo,
	# compare the whole file with the bytes that were there before. It needs a
	# real Engine (the recorded action checkpoint goes on the project journal).
	src/core/ControlProjectArchiveTest.cpp
	# Replacing the default or a named template is one file-level undo step,
	# including restoration and redo of the save path's backup side effect.
	src/core/ControlProjectTemplateTest.cpp
	# Q050-121: project.media_usage per-file counts/unused states and the irreversible
	# project.media_cleanup, over a private fixture project (no plug-in modules needed).
	src/core/ControlProjectMediaTest.cpp
	# The mmpz-git depth group's conflict count (cluster new-p21-52): 0 for the driver's
	# "none marked" exit, N when its report names N, and -1 (unknown) - never 0 - when a
	# conflicted exit's report names no number at all, through a fake driver named by
	# MMPZ_GIT_TOOL.
	src/core/ControlProjectMmpzGitTest.cpp
	# render.render accepts an absolute output path according to this host's
	# filesystem rules; its source guard catches the POSIX-only regression on
	# non-Windows builders, while the runtime call exercises a Windows drive path
	# on Windows before the empty-session refusal.
	src/core/ControlRenderOutputPathTest.cpp
	src/core/RenderChildConfigTest.cpp
	src/core/ControlRegistryTest.cpp
	# cluster 4999: the command-count ratchet asserted in the configuration every
	# lane builds (the OFF-only assertion in ControlRegistryTest cannot see a
	# measurement go stale) and the measured figure both files read.
	src/core/ControlRegistryCommandCountTest.cpp
	# gui-1105: the 'display' requirement follows the platform, not the agent flag.
	src/core/ControlRegistryDisplayTest.cpp
	# The rules a caller's sample array has to satisfy before a render or a
	# process is driven with it (cluster new-p10-76-port): the ONE reader the
	# wasm.* commands use (include/ControlSampleArray.h), tested in every
	# configuration - the reader is pure Qt, so the test runs where the
	# wasmtime C API is not there to compile the commands themselves.
	src/core/ControlSampleArrayTest.cpp
	# The undo-record bookkeeping for nested and wrapped commands (one record per journal step).
	src/core/ControlRegistryNestingTest.cpp
	# cluster 4039: a mutating command that fails leaves no edit, no undo step and no redo entry behind.
	src/core/ControlRegistryFailedEditTest.cpp
	src/core/ControlRegistryObserverTest.cpp
	src/core/ControlEventHubTest.cpp
	# Replies held to their declared resultSchema (ZENE_CONTROL_CHECK_RESULTS), and
	# every command's id is its group.verb.
	src/core/ControlResultSchemaTest.cpp
	# The coverage closure's reference (board task #680): the ids the
	# 2026-09-16 pass measured as named by no other registered test artefact
	# (controller.* surfaces/templates, dawproject.convention, the two
	# midi.reconnect/clients ids, plugin.host_chunking, the four mmpz-git
	# merge ids and the three session follow/record ids). It asserts the
	# command contract and the A16 row for each, and that each ANSWERS with a
	# typed reply - reachability and contract, not behaviour; the behavioural
	# proofs are named per group in
	# docs/reports/COVERAGE-CLOSURE-2026-09-16.md.
	src/core/ControlSurfaceReferenceTest.cpp
	# The controller surface (feature row 19, board task #651): soft-takeover
	# (a hardware control is ignored until a synthetic control-change crosses
	# the stored value, with the take-over-off case as its negative control),
	# LED/feedback output measured at the MIDI-client boundary - the strongest
	# in-process claim with no hardware - and the mapping templates
	# (save/list/read/apply, and what they report they cannot resolve).
	src/core/ControllerSurfaceTest.cpp
	# cluster new-p20-32: saving over or deleting a controller mapping template is ONE undo step that puts the
	# previous file back (byte for byte), driven through controller.template_save/_delete and control.undo/redo.
	src/core/ControllerSurfaceTemplateUndoTest.cpp
	# cluster new-p9-340: PeakController's default null effect is a supported
	# state. Construction must not dereference it, and the null branch fills
	# each period with silence (default and explicit nullptr arguments).
	src/core/PeakControllerNullEffectTest.cpp
	# cluster new-p15-90: a replaced user LFO waveform stays owned through a
	# render lease and is reclaimed only on the control thread after release.
	src/core/LfoControllerUserWaveTest.cpp
	# CODE-8: the shutdown-hook lifetime. The hook that unlinks the control
	# socket must survive a registry instance it was not registered on, and
	# must NOT outlive the ControlServer that registered it - both halves are
	# asserted here, and the second one fails on the pre-CODE-8 behaviour
	# (a hook left behind on a destroyed server, and a re-created registry
	# running an empty list on exactly the route the socket must be unlinked by).
	src/core/ControlShutdownHookTest.cpp
	# ControlServer's per-activation drain bound: one readable activation of a
	# client's socket consumes at most ControlServer::DrainBytesPerActivation (+ slack).
	src/core/ControlServerDrainTest.cpp
	src/core/ControlTempoMapCommandsTest.cpp
	# The 0.3.0 verb wave's four ids (clip.trim, clip.slip, note.probability_set,
	# render.stems): the three EDIT verbs' inverses are exercised for real -
	# invoke, read back, control.undo, read back again - and render.stems'
	# argument contract is proved without running a render. The end-to-end stem
	# export is the ControlStemExportVerb ctest below, which drives the real binary.
	src/core/ControlVerbInverseTest.cpp
	# record.arm_track writes a take outside the project journal: feed a real
	# interleaved block, then prove control.undo refuses and names the retained file.
	src/core/ControlRecordingRoutesTest.cpp
	# cluster new-p23-19: record.route_source without 'source' must change the
	# current tap (or refuse a field that tap cannot take), not report success
	# while dropping 'channel'/'tap'/'side'. Its own file because
	# ControlRecordingRoutesTest.cpp is at the file-length ratchet's ceiling.
	src/core/RecordRouteSourceTest.cpp
	# cluster new-p12-63-port: record.retro_capture_to_take's default path names
	# its own take - two default takes, an explicit file, a refused write and
	# exhaustion, all through the registry on a real engine. Its own file because
	# ControlRecordingRoutesTest.cpp is at the file-length ratchet's ceiling.
	src/core/RetroTakeDefaultPathTest.cpp
	# The destructive waveform editor's first slice (board card #706, group
	# sample.*): the five ids with their schemas and their A16 contract rows,
	# every generator and baker proved the A16 way - invoke through the
	# registry, read the SAMPLES back from the model, control.undo ONCE, read
	# them back against the exact frames that were there - plus the typed
	# refusals (MIDI clip, empty clip, trimmed window, out-of-range arguments,
	# non-sample track, the oversize guard) each with the negative control that
	# it pushed no undo step. Needs a real Engine: the checkpoints are the
	# Track/Clip journal steps ProjectJournal owns.
	src/core/ControlSampleOperatorTest.cpp
	# cluster new-p17-25: sample.generate's ignored arguments - silence accepts
	# the amplitude and frequency it never reads (one undo step, all-zero
	# frames), while the tone/white/pink kinds keep the typed 0..1 refusal with
	# no undo step. A second binary because the file-length ratchet is not
	# moved for a fix.
	src/core/ControlSampleGenerateArgsTest.cpp
	# The sample bakers' NaN and non-finite guards (new-p22-66): NaN gain_db and
	# target_db, a subnormal peak whose scale overflows float, and an infinite
	# source sample - each refused before any checkpoint, with no undo step.
	src/core/ControlSampleBakeGuardTest.cpp
	# The window `sample.crop` counts is the source's (cluster new-p22-71): a project
	# whose stored `srcin`/`srcout` run past the source loads clamped, so the reply's
	# `frames` + `discarded` always add up to the source and can never wrap; a window
	# that starts past the source is rejected and the whole source keeps playing.
	src/core/ControlSampleCropWindowTest.cpp
	# 0.5.0 L05 (Q050-106): the stereo pair - sample.split_stereo's two mono files read
	# back against the source, and sample.edit_range op 'mono' with the documented
	# (L + R) / 2 mean, mono/stereo agent read-back and one-step undo through a project
	# save/load round trip.
	src/core/ControlSampleStereoTest.cpp
	# 0.5.0 L04 (Q050-031): clip.import_file - a MIDI or audio file becomes a clip, a bad one changes nothing - and the SMF note reader.
	src/core/ClipImportFileTest.cpp
	# 0.5.0 L05 (Q050-093): an imported loop's tempo and key detected; it follows the project or keeps its own rate.
	src/core/LoopImportWarpTest.cpp
	# The 0.3.0 note/scale/device wave (board task #648; feature-list rows 11, 66 and
	# 81): the fifteen ids, their contract rows and the REAL inverses - the seed pair
	# (persisted + undone), the repeatability pair of the seeded roll (same seed ->
	# identical take, different seed -> a different one), the three note transforms,
	# the slide verbs from the DEFAULT-flag trap state, the scale vocabulary and
	# context, scale.snap_notes with both of its inverse answers, and the MPE switch.
	src/core/ControlNoteScaleVerbsTest.cpp
	# Board card #712, lane 3 - session-wide dynamic tuning + the mts.* group.
	# ANCHOR NOTE: `grep -i microtuner tests/CMakeLists.txt` returns NOTHING
	# (there is no microtuner-named test anywhere in tests/); this entry IS the
	# scale/microtuner-family registration the brief's anchor meant - the
	# scale.* vocabulary test (#648) - so the anchor is immediately after it,
	# as asked, on the real entry. Proof: inactive baseline == the pre-#712
	# branch; a .scl load moving BOTH sounding notes onto the one table with
	# the transport playing and control.undo moving them back; ten typed
	# refusals with no table write and no undo step; 128-key parity against
	# Microtuner::keyToFreq over the SAME Scale/Keymap; the MTS-ESP refusal.
	src/core/SessionTuningTest.cpp
	# Cluster 5313: isolate the publication-window reader test from unrelated instrument plug-ins.
	src/core/SessionTuningPublicationTest.cpp
	src/core/ControlWarpCommandsTest.cpp
	# The groove pool and quantise surface (docs/GROOVE-POOL.md): the engine
	# half (the extraction and application arithmetic and the pool's XML form,
	# with no Engine at all), and the surface half (the seven registered
	# commands, their typed refusals, both inverses, and the <groove-pool>
	# element). The end-to-end socket proof is the ControlGrooveCommands ctest
	# below, which drives the real binary.
	src/core/GrooveTemplateTest.cpp
	src/core/ControlGrooveCommandsTest.cpp
	# The crash reporter's ARM pair (crash.enable / crash.disable, board task
	# #643): install() arms and uninstall() disarms, measured on the KERNEL's
	# dispositions (handlersArmed) and on real signals in forked children - with
	# the negative control: disarmed, a real SIGSEGV/SIGABRT writes NO report and
	# still kills the child by the signal, so the absence is "the handler is gone"
	# and not "the signal was swallowed".
	src/core/CrashReporterArmTest.cpp
	src/core/CrashReporterTest.cpp
	# Safe-start mode after a crash (feature row 77, board task #666): the crash
	# MARKER the next launch reads, the acknowledgement that makes the launch
	# after that a normal one, and the load-time PREDICATE - proven against a
	# REAL signal in a forked child and against the real Plugin::instantiate()
	# with a third-party module copy.
	src/core/SafeStartTest.cpp
	# The same feature's load-path half, in its own binary (the file-length
	# ratchet is not moved for a new feature - the ClipLinkTest /
	# ClipLinkPersistenceTest arrangement): a real plugin module copy, the plugin
	# search path pinned to it, and the real Plugin::instantiate() asserted to
	# hand back the DummyPlugin while safe-start is active and to load the module
	# once the session switch is off.
	src/core/SafeStartLoadPathTest.cpp
	src/core/DataFileFormatTest.cpp
	src/core/DataFileSaveIntegrityTest.cpp
	src/core/DataFileContainerRecoveryTest.cpp
	# ARCH-4 S2a: the document index (SPEC-ARCH-4 1.4) and the ONE condition
	# under which a project may carry one - the S1 preserved set being non-empty
	# (risk 2, "a release invariant"). The index's own slots are DOM-level; the
	# owed proof is the integration pair, which loads a real project carrying an
	# unclaimed <song> section, saves it, and verifies every recorded digest
	# against the canonical rendering of each section it names - what a reader
	# in any process would compute, which is the whole point of the digest being
	# canonical - through the integration path through Song and DataFile, not a
	# reimplementation of it -
	# with the SAME project minus that section re-saving with no index and no
	# namespace, so the additivity half is pinned beside the presence half
	# rather than assumed.
	src/core/DocumentIndexTest.cpp
	# The partial load's reducer (ARCH-4 S2b): reduceDocumentSections() is what
	# makes the spec's "prove the rest was not parsed" true rather than merely
	# asserted - the unselected section never reaches a parser. Pinned here: the
	# identity answer when nothing is skipped (the bytes, not an equal document),
	# byte-exactness against a deletion of the input's own ranges, and the three
	# boundaries an off-by-one would corrupt (a self-closing section, a section
	# that is the LAST child, and a same-named element one level deeper that must
	# NOT count as one), plus the refusal path that must return bytes unchanged.
	src/core/DocumentSectionsTest.cpp
	# The `.mmpz` v2 container (ARCH-4 S2c part 1): the shape of a project's
	# bytes decided by CONTENT rather than by a file name, so a v1 `.mmpz` and a
	# v2 one are told apart by their bytes and never by an extension that
	# configuration chose (SPEC-ARCH-4 risk 5). Pinned here: all three shipping
	# shapes plus the two a caller must refuse; XML recognised after a BOM and
	# leading whitespace; the entry-name rules that stop a section being
	# silently lost (the position is part of the name, a repeated name is
	# refused rather than merged); a container with no sections refused so that
	# writing v1 stays a decision; a ZIP without the skeleton refused BY NAME
	# rather than guessed at; and the slice's own honest limit asserted - a
	# subset read keeps the skeleton and the kept entries in the container's
	# order, while the entries it did not ask for were still read.
	src/core/ProjectContainerTest.cpp
	# The `.mmpz` v2 container (ARCH-4 S2c part 2): the document-level deriver
	# and reassembler that close the gap part 1 shipped with - writeContainer and
	# readContainer had zero production callers because nothing could turn a
	# document into entries or entries back into a document (src/core/main.cpp
	# said so verbatim in its --dump refusal). Pinned here: the RAW byte-identity
	# round trip this pair chose deliberately over the spec's corrected canonical
	# oracle (SPEC-ARCH-4 :544-557 - a raw cmp over a re-serialising path would
	# flake; this path never re-serialises), proven over an indented and a compact
	# document; the entry-naming reconciliation (the index's `entry` =
	# `name.xml` is NOT the container's key - sectionEntryName's position-first
	# name is, and the fixtures write `name.xml` so a deriver that keyed on it
	# would be caught); the deriver's refusals (no <z:index>, a nameless index
	# row whose dropped position would shift every later one, a section name the
	# container cannot file, a child the index does not name); the reassembler's
	# (missing skeleton, colliding entries, positions that disagree with the
	# index - with the pair ORDER shown free, position living inside the name);
	# and the integration pair through the real writeContainer/readContainer.
	src/core/ProjectContainerEntriesTest.cpp
	# Q050-007: the container as something a user SAVES and OPENS - ordinary
	# Save still legacy, the opt-in through project.save / the Save As choice /
	# the app/savecontainerv2 setting, project.open telling both by content,
	# legacy and v2 fixtures compared after save/load, an interrupted v2 save
	# recovered, a damaged container refused.
	src/core/ProjectContainerSaveTest.cpp
	# The export dither (TPDF) and the explicit SRC quality: the statistical
	# proof of the dither, the byte-level off-by-default proof, the converter
	# ratio convention, and the quality reaching the resampler.
	src/core/ExportDitherTest.cpp
	# Noise-shaped TPDF (owner decision 13): determinism, the measured shaping, and the
	# dither mode's mapping onto the pre-mode bool API.
	src/core/ExportNoiseShaperTest.cpp
	src/core/ExportWavDitherTest.cpp
	# cluster new-p12-317: a WAV write or close that failed is a FAILED export -
	# reported by the device, by the render and by RenderManager, with the broken
	# file removed instead of left behind. The failure is provoked by capping
	# RLIMIT_FSIZE, so it is deterministic: no disk, no timing, no race.
	src/core/ExportWavWriteErrorTest.cpp
	src/core/LoudnessReportTest.cpp
	src/core/LufsMeterTest.cpp
	# cluster 5701: meter.measure_file refuses a file whose reads come up short (a
	# truncated FLAC) instead of reporting the readable prefix as the whole file.
	src/core/MeterMeasureFileShortReadTest.cpp
	src/core/MasteringTest.cpp
	src/core/MasteringTestSourceMix.cpp
	# A render shorter than the meter's 400 ms gating block: a valid candidate
	# with an unavailable loudness must be delivered, not dropped.
	src/core/MasteringShortSourceTest.cpp
	# cluster 4056 (BUG 8): a mastering undo that could not remove or write back a
	# file reports it instead of answering "undone" over files that are still
	# there. The refusal is a permission bit, so it is deterministic.
	src/core/MasteringUndoFailureTest.cpp
	# cluster new-p10-74: a completed mastering.run counts the prior .wav files it actually
	# wrote, not every .wav the output directory held. Deterministic: the report the child
	# would have written is a JSON file the test lays down, and no child process is started.
	src/core/MasteringRunReportTest.cpp
	# Startup and CLI regressions: the selected UI scale, dump/compress refusals,
	# and session-marker cleanup on failed command startup.
	src/core/MainCliStartupTest.cpp
	# Import detection (0.3.0, feature row 34; the `detect.*` group's engine half):
	# a RIFF/WAVE synthesised BYTE BY BYTE at a known answer - click tracks at 128
	# and 90 BPM, an A major scale over an A bass - read back through the engine's
	# own SampleDecoder, so the decoder, the arithmetic and the vocabulary are all
	# on the path. It also asserts the refusals (no transients, no file) and the
	# detected-key field's XML round trip. Headless: no Engine, no window, no audio
	# device. Real-world accuracy is NOT measured here - see
	# docs/IMPORT-DETECTION.md.
	# DrumSynth level parsing and rendering (the high-level fixture catches integer
	# overflow before the renderer converts a level product to floating point).
	src/core/DrumSynthLevelTest.cpp
	src/core/ImportDetectionTest.cpp
	# ImportFilter must restore the ProjectJournal after a plugin throws.
	src/core/ImportFilterTest.cpp
	src/core/HydrogenImportTest.cpp
	src/core/MathTest.cpp
	src/plugins/EqFilterTest.cpp
	src/plugins/WatsynSelectedGraphTest.cpp
	# Q050-486: the shared loader for saved plug-in waveform data (bounds, strict base64, exact
	# counts, finite values, owning storage), and every plug-in that loads a graph through it,
	# driven through the real modules' saved XML. Both are AddressSanitizer builds on Linux (below).
	src/core/WaveformDataTest.cpp
	src/plugins/GraphWaveformLoadTest.cpp
	# cluster new-p17-203: a Watsyn note that starts while a graph edit has the staging
	# wavetable half rewritten must render the last complete published wave, never the
	# half-written one.
	src/plugins/WatsynWaveSnapshotTest.cpp
	# cluster new-p17-206: Watsyn's four wave-preset buttons are announced with the waveform each
	# draws, read from the real editor's controls the way assistive technology reads them.
	src/plugins/WatsynViewNameTest.cpp
	# The LIVE loudness tap (feature row 24 of docs/FEATURE-LIST-0.3.0.md, the
	# `meter.*` group's live half): what an armed tap reads, the three negative
	# controls that keep it honest - silence reads the sentinel, 10 dB more input
	# reads 10 LU higher, and a buffer fed through an armed tap is bit-identical
	# afterwards - plus zero allocations over 64 fed blocks. The socket proof of
	# the group itself is the registered ctest ControlMeterCommands
	# (tests/control-meter-commands.py).
	src/core/MeterTapTest.cpp
	# Source changes publish the tuner ring reset in the same generation.
	src/core/TunerTapTest.cpp
	# 0.5.0 L08 (MX-137): the phase view's tap - the chosen channel's newest stereo frames in a fixed ring of
	# atomics (the tuner tap's pattern), no allocation on the audio side, no torn frame for a racing reader.
	src/core/PhaseScopeTapTest.cpp
	# 0.5.0 L08 (MX-134): the input meter's live reading - the peaks since its own last read, beside meter.input's
	# take, which it leaves alone - and zero allocations in measure() (the audio thread's half).
	src/core/InputMeterTest.cpp
	src/core/MidiLearnTest.cpp
	# MIDI clock (0.3.0, the `clock.*` group's engine half): the master's
	# emitted message set for a known transport script, and the follower's
	# measurement - a rate it was told only by the pulses, a tempo CHANGE, no
	# lock without a clock, and a lock that drops when the stream stops. The
	# rate arithmetic lives here because an incoming clock cannot be injected
	# into a running instance from outside; the socket half of the proof is the
	# ControlClockCommands ctest below, which drives the real binary.
	src/core/MidiClockTest.cpp
	# Q050-277 (review round 2): the capture span's output contract - its sender never feeds the audio thread's
	# single-producer MIDI path, and a span is admitted only when its START and STOP both fit the capture ring.
	src/core/MidiClockCaptureOutputTest.cpp
	# Q050-026: WHICH clock the follower listens to. The source `clock.slave_set`
	# stores used to be reported and never read, and every client delivered clock
	# bytes with no sender, so any connected device could drive the tempo. Two
	# ports are configured here and both halves are held: the unchosen one cannot
	# move the follower's state (no pulses, no lock, no Song tempo) while the
	# chosen one updates it, a switch forgets the old device's measurement, an
	# unnamed raw-client stream is still followed while no source is chosen, and a
	# name the follower cannot hold is refused invalid_args.
	src/core/MidiClockSourceTest.cpp
	# Cluster new-p17-98: the lock timeout belongs to the pulse WINDOW, not to the lock - a
	# stream that stops before it locked is aged out too, so a resumed device locks after one
	# quarter note of its own pulses. Own binary because MidiClockTest.cpp is at the file-length
	# ratchet (500 of 500 code lines).
	src/core/MidiClockExpiryTest.cpp
	src/core/MidiInputGateTest.cpp
	src/core/MidiWinMMShortMessageTest.cpp
	# cluster new-p14-180: a WinMM device-list refresh keeps, drops and restores subscriptions.
	src/core/MidiWinMMDeviceRefreshTest.cpp
	src/core/MidiLearnThreadTest.cpp
	src/core/MidiSurfaceInputTest.cpp
	src/core/MidiRetroCaptureTest.cpp
	src/core/MidiOutQueueTest.cpp
	# cluster new-p14-167-port: the output queue's two producers - the audio thread's notes and the main
	# thread's patch change - both reach the consumer, driven through a test-only push hook.
	src/core/MidiOutQueueProducersTest.cpp
	# Q050-246: repeated 1/32-note output timing through an ALSA sequencer loopback (skips without ALSA).
	src/core/MidiOutTimingTest.cpp
	src/core/FrozenTakeHandoffTest.cpp
	src/core/FrozenTakeRoundTwoTest.cpp
	# new-p14-354: the frozen take's pass allowance on spans that overflow a tick_t subtraction.
	src/core/FrozenTakeCapacityTest.cpp
	src/core/FreezeRegionRepairTest.cpp
	# cluster new-p10-33: a region freeze names the clips it muted by their STABLE id, so two clips at
	# the same window are told apart - and a record written before the id (window only) still releases its
	# clip. A companion file rather than more slots in FreezeRegionRepairTest, which is at the file-length
	# ratchet's limit.
	src/core/FreezeMutedClipIdentityTest.cpp
	# cluster new-p10-434: a frozen take's qint64 source window is cut or refused at Sample's int bounds, never wrapped.
	src/core/FrozenTakeWindowBoundsTest.cpp
	# Q050-124: a frozen mixer bus - capture, substitution, commands, undo, save/load, failures, allocation probe.
	src/core/MixerBusFreezeTest.cpp
	src/core/AudioBusPlayHandleQueueTest.cpp
	# cluster new-p17-223: a realtime add the bus refuses is parked, not freed on the audio thread, and reclaimed off it.
	src/core/AudioBusEditRefusalTest.cpp
	src/core/AutomationRenderAllocationTest.cpp
	# cluster gui-1201: starting a note (play handle buffer, base detuning, session tuning) allocates nothing on the render thread.
	src/core/NoteStartAllocationTest.cpp
	# new-p16-295: the scratch builds its clip and value lists in O(N log N) relocations, not O(N^2).
	src/core/AutomationScratchWorkTest.cpp
	src/core/SlicerTPlayheadTest.cpp
	# Q050-156: recording a bounded input take straight into AudioFileProcessor / SlicerT, through the agent surface.
	src/core/SamplerTakeTest.cpp
	src/core/MidiEventToByteSeqTest.cpp
	src/core/RetroMidiCaptureCommandsTest.cpp
	src/core/MidiProbabilityPersistenceTest.cpp
	# The engine half of MIDI controller auto-reconnection (0.3.0 feature-list
	# row 18, OWNER-31 item 7): identity parsing (the volatile ALSA address is not
	# part of an identity), a loss counted once on the transition, a device that
	# comes back at a NEW address being re-attached without user action, the mode
	# that records without re-attaching, an explicit unsubscribe never being
	# re-attached, and two clients sharing one name being reported rather than
	# guessed. No physical MIDI device is needed: the client and port are
	# synthetic. The headless Engine supplies the Song and journal for the slot
	# that proves a recorded binding resolves the replacement port after track
	# deletion; the ControlMidiReconnect transcript below drives the real binary
	# and a real external ALSA client.
	src/core/MidiReconnectTest.cpp
	# cluster new-p12-129: a device that unplugs and replugs between the
	# one-second inventory polls keeps the same name in the port list while
	# its kernel subscription died; reconciliation must detect the missing
	# subscription independently of name-list differences.
	src/core/MidiReconnectFastReplugTest.cpp
	src/core/MixerAbRegressionTest.cpp
	src/core/MixerConcurrencyTest.cpp
	src/core/MixerRoutingBackwardCompatTest.cpp
	src/core/MpeExpressionTest.cpp
	src/core/MpeInputPathTest.cpp
	src/core/MpeNoteStorageTest.cpp
	# cluster 5078: the same key on two MPE member channels is two live notes.
	src/core/MpeSameKeyChannelsTest.cpp
	# Q050-016 round 3: the realtime half of the per-note expression streams -
	# a copy (the audio thread's NotePlayHandle) allocates and frees nothing, an
	# edit while a copy is alive never changes the copy's stream, the final
	# release on the realtime path retires instead of freeing, and copies racing
	# real edits on another thread never tear (absolute AllocationProbe counts).
	src/core/MpeStreamSnapshotTest.cpp
	# Per-note MPE pressure and timbre REACH PLAYBACK (0.3.0 feature-list row 8,
	# task #649): one block rendered through the real note path with the
	# expression against the same block without it, through an in-tree MIT test
	# instrument (tests/src/plugins/MpeTestConsumer.cpp) that turns the two axes
	# it consumes into its own output level - plus the live half, a channel
	# pressure event arriving on the sounding note's own member channel. Without
	# the route every measured ratio is exactly 1.0 and the test fails;
	# docs/MPE.md §4 and docs/KNOWN-LIMITATIONS.md carry the claim it backs.
	src/core/MpePlaybackTest.cpp
	# Q050-311: MPE pressure (intensity) and CC74 (brightness) heard on a built-in synth (TripleOscillator).
	src/core/MpeSynthExpressionTest.cpp
	# The #602 modulation layer: the ENGINE half (the LFO arithmetic, the target
	# resolver, the per-block relative write and the persistence round trip) and
	# the SURFACE half (the ten modulator.*/note.expression.* commands, their
	# A16 classes and their inverses). docs/MODULATION.md is the design record.
	src/core/ModulationLayerValueTest.cpp
	src/core/ModulationLayerTest.cpp
	# The audio thread's modulation snapshot is plain bytes (no QPointer copied in the
	# seqlock) and a destroyed target is skipped through its liveness token.
	src/core/ModulationAudioViewTest.cpp
	src/core/ControlModulatorCommandsTest.cpp
	# R6.3: the success path of every command the suite had only ever refused (gate 1's checked-command ratchet).
	src/core/ControlSuccessPathsTest.cpp
	src/core/ControlNoteExpressionCommandsTest.cpp
	# The PROJECT path of the same layer (task #680): modulators authored on the
	# surface, written by project.save, the session cleared, project.open - and
	# the reopened layer asserted identical, value by value and document for
	# document. The three files above cover the layer's own serialiser, the
	# surface and a hand-authored fixture project; none of them round-trips a
	# surface-created layer through a real .mmp.
	src/core/ModulationLayerProjectRoundTripTest.cpp
	src/core/MultiTrackRecorderTest.cpp
	# The recording ENGINE surface (0.3.0, feature rows 14/16/64): the arbitrary
	# input count proved with real takes (N routes, N channels, each take
	# sample-exactly its own channel of the interleaved block), the stereo-bus
	# entry point unchanged, and the retrospective AUDIO window - off by default,
	# bounded, drop-oldest, non-allocating on the producer path, and a take that
	# holds exactly the retained frames. No sound card: the device's own answer is
	# reported by record.input_get_state and asserted over the socket in
	# ControlRecordInputs below.
	src/core/RecordingInputPathTest.cpp
	src/core/RetroAudioCaptureTest.cpp
	# ARCH-4 S1a: the namespace table and resolver. The compatibility table's
	# five GUI-section entries are facts about OTHER files, so the test reads
	# those files' nodeName() literals out of the source tree rather than
	# restating them - it needs the source root, passed below.
	src/core/NamespaceRegistryTest.cpp
	src/core/NoteRandomTest.cpp
	src/core/NoteTransformTest.cpp
	src/core/PhaseDSidechainTest.cpp
	# M0 automation prepass: full mixer renders pinned to the c405233f8 binary,
	# the immediately-previous-setter interpolation start, and the teardown guard.
	src/core/AutomationPrepassProofTest.cpp
	src/core/PhaseFChannelScaleTest.cpp
	src/core/PluginLogoResourceTest.cpp
	src/core/PluginAudioPortsTest.cpp
	src/core/PluginScanCacheTest.cpp
	# Q050-010: the background rescan's library loads run off the interface thread, through app.tasks.
	src/core/PluginScanWorkerTest.cpp
	# Q050-010: browser.peaks_start's job through app.tasks: ids, cancels at every stage, failure, responsiveness.
	src/core/PeakJobsTest.cpp
	# 0.5.0 Q050-018: a project with unavailable instruments/effects keeps their XML and reports placeholders
	src/core/MissingDevicesPreserveTest.cpp
	# Q050-018 review round 2: every mixer chain, save/reopen and the real GUI project-loaded notice.
	src/core/MissingDevicesRound2Test.cpp
	# ReverbSC's C allocation API: invalid channel counts and allocation failures.
	src/plugins/ReverbSCCreateTest.cpp
	src/core/VstSubPluginFeaturesTest.cpp
	# The reader half of ARCH-4 S2b, integration rather than unit: a project opened
	# with sections named to SKIP. Pinned here: the content element name DERIVED from
	# the root's type attribute (the "pattern" -> midiclip compat mapping is what
	# proves it, so reading the attribute instead would still pass a naive fixture),
	# the reduction happening on BOTH payload shapes (raw and qUncompress-ed - a
	# legacy .mmpz arrives compressed), a report that describes the DOCUMENT rather
	# than the request (a name that was asked for and never present is not "skipped"),
	# the surviving document being byte-identical to a load that never had the section,
	# and the read-only policy: a partial session refuses to save unless every writer
	# is told, and a REFUSED load is not a partial one.
	src/core/PartialLoadTest.cpp
	src/plugins/PatmanLoadTest.cpp
	# cluster new-p9-329-port: the OpulenZ instrument's teardown must stop the
	# audio thread (by removing the play handles) BEFORE the emulator and its
	# render buffer are freed, and it must free them under the mutex that
	# guards them. The test compiles the plugin's own sources so that it can
	# watch the real teardown.
	src/plugins/OpulenZLifetimeTest.cpp
	# cluster new-p10-380-port-port: a short sid_fillbuffer fill must leave the un-written tail silent.
	src/plugins/SidInstrument.cpp
	src/core/ProjectOpenIntegrityTest.cpp
	# cluster new-p17-21: what project.open's `error_count` counts - the load
	# errors that OCCURRED, not the distinct messages they were grouped into.
	# Its own file because ProjectOpenIntegrityTest is at the file-length
	# ratchet's 500-line limit.
	src/core/ProjectOpenLoadErrorsTest.cpp
	src/core/ProjectRecoveryTest.cpp
	src/core/ProjectVersionTest.cpp
	src/core/RackMacrosTest.cpp
	src/core/RackTest.cpp
	# cluster new-p21-53: rack.add_chain's undo removes the chain that call created, not the rack's newest.
	src/core/RackAddChainUndoTest.cpp
	src/core/RackZonesTest.cpp
	# 0.5.0 E20/E38: rack zones route notes to their chain; a zone's sample plays.
	src/core/RackZoneRoutingTest.cpp
	# 0.5.0 F2: output buses, MIDI parts, layers, the voice pool; the layer/part/voice commands
	src/core/InstrumentRoutingTest.cpp
	src/core/InstrumentLayersCommandsTest.cpp
	# cluster new-p18-38: direct base-instrument note-offs pair with their note-ons in FIFO/channel order;
	# split out so InstrumentLayersCommandsTest.cpp stays under the file-length ratchet.
	src/core/InstrumentLayersBaseNoteOffTest.cpp
	# cluster new-p8-131-port: a layer insert or removal publishes its zones and its layer slot as one edit.
	src/core/InstrumentLayerZonePublishTest.cpp
	# cluster new-p14-118: a parameter index keeps its model for the instrument's lifetime while the
	# instrument's own model tree changes (a parameter appears under an earlier child, or is destroyed).
	src/core/InstrumentParameterStabilityTest.cpp
	# cluster new-p14-118: plugin.param_get/param_set keep naming the same model while a
	# device's parameters are destroyed and added (the indexed control-command path).
	src/core/ControlInstrumentParameterStabilityTest.cpp
	# MX-157 (BUGS 11.34): a hosted instrument's latency reaches PDC, measured on rendered audio
	src/core/InstrumentLatencyPdcTest.cpp
	# cluster new-p18-39: a layer's mute, solo and level reach its routed extra output buses (real CLAP host)
	src/core/LayerRoutedBusMixTest.cpp
	# Q050-174 (MX-159): low-latency monitoring takes an armed latent instrument off its alignment, on rendered audio
	src/core/InstrumentLowLatencyMonitorTest.cpp
	src/core/RecordClipTest.cpp
	src/core/InputChannelRingTest.cpp
	src/core/RecordRingBufferTest.cpp
	# Q050-045: a real SIGKILL of a recording child, recovery measured against the captured frames.
	src/core/RecordingCrashLossTest.cpp
	src/core/RetroMidiRingTest.cpp
	# The VST remote client's per-period MIDI helpers (plugins/VstBase/VstMidiEventBatch.h): an
	# allocation-free sort and a bounded queue. The client itself is an out-of-process executable.
	src/core/VstMidiEventBatchTest.cpp
	# The VST remote client's lock-free shared-block handoff (plugins/VstBase/VstShmHandoff.h):
	# the writer drains held readers before resizing, and the read window does not allocate.
	src/core/VstShmHandoffTest.cpp
	# The channel counts the VST remote client converts from the plugin's signed numInputs/numOutputs
	# (plugins/VstBase/VstChannelCount.h): an out-of-range count is refused, never wrapped into range.
	src/core/VstChannelCountTest.cpp
	# The VST host's PE machine-type probe (plugins/VstBase/PeMachineType.h) reads only bytes inside the file:
	# a truncated or malformed binary is rejected, never read past the mapping.
	src/core/VstPeMachineTypeTest.cpp
	# The bounded lock-free MIDI hand-off the instrument hosts use to get events off their audio paths
	# (include/MidiHandoffQueue.h): FIFO, drop-and-count when full, no allocation, no lost accepted event.
	src/core/MidiHandoffQueueTest.cpp
	# Carla's plugin boundary uses the production MIDI encoder and fixed-capacity drain with a native API stand-in.
	src/plugins/CarlaMidiHandoffTest.cpp
	# cluster new-p14-428: each Carla period's MIDI reaches the plug-in in time order, cuts kept in place.
	src/plugins/CarlaMidiHandoffOrderTest.cpp
	# cluster new-p10-545: the preallocated planes behind CarlaInstrument::playImpl(): capacity, clipping,
	# silent planes, no allocation after construction, and a maximum period on a small thread stack.
	src/plugins/CarlaRenderBuffersTest.cpp
	# The SF2 player's note path: the note hand-off from the note stage to the
	# render stage must not allocate on the audio thread.
	src/plugins/Sf2PlayerRealtimeTest.cpp
	# cluster new-p10-397: the player hands a released note's note-off to the
	# render stage once, so an overlapping note of the same pitch keeps its
	# voice. An executable of its own: its prerequisite (the player module and
	# the SoundFont) is hard, and the realtime test is at the file-length
	# ratchet.
	src/plugins/Sf2PlayerNoteOffTest.cpp
	# Cluster new-p9-456: a layered SoundFont makes more than four voices for one
	# note, and the player's per-note pitch update has to reach every one of them.
	# Its own file because the realtime test is at the file-length gate's limit.
	src/plugins/Sf2PlayerNoteVoiceTest.cpp
	# Cluster new-p17-202: the real-time-safe hand-off of Watsyn's oscillator
	# parameters (plugins/Watsyn/WatsynParamHandoff.h) - the editing thread
	# publishes a set, the audio thread takes it, and a reader taken while a
	# publication is in progress never sees half a set and never waits.
	src/plugins/WatsynParamHandoffTest.cpp
	# The system semaphore's timed acquire (the shared-memory transport's audio-thread waits use it).
	src/core/SystemSemaphoreTest.cpp
	src/core/RecordingRealtimeTest.cpp
	# Cluster new-p15-177: clip destruction races record-handle claiming (~SampleClip must
	# take the engine change lock before it frees its prepared record handles).
	src/core/SampleClipRecordTeardownTest.cpp
	src/core/RelativePathsTest.cpp
	src/core/ReversibilityContractTest.cpp
	# The record's BYTE bound where the newest record alone is bigger than the whole
	# cap (cluster 5020): automation.clear over a clip whose points fill more than
	# MaxTransactionBytes, split out of ReversibilityContractTest to keep that file
	# under the file-length ratchet.
	src/core/ReversibilityRecordBoundsTest.cpp
	src/core/ReversibilityUndoTest.cpp
	# The device half of the A16 undo proofs (plugin.bypass, plugin.unload and the
	# device-state restore), split out of ReversibilityUndoTest to keep both files
	# under the file-length ratchet.
	src/core/ReversibilityUndoDeviceTest.cpp
	# Cluster 5709: undoing mixer.add_channel / bus.create deletes the channel
	# that command created, by its persistent id, even after an earlier channel
	# was removed (or a later one added) with no undo step of its own. Its own
	# file so ReversibilityUndoTest stays under the file-length ratchet.
	src/core/MixerAddChannelUndoTest.cpp
	# The in-app revision timeline (feature-list row 76, OWNER-31 item 30): the
	# list/compare/restore surface over the revision artefacts the engine already
	# writes - real project documents, a real `.bak`/`.rev0`/autosave fixture, and
	# a real git repository for the history half - driven through the registry, so
	# the proof covers the path a socket client takes.
	src/core/RevisionTimelineTest.cpp
	# The keep-3 restore's staging file (cluster new-p12-185-port): a restore
	# whose replacement failed keeps the bytes it staged, and the retry of that
	# restore finds them again - including for a project file whose name holds
	# glob characters. Split out of RevisionTimelineTest to keep that file under
	# the file-length ratchet.
	src/core/ProjectRevisionRestoreStagingTest.cpp
	# The keep-3 restore into a project file that does not exist (cluster new-p15-24): the
	# recorded undo removes the file the restore created instead of restoring revision 0,
	# and the advertised inverse is control.undo. Driven through the registry with a real Engine.
	src/core/ProjectRestoreMissingTargetTest.cpp
	# The undo of a revisions.restore that CREATED the project file (cluster
	# new-p15-27, BUG 9): undo removes the file only while it still holds the bytes
	# the restore wrote, and leaves a newer file at the path in place. Its own file
	# so RevisionTimelineTest does not grow past the file-length ratchet.
	src/core/RevisionRestoreCreatedFileUndoTest.cpp
	# Luna cluster 5291: a `git` child gets ONE deadline, not one per wait. The
	# seam supplies the program, the clock and a witness for the budget each wait
	# is handed, so "a child that spent most of the bound starting" is a number
	# this test chooses instead of 2.5 s it sleeps for - and the stand-in `git` is
	# this executable itself, so the case needs neither a repository nor the
	# machine's git.
	src/core/RevisionTimelineGitTimeoutTest.cpp
	# ARCH-4 S1b: the elements a loader did not claim, kept verbatim so that
	# opening and re-saving cannot destroy them (SPEC-ARCH-4 1.6.1). The
	# mechanism's own slots are unit-level; the owed proof is the integration
	# pair, which writes a real project file carrying an unknown section and an
	# unknown track child, loads it through Song::loadProject and saves it
	# again - so what is pinned is the whole round trip and the report that
	# names what was left unclaimed, not the helper in isolation.
	src/core/UnclaimedElementsTest.cpp
	# ARCH-4 S1c: the <trackcontainer> children this build cannot construct -
	# a <track> whose `type` has no class here, and an element that is not a
	# track at all (SPEC-ARCH-4 1.6.2). Pins that neither is dropped and neither
	# is coerced into an instrument track, across a real load -> save -> load
	# -> save, with the negative control that a type this build CAN build is
	# claimed and never reported.
	src/core/UnclaimedTrackTypeTest.cpp
	# The bounded, coalescing undo (task #623): the declared depth caps, the
	# drag rule, the byte budget and the refusal of an evicted step.
	# A JournallingObject restored with a file id while no project journal exists
	# (before Engine::init): the restore must not dereference the null journal.
	src/core/JournallingObjectRestoreTest.cpp
	# The id a journalling object gives back (cluster new-p21-201): an object built
	# with no journal carries id 0, and destroying it - or giving it an id - while
	# an engine is live must not write that id into the journal's table.
	src/core/JournallingObjectIdReleaseTest.cpp
	src/core/UndoBoundsTest.cpp
	# Cluster new-p8-80-port: the transaction record's byte budget is the undo
	# stack's own, so a record is never evicted while its step is undoable.
	src/core/TransactionRecordBudgetTest.cpp
	# WF-033: the undo history saved with the project - a real save -> open -> undo
	# round trip through the control surface, checking every undo against the
	# document before the edit (ids, automation links, plug-in data, sample refs).
	src/core/UndoHistoryPersistenceTest.cpp
	# WF-033: the undo history's OWN options - the opt-in, the step and byte caps
	# and what turning persistence off costs. The format half (what a load accepts
	# and discards) stays in UndoHistoryPersistenceTest.cpp; the fixtures both
	# halves build are in tests/src/core/UndoHistoryTestSupport.h.
	src/core/UndoHistoryOptionsTest.cpp
	# Q050-044: project.open over an unsaved session and script.run each leave ONE
	# undo step that restores the whole project, and refuse when it would not fit the budget.
	src/core/SessionCheckpointTest.cpp
	# Q050-044 round 2: both retained checkpoint snapshots count toward the byte cap.
	src/core/SessionCheckpointBudgetTest.cpp
	# new-p14-297: the REDO half of the same step - undoing a project.open takes the opened
	# project's loaded history off the journal, and its redo puts that history back with the
	# project. Its own file because SessionCheckpointTest.cpp is at the 500-code-line ratchet.
	src/core/SessionCheckpointRedoTest.cpp
	src/core/TakeLaneCompTest.cpp
	# The take lanes' own half of the comping tests (the composite half stays
	# in TakeLaneCompTest.cpp); the fixtures both halves use are in
	# tests/src/core/TakeLaneTestSupport.h.
	src/core/TakeLaneTest.cpp
	# ARCH-4 slice S7, lanes native (SPEC-ARCH-4 1.1 sketch, migration row
	# <takelanes>+clip lane -> <z:lane id>; BRIEF-2026-09-22 LANE 13 pins this
	# entry to sit immediately after the TakeLaneTest entry above): the
	# document layer - the top-level <z:lanes> section's shape and the lane
	# entities' ids, the save/load/save byte identity of a project that uses
	# lanes, the lane-free additive pin (no section, no takelanes, no z:
	# binding), and the RISK 1 negative control that fails on new-model state
	# planted under <track>.
	src/core/LanesUpconvertTest.cpp
	# ARCH-4 slice S8, scenes native (SPEC-ARCH-4 5.1 row S8, migration row
	# <session>+<scenes>+<clips> -> <z:scenes>+<z:cell>): the document layer -
	# the top-level <z:scenes> section's shape and its (track, scene)
	# coordinates, the legacy <session> block upconverting into it, the
	# save/load/save byte identity of a project that uses scenes, the
	# scene-free additive pin (no section, no block, no z: binding), and the
	# RISK 1 negative control that fails on new-model state planted under
	# <track>.
	src/core/ScenesUpconvertTest.cpp
	src/core/RemotePluginAudioPortsTest.cpp
	src/core/RemotePluginClientE2ETest.cpp
	src/core/RenderJobQueueTest.cpp
	# cluster new-p12-261: a job whose doProcessing() throws gives its claim back instead of
	# staying InProgress, which no later process() call can claim.
	src/core/ThreadableJobStateTest.cpp
	# Q050-167: the render-side worker wake is a post, not a lock - the legacy macOS path's
	# allocation and mutex are gone, and every period of a repeated wake delivers its jobs.
	src/core/AudioWorkerWakeTest.cpp
	src/core/RoutingGraphLiveTest.cpp
	# cluster new-p17-154 (BUG 13): the equivalence proof above must FAIL when
	# the committed reference render is absent, instead of warning and passing.
	# This guard runs that binary with the reference pointed at a path that does
	# not exist and requires the run to fail (its control run uses the asset).
	src/core/RoutingGraphLiveReferenceGuardTest.cpp
	src/core/RoutingGraphScheduleTest.cpp
	src/core/RoutingGraphTest.cpp
	src/core/PdcMixerTest.cpp
	# The patcher node-graph group (feature row 69, docs/PATCHER-GRAPH.md): the
	# two ids and their A16 rows, the read of a chain's derived graph, and the
	# EDIT - proved by rendering the channel through the mixer before and after
	# a re-wire (the re-wired render is the linear one without the bypassed
	# effect's gain), by surviving EffectChain::rebuildRoutingGraph() - what
	# plugin.load calls - and by control.undo. The graph is built from two
	# legacy test effects, because a chain of audio-plugin devices keeps its
	# plain effect loop and would prove nothing.
	src/core/PatcherCommandsTest.cpp
	# cluster new-p9-114: DeltaTap::setEnabled releases the model-change guard when its scratch growth throws.
	src/core/DeltaTapTest.cpp
	# An EffectChain's authored patch wiring survives saveSettings/loadSettings: the
	# <patchwiring> child, the derived wiring when it is absent or malformed, and no
	# child at all on a derived chain (old projects' format).
	src/core/PatcherWiringPersistenceTest.cpp
	src/core/VcaGroupTest.cpp
	# Mixer channel pan (MixerChannel::m_panModel): the render, the file and the command.
	src/core/MixerChannelPanTest.cpp
	# 0.5.0 L09 MX-037: the listen bus (AFL / PFL).
	src/core/MixerListenTest.cpp
	# 0.5.0 F1: hardware outputs, cue mixes, hardware inserts
	src/core/HardwareIoTest.cpp
	# 0.5.0 F1: the hardware bus reads only the frames of its period
	src/core/HardwareOutputBusTest.cpp
	# 0.5.0 theme 24: the task area's reporting API and task.* commands
	src/core/TaskCenterTest.cpp
	# cluster new-p9-464: an owner destroyed on its own worker forgets its jobs there, and the callbacks those jobs
	# handed in capture the owner - they must be uncallable before forget() returns. Split out of TaskCenterTest.cpp
	# to keep that file under the file-length ratchet.
	src/core/TaskCenterOwnerLifetimeTest.cpp
	# cluster new-p9-464: a callback that ends its own task is still behind a gate forget() waits on, read through
	# TaskCenter::callbacksKeptForTesting(). A separate file: it needs that seam, which the reversal of the fix
	# removes, and the behavioural half above must stay buildable without the fix.
	src/core/TaskCenterCallbackGateTest.cpp
	# Destroying a pool drains tasks already queued behind a running task.
	src/core/ThreadPoolTest.cpp
	# 0.5.0 F7: surround channels, the surround panner, the downmix
	src/core/SurroundTest.cpp
	# cluster new-p11-31: a stored zero downmix gain replays through its inverse
	src/core/SurroundDownmixZeroGainTest.cpp
	# 0.5.0 F7: the multichannel WAV export of a surround master (PCM-measured renders)
	src/core/SurroundExportTest.cpp
	# 0.5.0 L09: send pan, sends from many channels, nested / linked / shared VCA groups, mixer view modes.
	src/core/MixingRoutingTest.cpp
	# cluster 5711: a refused route creation leaves no undo step behind.
	src/core/RouteRefusalUndoTest.cpp
	# 0.5.0 L08: the strip stages (trim, polarity, mono, pan modes), meters, solo safe, mute / solo many.
	src/core/MixerStripTest.cpp
	# 0.5.0 L10: plugin.copy / chain.copy / plugin.ab, the plug-in organiser and folders.
	src/core/DeviceCopyTest.cpp
	# cluster new-p16-192: the control-change byte a remote-control page sends back for a parameter
	# whose limits or value are not finite - ccValueOf() must not round a non-representable value.
	src/core/RemoteFeedbackRangeTest.cpp
	# The organiser, plug-in folder and preferred-format halves of DeviceCopyTest, split out to keep
	# both files under the file-length ratchet.
	src/core/DeviceOrganiserTest.cpp
	# Q050-066 stage 1: a drum rack's sample pads created, edited, undone and read back through a save.
	src/core/DrumRackPadsTest.cpp
	# 0.5.0 L10 (rework cluster 5639): plugin.ab store undo and redo after the device was recreated.
	src/core/DeviceAbUndoTest.cpp
	# 0.5.0 L03 / L02: count-in, pre-roll, the record mode, cycling takes, the launcher's bindings.
	src/core/RecordingPassTest.cpp
	# cluster new-p16-96: a lost learned note-off must not stick the next Gate press (BUG 10);
	# the companion split of RecordingPassTest.cpp at the file-length gate.
	src/core/RecordingPassGateReleaseTest.cpp
	# Q050-217.1: a MIDI note or control-change bound to an argument-free built-in command - one
	# dispatch per activation through the registry, read back, replaced, and undone as one step.
	src/core/MidiCommandBindingsTest.cpp
	# cluster new-p23-6: the binding STORE's undo rule - one edit one step, a repeat none, the
	# list order kept - split out of the dispatch test above to stay under the file-length ratchet.
	src/core/MidiBindingUndoTest.cpp
	# Q050-217.2: the same bindings targeting a SAVED WORKFLOW - a note and a CC each run it once
	# through workflow.run, read back, surviving a config reload and resolving the library in use.
	src/core/MidiWorkflowBindingsTest.cpp
	# 0.5.0 L11 / L12: search expressions, collections, track presets, importing tracks, the hand-off folder.
	src/core/LibraryProjectsTest.cpp
	# cluster new-p17-271: a collection store write the kernel cuts short is refused, and the store keeps what it had.
	# The short write is provoked by capping RLIMIT_FSIZE, so it is deterministic: no disk, no timing, no race.
	src/core/BrowserCollectionStoreWriteTest.cpp
	# cluster new-p15-286: the same short write for the library's index store - a save the kernel cuts
	# short is refused, the previous index stays on disk, and the scan reports the failure.
	src/core/BrowserIndexStoreWriteTest.cpp
	# cluster new-p16-310: overlapping or repeated scan roots list a file once, and the scan's
	# progress count (Status::scanned) must count it once too, not once per visit.
	src/core/BrowserIndexScanProgressTest.cpp
	# cluster new-p8-288: the READ side of the same store - a truncated, non-object or empty
	# browser-index.json is reported (Status::error, browser.index_status), not read as an empty
	# index that loaded; a rescan rebuilds it, and a valid store past MaxEntries still loads.
	src/core/BrowserIndexLoadTest.cpp
	# cluster new-p17-242: a cancelled (or failed-save) scan publishes the walk's final
	# scanned/analysed counts instead of the last 64-file checkpoint (often zero);
	# cancellation is injected at an exact count through the scan-progress probe.
	src/core/BrowserIndexCancelTest.cpp
	# Focused regressions for track preset command replies.
	src/core/TrackPresetCommandsTest.cpp
	# R2.4: the punch region's frame-accurate audio gate (include/PunchWindow.h).
	src/core/PunchWindowTest.cpp
	# Mixer::refreshGroups publishes each channel's VCA gain with ONE store, so a
	# concurrent reader (the audio thread) never sees a grouped channel at unity.
	src/core/VcaRefreshAtomicityTest.cpp
	# The `vca.*` command group's own suite (OWNER-31 item 11, phase-locked
	# multitrack edit groups): the fourteen ids and their schemas, the typed
	# refusals junk arguments must produce, the measured effect of the fader and
	# of membership read back through vca.get_state, and the A16 inverses
	# through control.undo - including a phase-locked move across several
	# tracks, which must be ONE undo step. VcaGroupTest above stays the engine
	# half's suite (#622) and this lane extends it for the edit set; the socket
	# proof of the same claims is the registered ctest ControlVcaCommands below.
	src/core/ControlVcaCommandsTest.cpp
	# The other half of the same proof (the two were one file at 613 lines and
	# Gate 7 refuses a NEW file over 500): the phase-locked move across several
	# tracks, the unlocked/skipped reporting, the lock's three refusals and the
	# entity's own edit set + lock in the mixer element. The helpers both halves
	# use are in src/core/ControlVcaTestSupport.h.
	src/core/ControlVcaEditGroupsTest.cpp
	# vca.set_links / vca.set_parent with a request that changes nothing: no undo step, no
	# modified mark, and the one real change still one undo step (src/core/ControlCommandsVcaNest.cpp).
	src/core/ControlVcaNestTest.cpp
	# R3.5: the phase-locked split, trim, slip and fade.
	src/core/ControlVcaLockedEditsTest.cpp
	# R3.2: clip.consolidate - the clips' own audio (gain, fades, the composite's gate, a
	# muted track included) becomes one clip; refusals change nothing; one undo restores.
	src/core/ClipConsolidateTest.cpp
	# R2.1: input monitoring on the real engine - In/Off/Auto measured on the master meter
	# with a synthetic capture feed, the instrument track's two modes, save/undo.
	src/core/InputMonitorTest.cpp
	# R2.2: a take recorded through the Dummy's loopback fixture lands on the played transient.
	src/core/RecordingLatencyTest.cpp
	# R2.3: AudioDevice::publishCaptured, the one capture publisher ALSA/JACK/SDL/PortAudio call.
	src/core/CapturePublisherTest.cpp
	# R1.1 + R1.3: the 20 Hz LFO zipper measured at the block rate, and the per-sample
	# modulation route that beats it by two orders of magnitude without allocating.
	src/core/ModulationRateTest.cpp
	# R4.1: the run loop a plugin editor asks for - descriptors and timers on the Qt loop.
	src/core/PluginEditorHostTest.cpp
	# R7.4: the engine's render cost - sixteen tracks, plain and with a sample-accurate automated
	# fader - as a tracked number (the opt-in +20% gate, tests/src/core/BenchmarkBaseline.h).
	src/core/EngineRenderBenchmarkTest.cpp
	# The Dummy device keeps real time (it drifted far below it on macOS: sleep overshoot was lost).
	src/core/DummyPacingTest.cpp
	src/core/ScriptBindingsTest.cpp
	# cluster 5334-port: zene.midiOut() notes leave through the engine's MIDI client.
	src/core/ScriptMidiOutTest.cpp
	# 0.5.0 scripting spine: zene.command reaches every registered command and keeps the sandbox.
	src/core/ScriptCommandBridgeTest.cpp
	# 0.5.0 engine wiring E13: an LV2 plug-in's own state survives a save and a load.
	src/core/Lv2StateTest.cpp
	# cluster new-p14-156: Lv2Proc's MIDI input handoff is bounded and lock-free - a full queue or a
	# producer that loses the reservation race is refused and counted, never made to spin on the
	# audio thread; events stay ordered, the consumer drains them, and producing allocates nothing.
	src/core/Lv2MidiHandoffTest.cpp
	# 0.5.0 engine wiring E9: a hosted plug-in's sidechain bus is fed the mixer's sidechain.
	src/core/SidechainInputsTest.cpp
	# 0.5.0 engine wiring E25: the lock-free MPSC queue JACK MIDI out is fed through.
	src/core/MpscQueueTest.cpp
	# 0.5.0 W4: JACK MIDI out written at each message's frame, in time order.
	src/core/MidiJackOutScheduleTest.cpp
	# 0.5.0 engine wiring E27: stem separation resamples instead of refusing.
	src/core/SampleBufferResampleTest.cpp
	# Loading an envelope must clear the previous custom LFO waveform when no file is saved.
	src/core/EnvelopeAndLfoParametersTest.cpp
	# 0.5.0 L13 WF-126: the Mackie Control protocol and a surface driving real tracks.
	src/core/McuSurfaceTest.cpp
	src/core/McuSurfaceFeedbackTest.cpp
	# 0.5.0 L04 ED-048: markers - commands, undo, jump, and the project file.
	src/core/ProjectMarkersTest.cpp
	# 0.5.0 L04 ED-011/012: the time range and the edits over it.
	src/core/RangeEditsTest.cpp
	# 0.5.0 L04 ED-042: a sample clip's gain envelope - the curve, the file, the commands.
	src/core/ClipGainEnvelopeTest.cpp
	# 0.5.0 L07 ED-130: a MIDI clip's controller lanes as the file carries them.
	src/core/MidiClipControllersLoadTest.cpp
	# cluster new-p14-175: the beat clip's Add/Clone/Remove steps slots are one undo step each.
	src/core/MidiClipStepUndoTest.cpp
	# Q050-291.1: a CC lane converted to a device parameter's automation and back.
	src/core/ControllerConversionTest.cpp
	# 0.5.0 L04 ED-038: a clip's non-destructive transpose - command, file, played pitch.
	src/core/ClipTransposeTest.cpp
	# 0.5.0 L04 ED-020/043/044: ripple, overlap and edge snapping.
	src/core/ArrangementModesTest.cpp
	# 0.5.0 L06: automation lanes, trim, shapes, transform, thinning, curves, last touched.
	src/core/AutomationLanesTest.cpp
	# ED-184: the curve a drawn shape writes on the segments it generates (the shapes suite above is
	# at the file-length ratchet, so this companion file holds the draw's own curve cases).
	src/core/AutomationShapeCurveTest.cpp
	# 0.5.0 L06 (Q050-022): automation lanes as track children - ownership, folding, delete-with-owner.
	src/core/AutomationLaneChildrenTest.cpp
	# cluster 980: the inverse track.remove reports is a command that restores the track.
	src/core/TrackRemoveInverseTest.cpp
	# 0.5.0 L04 (Q050-283.1): the neutral track - track.add, move, undo, save/load, clone, no clips.
	src/core/HybridTrackRoundTripTest.cpp
	# 0.5.0 L04 (Q050-283.2): track.set_role - a neutral row given an instrument and back, kept role, save/load.
	src/core/HybridTrackInstrumentRoleTest.cpp
	# ED-201: automation.write_to_end holds a value from a tick to the song's end.
	src/core/AutomationWriteToEndTest.cpp
	# ED-187: thinning keeps custom-segment endpoints and preserves the evaluated curve.
	src/core/AutomationThinTest.cpp
	# 0.5.0 L07: the note editor's commands - scale, ratchet, add_many, list, find and change, swing, key names.
	src/core/NoteEditingCommandsTest.cpp
	# Luna cluster 5429: a <key-names> <key> element without a numeric key attribute is skipped, not key 0.
	src/core/TrackKeyNamesLoadTest.cpp
	# Luna cluster new-p14-351: a pattern-store track's chosen icon is saved with the project, a ghost track's is not.
	src/core/TrackLooksPatternStoreTest.cpp
	# 0.5.0 L07: note.edit's range validation - a note may not end past MaxSongLength.
	src/core/NoteEditRangeTest.cpp
	# Malformed and overflowing note keys must survive the extended note-range upgrade unchanged.
	src/core/UpgradeExtendedNoteRangeTest.cpp
	# 0.5.0 L07: what the note-shape verbs refuse - a past-the-limit note, a malformed filter field, an unholdable amount.
	src/core/NoteShapeValidationTest.cpp
	# Luna cluster new-p14-41: a note edit that changes NOTHING takes no undo step - note.scale,
	# note.transform_where and note.slide_set, with the real change as the negative control.
	src/core/NoteNoOpEditUndoStepTest.cpp
	# 0.5.0 L07 ED-145/113: a track's MIDI input transform - rules, commands, file, live input.
	src/core/MidiInputTransformTest.cpp
	# 0.5.0 L07 ED-137: quantise audio - transients become warp markers on the grid.
	src/core/WarpQuantizeTest.cpp
	# 0.5.0 L07 ED-122/078: a note's pitch curve; one note edit over several clips.
	src/core/NoteCurvesAcrossTest.cpp
	# 0.5.0 L07 (W3): the note tools - invert, arpeggiate, flam, keyed transpose, repeat, generate, move, split, detect, follow chords.
	src/core/NoteToolsTest.cpp
	# clusters new-p15-17 / new-p17-15: degenerate note-tool input the happy path never reaches - a nonpositive-length chord, a NaN flam ratio.
	src/core/NoteToolsValidationTest.cpp
	# cluster new-p12-28: a note.repeat / note.flam / note.arpeggiate copy keeps no original timing of its source.
	src/core/NoteToolsTimingTest.cpp
	# 0.5.0 L07 (W3): repeats, recurrence, articulations, chase, swing, the MIDI offset, lyrics and groups.
	src/core/NotePlaybackTest.cpp
	# cluster new-p11-38-port: the reversibility record the note commands leave behind.
	src/core/NoteCommandTransactionsTest.cpp
	# cluster new-p14-63: the transaction record the video.*, chain.receive, clip.pre_fade and
	# automation.latency_compensation mutations leave behind.
	src/core/ReversibleMutationTransactionsTest.cpp
	# 0.5.0 Q050-040 (L07): a note under the playhead starts when its track or clip is unmuted.
	src/core/UnmuteChaseTest.cpp
	# cluster new-p16-235: an enabled loop whose begin equals its end renders no range and must
	# not trap the play head on its first tick; a real loop must still wrap and count the wrap.
	src/core/SongEmptyLoopRangeTest.cpp
	# 0.5.0 L07 (Q050-015): what each articulation sends before its note, and the map's edits moving the notes with them.
	src/core/ArticulationPlaybackTest.cpp
	# Q050-074.1: each instrument track's synthesis load by track id, and a late period at its song position.
	src/core/TrackSynthesisLoadTest.cpp
	# Q050-074.2: mixer.cpu_load's audio_device - unavailable without a device, the ALSA null PCM's granted
	# timing and underruns, a private jackd's rate/period/latency and xruns apart from late periods.
	src/core/AudioDeviceDiagnosticsTest.cpp
	# gui-1203: the memory-lock policy (mlockall / per-buffer mlock) against a fake operating system.
	src/core/RealtimeMemoryTest.cpp
	# 0.5.0 L08 (W3): pan law, swap, sends switched off, returns, find, gang, order, group colours.
	src/core/MixerToolsTest.cpp
	# 0.5.0 L09 (Q050-252.1): the External MIDI device - port, channel, bank, program and presets; what reaches the output; save/open; undo.
	src/core/ExternalMidiDeviceTest.cpp
	# 0.5.0 L08 (Q050-231.1): mixer.masking_report - deterministic clashes and cut proposals over fixed tones, read only.
	src/core/MixerMaskingReportTest.cpp
	# cluster new-p22-34: a crossfader position that is not a number is refused, not stored (std::clamp passes NaN through).
	src/core/MixerCrossfaderPositionTest.cpp
	# cluster new-p12-59: finite trims and dim values cannot overflow the published gain.
	src/core/ControlRoomTest.cpp
	# cluster new-p14-29 (BUG 14): order_by_tracks refuses an index that names no channel, observed before the read.
	src/core/MixerOrderByTracksTest.cpp
	# cluster new-p14-27 (BUG 12): an extreme but finite volume_db never reaches a fader as an infinity, so a zero fader is no NaN.
	src/core/MixerAdjustGainTest.cpp
	# 0.5.0 L02 (W3): capture a scene, playlists, setlists, marker actions, release and jump.
	src/core/SessionPerformTest.cpp
	# 0.5.0 L02 (WF-064): sub-scenes - their commands, their launch and the <z:subscenes> section.
	src/core/SessionSubSceneTest.cpp
	# 0.5.0 L03 (W3): comp edges and groups, metronome options, punch here, remaining record time.
	src/core/RecordToolsTest.cpp
	# Coverage lane (M0, 2026-10-08): the Receiver and InsertRecorder devices processed through a real EffectChain.
	src/core/ReceiverEffectTest.cpp
	src/core/ProjectSectionTest.cpp
	src/core/PluginHostMetadataTest.cpp
	# The record tool commands on an instance with NO audio engine: typed refusals, no null deref.
	src/core/RecordToolsNoEngineTest.cpp
	# Cluster new-p9-78: the config-only audio/midi device commands answer with NO engine (the engine-bound
	# sibling still refuses), so the registry gate no longer blocks the next-start configuration.
	src/core/SettingsNoEngineTest.cpp
	# Cluster stress-1 (2026-10-27): a default SampleBuffer and the metronome samples with no engine and no data dir.
	src/core/SampleBufferNoEngineTest.cpp
	# Cluster new-p15-181: the engine's render-path disposal of a heap-backed sample play handle.
	src/core/SamplePlayHandleRetireTest.cpp
	# Cluster new-p16-342: a non-finite frame scale never reaches llround in the comp-slip spans.
	src/core/CompSlipNonFiniteScaleTest.cpp
	# Cluster new-p10-343: toBase64() byte count past INT_MAX.
	src/core/SampleBufferBase64Test.cpp
	# 0.5.0 L04 (W3): the clip list, sections, remove silence, tab to transient, note rotation.
	src/core/ArrangeToolsTest.cpp
	# 0.5.0 L05/L06 (W3): crop, unique copies, fade curves, asymmetric crossfades, automation switches, trim, moving a point.
	src/core/AudioAutomationToolsTest.cpp
	# 0.5.0 L05 (W3): the YIN pitch tracker, audio to MIDI, the spectrogram, a folder moved as one.
	src/core/AudioAnalysisTest.cpp
	# Waveform marker drags in the AudioFileProcessor view, including the
	# signed frame-offset path used by leftward mouse movement.
	src/core/AudioFileProcessorWaveViewTest.cpp
	# Cluster new-p12-315: the playhead leaves the render thread - playback must
	# not emit isPlaying synchronously, and the GUI poll delivers the coalesced value.
	src/core/AudioFileProcessorPlayheadTest.cpp
	# 0.5.0 Q050-103: the sampler's attack/release envelope and its voice-reuse policy, rendered through the real module.
	src/core/SamplerEnvelopeTest.cpp
	src/core/SamplerVoiceReuseTest.cpp
	# Cluster new-p9-367: a preset preview must not keep a note the engine has released to the manager's pool.
	src/core/PresetPreviewNoteLifetimeTest.cpp
	# 0.5.0 Q050-484: the SFZ instrument (sfizz) - layers, round robins, key switches, state, the command and window routes.
	src/plugins/SfzPlayerTest.cpp
	src/plugins/SfzPlayerRealtimeTest.cpp
	# 0.5.0 Q050-059.1: the modular instrument - its starter graph sounds, its state round-trips, its window and render path.
	src/plugins/ModularSynthTest.cpp
	src/gui/ModularSynthViewTest.cpp
	# cluster new-p21-208: sfizz's shutdown leak diagnostic reports the actual residual instance count.
	src/plugins/SfizzLeakDetectorTest.cpp
	src/plugins/SfzFilePoolTest.cpp
	# Cluster new-p21-142: sfizz's effect bus view must reject the index equal to its effect count (links sfzplayer_sfizz).
	src/plugins/SfzEffectBusViewTest.cpp
	src/plugins/SfzDistoBuffersTest.cpp
	# 0.5.0 W3 L13 / L14: the light palette, theme editing, density and the other interface commands.
	src/gui/SamplerTakeGuiTest.cpp
	# Q050-263: per-slice SlicerT controls: the view's panel, plugin.slice_get / plugin.slice_set, a rendered slice sequence.
	src/gui/SlicerTSliceControlsTest.cpp
	# cluster new-p9-431: replacing the SlicerT sample through its own editor (both drop payloads, the
	# file-open dialog) while a note sounds, and the per-slice controls of a held slice note.
	src/gui/SlicerTSampleSwapGuiTest.cpp
	src/gui/WorkspaceAccessTest.cpp
	# Qt reads the startup scale before QApplication; the selected config must win over its fallback file.
	src/core/AppearanceStartupTest.cpp
	# cluster 5054: at a 2x display the hard-coded widget sizes must stay in logical pixels.
	src/gui/DpiHelperTest.cpp
	# Q050-502: the Qt platform a Wayland desktop runs on (XWayland unless the user chose), and the editor refusal it leaves.
	src/core/PluginWindowPlatformTest.cpp
	# Cluster 502: a --control-socket start with no display goes core-only instead of constructing the GUI.
	src/core/UnattendedRunTest.cpp
	src/core/CustomAccessTest.cpp
	# 0.5.0 L12 (W3): mixer snapshots, project settings and metadata, the document type, edit locks.
	src/core/ProjectStateTest.cpp
	# 0.5.0 L12 (Q050-317.1): a mastering document's release sequence - songs, order, processing,
	# gaps and fades through mastering.song_*, and the save/reopen round trip.
	src/core/MasteringSequenceTest.cpp
	# 0.5.0 L11 (W3): a clip into the library, the index and similar sounds, thumbnails, the matched preview, history.
	src/core/LibraryBrowserTest.cpp
	# Cluster new-p17-273: a same-size, restored-mtime replacement must not serve the old thumbnail.
	src/core/BrowserThumbnailReplacementTest.cpp
	# Cluster 102: browser.preview decodes only its 30-second window, not the whole file first.
	src/core/BrowserPreviewWindowTest.cpp
	# Q050-183.1: audio.device_list's running-backend fields; audio.test_tone reaches the master output, stops, and leaves the project alone.
	src/core/AudioTestToneTest.cpp
	# 0.5.0 Q050-048: browser feature analysis decodes only its window (WAV/FLAC/OGG), duration from the header.
	src/core/BrowserFeaturesWindowTest.cpp
	src/core/LadspaManagerTest.cpp
	# 0.5.0 L12 (W3): the render queue, batch conversion, the task list, flattening, tracks copied between projects.
	src/core/ProjectToolsTest.cpp
	# 0.5.0 L09 (Q050-027): imported and pasted tracks keep their mixer channel and its hardware routing.
	src/core/ImportTrackIoTest.cpp
	# 0.5.0 F3: frame cuts, zero-crossing snap, spacers, the reference project, per-type documents
	src/core/ArrangingCatchUpTest.cpp
	# The spacer, reference-project and project-switch halves of ArrangingCatchUpTest, split out to keep
	# both files under the file-length ratchet.
	src/core/ArrangingSpacerReferenceTest.cpp
	# 0.5.0 L10 (W3): rack splits, parameter search and aliases, randomise and blend, folding, device options.
	src/core/DeviceToolsTest.cpp
	# The post-fader, delta, clip-print, replace and folding halves of DeviceToolsTest, split out to keep
	# both files under the file-length ratchet.
	src/core/DeviceToolsChainTest.cpp
	# 0.5.0 L10 (W3): the de-esser, transient shaper, vocoder and console devices.
	src/core/DeviceDspTest.cpp
	# Q050-088: the strip's Console section (mixer.console_strip) and the Console's glue compressor.
	src/core/ConsoleStripTest.cpp
	# Q050-108: each strip's own meter mode - VU (300 ms), LUFS and true peak per channel.
	src/core/StripMeterModeTest.cpp
	# Q050-339: the manual delay of audio tracks, instrument tracks and mixer channels (pdc.set_offset).
	src/core/TrackOffsetTest.cpp
	# Q050-340: every capture channel's level and the armed tracks' inputs (meter.inputs).
	src/core/InputChannelMeterTest.cpp
	# new-p16-306: the shared biquad section ignores a channel outside its state instead of writing past it.
	src/core/BiquadSectionTest.cpp
	# DrumSynth rejects envelope tokens longer than its fixed parser capacity.
	src/core/DrumSynthTest.cpp
	# Q050-030: selecting a Neural Amp model never waits behind a load (the effect is compiled in with a test seam).
	src/plugins/NeuralAmpModelLoadTest.cpp
	# catch-up W3: atomic snapshots for device options, the compressor key filter, LV2 latency; reduction meters on bypass.
	src/core/RealtimeSnapshotTest.cpp
	# catch-up W1: undo honesty - redo failures, list copies, the macro pair, arm many, no journal step refused.
	src/core/UndoHonestyTest.cpp
	# new-p14-80: undoing plugin.load / plugin.replace puts the chain's own on/off switch back. Its own file:
	# UndoHonestyTest.cpp is at the file-length ratchet.
	src/core/EffectLoadSwitchUndoTest.cpp
	# The state and preset redo, key-name and inverse-sweep halves of UndoHonestyTest, split out to keep
	# both files under the file-length ratchet.
	src/core/UndoHonestyStateTest.cpp
	# Luna patrol: device undo follows chains and effects rebuilt by track removal's undo.
	src/core/DeviceMovesUndoTest.cpp
	# 0.5.0 L10 (W3): formula modulators and modulators restarted by a track's notes.
	src/core/ModulatorToolsTest.cpp
	# 0.5.0 W3 engine: latency-compensated automation, post-fader inserts, receives, pre-fades.
	src/core/W3EngineTest.cpp
	# cluster new-p17-228: a clip that arrives - created with its target, or cloned - is read compensated
	# from its first block instead of from the next latency poll. A separate target because W3EngineTest.cpp
	# sits at the file-length ratchet's 500-code-line limit.
	src/core/AutomationLatencyRefreshTest.cpp
	# 0.5.0 ED-029 / ED-028: an audio clip's content looped and rotated inside the clip, on rendered PCM.
	src/core/AudioClipLoopTest.cpp
	# 0.5.0 L05: fade shapes and handles, automatic and range fades, splits, slices, beat mapping.
	src/core/AudioEditingTest.cpp
	# 0.5.0 W2 gaps (audit-rows-1): clip.join, ripple on move and insert, controller.map / unmap.
	src/core/ClipJoinRippleTest.cpp
	# Feature row 50 (0.3.0): the Lua API's DAW-control half - the mixer channel
	# and effect-chain bindings. Drives a REAL mixer channel and the chain the
	# control surface addresses from Lua, reads the engine back (not the script's
	# own buffer), and checks the version surface zene.apiSurface() reports.
	src/core/ScriptDawBindingTest.cpp
	# Round 6 of the script-binding rework: the removal and undo cases, split out of
	# ScriptDawBindingTest so that file stays under the file-length gate.
	src/core/ScriptDawRemovalUndoTest.cpp
	# review-51e7da51f: deterministic recorded-device registration handoff checks.
	src/core/ScriptDawModelRegistrationTest.cpp
	# cluster new-p14-285: a FULL script command queue must refuse a DAW edit and
	# say so, instead of dropping the edit while the script's mutator returns
	# normally. The queue is filled through the same public enqueue() a script
	# uses; the refusal is read from the script's own console.
	src/core/ScriptDawQueueFullTest.cpp
	# cluster new-p14-285 (round 2): a model edit travels as TWO queue commands
	# (its undo checkpoint and its write), so the pair must reserve its room as
	# a whole: a queue with one slot left must refuse the change whole, not
	# take the checkpoint and strand an empty undo step.
	src/core/ScriptDawPairReservationTest.cpp
	# cluster new-p14-284: a Lua model write is ONE undo step - the checkpoint is
	# taken where the write is applied, not queued by the setter - so the extra
	# checkpoint the finding asks for would push a second, empty step per write.
	src/core/ScriptDawModelUndoStepTest.cpp
	src/core/ScriptEngineTest.cpp
	# Q050-051: the sandboxed Lua `require` - traversal, absolute and Windows paths,
	# symlink and junction escapes, cycles, bounds, and the sandbox staying closed in modules.
	src/core/ScriptImportTest.cpp
	# board card #708: the schedule clock's PURE half - the boundary grid, the
	# registry's typed refusals and the livecode.* A16 rows, no audio device.
	src/core/ScriptClockTest.cpp
	# cluster new-p14-288: one livecode poll's hook work is bounded and fair - a poll stops at its
	# instruction budget, the fires it cannot afford stay owed, and a heavy schedule cannot starve the ones after it.
	src/core/ScriptClockPollBudgetTest.cpp
	# CODE-6: the Lua MEMORY budget beside the instruction budget. The same
	# script completes under the shipping cap and is refused, typed, under one
	# it cannot fit in - the pair is the proof, because a refusal on its own is
	# also what a broken sandbox looks like. Also asserts the surface verb
	# (script.set_memory_budget) and the measurements script.run reports.
	src/core/ScriptMemoryBudgetTest.cpp
	src/core/ScriptStabilisationTest.cpp
	# cluster new-p15-186: a bad element in a QStringList argument used to strand
	# the partially built list (its buffers sit outside Lua's memory budget).
	src/core/ScriptLuaQtTypesTest.cpp
	src/core/SlideNotesTest.cpp
	# The Standard MIDI File conductor track (feature row 33: tempo-map export /
	# SMF cross-DAW interchange): the four interchange.* ids, their schemas and
	# their typed refusals, and the round trip that reads the FILE back and
	# compares the MAP - a tempo-and-metre map exported, the session's map
	# cleared, the file imported, and the map read off the wire again - with the
	# file's own bytes checked against the format independently of the reader.
	# The two halves are separate executables so each file stays inside the
	# new-file cap; the fixtures both use are in SmfInterchangeTestSupport.h.
	src/core/SmfInterchangeTest.cpp
	src/core/SmfInterchangeRoundTripTest.cpp
	# Q050-020: the MIDI export's conductor track, track identity and 480-ppq timing, parsed back.
	src/core/MidiExportTest.cpp
	# Cluster new-p15-124: a time-signature denominator that is not a power of two has no
	# exponent in an SMF, so the writer refuses it and the export refuses a session that would
	# have to state another metre. Its own executable: the writer cases check exact bytes and
	# the export cases drive project.export_midi, and MidiExportTest.cpp is at the file cap.
	src/core/MidiExportTimeSignatureTest.cpp
	# Cluster new-p9-274: long MIDI delta times and positions are refused by the export writer,
	# not written as five-byte VLQs or wrapped through a 32-bit tick scale. Its own executable:
	# MidiExportTest.cpp is at the file cap.
	src/core/MidiExportRangeTest.cpp
	# DAWproject import / export (feature row 37): the round trip that compares
	# the MODEL - tracks, clips, notes, mixer channels, tempo map - rather than
	# the file or its hash. A separate executable so the file stays inside the
	# new-file cap; it builds a real Engine and drives the dawproject.* commands.
	src/core/DawProjectInterchangeRoundTripTest.cpp
	# 0.5.0 Q050-001: the DAWproject container reads DEFLATE (bounded) and lists every deviation
	# (corrupt, CRC-failing, unsupported, oversized entries; missing referenced files); builds a real
	# Engine and drives dawproject.import / dawproject.read on containers it assembles byte by byte.
	src/core/DawProjectDeflateImportTest.cpp
	# new-p16-52: a DAWproject mixer channel's submix role is restored on import (bus flag).
	src/core/DawProjectMixerRoleImportTest.cpp
	# 0.5.0 F4 (WF-038): AAF import through LibAAF; the fixture cases skip without the library
	src/core/AafImportTest.cpp
	# The AAF builder refuses placement arithmetic that overflows int64 (cluster new-p15-241)
	src/core/AafImportOverflowTest.cpp
	# cluster new-p10-479: the reader's rational conversion against a malformed (zero-denominator)
	# automation rational - LibAAF maps it to 0, so the model point is finite. A separate executable
	# so AafImportTest.cpp stays inside the new-file cap.
	src/core/AafImportRationalTest.cpp
	# 0.5.0 F5 (ED-054): the video track; the FFmpeg cases skip without the library
	src/core/VideoTrackTest.cpp
	# 0.5.0 L04 (Q050-180.1, Q050-139 folded in): several positioned video clips on the one video track - ids,
	# offsets and metadata across save/reopen, legacy one-<video> load, one undo step per edit, the window's frame
	# during playback with no stale frame, and video.render_frames over a range spanning both clips.
	src/core/VideoClipsTest.cpp
	# cluster new-p8-242-port: the FFmpeg stream's refused seek (the video track's decoder behind it)
	src/core/VideoFfmpegTest.cpp
	# cluster new-p16-258 (BUG 17): a frame's display width, stretched by its sample aspect ratio, cannot overflow
	src/core/VideoDecoderDisplayTest.cpp
	# 0.5.0 L12 (Q050-042): old-version patterns keep their note and pattern lengths after upgrade and save/reopen.
	src/core/LegacyPatternUpgradeTest.cpp
	src/core/VideoTestClipTest.cpp
	src/core/VideoTestClipPortabilityTest.cpp
	# cluster new-p9-66 (BUG 8): the default extraction WAV never names a file that is already there
	src/core/VideoAudioNameTest.cpp
	src/core/StableTrackIdsTest.cpp
	# ARCH-4 slice S3: the id-family registry (clip/lane/note/scene/warp over
	# the one counter) and the per-object revision pair - absent rev == 0, an
	# unrevised project saves byte-identically with no rev/writer anywhere,
	# and the duplicate-id repair rule applied to the clip family. Registered
	# here because plans/BRIEFS-2026-09-22-WAVE1.md LANE 6 pins its anchor to
	# the StableTrackIdsTest entry above (union-of-entries; siblings append
	# theirs after, never reorder this block).
	src/core/ProjectRevIdsTest.cpp
	# ARCH-4 slice S6 (SPEC-ARCH-4 1.9 Requirement 8): the append-only
	# <z:provenance> section - changes driven through the control registry,
	# SAVED, read back with a FRESH DataFile load ("the restart") with the seq
	# chain and both digests intact, a second save proven APPEND-only (the
	# first file's entries are a byte prefix of the second's), the additive
	# rule (no recorded change, no section) and the journal-shaped bound.
	# Registered where LANE 12 pins its anchor: immediately after the
	# ProjectRevIdsTest entry above (union-of-entries; siblings append theirs
	# after, never reorder this block).
	src/core/ProvenanceSectionTest.cpp
	# The <z:provenance> version (v="2" only with nested ids) and a file holding two provenance sections.
	src/core/ProvenanceVersionTest.cpp
	# Cluster new-p20-102: the loader's required-VALUE check - an entry the writer cannot
	# produce (empty `at`/`actor`/`instance`/`command`) is refused and preserved, never
	# claimed as recorded history.
	src/core/ProvenanceValueShapeTest.cpp
	src/core/StemExportTest.cpp
	# Clusters 3953/4875/1234: the render.stems verb through a stand-in export child - what a
	# failed export says, what it reports as written, and what it leaves on disk. Registered
	# beside the engine's own stem export above, so the two stem-export regressions sit
	# together; the ctest number it gets here is three digits, which is what the
	# automated proof check reads out of `ctest -N` (a two-digit number is printed with
	# a padded space and is invisible to it).
	src/core/ControlStemExportTest.cpp
	# The delay ring must rebuild its bounds and cursor when the sample rate changes.
	src/core/StereoDelay.cpp
	src/core/TelemetryTest.cpp
	# CODE-7: the telemetry transport's two structural properties - https only
	# (a plain-http endpoint is refused before the delivery seam is reached, so
	# nothing was handed over) and never blocking (a send to TEST-NET-1, which
	# never answers, returns at once; the pre-CODE-7 transport waited ten
	# seconds in a nested event loop there).
	src/core/TelemetryTransportTest.cpp
	src/core/TempoMapPersistenceTest.cpp
	src/core/TempoMapTest.cpp
	# Tap Tempo's sync button must leave the project tempo alone until a tap
	# interval has produced a BPM value.
	src/core/TapTempoTest.cpp
	src/core/TimelineTest.cpp
	src/core/TrackFolderTest.cpp
	src/core/TwoTrackRecordingHarness.cpp
	src/core/WarpMarkersTest.cpp
	# The 0.5.0 shell (docs/UI-SHELL.md): its region/view/refusal rules without a display,
	# then the rendered shell - editors moved between regions without being lost, the footer
	# following the layout, the layout surviving a restart, MDI-era geometry ignored safely,
	# and BUGS_FOUND 11.30's clamp guarantee (carried over from the retired Focus Desk tests).
	src/gui/ShellLayoutTest.cpp
	src/gui/ShellTest.cpp
	# GUI sweep 050/m0-train-24 (cluster gui-1030-*): what a click on a panel's Pop out button and the View > Float or Dock Panel action do
	src/gui/ShellFloatButtonTest.cpp
	# cluster gui-1129-session-a-accessibility-knob-keyboard review round 2: a panel dragged onto a second monitor
	# opens there (the pop-out fit selects the screen under the drop), while a bottom-region pop-out still fits the
	# shell's own screen. Two offscreen screens, written by the test's own main() before QApplication.
	# cluster new-p17-188: a tool window left on a monitor that is gone opens on the connected screen nearest where
	# it was, not the primary one - the real View > Project Notes entry, over the same two screens.
	src/gui/ShellSecondScreenTest.cpp
	# cluster gui-1202 (review ux05 B09): the Mixer popped out of the bottom region on the sweep's 1600x1000
	# display, through its own Pop out button - the window opens wholly on the display with the height its own
	# layout asks for at the width it gets, so its master strip's bottom stays above the edge. One offscreen
	# screen, written by the test's own main() before QApplication.
	src/gui/MixerPopOutFitTest.cpp
	# GUI sweep 050/m0-train-61 (cluster gui-1203-session-b-accessible-mode-large-targets): with accessible mode
	# on, the main window opened 1600x1055 on a 1600x1000 display because the shell's layout minimum was taller
	# than the screen and Qt grows a window to its minimum. The real application, accessible config, over a
	# 1366x768 offscreen screen written by the test's own main() before QApplication: the window asked for the
	# whole display is the whole display, never more.
	src/gui/MainWindowScreenFitTest.cpp
	# 0.5.0 wave 3 themes 8/22: region tabs, footer/header overflow, the Tools home, personal vs project layouts
	src/gui/ShellHomesTest.cpp
	# The design tokens: every declared text/surface pair AA, the generated stylesheet AA, the
	# velocity ramp ordered in lightness, every icon a path that paints at the screen's scale.
	src/gui/DesignTokensTest.cpp
	# 0.5.0 Q050-141: accessible mode is the touch-first layout (44 x 44 targets, 8 px apart), and a
	# finger's touch event selects an arranger clip and a note and operates Play and Stop.
	src/gui/TouchLayoutTest.cpp
	# The 0.5.0 note editor (docs/NOTE-EDITOR.md): its geometry, folding, snapping and lane table
	# without a display, then the editor's tools driven by mouse and keys - each gesture one
	# command and one undo step - and note.edit's whole-batch validation.
	src/gui/NoteGridTest.cpp
	src/gui/NoteEditorTest.cpp
	# 0.5.0 Q050-221.1: note.generate_melody - seeded, in the active (or a custom) scale, one undo step, and
	# Notes > Tools > Generate a Melody... running the same command through its form.
	src/gui/NoteMelodyTest.cpp
	# 0.5.0 Q050-294.2: the melodic step grid - clicks and fields, each one note.step_set and one undo step,
	# an agent's edit shown at once, and Notes > Tools > Open in Step Grid running window.step_grid.
	src/gui/StepGridPanelTest.cpp
	# 0.5.0 Q050-294.3: note.step_fill - seeded shape and random fills in the active scale, one undo step, refusals.
	src/gui/StepGridFillTest.cpp
	# 0.5.0 wave 3 theme 10/17: canvases by keyboard; the editable item list, the staged audit, announcements
	src/gui/CanvasKeyboardTest.cpp
	src/gui/ItemListPanelTest.cpp
	# 0.5.0 themes 10/17: the List button on every canvas with an item list, and View > Screen Reader
	# Announcements, in the real application
	src/gui/ItemListButtonsTest.cpp
	src/gui/RowTableViewTest.cpp
	# 0.5.0 wave 3 theme 11/15: lane scales and readouts; the Sample Editor's range fields
	src/gui/LaneReadoutTest.cpp
	src/gui/SampleEditorDialogTest.cpp
	# Q050-288: the Sample Editor's documented range operations, checked against its buttons, the
	# registered sample.edit_range values, the clip menu's whole-source bakes, and one undo step each.
	src/gui/SampleEditorDocsTest.cpp
	# gui-1202: Ctrl+Z typed in the Sample Editor's range fields reaches Edit > Undo, and the waveform
	# redraws the restored source.
	src/gui/SampleEditorUndoKeyTest.cpp
	# 0.5.0 ED-176: the crossfade editor, offered where clips overlap and driven through its fields.
	src/gui/CrossfadeEditorTest.cpp
	# LADSPA Ports renders sample-rate-dependent ranges and their displayed defaults.
	src/gui/LadspaPortDialogTest.cpp
	# LADSPA browser: the plug-in list's selection, including the cleared row (-1) and rows outside the key list.
	src/gui/LadspaDescriptionTest.cpp
	# 0.5.0 theme 1: the note editor follows FL Studio's piano roll.
	src/gui/NoteEditorFlTest.cpp
	# Q050-211: Step input mode - the toolbar button, a MIDI key and a computer key each entering one
	# note.step_input step on the editor's grid and length, one undo step each, and the stop paths.
	src/gui/NoteEditorStepInputTest.cpp
	# 0.5.0 lane 3: the shell selection, the Inspector and the Device panel's cards and
	# modulators over a real engine (the build's plugin modules).
	src/gui/DevicePanelTest.cpp
	# 0.5.0 plugin-hosting lane: the effect rack's own "Add effect" picks from the device picker.
	src/gui/EffectRackAddTest.cpp
	# 0.5.0 Q050-087: the device-chain patcher canvas - nodes, cables, add / connect / disconnect / reorder, Shift-click fan-out.
	src/gui/PatcherCanvasTest.cpp
	# Q050-443: the patcher canvas under one finger - touch drag connects, long press moves a node, cancel aborts.
	src/gui/PatcherTouchTest.cpp
	# 0.5.0 Q050-071: the in-process editor probe of the third-party plug-in compatibility matrix (skips unless ZENE_COMPAT_PROBE names a subject).
	src/gui/PluginCompatEditorProbe.cpp
	# BUG new-p9-242: LV2 help subwindows are destroyed with the view that owns them.
	src/gui/Lv2ViewBaseLifetimeTest.cpp
	# cluster new-p15-208: a tab widget's close outliving its SideBar toolbar must not dereference the freed button.
	src/gui/SideBarCloseLifetimeTest.cpp
	# 0.5.0 L11 / L12 (W3): the project menu's new entries, a track's lock, the gallery, the browser's remembered sources.
	src/gui/LibraryMenusTest.cpp
	# BUG new-p18-49: Project Tools > Document Type names each type as the interface names it
	# ("Mastering"), not by the identifier project.settings takes. Its own executable because
	# LibraryMenusTest is at the file-length ratchet.
	src/gui/DocumentTypeMenuLabelsTest.cpp
	# 0.5.0 L11 (Q050-316.1): the Search view's tempo range and key facets, driven as a
	# musician drives them - they narrow the walking and the whole-library lists to the
	# same files, and an unknown tempo never matches an active range. Its own executable
	# because LibraryMenusTest is at the file-length ratchet.
	src/gui/BrowserTempoKeyGuiTest.cpp
	# cluster new-p8-288 (round 2): the Search view shows the library index's own error - a
	# damaged browser-index.json is reported on the scan line beside Rescan Library, not
	# passed off as an index never built, and the same poll shows the index once the store
	# is readable again.
	src/gui/BrowserIndexErrorViewTest.cpp
	# 0.5.0 L12 (Q050-317.1): Project Tools > Mastering Release... - the release page is the
	# registered mastering.sequence_list, and its edits and an agent's are the same commands.
	src/gui/MasteringReleaseGuiTest.cpp
	# Q050-188.1: Project Tools > Mastering Report... reads last_run's own candidate rows, and Auto-Master's
	# genre and delivery_target are the published lists - the choices a person makes, shown back per candidate.
	src/gui/MasteringChoicesGuiTest.cpp
	# Q050-121: Project Media's usage/state columns, the Unused view, and the injected
	# confirmation proving Cancel keeps and Confirm removes only the selected unused file.
	src/gui/BrowserProjectMediaTest.cpp
	# cluster new-p12-334: the same list in a translated interface - Enter on a missing row and its row
	# menu's Load entry are refused by the wire kind "missing", not by the translated word, and the GUI
	# capture harness for that entry point (the Search view's own Project Media button, then Enter),
	# rendered by the product's window.screenshot command.
	src/gui/BrowserMissingMediaCaptureTest.cpp
	# cluster new-p8-289: the Search view's results sorted by clicking the Size and Modified header
	# sections - by exact byte/millisecond metadata, not the rounded display text - rendered by the
	# product's window.screenshot command.
	src/gui/BrowserResultSortCaptureTest.cpp
	# gui-1129: the Search view's rows in the Browser panel's own 280 px column (and at the
	# shell's 220 px floor) - every search control whole inside the view, the metadata toggle
	# on a row of its own, a click on it, and a wide view still one row.
	src/gui/BrowserSearchRowsTest.cpp
	# The shell window's own startup: a floating editor hides its whole frame, and an unattended
	# first run does not record the skipped setup as done.
	src/gui/MainWindowTest.cpp
	# The custom theme's hot reload survives the stylesheet being deleted and recreated.
	src/gui/LmmsStyleTest.cpp
	# UI precondition #1 (040/ui-precond): include/WcagContrast.h at the AA
	# boundary, and include/Accessibility.h on the shell surface the owner
	# manual-tests - the helper, then the footer switches, the chrome bands and
	# the panel frames as the sweep leaves them.
	src/gui/WcagContrastTest.cpp
	# The shipped themes' declared text/background pairs against AA (4.5:1), as a ratchet.
	src/gui/ThemeContrastTest.cpp
	src/gui/AccessibilityHelperTest.cpp
	# R8.5: every surface built on its own, walked - no unnamed focusable widget (a ratchet).
	src/gui/AccessibilityWalkTest.cpp
	# gui-1129 B17: the header's New / Open buttons, clicked on an untouched new project, open no unsaved-work question.
	src/gui/NewProjectPromptTest.cpp
	# R8.5: a knob takes Tab focus, answers the arrow/page/Home/End keys and is named.
	src/gui/KnobKeyboardTest.cpp
	# LFO info text's backing rectangle follows the font rendered by the graph.
	src/gui/LfoGraphTest.cpp
	# cluster new-p10-191: a legacy LED checkbox keeps room for its caption when the theme's led_off is
	# shorter than the caption font (the theme directory is the user's, SetupDialog's "Theme directory").
	src/gui/LedCheckBoxLegacyCaptionTest.cpp
	# Every control's context menu sets its automation mode (automation.mode_set).
	src/gui/AutomationModeMenuTest.cpp
	# ED-194: the automation editor's keys and item list move points through automation.move_point.
	src/gui/AutomationEditorEditingTest.cpp
	# The arranger disconnect path waits until render has finished traversing automation targets.
	src/gui/AutomationClipDisconnectTest.cpp
	# Cluster new-p14-409: a parameter dropped onto an automation lane is one undo step.
	src/gui/AutomationDropUndoTest.cpp
	# BUGS_FOUND 11.12: a removed VCA group's strip never paints its freed fader model.
	src/gui/VcaStripLifetimeTest.cpp
	# cluster 5210: deleting a pattern track removes exactly its own pattern views from the Pattern Editor.
	src/gui/PatternTrackViewTeardownTest.cpp
# m0 blocker (trackview-uaf): a track or clip removed before its queued view is built gets no view.
	src/gui/TrackViewDeferredLifetimeTest.cpp
	# m0 blocker (trackview-uaf follow-up): a rack's queued removal of a view that is already gone does nothing.
	src/gui/RackDeferredLifetimeTest.cpp
	# Q050-367: a device's own editor is closed and detached before the device is removed or its chain cleared.
	src/gui/EffectEditorTeardownTest.cpp
	# BUGS_FOUND 10: removing a linked control frees its detached layout item.
	src/gui/LinkedModelGroupViewLifetimeTest.cpp
	# cluster new-p9-13: choosing an entry that rebuilds (deletes) the combo box's panel leaves showMenu()
	# nothing to touch once the menu returns.
	src/gui/ComboBoxMenuLifetimeTest.cpp
	# cluster new-p9-13's GUI capture harness: the real shell, a stage whose panel rebuilds from the value the
	# combo box's own arrow-menu writes, rendered by the product's window.screenshot command.
	src/gui/ComboBoxMenuCaptureTest.cpp
	# cluster new-p17-75's GUI capture harness: a pixel-only wheel steps a real LCD spin box in the shell.
	src/gui/LcdPixelWheelCaptureTest.cpp
	# 0.5.0 theme 6: sends on faders - the banner names the return, every fader labelled, "No send" faders dimmed in place.
	src/gui/MixerSendsOnFadersTest.cpp
	# 0.5.0 theme 16: mixer views, densities, type badges, routing by name, mode bar, sparse routing matrix.
	src/gui/MixerModesTest.cpp
	# 0.5.0 L08 metering: ballistics (MX-128), the Selected filter (MX-005), live input meters (MX-134), the phase view (MX-137).
	src/gui/MixerMeteringTest.cpp
	# MixerStripFeaturesTest: the strip's Console section, its meter mode, the delay entries and the input meters (Q050-088/108/339/340).
	src/gui/MixerStripFeaturesTest.cpp
	# gui-1203 session-c-mixer-input-meters, V01: the Input Meters window's captions are painted inside the room
	# their column leaves them (the finding: a lone armed track's "Sample - In 3" was cut to "ampl." with most of
	# the row empty). Its own binary: MixerStripFeaturesTest is at the file-length ratchet.
	src/gui/InputChannelMetersTest.cpp
	# Q050-227.1: the mixer's dockable regions and separator drags, and the layout a project saves of them.
	src/gui/MixerZonesTest.cpp
	# Q050-227.2: pinned mixer strips: pin, unpin, scroll, resize, save and restore.
	src/gui/MixerPinnedStripsTest.cpp
	# The selected mixer channel follows its identity through a removal, a removal of itself, and a reorder.
	src/gui/MixerSelectionIdentityTest.cpp
	# Q050-089.1: a hardware insert's effective latency (measured, then typed) in pdc.report and the strip tooltip.
	src/gui/MixerInsertLatencyTest.cpp
	# Q050-089.2: the Hardware I/O menu renders the project through the insert in real time (render.realtime).
	src/gui/RealtimeExportMenuTest.cpp
	# 0.5.0 themes 2/9: ruler lanes, anchored zoom, the drag preview, locked clips.
	src/gui/ArrangerTimelineTest.cpp
	# gui-1106-menu-navigate-zoom-in: a step zoom at the end of the zoom range is refused (Navigate > Zoom In says so).
	src/gui/ArrangerZoomBoundTest.cpp
	# 0.5.0 L03: the punch ruler band (Q050-147) and the take-lane rows/waveforms (Q050-123).
	src/gui/ArrangerTakePunchTest.cpp
	# 0.5.0 L04 (Q050-031): files dragged out of a plug-in editor become clips where they are dropped.
	src/gui/ArrangerFileDropTest.cpp
	# cluster new-p14-175: a Pattern Editor Add/Clone/Remove steps click is one undo step across its tracks.
	src/gui/PatternEditorStepUndoTest.cpp
	# 0.5.0 L05 (Q050-093): a dropped loop follows the project tempo and key, or keeps its own (Edit menu, Alt).
	src/gui/LoopDropWarpTest.cpp
	# 4218c1e30 rework: the arranger's trim of a linked MIDI clip keeps the notes of the clip and its peers.
	src/gui/MidiClipLinkedEditTest.cpp
	# cluster new-p14-174: the arranger Transpose of a linked clip is one undo step over the
	# whole group; split from MidiClipLinkedEditTest, which Gate 7 keeps at its length limit.
	src/gui/MidiClipLinkedTransposeTest.cpp
	# new-p14-176: the beat step menu names and edits the step under the cursor on a clip with millions of steps.
	src/gui/MidiClipStepMenuTest.cpp
	# catch-up W1: an XY pad drag is one undo step.
	src/gui/XyPadPairTest.cpp
	# cluster new-p9-544: the pad keeps its own keys (arrows, Home / End, Ctrl+Shift+L) at an axis end, where clamping
	# means they move nothing, instead of leaving them to a window shortcut bound to them.
	src/gui/XyPadWindowShortcutTest.cpp
	# M3: folders from the interface - make one, move a track in, collapse, pin, take it out.
	src/gui/TrackFolderMenuTest.cpp
	# Q050-212: a new track's destination and its own named mixer channel, from the commands and the interface.
	src/gui/TrackAddRoutingTest.cpp
	src/gui/TrackRouteDropTest.cpp
	# Q050-066 stage 1: the folder's Drum Rack Pads... panel adds and edits pads through track.drum_rack_*.
	src/gui/DrumRackPanelTest.cpp
	# 0.5.0 ED-035: a folder's row draws its children's clips as summary clips, each moved, copied or deleted as one.
	src/gui/FolderSummaryLaneTest.cpp
	# 0.5.0 L06 (Q050-022): a lane is drawn as a collapsible child under its owner in the arranger.
	src/gui/AutomationLaneChildGuiTest.cpp
	# gui-1202 (UX B18): an undone removal draws the restored rows back at their own place, not at the end.
	src/gui/AutomationLaneUndoOrderGuiTest.cpp
	# 0.5.0 L04 (Q050-283.1): the Song Editor's Add neutral track button makes a drawn neutral row.
	src/gui/HybridTrackGuiTest.cpp
	# 0.5.0 L04 (Q050-283.2): the row's Actions menu assigns an instrument, makes it neutral and restores it.
	src/gui/HybridTrackRoleGuiTest.cpp
	# 0.5.0 theme 22: the main window opens where, and as large as, it was left (ui/main.geometry).
	src/gui/MainWindowGeometryTest.cpp
	# BUG new-p11-96: clicking the envelope graph turns a negative amount off.
	src/gui/EnvelopeGraphTest.cpp
	# Edit > Undo History: lists the record, undoes and redoes through the registry.
	src/gui/UndoHistoryPanelTest.cpp
	# The export dialog's dither and resampling choices, through export.set_*.
	src/gui/ExportQualityControlsTest.cpp
	# 0.5.0 F7: the export dialog's Channels row (stereo / surround)
	src/gui/ExportChannelsTest.cpp
	# gui-1129: a finished render's loudness report must not grow the export dialog past the screen.
	src/gui/ExportProjectDialogReportTest.cpp
	# The follow-action chain's rows: what the dialog writes for a loaded chance and for an edited one.
	src/gui/FollowActionEditorTest.cpp
	# M0 coverage: the Gate, Modulation and Receiver effects' control dialogs, built over the real modules.
	src/gui/PluginControlDialogsTest.cpp
	# Q050-214: a hosted VST3 or CLAP editor gesture is one history step, through Edit > Undo and control.undo alike.
	src/gui/PluginGestureUndoTest.cpp
	# Q050-486: the Wave Shaper editor's Graph shows a loaded curve, keeps it on a damaged one, and saves a drawn edit.
	src/gui/GraphWaveformEditorGuiTest.cpp
	# cluster new-p23-104: the BitInvader view's Sample length knob resizes its graph; a shrink and regrow keeps the kept samples and zeroes the tail.
	src/gui/BitInvaderViewLengthTest.cpp
	# M0 coverage: the mixer's windows (routing matrix, large meters, EQ compare), hardware / surround menus, the surround panner.
	src/gui/MixerWindowsTest.cpp
	# cluster new-p8-162: the open routing matrix re-reads sends and channels changed elsewhere (split out of MixerWindowsTest.cpp, at its file-length ratchet).
	src/gui/MixerRoutingMatrixRefreshTest.cpp
	# Q050-124: the bus strip's Freeze bus / Unfreeze bus entry, driven through the strip's own context menu.
	src/gui/MixerBusFreezeMenuTest.cpp
	# cluster new-p14-194: the strip's Color actions (Reset / Pick random) are one undo step each.
	src/gui/MixerChannelColorUndoTest.cpp
	# Q050-231.1: Mixer View > Masking Report... - tick, prioritise, Report; the clash and its cut, nothing written.
	src/gui/MixerMaskingReportWindowTest.cpp
	# Regressions for stale panner fields, route refresh, and ignored non-left clicks.
	src/gui/SurroundPannerTest.cpp
	# M0 coverage: a device's menu (insert, replace, copy, A/B, parameters), the channel picker and the picker organiser.
	src/gui/EffectDeviceMenuTest.cpp
	# cluster new-p17-55: the device menu's toggle entries act on the state at click time, not the state captured at build.
	src/gui/EffectDeviceMenuToggleTest.cpp
	src/gui/EffectPickerOrganiserTest.cpp
	# gui-1201: the channel picker's empty state - the Mixer bar's Pick... on a project that has only the master.
	src/gui/ChannelPickDialogTest.cpp
	# M0 coverage: the plug-in editor window, its host header and the Show plugin editor button.
	src/gui/PluginNativeEditorTest.cpp
	# Q050-491: Audio Unit hosting through the product - every build checks the format is offered only where it is
	# hosted and that a component that cannot instantiate is refused, typed; the macos jobs run the rest against
	# Apple's built-in AUBandpass, AUDistortion and DLSMusicDevice.
	src/gui/AuHostingTest.cpp
	# Q050-481.1: VST2 instruments through Carla - plugin.list/plugin.load, the device card's Replace
	# Instrument, parameters, automation, presets, the plug-in's own editor and project state, against
	# the in-tree VST2 fixture, native and through Carla's Wine bridge (needs a real Carla runtime).
	src/gui/CarlaVst2HostingTest.cpp
	# Q050-481.2: VST2 effects through Carla - plugin.list/plugin.load, the Device panel's Add device, parameters,
	# automation, presets, device and project state and the plug-in's own editor, against the in-tree VST2 test
	# effect, native and through Carla's Wine bridge (needs a real Carla runtime).
	src/gui/CarlaVst2EffectHostingTest.cpp
	src/gui/LegacyVst2ProjectTest.cpp
	# Q050-481.2 review r1: an export through a stalling VST2 effect never waits inside a render period, and keeps
	# the effect's output (the exporter waits between periods).
	src/gui/CarlaVst2EffectExportTest.cpp
	# M0 coverage: the reference project's window and its track / clip / device copies.
	src/gui/ReferenceProjectPanelTest.cpp
	# Q050-501: the update check against a loopback feed (only the commands' absence with -DZENE_UPDATE_CHECK=OFF).
	src/core/UpdateCheckTest.cpp
	# M0 coverage: the telemetry consent window, File > Import AAF..., track header icons and the level meter.
	src/gui/TelemetryConsentDialogTest.cpp
	src/gui/AafImportMenuTest.cpp
	src/gui/TrackIconsLevelBarTest.cpp
	# Q050-442: the track movement handle is drawn from the palette, meets 3:1 in the standard and
	# high-contrast palettes, and a changed foreground role reaches it on the next start.
	src/gui/TrackGripContrastTest.cpp
	# M0 coverage: the arranger's clip keys and the navigator strip.
	src/gui/ArrangerKeysNavigatorTest.cpp
	# cluster gui-1105: Navigate > Tool Menu at Pointer leaves the tool menu open.
	src/gui/ToolMenuAtPointerTest.cpp
	# Cluster gui-1106: the arranger's clipboard keys (Ctrl+C, Ctrl+X, Ctrl+V).
	src/gui/ArrangerClipboardKeysTest.cpp
	# Cluster new-p14-447-port: moving a mixed selection must not index past the saved offsets.
	src/gui/ArrangerMixedSelectionMoveTest.cpp
	# M0 coverage: the audio waveform drawn behind a MIDI clip's notes.
	src/gui/NoteBackgroundAudioTest.cpp
	# M0 coverage: the arranger's range / audition / zoom tools and the video lane.
	src/gui/ArrangerOverlaysVideoLaneTest.cpp
	# 0.5.0 L04 (Q050-180.1): the video lane draws each clip over its own span; a click seeks and the video window
	# follows; double-click / context menu / View menu add, a drag moves, the context menu renders the loop range.
	src/gui/VideoClipsGuiTest.cpp
	# The transport's Sync toggle (link.set_enabled) and its session read-out.
	src/gui/SessionSyncActionTest.cpp
	# The piano roll's Randomize / Humanize / Scale velocities items (note.randomize, note.velocity_scale).
	src/gui/NoteTransformActionsTest.cpp
	# Edit > MPE Input (device.mpe_set), following the real state.
	src/gui/MpeInputActionTest.cpp
	# Edit > Tempo Map: every edit through a transport.tempo_map_* command.
	src/gui/TempoMapPanelTest.cpp
	# Q050-154: Edit > Live Code - schedule, cancel, load and undo through livecode.*.
	src/gui/LivecodePanelTest.cpp
	# Track > Articulations: the editor leaves the map track.articulations_set leaves; one undo step per edit.
	src/gui/ArticulationMapEditorTest.cpp
	# Track > MIDI Out > External Device...: the card's controls run device.external_*; one undo step per edit.
	src/gui/ExternalDeviceCardTest.cpp
	# The file browser's Tags menu (browser.tag.add / browser.tag.remove), over a throwaway store.
	src/gui/BrowserTagMenuTest.cpp
	# 0.5.0 L11 (Q050-133): a browser file drag carries a text/uri-list URL beside its StringPair payload.
	src/gui/BrowserDragUrlTest.cpp
	# cluster gui-1202-session-c-sfz-player-instrument-b01: a double click on an instrument browser
	# row loads its instrument on a new track instead of starting a drag.
	src/gui/PluginBrowserRowTest.cpp
	# File search results queued for an older query are ignored by the current browser search.
	src/gui/FileSearchJobTest.cpp
	# cluster new-p21-165: a file browser tree destroyed with a preview playing stops it, and a tree
	# torn down after the engine drops its handle instead of asking the deleted engine to remove it.
	src/gui/FileBrowserPreviewTeardownTest.cpp
	# File revealing uses xdg-open when the MIME query cannot find a directory handler.
	src/gui/FileRevealerTest.cpp
	# The song editor's Views menu: visibility sets applied, all tracks shown, saved, removed.
	src/gui/VisibilitySetMenuTest.cpp
	# Edit > Capture MIDI names what the retrospective capture window holds.
	src/gui/CaptureMidiMenuTest.cpp
	# Q050-007: the visible Save As v2 choice - the File menu entry and the dialog's checkbox
	# driven as widgets, the file checked on disk and the project.save transaction in the log.
	src/gui/ProjectContainerSaveAsGuiTest.cpp
	# project.save_version on a project whose version number cannot be advanced: the command
	# must refuse at once and leave the file it cannot replace alone.
	src/gui/ControlCommandsSaveVersionTest.cpp
	# cluster new-p9-79: window.settings reopened while the previous dialog is queued for
	# deferred deletion must survive the flush as a fresh visible dialog.
	src/gui/SettingsDialogReopenTest.cpp
	# A MIDI-driven control's menu: soft takeover and LED feedback through controller.*.
	src/gui/MidiControllerMenuTest.cpp
	# Edit > Controller Templates over a throwaway working directory.
	src/gui/ControllerTemplateMenuTest.cpp
	# The track menu's Freeze / Bounce items and File's DAWproject items.
	src/gui/TrackRenderMenuTest.cpp
	# cluster 917: every menu render entry (bounce, freeze, flatten, range bounce) starts a queue job, not the
	# synchronous command whose child wait freezes the interface.
	src/gui/RenderMenuQueueTest.cpp
	# The piano roll's Groove menu: extract, apply with strength, quantise with strength.
	src/gui/GrooveMenuTest.cpp
	# A mixer strip's tooltip names its delay compensation.
	# A sample clip's Gain and fades (clip.set_gain / clip.set_fade), with one control.undo.
	src/gui/ClipEditsMenuTest.cpp
	# gui-1129: a clip muted through the arrangement's context menu is PAINTED muted, and the undo paints
	# it back (the clip mute model announces through Clip::dataChanged; a selected clip takes a muted tone).
	src/gui/ClipMuteRepaintTest.cpp
	# cluster new-p16-292: a standalone checkable AutomatableButton toggles its model on mouse
	# release through nextCheckState() (clicked(bool) carries the new state); release without a
	# press or outside the button does not click, the non-checkable momentary case is unchanged.
	src/gui/AutomatableButtonMouseTest.cpp
	# Q050-111: the audio clip's Clip effects... window - add, move, bypass, a parameter and remove, CLICKED.
	src/gui/ClipEffectsDialogTest.cpp
	# Q050-125: the clip-gain handle, envelope points and the polarity item are DRAGGED/TRIGGERED on the
	# real clip view, and the drawn waveform follows the gain curve.
	src/gui/ClipWaveformEditTest.cpp
	# gui-1201: the Insert Test Signal tone clip is drawn with a peak envelope, not as a flat slab.
	src/gui/ClipWaveformOutlineTest.cpp
	# A sample clip's Warp mode submenu (warp.stretch), Q050-036's five spec modes.
	src/gui/SampleClipWarpModeMenuTest.cpp
	# gui-1201: the menu a person right-clicks on a sample clip in the arrangement offers
	# Sample Editor... and opens the editor on that clip (the same entry the Inspector has).
	src/gui/SampleClipContextMenuTest.cpp
	# A track menu's Effect chain presets (chain.save / apply / remove / list) against a real effect.
	src/gui/ChainPresetMenuTest.cpp
	# Q050-081: the MIDI mapping editor (list, edit, persist) and the Controller Scripts menu.
	src/gui/ControllerMappingEditorTest.cpp
	# Q050-331: the preset menus show the controller bindings a load restored.
	src/gui/PresetBindingsGuiTest.cpp
	# A mixer channel's Rack menu (rack.* chains, routing and macros).
	src/gui/RackMenuTest.cpp
	# The pin matrix's hover cursor, and what a drag over it does.
	src/gui/PinConnectorTest.cpp
	# Edit > Modulators (window.modulators; modulator.*), against one real effect on a mixer channel.
	src/gui/ModulatorPanelTest.cpp
	# Edit > Progression (window.progression): the catalogue spelt in the selected scale
	# (chord.progression_list) and a write through chord.progression_generate, one undo.
	src/gui/ChordProgressionPanelTest.cpp
	# File > Script Memory Budget... (script.set_memory_budget).
	src/gui/ScriptBudgetActionTest.cpp
	# An effect's Hosting submenu (oop.set_mode / oop.restart), against one real effect.
	src/gui/EffectHostingMenuTest.cpp
	# Anchored effect searches continue to match favourite names with their display star.
	src/gui/EffectSelectDialogFilterTest.cpp
	# A mixer channel menu's Allow feedback sends (feedback.enable / disable).
	src/gui/FeedbackModeActionTest.cpp
	# Edit > Session Tuning (mts.load_scale / load_keymap / reset / master_set).
	src/gui/SessionTuningMenuTest.cpp
	# The Microtuner dialog's own .scl file path: a file that describes no scale is refused
	# before the Song's scale or the session table is touched.
	src/gui/MicrotunerScaleFileTest.cpp
	# File > Recover Recordings (record.recovery_*), over two journalled WAV takes.
	src/gui/RecordingRecoveryMenuTest.cpp
	# File > Render Presets (export.preset_* / render.render), over a throwaway preset store.
	src/gui/RenderPresetMenuTest.cpp
	# 0.5.0 L12 (Q050-009): Navigate > Range > Render Selection/Export Sections forwards the
	# exact range ticks and the chosen output to render.render / render.sections.
	src/gui/RenderRangeMenuTest.cpp
	# 0.5.0 L12 (Q050-009): the export dialog's render-preset picker - save from the dialog, reopen,
	# select, and render at the preset's own rate and depth.
	src/gui/ExportProjectDialogPresetTest.cpp
	# Q050-010: the waveform view and Rescan Plugins as tasks the Tasks list shows and stops.
	src/gui/BackgroundTasksGuiTest.cpp
	# Cluster new-p17-244: the browser's waveform covers the whole file across the whole width -
	# the thumbnail command and the WaveformPreview widget on a frame count that is not a
	# multiple of the bucket count.
	src/gui/WaveformWidthGuiTest.cpp
	# Edit > Plugin Quarantine (plugin.scan_cache_* / plugin.scan_start), over a throwaway scan-cache file.
	src/gui/PluginQuarantineMenuTest.cpp
	# cluster gui-1129: the safe-start prompt after a crash - offered once, and what each answer does.
	src/gui/SafeStartPromptTest.cpp
	# Help > Crash Reports (crash.enable / disable / list / acknowledge / discard), over throwaway directories.
	src/gui/CrashReportMenuTest.cpp
	# Edit > MIDI Clock (clock.master_set / slave_set / get_state), over a throwaway config.
	src/gui/MidiClockMenuTest.cpp
	# Edit > MIDI Controller Reconnect (midi.reconnect_arm / _status), over a throwaway config.
	src/gui/MidiReconnectActionTest.cpp
	src/gui/MixerLatencyTextTest.cpp
	# M3.4: the command palette - what it lists, how it ranks, what it runs.
	src/gui/CommandPaletteTest.cpp
	# gui-1203 B19: opening the palette hands its search field the keyboard (its own target: the
	# suite above is at the 500-code-line file-length cap).
	src/gui/CommandPaletteFocusTest.cpp
	# 0.5.0 W1: the schema-built command form, its dispatcher, choice menus and the list dialog.
	src/gui/CommandFormTest.cpp
	# gui-1129-session-c-track-delay-offset-v03: a command form the track header's More menu opens
	# keeps the standard action chrome - the header's 14 px square-button rule must not reach it.
	src/gui/TrackHeaderOwnedDialogTest.cpp
	# M3.7: the mixer's VCA strip and the channel's VCA menu; Q050-171: the Groups list spec and the
	# Clip menu's Move With Edit Group entry.
	src/gui/VcaStripViewTest.cpp
	# Q050-438: the documented Revisions list, driven through Project tools > Revisions... and held
	# against revisions.list's live sources, columns and row actions.
	src/gui/RevisionsDocsTest.cpp
# gui-1129: the Revisions list driven through save / mute / save: two selectable entries, a readable
# comparison, and a Restore that brings the open session back in one undo step.
	src/gui/RevisionsWorkflowTest.cpp
	# R5.3: the clip-launch grid - launch, stop and scene-launch from the grid produce the
	# socket-visible state; every cell focusable and announced; the arrow keys.
	src/gui/SessionGridViewTest.cpp
	# Cluster new-p15-201: in the REAL application, an Enter key press holds a Gate cell (window.screenshot
	# captures the held state) and the key-up lets it go.
	src/gui/SessionGridEnterHoldTest.cpp
	# 0.5.0 L02 (WF-055): an empty cell records audio from its menu, says so, and the grid lands its own take.
	src/gui/SessionGridRecordTest.cpp
	# Q050-273.1: a populated audio launcher cell's Save to Library... (browser.save_clip) writes its audio
	# into the shared library in one undo step; after a save and reopen the entry is browsable and a drop of
	# it on another cell plays the same frames. The failure matrix (missing/empty/damaged/over-decoded source,
	# duplicate, allocation and write failures) and the realtime render check are in the same file.
	src/gui/SessionLibrarySaveTest.cpp
	# cluster new-p23-7-port: browser.save_clip's default folder sits inside the samples directory (own executable:
	# SessionLibrarySaveTest.cpp is at the 500-code-line file-length cap).
	src/gui/SessionLibraryDefaultFolderTest.cpp
	# Q050-493: an audio cell's Playback and Warp menu - every set_slot playback field from the GUI, one undo step,
	# saved and reloaded, shown on the cell, rendered as the Q050-013 engine tests expect.
	src/gui/SessionCellPlaybackMenuTest.cpp
	# The clip launcher's Follow Actions / arrangement-record row.
	src/gui/SessionTransportBarTest.cpp
	# 0.5.0 L02 (WF-071): perform mode, the launcher's live show window, over the real application.
	src/gui/PerformViewTest.cpp
	# Q050-217.1: the Launcher > Controller entries that bind a MIDI control to a built-in command,
	# driven over the real application (the menu action, the command's own form, Edit > Undo).
	src/gui/MidiCommandBindingsGuiTest.cpp
	# Q050-217.2: Launcher > Controller > Bind a Workflow - one entry per saved workflow, its form,
	# and a live note/CC each running the selected workflow over the real application.
	src/gui/MidiWorkflowBindingsGuiTest.cpp
	# 0.5.0 L02 (WF-064): sub-scenes from the grid - select cells, make one, launch it - over the real application.
	src/gui/SessionSubSceneGridTest.cpp
	# 0.5.0 L14 (Q050-235): the touch workspace read once at start, and its launcher cells, scene and stop
	# actions at 44 x 44 Qt logical pixels with the press landing anywhere in that rectangle.
	src/gui/TouchWorkspaceTest.cpp
	# gui-1129: accessible mode keeps the shell's minimum width within a 1600 px screen.
	src/gui/AccessibleShellSizingTest.cpp
	# gui-1204: accessible mode keeps the main window's minimum height within a 1000 px screen (the mixer's
	# strips scroll instead of growing the window past the screen).
	src/gui/AccessibleWindowHeightTest.cpp
	# M3 item 6: the take lanes panel - comp, audition and consolidate from its own buttons.
	src/gui/TakeLanesPanelTest.cpp
	# 0.5.0 F2 interface: an instrument track's output buses, MIDI parts, layer rack and per-voice modulation.
	src/gui/InstrumentSetupUiTest.cpp
	# M3 item 4: the keyboard shortcuts page lists what the menus bind, filterable.
	src/gui/ShortcutsPageTest.cpp
	# shortcuts.* driven against the real menus: a value that is not key text, an undo of a set
	# that must not clear bindings it never touched, and a reset of an action no menu has.
	src/gui/ShortcutsCommandsTest.cpp
	# Q050-055.1 stage 1 (0.5.0 L13): panel-scoped shortcuts - one key bound to a different action
	# in the arranger, the note editor, the automation editor and Perform, only the focused panel's
	# action firing; and a same-context clash resolved in the shortcuts page, surviving a restart.
	src/gui/PanelShortcutsTest.cpp
	src/gui/PluginShortcutsTest.cpp
	# 0.5.0 wave 3 theme 19: the workflow recording indicator and the run report
	src/gui/WorkflowFeedbackTest.cpp
	# Clusters new-p23-4/new-p22-32/new-p23-5: workflow command names, saved step validation and recording filters.
	src/gui/ControlCommandsMacrosTest.cpp
	# CPU load indicator: a steady 1% profiler reading advances the main readout, and it falls back to 0%.
	src/gui/CPULoadWidgetTest.cpp
	# cluster gui-1030-main-loop-points: a multi-state button (the timeline's Loop points) advances on click(), Space and the mouse.
	src/gui/NStateButtonActivationTest.cpp
	# Cluster gui-1105-main-loop-points: an n-state button (timeline Loop points) advances on click()/accessibility/keyboard activation.
	# 0.5.0 theme 24: the task indicator and its list
	src/gui/TaskIndicatorTest.cpp
	# cluster new-p10-407's GUI capture harness: the real shell, the indicator's own click opening the
	# list, and window.screenshot rendering the rebuilt list with focus still on the job that had it.
	src/gui/TaskIndicatorFocusCaptureTest.cpp
	# 0.5.0 Q050-179 (WF-085): the header's Rec left readout shows record.remaining's estimate.
	src/gui/RecordRemainingTest.cpp
	# gui-1211: the header's tempo readout follows the active tempo map at the play head.
	src/gui/TransportTempoReadoutTest.cpp
	# Q050-074.1: the CPU readout's right-click opens CPU diagnostics, showing mixer.cpu_load's synthesis loads and late periods.
	src/gui/CpuDiagnosticsDialogTest.cpp
	# Q050-094: the Record Mode menu and the Rec mode readout offer overdub, replace and keep history through transport.record_options.
	src/gui/RecordModeMenuTest.cpp
	# Version number insertion with a dotted parent path.
	src/gui/VersionedSaveDialogTest.cpp
	# M3 item 10: the start hub reopens a recent project through project.open.
	src/gui/StartHubTest.cpp
	# 0.5.0 L14 / L11: the manual and reference, hover help, tours, appearance, the library search view.
	src/gui/HelpAccessTest.cpp
	# Luna 4016: control.surface_report keeps the whole menu path of a nested action.
	src/gui/AgentSurfaceReportTest.cpp
	# window.select delivered during GuiApplication's startup is refused with Requires, not read from an unassigned window.
	src/gui/WindowSelectStartupTest.cpp
	# Help > Online Help over the real main window: the desktop taking the URL is said in
	# the status bar, and taking it is not.
	src/gui/OnlineHelpNoticeTest.cpp
	# R7.3: the piano roll's frame time at 1k/5k/10k/50k notes (an opt-in +20% gate).
	src/gui/PianoRollBenchmarkTest.cpp
	# The piano roll's live MIDI record pass: a stopped pass leaves no pending start behind.
	src/gui/PianoRollRecordTest.cpp
	# Ctrl+Z with the piano roll window active takes back a Note Tools transform (one journal step).
	src/gui/PianoRollUndoKeyTest.cpp
	# cluster new-p12-172: the slide tool's chord marks only the tone that follows a note, not every tone.
	src/gui/PianoRollSlideChordTest.cpp
	# The piano view's focus handler must tolerate its model not being assigned yet.
	src/gui/PianoViewFocusTest.cpp
	# Q050-321.1 stage 1: the instrument window's keyboard as a multi-touch surface - concurrent
	# contacts sound distinct notes and releasing or cancelling one leaves the others held, while
	# the mouse and computer-keyboard paths still work.
	src/gui/TouchInstrumentSurfaceTest.cpp
	# BUG new-p10-399: painting the step recorder with a zero tick length completes.
	src/gui/StepRecorderWidgetTest.cpp
	# cluster new-p14-337: painting the timeline ruler below one pixel per bar (or at zero) completes.
	src/gui/TimeLineWidgetTest.cpp
	src/gui/MidiLearnGuiTest.cpp
	# cluster gui-1129: the Edit > MIDI Learn item must show its armed state, not only hold it.
	src/gui/MidiLearnMenuTest.cpp
	# Hydrogen's TinyXML byte-escape compatibility path, including incomplete input.
	src/plugins/HydrogenImportLocalFileMngTest.cpp
	# Saved EQ bands must be drawn on the first curve paint.
	src/gui/EqCurveTest.cpp
	# The SlicerT waveform keeps its first and last slice points fixed.
	src/plugins/SlicerTWaveformTest.cpp
	# Slice detection normalizes by the peak magnitude: a silent or negative-only sample is not
	# divided by zero.
	src/plugins/SlicerTSliceDetectionTest.cpp
	# new-p12-252: the SlicerT playhead snapshot is one coherent tuple, polled mid-publish.
	src/plugins/SlicerTPlayheadSnapshotTest.cpp
	# BitInvader's note state lives in the note handle: no heap allocation on the render path.
	src/plugins/BitInvaderAllocationTest.cpp
	# BitInvader's loadSettings clamps out-of-range wavetable values and refuses malformed payloads.
	src/plugins/BitInvaderLoadSettingsTest.cpp
	# new-p16-228: an extreme Sfxr pitch renders a bounded amount of synth per audio period.
	src/plugins/SfxrPitchBoundTest.cpp
	src/tracks/AutomationTrackTest.cpp
	# cluster 5212: a pattern track with no registry entry has NO pattern number - 0 is
	# pattern zero - so destruction, the pattern store's save gate and a swap leave
	# pattern zero alone.
	src/tracks/PatternTrackPatternIndexTest.cpp
	# Inherited clip paths that dereferenced getGUI() unguarded, run headless.
	src/tracks/HeadlessGuiGuardTest.cpp
	# The instrument track's render path: it reads no GUI state, it allocates no
	# clip container, and the MPE expression it plays is one atomic snapshot.
	src/tracks/InstrumentTrackRenderPathTest.cpp
	# cluster new-p12-95: the instrument play handle processes its track's notes
	# (released and child notes included) before the instrument's own stream,
	# without collecting them into a heap list on the audio thread. Its own
	# target because InstrumentTrackRenderPathTest.cpp is at Gate 7's limit.
	src/tracks/InstrumentPlayHandleTest.cpp
	src/tracks/SampleClipStretchTest.cpp
	# R3.1: the composite plays, and a lane can be auditioned.
	src/tracks/TakeLaneCompPlaybackTest.cpp
	# Owner decision 12: the optional Rubber Band stretch mode, through the same clip path.
	src/tracks/SampleClipRubberBandTest.cpp
	# new-p9-398: a claimed Rubber Band voice outlives the pool (or clip) that built it.
	src/tracks/RubberBandPoolLifetimeTest.cpp
	# Q050-036: the specified warp mode set (Beats, Tones, Texture, Re-Pitch,
	# Complex) - selection through the command, one render per mode, and a
	# project-file round trip with different modes on separate clips.
	src/tracks/SampleClipWarpModesTest.cpp
	# Q050-162: the transient Repeat / Gate warp modes - free and tempo-synced
	# rates rendered on a transient fixture, warp.stretch, undo and save/load.
	src/tracks/SampleClipTransientRepeatTest.cpp
	# Q050-162 review r1: the reader-safe transient table, amplification, reverse, mid-clip passes.
	src/tracks/SampleClipTransientRepeatSafetyTest.cpp
	src/tracks/SampleClipWarpTest.cpp
	src/tracks/SampleClipWindowTest.cpp
	# cluster new-p9-402: replacing a playing clip's source retires its stale play handles.
	src/tracks/SampleClipSourceSwapTest.cpp
	# cluster new-p12-223: muting a track keeps the sample cursor in step - the resample
	# path, the pitch-preserving path, and the muted pass's allocation budget. Its own
	# target because Gate 7 measures SampleClipWindowTest.cpp at 494 of its 500 lines.
	src/tracks/SampleClipMuteCursorTest.cpp
	# cluster new-p8-212: a warp marker inside a rendered period changes the rate at the marker -
	# resample, muted and pitch-preserving paths. Its own target: SampleClipWarpTest.cpp is past 500 lines.
	src/tracks/SampleClipWarpCrossingTest.cpp
	# cluster 3503: a pattern-store pass past the end of the clip window schedules nothing and latches nothing.
	src/tracks/SamplePatternPassWindowTest.cpp
	# cluster new-p12-222: a callback longer than the window's remainder renders only the window -
	# the plain, looped and first-period-offset paths. Its own target for the same Gate 7 reason.
	src/tracks/SampleClipWindowRemainderTest.cpp
	# Soundpipe lifecycle methods must report SP_OK on successful setup and teardown.
	src/plugins/ReverbSCBaseTest.cpp
	# The undo half of session.arrangement_record_land: the pass is ONE undo step, whatever it lands.
	# REGISTERED AT THE END OF THIS LIST ON PURPOSE: ctest numbers its tests in registration order,
	# and the repo's negative control (the harness that reverts a branch's product change and runs
	# the branch's own tests to prove they fail without it) reads that list with a pattern that sees
	# only THREE-DIGIT test numbers - ctest pads a two-digit number ("Test  #27:"), so the
	# ControlSessionRecordLandTest binary (number 27) is invisible to it. From the end of this list
	# the number is three digits, so the mechanical proof can see this regression. The test's own
	# header says the same thing.
	src/core/ControlSessionRecordLandUndoTest.cpp
	# cluster new-p15-29: landing refuses a MIDI launch whose pattern the PatternStore no longer
	# holds (a pattern edited away while recording, or a restored cell naming a missing column)
	# instead of landing an empty clip. Its own target: ControlSessionRecordLandTest already carries
	# the pairing and destination refusals, and these cases took that file past the file-length
	# ratchet's 500 code lines.
	src/core/ControlSessionRecordLandPatternTest.cpp
	# cluster new-p14-38: the no-op note transforms must not advertise an undo -
	# a call that changed nothing records no transaction, so the journal's top is
	# still the last REAL edit. Its own target, so the proof is one suite.
	src/core/ControlNoteNoOpUndoTest.cpp
	# cluster new-p22-17: controller.soft_takeover and controller.feedback recorded a
	# transaction and marked the project modified even when the control already held
	# the requested flag and target - the mixer.cue_send rule they were missing.
	src/core/ControlControllerNoOpTest.cpp
	# cluster new-p10-505: the frame total AudioSampleRecorder::createSampleBuffer() sizes its
	# destination with. The recorder is abstract and holds its blocks privately, so the wide,
	# checked sum is a public static seam - the INT_MAX and size_t boundaries are reachable
	# without recording, or allocating, more than a few frames.
	src/core/AudioSampleRecorderTest.cpp
	# cluster new-p17-131: the browser preview destination (mixer/previewchannel) is a bare mixer channel
	# index; deleting or moving a channel renumbers others, so the preference must follow the channel it
	# names (and Mixer::clear() / an index beyond the project must leave it alone).
	src/core/PreviewOutputTest.cpp
	# cluster new-p10-183-port: a live note the track's own First/Last note refuses reaches no layer of
	# its rack. Registered here, at the end of the list, so its ctest number is three digits.
	src/core/InstrumentLayerLiveKeyRangeTest.cpp
)

# Ogg is optional; these regressions require the Ogg decoder and compile against the concrete Ogg writer.
if(LMMS_HAVE_OGGVORBIS)
	list(APPEND LMMS_TESTS
		src/core/AudioFileOggInitTest.cpp
		src/core/SampleDecoderOggChannelTest.cpp
		src/core/SampleDecoderOggStateTest.cpp
	)
endif()

# MP3 export is optional too; this regression compiles against the LAME-backed writer.
if(LMMS_HAVE_MP3LAME)
	list(APPEND LMMS_TESTS
		src/core/AudioFileMP3InitTest.cpp
	)
endif()

# cluster new-p14-269/271: the Ogg Vorbis decoder's channel handling and the release of its
# decoder state on every exit (the read-error path included).
# cluster new-p14-276: the bounded decoder refuses a limit it cannot turn into a frame count.
list(APPEND LMMS_TESTS src/core/SampleDecoderLimitTest.cpp)
# cluster new-p14-272: a file whose header promises more frames than it holds is refused, not padded with silence.
list(APPEND LMMS_TESTS src/core/SampleDecoderShortReadTest.cpp)
# cluster new-p17-125: detectNotes() only analysed complete analysis windows, so a clip shorter
# than one window detected no notes at all; it now ends with a window bounded by the buffer.
list(APPEND LMMS_TESTS src/core/PitchTrackShortClipTest.cpp)
# cluster new-p10-293: a gate that is not a level (NaN, ±inf) compared false on every window and
# silently disabled note detection; a non-finite gate now falls back to the documented default.
list(APPEND LMMS_TESTS src/core/PitchTrackGateTest.cpp)
# cluster new-p17-251: a take-group id read from a project file is reserved in the project id
# counter, so a group number that outlives the clip that owned it can never be handed to a new
# group. Its own target because StableTrackIdsTest.cpp is at Gate 7's 500-code-line limit.
list(APPEND LMMS_TESTS src/core/TakeGroupIdReservationTest.cpp)
# cluster new-p23-182: a note element carrying a negative or unparseable stored id keeps its
# constructor id on the document-load path, and that kept id is counted (Note.cpp:712-713) so
# the project counter can never hand it out again. Its own target because StableTrackIdsTest.cpp
# is at Gate 7's 500-code-line limit (the same reason TakeGroupIdReservationTest.cpp is separate).
list(APPEND LMMS_TESTS src/core/NegativeNoteIdTest.cpp)

# Offline stem separation tests (on by default, owner decision 14; see doc/STEM-SPLIT.md).
IF(LMMS_HAVE_STEM_SPLIT)
	LIST(APPEND LMMS_TESTS
		src/core/StemJobManagerTest.cpp
		# cluster new-p12-254: a cancel during conversion wins over a late Success/Failure result. Its own
		# target because StemJobManagerTest.cpp is at Gate 7's 500-code-line limit.
		src/core/StemJobManagerCancelTest.cpp
		# cluster 5399: the bound on the finished stem buffers a manager keeps, in its
		# own binary for the file-length ratchet.
		src/core/StemResultRetentionTest.cpp
		# Q050-010: a stem job's mix is decoded and resampled on the worker, not before submit.
		src/core/StemJobLoaderTest.cpp
		src/core/StemModelStoreTest.cpp
		# cluster new-p11-65: stem.model_download transfers on a worker and reports through app.tasks.
		src/core/StemModelDownloadTaskTest.cpp
		# Q050-062.1: the quality table and the hop formula every backend shares.
		src/core/StemQualityTest.cpp
		src/core/StemSplitPipelineTest.cpp
		# Q050-062.2: the sample clip's Split to stems submenu picks the job's quality.
		src/gui/StemSplitMenuTest.cpp
		# Q050-010: a .ds source and a long in-memory clip reach their job without holding the interface.
		src/gui/StemSplitBackgroundTest.cpp
		# new-p21-107: the stem WAV writer's header arithmetic and its refusals (ControlStemWav.cpp).
		src/core/ControlStemWavTest.cpp
		# new-p15-64: interpreter discovery is deferred out of the constructor and the
		# whole probe sequence is bounded (ExternalProcessStemSeparator).
		src/core/StemPythonDiscoveryTest.cpp
		# new-p15-64: the non-blocking, cached discovery service GUI-thread callers use.
		src/core/StemPythonDiscoveryServiceTest.cpp
	)
	IF(LMMS_HAVE_ONNXRUNTIME)
		LIST(APPEND LMMS_TESTS src/core/OnnxRuntimeStemSeparatorTest.cpp)
	ENDIF()
ENDIF()

# Ableton Link (WF-051, docs/LINK-SYNC.md): the follower's beat-grid arithmetic and its
# realtime rule. Every build: the follower compiles against the stub session without Link.
LIST(APPEND LMMS_TESTS src/core/LinkPhaseLockTest.cpp)
# Cluster 5088: the engine phase LinkSyncEngine reports is in quarter-note beats outside 4/4 too.
LIST(APPEND LMMS_TESTS src/core/LinkEnginePhaseTest.cpp)
# Q050-024 (docs/LINK-AUDIO.md): the PCM stream between instances - codec, ring, loopback exchange,
# the audio thread's allocation count, a 3 s two-thread stress, the registered commands. Loopback only.
LIST(APPEND LMMS_TESTS src/core/LinkAudioStreamTest.cpp)
# Q050-024 (src/core/LinkAudioCodec.cpp): the datagram codec on its own - pure functions, no socket or engine.
LIST(APPEND LMMS_TESTS src/core/LinkAudioCodecTest.cpp)

# JACK port state must be replaced when a dead client is reopened.
IF(LMMS_HAVE_JACK)
	LIST(APPEND LMMS_TESTS src/core/AudioJackPortRestartTest.cpp)
ENDIF()

# Ableton Link (WF-051, docs/LINK-SYNC.md): the vendored library and its wrapper.
# Only with the library in the build (WANT_ABLETON_LINK); RUN_SERIAL below.
IF(LMMS_HAVE_ABLETON_LINK)
	LIST(APPEND LMMS_TESTS
		src/core/AbletonLinkSessionTest.cpp
		# The vendored asio allocators refuse a count whose byte size wraps (new-p15-163).
		src/core/AbletonLinkAllocatorTest.cpp
		# The vendored asio cancellation_slot refuses a handler install while it is
		# disconnected (new-p16-316): emplace()/assign() on a default-constructed
		# slot must throw std::logic_error instead of dereferencing null.
		src/core/AbletonLinkCancellationSlotTest.cpp
		# The vendored POSIX fd_set adapter restores its maximum descriptor on reset()
		# (new-p20-100): a descriptor that left the set must not keep select()'s nfds
		# high. Pure fd_set bookkeeping, no socket, may run beside the other tests.
		src/core/AbletonLinkFdSetAdapterTest.cpp
		# The vendored asio pipe get_executor() returns the pipe's stored executor
		# by const reference (new-p10-512): address stability across calls, no
		# temporary bound. Pure bookkeeping, no socket, may run beside others.
		src/core/AbletonLinkPipeExecutorTest.cpp
		# Zene's engine in a real Link session against a peer built from Link's own
		# API (that test constructs ableton::Link itself, hence the link below).
		src/core/AbletonLinkInteropTest.cpp
		# Link's ESP32 service runner against a FreeRTOS stand-in (host-only, see
		# esp32-freertos-host/): a failed task creation must be reported.
		src/core/AbletonLinkEsp32RunnerTest.cpp
		# The vendored asio's work_dispatcher, moved through its TS-executor
		# specialisation (the header is asio's, so the test needs ableton_link's
		# include directories and ASIO_STANDALONE definitions).
		src/core/AbletonLinkWorkDispatcherTest.cpp
		# The vendored asio's synchronous write loops (asio::write, asio::write_at)
		# against a peer that reports zero bytes with no error (new-p16-270): the
		# loop must stop, as the asynchronous twins already do, and a write that
		# makes progress must still complete.
		src/core/AbletonLinkZeroProgressWriteTest.cpp
		# Link's asio Context stopped from a handler running on its own worker
		# (new-p10-26): no self-join, and the worker is still joined afterwards.
		# It opens no socket, so it may run beside the other tests.
		src/core/AbletonLinkContextStopTest.cpp
		# Transport edges between two periods reach the session in order (new-p15-92).
		# It enables a Link session, so it runs alone (RUN_SERIAL below).
		src/core/LinkTransportEdgeTest.cpp
	)
	# cluster new-p15-86: a completed io_uring operation must leave no
	# cancellation callback in its signal's slot. Linux only (io_uring) and
	# only where liburing is present; the test enables io_uring for its own
	# translation unit, the product build does not.
	IF(CMAKE_SYSTEM_NAME STREQUAL "Linux")
		find_path(ZENE_LIBURING_INCLUDE_DIR liburing.h)
		find_library(ZENE_LIBURING_LIBRARY NAMES uring)
		IF(ZENE_LIBURING_INCLUDE_DIR AND ZENE_LIBURING_LIBRARY)
			LIST(APPEND LMMS_TESTS
				src/core/AbletonLinkIoUringCancellationTest.cpp)
		ENDIF()
	ENDIF()
	# Link's Windows interface scan against a host stand-in for the Windows IP
	# Helper API (new-p9-413): an answer that carries no list must not be walked.
	# A Windows host keeps the real SDK headers for every target, so this test -
	# which puts its own iphlpapi.h first on the include path - is registered on
	# the hosts that do not have them.
	IF(NOT WIN32)
		LIST(APPEND LMMS_TESTS
			src/core/AbletonLinkWindowsInterfaceScanTest.cpp
			# The vendored IOCP recvfrom/recvmsg ops (new-p9-516): completion on
			# the owner-null destruction path must not touch the caller's
			# endpoint/flags. Host-compiled against win32-iocp-host/ like the
			# scan test above.
			src/core/AbletonLinkIocpRecvOpTest.cpp)
	ENDIF()
	# The vendored asio's buffer_registration under ASIO_HAS_IO_URING
	# (new-p15-282): an empty registration must not unregister another
	# registration's buffers. That code path exists only on Linux with
	# liburing, so the test is registered only where both are present;
	# the test itself fakes the liburing boundary, so no kernel io_uring
	# is needed at run time.
	IF(CMAKE_SYSTEM_NAME STREQUAL "Linux")
		find_path(ZENE_LIBURING_INCLUDE_DIR liburing.h)
		find_library(ZENE_LIBURING_LIBRARY NAMES uring)
		IF(ZENE_LIBURING_INCLUDE_DIR AND ZENE_LIBURING_LIBRARY)
			LIST(APPEND LMMS_TESTS
				src/core/AbletonLinkBufferRegistrationTest.cpp)
		ENDIF()
	ENDIF()
	# cluster new-p10-213: the zene-link-style transport must join the session group on
	# EVERY up interface, not only on the one INADDR_ANY selects. This test drives the
	# real transport in a two-interface namespace (LinkUdpTransportInterfacesTestSecondInterface
	# below) and, without arguments, on the live host.
	LIST(APPEND LMMS_TESTS src/core/LinkUdpTransportInterfacesTest.cpp)
ENDIF()

# Q050-501: Help > Check for Updates, the question and the notice over the real main window.
IF(ZENE_UPDATE_CHECK_ENABLED)
	LIST(APPEND LMMS_TESTS src/gui/UpdateCheckWindowsTest.cpp src/gui/UpdateCheckHiddenTest.cpp)
ENDIF()
# Q050-183.1: Settings > Audio's running output box and its test tone, over the real Settings dialog.
LIST(APPEND LMMS_TESTS src/gui/AudioOutputStatusBoxTest.cpp)
# gui-1201 (D-FRS4): the workspace itself says when its running audio output is one nobody can
# hear (the Dummy device, a valid device), over the real main window.
LIST(APPEND LMMS_TESTS src/gui/AudioOutputNoticeTest.cpp)

# Peer-to-peer collaboration (0.5.0 F6): the invite, the TLS-PSK transport and the port-mapping
# codecs exist only with Qt Network.
IF(ZENE_HAVE_COLLAB)
	LIST(APPEND LMMS_TESTS
		src/core/CollabPolicyTest.cpp
		src/core/CollabTransportTest.cpp
		# cluster new-p8-290-port: a registry command between an untracked GUI edit and the journal poll must not hide
		# that edit from the peers. Engine-backed: it needs the real session, registry, engine and journal.
		src/core/CollabUntrackedEditTest.cpp
		src/core/PortMappingCodecTest.cpp
		src/core/PortMappingOrchestratorTest.cpp
		src/core/UpnpMapperFakeRouterTest.cpp
		# collab.show_panel over the real main window, also from Edit > Collaborate... in a headless session (gui-1106).
		src/gui/CollabPanelTest.cpp
		# A refused menu dispatch says why in the status bar. On this line collab.show_panel is a
		# non-modal panel (gui-1106), so the refusal is held through app.online_help and an unknown id.
		src/gui/MenuRefusalNoticeTest.cpp
		# Q050-205: the opt-in OSC control server over real UDP loopback, and its Customise menu entries.
		src/core/ControlOscServerTest.cpp
		src/gui/OscServerMenuTest.cpp
	)
ENDIF()

# Session View data layer tests (native engine code since ARCH-4 S10 removed
# WANT_SESSION_VIEW; see include/SessionModel.h).
	LIST(APPEND LMMS_TESTS
		src/core/SessionModelTest.cpp
		# Launch scheduler + quantisation engine (task #595): the pure launch
		# decision, the LaunchMode state machine, the lock-free hand-off.
		src/core/SessionSchedulerTest.cpp
		# Behaviour-preservation proof: a real headless render is byte-identical
		# with nothing launched, and differs with a launched clip.
		src/core/SessionSchedulerRenderTest.cpp
		# The published cell content and the view the render path reads (board
		# card #597): the hand-off, the position, the empty-cell control and the
		# reset. Its own file because SessionSchedulerTest.cpp is grandfathered
		# at 549 lines in the whole-tree file-length ratchet.
		src/core/SessionPlaybackTest.cpp
		# Which cells the audio thread refused to install when the fixed content
		# table was full (cluster 3537): the refusal list, its eviction, reset.
		src/core/SessionRefusedCellsTest.cpp
		# THE RENDER proof for #597: a launched slot holding a pattern makes a
		# silent arrangement sound. Own file because it needs a real instrument
		# (the render fixture above is deliberately plugin-free) and because it
		# measures silence on the PCM payload rather than on the file.
		src/core/SessionPlaybackRenderTest.cpp
		# Follow Actions + Arrangement Record (task #641, the #596 engine
		# halves). Two files, because they measured 667 lines as one and the
		# file-length ratchet is not moved for a new feature:
		#   - SessionFollowTest: the ten action types driven exhaustively as
		#     pure decisions, chance weighting at its boundaries, the packed
		#     fire, the plan/arming rules and the allocation probe on the audio
		#     path this feature added;
		#   - SessionArrangementRecordTest: the ring (arming, bounded drop,
		#     non-destructive snapshot, disarm-keeps-the-performance) and the
		#     scheduler-driven behaviour that feeds it - a chain running
		#     HANDS-FREE across four clips, a stop, a refused action firing once
		#     per action time, and the reset that records the stops it ends.
		src/core/SessionFollowTest.cpp
		src/core/SessionArrangementRecordTest.cpp
		# R5.2: Follow Action chains on SCENES - whole rows, precedence over the clip,
		# the v1/v2 section rule and the socket half (set_slot's missing chain arg).
		src/core/SessionSceneFollowTest.cpp
		# 0.5.0 L02 (WF-055): audio recorded into a launcher cell - the take as a unit (round trip, span, length,
		# the allocation probe on its audio-thread entry points) and on the real engine through the agent surface
		# (a known input signal, the quantised start, the landed WAV's PCM, one undo step).
		src/core/SessionAudioRecorderTest.cpp
		src/core/SessionAudioRecordTest.cpp
		# ...and a launched audio cell sounding its clip through its sample track (the landed take included).
		src/core/SessionAudioCellPlaybackTest.cpp
		# Q050-489: the launcher, the arrangement and the grid in step through edits, undo, redo, pattern renumbering,
		# save and load - heard through the export path, so it needs tripleoscillator (below).
		src/core/SessionTransitionsTest.cpp
	# What a <session> command ACCEPTS: a wrong-typed Follow Action field is
	# refused rather than converted, a non-array `actions` does not fall back to
	# the stored chain, a cell address needs both coordinates - and the session
	# model edit that marks the project unsaved.
	src/core/SessionCommandArgsTest.cpp
	# Cluster new-p11-50-port: a <session> edit that changes no block is no edit -
	# no undo step, no inverse claimed, no dirty project. Its own file, because
	# SessionCommandArgsTest.cpp sits at 393 of the file-length ratchet's 500.
	src/core/SessionNoOpUndoStepTest.cpp
	# A MALFORMED session attribute must not become a valid target: a jump
	# target, a legacy scene index and a legacy clip coordinate that cannot be
	# converted are refused instead of silently addressing scene 0 / track 0,
	# with the well-formed documents beside them as the control.
	src/core/SessionMalformedAttributeTest.cpp
	# Cluster new-p9-414-port: the persisted ratio of a scale interval must not
	# wrap when it is narrowed into the interval's 32-bit members (a stored
	# 4294967298/1 used to load as 2/1). Its own file, not the scale family's,
	# so the ctest entry carries a three-digit number and the negative control
	# can find and rebuild it.
	src/core/ScaleIntervalOverflowTest.cpp
	)


if(LMMS_HAVE_ALSA)
	list(APPEND LMMS_TESTS src/core/AudioAlsaPollDescriptorTest.cpp)
	# cluster 4584: the ALSA capture thread must not log a failed recovery -
	# the failure is parked and reported by the thread that closes the capture.
	list(APPEND LMMS_TESTS src/core/AudioAlsaCaptureErrorTest.cpp)
	# cluster 5490: the ALSA capture suspend recovery must stop when the capture is closing
	# instead of retrying snd_pcm_resume() without a bound, which hung closeCapture()'s join.
	list(APPEND LMMS_TESTS src/core/AudioAlsaSuspendShutdownTest.cpp)
	# ...and the retry policy itself: stop flag, exhausted budget, terminal error, all
	# without a clock (the wait is injected).
	list(APPEND LMMS_TESTS src/core/AudioAlsaResumeRecoveryTest.cpp)
	# cluster new-p17-220: a playback write error handleError() cannot recover from
	# stops the run loop and is published on the device status instead of retried.
	list(APPEND LMMS_TESTS src/core/AudioAlsaFatalWriteTest.cpp)
	# Q050-488: the ALSA raw-MIDI worker is woken and joined on close, never terminated.
	list(APPEND LMMS_TESTS src/core/MidiAlsaRawShutdownTest.cpp)
	# Q050-488: the sequencer worker is joined before the project's ports are destroyed.
	list(APPEND LMMS_TESTS src/core/MidiAlsaSeqShutdownTest.cpp)
	# cluster new-p15-114: a queued event whose port is removed between the
	# source-port lookup and snd_seq_event_output must not be submitted
	# from the removed (or a reused) ALSA port id.
	list(APPEND LMMS_TESTS src/core/MidiAlsaSeqPortReuseTest.cpp)
endif()

# cluster 5463: an open PortAudio input is published through AudioInputPath, so a record route can
# select every channel the device granted (PortAudio is faked; no sound hardware).
if(LMMS_HAVE_PORTAUDIO)
	list(APPEND LMMS_TESTS src/core/AudioPortAudioInputPathTest.cpp)
endif()

# The OSS MIDI output guard needs the optional backend and its API.
if(LMMS_HAVE_OSS)
	list(APPEND LMMS_TESTS src/core/MidiOssTest.cpp)
endif()

# The sndio MIDI output guard needs the optional backend and its API.
if(LMMS_HAVE_SNDIO)
	list(APPEND LMMS_TESTS src/core/MidiSndioTest.cpp)
endif()

# Cluster new-p9-279: the three raw-MIDI workers are woken and joined on close, never
# terminated (QThread::terminate()). The file guards each case with its own backend macro;
# the cases drive POSIX pipes, so a non-UNIX build (WinMM only) does not carry them.
if(UNIX AND (LMMS_HAVE_OSS OR LMMS_HAVE_SNDIO OR LMMS_HAVE_JACK))
	list(APPEND LMMS_TESTS src/core/MidiWorkerShutdownTest.cpp)
endif()

# The crash reporter's `offered` sentinel through the CONTROL COMMAND: a
# directory where the sentinel belongs must not pass for an acknowledgement
# (cluster new-p11-19-port). Its own file, and appended LAST, so the case is
# a ctest of its own: the negative control that reverts the product change
# and re-runs the branch's tests finds it by name and rebuilds its binary.
LIST(APPEND LMMS_TESTS src/core/ControlCrashAcknowledgeTest.cpp)

# Cluster new-p12-328: the stored band-limited tables hold only harmonics whose period is at least
# two samples. The fallback generator and the shipped wavetable files are both checked.
LIST(APPEND LMMS_TESTS src/core/BandLimitedWaveTest.cpp)

# Cluster new-p15-95: the LADSPA global stereo link over a plugin whose control total
# is 65536. The LADSPA plug-in's own sources are compiled into the test (the
# SlicerT plug-in tests' shape), so the link the test drives is the shipping one. Its
# own file, and appended LAST, so the ctest entry carries a three-digit number and the
# negative control can find and rebuild it.
LIST(APPEND LMMS_TESTS src/plugins/LadspaGlobalLinkTest.cpp)

# gcov coverage instrumentation (see WANT_COVERAGE in the top-level
# CMakeLists.txt). Applied to the unit-test executables only; the Part C
# reference/migration targets below keep the plain debug build so behaviour
# comparisons stay instrumentation-independent.
set(LMMS_COVERAGE_FLAGS "")
if(WANT_COVERAGE)
	set(LMMS_COVERAGE_FLAGS "--coverage")
endif()

add_library(SampleRateDependentLadspa MODULE
	src/plugins/SampleRateDependentLadspa.cpp)
target_include_directories(SampleRateDependentLadspa PRIVATE
	${CMAKE_SOURCE_DIR}/include)
target_compile_features(SampleRateDependentLadspa PRIVATE cxx_std_20)
set_target_properties(SampleRateDependentLadspa PROPERTIES PREFIX "")
if(MSVC)
	# ladspa.h's prototype has no dllexport, which MSVC refuses to see added on the definition (C2375).
	target_link_options(SampleRateDependentLadspa PRIVATE /EXPORT:ladspa_descriptor)
endif()

function(lmms_add_coverage TARGET)
	if(LMMS_COVERAGE_FLAGS)
		target_compile_options(${TARGET} PRIVATE ${LMMS_COVERAGE_FLAGS})
		target_link_options(${TARGET} PRIVATE ${LMMS_COVERAGE_FLAGS})
	endif()
endfunction()

# The allocation probe (tests/src/core/AllocationProbe.h). Its replacement global
# operator new/new[]/delete/delete[] must be defined exactly ONCE per executable and
# must not be `inline` ([replacement.functions]); an inline definition left the test
# binaries with no operator new of their own, so allocations inside lmmsobjs were
# never counted. The definitions live in AllocationProbe.cpp, compiled once here and
# linked into every test whose source includes the header (lmms_link_allocation_probe).
# The header's counters are defined in that file too, so a test that includes the
# header without the probe linked fails to link instead of counting nothing.
add_library(zene_allocation_probe OBJECT src/core/AllocationProbe.cpp)
set_target_properties(zene_allocation_probe PROPERTIES AUTOMOC OFF)
target_compile_features(zene_allocation_probe PRIVATE cxx_std_20)
lmms_add_coverage(zene_allocation_probe)
function(lmms_link_allocation_probe TARGET SOURCE)
	# Any spelling of the include: "AllocationProbe.h" or "../core/AllocationProbe.h".
	file(STRINGS "${SOURCE}" USES_PROBE REGEX "^[ \t]*#[ \t]*include[ \t]+\"([^\"]*/)?AllocationProbe\\.h\"")
	if(USES_PROBE)
		target_link_libraries(${TARGET} PRIVATE zene_allocation_probe)
	endif()
endfunction()

# A loadable but deliberately non-plug-in module used to exercise the cached-descriptor
# path where a module is found during scan and lacks lmms_plugin_main when instantiated.
add_library(q050018_no_entry MODULE src/plugins/MissingDevicesNoEntryModule.cpp)
set_target_properties(q050018_no_entry PROPERTIES OUTPUT_NAME "q050018-no-entry")

# VstEffectControlsTest compiles the VstEffect plug-in's sources against its target's include
# paths and definitions; where that plug-in is not built (macOS: no VST2 host) there is nothing to test.
if(NOT TARGET vsteffect)
	list(REMOVE_ITEM LMMS_TESTS src/plugins/VstEffectControlsTest.cpp)
endif()

# cluster new-p9-329-port: the OpulenZ teardown regression compiles the plug-in's
# own sources into the test, so it needs that plug-in (and the adplug emulator it
# drives) in this build.
if(NOT TARGET adplug)
	list(REMOVE_ITEM LMMS_TESTS src/plugins/OpulenZLifetimeTest.cpp)
endif()

# cluster new-p10-397: the released-note note-off regression drives the SF2
# player's own plugin module, so FluidSynth has to be in this build (the module
# target names it). Without the module the case has no subject, so it is not
# registered - it never skips at run time.
if(NOT TARGET sf2player)
	list(REMOVE_ITEM LMMS_TESTS src/plugins/Sf2PlayerNoteOffTest.cpp)
endif()

# Targets that compile plugins/NeuralAmp/nam/*.cpp pull in vendored Eigen, whose NEON kernels trip
# -Wdeprecated-enum-enum-conversion on aarch64; -DUSE_WERROR must not make that an error (the plugin
# target does the same, plugins/NeuralAmp/CMakeLists.txt).
set(ZENE_NAM_EIGEN_OPTIONS "$<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang,AppleClang>:-Wno-error=deprecated-enum-enum-conversion>")

# cluster new-p14-314 (+ new-p16-230, new-p14-313): the SMF note reader's own regressions, one slot per
# cluster finding, in an executable of their own because ClipImportFileTest (the import path the reader
# serves) is at the 500-line file-length cap. Appended in this late block on purpose: ctest right-aligns
# the test number, so a test numbered below 100 prints as "Test   #4:" and the mechanical negative
# control (qwen/negctl.py) cannot read its name out of ctest -N (see the note under the last append).
list(APPEND LMMS_TESTS src/core/SmfNoteReadTest.cpp)

# cluster new-p14-10: clip.import_file's end-of-song check, in an executable of its own because
# ClipImportFileTest (the command's own test) is at the 500-code-line file-length cap. Appended here with
# the same reason as the append above: a test numbered below 100 is printed as "Test   #4:" by ctest -N,
# which the mechanical negative control (qwen/negctl.py) cannot parse.
list(APPEND LMMS_TESTS src/core/ClipImportSongLimitTest.cpp)

# cluster new-p9-503: the string model's oversampling count (VibratingString) is never zero.
# The test compiles the Vibed plug-in's string sources, the same shape as the Vibed tests below.
list(APPEND LMMS_TESTS src/plugins/VibratingStringTest.cpp)

# cluster new-p15-238: a Vibed note must render when the output device runs below the
# engine's base rate (VibratingString divided by zero there). The plug-in's sources are
# compiled into the test below, the same shape as VibedWaveformHandoffTest.
list(APPEND LMMS_TESTS src/plugins/VibedSubBaseRateTest.cpp)
# cluster new-p12-278: the Vibed waveform handoff proof - a note's render must
# depend on the waveform the GUI thread handed off, never on the wave graph model
# being edited underneath the audio thread. It is registered LAST on purpose: the
# mechanical negative control (qwen/negctl.py) reads the ctest test NAMES out of
# `ctest -N`, and ctest right-aligns the test number, so a test numbered below 100
# is printed as "Test   #4:" and its name is invisible to that parser. A test the
# control cannot see is a test the control cannot judge.
list(APPEND LMMS_TESTS src/plugins/VibedWaveformHandoffTest.cpp)
# The BandedWG "Bowed" checkbox: the Mallets instrument view must expose it, bound to the strike setting.
# The test compiles the Mallets sources, so it is registered only where STK is found.
if(LMMS_HAVE_STK)
	list(APPEND LMMS_TESTS src/plugins/MalletsInstrumentViewTest.cpp)
endif()

# cluster new-p14-358 / 5451: the VeSTige VST host's MIDI path. "Turn off all notes"
# has to end the notes of every MIDI channel, and the note path must reach the plug-in
# through the bounded hand-off queue instead of the plug-in mutex. It is registered LAST
# for the same reason as the test above: the mechanical negative control reads the ctest
# test NAMES out of `ctest -N`, and only the high-numbered ones are visible to it.
list(APPEND LMMS_TESTS src/plugins/VestigeMidiHandoffTest.cpp)

# The VeSTige plug-in is a VST2 host: where that host is not built (macOS: no VST2
# host) there is nothing to test.
if(NOT TARGET vestige)
	list(REMOVE_ITEM LMMS_TESTS src/plugins/VestigeMidiHandoffTest.cpp)
endif()

# Cluster new-p15-300: the compressor's control dialog shared its visualizer fields with the
# audio thread. The regression reads the plugin's header, so the test only needs the header's
# include path - the plugin itself stays a module. Registered LAST, like the test above, so
# the mechanical negative control (qwen/negctl.py) can see its name in `ctest -N`.
list(APPEND LMMS_TESTS src/plugins/CompressorVisualizerTest.cpp)

# cluster new-p16-340: the compressor's external sidechain key follows the mid/side detector
# transform. The test dlopen()s the built compressor module (PhaseDSidechainTest precedent),
# which a Windows test host cannot do, so it is not registered there.
if(NOT WIN32)
	list(APPEND LMMS_TESTS src/plugins/CompressorExternalSidechainMidSideTest.cpp)
endif()

# cluster new-p12-56: Controller::triggerFrameCounter() ran on the render thread and emitted a
# Qt signal there, which posted an allocated queued event per controller per period into the GUI
# thread's queue. The regression drives the control thread's replacement timer through its
# object name (no clock, no wait). Registered here with the other late appends so the mechanical
# negative control (qwen/negctl.py) can read its name out of `ctest -N`.
list(APPEND LMMS_TESTS src/core/ControllerFrameNotificationTest.cpp)

# cluster new-p21-187: sfizz's circular power-history buffer must track resize capacity.
list(APPEND LMMS_TESTS src/plugins/HistoricalBufferResizeTest.cpp)
# cluster new-p21-188: an empty sfizz power-history buffer has an average of zero.
list(APPEND LMMS_TESTS src/plugins/HistoricalBufferEmptyTest.cpp)

# Cluster new-p23-113: exercise sfizz's SSE division helper with independent
# buffer alignment, including an unaligned divisor and aligned input/output.
if(TARGET sfzplayer_sfizz)
	list(APPEND LMMS_TESTS src/plugins/SfzSimdHelperAlignmentTest.cpp)
	# Cluster new-p23-90: EQHolder outputs when the buffer pool is exhausted.
	list(APPEND LMMS_TESTS src/plugins/SfzEQPoolExhaustionTest.cpp)
	# Cluster new-p21-169: a zero-duration sustained FlexEG stage holds its target level.
	list(APPEND LMMS_TESTS src/plugins/SfzFlexEnvelopeZeroStageTest.cpp)
	# Cluster new-p21-172: sfizz's stereo-linked gate builds its detector input from the right channel.
	list(APPEND LMMS_TESTS src/plugins/SfzGateStereoLinkTest.cpp)
	# Cluster new-p21-172: sfizz's stereo-linked compressor builds its detector input from the right channel.
	list(APPEND LMMS_TESTS src/plugins/SfzCompressorStereoLinkTest.cpp)
endif()

# Qwen cluster new-p21-158: a reset filter holder must bypass until its next setup.
if(TARGET sfzplayer_sfizz)
	list(APPEND LMMS_TESTS src/plugins/FilterPoolTest.cpp)
endif()

# cluster new-p21-156: FilterHolder and EQHolder must pass through before setup() and after reset(),
# not read an indeterminate description pointer. Links the built sfizz library for the holders.
if(TARGET sfzplayer_sfizz)
	list(APPEND LMMS_TESTS src/plugins/SfzFilterEqDescriptionTest.cpp)
endif()

# Q050-155.1: discrete mixer buses through 64 channels - the readback, the save and load, and a render of
# 64 distinct channels across a discrete-64 bus. Registered late, like the tests above, so the mechanical
# negative control can see its name in `ctest -N`.
list(APPEND LMMS_TESTS src/core/WideDiscreteBusTest.cpp)
# Q050-155.2: devices pinned onto the channels of a discrete-64 bus, through the build's amplifier module,
# and the Pin Connector's Channels menu driving port.set_pins.
list(APPEND LMMS_TESTS src/core/WidePinRoutingTest.cpp src/gui/WidePinRoutingGuiTest.cpp)
# Q050-296.1: 5.1/7.1 speakers processed by pinned channel devices and delivered on their matching outputs.
list(APPEND LMMS_TESTS src/core/SurroundDevicePathTest.cpp)
# Q050-224.1: the crash reporter installs its handlers with SA_ONSTACK, but
# sigaltstack() is per-thread. A live Lv2Worker's fake work() callback proves
# the registration happens before its first work, and a forked child makes
# that callback overflow on the worker thread: bounded report, thread != pid,
# death by SIGSEGV. The other three launch sites are covered by the source gate
# tests/worker-altstack-registration-check.py.
list(APPEND LMMS_TESTS src/core/WorkerAltStackTest.cpp)
# cluster new-p20-63: an LV2 worker reply is one record - a length header plus
# its payload - and emitResponses() runs on the audio thread (Lv2Proc::run()),
# so a header that the producer cannot complete, or one whose payload is not all
# in the ring buffer yet, must never become a work_response() call with stale
# bytes. Built only when the build has LV2, because Lv2Worker.h itself is.
if(LMMS_HAVE_LV2)
	list(APPEND LMMS_TESTS src/core/Lv2WorkerResponseTest.cpp)
endif()
# Q050-224.2: the crash report's RAW context - a real fault's report carries the
# thread id, the faulting address, the PC and a bounded sequence of frame
# addresses in its own binary (CrashReporterTest.cpp is an inherited file and
# adding them there broke its 500-code-line ratchet). CrashReporterTest stays the
# owner of the report/offer lifecycle; this is the frame sequence: present and
# starting at the crash site, capped exactly at kMaxCrashFrames on a 200-deep
# stack, and still written when the fault lands while the loader's lock is held.
list(APPEND LMMS_TESTS src/core/CrashReporterFramesTest.cpp)
# Q050-224.3: the same report's frames attributed to modules - rows from a table
# recorded outside the signal, names and offsets resolved by the next process. A
# real fault names its own binary and a shared library, an uncovered address is
# written "unresolved", and a report without frame data reads back unchanged.
list(APPEND LMMS_TESTS src/core/CrashReporterModulesTest.cpp)
# Q050-224.4: the report's context (thread id, fault address, frames, module attribution)
# read back as data - the reader behind crash.list_reports. A real fault's own frame 0 names
# the test binary; text that is not a report, cut rows, overflowing numbers and hostile
# module names stay bounded and inert.
list(APPEND LMMS_TESTS src/core/CrashReporterContextTest.cpp)

# Q050-054.1: MIDI takes recorded on armed instrument tracks by transport.record - the capture queue,
# plain and loop passes, undo/redo, the active-take model and save/load (core); the Record menu entry
# and the header's Record/Stop buttons over the real application (gui). Registered late for the same
# reason as the tests above: the negative control reads the high-numbered names out of `ctest -N`.
list(APPEND LMMS_TESTS src/core/MidiTakeRecordTest.cpp src/gui/MidiTakeMenuTest.cpp)
# new-p14-239: the Replace-mode commit cost bound, split out of MidiTakeRecordTest (file-length gate).
list(APPEND LMMS_TESTS src/core/MidiTakeReplaceCostTest.cpp)
# Q050-054.2: MIDI comping through the take lanes GUI.
list(APPEND LMMS_TESTS src/gui/MidiCompLaneGuiTest.cpp)

# cluster new-p9-530-port: editing an Xpressive output expression raced note
# initialization - the note path parsed the QByteArray the GUI thread was freeing.
# The plug-in's own sources are compiled into the test below (the Vibed shape), so
# the note-start path it drives is the shipping one. Registered late, like the tests
# above: the mechanical negative control (qwen/negctl.py) reads the ctest test NAMES
# out of `ctest -N`, and ctest right-aligns the test number, so a low-numbered name is
# invisible to it.
list(APPEND LMMS_TESTS src/plugins/XpressiveExpressionHandoffTest.cpp)

# cluster ci-64c5b539b5120b17: every test target that compiles a plug-in's own PLUGIN_EXPORT
# definitions must take that plug-in's export branch, not the consumer branch. On Windows the two
# branches differ (dllexport vs dllimport), and a definition marked dllimport is an error - the
# hosted mingw64 job died on exactly that in RnnoiseDenoiserEffectTest. The population is read out
# of the targets' own sources at configure time by the audit at the bottom of this file.
list(APPEND LMMS_TESTS src/plugins/PluginExportBranchTest.cpp)

IF(LMMS_HAVE_OSS)
	LIST(APPEND LMMS_TESTS src/core/AudioOssDeviceConfigTest.cpp)
ENDIF()

# Cluster 2073: record.journal_begin over a take that already had an interrupted
# capture's journal replaced it with a fresh one at framesOnDisk 0, which drops
# recovery's offer to zero recoverable frames. The guard has one case per path -
# no sidecar, an interrupted sidecar, an unreadable sidecar, a retired one - plus
# the undo inverse that must keep working. Registered LAST for the same reason as
# the tests above: the mechanical negative control (qwen/negctl.py) reads the
# test NAMES out of `ctest -N`, and only the high-numbered ones are visible.
list(APPEND LMMS_TESTS src/core/JournalBeginGuardTest.cpp)

# cluster new-p12-43: a landed clip carries the session cell's playback settings - the gain and the
# loop region the launcher applied to the cell's audio, taken from the cell as the pass runs and
# compared against `sessionaudio::prepare()`'s own numbers (and the MIDI half pinned as NOT a
# defect: a MIDI launch renders none of those settings). Registered LAST for the same reason as the
# tests above: the mechanical negative control (qwen/negctl.py) reads the test NAMES out of
# `ctest -N`, and only the high-numbered ones are visible.
list(APPEND LMMS_TESTS src/core/ControlSessionRecordLandPlaybackTest.cpp)

# Q050-359 forward fix: a refused instrument load keeps the track's instrument, and an accepted one keeps its own
# stream across the old hosted instrument's sweeping teardown. The accepted case loads the build's lb302 module.
# Registered LAST for the same reason as the tests above: the mechanical negative control (qwen/negctl.py) reads the
# test NAMES out of `ctest -N`, and only the high-numbered ones are visible.
if(TARGET lb302)
	list(APPEND LMMS_TESTS src/tracks/InstrumentLoadRefusalTest.cpp)
endif()
# Q050-359 forward fix, round 2: nothing is loaded into the instrument a refused load kept (the instrument window's
# preset-file drop, the file browser's load, and plugin.load for a device of the module the track already holds).
# It copies the build's audiofileprocessor module and the Q359 refuser fixture module into a plug-in directory of its own.
if(TARGET audiofileprocessor)
	list(APPEND LMMS_TESTS src/gui/InstrumentLoadRefusalGuiTest.cpp)
endif()

# cluster gui-1129-session-c-multichannel-surround-device-c-34b5e30a245f: the Inspector's own
# "Add Insert..." opened the generic plugin.load command form (its help, 'fx-<n>' and "Command ID:
# plugin.load" on screen) instead of an effect picker. It now opens the DevicePicker the Device
# panel and the rack use, and loads the chosen dev-<n> into the chain its button stands under.
# Registered LAST for the same reason as the tests above: the mechanical negative control
# (qwen/negctl.py) reads the test NAMES out of `ctest -N`, and only the high-numbered ones are visible.
list(APPEND LMMS_TESTS src/gui/InspectorChannelRoutingTest.cpp)
# The same cluster's GUI capture harness: the real interface, one click on the Inspector's own "Add
# Insert...", the picker rendered by the product's window.screenshot command, then the chain it filled.
list(APPEND LMMS_TESTS src/gui/InspectorAddInsertCaptureTest.cpp)
# cluster gui-1201-menu-window-track-manager-t16-005dcb217181: the Track Manager's GUI capture harness - the
# real Window menu's own "Track Manager..." entry, the shared list it opens, and its CPU (%) column rendered by
# the product's window.screenshot command (the dialogs the sweep's screenshots show, driven from the product).
list(APPEND LMMS_TESTS src/gui/TrackManagerCpuColumnCaptureTest.cpp)
# cluster new-p23-196: the note editor's lane chooser capture harness - the real box taken to a separator's
# index inside the main window, and the lane and chooser the handler keeps, rendered by the product's
# window.screenshot command (the review asked for that interaction itself, not an ordinary lane selection).
list(APPEND LMMS_TESTS src/gui/NoteEditorLaneChooserCaptureTest.cpp)
# cluster new-p17-118: the note editor shell-clear capture harness - the real main window and Inspector,
# a named clip opened in the editor, then the editor cleared with setClip(nullptr) and the shell clip it
# set dropped (track kept), rendered by the product's window.screenshot command.
list(APPEND LMMS_TESTS src/gui/NoteEditorShellClearCaptureTest.cpp)
# cluster gui-1201-session-b-audio-file-processor-attack-re-e7d694fc07a6: the AudioFileProcessor view's
# ATTACK / RELEASE / VOICES captions, rendered by the real view and held to WCAG AA between each
# caption's ink and the backdrop it was drawn on. Registered LAST for the same reason as the tests
# above: the mechanical negative control (qwen/negctl.py) reads the test NAMES out of `ctest -N`, and
# only the high-numbered ones are visible.
list(APPEND LMMS_TESTS src/gui/AudioFileProcessorViewTest.cpp)
# cluster new-p15-250-port: the navigator strip's own timer with a song behind it and after Engine::destroy() has taken
# the song away. A companion file beside ArrangerKeysNavigatorTest, which is at the file-length ratchet's limit.
list(APPEND LMMS_TESTS src/gui/ArrangerNavigatorLifetimeTest.cpp)
# cluster gui-1204-session-b-piano-roll-alt-arrow-navigatio-3121c182d6f2: accessible mode's 52 px note
# rows against window.note_editor_set's own resultSchema - the Inspector's "Edit notes" is clicked in the
# real interface started in accessible mode, the reply the click produces is held to the schema, and the
# state is captured by the product's window.screenshot command. Registered LAST for the same reason as the
# tests above: the mechanical negative control (qwen/negctl.py) reads the test NAMES out of `ctest -N`, and
# only the high-numbered ones are visible.
list(APPEND LMMS_TESTS src/gui/NoteEditorAccessibleSchemaTest.cpp)
# gui-1211 Step 1: the Channel Delay form opened from a strip's More > Strip menu outlives that
# menu chain (MixerChannelView deletes it when exec() returns). Registered LAST for the same
# reason as the tests above: the mechanical negative control (qwen/negctl.py) reads the test
# NAMES out of `ctest -N`, and only the high-numbered ones are visible.
list(APPEND LMMS_TESTS src/gui/ChannelDelayFormLifetimeTest.cpp)

# Cluster new-p10-304-port: the chunking counters' own contract. recordRequest() takes the request's
# frame count as std::int64_t and adds it to std::uint64_t totals with a plain cast, so a negative
# count used to add UINT64_MAX to `frames` - the figure `plugin.host_chunking` reports. The guard
# sits where the cast is, and this test drives the counters' public API directly: no plug-in, no
# engine, no clock, so it runs on every platform. Registered LAST for the same reason as the tests
# above: the mechanical negative control (qwen/negctl.py) reads the test NAMES out of `ctest -N`, and
# only the high-numbered ones are visible.
list(APPEND LMMS_TESTS src/core/PluginHostChunkingTest.cpp)

# cluster new-p14-225-port: the plugin hosts write the chunking and note counters from inside
# process() - the audio thread - through std::atomic<std::uint64_t>, which C++ does not
# promise is lock-free. This regression holds the counters to the gate both counter families
# now carry (include/PluginHostChunking.h, include/PluginHostNotes.h), and to their counting
# behaviour on the normal, chunked, exhaustion and reconfiguration paths. Registered LAST for
# the same reason as the tests above: the mechanical negative control (qwen/negctl.py) reads
# the test NAMES out of `ctest -N`, and only the high-numbered ones are visible.
list(APPEND LMMS_TESTS src/core/PluginHostChunkingLockFreeTest.cpp)

# cluster new-p16-193: RingBuffer cursor/span arithmetic must not wrap (32-bit position, summed offsets).
list(APPEND LMMS_TESTS src/core/RingBufferCursorTest.cpp)

# cluster new-p18-45: the LED colour a caller chooses is painted. A yellow, green and red LedCheckBox
# looked alike - 0.5.0's flat indicator painted tokens::palette().accent whatever LedColor said - which
# lost EffectView's red corruption warning. The test renders the widget and reads the dot's pixels back.
list(APPEND LMMS_TESTS src/gui/LedCheckBoxColorTest.cpp)
# The same cluster's GUI capture harness: the shell's Inspector, one click on the channel's own Mono LED, the
# main window rendered by the product's window.screenshot command before and after.
list(APPEND LMMS_TESTS src/gui/LedCheckBoxColorCaptureTest.cpp)

# cluster new-p10-197: huge/NaN integer-port metadata was cast to int unchecked
# in LadspaControl. Registered LAST for the same reason as the tests above: the
# mechanical negative control (qwen/negctl.py) reads the test NAMES out of
# `ctest -N`, and only the high-numbered ones are visible.
list(APPEND LMMS_TESTS src/plugins/LadspaControlIntBoundsTest.cpp)

# cluster new-p15-146: an organiser change delivered by a zero-delay timer inside a browser
# row's QMenu::exec() loop must not rebuild (and so delete) the row while its context menu
# handler is still active; the rebuild is deferred until the menu closes. Registered LAST
# for the same reason as the tests above: the mechanical negative control reads the test
# NAMES out of `ctest -N`, and only the high-numbered ones are visible.
list(APPEND LMMS_TESTS src/gui/PluginBrowserMenuLifetimeTest.cpp)

# cluster new-p9-543: the WASM status dialog keeps a raw controls pointer and a 500 ms timer
# that reads it; destroying the controls first left the timer running against the freed object.
# The shipping dialog source is compiled into the test, which supplies the controls' non-hosting
# half itself (the module-hosting half needs the wasmtime C API this build may not have).
# Registered LAST for the same reason as the tests above: the mechanical negative control
# (qwen/negctl.py) reads the test NAMES out of `ctest -N`, and only high-numbered ones are visible.
list(APPEND LMMS_TESTS src/gui/WasmEffectControlDialogLifetimeTest.cpp)

# cluster new-p17-34: a recorded launch spanning a transport loop wrap lands as one clip (the
# stop's raw tick sits below its start's after the wrap). Its own binary, like the LandUndo and
# LandPlayback companions, because ControlSessionRecordLandTest.cpp is over the file-length
# ratchet and this registration keeps the ctest number three digits for the negative control.
list(APPEND LMMS_TESTS src/core/ControlSessionRecordLandLoopTest.cpp)

foreach(LMMS_TEST_SRC IN LISTS LMMS_TESTS)
	# TODO CMake 3.20: Use cmake_path
	get_filename_component(LMMS_TEST_NAME ${LMMS_TEST_SRC} NAME_WE)

	add_executable(${LMMS_TEST_NAME} ${LMMS_TEST_SRC})
	# Q050-224.2: the crash report's raw walk reads saved frame pointers, so the
	# test's recursive crash chain must actually emit them. The product's walk
	# is in lmmsobjs and needs no option; only the crashing test frames do. This
	# makes the "200-deep stack is capped at kMaxCrashFrames" proof measure real
	# frames rather than a single PC.
	if(LMMS_TEST_NAME STREQUAL "CrashReporterFramesTest")
		if(MSVC)
			target_compile_options(${LMMS_TEST_NAME} PRIVATE /Oy-)
		else()
			target_compile_options(${LMMS_TEST_NAME} PRIVATE -fno-omit-frame-pointer)
		endif()
		# The signal-entry probe defines allocator/loader/unwinder interposers;
		# they only preempt calls from shared libraries (libgcc_s, libc) when
		# they are in the executable's dynamic symbol table.
		if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
			target_link_options(${LMMS_TEST_NAME} PRIVATE -rdynamic)
		endif()
	endif()
	if(LMMS_TEST_NAME STREQUAL "SfizzLeakDetectorTest")
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/SfzPlayer/sfizz/src/sfizz)
		if(MSVC)
			target_compile_options(${LMMS_TEST_NAME} PRIVATE /UNDEBUG)
		else()
			target_compile_options(${LMMS_TEST_NAME} PRIVATE -UNDEBUG)
		endif()
	endif()
	if(LMMS_TEST_NAME STREQUAL "RnnoiseDenoiserEffectTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/RnnoiseDenoiser/RnnoiseDenoiserEffect.cpp
			${CMAKE_SOURCE_DIR}/plugins/RnnoiseDenoiser/RnnoiseDenoiserControls.cpp
			${CMAKE_SOURCE_DIR}/plugins/RnnoiseDenoiser/RnnoiseDenoiserControlDialog.cpp
			${CMAKE_SOURCE_DIR}/plugins/RnnoiseDenoiser/RnnoiseDenoiserEffect.h
			${CMAKE_SOURCE_DIR}/plugins/RnnoiseDenoiser/RnnoiseDenoiserControls.h
			${CMAKE_SOURCE_DIR}/plugins/RnnoiseDenoiser/RnnoiseDenoiserControlDialog.h)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/RnnoiseDenoiser
			${CMAKE_BINARY_DIR}/plugins/RnnoiseDenoiser)
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			PLUGIN_NAME=rnnoisedenoiser rnnoisedenoiser_EXPORTS)
		target_link_libraries(${LMMS_TEST_NAME} PRIVATE rnnoise_vendored)
		add_dependencies(${LMMS_TEST_NAME} rnnoise_vendored)
		if(NOT MSVC)
			target_link_libraries(${LMMS_TEST_NAME} PRIVATE m)
		endif()
	endif()
	if(LMMS_TEST_NAME STREQUAL "DeEsserBypassTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/DeEsser/DeEsser.cpp
			${CMAKE_SOURCE_DIR}/plugins/DeEsser/DeEsser.h)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/DeEsser
			${CMAKE_BINARY_DIR}/plugins/DeEsser)
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			PLUGIN_NAME=deesser deesser_EXPORTS)
	endif()
	# WinMM short-message packing: the regression reads the output path's source by its compiled-in root.
	if(LMMS_TEST_NAME STREQUAL "MidiWinMMShortMessageTest")
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			ZENE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
	endif()
	if(LMMS_TEST_NAME STREQUAL "MidiWinMMDeviceRefreshTest")
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			ZENE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
	endif()
	# cluster new-p20-95: the coefficient-publication regression drives the real Peak
	# Controller effect - its attack/decay models and its measured lastSample() - through
	# the controller the effect itself creates, so the plugin's sources are compiled into
	# this test the same way PeakControllerEffectZeroFrameTest compiles them.
	if(LMMS_TEST_NAME STREQUAL "PeakControllerNullEffectTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/PeakControllerEffect/PeakControllerEffect.cpp
			${CMAKE_SOURCE_DIR}/plugins/PeakControllerEffect/PeakControllerEffectControls.cpp
			${CMAKE_SOURCE_DIR}/plugins/PeakControllerEffect/PeakControllerEffectControlDialog.cpp)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/PeakControllerEffect
			${CMAKE_BINARY_DIR}/plugins/PeakControllerEffect)
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			PLUGIN_STATIC_DEFINE PLUGIN_NAME=peakcontrollereffect)
	endif()
	# Q050-317.1: the release-sequence tests open a real mastering document through
	# project.new_document, so the build's own template devices must exist (the same reason
	# ArrangingCatchUpTest's plugin directory is set below).
	if(LMMS_TEST_NAME STREQUAL "MasteringSequenceTest" OR LMMS_TEST_NAME STREQUAL "MasteringReleaseGuiTest")
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			LMMS_TEST_PLUGIN_DIR="${CMAKE_BINARY_DIR}/plugins")
		if(TARGET eq)
			add_dependencies(${LMMS_TEST_NAME} eq lomm compressor analyzer)
		endif()
	endif()
	# new-p8-16 BUG 20: ArrangingCatchUpTest opens real mastering/live documents, so
	# the build's own template devices must exist beside the test binary.
	if(LMMS_TEST_NAME STREQUAL "ArrangingCatchUpTest")
		if(TARGET eq)
			add_dependencies(${LMMS_TEST_NAME} eq lomm compressor analyzer amplifier)
		endif()
	endif()
	if(LMMS_TEST_NAME STREQUAL "MasteringTest")
		# The --report regression drives the real CLI, so it runs the application
		# binary of THIS build: its path is compiled in (the build tree's layout
		# is not the test's to guess) and the target is a dependency, so the child
		# is never a missing or a stale binary.
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			ZENE_APP_BINARY="$<TARGET_FILE:zene>")
		add_dependencies(${LMMS_TEST_NAME} zene)
	endif()
	if(LMMS_TEST_NAME STREQUAL "MainCliStartupTest")
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			ZENE_APP_BINARY="$<TARGET_FILE:zene>"
			ZENE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
		add_dependencies(${LMMS_TEST_NAME} zene)
		add_test(NAME MainCliRenderTracksTest COMMAND MainCliStartupTest
			missingTrackOutputIsRejectedBeforeSessionStartup trackRenderWritesIntoTheGivenDirectory)
	endif()
	if(LMMS_TEST_NAME STREQUAL "HydrogenImportTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/HydrogenImport/LocalFileMng.cpp)
	endif()
	if(LMMS_TEST_NAME STREQUAL "HydrogenImportLocalFileMngTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/HydrogenImport/LocalFileMng.cpp)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/HydrogenImport)
	endif()
	if(LMMS_TEST_NAME STREQUAL "ReverbSCCreateTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE src/plugins/ReverbSCCreateTestAllocator.c)
	endif()
	# cluster new-p9-503: VibratingStringTest compiles the string model's own sources.
	if(LMMS_TEST_NAME STREQUAL "VibratingStringTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/Vibed/VibratingString.cpp
			${CMAKE_SOURCE_DIR}/plugins/Vibed/VibratingString.h)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/Vibed)
	endif()
	# cluster new-p15-238: VibedSubBaseRateTest compiles the Vibed plug-in's own sources
	# into the test, so the note path under test is the shipping one.
	if(LMMS_TEST_NAME STREQUAL "VibedSubBaseRateTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/Vibed/Vibed.cpp
			${CMAKE_SOURCE_DIR}/plugins/Vibed/Vibed.h
			${CMAKE_SOURCE_DIR}/plugins/Vibed/NineButtonSelector.cpp
			${CMAKE_SOURCE_DIR}/plugins/Vibed/NineButtonSelector.h
			${CMAKE_SOURCE_DIR}/plugins/Vibed/VibratingString.cpp
			${CMAKE_SOURCE_DIR}/plugins/Vibed/VibratingString.h)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/Vibed ${CMAKE_BINARY_DIR}/plugins/Vibed)
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			PLUGIN_NAME=vibedstrings vibedstrings_EXPORTS)
	endif()
	# cluster new-p12-278: VibedWaveformHandoffTest compiles the plug-in's own
	# sources into the test (the SlicerT plug-in tests' shape), so the audio path it
	# drives is the shipping one and the wave graph models are reachable.
	if(LMMS_TEST_NAME STREQUAL "VibedWaveformHandoffTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/Vibed/Vibed.cpp
			${CMAKE_SOURCE_DIR}/plugins/Vibed/Vibed.h
			${CMAKE_SOURCE_DIR}/plugins/Vibed/NineButtonSelector.cpp
			${CMAKE_SOURCE_DIR}/plugins/Vibed/NineButtonSelector.h
			${CMAKE_SOURCE_DIR}/plugins/Vibed/VibratingString.cpp
			${CMAKE_SOURCE_DIR}/plugins/Vibed/VibratingString.h)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/Vibed ${CMAKE_BINARY_DIR}/plugins/Vibed)
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			PLUGIN_NAME=vibedstrings vibedstrings_EXPORTS)
	endif()
	# Q050-311: MpeSynthExpressionTest compiles TripleOscillator's own sources into the test (the
	# Vibed tests' shape) and installs that instance on its track, so the native-synth render, the live
	# MPE path and the project round trip run on every platform - a Windows test host cannot load a
	# plug-in module, and the module route would have to skip there.
	if(LMMS_TEST_NAME STREQUAL "MpeSynthExpressionTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/TripleOscillator/TripleOscillator.cpp
			${CMAKE_SOURCE_DIR}/plugins/TripleOscillator/TripleOscillator.h)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/TripleOscillator ${CMAKE_BINARY_DIR}/plugins/TripleOscillator)
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			PLUGIN_NAME=tripleoscillator tripleoscillator_EXPORTS)
	endif()
	# cluster new-p14-358 / 5451: VestigeMidiHandoffTest compiles the VeSTige plug-in's
	# own sources into the test (the SlicerT and Vibed tests' shape), so the "Turn off all
	# notes" button and the note path under test are the shipping ones. The plug-in's
	# artwork is generated in its build directory; without CMP0118 the GENERATED mark is
	# per-directory, so a fresh configure of THIS directory would refuse a file that does
	# not exist yet. add_dependencies below orders its build.
	if(LMMS_TEST_NAME STREQUAL "VestigeMidiHandoffTest")
		set_source_files_properties("${CMAKE_BINARY_DIR}/plugins/Vestige/qrc_vestige.cpp"
			PROPERTIES GENERATED TRUE)
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/Vestige/Vestige.cpp
			${CMAKE_SOURCE_DIR}/plugins/Vestige/Vestige.h
			${CMAKE_BINARY_DIR}/plugins/Vestige/qrc_vestige.cpp)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/Vestige
			${CMAKE_BINARY_DIR}/plugins/Vestige)
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			PLUGIN_NAME=vestige
			MIDI_HANDOFF_QUEUE_HEADER="${CMAKE_SOURCE_DIR}/include/MidiHandoffQueue.h")
		target_link_libraries(${LMMS_TEST_NAME} PRIVATE vstbase)
		add_dependencies(${LMMS_TEST_NAME} vestige)
		# The vstbase module resolves the LMMS core symbols from its host process,
		# so the test binary has to export its symbols exactly like the zene
		# executable does.
		set_target_properties(${LMMS_TEST_NAME} PROPERTIES ENABLE_EXPORTS ON)
	endif()
	# Q050-359: the accepted-load case loads the build's own lb302 module, so it is built before the test runs and the
	# test binary exports the LMMS symbols the module resolves from its host (MpePlaybackTest's reason).
	if(LMMS_TEST_NAME STREQUAL "InstrumentLoadRefusalTest")
		add_dependencies(${LMMS_TEST_NAME} lb302)
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			LMMS_TEST_PLUGIN_DIR="${CMAKE_BINARY_DIR}/plugins")
		set_target_properties(${LMMS_TEST_NAME} PROPERTIES ENABLE_EXPORTS ON)
	endif()
	# cluster new-p9-329-port: OpulenZLifetimeTest compiles the OpulenZ plug-in's
	# own sources into the test (the Vibed tests' shape) so that it can watch the
	# instrument's real teardown. The plug-in's header is added as a source so
	# that AUTOMOC generates its moc file for this target, and the plug-in's own
	# build directory provides plugin_export.h.
	if(LMMS_TEST_NAME STREQUAL "OpulenZLifetimeTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/OpulenZ/OpulenZ.h)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/OpulenZ
			${CMAKE_BINARY_DIR}/plugins/OpulenZ)
		target_link_libraries(${LMMS_TEST_NAME} PRIVATE adplug)
		# The plug-in's descriptor and entry point are compiled into this binary
		# (OpulenZLifetimeTest.cpp includes OpulenZ.cpp), so the generated
		# plugin_export.h must take its static branch: its consumer branch is
		# __declspec(dllimport) on Windows, and defining those symbols is ill-formed
		# (cluster ci-37a5915744248d92, hosted windows-arm64 run 46145610160).
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			PLUGIN_NAME=opulenz
			PLUGIN_STATIC_DEFINE)
		if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
			# adplug's mididata.h defines a static table the plugin does not
			# use; the plugin's own build does not treat that as an error.
			target_compile_options(${LMMS_TEST_NAME} PRIVATE -Wno-unused-variable)
		endif()
		add_dependencies(${LMMS_TEST_NAME} opulenz)
	endif()
	if(LMMS_TEST_NAME STREQUAL "CompressorVisualizerTest")
		# Cluster new-p15-300: the regression reads the compressor's header to check that the
		# visualizer state the control dialog and the audio thread share is published
		# (atomic) instead of shared. Only the header is needed - the plugin stays a module.
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/Compressor)
	endif()
	if(LMMS_TEST_NAME STREQUAL "HistoricalBufferResizeTest"
		OR LMMS_TEST_NAME STREQUAL "HistoricalBufferEmptyTest"
		OR LMMS_TEST_NAME STREQUAL "SfzEQPoolExhaustionTest"
		OR LMMS_TEST_NAME STREQUAL "SfzFlexEnvelopeZeroStageTest"
		OR LMMS_TEST_NAME STREQUAL "SfzCompressorStereoLinkTest"
		OR LMMS_TEST_NAME STREQUAL "SfzGateStereoLinkTest")
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/SfzPlayer/sfizz/src/sfizz
			${CMAKE_SOURCE_DIR}/plugins/SfzPlayer/sfizz/src
			${CMAKE_SOURCE_DIR}/plugins/SfzPlayer/sfizz/external/abseil-cpp
			${CMAKE_SOURCE_DIR}/plugins/SfzPlayer/sfizz/external/simde)
		target_link_libraries(${LMMS_TEST_NAME} PRIVATE sfzplayer_sfizz)
	endif()
	if(LMMS_TEST_NAME STREQUAL "SfzPlayerTest")
		# Cluster ci-d2bfae2f2ab57bfb: this test compiles the vendored Abseil internal header that backs its
		# state-saver regression, so its nested `absl/...` includes must resolve inside the same vendored tree.
		# Without this root a host Abseil masked the hole on Linux and windows-arm64 (which has none) stopped
		# at "absl/meta/type_traits.h file not found". The test's static_assert then fails the build whenever
		# a host Abseil is selected. Same include root as the sfizz white-box tests above.
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/SfzPlayer/sfizz/external/abseil-cpp)
	endif()
	if(LMMS_TEST_NAME STREQUAL "CollabUntrackedEditTest")
		# cluster new-p8-290-port: the seam this regression reads (CollabSession::pendingResyncReasonForTest) exists
		# only in a test build, the same way lmmsobjs itself gets LMMS_TESTING when BUILD_TESTING is on.
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE LMMS_TESTING)
	endif()
	if(LMMS_TEST_NAME STREQUAL "ReverbSCBaseTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/plugins/ReverbSC/base.c)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/plugins/ReverbSC)
	endif()
	if(LMMS_TEST_NAME STREQUAL "EqCurveTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE "${CMAKE_SOURCE_DIR}/plugins/Eq/EqCurve.cpp")
		target_include_directories(${LMMS_TEST_NAME} PRIVATE "${CMAKE_SOURCE_DIR}/plugins/Eq")
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE PLUGIN_NAME=Eq)
	endif()
	if(LMMS_TEST_NAME STREQUAL "LadspaPortDialogTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/LadspaBrowser/LadspaPortDialog.cpp
			${CMAKE_SOURCE_DIR}/plugins/LadspaBrowser/LadspaPortDialog.h)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/LadspaBrowser)
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			"LADSPA_PORT_DIALOG_FIXTURE_DIR=\"$<TARGET_FILE_DIR:SampleRateDependentLadspa>\""
			"LADSPA_PORT_DIALOG_FIXTURE_FILE=\"$<TARGET_FILE_NAME:SampleRateDependentLadspa>\"")
		add_dependencies(${LMMS_TEST_NAME} SampleRateDependentLadspa)
	endif()
	if(LMMS_TEST_NAME STREQUAL "LadspaDescriptionTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/LadspaBrowser/LadspaDescription.cpp
			${CMAKE_SOURCE_DIR}/plugins/LadspaBrowser/LadspaDescription.h)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/LadspaBrowser)
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			"LADSPA_DESCRIPTION_FIXTURE_DIR=\"$<TARGET_FILE_DIR:SampleRateDependentLadspa>\""
			"LADSPA_DESCRIPTION_FIXTURE_FILE=\"$<TARGET_FILE_NAME:SampleRateDependentLadspa>\"")
		add_dependencies(${LMMS_TEST_NAME} SampleRateDependentLadspa)
	endif()
	# cluster new-p15-95: LadspaGlobalLinkTest compiles the LADSPA plug-in's control
	# model into the test (the SlicerT plug-in tests' shape), so the global stereo link
	# the test drives is the shipping one. LMMS_TESTING is the define that compiles the
	# control model's test seam (the visitor the link reports the ports it walks to) in;
	# the shipping plug-in is built without it and keeps the plain path.
	if(LMMS_TEST_NAME STREQUAL "LadspaGlobalLinkTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/LadspaEffect/LadspaControls.cpp
			${CMAKE_SOURCE_DIR}/plugins/LadspaEffect/LadspaControls.h
			${CMAKE_SOURCE_DIR}/plugins/LadspaEffect/LadspaMatrixControlDialog.cpp
			${CMAKE_SOURCE_DIR}/plugins/LadspaEffect/LadspaMatrixControlDialog.h
			${CMAKE_SOURCE_DIR}/plugins/LadspaEffect/LadspaWidgetFactory.cpp
			${CMAKE_SOURCE_DIR}/plugins/LadspaEffect/LadspaWidgetFactory.h)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/LadspaEffect)
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE LMMS_TESTING PLUGIN_NAME=ladspaeffect)
	endif()
	if(LMMS_TEST_NAME STREQUAL "FilterPoolTest")
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/SfzPlayer/sfizz/external/simde)
		target_link_libraries(${LMMS_TEST_NAME} PRIVATE sfzplayer_sfizz)
	endif()
	add_test(NAME ${LMMS_TEST_NAME} COMMAND ${LMMS_TEST_NAME})
	if(LMMS_TEST_NAME STREQUAL "AudioOssDeviceConfigTest")
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	endif()
	if(LMMS_TEST_NAME STREQUAL "SfizzLeakDetectorTest")
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	endif()
	lmms_link_allocation_probe(${LMMS_TEST_NAME} "${CMAKE_CURRENT_SOURCE_DIR}/${LMMS_TEST_SRC}")
	if(LMMS_TEST_NAME STREQUAL "EqCurveTest")
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	endif()
	if(LMMS_TEST_NAME STREQUAL "OpulenZLifetimeTest")
		# The test drives the real engine (it creates a track and an instrument),
		# so it needs the headless Qt platform like the other engine tests.
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	endif()
	if(LMMS_TEST_NAME STREQUAL "RnnoiseDenoiserEffectTest")
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	endif()
	# cluster new-p9-543: the test compiles the shipping WASM control dialog; the controls'
	# hosting half is supplied by the test (see the test's header), so no wasmtime is needed.
	if(LMMS_TEST_NAME STREQUAL "WasmEffectControlDialogLifetimeTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/WasmEffect/WasmEffectControlDialog.cpp
			${CMAKE_SOURCE_DIR}/plugins/WasmEffect/WasmEffectControlDialog.h
			${CMAKE_SOURCE_DIR}/plugins/WasmEffect/WasmEffectControls.h)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/WasmEffect)
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE LMMS_TESTING)
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	endif()
	if(LMMS_TEST_NAME STREQUAL "VstSubPluginFeaturesTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/VstEffect/VstSubPluginFeatures.cpp)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/VstEffect)
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES TIMEOUT 10)
	endif()
	if(LMMS_TEST_NAME STREQUAL "LadspaPortDialogTest")
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	endif()
	if(LMMS_TEST_NAME STREQUAL "LadspaDescriptionTest")
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	endif()
	if(LMMS_TEST_NAME STREQUAL "DpiHelperTest")
		# cluster 5054: a 2x display without hardware; Qt folds QT_SCALE_FACTOR into the
		# screen device pixel ratio every widget geometry call is measured against.
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=2")
	endif()
	# BUGS_FOUND 11.23: on the hosted msvc-x64 runner the 300+ test executables' linker PDBs filled the
	# build drive (run 36802800273: LNK1201 writing SessionSceneFollowTest.pdb). Tests link without a
	# PDB under MSVC; zene.exe and the plugins keep theirs, so packages and crash symbols are unchanged.
	if(MSVC)
		target_link_options(${LMMS_TEST_NAME} PRIVATE /DEBUG:NONE)
	endif()
	# Every in-process command test holds each reply to its declared resultSchema too
	# (include/ControlResultCheck.h): they call the registry directly, so the socket
	# harness's setting never reached them. ENVIRONMENT_MODIFICATION leaves each test's
	# own ENVIRONMENT property alone.
	if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.22)
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES
			ENVIRONMENT_MODIFICATION "ZENE_CONTROL_CHECK_RESULTS=set:1")
	endif()

	# TODO CMake 3.12: Propagate usage requirements by linking to lmmsobjs
	target_include_directories(${LMMS_TEST_NAME} PRIVATE $<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>)
	if(LMMS_TEST_NAME STREQUAL "CarlaMidiHandoffTest" OR LMMS_TEST_NAME STREQUAL "CarlaMidiHandoffOrderTest")
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			"${CMAKE_SOURCE_DIR}/plugins/CarlaBase"
			"${CMAKE_SOURCE_DIR}/plugins/CarlaBase/carla/source/includes"
			"${CMAKE_SOURCE_DIR}/plugins/CarlaBase/CarlaConfig"
		)
	endif()
	if(LMMS_TEST_NAME STREQUAL "CarlaRenderBuffersTest")
		target_include_directories(${LMMS_TEST_NAME} PRIVATE "${CMAKE_SOURCE_DIR}/plugins/CarlaBase")
	endif()
	if(LMMS_TEST_NAME STREQUAL "MidiHandoffQueueTest")
		# The structural test of pop() reads the header text.
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			MIDI_HANDOFF_QUEUE_HEADER="${CMAKE_SOURCE_DIR}/include/MidiHandoffQueue.h")
	endif()
	if(LMMS_TEST_NAME STREQUAL "MidiReconnectTest")
		target_include_directories(${LMMS_TEST_NAME} PRIVATE "${CMAKE_SOURCE_DIR}/src/core")
	endif()
	if(LMMS_TEST_NAME STREQUAL "Sf2PlayerRealtimeTest" OR LMMS_TEST_NAME STREQUAL "Sf2PlayerNoteOffTest")
		# The product's own SF2 player module: the test loads it and drives the
		# instrument through the plugin's public interface, so the allocation
		# count covers the code the product ships. Without FluidSynth the module
		# does not exist, and the test says so instead of failing.
		if(TARGET sf2player)
			target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
				SF2PLAYER_MODULE="$<TARGET_FILE:sf2player>")
			add_dependencies(${LMMS_TEST_NAME} sf2player)
			# The test inspects the synth the player owns (its tuning and the
			# settings it was built with), so it links FluidSynth itself.
			target_link_libraries(${LMMS_TEST_NAME} PRIVATE fluidsynth)
			target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
				SF2_TEST_SOUNDFONT="${CMAKE_SOURCE_DIR}/plugins/LadspaEffect/calf/veal/sf2/Hum.sf2")
		else()
			target_compile_definitions(${LMMS_TEST_NAME} PRIVATE SF2PLAYER_MODULE="")
		endif()
		# The loaded module resolves the host's engine classes at load time, so
		# the test executable has to export them (the granular shifter test does
		# the same).
		set_target_properties(${LMMS_TEST_NAME} PROPERTIES ENABLE_EXPORTS ON)
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	endif()
	if(LMMS_TEST_NAME STREQUAL "Sf2PlayerNoteVoiceTest")
		# Cluster new-p9-456: the test drives the product's own SF2 player module
		# with a SoundFont it builds itself, then reads the note's voices back
		# through FluidSynth's own API - so it loads the module (which exists only
		# where FluidSynth is) and links FluidSynth itself.
		if(TARGET sf2player)
			target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
				SF2PLAYER_MODULE="$<TARGET_FILE:sf2player>")
			add_dependencies(${LMMS_TEST_NAME} sf2player)
			target_link_libraries(${LMMS_TEST_NAME} PRIVATE fluidsynth)
		else()
			target_compile_definitions(${LMMS_TEST_NAME} PRIVATE SF2PLAYER_MODULE="")
		endif()
		set_target_properties(${LMMS_TEST_NAME} PROPERTIES ENABLE_EXPORTS ON)
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	endif()

	target_static_libraries("${LMMS_TEST_NAME}" PRIVATE lmmsobjs)
	if(LMMS_TEST_NAME STREQUAL "StereoDelay")
		target_sources(StereoDelay PRIVATE "${CMAKE_SOURCE_DIR}/plugins/Delay/StereoDelay.cpp")
		target_include_directories(StereoDelay PRIVATE "${CMAKE_SOURCE_DIR}/plugins/Delay")
	endif()
	target_link_libraries(${LMMS_TEST_NAME} PRIVATE
		${QT_LIBRARIES}
		${QT_QTTEST_LIBRARY}
	)
	# OversamplingHelpers.h coverage in this DSP test needs hiir's include path.
	if(LMMS_TEST_NAME STREQUAL "AudioResamplerRatioTest")
		target_link_libraries(${LMMS_TEST_NAME} PRIVATE hiir)
	endif()
	if(LMMS_TEST_NAME STREQUAL "SfzSimdHelperAlignmentTest")
		target_link_libraries(${LMMS_TEST_NAME} PRIVATE sfzplayer_sfizz)
	endif()
	if(LMMS_TEST_NAME STREQUAL "SfzFilterEqDescriptionTest")
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/SfzPlayer/sfizz/src/sfizz
			${CMAKE_SOURCE_DIR}/plugins/SfzPlayer/sfizz/src
			${CMAKE_SOURCE_DIR}/plugins/SfzPlayer/sfizz/external/abseil-cpp
			${CMAKE_SOURCE_DIR}/plugins/SfzPlayer/sfizz/external/simde)
		target_link_libraries(${LMMS_TEST_NAME} PRIVATE sfzplayer_sfizz)
		# cluster new-p21-160: the default-initializer regression reads the description headers by
		# their compiled-in source root, the shape MidiWinMMShortMessageTest established.
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			ZENE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
	endif()
	if(LMMS_TEST_NAME STREQUAL "VstEffectControlsTest")
		# vsteffect's resource source is generated in the plug-in's build directory; without
		# CMP0118 the GENERATED mark is per-directory, so a fresh configure of THIS directory
		# would refuse a file that does not exist yet. add_dependencies below orders its build.
		set_source_files_properties("${CMAKE_BINARY_DIR}/plugins/VstEffect/qrc_vsteffect.cpp"
			PROPERTIES GENERATED TRUE)
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/VstEffect/VstEffectControls.cpp
			${CMAKE_SOURCE_DIR}/plugins/VstEffect/VstEffectControlDialog.cpp
			${CMAKE_BINARY_DIR}/plugins/VstEffect/qrc_vsteffect.cpp)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			$<TARGET_PROPERTY:vsteffect,INCLUDE_DIRECTORIES>)
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			$<TARGET_PROPERTY:vsteffect,COMPILE_DEFINITIONS>)
		target_link_libraries(${LMMS_TEST_NAME} PRIVATE vstbase)
		add_dependencies(${LMMS_TEST_NAME} vsteffect)
	endif()
	if(LMMS_TEST_NAME STREQUAL "DeviceDspTest")
		target_link_libraries(${LMMS_TEST_NAME} PRIVATE hiir)
		# Cluster 409: the test compiles the convolution kernel into its binary (with the FFTW
		# calls interposed), and the kernel's plan lifetime now lives in the scope that takes
		# the engine's model-change guard - so the scope's translation unit comes with it.
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/ConvolutionReverb/ConvolutionFftw.cpp
			${CMAKE_SOURCE_DIR}/plugins/ConvolutionReverb/ConvolutionFftw.h
		)
	endif()
	# Q050-088: these load the build's console module (DeviceDspTest skipped its console cases when a targeted
	# build had not built it).
	if(LMMS_TEST_NAME STREQUAL "DeviceDspTest" OR LMMS_TEST_NAME STREQUAL "ConsoleStripTest")
		add_dependencies(${LMMS_TEST_NAME} console)
	endif()
	# The strip-features GUI test (MixerStripFeaturesTest) drives a Console's own controls too.
	if(LMMS_TEST_NAME STREQUAL "MixerStripFeaturesTest")
		add_dependencies(MixerStripFeaturesTest console)
	endif()

	# ThreadPoolTest interposes pthread_create to inject a deterministic startup
	# failure after one worker has started; the symbol must be exported to bind.
	if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND LMMS_TEST_NAME STREQUAL "ThreadPoolTest")
		set_target_properties(${LMMS_TEST_NAME} PROPERTIES ENABLE_EXPORTS ON)
		target_link_libraries(${LMMS_TEST_NAME} PRIVATE ${CMAKE_DL_LIBS})
	endif()

	# Q050-167: AudioWorkerWakeTest warms the wake on the MAIN thread with no worker parked,
	# then interposes pthread_mutex_lock to prove the render-side post takes no mutex - the
	# same shape and the same symbol export as ThreadPoolTest above. It also reads the two
	# wake functions from the tree the binary was built from, for the platforms whose libSystem
	# calls an executable cannot interpose.
	if(LMMS_TEST_NAME STREQUAL "AudioWorkerWakeTest")
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE ZENE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
		if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
			set_target_properties(${LMMS_TEST_NAME} PROPERTIES ENABLE_EXPORTS ON)
			target_link_libraries(${LMMS_TEST_NAME} PRIVATE ${CMAKE_DL_LIBS})
		endif()
	endif()

	# cluster new-p16-315: the seed-contract regression reads the header, the command
	# description and the two documents that restate the promise by their compiled-in
	# source root, the shape MidiWinMMShortMessageTest established.
	if(LMMS_TEST_NAME STREQUAL "ChordProgressionTest")
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			ZENE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
	endif()

	target_compile_features(${LMMS_TEST_NAME} PRIVATE cxx_std_20)
	if(LMMS_TEST_NAME STREQUAL "RevisionTimelineGitTimeoutTest")
		# The seam it drives (cluster 5291) lives in the timeline's git half,
		# a src/core header no include/ header names.
		target_include_directories(${LMMS_TEST_NAME} PRIVATE "${CMAKE_SOURCE_DIR}/src/core")
	endif()
	if(LMMS_TEST_NAME STREQUAL "PatmanLoadTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/Patman/Patman.cpp
			${CMAKE_SOURCE_DIR}/plugins/Patman/Patman.h
		)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/Patman
			${CMAKE_BINARY_DIR}/plugins/Patman
		)
		# The plug-in's own PLUGIN_EXPORT definitions are compiled in here, so the generated
		# export header must take its static branch (Windows: dllimport is not definable).
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE PLUGIN_STATIC_DEFINE PLUGIN_NAME=patman)
		add_dependencies(${LMMS_TEST_NAME} patman)
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	endif()
	if(LMMS_TEST_NAME STREQUAL "MalletsInstrumentViewTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/Stk/Mallets/Mallets.cpp
			${CMAKE_SOURCE_DIR}/plugins/Stk/Mallets/Mallets.h
		)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/Stk/Mallets
			${CMAKE_BINARY_DIR}/plugins/Stk/Mallets
		)
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			PLUGIN_STATIC_DEFINE
			PLUGIN_NAME=malletsstk
			MALLETS_TEST_STK_DIR="${STK_RAWWAVE_ROOT}"
			MALLETS_TEST_PLUGIN_DIR="${CMAKE_SOURCE_DIR}/plugins/Stk/Mallets")
		target_link_libraries(${LMMS_TEST_NAME} PRIVATE unofficial::libstk::libstk)
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	endif()
	target_compile_definitions(${LMMS_TEST_NAME} PRIVATE LMMS_TESTING)
	if(LMMS_TEST_NAME STREQUAL "ControlRenderOutputPathTest" OR LMMS_TEST_NAME STREQUAL "LinkAudioStreamTest"
		OR LMMS_TEST_NAME STREQUAL "ControlOscServerTest" OR LMMS_TEST_NAME STREQUAL "ControllerScriptTest")
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE ZENE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
	endif()
	if(LMMS_TEST_NAME STREQUAL "AutomationModesTest")
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			AUTOMATION_CACHE_SOURCE_FILE="${CMAKE_SOURCE_DIR}/src/core/Song.cpp")
	endif()
	lmms_add_coverage(${LMMS_TEST_NAME})
	# Lua scripting examples live in the source tree; tests run from build/tests.
	target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
		LUA_SCRIPT_DIR="${CMAKE_SOURCE_DIR}/data/scripts")
	# Lua scripting API version, from the same top-level CMakeLists.txt variables
	# src/CMakeLists.txt passes to lmmsobjs. Deliberate duplication of the
	# definition, not of the value: ScriptStabilisationTest compares what the
	# engine reports (compiled in lmmsobjs) against what this test binary was
	# compiled with, so a version hardcoded in either translation unit fails.
	target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
		ZENE_LUA_API_VERSION_MAJOR=${ZENE_LUA_API_VERSION_MAJOR}
		ZENE_LUA_API_VERSION_MINOR=${ZENE_LUA_API_VERSION_MINOR}
		ZENE_LUA_API_VERSION_PATCH=${ZENE_LUA_API_VERSION_PATCH})
	# Test fixtures (stub ONNX model) and the reference CLI path.
	target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
		LMMS_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
	# Qt's QT_TESTCASE_SOURCEDIR is only supplied by Qt's own test build system (and is
	# nullptr on Qt 6 otherwise). Tests that read source-tree files (Lv2StateTest,
	# PluginPortsMigrationTest) need it; tests/ lets ../plugins and data/ resolve.
	target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
		QT_TESTCASE_SOURCEDIR="${CMAKE_CURRENT_SOURCE_DIR}")
	# The A16 contract table's histogram is a SELF-CHECKING derivation (board card
	# #677): ReversibilityContractTest::theTableHistogramIsTheDocumentedOne() reads
	# the ONE published figure straight out of the release notes and fails when the
	# table and it disagree, so neither can go stale alone. The path is passed the
	# same way LMMS_TEST_DATA_DIR is; the test runs from build/tests, so it must be
	# absolute. No other test target gets it.
	if(LMMS_TEST_NAME STREQUAL "ReversibilityContractTest")
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			A16_HISTOGRAM_DOC="${CMAKE_SOURCE_DIR}/docs/RELEASE-NOTES-v0.3.0-alpha.md")
	endif()
	# The ARCH-4 namespace registry's compatibility table names five GUI-owned
	# sections, and those names are the GUI classes' own nodeName() literals. The
	# test extracts them from the headers so the table cannot drift from the tree
	# unnoticed; it runs from build/tests, so the path is passed absolutely and
	# only to this target.
	if(LMMS_TEST_NAME STREQUAL "NamespaceRegistryTest")
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			ZENE_ARCH4_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
	endif()
	if(LMMS_TEST_NAME STREQUAL "AuParameterHandoffTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/AuEffect/AuParameter.cpp
			${CMAKE_SOURCE_DIR}/plugins/AuEffect/AuParameter.h)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/plugins/AuEffect)
	endif()
	if(LMMS_TEST_NAME STREQUAL "SlicerTWaveformTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/SlicerT/SlicerT.cpp
			${CMAKE_SOURCE_DIR}/plugins/SlicerT/SlicerT.h
			${CMAKE_SOURCE_DIR}/plugins/SlicerT/SlicerTView.cpp
			${CMAKE_SOURCE_DIR}/plugins/SlicerT/SlicerTView.h
			${CMAKE_SOURCE_DIR}/plugins/SlicerT/SlicerTWaveform.cpp
			${CMAKE_SOURCE_DIR}/plugins/SlicerT/SlicerTWaveform.h)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/SlicerT ${CMAKE_BINARY_DIR}/plugins/SlicerT ${FFTW3F_INCLUDE_DIRS})
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE PLUGIN_NAME=slicert slicert_EXPORTS)
		target_link_libraries(${LMMS_TEST_NAME} PRIVATE ${FFTW3F_LIBRARIES} SampleRate::samplerate)
	endif()
	# cluster new-p10-378: slice detection normalizes by the peak magnitude. The plug-in's own
	# findSlices() is compiled into the test (the SlicerTWaveformTest shape), so the detection the
	# test measures is the shipping one, with its FFTW plan and its 512-frame window.
	if(LMMS_TEST_NAME STREQUAL "SlicerTSliceDetectionTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/SlicerT/SlicerT.cpp
			${CMAKE_SOURCE_DIR}/plugins/SlicerT/SlicerT.h
			${CMAKE_SOURCE_DIR}/plugins/SlicerT/SlicerTView.cpp
			${CMAKE_SOURCE_DIR}/plugins/SlicerT/SlicerTView.h
			${CMAKE_SOURCE_DIR}/plugins/SlicerT/SlicerTWaveform.cpp
			${CMAKE_SOURCE_DIR}/plugins/SlicerT/SlicerTWaveform.h)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/SlicerT ${CMAKE_BINARY_DIR}/plugins/SlicerT ${FFTW3F_INCLUDE_DIRS})
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE PLUGIN_NAME=slicert slicert_EXPORTS)
		target_link_libraries(${LMMS_TEST_NAME} PRIVATE ${FFTW3F_LIBRARIES} SampleRate::samplerate)
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	endif()
	# new-p12-252: the SlicerT playhead coherence regression compiles the plug-in's own sources in
	# (the SlicerTSliceDetectionTest shape) with LMMS_TESTING, so the playhead publish hook between
	# the value stores is present in this binary and absent from the shipped plug-in module.
	if(LMMS_TEST_NAME STREQUAL "SlicerTPlayheadSnapshotTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/SlicerT/SlicerT.cpp
			${CMAKE_SOURCE_DIR}/plugins/SlicerT/SlicerT.h
			${CMAKE_SOURCE_DIR}/plugins/SlicerT/SlicerTView.cpp
			${CMAKE_SOURCE_DIR}/plugins/SlicerT/SlicerTView.h
			${CMAKE_SOURCE_DIR}/plugins/SlicerT/SlicerTWaveform.cpp
			${CMAKE_SOURCE_DIR}/plugins/SlicerT/SlicerTWaveform.h)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/SlicerT ${CMAKE_BINARY_DIR}/plugins/SlicerT ${FFTW3F_INCLUDE_DIRS})
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE PLUGIN_NAME=slicert slicert_EXPORTS LMMS_TESTING)
		target_link_libraries(${LMMS_TEST_NAME} PRIVATE ${FFTW3F_LIBRARIES} SampleRate::samplerate)
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	endif()
	# BitInvader is a plug-in module, so the test compiles the product's own note code in.
	# Its generated plugin_export.h (PLUGIN_EXPORT) sits beside the plug-in's build output.
	if(LMMS_TEST_NAME STREQUAL "BitInvaderAllocationTest" OR LMMS_TEST_NAME STREQUAL "BitInvaderLoadSettingsTest" OR LMMS_TEST_NAME STREQUAL "BitInvaderViewLengthTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/BitInvader/BitInvader.cpp
			${CMAKE_SOURCE_DIR}/plugins/BitInvader/BitInvader.h)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/BitInvader ${CMAKE_BINARY_DIR}/plugins/BitInvader)
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE PLUGIN_STATIC_DEFINE PLUGIN_NAME=bitinvader)
	endif()
	# cluster new-p9-530-port: XpressiveExpressionHandoffTest compiles the plug-in's own
	# sources into the test (the Vibed/BitInvader shape), so the note-start path that reads
	# the output expression is the shipping one. The plug-in's generated plugin_export.h sits
	# beside its build output, and ExprSynth.cpp needs the same exprtk configuration the
	# plug-in target compiles it with.
	if(LMMS_TEST_NAME STREQUAL "XpressiveExpressionHandoffTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/Xpressive/Xpressive.cpp
			${CMAKE_SOURCE_DIR}/plugins/Xpressive/Xpressive.h
			${CMAKE_SOURCE_DIR}/plugins/Xpressive/ExprSynth.cpp
			${CMAKE_SOURCE_DIR}/plugins/Xpressive/ExprSynth.h)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/Xpressive ${CMAKE_BINARY_DIR}/plugins/Xpressive)
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			PLUGIN_STATIC_DEFINE PLUGIN_NAME=xpressive
			exprtk_disable_sc_andor
			exprtk_disable_return_statement
			exprtk_disable_break_continue
			exprtk_disable_comments
			exprtk_disable_string_capabilities
			exprtk_disable_rtl_io_file
			exprtk_disable_rtl_vecops)
		target_link_libraries(${LMMS_TEST_NAME} PRIVATE exprtk)
		if(MSVC)
			target_compile_options(${LMMS_TEST_NAME} PRIVATE /bigobj)
		elseif(LMMS_BUILD_WIN32 OR LMMS_BUILD_CYGWIN)
			target_compile_options(${LMMS_TEST_NAME} PRIVATE -Wa,-mbig-obj)
		endif()
		add_dependencies(${LMMS_TEST_NAME} xpressive)
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	endif()
	# cluster new-p16-228: the Sfxr pitch-bound regression compiles the plug-in's own note path
	# into the test (the Watsyn/Vestige shape), so the period it measures is the shipping one.
	# Sfxr's view lives in the same source file and reads the plug-in's artwork, which is
	# generated in its build directory; without CMP0118 the GENERATED mark is per-directory, so a
	# fresh configure of THIS directory would refuse a file that does not exist yet.
	# add_dependencies below orders its build.
	if(LMMS_TEST_NAME STREQUAL "SfxrPitchBoundTest")
		set_source_files_properties("${CMAKE_BINARY_DIR}/plugins/Sfxr/qrc_sfxr.cpp"
			PROPERTIES GENERATED TRUE)
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/Sfxr/Sfxr.cpp
			${CMAKE_SOURCE_DIR}/plugins/Sfxr/Sfxr.h
			${CMAKE_BINARY_DIR}/plugins/Sfxr/qrc_sfxr.cpp)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/Sfxr ${CMAKE_BINARY_DIR}/plugins/Sfxr)
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE PLUGIN_STATIC_DEFINE PLUGIN_NAME=sfxr)
		add_dependencies(${LMMS_TEST_NAME} sfxr)
	endif()
	# cluster new-p17-203: the Watsyn wavetable-snapshot regression compiles the plug-in's
	# own sources into the test (the SlicerT/Vibed/BitInvader shape), so the note path under
	# test is the shipping one and the staging tables a graph edit rewrites are reachable.
	if(LMMS_TEST_NAME STREQUAL "WatsynWaveSnapshotTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/Watsyn/Watsyn.cpp
			${CMAKE_SOURCE_DIR}/plugins/Watsyn/Watsyn.h)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/Watsyn ${CMAKE_BINARY_DIR}/plugins/Watsyn)
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE PLUGIN_NAME=watsyn watsyn_EXPORTS)
		target_link_libraries(${LMMS_TEST_NAME} PRIVATE SampleRate::samplerate)
	endif()
	IF(LMMS_HAVE_STEM_SPLIT)
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			LMMS_STEM_CLI_DEFAULT="${CMAKE_SOURCE_DIR}/tools/stem_split_cli.py")
	ENDIF()

	# ScriptEngineTest loads a real instrument plugin (tripleoscillator) from the
	# build tree to prove the Lua Instrument binding (spec G4). Plugin modules
	# resolve LMMS core symbols from the host process at load time, so the test
	# binary must export its symbols exactly like the zene executable does.
	# Tests that need the build tree's plugin modules (they resolve LMMS core
	# symbols from the host process at load time, exactly like the zene
	# executable) get ENABLE_EXPORTS and the plugin directory. ScriptEngineTest
	# does it for the Lua Instrument binding; ControlDeviceCatalogueTest does it
	# so PluginFactory discovers lv2effect/lv2instrument and the LV2 half of the
	# device catalogue is real rather than empty.  PluginScanCacheTest drives the
	# scan cache against a copy of the built tripleoscillator module;
	# ReversibilityContractTest/ReversibilityUndoTest load the real binary's
	# plugins to prove the A16 inverses (#623). ControlAutomationScriptTest needs
	# them so the automation-mode commands have a real parameter to drive: the
	# no-destruction proof (feature-list rows 10 and 63, board task #647) rides an
	# instrument parameter through plugin.param_set, and without the modules the
	# song's track holds a parameterless DummyInstrument.
	if(LMMS_TEST_NAME STREQUAL "ScriptEngineTest" OR LMMS_TEST_NAME STREQUAL "PluginScanCacheTest"
		OR LMMS_TEST_NAME STREQUAL "PluginScanWorkerTest"
		OR LMMS_TEST_NAME STREQUAL "ControlDeviceCatalogueTest"
		OR LMMS_TEST_NAME STREQUAL "ReceiverEffectTest"
		OR LMMS_TEST_NAME STREQUAL "ScriptMemoryBudgetTest"
		OR LMMS_TEST_NAME STREQUAL "ReversibilityContractTest"
		OR LMMS_TEST_NAME STREQUAL "ReversibilityUndoTest"
		OR LMMS_TEST_NAME STREQUAL "ReversibilityUndoDeviceTest"
		OR LMMS_TEST_NAME STREQUAL "ControlAutomationScriptTest"
		OR LMMS_TEST_NAME STREQUAL "ControlAutomationModesTest"
		# The automation-mode context menu is driven against a real instrument's parameter.
		OR LMMS_TEST_NAME STREQUAL "AutomationModeMenuTest"
		# The automation editor's keys move a point of one real instrument's parameter.
		OR LMMS_TEST_NAME STREQUAL "AutomationEditorEditingTest"
		OR LMMS_TEST_NAME STREQUAL "TrackAddRoutingTest"
		# Q050-283.2: track.set_role loads a real instrument into a neutral row.
		OR LMMS_TEST_NAME STREQUAL "HybridTrackInstrumentRoleTest"
		OR LMMS_TEST_NAME STREQUAL "HybridTrackRoleGuiTest"
		OR LMMS_TEST_NAME STREQUAL "MidiCompLaneGuiTest"
		OR LMMS_TEST_NAME STREQUAL "TrackRouteDropTest"
		OR LMMS_TEST_NAME STREQUAL "ControlChainPresetTest"
		# The track menu's chain presets save and apply a chain holding one real effect.
		OR LMMS_TEST_NAME STREQUAL "ChainPresetMenuTest"
		# Q050-331: preset bindings ride a real instrument's and a real effect's parameters.
		OR LMMS_TEST_NAME STREQUAL "PresetBindingsTest"
		OR LMMS_TEST_NAME STREQUAL "PresetBindingsGuiTest"
		# The modulators panel binds a parameter of one real effect.
		OR LMMS_TEST_NAME STREQUAL "ModulatorPanelTest"
		# The Device panel draws one real effect's card and the modulator driving it.
		OR LMMS_TEST_NAME STREQUAL "DevicePanelTest"
		# The rack's "Add effect" adds one real effect from the device picker.
		OR LMMS_TEST_NAME STREQUAL "EffectRackAddTest"
		# cluster gui-1129: the Inspector's "Add Insert..." loads one real effect from the device picker.
		OR LMMS_TEST_NAME STREQUAL "InspectorChannelRoutingTest"
		OR LMMS_TEST_NAME STREQUAL "InspectorAddInsertCaptureTest"
		# The canvas adds one real effect (amplifier) through the device picker's hook.
		OR LMMS_TEST_NAME STREQUAL "PatcherCanvasTest"
		# The compatibility probe loads whatever third-party plug-in it is given through the build's hosting modules.
		OR LMMS_TEST_NAME STREQUAL "PluginCompatEditorProbe"
		# The Gate / Modulation / Receiver dialogs are built over one real effect each.
		OR LMMS_TEST_NAME STREQUAL "PluginControlDialogsTest"
		# The device menu acts on real amplifier, recorder and convolution reverb effects.
		OR LMMS_TEST_NAME STREQUAL "EffectDeviceMenuTest"
		OR LMMS_TEST_NAME STREQUAL "EffectDeviceMenuToggleTest"
		OR LMMS_TEST_NAME STREQUAL "EffectPickerOrganiserTest"
		# cluster new-p15-146: the instrument browser's rows come from the build's instrument modules.
		OR LMMS_TEST_NAME STREQUAL "PluginBrowserMenuLifetimeTest"
		OR LMMS_TEST_NAME STREQUAL "PluginNativeEditorTest"
		OR LMMS_TEST_NAME STREQUAL "PluginGestureUndoTest"
		# Q050-491: plugin.list and plugin.load reach the build's aueffect / auinstrument modules (macOS).
		OR LMMS_TEST_NAME STREQUAL "AuHostingTest"
		# Q050-481.1: the carlavst2 module hosts the VST2 fixture; the device card's swap starts from tripleoscillator.
		OR LMMS_TEST_NAME STREQUAL "CarlaVst2HostingTest"
		# Q050-481.2: carlavst2effect hosts the VST2 test effect, carlavst2 the instrument that feeds it.
		OR LMMS_TEST_NAME STREQUAL "CarlaVst2EffectHostingTest"
		OR LMMS_TEST_NAME STREQUAL "CarlaVst2EffectExportTest"
		OR LMMS_TEST_NAME STREQUAL "LegacyVst2ProjectTest"
		OR LMMS_TEST_NAME STREQUAL "ReferenceProjectPanelTest"
		# The LV2 state round trip loads the host's real LV2 effects.
		OR LMMS_TEST_NAME STREQUAL "Lv2StateTest"
		# cluster new-p14-156: the MIDI handoff test loads the host's real LV2 instrument fixture.
		OR LMMS_TEST_NAME STREQUAL "Lv2MidiHandoffTest"
		# The rack menu binds a macro to a parameter of one real effect.
		OR LMMS_TEST_NAME STREQUAL "RackMenuTest"
		# Q050-055.2: the keys load a real effect and a real instrument.
		OR LMMS_TEST_NAME STREQUAL "PluginShortcutsTest"
		# The effect Hosting submenu reads a real effect's oop.get_state entry.
		OR LMMS_TEST_NAME STREQUAL "EffectHostingMenuTest"
		# Board card #712: SessionTuningTest's proof slot needs tracks with a
		# REAL instrument (revtest::addInstrumentTrack -> plugin.load) so both
		# sounding notes go through the engine's own render path - the same
		# reason ReversibilityUndoTest is on this list.
		OR LMMS_TEST_NAME STREQUAL "SessionTuningTest"
		# Board card #597: SessionPlaybackRenderTest's proof is that a launched
		# session slot holding a pattern makes a silent arrangement SOUND, so it
		# needs a real instrument in the pattern store - the same requirement, for
		# the same reason, as SessionTuningTest above.
		OR LMMS_TEST_NAME STREQUAL "SessionPlaybackRenderTest"
		# Q050-074.1: three real tripleoscillator tracks render the synthesis loads it measures.
		OR LMMS_TEST_NAME STREQUAL "TrackSynthesisLoadTest"
		OR LMMS_TEST_NAME STREQUAL "SessionTransitionsTest"
		# The hosting test loads the build's own plugin modules to get devices with
		# real plugin keys (and, where they exist, the ZynAddSubFx module and its
		# client - see the OUTOFPROC_ZYN_* definitions below).
		OR LMMS_TEST_NAME STREQUAL "OutOfProcessHostTest"
		OR LMMS_TEST_NAME STREQUAL "OutOfProcessHostClientLoopTest"
		# 0.5.0 L05: slicing to a sampler track loads the build's SlicerT module.
		OR LMMS_TEST_NAME STREQUAL "AudioEditingTest"
		# 4468: a sounding slice note, through the SlicerT module built beside the test binary.
		OR LMMS_TEST_NAME STREQUAL "SlicerTPlayheadTest"
		# cluster new-p9-431: the editor's own sample-replacement routes need the build's SlicerT module.
		OR LMMS_TEST_NAME STREQUAL "SlicerTSampleSwapGuiTest"
		# 0.5.0 L10: copying and comparing devices loads the build's effect modules.
		OR LMMS_TEST_NAME STREQUAL "DeviceCopyTest"
		OR LMMS_TEST_NAME STREQUAL "DeviceOrganiserTest"
		# Q050-066: the pad tests and the pad panel play through the build's audiofileprocessor module.
		OR LMMS_TEST_NAME STREQUAL "DrumRackPadsTest"
		OR LMMS_TEST_NAME STREQUAL "DrumRackPanelTest"
		OR LMMS_TEST_NAME STREQUAL "DeviceAbUndoTest"
		# Luna 5332: the script's removeEffect undo test loads the build's BassBooster module.
		OR LMMS_TEST_NAME STREQUAL "ScriptDawBindingTest"
		OR LMMS_TEST_NAME STREQUAL "ScriptDawRemovalUndoTest"
		OR LMMS_TEST_NAME STREQUAL "ScriptDawModelRegistrationTest"
		OR LMMS_TEST_NAME STREQUAL "UndoHonestyTest"
		OR LMMS_TEST_NAME STREQUAL "UndoHonestyStateTest"
		# new-p14-80: the effect-load switch regression loads the build's own effect modules through plugin.load.
		OR LMMS_TEST_NAME STREQUAL "EffectLoadSwitchUndoTest"
		OR LMMS_TEST_NAME STREQUAL "ControlChainPresetTest"
		OR LMMS_TEST_NAME STREQUAL "DeviceMovesUndoTest"
		# m0 blocker follow-up (trackview-uaf): the rack race cases load the build's amplifier module.
		OR LMMS_TEST_NAME STREQUAL "RackDeferredLifetimeTest"
		# 0.5.0 L10 (W3): the device tools load the build's amplifier module.
		OR LMMS_TEST_NAME STREQUAL "DeviceToolsTest"
		OR LMMS_TEST_NAME STREQUAL "DeviceToolsChainTest"
		OR LMMS_TEST_NAME STREQUAL "DeviceDspTest"
		OR LMMS_TEST_NAME STREQUAL "ConsoleStripTest"
		OR LMMS_TEST_NAME STREQUAL "MixerStripFeaturesTest"
		OR LMMS_TEST_NAME STREQUAL "RealtimeSnapshotTest"
		# 0.5.0: the note-playback tests play a real instrument (tripleoscillator) on their tracks.
		OR LMMS_TEST_NAME STREQUAL "NotePlaybackTest"
		# cluster new-p11-38-port: the note-command transaction test loads a real instrument too.
		OR LMMS_TEST_NAME STREQUAL "NoteCommandTransactionsTest"
		# cluster new-p10-380-port-port: plays a real SID note through the build's sid module.
		OR LMMS_TEST_NAME STREQUAL "SidInstrument"
		# Q050-156: the sampler-take tests load the real AudioFileProcessor and SlicerT modules.
		OR LMMS_TEST_NAME STREQUAL "SamplerTakeTest"
		OR LMMS_TEST_NAME STREQUAL "SamplerTakeGuiTest"
		# cluster gui-1201-session-b-audio-file-processor-attack-re-e7d694fc07a6: the caption-contrast
		# regression renders the real AudioFileProcessor view, so it loads that module too.
		OR LMMS_TEST_NAME STREQUAL "AudioFileProcessorViewTest"
		# Q050-263: the per-slice test loads the real SlicerT module.
		OR LMMS_TEST_NAME STREQUAL "SlicerTSliceControlsTest"
		# Cluster new-p12-315: the playhead regression loads the audiofileprocessor module to render a note.
		OR LMMS_TEST_NAME STREQUAL "AudioFileProcessorPlayheadTest"
		OR LMMS_TEST_NAME STREQUAL "SamplerEnvelopeTest"
		OR LMMS_TEST_NAME STREQUAL "SamplerVoiceReuseTest"
		OR LMMS_TEST_NAME STREQUAL "SfzPlayerTest"
		OR LMMS_TEST_NAME STREQUAL "SfzPlayerRealtimeTest"
		# Q050-059.1: plays notes through the build's modularsynth module.
		OR LMMS_TEST_NAME STREQUAL "ModularSynthTest"
		OR LMMS_TEST_NAME STREQUAL "ModularSynthViewTest"
		# Cluster new-p17-205: the Watsyn save/load regression loads the watsyn module.
		OR LMMS_TEST_NAME STREQUAL "WatsynSelectedGraphTest"
		# Q050-486: the waveform-load regression loads the eight graph-saving modules.
		OR LMMS_TEST_NAME STREQUAL "GraphWaveformLoadTest"
		OR LMMS_TEST_NAME STREQUAL "GraphWaveformEditorGuiTest"
		# 0.5.0 Q050-141: the touch-layout geometry test creates an instrument automation lane.
		OR LMMS_TEST_NAME STREQUAL "TouchLayoutTest"
		OR LMMS_TEST_NAME STREQUAL "UnmuteChaseTest"
		# cluster gui-1201: the note-start allocation test plays a real instrument (tripleoscillator).
		OR LMMS_TEST_NAME STREQUAL "NoteStartAllocationTest"
		# cluster gui-1203: the open CPU diagnostics window is refreshed while a tripleoscillator clip plays.
		OR LMMS_TEST_NAME STREQUAL "CpuDiagnosticsDialogTest"
		OR LMMS_TEST_NAME STREQUAL "ClipTransposeTest"
		OR LMMS_TEST_NAME STREQUAL "NoteEditingCommandsTest"
		OR LMMS_TEST_NAME STREQUAL "NoteEditRangeTest"
		OR LMMS_TEST_NAME STREQUAL "AutomationLanesTest"
		# cluster new-p17-268 round 2: the shared-name track + parameter mapping undo case loads a real instrument.
		OR LMMS_TEST_NAME STREQUAL "ControllerSurfaceTest"
		OR LMMS_TEST_NAME STREQUAL "ControllerConversionTest"
		# cluster new-p14-23-port: the both-address-forms refusal drives controller.map over a real tripleoscillator parameter.
		OR LMMS_TEST_NAME STREQUAL "ClipJoinRippleTest"
		OR LMMS_TEST_NAME STREQUAL "AutomationWriteToEndTest"
		# 0.5.0 L06 (Q050-022): the lane-child tests load a real instrument's parameter.
		OR LMMS_TEST_NAME STREQUAL "AutomationLaneChildrenTest"
		OR LMMS_TEST_NAME STREQUAL "AutomationLaneChildGuiTest"
		# gui-1202: the undone-removal row order loads a real instrument, whose parameter the lane takes.
		OR LMMS_TEST_NAME STREQUAL "AutomationLaneUndoOrderGuiTest"
		# 0.5.0 W3 engine: post-fader inserts and chain.receive load the build's amplifier and receiver modules.
		OR LMMS_TEST_NAME STREQUAL "W3EngineTest"
		# cluster new-p14-63: chain.receive loads the build's receiver module.
		OR LMMS_TEST_NAME STREQUAL "ReversibleMutationTransactionsTest"
		OR LMMS_TEST_NAME STREQUAL "MidiExportTest"
		OR LMMS_TEST_NAME STREQUAL "MidiExportTimeSignatureTest"
		OR LMMS_TEST_NAME STREQUAL "MidiExportRangeTest"
		# 0.5.0 wave 2: layers and parts load a real instrument; the reference project copies a real effect.
		OR LMMS_TEST_NAME STREQUAL "InstrumentLayersCommandsTest"
		OR LMMS_TEST_NAME STREQUAL "InstrumentLayerZonePublishTest"
		# MX-157: the hosted instrument modules (clapinstrument, vst3instrument) carry the fixtures.
		OR LMMS_TEST_NAME STREQUAL "InstrumentLatencyPdcTest"
		OR LMMS_TEST_NAME STREQUAL "LayerRoutedBusMixTest"
		OR LMMS_TEST_NAME STREQUAL "InstrumentLowLatencyMonitorTest"
		OR LMMS_TEST_NAME STREQUAL "InstrumentSetupUiTest"
		OR LMMS_TEST_NAME STREQUAL "ArrangingCatchUpTest"
		OR LMMS_TEST_NAME STREQUAL "ArrangingSpacerReferenceTest"
		# WF-033: the restored history must bring back a real instrument's own state.
		OR LMMS_TEST_NAME STREQUAL "MissingDevicesPreserveTest"
		OR LMMS_TEST_NAME STREQUAL "MissingDevicesRound2Test"
		OR LMMS_TEST_NAME STREQUAL "UndoHistoryPersistenceTest"
		# Q050-090: the vendor proof reads plugin.list through the registry, so
		# the binary discovers the build tree's modules like its catalogue
		# sibling does (the built-in amplifier is the case that names Zene Studio).
		OR LMMS_TEST_NAME STREQUAL "ControlDeviceVendorTest"
		# cluster new-p11-60: the preset folder proof hosts the amplifier under
		# hosted keys, so it discovers the build tree's modules the same way.
		OR LMMS_TEST_NAME STREQUAL "ControlDevicePresetDirTest"
		# Cluster stress-3: plugin.load of the CLAP/VST3 fixtures through the real host modules.
		OR LMMS_TEST_NAME STREQUAL "ControlHostedBusLayoutTest"
		# WF-033: the options half of the undo-history proof needs the same real
		# instrument (its baseline loads one) as the format half.
		OR LMMS_TEST_NAME STREQUAL "UndoHistoryOptionsTest"
		# Q050-111: clip effects load the build's amplifier module (the test and its GUI half).
		OR LMMS_TEST_NAME STREQUAL "ClipEffectsTest"
		OR LMMS_TEST_NAME STREQUAL "ClipEffectsDialogTest"
		# Q050-155.2: amplifiers pinned onto a discrete-64 bus (the render test and its GUI half).
		OR LMMS_TEST_NAME STREQUAL "WidePinRoutingTest"
		OR LMMS_TEST_NAME STREQUAL "WidePinRoutingGuiTest"
		# Q050-296.1: the build's amplifier module on the speaker pairs.
		OR LMMS_TEST_NAME STREQUAL "SurroundDevicePathTest"
		# cluster new-p17-206: the Watsyn editor's wave buttons are read from the build's own watsyn module.
		OR LMMS_TEST_NAME STREQUAL "WatsynViewNameTest")
		set_target_properties(${LMMS_TEST_NAME} PROPERTIES ENABLE_EXPORTS ON)
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			LMMS_TEST_PLUGIN_DIR="${CMAKE_BINARY_DIR}/plugins")
	endif()

	# cluster gui-1129: the Inspector's "Add Insert..." loads one real effect through plugin.load, so this
	# build's amplifier module has to exist beside the test binary (the module DevicePanelTest's own loads
	# reach). Guarded: a build configured without that plug-in is a build where the case cannot run.
	if((LMMS_TEST_NAME STREQUAL "InspectorChannelRoutingTest" OR LMMS_TEST_NAME STREQUAL "InspectorAddInsertCaptureTest")
		AND TARGET amplifier)
		add_dependencies(${LMMS_TEST_NAME} amplifier)
	endif()
	# cluster new-p15-146: PluginBrowserMenuLifetimeTest builds the real instrument browser,
	# whose rows are the build's instrument descriptors (tripleoscillator).
	if(LMMS_TEST_NAME STREQUAL "PluginBrowserMenuLifetimeTest" AND TARGET tripleoscillator)
		add_dependencies(${LMMS_TEST_NAME} tripleoscillator)
	endif()

	# Cluster new-p8-28: the name-refresh regression drives plugin.organise by 'device', so a
	# catalogue device with a real organiser key (the built-in amplifier) has to exist beside
	# the test binary; a targeted build of this test alone must build that module.
	if(LMMS_TEST_NAME STREQUAL "DeviceOrganiserTest" AND TARGET amplifier)
		add_dependencies(${LMMS_TEST_NAME} amplifier)
	endif()

	# SfzPlayerTest exercises sfizz's state saver directly, including its Abseil dependencies.
	if(LMMS_TEST_NAME STREQUAL "SfzPlayerTest")
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/SfzPlayer/sfizz/external/abseil-cpp)
	endif()

	# cluster 5020: ReversibilityRecordBoundsTest compiles TripleOscillator's own sources
	# into the test (the MpeSynthExpressionTest shape) and installs that instance on its
	# track, so automation.clear runs on a real instrument's parameter on every platform -
	# a Windows test host cannot load a plug-in module, and the module route would have to
	# skip there.
	if(LMMS_TEST_NAME STREQUAL "ReversibilityRecordBoundsTest")
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/TripleOscillator/TripleOscillator.cpp
			${CMAKE_SOURCE_DIR}/plugins/TripleOscillator/TripleOscillator.h)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			${CMAKE_SOURCE_DIR}/plugins/TripleOscillator ${CMAKE_BINARY_DIR}/plugins/TripleOscillator)
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			PLUGIN_NAME=tripleoscillator tripleoscillator_EXPORTS)
	endif()

	# Q050-103: the envelope and voice-reuse test renders through the build's audiofileprocessor module.
	# Q050-484: the SFZ tests load the build's sfzplayer module (sfizz) and render through it.
	if((LMMS_TEST_NAME STREQUAL "SfzPlayerTest" OR LMMS_TEST_NAME STREQUAL "SfzPlayerRealtimeTest") AND TARGET sfzplayer)
		add_dependencies(${LMMS_TEST_NAME} sfzplayer)
	endif()
	# Q050-059.1: the modular instrument tests load the build's modularsynth module.
	if((LMMS_TEST_NAME STREQUAL "ModularSynthTest" OR LMMS_TEST_NAME STREQUAL "ModularSynthViewTest") AND TARGET modularsynth)
		add_dependencies(${LMMS_TEST_NAME} modularsynth)
	endif()
	# cluster new-p17-206: the Watsyn editor's wave buttons are the build's own watsyn module's, and the
	# view is shown without a window manager.
	if(LMMS_TEST_NAME STREQUAL "WatsynViewNameTest")
		if(TARGET watsyn)
			add_dependencies(${LMMS_TEST_NAME} watsyn)
		endif()
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	endif()
	if(LMMS_TEST_NAME STREQUAL "SfzFilePoolTest")
		# The block below links Threads::Threads directly, so it must be able to resolve
		# that target in this directory's scope. The root's FIND_PACKAGE(Threads)
		# (CMakeLists.txt:768) only runs on the pthread platforms, and plugins/SfzPlayer's
		# FIND_PACKAGE(Threads REQUIRED) is scoped to its subtree - so on Windows/MinGW no
		# ancestor scope provides the target and the generate step failed with
		# "Target SfzFilePoolTest links to: Threads::Threads but the target was not found".
		if(NOT TARGET Threads::Threads)
			find_package(Threads REQUIRED)
		endif()
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			"$<TARGET_PROPERTY:sfzplayer_sfizz,INCLUDE_DIRECTORIES>")
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			GHC_FILESYSTEM_FWD SFIZZ_USE_SNDFILE=1 ST_AUDIO_FILE_USE_SNDFILE=1)
		target_link_libraries(${LMMS_TEST_NAME} PRIVATE
			sfzplayer_sfizz
			absl::strings absl::span absl::flat_hash_map absl::optional absl::memory
			Threads::Threads SndFile::sndfile)
		add_dependencies(${LMMS_TEST_NAME} sfzplayer_sfizz)
	endif()

	if(LMMS_TEST_NAME STREQUAL "SfzDistoBuffersTest")
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			"$<TARGET_PROPERTY:sfzplayer_sfizz,INCLUDE_DIRECTORIES>")
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			GHC_FILESYSTEM_FWD SFIZZ_USE_SNDFILE=1 ST_AUDIO_FILE_USE_SNDFILE=1)
		target_link_libraries(${LMMS_TEST_NAME} PRIVATE
			sfzplayer_sfizz
			absl::strings absl::span absl::flat_hash_map absl::optional absl::memory
			Threads::Threads SndFile::sndfile)
		add_dependencies(${LMMS_TEST_NAME} sfzplayer_sfizz)
	endif()

	# Cluster new-p21-142: the effect-bus test calls sfizz's EffectBus directly, so it links the static sfizz library
	# and takes the sfizz headers (Effects.h includes "absl" headers, which the abseil targets supply).
	if(LMMS_TEST_NAME STREQUAL "SfzEffectBusViewTest")
		target_link_libraries(${LMMS_TEST_NAME} PRIVATE sfzplayer_sfizz absl::span absl::strings)
		# sfizz's own private include directories (simde, hiir, ...), which its headers reach through MathHelpers.h.
		target_include_directories(${LMMS_TEST_NAME} PRIVATE
			"${CMAKE_SOURCE_DIR}/plugins/SfzPlayer/sfizz/src/sfizz"
			$<TARGET_PROPERTY:sfzplayer_sfizz,INCLUDE_DIRECTORIES>)
	endif()

	if(LMMS_TEST_NAME STREQUAL "SamplerEnvelopeTest" OR LMMS_TEST_NAME STREQUAL "SamplerVoiceReuseTest"
		OR LMMS_TEST_NAME STREQUAL "DrumRackPadsTest" OR LMMS_TEST_NAME STREQUAL "DrumRackPanelTest")
		add_dependencies(${LMMS_TEST_NAME} audiofileprocessor)
	endif()
	# Cluster new-p15-260-port: the stutter-continuation regression is its own target
	# (SamplerStutterContinuationTest, below); this test drives the sampler as a module.
	# Q050-066 stage 2: the pad-chain cases put the build's amplifier module on a pad's channel.
	if(LMMS_TEST_NAME STREQUAL "DrumRackPadsTest" OR LMMS_TEST_NAME STREQUAL "DrumRackPanelTest")
		add_dependencies(${LMMS_TEST_NAME} amplifier)
	endif()
	# Q050-155.2: the wide pin routing tests load the build's amplifier module.
	if(LMMS_TEST_NAME STREQUAL "WidePinRoutingTest" OR LMMS_TEST_NAME STREQUAL "WidePinRoutingGuiTest"
		OR LMMS_TEST_NAME STREQUAL "SurroundDevicePathTest")
		add_dependencies(${LMMS_TEST_NAME} amplifier)
	endif()

	# Q050-071: the probe loads third-party plug-ins through the build's hosting modules, so they have to be built first.
	if(LMMS_TEST_NAME STREQUAL "PluginCompatEditorProbe")
		foreach(HOST_MODULE vst3effect vst3instrument clapeffect clapinstrument lv2effect lv2instrument)
			if(TARGET ${HOST_MODULE})
				add_dependencies(${LMMS_TEST_NAME} ${HOST_MODULE})
			endif()
		endforeach()
	endif()

	# Q050-087: the canvas test adds the build's amplifier module through the picker.
	if(LMMS_TEST_NAME STREQUAL "PatcherCanvasTest")
		add_dependencies(${LMMS_TEST_NAME} amplifier)
	endif()

	# cluster new-p18-30: the picker the rack opens must list the build's own effect, so its Format column
	# carries the native word ("Built-in") rather than an empty list - build the amplifier module with it.
	if(LMMS_TEST_NAME STREQUAL "EffectRackAddTest" AND TARGET amplifier)
		add_dependencies(${LMMS_TEST_NAME} amplifier)
	endif()

	# Q050-156: the sampler-take tests load both sampler modules; the GUI test needs an offscreen platform.
	if(LMMS_TEST_NAME STREQUAL "SamplerTakeTest" OR LMMS_TEST_NAME STREQUAL "SamplerTakeGuiTest")
		add_dependencies(${LMMS_TEST_NAME} audiofileprocessor slicert)
	endif()
	if(LMMS_TEST_NAME STREQUAL "SamplerTakeGuiTest")
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	endif()
	# Q050-263: the per-slice controls test drives the SlicerT view and renders through the SlicerT module.
	if(LMMS_TEST_NAME STREQUAL "SlicerTSliceControlsTest")
		add_dependencies(${LMMS_TEST_NAME} slicert)
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	endif()

	# cluster new-p23-37: the replacement regression loads a real amplifier device.
	# cluster new-p12-17: the empty-chain regression loads a real instrument into the track it proves is
	# listed once it carries one (the module the instrument rows of the suite load).
	if(LMMS_TEST_NAME STREQUAL "DeviceToolsChainTest")
		add_dependencies(${LMMS_TEST_NAME} amplifier)
		add_dependencies(${LMMS_TEST_NAME} tripleoscillator)
	endif()

	# cluster gui-1202-session-c-sfz-player-instrument-b01: the regression double-clicks the row the
	# instrument browser shows, so this build's real instrument module has to exist beside the test
	# binary and be on the plug-in search path before the browser scans (the pattern AudioEditingTest
	# and the mastering sequence tests use). The module and the host's own symbols are both needed:
	# a plug-in MODULE resolves the host core's symbols from the process that loads it.
	if(LMMS_TEST_NAME STREQUAL "PluginBrowserRowTest" AND TARGET tripleoscillator)
		add_dependencies(${LMMS_TEST_NAME} tripleoscillator)
		set_target_properties(${LMMS_TEST_NAME} PROPERTIES ENABLE_EXPORTS ON)
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			LMMS_TEST_PLUGIN_DIR="${CMAKE_BINARY_DIR}/plugins")
	endif()

	# cluster new-p15-59: the dialog-deletion regression opens the effect picker's row menu, which
	# exists only when the scan found a real effect module, so the module has to be built beside
	# the test binary (the pattern DeviceToolsChainTest uses).
	if(LMMS_TEST_NAME STREQUAL "EffectPickerOrganiserTest" AND TARGET amplifier)
		add_dependencies(${LMMS_TEST_NAME} amplifier)
	endif()

	# Q050-283.2: track.set_role loads a real instrument (tripleoscillator) into the neutral row.
	if(LMMS_TEST_NAME STREQUAL "HybridTrackInstrumentRoleTest" OR LMMS_TEST_NAME STREQUAL "HybridTrackRoleGuiTest")
		add_dependencies(${LMMS_TEST_NAME} tripleoscillator)
	endif()

	# Q050-212: track.add's `instrument` loads a real plug-in.
	if(LMMS_TEST_NAME STREQUAL "TrackAddRoutingTest")
		add_dependencies(${LMMS_TEST_NAME} tripleoscillator)
	endif()
	if(LMMS_TEST_NAME STREQUAL "TrackRouteDropTest")
		add_dependencies(${LMMS_TEST_NAME} tripleoscillator audiofileprocessor slicert)
	endif()

	# Q050-040: the unmute-chase tests play a real instrument (tripleoscillator) on their tracks,
	# so a targeted build has to bring that module up first.
	if(LMMS_TEST_NAME STREQUAL "UnmuteChaseTest" OR LMMS_TEST_NAME STREQUAL "NoteStartAllocationTest"
		OR LMMS_TEST_NAME STREQUAL "CpuDiagnosticsDialogTest")
		add_dependencies(${LMMS_TEST_NAME} tripleoscillator)
	endif()
	# cluster gui-1201: the reported-session case adds a ReverbSC to the master channel and loads the
	# repository's own kick sample, found by the compiled-in source root.
	if(LMMS_TEST_NAME STREQUAL "NoteStartAllocationTest")
		add_dependencies(${LMMS_TEST_NAME} reverbsc)
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE ZENE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
	endif()
	# WF-033: UndoHistoryPersistenceTest's full undo round-trip needs the real instrument
	# in its baseline, so a targeted build must provide the module before ctest runs.
	if(LMMS_TEST_NAME STREQUAL "UndoHistoryPersistenceTest")
		add_dependencies(${LMMS_TEST_NAME} tripleoscillator)
	endif()

	# Q050-291.1: the controller-conversion test puts CC lanes on a real instrument's parameters.
	if(LMMS_TEST_NAME STREQUAL "ControllerConversionTest" AND TARGET tripleoscillator)
		add_dependencies(${LMMS_TEST_NAME} tripleoscillator)
	endif()

	# Cluster new-p17-205: the Watsyn save/load regression needs the watsyn module built first.
	if(LMMS_TEST_NAME STREQUAL "WatsynSelectedGraphTest")
		add_dependencies(${LMMS_TEST_NAME} watsyn)
	endif()

	# Q050-486: the waveform-load regression needs every module whose saved graph it loads.
	if(LMMS_TEST_NAME STREQUAL "GraphWaveformEditorGuiTest" AND TARGET waveshaper)
		add_dependencies(${LMMS_TEST_NAME} waveshaper)
	endif()
	# cluster new-p16-267: the sibling dynamicsprocessor dialog slot needs its module beside the test.
	if(LMMS_TEST_NAME STREQUAL "GraphWaveformEditorGuiTest" AND TARGET dynamicsprocessor)
		add_dependencies(${LMMS_TEST_NAME} dynamicsprocessor)
	endif()
	if(LMMS_TEST_NAME STREQUAL "GraphWaveformLoadTest")
		foreach(GRAPH_MODULE watsyn multitapecho waveshaper dynamicsprocessor freeboy vibedstrings xpressive bitinvader)
			if(TARGET ${GRAPH_MODULE})
				add_dependencies(${LMMS_TEST_NAME} ${GRAPH_MODULE})
			endif()
		endforeach()
	endif()

	# cluster new-p11-38-port: the note-command transaction test puts a real instrument on its
	# track, so the module has to be built beside the test binary.
	if(LMMS_TEST_NAME STREQUAL "NoteCommandTransactionsTest")
		add_dependencies(${LMMS_TEST_NAME} tripleoscillator)
	endif()

	# The catalogue patch-preservation case loads Patman by name.
	if(LMMS_TEST_NAME STREQUAL "ControlDeviceCatalogueTest")
		add_dependencies(${LMMS_TEST_NAME} patman)
	endif()

	# cluster new-p9-297: the random-LFO regression in NotePlaybackTest renders through the build's
	# monstro module, which the test loads by name. Building the test must rebuild that module too;
	# otherwise a fix reverted in the source leaves the fixed module in place and the test passes.
	if(LMMS_TEST_NAME STREQUAL "NotePlaybackTest")
		add_dependencies(${LMMS_TEST_NAME} monstro nes tripleoscillator)
	endif()

	# The script's removeEffect undo cases load the build's own effect modules, and a
	# targeted build of the test alone did not build them: every case skipped ("this
	# build lists no loadable effect module") and the undo regression ran nowhere. The
	# modules are built with the test, so the cases run wherever the test is built.
	if(LMMS_TEST_NAME STREQUAL "ScriptDawRemovalUndoTest")
		add_dependencies(${LMMS_TEST_NAME} bassbooster)
	endif()
	if(LMMS_TEST_NAME STREQUAL "DeviceAbUndoTest")
		# The A/B undo cases need at least one effect module so they exercise the command instead of skipping.
		add_dependencies(${LMMS_TEST_NAME} amplifier)
	endif()
	# Q050-111: the clip-effect tests load the build's amplifier module; build it with them.
	if((LMMS_TEST_NAME STREQUAL "ClipEffectsTest" OR LMMS_TEST_NAME STREQUAL "ClipEffectsDialogTest") AND TARGET amplifier)
		add_dependencies(${LMMS_TEST_NAME} amplifier)
	endif()
	if(LMMS_TEST_NAME STREQUAL "DeviceToolsChainTest" AND TARGET amplifier)
		# clip.process regressions load the build's amplifier module; build it with this targeted test.
		add_dependencies(${LMMS_TEST_NAME} amplifier)
	endif()
	if(LMMS_TEST_NAME STREQUAL "ScriptDawModelRegistrationTest")
		add_dependencies(${LMMS_TEST_NAME} bassbooster amplifier)
	endif()
	if(LMMS_TEST_NAME STREQUAL "ScriptDawBindingTest")
		add_dependencies(${LMMS_TEST_NAME} bassbooster amplifier)
	endif()
	# new-p14-80: the effect-load switch regression drives plugin.load and plugin.replace against the build's own
	# amplifier and bass booster modules, so they are built before the test binary is run.
	if(LMMS_TEST_NAME STREQUAL "EffectLoadSwitchUndoTest")
		add_dependencies(${LMMS_TEST_NAME} amplifier bassbooster)
	endif()

	# cluster gui-1201-session-b-audio-file-processor-attack-re-e7d694fc07a6: the caption-contrast case
	# renders the build's own audiofileprocessor module, so a targeted build of the test must build it -
	# otherwise the view cannot be created and the case would fail for a reason unrelated to the captions.
	if(LMMS_TEST_NAME STREQUAL "AudioFileProcessorViewTest" AND TARGET audiofileprocessor)
		add_dependencies(${LMMS_TEST_NAME} audiofileprocessor)
	endif()

	# Q050-020: the MIDI export test loads the midiexport module through the plug-in factory.
	# Cluster new-p15-124: its time-signature half drives project.export_midi the same way.
	if(LMMS_TEST_NAME STREQUAL "MidiExportTest" OR LMMS_TEST_NAME STREQUAL "MidiExportTimeSignatureTest"
		OR LMMS_TEST_NAME STREQUAL "MidiExportRangeTest")
		add_dependencies(${LMMS_TEST_NAME} midiexport)
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	endif()

	# Q050-090: the vendor proof names the built-in amplifier's maker, so the
	# module it lists is built with the test (a targeted build without it would
	# list no amplifier and fail for a reason unrelated to the vendor).
	if((LMMS_TEST_NAME STREQUAL "ControlDeviceVendorTest" OR LMMS_TEST_NAME STREQUAL "ControlDevicePresetDirTest")
		AND TARGET amplifier)
		add_dependencies(${LMMS_TEST_NAME} amplifier)
	endif()

	# Q050-030: NeuralAmpModelLoadTest compiles the effect and its engine in, with the worker-delay seam
	# that exists only in this executable.
	if(LMMS_TEST_NAME STREQUAL "NeuralAmpModelLoadTest")
		set(NAM_DIR "${CMAKE_SOURCE_DIR}/plugins/NeuralAmp")
		target_sources(${LMMS_TEST_NAME} PRIVATE
			${NAM_DIR}/NeuralAmpEffect.cpp ${NAM_DIR}/NeuralAmpControls.cpp ${NAM_DIR}/NeuralAmpControlDialog.cpp
			${NAM_DIR}/nam/NamModel.cpp ${NAM_DIR}/nam/NamModelLoader.cpp)
		# plugin_export.h is generated beside the plug-in module, so it has to exist first.
		add_dependencies(${LMMS_TEST_NAME} neuralamp)
		target_include_directories(${LMMS_TEST_NAME} PRIVATE ${NAM_DIR} "${CMAKE_BINARY_DIR}/plugins/NeuralAmp"
			${NAM_DIR}/rtneural/modules/Eigen ${NAM_DIR}/rtneural/modules/json)
		target_compile_options(${LMMS_TEST_NAME} PRIVATE ${ZENE_NAM_EIGEN_OPTIONS})
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE PLUGIN_STATIC_DEFINE ZENE_NAM_TEST_SEAM PLUGIN_NAME=neuralamp)
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	endif()

	# W3EngineTest loads the build's amplifier (post-fader inserts) and receiver (chain.receive) modules.
	# Without these dependencies a targeted build (cmake --build build --target W3EngineTest) never builds
	# them, and both cases skip with "this build loads no ... module" instead of running.
	if(LMMS_TEST_NAME STREQUAL "MissingDevicesPreserveTest" OR LMMS_TEST_NAME STREQUAL "MissingDevicesRound2Test")
		# The test copies target-named modules into isolated plug-in directories; target names preserve
		# each platform's prefix and suffix (e.g. lib*.so, *.dll).
		add_dependencies(${LMMS_TEST_NAME} q050018_no_entry)
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			LMMS_TEST_NO_ENTRY_MODULE="$<TARGET_FILE:q050018_no_entry>")
		foreach(_q050018_module kicker amplifier vst3instrument clapinstrument lv2instrument vst3effect clapeffect)
			if(TARGET ${_q050018_module})
				add_dependencies(${LMMS_TEST_NAME} ${_q050018_module})
				string(TOUPPER "${_q050018_module}" _q050018_module_upper)
				target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
					"LMMS_TEST_MODULE_${_q050018_module_upper}=\"$<TARGET_FILE_NAME:${_q050018_module}>\"")
			endif()
		endforeach()
	endif()
	if(LMMS_TEST_NAME STREQUAL "W3EngineTest")
		add_dependencies(${LMMS_TEST_NAME} amplifier receiver)
	endif()
	# cluster new-p14-63: chain.receive loads the build's receiver module, so a targeted build
	# of this test alone must build it beside the test binary or the case cannot run.
	if(LMMS_TEST_NAME STREQUAL "ReversibleMutationTransactionsTest")
		if(TARGET receiver)
			add_dependencies(${LMMS_TEST_NAME} receiver)
		endif()
	endif()
	# ControlMidiReconnectSharedTest drives the inline helpers of a header private to src/core.
	if(LMMS_TEST_NAME STREQUAL "ControlMidiReconnectSharedTest")
		target_include_directories(${LMMS_TEST_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/src/core)
	endif()

	# PluginScanCacheTest drives the scan cache and the quarantine list through
	# the real PluginFactory, against a copy of the built tripleoscillator
	# module (the enumeration path, not a stub): the module has to exist before
	# ctest runs. It also constructs the plugin browser, so it needs a Qt
	# platform plugin even on a headless machine.
	if(LMMS_TEST_NAME STREQUAL "PluginScanWorkerTest")
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			LMMS_TEST_SCAN_PLUGIN_DIR="${CMAKE_BINARY_DIR}/plugins")
		add_dependencies(${LMMS_TEST_NAME} tripleoscillator)
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	endif()
	if(LMMS_TEST_NAME STREQUAL "PluginScanCacheTest")
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			LMMS_TEST_SCAN_PLUGIN_DIR="${CMAKE_BINARY_DIR}/plugins")
		add_dependencies(${LMMS_TEST_NAME} tripleoscillator)
		# Q050-157: the cache-served effect lifetime reproducer copies the amplifier.
		add_dependencies(${LMMS_TEST_NAME} amplifier)
		if(TARGET lv2instrument)
			add_dependencies(${LMMS_TEST_NAME} lv2instrument)
		endif()
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	endif()
	# DevicePanelTest exercises a real instrument and effect. Build both modules with
	# the same Plugin ABI as the host; stale modules can overwrite the live instance's
	# library owner when Plugin::instantiate() returns it.
	if(LMMS_TEST_NAME STREQUAL "DevicePanelTest")
		add_dependencies(${LMMS_TEST_NAME} tripleoscillator amplifier)
	endif()
	# Q050-331: the preset-binding tests load the build's tripleoscillator and amplifier modules.
	if(LMMS_TEST_NAME STREQUAL "PresetBindingsTest" OR LMMS_TEST_NAME STREQUAL "PresetBindingsGuiTest")
		add_dependencies(${LMMS_TEST_NAME} tripleoscillator amplifier)
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	endif()
	# Q050-047: RackMenuTest's zones and empty-parallel-chain cases load a real effect module, so a targeted
	# build (cmake --build build --target RackMenuTest) must build amplifier too; otherwise plugin.list has no
	# loadable effect and both cases skip with "this host loads no effect module".
	if(LMMS_TEST_NAME STREQUAL "RackMenuTest")
		add_dependencies(${LMMS_TEST_NAME} amplifier)
	endif()
	if(LMMS_TEST_NAME STREQUAL "PluginShortcutsTest")
		add_dependencies(${LMMS_TEST_NAME} amplifier kicker tripleoscillator)
	endif()
	# OutOfProcessHostTest drives the whole out-of-process loop on a REAL client
	# when this build has both halves of it: the ZynAddSubFx module (the only
	# family in this tree with an in-process AND a client implementation) and the
	# RemoteZynAddSubFx executable. Guarded on the targets, so a build without
	# them compiles the same test and its Zyn case reports ctest *Skipped* (the
	# module path defines are simply absent) rather than the suite failing to
	# build. No other test's definitions, environment or dependencies change.
	if(LMMS_TEST_NAME STREQUAL "OutOfProcessHostTest"
			OR LMMS_TEST_NAME STREQUAL "OutOfProcessHostClientLoopTest")
		if(TARGET zynaddsubfx AND TARGET RemoteZynAddSubFx)
			target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
				OUTOFPROC_ZYN_PLUGIN_PATH="$<TARGET_FILE:zynaddsubfx>"
				OUTOFPROC_ZYN_CLIENT_PATH="$<TARGET_FILE:RemoteZynAddSubFx>")
			add_dependencies(${LMMS_TEST_NAME} zynaddsubfx RemoteZynAddSubFx)
		endif()
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
			TIMEOUT 300)
	endif()

	# SafeStartTest proves the load-time predicate on the REAL load path: it
	# copies the built midiexport module into a fixture directory that this build
	# does not ship from (which is what makes the file third-party), pins the
	# plugin search path to it, and then asserts that Plugin::instantiate()
	# hands back the engine's DummyPlugin while safe-start mode is active - and
	# really loads the module once the session switch is off. The module resolves
	# LMMS core symbols from its host, so the test binary must export its symbols
	# exactly like the zene executable does (the same setup PluginScanCacheTest
	# and PhaseDSidechainTest need). It also needs a Qt platform plugin, even
	# though it is guiless.
	if(LMMS_TEST_NAME STREQUAL "SafeStartTest" OR LMMS_TEST_NAME STREQUAL "SafeStartLoadPathTest")
		set_target_properties(${LMMS_TEST_NAME} PROPERTIES ENABLE_EXPORTS ON)
		target_compile_definitions(${LMMS_TEST_NAME} PRIVATE
			LMMS_TEST_SAFE_START_PLUGIN_DIR="${CMAKE_BINARY_DIR}/plugins")
		add_dependencies(${LMMS_TEST_NAME} midiexport)
		set_tests_properties(${LMMS_TEST_NAME} PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	endif()
endforeach()

# Cluster ci-748342d46d7e9dd9: the MinGW64 configure failed at generate time because the
# SfzFilePoolTest block links Threads::Threads and no ancestor scope provides that target
# on Windows (the root's FIND_PACKAGE(Threads) is gated to the pthread platforms, and
# plugins/SfzPlayer's own call is scoped to its subtree). The script configures a throwaway
# fixture that runs the product's own SfzFilePoolTest block against both scope shapes and
# asserts the Windows-shaped configure succeeds, so the target resolution cannot regress.
add_test(NAME CMakeThreadsScope COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/cmake-threads-scope.sh)

# Cluster ci-3eb9bda8aa6785a3: the mingw64 job's "Install dependencies" step fetched the
# MinGW PPA's signing key from keyserver.ubuntu.com at run time, and the hosted runner
# cannot reach that keyserver ("gpg: keyserver receive failed: Network is unreachable"),
# so the following apt-get update died with NO_PUBKEY / "repository ... is not signed"
# and exit 100. The keyring is now committed and pinned with signed-by=; the script
# checks the install path, the script text (comments stripped), and that the committed
# keyring verifies the real Launchpad-signed InRelease committed as a fixture, with the
# legacy apt-key/keyserver shape, an uncommitted keyring, a legacy-key-only keyring and a
# tampered fixture as red controls. gpgv is needed; it ships in `gpg`, which both the
# hosted runner image and this repo's Linux dependency list already install, and the
# script exits 77 (SKIP_RETURN_CODE) rather than failing where gpgv is absent.
add_test(NAME MingwPpaKeyGate COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/mingw-ppa-key-check.sh)
set_tests_properties(MingwPpaKeyGate PROPERTIES SKIP_RETURN_CODE 77)

# Cluster ci-b38398fa7833e0a4: the hosted msvc-x64 Configure died installing the vcpkg
# manifest because vcpkg's pcre2 portfile resolves the deps/sljit gitlink of a tagged
# release from the UNAUTHENTICATED GitHub REST API, which answered 403 for an undetermined
# reason (vcpkg retries only 408/429/5xx). The response is committed beside an overlay
# portfile and hash-checked. The regression resolves the pcre2 port the way vcpkg does and
# runs its REAL portfile text under a stub network that answers 403 to api.github.com: the
# tagged path must complete without touching the API and still pin sljit, while the
# builtin portfile (red control) must die on the CI's own URL and message, --head must
# still query, and a tampered/missing gitlink must fail. cmake -P and python3 only: no
# network, no compiler, no build step, so it is cheap on every platform.
if(PYTHON3_EXECUTABLE)
	add_test(NAME VcpkgPcre2Gitlink
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/vcpkg-pcre2-gitlink-test.py)
	set_tests_properties(VcpkgPcre2Gitlink PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
endif()

# BandLimitedWaveTest's two scenarios each run in a fresh process: generateWaves() caches its result in
# s_wavesGenerated, so the fallback generator and the shipped-file load must not share one cache.
add_test(NAME BandLimitedWaveFallback COMMAND BandLimitedWaveTest fallbackTablesHoldOnlyInBandHarmonics)
add_test(NAME BandLimitedWaveShipped COMMAND BandLimitedWaveTest shippedTablesHoldOnlyInBandHarmonics)
# A wavetable file that is present but truncated, or holds no sample at all, must fall back to the
# generator instead of feeding its partial content, or an indeterminate sample, into the tables.
add_test(NAME BandLimitedWaveTruncated COMMAND BandLimitedWaveTest truncatedTablesAreRegenerated)
add_test(NAME BandLimitedWaveEmpty COMMAND BandLimitedWaveTest emptyTablesAreRegenerated)

# Compile the FIFO header in its shared-memory mode independently of the host's
# selected socket transport, so the ownership and semaphore regressions run on
# every platform without changing RemotePluginBase's library class layout.
add_executable(RemotePluginShmFifoTest
	src/core/RemotePluginShmFifoTest.cpp
	${CMAKE_SOURCE_DIR}/src/common/RemotePluginBase.cpp
	${CMAKE_SOURCE_DIR}/src/common/SharedMemory.cpp
	${CMAKE_SOURCE_DIR}/src/common/SystemSemaphore.cpp)
target_include_directories(RemotePluginShmFifoTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_CURRENT_BINARY_DIR}/RemotePluginShmFifoTestGenerated)
target_link_libraries(RemotePluginShmFifoTest PRIVATE ${QT_LIBRARIES} ${QT_QTTEST_LIBRARY})
target_compile_features(RemotePluginShmFifoTest PRIVATE cxx_std_20)
target_compile_definitions(RemotePluginShmFifoTest PRIVATE LMMS_STATIC_DEFINE LMMS_TESTING SYNC_WITH_SHM_FIFO)
add_test(NAME RemotePluginShmFifoTest COMMAND RemotePluginShmFifoTest)

# Compile RemotePluginBase.cpp in the shared-memory mode too, so its blocking
# and nonblocking writer paths are checked even on builds that select sockets.
add_library(RemotePluginShmFifoCompileCheck OBJECT ${CMAKE_SOURCE_DIR}/src/common/RemotePluginBase.cpp)
target_include_directories(RemotePluginShmFifoCompileCheck PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>)
# Qt exports compiler requirements too (including MSVC /Zc:__cplusplus).
target_link_libraries(RemotePluginShmFifoCompileCheck PRIVATE ${QT_LIBRARIES})
target_compile_features(RemotePluginShmFifoCompileCheck PRIVATE cxx_std_20)
# LMMS_STATIC_DEFINE: this TU defines LMMS_EXPORT members, and outside lmmsobjs
# lmms_export.h makes those __declspec(dllimport) on Windows (cluster ci-v041-5).
target_compile_definitions(RemotePluginShmFifoCompileCheck PRIVATE LMMS_STATIC_DEFINE LMMS_TESTING SYNC_WITH_SHM_FIFO)
add_dependencies(RemotePluginShmFifoTest RemotePluginShmFifoCompileCheck)

# The create path of the system semaphore's Windows branch, compiled against the stand-in Win32
# header in tests/win32stub/ so that its "is this name already in use" decision - which reads the
# thread's last error after CreateSemaphoreA() - is driven on every host instead of only on
# Windows (cluster new-p10-408). The stand-in models the documented contract: a name that exists
# returns its object with ERROR_ALREADY_EXISTS, and a call that creates a name says nothing about
# the last error, so the earlier call's value stays in place. Windows hosts compile the real
# backend from lmmsobjs already, and Apple hosts select the POSIX branch for themselves, so this
# target is limited to the remaining hosts.
if(NOT WIN32 AND NOT APPLE)
	add_library(Win32SemaphoreObjects OBJECT ${CMAKE_SOURCE_DIR}/src/common/SystemSemaphore.cpp)
	target_include_directories(Win32SemaphoreObjects PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}/win32stub
		$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>)
	# LMMS_BUILD_WIN32 selects the branch; __MINGW32__ is what the file's POSIX branch excludes,
	# and a MinGW build of the same file reaches the same branch this way.
	target_compile_definitions(Win32SemaphoreObjects PRIVATE
		LMMS_STATIC_DEFINE LMMS_TESTING LMMS_BUILD_WIN32 __MINGW32__)
	target_compile_features(Win32SemaphoreObjects PRIVATE cxx_std_20)

	add_executable(Win32SemaphoreCreateTest
		src/core/Win32SemaphoreCreateTest.cpp
		$<TARGET_OBJECTS:Win32SemaphoreObjects>)
	target_include_directories(Win32SemaphoreCreateTest PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}/win32stub
		$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>)
	target_link_libraries(Win32SemaphoreCreateTest PRIVATE ${QT_LIBRARIES} ${QT_QTTEST_LIBRARY})
	target_compile_features(Win32SemaphoreCreateTest PRIVATE cxx_std_20)
	target_compile_definitions(Win32SemaphoreCreateTest PRIVATE LMMS_STATIC_DEFINE LMMS_TESTING)
	add_test(NAME Win32SemaphoreCreateTest COMMAND Win32SemaphoreCreateTest)
endif()

# RemotePluginAudioPortsTest has socket-transport-only helpers. A host without
# <sys/ipc.h> (mingw64) selects SYNC_WITH_SHM_FIFO in RemotePluginBase.h, which
# compiles those tests out; an unguarded helper is then -Werror=unused-function
# and the whole hosted build stops (cluster ci-21b94bcfc72522e8). Compile the
# real translation unit in that configuration on every host, so the Linux build
# sees the branch the Windows job takes. Built with the tests: no link, no test
# registration, and nothing the product links changes.
add_library(RemotePluginAudioPortsShmCompileCheck OBJECT src/core/RemotePluginAudioPortsTest.cpp)
target_include_directories(RemotePluginAudioPortsShmCompileCheck PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>)
target_link_libraries(RemotePluginAudioPortsShmCompileCheck PRIVATE
	${QT_LIBRARIES} ${QT_QTTEST_LIBRARY})
target_compile_features(RemotePluginAudioPortsShmCompileCheck PRIVATE cxx_std_20)
target_compile_definitions(RemotePluginAudioPortsShmCompileCheck PRIVATE
	LMMS_STATIC_DEFINE LMMS_TESTING SYNC_WITH_SHM_FIFO)

# RemotePluginBase.h on a host without <sys/ipc.h> (Windows): a shadow
# lmmsconfig.h, first on this target's include path, takes the header's own
# SYNC_WITH_SHM_FIFO branch on every host (cluster ci-v041-5).
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/RemotePluginShmFifoNoSysIpc/lmmsconfig.h
	"#include \"${CMAKE_BINARY_DIR}/lmmsconfig.h\"\n#undef LMMS_HAVE_SYS_IPC_H\n")
add_library(RemotePluginShmFifoNoSysIpcProbe OBJECT src/core/RemotePluginShmFifoNoSysIpcProbe.cpp)
target_include_directories(RemotePluginShmFifoNoSysIpcProbe BEFORE PRIVATE
	${CMAKE_CURRENT_BINARY_DIR}/RemotePluginShmFifoNoSysIpc)
target_include_directories(RemotePluginShmFifoNoSysIpcProbe PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>)
target_link_libraries(RemotePluginShmFifoNoSysIpcProbe PRIVATE ${QT_LIBRARIES})
target_compile_features(RemotePluginShmFifoNoSysIpcProbe PRIVATE cxx_std_20)
target_compile_definitions(RemotePluginShmFifoNoSysIpcProbe PRIVATE LMMS_STATIC_DEFINE LMMS_TESTING SYNC_WITH_SHM_FIFO)
target_sources(RemotePluginShmFifoTest PRIVATE $<TARGET_OBJECTS:RemotePluginShmFifoNoSysIpcProbe>)

# Cluster ci-f0fa6219c5d4b443: Apple clang's Darwin target defines __APPLE__ and
# __MACH__ but not __unix__, so the no-<sys/ipc.h> probe must not rely on a
# probe-side __unix__ include to declare getpid()/usleep(). Compile the same probe
# with that macro state on every host; the header has to carry the POSIX
# declarations itself for this target to build.
add_library(RemotePluginShmFifoNoSysIpcAppleMacroProbe OBJECT src/core/RemotePluginShmFifoNoSysIpcProbe.cpp)
target_include_directories(RemotePluginShmFifoNoSysIpcAppleMacroProbe BEFORE PRIVATE
	${CMAKE_CURRENT_BINARY_DIR}/RemotePluginShmFifoNoSysIpc)
target_include_directories(RemotePluginShmFifoNoSysIpcAppleMacroProbe PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>)
target_link_libraries(RemotePluginShmFifoNoSysIpcAppleMacroProbe PRIVATE ${QT_LIBRARIES})
target_compile_features(RemotePluginShmFifoNoSysIpcAppleMacroProbe PRIVATE cxx_std_20)
target_compile_definitions(RemotePluginShmFifoNoSysIpcAppleMacroProbe PRIVATE LMMS_STATIC_DEFINE LMMS_TESTING SYNC_WITH_SHM_FIFO)
if(MSVC)
	target_compile_options(RemotePluginShmFifoNoSysIpcAppleMacroProbe PRIVATE /U__unix__)
else()
	target_compile_options(RemotePluginShmFifoNoSysIpcAppleMacroProbe PRIVATE -U__unix__)
endif()
add_dependencies(RemotePluginShmFifoTest RemotePluginShmFifoNoSysIpcAppleMacroProbe)
add_test(NAME RemotePluginShmFifoAppleMacroProbeCompile
	COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR}
		--target RemotePluginShmFifoNoSysIpcAppleMacroProbe --config $<CONFIG>)

# Tell the test whether each target compiles RemotePluginBase.cpp through the
# static branch of lmms_export.h (cluster ci-v041-5).
file(GENERATE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/RemotePluginShmFifoTestGenerated/RemotePluginShmFifoTargetDefinitions.h
	CONTENT "#define ZENE_SHM_FIFO_TEST_IS_STATIC_EXPORT $<IN_LIST:LMMS_STATIC_DEFINE,$<TARGET_PROPERTY:RemotePluginShmFifoTest,COMPILE_DEFINITIONS>>\n#define ZENE_SHM_FIFO_COMPILE_CHECK_IS_STATIC_EXPORT $<IN_LIST:LMMS_STATIC_DEFINE,$<TARGET_PROPERTY:RemotePluginShmFifoCompileCheck,COMPILE_DEFINITIONS>>\n")

# ImportFilter's exception-path proof uses a real, isolated importer plugin
# module so the exception crosses the same PluginFactory/ImportFilter path as
# a third-party importer. The test pins Qt's plugin search path to this module
# after PluginFactory construction; LMMS_PLUGIN_DIR is not used.
add_library(throwing_import_filter_test_plugin MODULE src/core/ThrowingImportFilterPlugin.cpp)
target_include_directories(throwing_import_filter_test_plugin PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
)
target_link_libraries(throwing_import_filter_test_plugin PRIVATE zene ${QT_LIBRARIES})
target_compile_features(throwing_import_filter_test_plugin PRIVATE cxx_std_20)
set_target_properties(throwing_import_filter_test_plugin PROPERTIES
	OUTPUT_NAME throwingimportfilter
	LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/throwing-import-filter-test-plugin"
	RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/throwing-import-filter-test-plugin"
)
set_target_properties(ImportFilterTest PROPERTIES ENABLE_EXPORTS ON)
target_compile_definitions(ImportFilterTest PRIVATE
	LMMS_TEST_THROWING_IMPORT_FILTER_PLUGIN_DIR="${CMAKE_CURRENT_BINARY_DIR}/throwing-import-filter-test-plugin")
add_dependencies(ImportFilterTest throwing_import_filter_test_plugin)
set_tests_properties(ImportFilterTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Q050-359 round 2: a TEST SUBJECT module that opens ".q359" files and can decline to load (tests/src/plugins/
# Q359RefuserTestInstrument.cpp). It is built into a directory of its own and never installed; the GUI test copies it
# into the plug-in directory it assembles, beside the build's audiofileprocessor module.
if(TARGET InstrumentLoadRefusalGuiTest)
	add_library(q359_refuser_test_instrument MODULE src/plugins/Q359RefuserTestInstrument.cpp)
	target_include_directories(q359_refuser_test_instrument PRIVATE
		$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	)
	target_link_libraries(q359_refuser_test_instrument PRIVATE zene ${QT_LIBRARIES})
	target_compile_features(q359_refuser_test_instrument PRIVATE cxx_std_20)
	target_compile_definitions(q359_refuser_test_instrument PRIVATE PLUGIN_NAME=q359_refuser_test_instrument)
	set_target_properties(q359_refuser_test_instrument PROPERTIES
		LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/q359-refuser"
		RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/q359-refuser"
	)
	set_target_properties(InstrumentLoadRefusalGuiTest PROPERTIES ENABLE_EXPORTS ON)
	target_compile_definitions(InstrumentLoadRefusalGuiTest PRIVATE
		LMMS_TEST_PLUGIN_DIR="${CMAKE_BINARY_DIR}/plugins"
		LMMS_Q359_REFUSER_DIR="${CMAKE_CURRENT_BINARY_DIR}/q359-refuser")
	add_dependencies(InstrumentLoadRefusalGuiTest audiofileprocessor q359_refuser_test_instrument)
endif()

# A source-contract check for the spectrum view's first-paint decay state. The
# view needs GuiApplication to construct, so this test checks the initializer
# directly without bringing up the full DAW GUI. Cluster new-p9-411 adds the
# analyzer's thread-communication flags: the test reads SaProcessor.h's
# declarations, and the header needs FFTW's header directory to compile.
add_executable(SaSpectrumViewTest src/core/SaSpectrumViewTest.cpp)
add_test(NAME SaSpectrumView COMMAND SaSpectrumViewTest)
target_link_libraries(SaSpectrumViewTest PRIVATE ${QT_LIBRARIES} ${QT_QTTEST_LIBRARY})
target_compile_features(SaSpectrumViewTest PRIVATE cxx_std_20)
target_compile_definitions(SaSpectrumViewTest PRIVATE
	SA_SPECTRUM_VIEW_HEADER="${CMAKE_SOURCE_DIR}/plugins/SpectrumAnalyzer/SaSpectrumView.h"
	SA_PROCESSOR_HEADER="${CMAKE_SOURCE_DIR}/plugins/SpectrumAnalyzer/SaProcessor.h")
if(FFTW3F_INCLUDE_DIRS)
	target_include_directories(SaSpectrumViewTest PRIVATE ${FFTW3F_INCLUDE_DIRS})
endif()

# TapTempoTest exercises the real tool plugin's sync slot. Compile the plugin
# sources into the test binary so the test can construct TapTempo directly.
target_sources(TapTempoTest PRIVATE
	${CMAKE_SOURCE_DIR}/plugins/TapTempo/TapTempo.cpp
	${CMAKE_SOURCE_DIR}/plugins/TapTempo/TapTempoView.cpp
)
target_include_directories(TapTempoTest PRIVATE
	${CMAKE_SOURCE_DIR}/plugins/TapTempo
	${CMAKE_BINARY_DIR}/plugins/TapTempo
)
target_compile_definitions(TapTempoTest PRIVATE PLUGIN_STATIC_DEFINE PLUGIN_NAME=taptempo)
set_tests_properties(TapTempoTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# The NAM harness WAV reader is private to its CLI translation unit. Include
# that source with its main renamed so this test exercises the reader directly.
get_property(NAM_HARNESS_CLOCK_SOURCE GLOBAL PROPERTY ZENE_NAM_HARNESS_CLOCK_SOURCE)
add_executable(NeuralAmpWavInputTest
	"${NAM_HARNESS_CLOCK_SOURCE}"
	src/core/NeuralAmpWavInputTest.cpp
	 "${CMAKE_SOURCE_DIR}/plugins/NeuralAmp/nam/NamModel.cpp"
	 "${CMAKE_SOURCE_DIR}/plugins/NeuralAmp/nam/NamModelLoader.cpp"
)
target_include_directories(NeuralAmpWavInputTest PRIVATE
	 "${CMAKE_SOURCE_DIR}/plugins/NeuralAmp"
	 "${CMAKE_SOURCE_DIR}/plugins/NeuralAmp/rtneural/modules/Eigen"
	 "${CMAKE_SOURCE_DIR}/plugins/NeuralAmp/rtneural/modules/json"
)
target_compile_features(NeuralAmpWavInputTest PRIVATE cxx_std_20)
target_compile_options(NeuralAmpWavInputTest PRIVATE ${ZENE_NAM_EIGEN_OPTIONS})
target_link_libraries(NeuralAmpWavInputTest PRIVATE ${QT_LIBRARIES} ${QT_QTTEST_LIBRARY} ${CMAKE_DL_LIBS})
if(NOT MSVC)
	target_link_libraries(NeuralAmpWavInputTest PRIVATE m)
endif()
add_test(NAME NeuralAmpWavInputTest COMMAND NeuralAmpWavInputTest)

# The library-level RNNoise probe is a test artifact, so build the actual
# command-line harness and exercise its output-file failure path directly.
set(RNNOISE_HARNESS_LIBRARY rnnoise_vendored)
if(NOT TARGET rnnoise_vendored)
	# The test remains available when this build disables the RNNoise plug-in.
	add_library(rnnoise_harness_vendored STATIC
		"${CMAKE_SOURCE_DIR}/plugins/RnnoiseDenoiser/rnnoise/denoise.c"
		"${CMAKE_SOURCE_DIR}/plugins/RnnoiseDenoiser/rnnoise/rnn.c"
		"${CMAKE_SOURCE_DIR}/plugins/RnnoiseDenoiser/rnnoise/pitch.c"
		"${CMAKE_SOURCE_DIR}/plugins/RnnoiseDenoiser/rnnoise/kiss_fft.c"
		"${CMAKE_SOURCE_DIR}/plugins/RnnoiseDenoiser/rnnoise/celt_lpc.c"
		"${CMAKE_SOURCE_DIR}/plugins/RnnoiseDenoiser/rnnoise/nnet.c"
		"${CMAKE_SOURCE_DIR}/plugins/RnnoiseDenoiser/rnnoise/nnet_default.c"
		"${CMAKE_SOURCE_DIR}/plugins/RnnoiseDenoiser/rnnoise/parse_lpcnet_weights.c"
		"${CMAKE_SOURCE_DIR}/plugins/RnnoiseDenoiser/rnnoise/rnnoise_data.c"
		"${CMAKE_SOURCE_DIR}/plugins/RnnoiseDenoiser/rnnoise/rnnoise_tables.c")
	set_target_properties(rnnoise_harness_vendored PROPERTIES
		SYSTEM TRUE
		POSITION_INDEPENDENT_CODE ON)
	target_include_directories(rnnoise_harness_vendored SYSTEM PUBLIC
		"${CMAKE_SOURCE_DIR}/plugins/RnnoiseDenoiser/rnnoise")
	set(RNNOISE_HARNESS_LIBRARY rnnoise_harness_vendored)
endif()

add_executable(RnnoiseHarnessCli
	"${CMAKE_SOURCE_DIR}/plugins/RnnoiseDenoiser/testdata/rnn_harness.c")
target_link_libraries(RnnoiseHarnessCli PRIVATE ${RNNOISE_HARNESS_LIBRARY})
if(NOT MSVC)
	target_link_libraries(RnnoiseHarnessCli PRIVATE m)
endif()

add_executable(RnnoiseHarnessOutputTest src/plugins/RnnoiseHarnessOutputTest.cpp)
add_test(NAME RnnoiseHarnessOutputTest COMMAND RnnoiseHarnessOutputTest)
target_link_libraries(RnnoiseHarnessOutputTest PRIVATE ${QT_LIBRARIES} ${QT_QTTEST_LIBRARY})
target_compile_features(RnnoiseHarnessOutputTest PRIVATE cxx_std_20)
target_compile_definitions(RnnoiseHarnessOutputTest PRIVATE
	RNNOISE_HARNESS_PATH="$<TARGET_FILE:RnnoiseHarnessCli>")
add_dependencies(RnnoiseHarnessOutputTest RnnoiseHarnessCli)

# ReverbSC's DC blocker allocator contract. The test build replaces malloc
# ReverbSC's DC blocker allocator contract. The test build replaces malloc
# only for dcblock.c, so the allocation failure is deterministic.
add_executable(ReverbScAllocationTest
	src/plugins/ReverbScAllocationTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/ReverbSC/dcblock.c
)
add_test(NAME ReverbScAllocationTest COMMAND ReverbScAllocationTest)
target_include_directories(ReverbScAllocationTest PRIVATE
	${CMAKE_SOURCE_DIR}/plugins/ReverbSC
)
target_link_libraries(ReverbScAllocationTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_features(ReverbScAllocationTest PRIVATE cxx_std_20)
target_compile_definitions(ReverbScAllocationTest PRIVATE
	$<$<COMPILE_LANGUAGE:C>:malloc=sp_dcblock_test_malloc>
)

# ReverbSC's reverb core allocator contract: sp_revsc_create's own state and
# the auxiliary delay-line buffer sp_revsc_init obtains through
# sp_auxdata_alloc. The test build replaces malloc for both product sources
# (base.c supplies sp_auxdata_alloc, revsc.c the caller), so each allocation
# can be made to fail on demand.
add_executable(ReverbSCInitTest
	src/plugins/ReverbSCInitTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/ReverbSC/revsc.c
	${CMAKE_SOURCE_DIR}/plugins/ReverbSC/base.c
)
add_test(NAME ReverbSCInitTest COMMAND ReverbSCInitTest)
target_include_directories(ReverbSCInitTest PRIVATE
	${CMAKE_SOURCE_DIR}/plugins/ReverbSC
)
target_link_libraries(ReverbSCInitTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_features(ReverbSCInitTest PRIVATE cxx_std_20)
target_compile_definitions(ReverbSCInitTest PRIVATE
	$<$<COMPILE_LANGUAGE:C>:malloc=sp_revsc_test_malloc>
	$<$<COMPILE_LANGUAGE:C>:calloc=sp_revsc_test_calloc>
)

# ReverbSC's output buffer must hold one SPFLOAT per channel. The soundpipe
# base.c is compiled with SPFLOAT=double (the override base.h allows) and
# calloc redirected to a shim, so the size sp_createn requests is observable.
add_executable(ReverbSCPrecisionTest
	src/plugins/ReverbSCPrecisionTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/ReverbSC/base.c
)
add_test(NAME ReverbSCPrecisionTest COMMAND ReverbSCPrecisionTest)
target_include_directories(ReverbSCPrecisionTest PRIVATE
	${CMAKE_SOURCE_DIR}/plugins/ReverbSC
)
target_link_libraries(ReverbSCPrecisionTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_features(ReverbSCPrecisionTest PRIVATE cxx_std_20)
target_compile_definitions(ReverbSCPrecisionTest PRIVATE
	SPFLOAT=double
	$<$<COMPILE_LANGUAGE:C>:calloc=sp_precision_test_calloc>
)

# ReverbSC's DSP state lifetime: the effect's own sources are compiled into
# this test, and the soundpipe C files are built with malloc/calloc/free
# redirected to a shim in the test, so an allocation failure can be injected
# into one allocation of a known size and every soundpipe free is counted.
add_executable(ReverbSCPluginStateTest
	src/plugins/ReverbSCPluginStateTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/ReverbSC/ReverbSC.cpp
	${CMAKE_SOURCE_DIR}/plugins/ReverbSC/ReverbSC.h
	${CMAKE_SOURCE_DIR}/plugins/ReverbSC/ReverbSCControls.cpp
	${CMAKE_SOURCE_DIR}/plugins/ReverbSC/ReverbSCControls.h
	${CMAKE_SOURCE_DIR}/plugins/ReverbSC/ReverbSCControlDialog.cpp
	${CMAKE_SOURCE_DIR}/plugins/ReverbSC/ReverbSCControlDialog.h
	${CMAKE_SOURCE_DIR}/plugins/ReverbSC/base.c
	${CMAKE_SOURCE_DIR}/plugins/ReverbSC/revsc.c
	${CMAKE_SOURCE_DIR}/plugins/ReverbSC/dcblock.c
)
add_test(NAME ReverbSCPluginStateTest COMMAND ReverbSCPluginStateTest)
target_include_directories(ReverbSCPluginStateTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/ReverbSC
	${CMAKE_BINARY_DIR}/plugins/ReverbSC
)
target_static_libraries(ReverbSCPluginStateTest PRIVATE lmmsobjs)
target_link_libraries(ReverbSCPluginStateTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_features(ReverbSCPluginStateTest PRIVATE cxx_std_20)
target_compile_definitions(ReverbSCPluginStateTest PRIVATE
	PLUGIN_STATIC_DEFINE
	LMMS_TESTING
	PLUGIN_NAME=reverbsc
	$<$<COMPILE_LANGUAGE:C>:malloc=sp_test_malloc>
	$<$<COMPILE_LANGUAGE:C>:calloc=sp_test_calloc>
	$<$<COMPILE_LANGUAGE:C>:free=sp_test_free>
)
set_target_properties(ReverbSCPluginStateTest PROPERTIES ENABLE_EXPORTS ON)
set_tests_properties(ReverbSCPluginStateTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
)

# Compile the real AudioFileProcessor waveform view into its regression test.
# UBSan's float-cast-overflow check makes the old negative-double to f_cnt_t
# conversion fail deterministically on platforms where that undefined cast
# happens to round-trip to a signed long in an ordinary build.
target_sources(AudioFileProcessorWaveViewTest PRIVATE
	${CMAKE_SOURCE_DIR}/plugins/AudioFileProcessor/AudioFileProcessorWaveView.cpp
	${CMAKE_SOURCE_DIR}/plugins/AudioFileProcessor/AudioFileProcessorWaveView.h)
target_include_directories(AudioFileProcessorWaveViewTest PRIVATE
	${CMAKE_SOURCE_DIR}/plugins/AudioFileProcessor)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
	target_compile_options(AudioFileProcessorWaveViewTest PRIVATE
		-fsanitize=float-cast-overflow -fno-sanitize-recover=float-cast-overflow)
	target_link_options(AudioFileProcessorWaveViewTest PRIVATE -fsanitize=float-cast-overflow)
	set_tests_properties(AudioFileProcessorWaveViewTest PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen;UBSAN_OPTIONS=halt_on_error=1")
endif()

# cluster new-p16-101: LocklessAllocator::free must reject pointers that do not
# name a pool block (nullptr, a foreign allocation, a stack address, an address
# before/after the pool or a misaligned interior address) without first
# subtracting pointers from different objects, which is undefined behaviour.
# This is a standalone target, not an LMMS_TESTS entry: the loop links the
# lmmsobjs OBJECT library, which already contains LocklessAllocator.cpp.o, so
# compiling that TU into a loop test would be a duplicate definition. Here the
# one real TU is compiled into the test and lmmsobjs is not linked at all,
# the shape ReverbScAllocationTest and SaSpectrumViewTest use for the TUs
# they compile in. On Linux GCC/Clang the TU is built under ASan's
# pointer-subtract check: in an ordinary build the old (char *)ptr - m_pool
# subtraction happens to round-trip on a flat address space and the invalid
# pointer is still rejected, so only the instrumentation makes the undefined
# cross-object subtraction fail deterministically -
# detect_invalid_pointer_pairs=2 reports a subtraction whose operands do not
# come from the same allocation (nullptr included), exactly the operands
# blockIndex() must reject. Elsewhere the same test pins the rejection
# behaviour functionally against the same TU.
add_executable(LocklessAllocatorPointerTest
	src/core/LocklessAllocatorPointerTest.cpp
	${CMAKE_SOURCE_DIR}/src/core/LocklessAllocator.cpp)
add_test(NAME LocklessAllocatorPointerTest COMMAND LocklessAllocatorPointerTest)
target_include_directories(LocklessAllocatorPointerTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>)
target_link_libraries(LocklessAllocatorPointerTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_features(LocklessAllocatorPointerTest PRIVATE cxx_std_20)
set_tests_properties(LocklessAllocatorPointerTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
	target_compile_options(LocklessAllocatorPointerTest PRIVATE
		-fsanitize=address,pointer-subtract -fno-omit-frame-pointer)
	target_link_options(LocklessAllocatorPointerTest PRIVATE -fsanitize=address)
	set_tests_properties(LocklessAllocatorPointerTest PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen;ASAN_OPTIONS=detect_leaks=0:halt_on_error=1:detect_invalid_pointer_pairs=2:use_sigaltstack=0")
endif()

# Q050-486: the waveform-loader tests run under AddressSanitizer where it and LeakSanitizer are
# supported (Linux, GCC/Clang). The plug-in modules and lmmsobjs stay uninstrumented, but ASan's
# allocator and memcpy/memmove interceptors cover them, so a read past a decoded buffer aborts
# the run and GraphWaveformLoadTest's explicit leak checks see every plug-in allocation.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
	# cluster new-p9-530-port: the expression hand-off's text is pinned by a note worker and
	# copied after the pin is released, so AddressSanitizer is what turns "the editor recycled
	# a text a note was copying" into an immediate use-after-free report rather than a silently
	# different expression.
	foreach(ASAN_TEST WaveformDataTest GraphWaveformLoadTest XpressiveExpressionHandoffTest)
		target_compile_options(${ASAN_TEST} PRIVATE -fsanitize=address -fno-omit-frame-pointer)
		target_link_options(${ASAN_TEST} PRIVATE -fsanitize=address)
	endforeach()
	# The sanitizer's inlining makes GCC warn about the bounded copy in the plug-in's
	# recordPendingError() (strncpy of sizeof-1 bytes, NUL written by hand on the next
	# line), which the plug-in target without ASan does not warn about. The product file
	# stays as it is and the warning stays non-fatal in this instrumented test only.
	if(CMAKE_CXX_COMPILER_ID MATCHES "GNU")
		target_compile_options(XpressiveExpressionHandoffTest PRIVATE
			-Wno-error=stringop-truncation)
	endif()
	set_tests_properties(GraphWaveformLoadTest PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen;ASAN_OPTIONS=detect_leaks=1:leak_check_at_exit=0:use_sigaltstack=0")
	set_tests_properties(XpressiveExpressionHandoffTest PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen;ASAN_OPTIONS=detect_leaks=0:use_sigaltstack=0")
endif()

# cluster new-p14-354: signed overflow in Track::updateFrozenVoiceCapacity() is undefined behaviour that GCC -O2
# happens to compile to the right value, so no playback assertion can tell the old tick_t subtraction from the
# widened one. This object library compiles the product's own src/core/Track.cpp (not a copy) with
# -fsanitize=signed-integer-overflow at -O2 and the test reads the instrumented function's disassembly: the
# overflow handler is referenced only if a take or loop span is still subtracted in tick_t. The object is a
# dependency of the test, so it is rebuilt from the current Track.cpp whenever the test is. Linux/GNU binutils only.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
	find_program(ZENE_OBJDUMP NAMES objdump)
	if(ZENE_OBJDUMP)
		add_library(TrackSpanUbsanProbe OBJECT ${CMAKE_SOURCE_DIR}/src/core/Track.cpp)
		target_link_libraries(TrackSpanUbsanProbe PRIVATE lmmsobjs)
		target_include_directories(TrackSpanUbsanProbe PRIVATE $<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>)
		target_compile_definitions(TrackSpanUbsanProbe PRIVATE $<TARGET_PROPERTY:lmmsobjs,COMPILE_DEFINITIONS>)
		target_compile_options(TrackSpanUbsanProbe PRIVATE $<TARGET_PROPERTY:lmmsobjs,COMPILE_OPTIONS>
			-O2 -fsanitize=signed-integer-overflow)
		set_target_properties(TrackSpanUbsanProbe PROPERTIES POSITION_INDEPENDENT_CODE ON AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
		add_dependencies(FrozenTakeCapacityTest TrackSpanUbsanProbe)
		target_compile_definitions(FrozenTakeCapacityTest PRIVATE
			"ZENE_TRACK_UBSAN_PROBE_OBJECT=\"$<TARGET_OBJECTS:TrackSpanUbsanProbe>\""
			"ZENE_OBJDUMP=\"${ZENE_OBJDUMP}\"")
	endif()
endif()

# The expression clock crosses the 32-bit frame boundary in one rendered
# sample, so the regression exercises the real ExprSynth implementation without
# simulating a day of playback.
# The test, the CMake target and the CTest name all carry the same name, so a
# harness that rebuilds "the test whose source changed" (the negative control
# reverts the product change and rebuilds the changed test targets) rebuilds
# this one too. A test name that differs from its source file would leave a
# stale binary behind and the regression would prove nothing.
add_executable(ExprSynthTest
	src/plugins/ExprSynthTest.cpp
)
add_test(NAME ExprSynthTest COMMAND ExprSynthTest)
target_include_directories(ExprSynthTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/Xpressive
)
target_static_libraries(ExprSynthTest PRIVATE lmmsobjs)
target_link_libraries(ExprSynthTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
	exprtk
)
target_compile_features(ExprSynthTest PRIVATE cxx_std_20)
target_compile_definitions(ExprSynthTest PRIVATE
	LMMS_TESTING
	exprtk_disable_sc_andor
	exprtk_disable_return_statement
	exprtk_disable_break_continue
	exprtk_disable_comments
	exprtk_disable_string_capabilities
	exprtk_disable_rtl_io_file
	exprtk_disable_rtl_vecops
)
if(MSVC)
	target_compile_options(ExprSynthTest PRIVATE /bigobj)
elseif(LMMS_BUILD_WIN32 OR LMMS_BUILD_CYGWIN)
	target_compile_options(ExprSynthTest PRIVATE -Wa,-mbig-obj)
else()
	target_compile_options(ExprSynthTest PRIVATE -fexceptions)
endif()
lmms_add_coverage(ExprSynthTest)
set_tests_properties(ExprSynthTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_library(LadspaPortCountFixture MODULE src/core/LadspaPortCountFixture.cpp)
target_include_directories(LadspaPortCountFixture PRIVATE "${CMAKE_SOURCE_DIR}/include")
target_compile_features(LadspaPortCountFixture PRIVATE cxx_std_20)
if(MSVC)
	# ladspa.h's prototype has no dllexport, which MSVC refuses to see added on the definition (C2375).
	target_link_options(LadspaPortCountFixture PRIVATE /EXPORT:ladspa_descriptor)
endif()
set_target_properties(LadspaPortCountFixture PROPERTIES
	LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ladspa-fixtures"
	RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ladspa-fixtures")
add_dependencies(LadspaManagerTest LadspaPortCountFixture)
# The bundled-directory cases copy the fixture module into a directory of their
# own, so they need its path at build time (the LADSPA_PATH above is the same
# directory at run time).
target_compile_definitions(LadspaManagerTest PRIVATE
	"LADSPA_MANAGER_FIXTURE_DIR=\"$<TARGET_FILE_DIR:LadspaPortCountFixture>\"")
set_tests_properties(LadspaManagerTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen;LADSPA_PATH=$<TARGET_FILE_DIR:LadspaPortCountFixture>"
	TIMEOUT 20)

# The NeuralAmp engine is mono at its output. Exercise the loader's rejection of
# a final array with more than one head channel using its standalone sources.
add_executable(NamModelMonoOutputTest
	"${CMAKE_SOURCE_DIR}/plugins/NeuralAmp/tests/NamModelMonoOutputTest.cpp"
	"${CMAKE_SOURCE_DIR}/plugins/NeuralAmp/nam/NamModel.cpp"
	"${CMAKE_SOURCE_DIR}/plugins/NeuralAmp/nam/NamModelLoader.cpp"
)
target_include_directories(NamModelMonoOutputTest PRIVATE
	"${CMAKE_SOURCE_DIR}/plugins/NeuralAmp"
	"${CMAKE_SOURCE_DIR}/plugins/NeuralAmp/rtneural/modules/Eigen"
	"${CMAKE_SOURCE_DIR}/plugins/NeuralAmp/rtneural/modules/json"
)
target_compile_features(NamModelMonoOutputTest PRIVATE cxx_std_20)
target_compile_options(NamModelMonoOutputTest PRIVATE $<$<CONFIG:Debug>:-O2> ${ZENE_NAM_EIGEN_OPTIONS})
target_link_libraries(NamModelMonoOutputTest PRIVATE ${CMAKE_DL_LIBS})
if(NOT MSVC)
	target_link_libraries(NamModelMonoOutputTest PRIVATE m)
endif()
add_test(NAME NamModelMonoOutputTest COMMAND NamModelMonoOutputTest)

# ---------------------------------------------------------------------------
# The subject of the MPE playback proof (0.3.0 feature-list row 8, task #649).
#
# tests/src/plugins/MpeTestConsumer.cpp is an in-tree MIT instrument that
# CONSUMES per-note MPE channel pressure and CC74 and turns what it consumed
# into its own output level, so MpePlaybackTest can measure one audio block
# with the expression against the same block without it. Nothing else in the
# tree can be that subject: the built-in synthesisers never see MIDI at all
# (Instrument::handleMidiEvent is the base no-op; they are driven by a note's
# frequency and volume), and every instrument that WOULD consume the two axes
# (Vestige, Lv2Instrument, ClapEffect, CarlaBase, a hardware MIDI port) is a
# hosted binary that is not installed here. Without a subject the only honest
# claim would be "the events left the engine" - the drivable-but-inert shape
# this project has already paid for twice.
#
# A MODULE in its own output directory, never installed, not in the product's
# plug-in set: the test points PluginFactory at that directory through
# LMMS_PLUGIN_DIR, and nothing else scans it.
# ---------------------------------------------------------------------------
add_library(mpe_test_consumer MODULE src/plugins/MpeTestConsumer.cpp)
target_include_directories(mpe_test_consumer PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
)
target_compile_definitions(mpe_test_consumer PRIVATE PLUGIN_NAME=mpe_test_consumer)
target_compile_features(mpe_test_consumer PRIVATE cxx_std_20)
# The fixture subclasses lmms::Instrument, so its object code references LMMS
# symbols (Plugin's moc, Model's vtable, JournallingObject's dtor ...). Unix
# shared modules tolerate unresolved symbols; macOS, mingw and MSVC do not, so
# it links the same zene target every real plugin links
# (cmake/modules/BuildPlugin.cmake) - the same fix synthetic_audio_plugin and
# the partc_ref_* modules carry.
target_link_libraries(mpe_test_consumer PRIVATE zene ${QT_LIBRARIES})
set_target_properties(mpe_test_consumer PROPERTIES
	LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/mpe-test-consumer"
	RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/mpe-test-consumer"
)

# The in-tree modules these tests load are built with them, so a targeted build of the test never runs without its
# module (and a module that fails to load fails the test instead of skipping it).
if(TARGET receiver AND TARGET insertrecorder)
	add_dependencies(ReceiverEffectTest receiver insertrecorder)
endif()
# new-p22-61/new-p22-64: DeviceDspTest exercises Recorder commands and its frequency-shifter and console
# slots require the build's modules; a targeted test build must not skip or fail on missing modules.
if(TARGET DeviceDspTest AND TARGET insertrecorder AND TARGET frequencyshifter AND TARGET console)
	add_dependencies(DeviceDspTest insertrecorder frequencyshifter console)
endif()
if(TARGET sid AND TARGET SidInstrument)
	add_dependencies(SidInstrument sid)
endif()
if(TARGET tripleoscillator)
	add_dependencies(SessionPlaybackRenderTest tripleoscillator)
	add_dependencies(TrackSynthesisLoadTest tripleoscillator)
	add_dependencies(SessionTransitionsTest tripleoscillator)
	add_dependencies(SessionTuningTest tripleoscillator)
	# Q050-022: the lane-child tests drive a real instrument's parameter.
	add_dependencies(AutomationLaneChildrenTest tripleoscillator)
	add_dependencies(AutomationLaneChildGuiTest tripleoscillator)
	add_dependencies(TouchLayoutTest tripleoscillator)
endif()

# These tests exercise the LV2 host through the plugin factory; build the
# modules they discover so a targeted build cannot silently skip that path.
if(LMMS_HAVE_LV2)
	if(TARGET ControlDeviceCatalogueTest AND TARGET lv2effect AND TARGET lv2instrument)
		add_dependencies(ControlDeviceCatalogueTest lv2effect lv2instrument)
	endif()
	if(TARGET Lv2StateTest AND TARGET lv2effect)
		add_dependencies(Lv2StateTest lv2effect)
	endif()
	if(TARGET ControlDeviceCatalogueTest AND TARGET lv2instrument)
		# Run only the LV2 key/catalogue slots for the focused red/green regression.
		add_test(NAME Lv2InstrumentKeyRegressionTest
			COMMAND $<TARGET_FILE:ControlDeviceCatalogueTest>
				builtinCatalogueDoesNotListSubPluginHosts
				lv2InstrumentRefusesMissingOrInvalidKeys)
		set_tests_properties(Lv2InstrumentKeyRegressionTest PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	endif()
endif()

# ---------------------------------------------------------------------------
# tests/src/plugins/BusesTestInstrument.cpp: an in-tree instrument that owns an InstrumentOutputBuses, so the
# plugin.output_* commands are measured on a real model in a build with no CLAP, VST3 or LV2 multi-output
# fixture (the only instruments that otherwise have extra buses). A MODULE in its own directory, never installed;
# ControlPluginBusesTest points LMMS_PLUGIN_DIR at it.
# ---------------------------------------------------------------------------
add_library(buses_test_instrument MODULE src/plugins/BusesTestInstrument.cpp)
target_include_directories(buses_test_instrument PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
)
target_compile_definitions(buses_test_instrument PRIVATE PLUGIN_NAME=buses_test_instrument)
target_compile_features(buses_test_instrument PRIVATE cxx_std_20)
target_link_libraries(buses_test_instrument PRIVATE zene ${QT_LIBRARIES})
set_target_properties(buses_test_instrument PROPERTIES
	LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/buses-test-instrument"
	RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/buses-test-instrument"
)
target_compile_definitions(ControlPluginBusesTest PRIVATE
	LMMS_BUSES_TEST_INSTRUMENT_DIR="${CMAKE_CURRENT_BINARY_DIR}/buses-test-instrument")
add_dependencies(ControlPluginBusesTest buses_test_instrument)
set_target_properties(ControlPluginBusesTest PROPERTIES ENABLE_EXPORTS ON)
target_compile_definitions(ControlPluginBusActivationTest PRIVATE
	LMMS_BUSES_TEST_INSTRUMENT_DIR="${CMAKE_CURRENT_BINARY_DIR}/buses-test-instrument")
add_dependencies(ControlPluginBusActivationTest buses_test_instrument)
set_target_properties(ControlPluginBusActivationTest PROPERTIES ENABLE_EXPORTS ON)

# Cluster new-p14-49: ControlBounceSupportTest measures what a queued bounce's mixer dependency set covers.
# Two of its cases need a real device and a real multi-output instrument, so the test is told where the build
# puts them and depends on the targets that make them; every other case runs without a plugin.
target_compile_definitions(ControlBounceSupportTest PRIVATE
	ZENE_TEST_PLUGIN_DIR="${CMAKE_BINARY_DIR}/plugins"
	ZENE_TEST_BUSES_INSTRUMENT_DIR="${CMAKE_CURRENT_BINARY_DIR}/buses-test-instrument")
add_dependencies(ControlBounceSupportTest buses_test_instrument amplifier)
# The modules resolve the core's symbols from the loading binary, exactly as ControlPluginBusesTest's do.
set_target_properties(ControlBounceSupportTest PROPERTIES ENABLE_EXPORTS ON)

# The dependency-set half of the same cluster (tests/src/core/BounceMixerDependencyTest.cpp) loads the
# multi-output instrument too; the effect fixture is not needed there.
target_compile_definitions(BounceMixerDependencyTest PRIVATE
	ZENE_TEST_PLUGIN_DIR="${CMAKE_BINARY_DIR}/plugins"
	ZENE_TEST_BUSES_INSTRUMENT_DIR="${CMAKE_CURRENT_BINARY_DIR}/buses-test-instrument")
add_dependencies(BounceMixerDependencyTest buses_test_instrument)
set_target_properties(BounceMixerDependencyTest PROPERTIES ENABLE_EXPORTS ON)

# ---------------------------------------------------------------------------
# tests/src/plugins/FakeHostModule.cpp: stand-ins for the CLAP and VST3 host modules (clapeffect, vst3effect,
# vst3instrument - not clapinstrument, on purpose), so the hosted halves of the device catalogue run in a build with
# neither SDK. Targets are named fake_host_* to leave the real vst3effect/vst3instrument targets alone; the files they
# make carry the real module names, in a directory of their own that only ControlHostedDeviceCatalogueTest scans.
# ---------------------------------------------------------------------------
foreach(FAKE_HOST IN ITEMS "clapeffect|clap|Effect" "vst3effect|vst3|Effect" "vst3instrument|vst3|Instrument")
	string(REPLACE "|" ";" FAKE_HOST_PARTS "${FAKE_HOST}")
	list(GET FAKE_HOST_PARTS 0 FAKE_HOST_NAME)
	list(GET FAKE_HOST_PARTS 1 FAKE_HOST_FORMAT)
	list(GET FAKE_HOST_PARTS 2 FAKE_HOST_TYPE)
	add_library(fake_host_${FAKE_HOST_NAME} MODULE src/plugins/FakeHostModule.cpp)
	target_include_directories(fake_host_${FAKE_HOST_NAME} PRIVATE $<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>)
	target_compile_definitions(fake_host_${FAKE_HOST_NAME} PRIVATE
		PLUGIN_NAME=${FAKE_HOST_NAME} FAKE_HOST_FORMAT="${FAKE_HOST_FORMAT}" FAKE_HOST_TYPE=${FAKE_HOST_TYPE})
	target_compile_features(fake_host_${FAKE_HOST_NAME} PRIVATE cxx_std_20)
	target_link_libraries(fake_host_${FAKE_HOST_NAME} PRIVATE zene ${QT_LIBRARIES})
	set_target_properties(fake_host_${FAKE_HOST_NAME} PROPERTIES
		OUTPUT_NAME ${FAKE_HOST_NAME}
		LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/fake-hosts"
		RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/fake-hosts")
	add_dependencies(ControlHostedDeviceCatalogueTest fake_host_${FAKE_HOST_NAME})
endforeach()
target_compile_definitions(ControlHostedDeviceCatalogueTest PRIVATE
	LMMS_FAKE_HOSTS_DIR="${CMAKE_CURRENT_BINARY_DIR}/fake-hosts")
set_target_properties(ControlHostedDeviceCatalogueTest PROPERTIES ENABLE_EXPORTS ON)

# Supply a valid LADSPA effect even on machines without system LADSPA plugins.
add_library(catalogue_ladspa_fixture MODULE src/plugins/PartialInitFailureLadspa.cpp)
target_include_directories(catalogue_ladspa_fixture PRIVATE "${CMAKE_SOURCE_DIR}/include")
if(MSVC)
	target_link_options(catalogue_ladspa_fixture PRIVATE /EXPORT:ladspa_descriptor)
endif()
set_target_properties(catalogue_ladspa_fixture PROPERTIES
	LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/catalogue-ladspa-fixture"
	RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/catalogue-ladspa-fixture")
target_compile_definitions(ControlHostedDeviceCatalogueTest PRIVATE
	CATALOGUE_LADSPA_FIXTURE_PATH="$<TARGET_FILE:catalogue_ladspa_fixture>")
add_dependencies(ControlHostedDeviceCatalogueTest catalogue_ladspa_fixture)

# The proof's own wiring: the fixture directory it points LMMS_PLUGIN_DIR at,
# the module built before ctest runs, and the exports a plug-in module
# resolves its LMMS symbols from at load time (the zene executable and the
# test binaries share that requirement - src/CMakeLists.txt sets the same
# property on zene).
target_compile_definitions(MpePlaybackTest PRIVATE
	LMMS_MPE_CONSUMER_DIR="${CMAKE_CURRENT_BINARY_DIR}/mpe-test-consumer")
add_dependencies(MpePlaybackTest mpe_test_consumer)
set_target_properties(MpePlaybackTest PROPERTIES ENABLE_EXPORTS ON)
# Q050-015: the same module also logs the events an articulation sends ahead of its note.
target_compile_definitions(ArticulationPlaybackTest PRIVATE
	LMMS_MPE_CONSUMER_DIR="${CMAKE_CURRENT_BINARY_DIR}/mpe-test-consumer")
add_dependencies(ArticulationPlaybackTest mpe_test_consumer)
set_target_properties(ArticulationPlaybackTest PROPERTIES ENABLE_EXPORTS ON)


# RecordingRealtimeTest constructs a real Engine to measure the capture path
# (D9a/D9b), which needs a Qt platform plugin even though the test is guiless.
set_tests_properties(RecordingRealtimeTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# Cluster new-p15-177: SampleClipRecordTeardownTest constructs a real Engine as well.
set_tests_properties(SampleClipRecordTeardownTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(AutomationPrepassProofTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
target_compile_definitions(AutomationPrepassProofTest PRIVATE LMMS_AUTOMATION_PREPASS_DESTRUCTOR_TEST)
# ScriptDawBindingTest constructs a real Engine (mixer, script worker thread,
# ProjectJournal) and drives it through the Lua binding, so it needs the same
# headless Qt platform. ScriptDawRemovalUndoTest is the same kind of test.
set_tests_properties(ScriptDawBindingTest ScriptDawRemovalUndoTest ScriptDawModelRegistrationTest ScriptDawEffectsTest
	ScriptDawQueueFullTest ScriptDawPairReservationTest ScriptDawModelUndoStepTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# The rack command-group tests (rack.* macros and key/velocity zones) construct a
# full Engine and drive the mixer's own save/load, so they need the same
# headless Qt platform as the test above - and the developer box has no display.
set_tests_properties(RackMacrosTest RackZonesTest RackZoneRoutingTest InstrumentRoutingTest InstrumentLayersCommandsTest
	InstrumentLayerZonePublishTest InstrumentLatencyPdcTest LayerRoutedBusMixTest InstrumentLowLatencyMonitorTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# cluster new-p21-53: the add-chain undo test builds the same full Engine and Mixer.
set_tests_properties(RackAddChainUndoTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# cluster new-p10-183-port: the live key-range regression builds a full Engine and drives the
# track's live MIDI input path, so it needs the same headless Qt platform.
set_tests_properties(InstrumentLayerLiveKeyRangeTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# The #602 modulation layer's two tests build a full Engine, a real Mixer and a
# rack chain, and drive the layer's own save/load, so they need the headless Qt
# platform for the same reason. ModulationLayerProjectRoundTripTest joins them:
# it drives project.save / project.open through the registry, which is the same
# dependency.
set_tests_properties(ModulationLayerValueTest ModulationLayerTest ModulationAudioViewTest
	ControlModulatorCommandsTest ControlNoteExpressionCommandsTest
	ModulationLayerProjectRoundTripTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# AutomationRampJumpTest and AutomationRampSeekTest (new-p11-66) build a full Engine and render periods through
# Song::processNextBuffer(), so they need the headless Qt platform.
set_tests_properties(AutomationRampJumpTest AutomationRampSeekTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# SampleAccurateAutomationTest (feature row 9) builds a full Engine and the rack
# fixture's real Mixer channel, renders real audio periods through
# Song::processNextBuffer() and drives the automation.* group through the
# registry, so it needs the same headless Qt platform.
set_tests_properties(SampleAccurateAutomationTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# AutomationPreFirstValueTest (Q050-037) builds a full Engine, drives the
# render periods itself and saves/reloads a project, so it needs the headless
# Qt platform for the same reason.
set_tests_properties(AutomationPreFirstValueTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# AutomationRenderLockTest (cluster new-p12-248) builds a full Engine and drives render periods itself.
set_tests_properties(AutomationRenderLockTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# UndoBoundsTest constructs a full Engine, drives the control surface and starts
# a QThread-paced window test, so it needs the same headless Qt platform.
set_tests_properties(UndoBoundsTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
	TIMEOUT 300)
# UndoHistoryPersistenceTest (WF-033) builds a full Engine with a real
# instrument and drives project.save / project.open / control.undo.
set_tests_properties(UndoHistoryPersistenceTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
	TIMEOUT 300)
# UndoHistoryOptionsTest (WF-033) builds the same baseline (a real instrument)
# and drives project.save / project.open / control.undo.
set_tests_properties(UndoHistoryOptionsTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
	TIMEOUT 300)
# SessionCheckpointTest (Q050-044) builds a full Engine and drives script.run,
# project.open and control.undo / control.redo.
set_tests_properties(SessionCheckpointTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
	TIMEOUT 300)
set_tests_properties(SessionCheckpointBudgetTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
	TIMEOUT 300)
# SessionCheckpointRedoTest (Q050-044, new-p14-297) builds the same full Engine and drives
# project.save / project.open / control.undo / control.redo around a SAVED undo history.
set_tests_properties(SessionCheckpointRedoTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
	TIMEOUT 300)
# TakeLaneCompTest (comping: the composite and the comp.* command surface, task
# #600) and TakeLaneTest (the lane list, the clip's lane tag and the
# non-destructive property of the take audio) construct real SampleTracks with
# real SampleClips over real WAVs, and TakeLaneCompTest drives the comp.* group
# through the registry, so both need the same headless Qt platform as the tests
# above - the developer box has no display.
set_tests_properties(TakeLaneCompTest TakeLaneTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# LanesUpconvertTest (ARCH-4 S7) saves and loads real project files through
# Song directly - same headless shape as the two tests above, no window.
set_tests_properties(LanesUpconvertTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# ScenesUpconvertTest (ARCH-4 S8) saves and loads real project files through
# Song directly - same headless shape as LanesUpconvertTest, no window.
set_tests_properties(ScenesUpconvertTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# ---------------------------------------------------------------------------
# PhaseDSidechainTest loads the native Compressor module.
#
# It points LMMS_PLUGIN_DIR at a private directory holding a link to the built
# Compressor, to prove sidechain ducking through the real plugin. The path comes
# in as PART_D_COMPRESSOR_LIBRARY; until now nothing defined that macro, so the
# file could not compile and was never registered - a test that looked like
# Phase D coverage and could not run in any way. $<TARGET_FILE:> resolves to the
# built module and makes the plugin a build dependency.
# ---------------------------------------------------------------------------
add_dependencies(PhaseDSidechainTest compressor)
target_compile_definitions(PhaseDSidechainTest PRIVATE
	PART_D_COMPRESSOR_LIBRARY="$<TARGET_FILE:compressor>")
# The Compressor module is dlopen()ed, so the test binary must export the
# lmms:: core symbols the module resolves from its host (same reason
# ScriptEngineTest and PluginScanCacheTest set this). Without it the load fails
# with "undefined symbol: _ZTIN4lmms16AutomatableModelE".
set_target_properties(PhaseDSidechainTest PROPERTIES ENABLE_EXPORTS ON)

# cluster new-p16-340: CompressorExternalSidechainMidSideTest loads the built compressor module,
# so it needs the module built first and the lmms:: core symbols exported to it.
if(TARGET CompressorExternalSidechainMidSideTest)
	add_dependencies(CompressorExternalSidechainMidSideTest compressor)
	target_compile_definitions(CompressorExternalSidechainMidSideTest PRIVATE
		COMPRESSOR_LIBRARY="$<TARGET_FILE:compressor>")
	set_target_properties(CompressorExternalSidechainMidSideTest PROPERTIES ENABLE_EXPORTS ON)
endif()

# ---------------------------------------------------------------------------
# RoutingGraph on the mixer channel's effect chain (docs/ROUTING-GRAPH-LIVE.md).
#
# RoutingGraphLiveTest renders a channel whose chain is processed through a
# RoutingGraph and compares it byte-for-byte against a reference render captured
# before the graph was put on the path, then re-directs a connection and shows
# the render changes. The reference lives in tests/reference/.
# ---------------------------------------------------------------------------
target_compile_definitions(RoutingGraphLiveTest PRIVATE
	ROUTING_GRAPH_LIVE_REFERENCE_FILE="${CMAKE_CURRENT_SOURCE_DIR}/reference/routing-graph-live-render.raw"
)

# ---------------------------------------------------------------------------
# cluster new-p17-154 (BUG 13): the equivalence proof above is only a proof
# while the committed reference is there to compare against - it used to warn
# "bootstrap capture" and pass when the asset was absent. The guard re-runs that
# binary's comparison slot with the reference pointed at a file that does not
# exist, through the seam the live test reads (LMMS_ROUTING_GRAPH_REFERENCE_FILE),
# and requires the run to FAIL; its control run uses the committed asset and
# requires it to pass. $<TARGET_FILE:> plus the dependency keeps the child from
# ever being a missing or stale binary.
# ---------------------------------------------------------------------------
target_compile_definitions(RoutingGraphLiveReferenceGuardTest PRIVATE
	ROUTING_GRAPH_LIVE_REFERENCE_FILE="${CMAKE_CURRENT_SOURCE_DIR}/reference/routing-graph-live-render.raw"
	ROUTING_GRAPH_LIVE_TEST_BINARY="$<TARGET_FILE:RoutingGraphLiveTest>"
)
add_dependencies(RoutingGraphLiveReferenceGuardTest RoutingGraphLiveTest)
set_tests_properties(RoutingGraphLiveReferenceGuardTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
	TIMEOUT 300)

# VcaGroupTest (#622) constructs a full Engine and drives Mixer::masterMix()
# synchronously, the same shape as the Phase D harnesses.
set_tests_properties(VcaGroupTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(VcaRefreshAtomicityTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# PatcherCommandsTest constructs a full Engine, appends effects to a real mixer
# channel's chain and drives Mixer::masterMix() to measure that a re-wire changes
# the render, so it needs a Qt platform plugin for the same reason (guiless
# otherwise: nothing opens a window).
set_tests_properties(PatcherCommandsTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# DeltaTapTest constructs a real Engine to take its model-change guard.
set_tests_properties(DeltaTapTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# PatcherWiringPersistenceTest builds chains on a real Engine for the same reason.
set_tests_properties(PatcherWiringPersistenceTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# ControlVcaCommandsTest drives the `vca.*` command group through the registry
# and needs an Engine (the mix and the song container); guiless, so it needs a
# Qt platform plugin for the same reason the two above do. So does its sibling,
# ControlVcaEditGroupsTest - the same group's edit half, split out for the
# 500-line file ratchet.
set_tests_properties(ControlVcaCommandsTest ControlVcaEditGroupsTest ControlVcaNestTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# ClipLinkTest, ClipLinkPersistenceTest and ImportDetectionTest are the other way
# round, and cost a CI cycle to learn: the TEST may be guiless, but the BINARY is
# not. Each ends in QTEST_MAIN, and QTEST_MAIN expands to
# `QTEST_MAIN_SETUP()` -> `QApplication app(argc, argv)` whenever QT_WIDGETS_LIB is
# defined (qtest.h) - which it is for every test target here, because they all link
# `${QT_LIBRARIES}` (Qt::Widgets) and Qt defines that macro on the target's usage
# requirements. A QApplication constructor with no display is a qFatal:
#
#   qt.qpa.xcb: could not connect to display
#   qt.qpa.plugin: Could not load the Qt platform plugin "xcb" in "" even though it was found.
#   This application failed to start because no Qt platform plugin could be initialized.
#
# measured on linux-x86_64 run 35126160372 (job 104895806780): ClipLinkTest (#16),
# ClipLinkPersistenceTest (#17) and ImportDetectionTest (#57) each died as "Subprocess
# aborted" 0.2 s in, before their first line of test output - and the SAME job's own
# signal-backtrace step, which runs those binaries with QT_QPA_PLATFORM=offscreen,
# passed all of them (8/8, 4/4 and the ImportDetection cases). Reproduced on the
# developer box the moment DISPLAY is taken away:
#   env -u DISPLAY ./build/tests/ClipLinkTest   ->  EXIT=134, that message
#   env -u DISPLAY (build/tests) ctest -R "ClipLinkTest|ClipLinkPersistenceTest|ImportDetectionTest"
#                                               ->  0% tests passed, 3 tests failed out of 3,
#                                                   (Subprocess aborted) for #16, #17 and #57
# Every sibling that constructs an Engine or a control surface already registers this
# same property for the same reason. ImportDetectionTest does not need the platform
# for ITS OWN work (no Engine, no window, no widget - its cases read WAVs it writes
# itself), but the QApplication its QTEST_MAIN builds does, and QT_QPA_PLATFORM is
# also what lmms::isUnattendedRun() (src/core/UnattendedRun.cpp) reads to answer "can
# a human click here?" - so registering the platform is what makes a runner run the
# test in the headless state the product is told about, not merely what keeps it from
# aborting. Registration and comment only: no test's behaviour changes.
set_tests_properties(ClipLinkTest ClipLinkPersistenceTest LinkedClipEditsTest LinkedClipGroupEditsTest ClipOffsetFadeTest ClipOffsetFadePairTest ImportDetectionTest
	PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# The shell tests build widgets, so they need a Qt platform plugin. Their own
# main() defaults QT_QPA_PLATFORM to offscreen when no display is attached (the
# same guard MidiLearnGuiTest uses); registering it here is what makes a runner
# run them in the headless state the product is told about, not what keeps them
# from aborting.
set_tests_properties(ShellTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ShellFloatButtonTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(DesignTokensTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(TouchLayoutTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# RED regression probe for the ClipView/AutomationTrackView/PatternClipView
# friend-lookup ambiguity: clang in MS compatibility mode compiles a header-only
# probe with the TouchLayoutTest flags and must report the three ambiguity errors
# until the headers are fixed. Registered only where clang is installed; MSVC CI is covered by compiling TouchLayoutTest.cpp itself.
find_program(CLANG_COMPAT_EXECUTABLE NAMES clang++ clang)
if(CLANG_COMPAT_EXECUTABLE AND PYTHON3_EXECUTABLE)
	add_test(NAME MsFriendLookupTest
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/ms_friend_lookup_check.py
			${CMAKE_BINARY_DIR}/compile_commands.json
			${CMAKE_CURRENT_SOURCE_DIR}/src/compile/MsFriendLookupProbe.cpp
			${CLANG_COMPAT_EXECUTABLE})
endif()

set_tests_properties(NoteEditorTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(NoteMelodyTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(StepGridPanelTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(StepGridFillTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(LaneReadoutTest SampleEditorDialogTest SampleEditorDocsTest CrossfadeEditorTest MixerModesTest MixerMeteringTest WorkflowFeedbackTest
	ShellHomesTest TaskCenterTest TaskIndicatorTest CPULoadWidgetTest NStateButtonActivationTest RecordRemainingTest TransportTempoReadoutTest CpuDiagnosticsDialogTest RecordModeMenuTest CanvasKeyboardTest ItemListPanelTest ItemListButtonsTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(BackgroundTasksGuiTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(TaskIndicatorFocusCaptureTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(WaveformWidthGuiTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(MixerSelectionIdentityTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(TrackSynthesisLoadTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(AudioDeviceDiagnosticsTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" RUN_SERIAL TRUE)
set_tests_properties(MixerInsertLatencyTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(RealtimeExportMenuTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 300)
set_tests_properties(MixerStripFeaturesTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(MixerZonesTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(MixerPinnedStripsTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(DevicePanelTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(InspectorChannelRoutingTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(InspectorAddInsertCaptureTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(NoteEditorAccessibleSchemaTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(TrackManagerCpuColumnCaptureTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(NoteEditorLaneChooserCaptureTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(NoteEditorShellClearCaptureTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(EffectRackAddTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(PatcherCanvasTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(PatcherTouchTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(PluginCompatEditorProbe PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(Lv2ViewBaseLifetimeTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(SideBarCloseLifetimeTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(LibraryMenusTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(DocumentTypeMenuLabelsTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(BrowserTempoKeyGuiTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(MasteringReleaseGuiTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(MasteringChoicesGuiTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(BrowserProjectMediaTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(BrowserMissingMediaCaptureTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(BrowserResultSortCaptureTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(BrowserSearchRowsTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(PluginBrowserMenuLifetimeTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(CommandPaletteTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(CommandPaletteFocusTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(CommandFormTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(TrackHeaderOwnedDialogTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ChannelDelayFormLifetimeTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(VcaStripViewTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(RevisionsDocsTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(RevisionsWorkflowTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(SessionGridViewTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(SessionGridEnterHoldTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(SessionGridRecordTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(SessionLibrarySaveTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(SessionLibraryDefaultFolderTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(SessionCellPlaybackMenuTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(SessionTransportBarTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(PerformViewTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(MidiCommandBindingsGuiTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(MidiWorkflowBindingsGuiTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(SessionSubSceneGridTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(TouchWorkspaceTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(AccessibleShellSizingTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(AccessibleWindowHeightTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(TakeLanesPanelTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(InstrumentSetupUiTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ShortcutsPageTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ShortcutsCommandsTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ControlCommandsMacrosTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(PanelShortcutsTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(PluginShortcutsTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(StartHubTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(HelpAccessTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(AgentSurfaceReportTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(WindowSelectStartupTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(OnlineHelpNoticeTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
if(ZENE_HAVE_COLLAB)
	set_tests_properties(CollabPanelTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	set_tests_properties(MenuRefusalNoticeTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	set_tests_properties(ControlOscServerTest OscServerMenuTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
set_tests_properties(WorkspaceAccessTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(PianoRollBenchmarkTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(PianoRollRecordTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(PianoRollUndoKeyTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(PianoRollSlideChordTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(SampleEditorUndoKeyTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(TouchInstrumentSurfaceTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(StepRecorderWidgetTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(TimeLineWidgetTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# AccessibilityHelperTest constructs the shell, so it takes the same
# platform registration (040/ui-precond). WcagContrastTest is guiless and needs
# none: QColor loads no platform plugin.
set_tests_properties(AccessibilityHelperTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(AccessibilityWalkTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(NewProjectPromptTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(KnobKeyboardTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
add_test(NAME KnobAccessibleTargetSizingTest COMMAND KnobKeyboardTest accessibleTargetSurvivesKnobSizingReset)
set_tests_properties(KnobAccessibleTargetSizingTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen;ZENE_TEST_ACCESSIBLE=1")
add_test(NAME KnobAccessibleNullItemTest COMMAND KnobKeyboardTest accessibleTargetSkipsNullLayoutItems)
set_tests_properties(KnobAccessibleNullItemTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen;ZENE_TEST_ACCESSIBLE=1")
set_tests_properties(AutomationModeMenuTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(AutomationEditorEditingTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(AutomationClipDisconnectTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(AutomationDropUndoTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(VcaStripLifetimeTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(PatternTrackViewTeardownTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(TrackViewDeferredLifetimeTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(RackDeferredLifetimeTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(EffectEditorTeardownTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(LinkedModelGroupViewLifetimeTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ComboBoxMenuLifetimeTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ComboBoxMenuCaptureTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(LcdPixelWheelCaptureTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(NoteEditorFlTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(NoteEditorStepInputTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(MixerSendsOnFadersTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ArrangerTimelineTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ArrangerZoomBoundTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ArrangerTakePunchTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ArrangerFileDropTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(PatternEditorStepUndoTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(SampleClipWarpEditTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(SampleClipWarpRefusalTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(MidiClipLinkedEditTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(MidiClipLinkedTransposeTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(MidiClipStepMenuTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(MidiClipStepUndoTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(XyPadPairTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(XyPadWindowShortcutTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(TrackFolderMenuTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(TrackAddRoutingTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(TrackRouteDropTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(DrumRackPanelTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(FolderSummaryLaneTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(AutomationLaneChildGuiTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(HybridTrackGuiTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(HybridTrackRoleGuiTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(MainWindowGeometryTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(UndoHistoryPanelTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ExportQualityControlsTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ExportChannelsTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(SessionSyncActionTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(FollowActionEditorTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(PluginControlDialogsTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(GraphWaveformEditorGuiTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(BitInvaderViewLengthTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(MixerWindowsTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(MixerRoutingMatrixRefreshTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(MixerBusFreezeMenuTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(MixerChannelColorUndoTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(MixerMaskingReportWindowTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(SurroundPannerTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(EffectDeviceMenuTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(EffectDeviceMenuToggleTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ChannelPickDialogTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(EffectPickerOrganiserTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(PluginNativeEditorTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(PluginGestureUndoTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(AuHostingTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
if(TARGET aueffect AND TARGET auinstrument)
	add_dependencies(AuHostingTest aueffect auinstrument)
endif()
# Q050-481.1: the VST2 fixture (native and, where winegcc can build PE, Windows), the Carla runtime
# tools/build-carla-runtime.sh puts in <build>/carla-runtime/lib (ahead of the weak stand-in on the
# loader path), and a Wine prefix of the build's own. Without the runtime every case reports Skipped.
set(ZENE_CARLA_RUNTIME_DIR "${CMAKE_BINARY_DIR}/carla-runtime/lib" CACHE PATH
	"A real Carla runtime (libcarla_native-plugin, libcarla_host-plugin, bridges) for CarlaVst2HostingTest")
set_tests_properties(CarlaVst2HostingTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 900)
add_subdirectory(data/vst2-test-instrument)
target_compile_definitions(CarlaVst2HostingTest PRIVATE
	CARLA_VST2_NATIVE_FIXTURE_DIR="${LMMS_VST2_TEST_NATIVE_DIR}"
	CARLA_VST2_WINE_FIXTURE_DIR="${LMMS_VST2_TEST_WINE_DIR}"
	ZENE_TEST_WINEPREFIX="${CMAKE_BINARY_DIR}/carla-runtime/wineprefix"
	ZENE_CARLA_RUNTIME_DIR="${ZENE_CARLA_RUNTIME_DIR}")
add_dependencies(CarlaVst2HostingTest vst2-test-instrument)
foreach(module carlavst2 tripleoscillator vst2-test-instrument-wine)
	if(TARGET ${module})
		add_dependencies(CarlaVst2HostingTest ${module})
	endif()
endforeach()
if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.22)
	set_tests_properties(CarlaVst2HostingTest PROPERTIES
		ENVIRONMENT_MODIFICATION "LD_LIBRARY_PATH=path_list_prepend:${ZENE_CARLA_RUNTIME_DIR}")
endif()
# Q050-481.2: the VST2 test effect (native and, where winegcc can build PE, Windows) fed by the native VST2 test
# instrument, with the same Carla runtime and Wine prefix. Without the runtime every case reports Skipped.
# CarlaVst2EffectExportTest (review r1): the same environment, for the export through a stalling VST2 effect.
add_subdirectory(data/vst2-test-effect)
foreach(test CarlaVst2EffectHostingTest CarlaVst2EffectExportTest LegacyVst2ProjectTest)
	set_tests_properties(${test} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 900)
	target_compile_definitions(${test} PRIVATE
		CARLA_VST2_NATIVE_FIXTURE_DIR="${LMMS_VST2_TEST_NATIVE_DIR}"
		CARLA_VST2_WINE_FIXTURE_DIR="${LMMS_VST2_TEST_WINE_DIR}"
		CARLA_VST2_EFFECT_NATIVE_FIXTURE_DIR="${LMMS_VST2_TEST_EFFECT_NATIVE_DIR}"
		CARLA_VST2_EFFECT_WINE_FIXTURE_DIR="${LMMS_VST2_TEST_EFFECT_WINE_DIR}"
		ZENE_TEST_WINEPREFIX="${CMAKE_BINARY_DIR}/carla-runtime/wineprefix"
		ZENE_CARLA_RUNTIME_DIR="${ZENE_CARLA_RUNTIME_DIR}")
	add_dependencies(${test} vst2-test-instrument vst2-test-effect)
	foreach(module carlavst2 carlavst2effect tripleoscillator vst2-test-effect-wine)
		if(TARGET ${module})
			add_dependencies(${test} ${module})
		endif()
	endforeach()
	if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.22)
		set_tests_properties(${test} PROPERTIES
			ENVIRONMENT_MODIFICATION "LD_LIBRARY_PATH=path_list_prepend:${ZENE_CARLA_RUNTIME_DIR}")
	endif()
endforeach()
set_tests_properties(UpdateCheckTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
if(ZENE_UPDATE_CHECK_ENABLED)
	set_tests_properties(UpdateCheckWindowsTest UpdateCheckHiddenTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
set_tests_properties(ReferenceProjectPanelTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(AudioOutputStatusBoxTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(AudioOutputNoticeTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(TelemetryConsentDialogTest AafImportMenuTest TrackIconsLevelBarTest TrackGripContrastTest ArrangerKeysNavigatorTest ToolMenuAtPointerTest ArrangerClipboardKeysTest ArrangerMixedSelectionMoveTest NoteBackgroundAudioTest ArrangerOverlaysVideoLaneTest VideoClipsGuiTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(NoteTransformActionsTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(MpeInputActionTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(TempoMapPanelTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(LivecodePanelTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ArticulationMapEditorTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ExternalMidiDeviceTest ExternalDeviceCardTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(BrowserTagMenuTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(BrowserDragUrlTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(PluginBrowserRowTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(FileSearchJobTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(FileBrowserPreviewTeardownTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(VisibilitySetMenuTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(CaptureMidiMenuTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ProjectContainerSaveAsGuiTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ControlCommandsSaveVersionTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(SettingsDialogReopenTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(MidiControllerMenuTest LfoControllerUserWaveTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ControllerTemplateMenuTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(TrackRenderMenuTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(RenderMenuQueueTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(BatchFreezeTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(GrooveMenuTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ClipEditsMenuTest ClipEffectsDialogTest SampleClipWarpModeMenuTest ClipWaveformEditTest ClipWaveformOutlineTest SampleClipContextMenuTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ChainPresetMenuTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ControllerMappingEditorTest ControllerScriptTest MidiOutTimingTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(RackMenuTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(PinConnectorTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ModulatorPanelTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ChordProgressionPanelTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ScriptBudgetActionTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(EffectHostingMenuTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(FeedbackModeActionTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(SessionTuningMenuTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(MicrotunerScaleFileTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(RecordingRecoveryMenuTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(RenderPresetMenuTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(RenderRangeMenuTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# The export-dialog preset proof renders once through the dialog's own RenderManager (a real
# Engine + ProjectRenderer + AudioFileWave), so it gets the offscreen platform and a render budget.
set_tests_properties(ExportProjectDialogPresetTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 900)
# gui-1129's proof renders through the dialog too (the report it then sizes), same budget.
set_tests_properties(ExportProjectDialogReportTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 900)
set_tests_properties(PluginQuarantineMenuTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(SafeStartPromptTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(CrashReportMenuTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(MidiClockMenuTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(MidiReconnectActionTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# ThemeContrastTest reads the themes from the source tree; guiless like WcagContrastTest.
target_compile_definitions(ThemeContrastTest PRIVATE
	ZENE_THEMES_DIR="${CMAKE_SOURCE_DIR}/data/themes")
# 0.5.0 L10: DeviceCopyTest builds a drum rack from the shipped drum samples.
target_compile_definitions(DeviceCopyTest PRIVATE
	ZENE_DRUM_SAMPLES_DIR="${CMAKE_SOURCE_DIR}/data/samples/drums")
# Cluster 5743: the tests that load the amplifier / bassbooster fixtures get them built with a targeted build
# (without a module the effect tests skip or hard-fail and prove nothing).
foreach(zene_fixture_test DeviceCopyTest DeviceMovesUndoTest)
if(TARGET ${zene_fixture_test} AND TARGET amplifier)
add_dependencies(${zene_fixture_test} amplifier)
endif()
endforeach()
if(TARGET DeviceMovesUndoTest AND TARGET bassbooster)
add_dependencies(DeviceMovesUndoTest bassbooster)
endif()
target_compile_definitions(DrumRackPadsTest PRIVATE
	ZENE_DRUM_SAMPLES_DIR="${CMAKE_SOURCE_DIR}/data/samples/drums")
target_compile_definitions(DrumRackPanelTest PRIVATE
	ZENE_DRUM_SAMPLES_DIR="${CMAKE_SOURCE_DIR}/data/samples/drums")

# MasteringTest drives a real Engine and the project render path, so it needs a
# Qt platform plugin even though the test itself is guiless (same reason as
# PluginScanCacheTest above).
set_tests_properties(MasteringTest MasteringShortSourceTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# RevisionTimelineTest drives a real Engine and the `revisions.*` group through
# the registry, writes real project documents and - where the machine has git -
# runs real `git` commands, so it needs a Qt platform plugin for the same reason
# the tests above do.
set_tests_properties(RevisionTimelineTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# ProjectRestoreMissingTargetTest starts a real Engine and drives the registry's
# undo/redo, so it needs a Qt platform plugin for the same reason.
set_tests_properties(ProjectRestoreMissingTargetTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# RevisionRestoreCreatedFileUndoTest drives a real Engine through the registry,
# the same way RevisionTimelineTest does, so it needs the same Qt platform plugin.
set_tests_properties(RevisionRestoreCreatedFileUndoTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# MasteringUndoFailureTest starts a real Engine and unwinds a recorded mastering
# step, so it needs a Qt platform plugin for the same reason.
set_tests_properties(MasteringUndoFailureTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# MasteringRunReportTest starts a real Engine and completes a mastering run, so it needs a
# Qt platform plugin for the same reason.
set_tests_properties(MasteringRunReportTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# The dither and SRC-quality tests build a real Engine and drive the real
# export path (AudioFileWave writes a WAV; Sample::play resamples), so they need
# a Qt platform plugin even though the tests themselves are guiless - the same
# reason as MasteringTest above.
set_tests_properties(ExportDitherTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ExportWavDitherTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# The write-error test builds the same Engine and drives the same export path
# (and one real render through RenderManager), for the same reason.
set_tests_properties(ExportWavWriteErrorTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
if(LMMS_HAVE_OGGVORBIS)
	set_tests_properties(AudioFileOggInitTest PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
if(LMMS_HAVE_MP3LAME)
	set_tests_properties(AudioFileMP3InitTest PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
set_tests_properties(AudioResamplerRatioTest AudioResamplerPoolMemoryTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# ---------------------------------------------------------------------------
# Remote plugin host<->client contract, driven end to end.
#
# RemotePluginClientE2ETest runs a real remote plugin client
# (RemoteZynAddSubFx, the only in-tree remote client that starts headless)
# through a real host, and pins the shared-audio-block layout with a
# hand-written client that speaks the same protocol and writes a known planar
# pattern (tests/src/plugins/FakeRemotePluginClient.cpp). The fake client uses
# POSIX sockets and shm_open directly, so it is only built on non-Windows
# hosts; the test reports that half as unexercised everywhere it is absent.
# ---------------------------------------------------------------------------
if(NOT WIN32)
	add_executable(FakeRemotePluginClient
		src/plugins/FakeRemotePluginClient.cpp
	)
	target_compile_features(FakeRemotePluginClient PRIVATE cxx_std_20)
	target_compile_definitions(RemotePluginClientE2ETest PRIVATE
		REMOTE_PLUGIN_E2E_FAKE_CLIENT="$<TARGET_FILE:FakeRemotePluginClient>"
	)
	add_dependencies(RemotePluginClientE2ETest FakeRemotePluginClient)
endif()

if(TARGET RemoteZynAddSubFx)
	target_compile_definitions(RemotePluginClientE2ETest PRIVATE
		REMOTE_PLUGIN_E2E_CLIENT_DIR="$<TARGET_FILE_DIR:RemoteZynAddSubFx>"
	)
	add_dependencies(RemotePluginClientE2ETest RemoteZynAddSubFx)
endif()

# The test constructs a full Engine and spawns the real client executable, so
# it needs a Qt platform plugin even though it is guiless (same reason as
# PluginPortsMigrationTest).
set_tests_properties(RemotePluginClientE2ETest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# StemExportTest drives the real render path (Engine + RenderManager +
# ProjectRenderer + AudioFileWave) on a project it writes to a temporary
# directory, so it needs the same headless Qt platform as the test above.
set_tests_properties(StemExportTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# PluginLogoResourceTest loads a QPixmap through the product's own artwork search
# path, so it needs a QGuiApplication and therefore a Qt platform plugin.  It
# exists because a resource that does not resolve is silent: embed::loadSvgPixmap
# warns and returns a 1x1 transparent pixmap, so nothing fails while every plugin
# dialog renders blank.
set_tests_properties(PluginLogoResourceTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# ---------------------------------------------------------------------------
# Part C (task #585) - behaviour-preservation harness for the AudioPorts
# plugin migration.
#
# The pre-migration DSP sources are extracted verbatim from the base commit
# 4ac5c3e38 into tests/reference/ (blob ids in tests/reference/ORIGIN.tsv,
# re-extract with tests/reference/extract-reference-sources.sh) and built here
# into partc_ref_* modules with the same PLUGIN_NAME define the real plugins
# use. PluginPortsMigrationReference renders them through the normal plugin
# entry point; PluginPortsMigrationTest renders the migrated plugins built by
# the normal build and compares both renders sample-exactly.
# ---------------------------------------------------------------------------
set(PART_C_REFERENCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/reference")

set(PART_C_REFERENCE_MODULES
	"amplifier|Amplifier|Amplifier.cpp|AmplifierControls.cpp|AmplifierControlDialog.cpp"
	"bassbooster|BassBooster|BassBooster.cpp|BassBoosterControls.cpp|BassBoosterControlDialog.cpp"
	"bitcrush|Bitcrush|Bitcrush.cpp|BitcrushControls.cpp|BitcrushControlDialog.cpp"
	"dualfilter|DualFilter|DualFilter.cpp|DualFilterControls.cpp|DualFilterControlDialog.cpp"
	"waveshaper|WaveShaper|WaveShaper.cpp|WaveShaperControls.cpp|WaveShaperControlDialog.cpp"
	"flanger|Flanger|FlangerEffect.cpp|FlangerControls.cpp|FlangerControlsDialog.cpp|MonoDelay.cpp"
	"delay|Delay|DelayEffect.cpp|DelayControls.cpp|DelayControlsDialog.cpp|Lfo.cpp|StereoDelay.cpp"
	"compressor|Compressor|Compressor.cpp|CompressorControls.cpp|CompressorControlDialog.cpp"
	"crossovereq|CrossoverEQ|CrossoverEQ.cpp|CrossoverEQControls.cpp|CrossoverEQControlDialog.cpp"
	"dynamicsprocessor|DynamicsProcessor|DynamicsProcessor.cpp|DynamicsProcessorControls.cpp|DynamicsProcessorControlDialog.cpp"
	"lomm|LOMM|LOMM.cpp|LOMMControls.cpp|LOMMControlDialog.cpp"
	"multitapecho|MultitapEcho|MultitapEcho.cpp|MultitapEchoControls.cpp|MultitapEchoControlDialog.cpp"
	"reverbsc|ReverbSC|ReverbSC.cpp|ReverbSCControls.cpp|ReverbSCControlDialog.cpp|base.c|revsc.c|dcblock.c"
	"stereoenhancer|StereoEnhancer|StereoEnhancer.cpp|StereoEnhancerControls.cpp|StereoEnhancerControlDialog.cpp"
	"stereomatrix|StereoMatrix|StereoMatrix.cpp|StereoMatrixControls.cpp|StereoMatrixControlDialog.cpp"
	# Slice 3 (task #589): analysers, Dispersion, granular shifter and Eq.
	"dispersion|Dispersion|Dispersion.cpp|DispersionControls.cpp|DispersionControlDialog.cpp"
	"vectorscope|Vectorscope|Vectorscope.cpp|VecControls.cpp|VecControlsDialog.cpp|VectorView.cpp"
	"analyzer|SpectrumAnalyzer|Analyzer.cpp|SaControls.cpp|SaControlsDialog.cpp|SaProcessor.cpp|SaSpectrumView.cpp|SaWaterfallView.cpp"
	"granularpitchshifter|GranularPitchShifter|GranularPitchShifterEffect.cpp|GranularPitchShifterControls.cpp|GranularPitchShifterControlDialog.cpp"
	"eq|Eq|EqEffect.cpp|EqControls.cpp|EqControlsDialog.cpp|EqCurve.cpp|EqParameterWidget.cpp|EqSpectrumView.cpp"
	# Slice 4 (task #589): synth instruments.
	"freeboy|FreeBoy|FreeBoy.cpp|FreeBoy.h|GbApuWrapper.cpp|GbApuWrapper.h"
	"nes|Nes|Nes.cpp|Nes.h"
	"sid|Sid|SidInstrument.cpp|SidInstrument.h"
	"opulenz|OpulenZ|OpulenZ.cpp|OpulenZ.h"
	"sfxr|Sfxr|Sfxr.cpp|Sfxr.h"
	"bitinvader|BitInvader|BitInvader.cpp|BitInvader.h"
	"watsyn|Watsyn|Watsyn.cpp|Watsyn.h"
	"xpressive|Xpressive|Xpressive.cpp|Xpressive.h|ExprSynth.cpp|ExprSynth.h"
	"vibedstrings|Vibed|Vibed.cpp|Vibed.h|NineButtonSelector.cpp|NineButtonSelector.h|VibratingString.cpp|VibratingString.h"
	"kicker|Kicker|Kicker.cpp|Kicker.h|KickerOsc.h"
	# Slice 5 (task #589): multi-oscillator and sample-playback instruments.
	"tripleoscillator|TripleOscillator|TripleOscillator.cpp|TripleOscillator.h"
	"monstro|Monstro|Monstro.cpp|Monstro.h"
	"organic|Organic|Organic.cpp|Organic.h"
	"audiofileprocessor|AudioFileProcessor|AudioFileProcessor.cpp|AudioFileProcessor.h|AudioFileProcessorView.cpp|AudioFileProcessorView.h|AudioFileProcessorWaveView.cpp|AudioFileProcessorWaveView.h"
	# Slice 6 (task #589): LADSPA host and the Lb302 bass synth.
	"lb302|Lb302|Lb302.cpp|Lb302.h"
	"ladspaeffect|LadspaEffect|LadspaEffect.cpp|LadspaEffect.h|LadspaControls.cpp|LadspaControls.h|LadspaControlDialog.cpp|LadspaControlDialog.h|LadspaMatrixControlDialog.cpp|LadspaMatrixControlDialog.h|LadspaSubPluginFeatures.cpp|LadspaSubPluginFeatures.h|LadspaWidgetFactory.cpp|LadspaWidgetFactory.h"
	# Slice 7 (task #589): the last in-tree legacy-API plugins.
	"frequencyshifter|FrequencyShifter|FrequencyShifterEffect.cpp|FrequencyShifterControls.cpp|FrequencyShifterControlDialog.cpp|HilbertTransform.h"
	"oscilloscope|Oscilloscope|Oscilloscope.cpp|OscilloscopeControls.cpp|OscilloscopeControlDialog.cpp|OscilloscopeGraph.cpp|OscilloscopeGraph.h"
	"slewdistortion|SlewDistortion|SlewDistortion.cpp|SlewDistortionControls.cpp|SlewDistortionControlDialog.cpp"
)

# Slice 8 (task #589): the external-asset hosts. Each entry is only added when
# the build actually has the dependency (mirroring the guard in the plugin's
# own CMakeLists.txt) and, for Sf2Player, when a soundfont exists to render -
# a module the harness cannot drive would compare silence with silence and
# prove nothing.
if(LMMS_HAVE_LV2)
	list(APPEND PART_C_REFERENCE_MODULES
		"lv2effect|Lv2Effect|Lv2Effect.cpp|Lv2Effect.h|Lv2FxControls.cpp|Lv2FxControls.h|Lv2FxControlDialog.cpp|Lv2FxControlDialog.h"
		"lv2instrument|Lv2Instrument|Lv2Instrument.cpp|Lv2Instrument.h")
endif()
# MX-157 (BUGS 11.34): the LV2 instrument fixture - a bundle whose instance reports a latency on its
# latency port when LV2_TEST_INSTRUMENT_LATENCY is set - is InstrumentLatencyPdcTest's LV2 subject.
# It is Lv2StateTest's subject too: a real LV2 plug-in is what makes a state restore attempt
# (and its failure) possible without a plug-in installed on the machine.
if(LMMS_HAVE_LV2 AND TARGET lv2instrument AND (TARGET InstrumentLatencyPdcTest OR TARGET Lv2StateTest OR TARGET Lv2MidiHandoffTest OR TARGET Lv2ViewBaseLifetimeTest))
	add_subdirectory(data/lv2-test-instrument)
	get_filename_component(LMMS_LV2_LATENCY_FIXTURE_DIR "${LMMS_LV2_TEST_INSTRUMENT_BUNDLE}" DIRECTORY)
	if(TARGET InstrumentLatencyPdcTest)
		target_compile_definitions(InstrumentLatencyPdcTest PRIVATE
			LV2_TEST_INSTRUMENT_DIR="${LMMS_LV2_LATENCY_FIXTURE_DIR}")
		add_dependencies(InstrumentLatencyPdcTest lv2instrument lv2-test-instrument)
	endif()
	if(TARGET Lv2StateTest)
		target_compile_definitions(Lv2StateTest PRIVATE
			LV2_TEST_INSTRUMENT_DIR="${LMMS_LV2_LATENCY_FIXTURE_DIR}")
		add_dependencies(Lv2StateTest lv2instrument lv2-test-instrument)
	endif()
	if(TARGET Lv2MidiHandoffTest)
		target_compile_definitions(Lv2MidiHandoffTest PRIVATE
			LV2_TEST_INSTRUMENT_DIR="${LMMS_LV2_LATENCY_FIXTURE_DIR}")
		add_dependencies(Lv2MidiHandoffTest lv2instrument lv2-test-instrument)
	endif()
	# cluster new-p15-105 round 2: the LV2 help-window lifetime regression drives the same
	# fixture (it carries an rdfs:comment now), so it needs no system-installed LV2 effect.
	if(TARGET Lv2ViewBaseLifetimeTest)
		target_compile_definitions(Lv2ViewBaseLifetimeTest PRIVATE
			LV2_TEST_INSTRUMENT_DIR="${LMMS_LV2_LATENCY_FIXTURE_DIR}")
		add_dependencies(Lv2ViewBaseLifetimeTest lv2instrument lv2-test-instrument)
	endif()
endif()
find_file(PART_C_SF2_FILE NAMES FluidR3_GM.sf2 default-GM.sf2
	HINTS /usr/share/sounds/sf2 /usr/local/share/sounds/sf2)
if(LMMS_HAVE_FLUIDSYNTH AND PART_C_SF2_FILE)
	list(APPEND PART_C_REFERENCE_MODULES
		"sf2player|Sf2Player|Sf2Player.cpp|Sf2Player.h|PatchesDialog.cpp|PatchesDialog.h|PatchesDialog.ui")
endif()
# GigPlayer renders from a .gig instrument file. With no file to load, both the
# migrated and the reference host render silence and the sample-exact
# comparison proves nothing, so the module is only added when the dependency
# AND an instrument file are both present. tests/data/gigproof/sine440.gig is
# vendored for exactly this purpose (see its README for provenance and how to
# regenerate it); the test reports gigplayer as UNPROVEN when it is absent.
find_file(PART_C_GIG_FILE NAMES sine440.gig
	HINTS "${CMAKE_SOURCE_DIR}/tests/data/gigproof"
	      "${CMAKE_SOURCE_DIR}/../tests/data/gigproof")
if(LMMS_HAVE_GIG AND PART_C_GIG_FILE)
	list(APPEND PART_C_REFERENCE_MODULES
		"gigplayer|GigPlayer|GigPlayer.cpp|GigPlayer.h|PatchesDialog.cpp|PatchesDialog.h|PatchesDialog.ui")
endif()
# Mallets renders from the STK rawwave directory; without it the instrument
# latches m_filesMissing in its constructor and renders silence, which would
# make the sample-exact comparison vacuous. So the module is only added when
# the waves are actually present.
find_path(PART_C_STK_DIR NAMES sinewave.raw
	HINTS "${CMAKE_SOURCE_DIR}/thirdparty/stk-rawwaves"
	      "${CMAKE_SOURCE_DIR}/../thirdparty/stk-rawwaves"
	      /usr/share/stk/rawwaves /usr/local/share/stk/rawwaves)
if(LMMS_HAVE_STK AND PART_C_STK_DIR)
	list(APPEND PART_C_REFERENCE_MODULES
		"malletsstk|Stk/Mallets|Mallets.cpp|Mallets.h")
endif()

set(PART_C_REFERENCE_TARGETS "")
set(PART_C_MIGRATED_TARGETS "")
set(PART_C_REFERENCE_DEFINITIONS "")
set(PART_C_MIGRATED_DEFINITIONS "")

# --- MSVC: the reference modules link one at a time ---------------------------
# CI msvc-x64 (job 103701272689, run 34748733618, edge 824/2190) failed the build
# on one of these modules, and not on a symbol error:
#
#   FAILED: [code=1] tests/partc_ref_bassbooster.dll
#   ... cmd.exe /C "cd . && ccache "cmake" -E vs_link_dll ... -- link.exe ... && cmd.exe
#        /C "cd /D ...\build\tests && C:\vcpkg\vcpkg.exe z-applocal
#           --target-binary=...build/tests/partc_ref_bassbooster.dll
#           --installed-bin-dir=...build/vcpkg_installed/x64-windows/bin""
#   The process cannot access the file because it is being used by another process.
#
# The job's whole log carries no LNK2005, LNK1169, LNK2019 or LNK1120 (grep count
# 0), so this is NOT the duplicate-symbol collision the two VST3 modules hit
# (plugins/Vst3Effect/CMakeLists.txt) and /FORCE:MULTIPLE is the wrong tool: it
# would suppress nothing and fix nothing. The only diagnostic is a Win32 sharing
# violation, charged to the module because that is the edge the failing command
# belongs to - the vcpkg toolchain appends `vcpkg z-applocal` as a POST_BUILD step
# of every MODULE/SHARED target in a Windows triplet (scripts/buildsystems/vcpkg.cmake,
# the add_library wrapper) and CMake chains it into the link rule. z-applocal copies
# that binary's imported vcpkg dependency DLLs into the binary's own directory
# (vcpkg-tool commands.z-applocal.cpp: deploy_binary -> copy_file into
# target_binary_dir), and every module above maps to build\tests. They also link in
# one burst - all 41 of them between 09:13:40 and 09:13:47 in the passing run
# 34748729956 - several at a time, and they link *before* the 75 test executables and
# the test-double module that share that directory. So they are the ones whose
# post-link steps really do copy the shared dependency DLLs; every later link into
# build\tests finds those files present and skips them. Two of those copies racing
# over the same destination file is the sharing violation, and the module that loses
# that race is reported as a build failure even though its own link succeeded
# (bassbooster's four objects compile and its link is clean in every other msvc-x64
# run, and in the main-branch run of the identical commit).
#
# vcpkg's own knob for this class, X_VCPKG_APPLOCAL_DEPS_SERIALIZED, passes
# USES_TERMINAL only from the toolchain's add_executable wrapper - the add_library
# wrapper never sets it - so it cannot cover a MODULE target. A Ninja pool of one
# (ninja is the Windows generator) orders these links, and with them their post-link
# steps, against each other and nothing else, and it cannot hide a real link error.
# HONEST LIMIT - CLOSED. This note used to end: "this closes the window the
# race needs, the first burst of writers into a fresh build	ests. If a later
# change makes another target in this file the first writer into that directory,
# the same property belongs on it too, or on every target here via
# CMAKE_JOB_POOL_LINK." A later change did exactly that: run 34794059702 failed
# the build on `[2411/2443] Linking CXX executable tests\RoutingGraphTest.exe`
# with the same bare `Access is denied.` and no LNK/C diagnostic, and a test
# executable is not a MODULE, so the per-target property below never covered it.
# The property now lives at the top of this file, on EVERY target built from
# it, via CMAKE_JOB_POOL_LINK (see the note there); the loop below keeps its own
# explicit set only so a target created before that variable were ever set is
# still covered. Nothing here is the remedy: it is the record of the race.
#
# The declaration of the pool lives at the top of this file with the variable.
# Ninja errors if a rule names a pool JOB_POOLS does not declare, so a
# set_property(TARGET ... JOB_POOL_LINK ...) without it must never be added
# without the GLOBAL declaration beside it.

foreach(ENTRY IN LISTS PART_C_REFERENCE_MODULES)
	string(REPLACE "|" ";" FIELDS "${ENTRY}")
	list(GET FIELDS 0 PLUGIN_ID)
	list(GET FIELDS 1 PLUGIN_DIR)
	list(REMOVE_AT FIELDS 0 1)

	set(PLUGIN_SOURCES "")
	foreach(SRC IN LISTS FIELDS)
		list(APPEND PLUGIN_SOURCES "${PART_C_REFERENCE_DIR}/${PLUGIN_DIR}/${SRC}")
	endforeach()

	if(PLUGIN_ID STREQUAL "delay" OR PLUGIN_ID STREQUAL "compressor" OR PLUGIN_ID STREQUAL "eq")
		# EqFader is header-only; AUTOMOC needs the header to emit its
		# metaobject and vtable, which DelayControlsDialog.cpp and
		# CompressorControlDialog.cpp reference.
		list(APPEND PLUGIN_SOURCES "${PART_C_REFERENCE_DIR}/Eq/EqFader.h")
	endif()

	add_library(partc_ref_${PLUGIN_ID} MODULE ${PLUGIN_SOURCES})
	if(MSVC)
		# The link and its post-link applocal step, one target at a time. This is
		# now the directory-wide default via CMAKE_JOB_POOL_LINK; set explicitly
		# here too so the property is on the target whatever the variable did.
		set_property(TARGET partc_ref_${PLUGIN_ID} PROPERTY JOB_POOL_LINK zene_tests_link)
	endif()
	target_include_directories(partc_ref_${PLUGIN_ID} PRIVATE
		"${PART_C_REFERENCE_DIR}"
		"${PART_C_REFERENCE_DIR}/${PLUGIN_DIR}"
		"${PART_C_REFERENCE_DIR}/Eq"
		$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	)
	target_compile_definitions(partc_ref_${PLUGIN_ID} PRIVATE PLUGIN_NAME=${PLUGIN_ID})
	target_compile_features(partc_ref_${PLUGIN_ID} PRIVATE cxx_std_20)
	target_link_libraries(partc_ref_${PLUGIN_ID} PRIVATE zene ${QT_LIBRARIES})
	# The reference sources are verbatim copies of the pre-migration plugin
	# (git blob ids in tests/reference/ORIGIN.tsv), so they cannot be edited the
	# way the migrated plugin was: rewriting one would destroy the evidence the
	# harness compares against. Under Qt 6 the frozen GUI code calls
	# QMouseEvent::x()/y(), which Qt 6 deprecates, and USE_WERROR promotes that
	# deprecation to an error on any compiler that does not treat Qt's
	# angle-bracket headers as external (MSVC's /external:anglebrackets hides it
	# there). The deprecation is not actionable in frozen evidence, so the
	# reference targets - and only they - opt out of it.
	target_compile_options(partc_ref_${PLUGIN_ID} PRIVATE
		$<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang,AppleClang>:-Wno-deprecated-declarations>)
	set_target_properties(partc_ref_${PLUGIN_ID} PROPERTIES PREFIX "" OUTPUT_NAME "partc_ref_${PLUGIN_ID}")

	# Slice 4 (task #589): instruments whose plugin CMakeLists.txt links extra
	# targets or sets extra defines - mirror them so the reference module is
	# built exactly like the pre-migration plugin was.
	if(PLUGIN_ID STREQUAL "slewdistortion")
		# The plugin links hiir itself; OversamplingHelpers.h pulls in the
		# hiir up/down-sampler headers.
		target_link_libraries(partc_ref_slewdistortion PRIVATE hiir)
	elseif(PLUGIN_ID STREQUAL "freeboy")
		target_link_libraries(partc_ref_freeboy PRIVATE gme)
	elseif(PLUGIN_ID STREQUAL "sid")
		target_link_libraries(partc_ref_sid PRIVATE resid)
	elseif(PLUGIN_ID STREQUAL "opulenz")
		target_link_libraries(partc_ref_opulenz PRIVATE adplug)
	elseif(PLUGIN_ID STREQUAL "watsyn")
		target_link_libraries(partc_ref_watsyn PRIVATE SampleRate::samplerate)
	elseif(PLUGIN_ID STREQUAL "xpressive")
		target_link_libraries(partc_ref_xpressive PRIVATE exprtk)
		# exprtk.hpp blows past the object-file section limit; the reference target
		# compiles the same header as the plugin, so it needs the same escape hatch
		# (CI mingw64: "/tmp/cc….s: Fatal error: … ExprSynth.cpp.obj: 'file too big'").
		# MSVC wants /bigobj, mingw wants the assembler-level flag.
		if(MSVC)
			target_compile_options(partc_ref_xpressive PRIVATE /bigobj)
		elseif(LMMS_BUILD_WIN32 OR LMMS_BUILD_CYGWIN)
			target_compile_options(partc_ref_xpressive PRIVATE -Wa,-mbig-obj)
		endif()
		target_compile_definitions(partc_ref_xpressive PRIVATE
			exprtk_disable_sc_andor
			exprtk_disable_return_statement
			exprtk_disable_break_continue
			exprtk_disable_comments
			exprtk_disable_string_capabilities
			exprtk_disable_rtl_io_file
			exprtk_disable_rtl_vecops)
	elseif(PLUGIN_ID STREQUAL "sf2player")
		# Mirror plugins/Sf2Player/CMakeLists.txt: fluidsynth + samplerate,
		# and PatchesDialog.ui is built with AUTOUIC like the real plugin.
		set_target_properties(partc_ref_sf2player PROPERTIES AUTOUIC ON)
		target_link_libraries(partc_ref_sf2player PRIVATE fluidsynth SampleRate::samplerate)
	elseif(PLUGIN_ID STREQUAL "gigplayer")
		# Mirror plugins/GigPlayer/CMakeLists.txt: libgig include dirs, the
		# forced exceptions libgig needs to not crash, samplerate link.
		set_target_properties(partc_ref_gigplayer PROPERTIES AUTOUIC ON)
		target_include_directories(partc_ref_gigplayer SYSTEM PRIVATE ${GIG_INCLUDE_DIRS})
		if(NOT MSVC)
			# -fexceptions is GNU-style: MSVC ignores it and enables C++
			# exceptions by default, so the guard mirrors plugins/GigPlayer/CMakeLists.txt.
			target_compile_options(partc_ref_gigplayer PRIVATE -fexceptions)
		endif()
		# The plugin does link_directories(${GIG_LIBRARY_DIRS}) before linking
		# ${GIG_LIBRARIES}; without the directory the reference target's link fails on
		# systems where libgig lives outside the default search path
		# (CI macos-arm64: "ld: library 'gig' not found").
		if(GIG_LIBRARY_DIRS)
			target_link_directories(partc_ref_gigplayer PRIVATE ${GIG_LIBRARY_DIRS})
		endif()
		target_link_libraries(partc_ref_gigplayer PRIVATE
			SampleRate::samplerate ${GIG_LIBRARIES})
	elseif(PLUGIN_ID STREQUAL "malletsstk")
		target_link_libraries(partc_ref_malletsstk PRIVATE unofficial::libstk::libstk)
	elseif(PLUGIN_ID STREQUAL "lv2effect" OR PLUGIN_ID STREQUAL "lv2instrument")
		# The LV2/Lilv/Suil headers the plugins include; the libraries arrive
		# through lmmsobjs, which both harness binaries link.
		target_include_directories(partc_ref_${PLUGIN_ID} PRIVATE
			${LV2_INCLUDE_DIRS} ${Lilv_INCLUDE_DIRS} ${SUIL_INCLUDE_DIRS})
	endif()

	list(APPEND PART_C_REFERENCE_TARGETS partc_ref_${PLUGIN_ID})
	list(APPEND PART_C_MIGRATED_TARGETS ${PLUGIN_ID})
	list(APPEND PART_C_REFERENCE_DEFINITIONS
		"PART_C_REF_${PLUGIN_ID}=\"$<TARGET_FILE:partc_ref_${PLUGIN_ID}>\"")
	list(APPEND PART_C_MIGRATED_DEFINITIONS
		"PART_C_MIGRATED_${PLUGIN_ID}=\"$<TARGET_FILE:${PLUGIN_ID}>\"")
endforeach()

# ExprFront's allocation-failure path is compiled from the product source so
# the test observes its constructor and destructor directly. Keep the CTest
# name aligned with the Xpressive expression frontend test family.
add_executable(ExprSynthAllocationTest
	src/plugins/ExprSynthAllocationTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/Xpressive/ExprSynth.cpp
)
# The CTest name matches the target and the source file, so a harness that
# rebuilds the changed test targets rebuilds this one (see ExprSynthTest above).
add_test(NAME ExprSynthAllocationTest COMMAND ExprSynthAllocationTest)
target_include_directories(ExprSynthAllocationTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/Xpressive
)
target_static_libraries(ExprSynthAllocationTest PRIVATE lmmsobjs)
target_link_libraries(ExprSynthAllocationTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
	exprtk
)
target_compile_features(ExprSynthAllocationTest PRIVATE cxx_std_20)
target_compile_definitions(ExprSynthAllocationTest PRIVATE
	exprtk_disable_sc_andor
	exprtk_disable_return_statement
	exprtk_disable_break_continue
	exprtk_disable_comments
	exprtk_disable_string_capabilities
	exprtk_disable_rtl_io_file
	exprtk_disable_rtl_vecops
)
if(MSVC)
	target_compile_options(ExprSynthAllocationTest PRIVATE /bigobj)
elseif(LMMS_BUILD_WIN32 OR LMMS_BUILD_CYGWIN)
	target_compile_options(ExprSynthAllocationTest PRIVATE -Wa,-mbig-obj)
endif()
set_tests_properties(ExprSynthAllocationTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
)

# Slice 6 (task #589): LadspaEffect resolves its LADSPA libraries through
# LADSPA_PATH at runtime, and both the test and the reference renderer have to
# point at the in-tree SWH builds. The dir is taken from the plugin targets so
# no path is hardcoded; the two plugins the harness uses are also added as
# build dependencies of the test so they exist before ctest runs.
set(PART_C_LADSPA_TARGETS "")
if(TARGET amp_1181 AND TARGET dj_eq_1901)
	list(APPEND PART_C_REFERENCE_DEFINITIONS
		"PART_C_LADSPA_DIR=\"$<TARGET_FILE_DIR:amp_1181>\"")
	list(APPEND PART_C_MIGRATED_DEFINITIONS
		"PART_C_LADSPA_DIR=\"$<TARGET_FILE_DIR:amp_1181>\"")
	list(APPEND PART_C_LADSPA_TARGETS amp_1181 dj_eq_1901)
	add_library(partial_init_failure_ladspa MODULE
		src/plugins/PartialInitFailureLadspa.cpp)
	target_include_directories(partial_init_failure_ladspa PRIVATE
		${CMAKE_SOURCE_DIR}/include)
	target_compile_features(partial_init_failure_ladspa PRIVATE cxx_std_20)
	if(MSVC)
		target_link_options(partial_init_failure_ladspa PRIVATE /EXPORT:ladspa_descriptor
			/EXPORT:partial_init_failure_reset /EXPORT:partial_init_failure_instantiations
			/EXPORT:partial_init_failure_cleanups)
	endif()
	set_target_properties(partial_init_failure_ladspa PROPERTIES
		PREFIX ""
		OUTPUT_NAME "partial_init_failure"
		LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ladspa-fixtures"
		RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/ladspa-fixtures")
	list(APPEND PART_C_LADSPA_TARGETS partial_init_failure_ladspa)
endif()

# Slice 8 (task #589): runtime assets. The STK rawwaves are vendored in the
# tree, so Mallets reads the same directory in both processes; the soundfont
# path is only defined when one was found, which is also what gates the
# sf2player module above.
if(TARGET malletsstk)
	list(APPEND PART_C_REFERENCE_DEFINITIONS "PART_C_STK_DIR=\"${PART_C_STK_DIR}\"")
	list(APPEND PART_C_MIGRATED_DEFINITIONS "PART_C_STK_DIR=\"${PART_C_STK_DIR}\"")
endif()
if(PART_C_SF2_FILE)
	list(APPEND PART_C_REFERENCE_DEFINITIONS "PART_C_SF2_FILE=\"${PART_C_SF2_FILE}\"")
	list(APPEND PART_C_MIGRATED_DEFINITIONS "PART_C_SF2_FILE=\"${PART_C_SF2_FILE}\"")
endif()
if(PART_C_GIG_FILE)
	list(APPEND PART_C_REFERENCE_DEFINITIONS "PART_C_GIG_FILE=\"${PART_C_GIG_FILE}\"")
	list(APPEND PART_C_MIGRATED_DEFINITIONS "PART_C_GIG_FILE=\"${PART_C_GIG_FILE}\"")
endif()

add_executable(PluginPortsMigrationReference
	src/plugins/PluginPortsMigrationReference.cpp
	src/plugins/PluginPortsHarness.h
)
target_include_directories(PluginPortsMigrationReference PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
)
target_static_libraries(PluginPortsMigrationReference PRIVATE lmmsobjs)
target_link_libraries(PluginPortsMigrationReference PRIVATE ${QT_LIBRARIES})
target_compile_features(PluginPortsMigrationReference PRIVATE cxx_std_20)
target_compile_definitions(PluginPortsMigrationReference PRIVATE
	LMMS_TESTING
	${PART_C_REFERENCE_DEFINITIONS}
)
set_target_properties(PluginPortsMigrationReference PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(PluginPortsMigrationReference ${PART_C_REFERENCE_TARGETS})

add_executable(PluginPortsMigrationTest
	src/plugins/PluginPortsMigrationTest.cpp
	src/plugins/PluginPortsHarness.h
	# Cluster new-p21-207: the regression constructs the plain LADSPA control
	# dialog (createView returns the matrix dialog), so compile it in.
	${CMAKE_SOURCE_DIR}/plugins/LadspaEffect/LadspaControlDialog.cpp
	${CMAKE_SOURCE_DIR}/plugins/LadspaEffect/LadspaControlDialog.h
	# Cluster new-p14-129: the regression also constructs the matrix control
	# dialog (the view createView() hands out) and emits the controls model's
	# effectModelChanged signal on the live model, so compile those in too.
	${CMAKE_SOURCE_DIR}/plugins/LadspaEffect/LadspaMatrixControlDialog.cpp
	${CMAKE_SOURCE_DIR}/plugins/LadspaEffect/LadspaMatrixControlDialog.h
	${CMAKE_SOURCE_DIR}/plugins/LadspaEffect/LadspaControls.cpp
	${CMAKE_SOURCE_DIR}/plugins/LadspaEffect/LadspaControls.h
	${CMAKE_SOURCE_DIR}/plugins/LadspaEffect/LadspaWidgetFactory.cpp
	${CMAKE_SOURCE_DIR}/plugins/LadspaEffect/LadspaWidgetFactory.h
)
add_test(NAME PluginPortsMigrationTest COMMAND PluginPortsMigrationTest)
# FreeBoy's focused voice-pool regressions share the migration harness because
# it already hosts the real plugin module and a headless audio engine.
add_test(NAME FreeBoy COMMAND PluginPortsMigrationTest freeBoyExhaustedNoteRetriesWhenVoiceFrees)
add_test(NAME FreeBoyPoolReclamation COMMAND PluginPortsMigrationTest freeBoyOldSampleRatePoolsAreReclaimed)
add_test(NAME FreeBoySampleRateHandoff COMMAND PluginPortsMigrationTest freeBoySampleRatePoolHandoffIsRealtimeSafe)
# The harness constructs a full Engine, which needs a Qt platform plugin even
# though the test itself is guiless. Without this, ctest aborts before the first
# assertion on any machine with no display (CI, headless shell).
set_tests_properties(PluginPortsMigrationTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(FreeBoy FreeBoyPoolReclamation FreeBoySampleRateHandoff PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# Cluster new-p15-71: a full-scale 24-bit GIG sample has to render at the same
# level as the full-scale 16-bit path, not at half of it.
add_test(NAME GigPlayer24BitFullScale COMMAND PluginPortsMigrationTest gigplayer24BitSamplePlaysAtFullScale)
set_tests_properties(GigPlayer24BitFullScale PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# Cluster new-p23-106: a GIG file that cannot be opened has to be reported
# instead of silently leaving an empty instrument. Registered only where the
# module is built and a test host can load it - the same condition as the slot
# itself (see the declaration in PluginPortsMigrationTest.cpp), so it is never
# a name ctest cannot find and never passes for want of a case to run.
if(LMMS_HAVE_GIG AND PART_C_GIG_FILE AND NOT WIN32)
	add_test(NAME GigPlayerReportsAFailedOpen
		COMMAND PluginPortsMigrationTest gigplayerReportsAFileItCannotOpen)
	set_tests_properties(GigPlayerReportsAFailedOpen PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
# Cluster new-p10-163: the random dimension selects from its zone count, not
# its bit width. Registered only where the module is built and a test host
# can load it, the same condition as the slot itself.
if(LMMS_HAVE_GIG AND PART_C_GIG_FILE AND NOT WIN32)
	add_test(NAME GigPlayerRandomDimension
		COMMAND PluginPortsMigrationTest gigplayerRandomDimensionUsesZoneCount)
	set_tests_properties(GigPlayerRandomDimension PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
# Cluster new-p9-326: the focused OpulenZ held-note regression. It runs in the
# PluginPortsMigrationTest executable (the plugin-module host it needs lives
# there), so the registration is a second ctest entry over the same binary.
add_test(NAME OpulenZ COMMAND PluginPortsMigrationTest opulenzReappliesVelocityScalingToHeldVoice)
set_tests_properties(OpulenZ PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
add_test(NAME OpulenZSpanSize COMMAND PluginPortsMigrationTest opulenzRendersTheProvidedSpanSize)
set_tests_properties(OpulenZSpanSize PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
add_test(NAME OpulenZZeroFrameCount COMMAND PluginPortsMigrationTest opulenzZeroFrameCountStopsLoop)
set_tests_properties(OpulenZZeroFrameCount PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# Cluster new-p16-157: Hz2fnum() range-checks the float before the unsigned conversion.
add_test(NAME OpulenZHz2fnumRange COMMAND PluginPortsMigrationTest opulenzHz2fnumChecksRangeBeforeUnsignedCast)
set_tests_properties(OpulenZHz2fnumRange PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# Cluster new-p18-65: the NES coarse detune must reach the renderer through the
# model, not through a control-thread mirror. The NES held-note regressions get
# focused entries so they can be run without the whole migration suite.
add_test(NAME NesDetunePublication
	COMMAND PluginPortsMigrationTest nesDetuneReachesRendererWithoutControlSignal)
add_test(NAME NesDetuneRenderPath
	COMMAND PluginPortsMigrationTest nesDetuneReadsTheModelOnTheRenderPath)
add_test(NAME NesCoarseDetune
	COMMAND PluginPortsMigrationTest nesCoarseDetuneRetunesHeldNote)
set_tests_properties(NesDetunePublication NesDetuneRenderPath NesCoarseDetune PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
target_include_directories(PluginPortsMigrationTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/LadspaEffect
)
target_static_libraries(PluginPortsMigrationTest PRIVATE lmmsobjs)
# Cluster new-p17-172: the SID scheduler test drives the real reSID chip.
target_link_libraries(PluginPortsMigrationTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
	resid
)
target_compile_features(PluginPortsMigrationTest PRIVATE cxx_std_20)
target_compile_definitions(PluginPortsMigrationTest PRIVATE
	LMMS_TESTING
	PART_C_REFERENCE_EXE="$<TARGET_FILE:PluginPortsMigrationReference>"
	QT_TESTCASE_SOURCEDIR="${CMAKE_CURRENT_SOURCE_DIR}"
	# Cluster new-p17-202: the Watsyn regression reads the plugin's own
	# sources, so it needs to know where they are.
	WATSYN_PLUGIN_SOURCE_DIR="${CMAKE_SOURCE_DIR}/plugins/Watsyn"
	NES_PLUGIN_SOURCE_DIR="${CMAKE_SOURCE_DIR}/plugins/Nes"
	${PART_C_MIGRATED_DEFINITIONS}
)
if(BUILD_TESTING AND TARGET freeboy)
	# Export test-only pool probes from the module; they are absent from shipping builds.
	target_compile_definitions(freeboy PRIVATE LMMS_TESTING)
endif()
if(TARGET partial_init_failure_ladspa)
	target_compile_definitions(PluginPortsMigrationTest PRIVATE
		"PART_C_FAILURE_LADSPA_MODULE=\"$<TARGET_FILE:partial_init_failure_ladspa>\"")
endif()
set_target_properties(PluginPortsMigrationTest PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(PluginPortsMigrationTest
	PluginPortsMigrationReference
	${PART_C_MIGRATED_TARGETS}
	${PART_C_LADSPA_TARGETS}
)

# Cluster new-p9-254 / new-p14-134: the LB302 note path must stay
# realtime-safe. The enqueue failsafe of the instrument (the bounded
# note-enqueue path that runs on the audio render thread) may neither log nor
# allocate; it counts the note it drops and a control-thread timer reports
# the count. The plugin's own sources are compiled into this test binary (the
# SlicerTZoomTest / Vst3EffectIntegrationTest pattern), so the code under test
# is the shipped one and the test loads no plugin module: it runs on every
# platform, with no platform skip.
add_executable(Lb302NotePathTest
	src/plugins/Lb302NotePathTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/Lb302/Lb302.cpp
	${CMAKE_SOURCE_DIR}/plugins/Lb302/Lb302.h
)
add_test(NAME Lb302NotePathTest COMMAND Lb302NotePathTest)
set_tests_properties(Lb302NotePathTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
target_include_directories(Lb302NotePathTest PRIVATE
	# the generated plugin_export.h (PLUGIN_EXPORT) of the lb302 plug-in
	${CMAKE_BINARY_DIR}/plugins/Lb302
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/Lb302
)
# the test compiles the plug-in sources itself, so the generated export header
# of the plug-in target has to exist first
add_dependencies(Lb302NotePathTest lb302)
target_static_libraries(Lb302NotePathTest PRIVATE lmmsobjs)
target_compile_features(Lb302NotePathTest PRIVATE cxx_std_20)
target_link_libraries(Lb302NotePathTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_definitions(Lb302NotePathTest PRIVATE
	LMMS_TESTING
	# this binary links the plug-in's code in, it does not import it: the
	# static branch of the generated export header is the correct one here
	# (the same reason Vst3EffectIntegrationTest sets it).
	PLUGIN_STATIC_DEFINE
	PLUGIN_NAME=lb302
)

# Cluster new-p9-255: the LB302 filter settings must cross from the control
# thread to the audio thread through a published snapshot rather than writing
# the audio-owned state synchronously. The test guards on the header, so it
# builds (and fails with a clear message) until the mailbox exists.
add_executable(Lb302FilterMailboxTest
	src/plugins/Lb302FilterMailboxTest.cpp
)
add_test(NAME Lb302FilterMailboxTest COMMAND Lb302FilterMailboxTest)
set_tests_properties(Lb302FilterMailboxTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
target_include_directories(Lb302FilterMailboxTest PRIVATE
	# the generated plugin_export.h (PLUGIN_EXPORT) of the lb302 plug-in
	${CMAKE_BINARY_DIR}/plugins/Lb302
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/Lb302
)
add_dependencies(Lb302FilterMailboxTest lb302)
target_compile_features(Lb302FilterMailboxTest PRIVATE cxx_std_20)
target_link_libraries(Lb302FilterMailboxTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_definitions(Lb302FilterMailboxTest PRIVATE
	LMMS_TESTING
	PLUGIN_STATIC_DEFINE
	PLUGIN_NAME=lb302
)

# Regression for cluster new-p10-377: SlicerT waveform zoom clamped only at
# zero (waveform disappears) and unbounded above. The plugin is built as a
# module, so its sources are compiled into the test binary like WasmSandboxTest.
add_executable(SlicerTZoomTest
	src/plugins/SlicerTZoomTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/SlicerT/SlicerT.cpp
	${CMAKE_SOURCE_DIR}/plugins/SlicerT/SlicerT.h
	${CMAKE_SOURCE_DIR}/plugins/SlicerT/SlicerTView.cpp
	${CMAKE_SOURCE_DIR}/plugins/SlicerT/SlicerTView.h
	${CMAKE_SOURCE_DIR}/plugins/SlicerT/SlicerTWaveform.cpp
	${CMAKE_SOURCE_DIR}/plugins/SlicerT/SlicerTWaveform.h
)
add_test(NAME SlicerTZoomTest COMMAND SlicerTZoomTest)
target_include_directories(SlicerTZoomTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/SlicerT
	${CMAKE_BINARY_DIR}/plugins/SlicerT
)
target_static_libraries(SlicerTZoomTest PRIVATE lmmsobjs)
target_link_libraries(SlicerTZoomTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
	${FFTW3F_LIBRARIES}
)
target_compile_features(SlicerTZoomTest PRIVATE cxx_std_20)
target_compile_definitions(SlicerTZoomTest PRIVATE
	PLUGIN_STATIC_DEFINE
	LMMS_TESTING
	PLUGIN_NAME=slicert
)
set_tests_properties(SlicerTZoomTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Cluster new-p12-162-port: the Multitap Echo constructor must not read the
# low-pass entries past the graph length - on the historical line it asked the
# filter update for twenty taps while the graph fills only the sixteen entries
# it covers. The plugin sources are compiled into this test binary (the
# SlicerTZoomTest pattern) so the effect can be constructed in a byte-poisoned
# buffer: the regression then measures the constructor itself, deterministically
# and without loading a plugin module at runtime.
add_executable(MultitapEchoBoundsTest
	src/plugins/MultitapEchoBoundsTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/MultitapEcho/MultitapEcho.cpp
	${CMAKE_SOURCE_DIR}/plugins/MultitapEcho/MultitapEchoControls.cpp
	${CMAKE_SOURCE_DIR}/plugins/MultitapEcho/MultitapEchoControlDialog.cpp
)
add_test(NAME MultitapEchoBoundsTest COMMAND MultitapEchoBoundsTest)
# Engine construction needs a Qt platform plugin on a headless machine.
set_tests_properties(MultitapEchoBoundsTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
target_include_directories(MultitapEchoBoundsTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/MultitapEcho
	# the generated plugin_export.h (PLUGIN_EXPORT) of the multitapecho plugin
	${CMAKE_BINARY_DIR}/plugins/MultitapEcho
)
target_static_libraries(MultitapEchoBoundsTest PRIVATE lmmsobjs)
target_link_libraries(MultitapEchoBoundsTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_features(MultitapEchoBoundsTest PRIVATE cxx_std_20)
target_compile_definitions(MultitapEchoBoundsTest PRIVATE
	LMMS_TESTING
	PLUGIN_NAME=multitapecho
	# the test compiles the plugin sources itself, so PLUGIN_EXPORT must not
	# be the import attribute of the plugin's own export header
	PLUGIN_STATIC_DEFINE
)
# the test compiles the plugin sources itself, so it needs the generated
# export header of the plugin target to exist first
if(TARGET multitapecho)
	add_dependencies(MultitapEchoBoundsTest multitapecho)
endif()

# Cluster new-p16-64: a NaN Dispersion control (frequency, resonance or
# feedback, as a project saves it) must not reach the audio output. The plugin
# sources are compiled into this test binary (the MultitapEchoBoundsTest
# pattern), so the code under test is the shipped one and no plugin module is
# loaded.
add_executable(DispersionNonFiniteTest
	src/plugins/DispersionNonFiniteTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/Dispersion/Dispersion.cpp
	${CMAKE_SOURCE_DIR}/plugins/Dispersion/Dispersion.h
	${CMAKE_SOURCE_DIR}/plugins/Dispersion/DispersionControls.cpp
	${CMAKE_SOURCE_DIR}/plugins/Dispersion/DispersionControls.h
	${CMAKE_SOURCE_DIR}/plugins/Dispersion/DispersionControlDialog.cpp
	${CMAKE_SOURCE_DIR}/plugins/Dispersion/DispersionControlDialog.h
)
add_test(NAME DispersionNonFiniteTest COMMAND DispersionNonFiniteTest)
set_tests_properties(DispersionNonFiniteTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
target_include_directories(DispersionNonFiniteTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/Dispersion
	# the generated plugin_export.h (PLUGIN_EXPORT) of the dispersion plugin
	${CMAKE_BINARY_DIR}/plugins/Dispersion
)
target_static_libraries(DispersionNonFiniteTest PRIVATE lmmsobjs)
target_link_libraries(DispersionNonFiniteTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_features(DispersionNonFiniteTest PRIVATE cxx_std_20)
target_compile_definitions(DispersionNonFiniteTest PRIVATE
	LMMS_TESTING
	PLUGIN_NAME=dispersion
	# the test compiles the plugin sources itself, so PLUGIN_EXPORT must not
	# be the import attribute of the plugin's own export header
	PLUGIN_STATIC_DEFINE
)
if(TARGET dispersion)
	add_dependencies(DispersionNonFiniteTest dispersion)
endif()

# Cluster new-p9-240: LOMM's sample-rate handler resized the lookahead rings but
# left the ring cursor at its old-ring value, so after a rate drop the next
# period indexed the shorter rings past their end. The plugin sources are
# compiled into this test binary (the DispersionNonFiniteTest pattern), so the
# real handler is driven through AudioEngine::sampleRateChanged() and the ring
# invariant is checked without loading a module.
add_executable(LommSampleRateTest
	src/plugins/LommSampleRateTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/LOMM/LOMM.cpp
	${CMAKE_SOURCE_DIR}/plugins/LOMM/LOMM.h
	${CMAKE_SOURCE_DIR}/plugins/LOMM/LOMMControls.cpp
	${CMAKE_SOURCE_DIR}/plugins/LOMM/LOMMControls.h
	${CMAKE_SOURCE_DIR}/plugins/LOMM/LOMMControlDialog.cpp
	${CMAKE_SOURCE_DIR}/plugins/LOMM/LOMMControlDialog.h
)
add_test(NAME LommSampleRateTest COMMAND LommSampleRateTest)
set_tests_properties(LommSampleRateTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
target_include_directories(LommSampleRateTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/LOMM
	# the generated plugin_export.h (PLUGIN_EXPORT) of the LOMM plugin
	${CMAKE_BINARY_DIR}/plugins/LOMM
)
target_static_libraries(LommSampleRateTest PRIVATE lmmsobjs)
target_link_libraries(LommSampleRateTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_features(LommSampleRateTest PRIVATE cxx_std_20)
target_compile_definitions(LommSampleRateTest PRIVATE
	LMMS_TESTING
	PLUGIN_NAME=lomm
	# the test compiles the plugin sources itself, so PLUGIN_EXPORT must not
	# be the import attribute of the plugin's own export header
	PLUGIN_STATIC_DEFINE
)
if(TARGET lomm)
	add_dependencies(LommSampleRateTest lomm)
endif()

# Cluster new-p9-239: the LOMM dialog must paint one coherent set of meter levels. The plugin
# sources are compiled into this test binary (the LommSampleRateTest pattern), so the test drives
# the real effect and the mailbox the dialog reads, without loading a module.
add_executable(LommMeterSnapshotTest
	src/plugins/LommMeterSnapshotTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/LOMM/LOMM.cpp
	${CMAKE_SOURCE_DIR}/plugins/LOMM/LOMM.h
	${CMAKE_SOURCE_DIR}/plugins/LOMM/LOMMControls.cpp
	${CMAKE_SOURCE_DIR}/plugins/LOMM/LOMMControls.h
	${CMAKE_SOURCE_DIR}/plugins/LOMM/LOMMControlDialog.cpp
	${CMAKE_SOURCE_DIR}/plugins/LOMM/LOMMControlDialog.h
)
add_test(NAME LommMeterSnapshotTest COMMAND LommMeterSnapshotTest)
set_tests_properties(LommMeterSnapshotTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
target_include_directories(LommMeterSnapshotTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/LOMM
	# the generated plugin_export.h (PLUGIN_EXPORT) of the LOMM plugin
	${CMAKE_BINARY_DIR}/plugins/LOMM
)
target_static_libraries(LommMeterSnapshotTest PRIVATE lmmsobjs)
target_link_libraries(LommMeterSnapshotTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_features(LommMeterSnapshotTest PRIVATE cxx_std_20)
target_compile_definitions(LommMeterSnapshotTest PRIVATE
	LMMS_TESTING
	PLUGIN_NAME=lomm
	# the test compiles the plugin sources itself, so PLUGIN_EXPORT must not
	# be the import attribute of the plugin's own export header
	PLUGIN_STATIC_DEFINE
)
if(TARGET lomm)
	add_dependencies(LommMeterSnapshotTest lomm)
endif()

# Cluster new-p9-130: the dynamics processor's sample-rate request is a flag the control
# thread writes and the audio path reads and clears, and the RMS window it asks for used to
# be resized inside the audio callback. The plugin sources are compiled into this test
# binary (the LommSampleRateTest pattern), so the regression drives the real slot through
# AudioEngine::sampleRateChanged() and measures the period that applies it with the
# allocation probe (the plugin test pattern), without loading a module.
add_executable(DynamicsProcessorSampleRateHandoffTest
	src/plugins/DynamicsProcessorSampleRateHandoffTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/DynamicsProcessor/DynamicsProcessor.cpp
	${CMAKE_SOURCE_DIR}/plugins/DynamicsProcessor/DynamicsProcessor.h
	${CMAKE_SOURCE_DIR}/plugins/DynamicsProcessor/DynamicsProcessorControls.cpp
	${CMAKE_SOURCE_DIR}/plugins/DynamicsProcessor/DynamicsProcessorControls.h
	${CMAKE_SOURCE_DIR}/plugins/DynamicsProcessor/DynamicsProcessorControlDialog.cpp
	${CMAKE_SOURCE_DIR}/plugins/DynamicsProcessor/DynamicsProcessorControlDialog.h
)
add_test(NAME DynamicsProcessorSampleRateHandoffTest COMMAND DynamicsProcessorSampleRateHandoffTest)
set_tests_properties(DynamicsProcessorSampleRateHandoffTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
target_include_directories(DynamicsProcessorSampleRateHandoffTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/DynamicsProcessor
	# the generated plugin_export.h (PLUGIN_EXPORT) of the dynamicsprocessor plugin
	${CMAKE_BINARY_DIR}/plugins/DynamicsProcessor
)
target_static_libraries(DynamicsProcessorSampleRateHandoffTest PRIVATE lmmsobjs)
target_link_libraries(DynamicsProcessorSampleRateHandoffTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_features(DynamicsProcessorSampleRateHandoffTest PRIVATE cxx_std_20)
target_compile_definitions(DynamicsProcessorSampleRateHandoffTest PRIVATE
	LMMS_TESTING
	PLUGIN_NAME=dynamicsprocessor
	# the test compiles the plugin sources itself, so PLUGIN_EXPORT must not
	# be the import attribute of the plugin's own export header
	PLUGIN_STATIC_DEFINE
)
if(TARGET dynamicsprocessor)
	add_dependencies(DynamicsProcessorSampleRateHandoffTest dynamicsprocessor)
endif()
lmms_link_allocation_probe(DynamicsProcessorSampleRateHandoffTest
	"${CMAKE_CURRENT_SOURCE_DIR}/src/plugins/DynamicsProcessorSampleRateHandoffTest.cpp")

# Cluster new-p10-524: BassBooster's sample-rate request is a flag the control thread writes
# and the audio path reads and clears, with no synchronisation. The plugin sources are
# compiled into this test binary (the DynamicsProcessorSampleRateHandoffTest pattern), so the
# regression drives the real slot through AudioEngine::sampleRateChanged() and checks the
# handoff the fix declares, without loading a module.
add_executable(BassBoosterSampleRateHandoffTest
	src/plugins/BassBoosterSampleRateHandoffTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/BassBooster/BassBooster.cpp
	${CMAKE_SOURCE_DIR}/plugins/BassBooster/BassBooster.h
	${CMAKE_SOURCE_DIR}/plugins/BassBooster/BassBoosterControls.cpp
	${CMAKE_SOURCE_DIR}/plugins/BassBooster/BassBoosterControls.h
	${CMAKE_SOURCE_DIR}/plugins/BassBooster/BassBoosterControlDialog.cpp
	${CMAKE_SOURCE_DIR}/plugins/BassBooster/BassBoosterControlDialog.h
)
add_test(NAME BassBoosterSampleRateHandoffTest COMMAND BassBoosterSampleRateHandoffTest)
set_tests_properties(BassBoosterSampleRateHandoffTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
target_include_directories(BassBoosterSampleRateHandoffTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/BassBooster
	# the generated plugin_export.h (PLUGIN_EXPORT) of the bassbooster plugin
	${CMAKE_BINARY_DIR}/plugins/BassBooster
)
target_static_libraries(BassBoosterSampleRateHandoffTest PRIVATE lmmsobjs)
target_link_libraries(BassBoosterSampleRateHandoffTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_features(BassBoosterSampleRateHandoffTest PRIVATE cxx_std_20)
target_compile_definitions(BassBoosterSampleRateHandoffTest PRIVATE
	LMMS_TESTING
	PLUGIN_NAME=bassbooster
	# the test compiles the plugin sources itself, so PLUGIN_EXPORT must not
	# be the import attribute of the plugin's own export header
	PLUGIN_STATIC_DEFINE
)
if(TARGET bassbooster)
	add_dependencies(BassBoosterSampleRateHandoffTest bassbooster)
endif()

# Cluster new-p12-275: TripleOscillator's user-wave buffer and anti-alias table
# were published straight onto the model from the control thread while
# playNoteImpl() read them on the audio thread. The plugin sources are compiled
# into this test binary (the SlicerTZoomTest pattern) so the regression can
# drive the publication itself and hold a render period open around it.
add_executable(TripleOscillatorUserWaveTest
	src/plugins/TripleOscillatorUserWaveTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/TripleOscillator/TripleOscillator.cpp
	${CMAKE_SOURCE_DIR}/plugins/TripleOscillator/TripleOscillator.h
)
add_test(NAME TripleOscillatorUserWaveTest COMMAND TripleOscillatorUserWaveTest)
target_include_directories(TripleOscillatorUserWaveTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/TripleOscillator
	${CMAKE_BINARY_DIR}/plugins/TripleOscillator
	${FFTW3F_INCLUDE_DIRS}
)
target_static_libraries(TripleOscillatorUserWaveTest PRIVATE lmmsobjs)
target_link_libraries(TripleOscillatorUserWaveTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
	${FFTW3F_LIBRARIES}
)
target_compile_features(TripleOscillatorUserWaveTest PRIVATE cxx_std_20)
target_compile_definitions(TripleOscillatorUserWaveTest PRIVATE
	PLUGIN_STATIC_DEFINE
	LMMS_TESTING
	PLUGIN_NAME=tripleoscillator
)
set_tests_properties(TripleOscillatorUserWaveTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Cluster new-p15-260-port: AudioFileProcessor's notes share ONE stutter continuation, and the note start in
# playNoteImpl() tested that frame against the sample end and then loaded it (and the direction) again, so a note
# start could combine one publication's frame with another's direction while a sibling note job published. The
# plugin sources are compiled into this test binary (the TripleOscillatorUserWaveTest pattern) so the regression
# drives the shipping note-start path with the plug-in's LMMS_TESTING note-start hook in place. The hook is
# absent from the plug-in build, which does not define LMMS_TESTING.
add_executable(SamplerStutterContinuationTest
	src/plugins/SamplerStutterContinuationTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/AudioFileProcessor/AudioFileProcessor.cpp
	${CMAKE_SOURCE_DIR}/plugins/AudioFileProcessor/AudioFileProcessor.h
)
add_test(NAME SamplerStutterContinuationTest COMMAND SamplerStutterContinuationTest)
target_include_directories(SamplerStutterContinuationTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/AudioFileProcessor
	# the generated plugin_export.h (PLUGIN_EXPORT) of the sampler plugin
	${CMAKE_BINARY_DIR}/plugins/AudioFileProcessor
)
target_static_libraries(SamplerStutterContinuationTest PRIVATE lmmsobjs)
target_link_libraries(SamplerStutterContinuationTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_features(SamplerStutterContinuationTest PRIVATE cxx_std_20)
target_compile_definitions(SamplerStutterContinuationTest PRIVATE
	LMMS_TESTING
	PLUGIN_NAME=audiofileprocessor
	# the test compiles the plugin sources itself, so PLUGIN_EXPORT must not
	# be the import attribute of the plugin's own export header
	PLUGIN_STATIC_DEFINE
)
if(TARGET audiofileprocessor)
	add_dependencies(SamplerStutterContinuationTest audiofileprocessor)
endif()
set_tests_properties(SamplerStutterContinuationTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Cluster new-p11-82: the Delay plugin's delay-time parameter is read by its
# displayed name (device cards and plugin.param_get), and its value is in
# seconds - the effect multiplies it by the sample rate. The label must name
# seconds. The plugin sources are compiled into this test binary (the WasmSandboxTest
# pattern) so controlEffectParameters - the same enumeration the device card uses -
# can read the model list without loading a .so.
add_executable(DelayControlsTest
	src/plugins/DelayControlsTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/Delay/DelayEffect.cpp
	${CMAKE_SOURCE_DIR}/plugins/Delay/DelayControls.cpp
	${CMAKE_SOURCE_DIR}/plugins/Delay/DelayControlsDialog.cpp
	${CMAKE_SOURCE_DIR}/plugins/Delay/Lfo.cpp
	${CMAKE_SOURCE_DIR}/plugins/Delay/StereoDelay.cpp
	${CMAKE_SOURCE_DIR}/plugins/Eq/EqFader.h
)
add_test(NAME DelayControlsTest COMMAND DelayControlsTest)
set_tests_properties(DelayControlsTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
target_include_directories(DelayControlsTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/Delay
	${CMAKE_BINARY_DIR}/plugins/Delay
)
target_static_libraries(DelayControlsTest PRIVATE lmmsobjs)
target_link_libraries(DelayControlsTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_features(DelayControlsTest PRIVATE cxx_std_20)
target_compile_definitions(DelayControlsTest PRIVATE
	PLUGIN_STATIC_DEFINE
	LMMS_TESTING
	PLUGIN_NAME=delay
)

# Cluster new-p17-177: the Stereo Matrix effect owns four control models but its
# controlCount() said 1. The plugin sources are compiled into this test binary
# (the DelayControlsTest pattern) so the public count and the generic
# controlEffectParameters listing can both be read without loading a module.
add_executable(StereoMatrixControlsTest
	src/plugins/StereoMatrixControlsTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/StereoMatrix/StereoMatrix.cpp
	${CMAKE_SOURCE_DIR}/plugins/StereoMatrix/StereoMatrixControls.cpp
	${CMAKE_SOURCE_DIR}/plugins/StereoMatrix/StereoMatrixControlDialog.cpp
	${CMAKE_SOURCE_DIR}/plugins/StereoMatrix/StereoMatrix.h
	${CMAKE_SOURCE_DIR}/plugins/StereoMatrix/StereoMatrixControls.h
	${CMAKE_SOURCE_DIR}/plugins/StereoMatrix/StereoMatrixControlDialog.h
)
add_test(NAME StereoMatrixControlsTest COMMAND StereoMatrixControlsTest)
set_tests_properties(StereoMatrixControlsTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
target_include_directories(StereoMatrixControlsTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/StereoMatrix
	${CMAKE_BINARY_DIR}/plugins/StereoMatrix
)
target_static_libraries(StereoMatrixControlsTest PRIVATE lmmsobjs)
target_link_libraries(StereoMatrixControlsTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_features(StereoMatrixControlsTest PRIVATE cxx_std_20)
target_compile_definitions(StereoMatrixControlsTest PRIVATE
	PLUGIN_STATIC_DEFINE
	LMMS_TESTING
	PLUGIN_NAME=stereomatrix
)

# cluster new-p21-133: the Delay device's Controls dialog (and the XY pad in it) reads
# FloatModels that belong to the device, so a dialog that outlived its device would paint
# and drag a freed model. The test opens the dialog on a real rack and drives every removal
# path, recording whether the dialog or the device went first. The plugin sources are
# compiled into the test (the DelayControlsTest shape) so the shipping dialog and pad are
# the ones driven.
add_executable(DelayControlsDialogTeardownTest
	src/plugins/DelayControlsDialogTeardownTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/Delay/DelayEffect.cpp
	${CMAKE_SOURCE_DIR}/plugins/Delay/DelayControls.cpp
	${CMAKE_SOURCE_DIR}/plugins/Delay/DelayControlsDialog.cpp
	${CMAKE_SOURCE_DIR}/plugins/Delay/Lfo.cpp
	${CMAKE_SOURCE_DIR}/plugins/Delay/StereoDelay.cpp
	${CMAKE_SOURCE_DIR}/plugins/Eq/EqFader.h
)
add_test(NAME DelayControlsDialogTeardownTest COMMAND DelayControlsDialogTeardownTest)
set_tests_properties(DelayControlsDialogTeardownTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
target_include_directories(DelayControlsDialogTeardownTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/Delay
	${CMAKE_BINARY_DIR}/plugins/Delay
)
target_static_libraries(DelayControlsDialogTeardownTest PRIVATE lmmsobjs)
target_link_libraries(DelayControlsDialogTeardownTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_features(DelayControlsDialogTeardownTest PRIVATE cxx_std_20)
target_compile_definitions(DelayControlsDialogTeardownTest PRIVATE
	PLUGIN_STATIC_DEFINE
	LMMS_TESTING
	PLUGIN_NAME=delay
)

# Cluster new-p10-318: the Peak Controller effect divided its RMS sum by the
# block's frame count, so a zero-frame block produced NaN instead of holding the
# last measured output. The plugin sources are compiled into this test so the
# regression drives the real processAudioBuffer() path.
add_executable(PeakControllerEffectZeroFrameTest
	src/plugins/PeakControllerEffectZeroFrameTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/PeakControllerEffect/PeakControllerEffect.cpp
	${CMAKE_SOURCE_DIR}/plugins/PeakControllerEffect/PeakControllerEffectControls.cpp
	${CMAKE_SOURCE_DIR}/plugins/PeakControllerEffect/PeakControllerEffectControlDialog.cpp
	${CMAKE_SOURCE_DIR}/plugins/PeakControllerEffect/PeakControllerEffectControls.h
)
add_test(NAME PeakControllerEffectZeroFrameTest COMMAND PeakControllerEffectZeroFrameTest)
set_tests_properties(PeakControllerEffectZeroFrameTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
target_include_directories(PeakControllerEffectZeroFrameTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/PeakControllerEffect
	${CMAKE_BINARY_DIR}/plugins/PeakControllerEffect
)
target_static_libraries(PeakControllerEffectZeroFrameTest PRIVATE lmmsobjs)
target_link_libraries(PeakControllerEffectZeroFrameTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_features(PeakControllerEffectZeroFrameTest PRIVATE cxx_std_20)
target_compile_definitions(PeakControllerEffectZeroFrameTest PRIVATE
	PLUGIN_STATIC_DEFINE
	LMMS_TESTING
	PLUGIN_NAME=peakcontrollereffect
)

# Cluster new-p23-187: Oscilloscope's pause control must survive the same
# settings load/save cycle as its other controls. Compile the plugin sources
# into the test so the regression exercises its real EffectControls methods.
add_executable(OscilloscopeControlsPersistenceTest
	src/plugins/OscilloscopeControlsPersistenceTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/Oscilloscope/Oscilloscope.cpp
	${CMAKE_SOURCE_DIR}/plugins/Oscilloscope/OscilloscopeControls.cpp
	${CMAKE_SOURCE_DIR}/plugins/Oscilloscope/OscilloscopeControlDialog.cpp
	${CMAKE_SOURCE_DIR}/plugins/Oscilloscope/OscilloscopeGraph.cpp
	${CMAKE_SOURCE_DIR}/plugins/Oscilloscope/OscilloscopeControls.h
	${CMAKE_SOURCE_DIR}/plugins/Oscilloscope/OscilloscopeControlDialog.h
	${CMAKE_SOURCE_DIR}/plugins/Oscilloscope/OscilloscopeGraph.h
)
add_test(NAME OscilloscopeControlsPersistenceTest COMMAND OscilloscopeControlsPersistenceTest)
set_tests_properties(OscilloscopeControlsPersistenceTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
target_include_directories(OscilloscopeControlsPersistenceTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/Oscilloscope
	${CMAKE_BINARY_DIR}/plugins/Oscilloscope
)
target_static_libraries(OscilloscopeControlsPersistenceTest PRIVATE lmmsobjs)
target_link_libraries(OscilloscopeControlsPersistenceTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_features(OscilloscopeControlsPersistenceTest PRIVATE cxx_std_20)
target_compile_definitions(OscilloscopeControlsPersistenceTest PRIVATE
	LMMS_TESTING
	PLUGIN_NAME=oscilloscope
	PLUGIN_STATIC_DEFINE
)

# Cluster 409: FFTW's planner API (creating and destroying a plan, allocating and freeing its
# buffers) must not run while the audio thread executes a plan. The convolution kernel makes and
# destroys its plans inside a ConvolutionFftwScope, which takes the engine's model-change guard -
# the guard the render thread holds for every period it renders. The plugin sources are compiled
# into this test binary (the TripleOscillatorUserWaveTest pattern) so the kernel's real plan
# lifetime runs in-process, and the scope's counters are the seam the test reads.
add_executable(ConvolutionFftwPlanScopeTest
	src/plugins/ConvolutionFftwPlanScopeTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/ConvolutionReverb/ConvolutionReverb.cpp
	${CMAKE_SOURCE_DIR}/plugins/ConvolutionReverb/ConvolutionReverb.h
	${CMAKE_SOURCE_DIR}/plugins/ConvolutionReverb/ConvolutionKernel.cpp
	${CMAKE_SOURCE_DIR}/plugins/ConvolutionReverb/ConvolutionKernel.h
	${CMAKE_SOURCE_DIR}/plugins/ConvolutionReverb/ConvolutionFftw.cpp
	${CMAKE_SOURCE_DIR}/plugins/ConvolutionReverb/ConvolutionFftw.h
)
add_test(NAME ConvolutionFftwPlanScopeTest COMMAND ConvolutionFftwPlanScopeTest)
set_tests_properties(ConvolutionFftwPlanScopeTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
target_include_directories(ConvolutionFftwPlanScopeTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/ConvolutionReverb
	${CMAKE_BINARY_DIR}/plugins/ConvolutionReverb
	${FFTW3F_INCLUDE_DIRS}
)
target_static_libraries(ConvolutionFftwPlanScopeTest PRIVATE lmmsobjs)
target_link_libraries(ConvolutionFftwPlanScopeTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
	${FFTW3F_LIBRARIES}
)
target_compile_features(ConvolutionFftwPlanScopeTest PRIVATE cxx_std_20)
target_compile_definitions(ConvolutionFftwPlanScopeTest PRIVATE
	PLUGIN_STATIC_DEFINE
	LMMS_TESTING
	PLUGIN_NAME=convolutionreverb
)

# Regression test for cluster new-p11-80 (automated LFO amount treated as
# samples vs seconds). The Delay plugin sources are compiled into the test
# binary - the WasmSandboxTest pattern - so the static and automated LFO-amount
# paths of DelayEffect::processImpl both run in-process without loading a
# plugin module, and the fix is what the comparison measures.
add_executable(DelayLfoAutomationTest
	src/plugins/DelayLfoAutomationTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/Delay/DelayEffect.cpp
	${CMAKE_SOURCE_DIR}/plugins/Delay/DelayEffect.h
	${CMAKE_SOURCE_DIR}/plugins/Delay/DelayControls.cpp
	${CMAKE_SOURCE_DIR}/plugins/Delay/DelayControls.h
	${CMAKE_SOURCE_DIR}/plugins/Delay/DelayControlsDialog.cpp
	${CMAKE_SOURCE_DIR}/plugins/Delay/DelayControlsDialog.h
	${CMAKE_SOURCE_DIR}/plugins/Delay/Lfo.cpp
	${CMAKE_SOURCE_DIR}/plugins/Delay/Lfo.h
	${CMAKE_SOURCE_DIR}/plugins/Delay/StereoDelay.cpp
	${CMAKE_SOURCE_DIR}/plugins/Delay/StereoDelay.h
	# EqFader is header-only; AUTOMOC needs the header to emit its metaobject,
	# which DelayControlsDialog.cpp references (same as partc_ref_delay).
	${CMAKE_SOURCE_DIR}/plugins/Eq/EqFader.h
)
add_test(NAME DelayLfoAutomationTest COMMAND DelayLfoAutomationTest)
# Engine construction needs a Qt platform plugin on a headless machine.
set_tests_properties(DelayLfoAutomationTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
target_include_directories(DelayLfoAutomationTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/Delay
	${CMAKE_SOURCE_DIR}/plugins/Eq
	${CMAKE_BINARY_DIR}/plugins/Delay
)
target_static_libraries(DelayLfoAutomationTest PRIVATE lmmsobjs)
target_link_libraries(DelayLfoAutomationTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_features(DelayLfoAutomationTest PRIVATE cxx_std_20)
target_compile_definitions(DelayLfoAutomationTest PRIVATE
	LMMS_TESTING
	PLUGIN_NAME=delay
	# Compile-in, not a module: keep the generated export macros empty so the
	# sources link into the test binary on every platform.
	PLUGIN_STATIC_DEFINE
)

# Regression test for cluster new-p18-19 (muted crossover bands froze their
# filter histories). The CrossoverEQ sources are compiled into the test binary
# (the DelayLfoAutomationTest pattern) so the effect's processImpl runs
# in-process.
add_executable(CrossoverEQMuteHistoryTest
	src/plugins/CrossoverEQMuteHistoryTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/CrossoverEQ/CrossoverEQ.cpp
	${CMAKE_SOURCE_DIR}/plugins/CrossoverEQ/CrossoverEQ.h
	${CMAKE_SOURCE_DIR}/plugins/CrossoverEQ/CrossoverEQControls.cpp
	${CMAKE_SOURCE_DIR}/plugins/CrossoverEQ/CrossoverEQControls.h
	${CMAKE_SOURCE_DIR}/plugins/CrossoverEQ/CrossoverEQControlDialog.cpp
	${CMAKE_SOURCE_DIR}/plugins/CrossoverEQ/CrossoverEQControlDialog.h
)
add_test(NAME CrossoverEQMuteHistoryTest COMMAND CrossoverEQMuteHistoryTest)
set_tests_properties(CrossoverEQMuteHistoryTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
target_include_directories(CrossoverEQMuteHistoryTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/CrossoverEQ
	${CMAKE_BINARY_DIR}/plugins/CrossoverEQ
)
target_static_libraries(CrossoverEQMuteHistoryTest PRIVATE lmmsobjs)
target_link_libraries(CrossoverEQMuteHistoryTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_features(CrossoverEQMuteHistoryTest PRIVATE cxx_std_20)
target_compile_definitions(CrossoverEQMuteHistoryTest PRIVATE
	LMMS_TESTING
	PLUGIN_NAME=crossovereq
	PLUGIN_STATIC_DEFINE
)
add_dependencies(DelayLfoAutomationTest delay)

# Regression test for cluster new-p9-332 (the Organic plugin's oscillator
# parameters were written by the control thread while the audio thread read
# them). The Organic plugin sources are compiled into the test binary - the
# ExprSynth pattern - so the control-thread publish and the audio-thread
# adoption run in-process without loading a plugin module, and the fix is
# what the assertions measure. The header is listed so AUTOMOC emits its
# metaobject.
add_executable(OrganicParamRaceTest
	src/plugins/OrganicParamRaceTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/Organic/Organic.h
)
add_test(NAME OrganicParamRaceTest COMMAND OrganicParamRaceTest)
# Engine construction needs a Qt platform plugin on a headless machine.
set_tests_properties(OrganicParamRaceTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
target_include_directories(OrganicParamRaceTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/Organic
	${CMAKE_BINARY_DIR}/plugins/Organic
)
target_static_libraries(OrganicParamRaceTest PRIVATE lmmsobjs)
target_link_libraries(OrganicParamRaceTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_features(OrganicParamRaceTest PRIVATE cxx_std_20)
target_compile_definitions(OrganicParamRaceTest PRIVATE
	LMMS_TESTING
	PLUGIN_NAME=organic
	# Compile-in, not a module: keep the generated export macros empty so the
	# sources link into the test binary on every platform.
	PLUGIN_STATIC_DEFINE
)
add_dependencies(OrganicParamRaceTest organic)

# Regression test for cluster new-p16-152 (the Organic plugin dereferenced a
# null oscillator chain when its oscillator count was zero). The Organic
# plugin sources are compiled into the test binary - the ExprSynth pattern -
# so the zero-oscillator state runs in-process without loading a plugin
# module, and the fix is what the assertions measure. The header is listed so
# AUTOMOC emits its metaobject.
add_executable(OrganicZeroOscTest
	src/plugins/OrganicZeroOscTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/Organic/Organic.h
)
add_test(NAME OrganicZeroOscTest COMMAND OrganicZeroOscTest)
# Engine construction needs a Qt platform plugin on a headless machine.
set_tests_properties(OrganicZeroOscTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
target_include_directories(OrganicZeroOscTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/Organic
	${CMAKE_BINARY_DIR}/plugins/Organic
)
target_static_libraries(OrganicZeroOscTest PRIVATE lmmsobjs)
target_link_libraries(OrganicZeroOscTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_features(OrganicZeroOscTest PRIVATE cxx_std_20)
target_compile_definitions(OrganicZeroOscTest PRIVATE
	LMMS_TESTING
	PLUGIN_NAME=organic
	# Compile-in, not a module: keep the generated export macros empty so the
	# sources link into the test binary on every platform.
	PLUGIN_STATIC_DEFINE
)
add_dependencies(OrganicZeroOscTest organic)

# Regression test for cluster new-p9-122 (bug reports new-p9-122, new-p15-58,
# new-p16-57, new-p17-52 - all one root cause: the unsynchronized float
# peak-meter handoff between the audio thread and the GUI through EqFader,
# shared by the Eq, Delay and Compressor dialogs). The Delay plugin sources
# are compiled into the test binary - the DelayLfoAutomationTest pattern - so
# the test can drive a real DelayEffect's peak fields through the atomic
# exchange the GUI timer uses; the Eq control header gives the field-type
# checks, and the widget/audio-side access patterns are pinned in the sources
# themselves.
add_executable(EqPeakHandoffTest
	src/plugins/EqPeakHandoffTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/Delay/DelayEffect.cpp
	${CMAKE_SOURCE_DIR}/plugins/Delay/DelayEffect.h
	${CMAKE_SOURCE_DIR}/plugins/Delay/DelayControls.cpp
	${CMAKE_SOURCE_DIR}/plugins/Delay/DelayControls.h
	${CMAKE_SOURCE_DIR}/plugins/Delay/DelayControlsDialog.cpp
	${CMAKE_SOURCE_DIR}/plugins/Delay/DelayControlsDialog.h
	${CMAKE_SOURCE_DIR}/plugins/Delay/Lfo.cpp
	${CMAKE_SOURCE_DIR}/plugins/Delay/Lfo.h
	${CMAKE_SOURCE_DIR}/plugins/Delay/StereoDelay.cpp
	${CMAKE_SOURCE_DIR}/plugins/Delay/StereoDelay.h
	# EqFader is header-only; AUTOMOC needs the header to emit its metaobject,
	# which DelayControlsDialog.cpp references (same as DelayLfoAutomationTest).
	${CMAKE_SOURCE_DIR}/plugins/Eq/EqFader.h
)
add_test(NAME EqPeakHandoffTest COMMAND EqPeakHandoffTest)
# Engine construction needs a Qt platform plugin on a headless machine.
set_tests_properties(EqPeakHandoffTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
target_include_directories(EqPeakHandoffTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/Delay
	${CMAKE_SOURCE_DIR}/plugins/Eq
	${CMAKE_BINARY_DIR}/plugins/Delay
)
target_static_libraries(EqPeakHandoffTest PRIVATE lmmsobjs)
target_link_libraries(EqPeakHandoffTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_features(EqPeakHandoffTest PRIVATE cxx_std_20)
target_compile_definitions(EqPeakHandoffTest PRIVATE
	LMMS_TESTING
	PLUGIN_NAME=delay
	# Compile-in, not a module: keep the generated export macros empty so the
	# sources link into the test binary on every platform.
	PLUGIN_STATIC_DEFINE
)
add_dependencies(EqPeakHandoffTest delay)

# Regression test for cluster new-p21-150: EqFader reads the peak meters of the
# effect controls on MainWindow::periodicUpdate, and the dialog that hosts the
# fader belongs to the GUI shell, so the controls object can be destroyed with the
# dialog still open. The widget itself cannot be built here (its constructor asks
# getGUI()->mainWindow()), so - like EqPeakHandoffTest for this widget's handoff -
# the test pins the lifetime tie: the controls object is a constructor argument,
# and the timer slot checks it before touching the meters. Header-only target;
# EqFader.h is listed so AUTOMOC emits its metaobject.
add_executable(EqPeakLifetimeTest
	src/plugins/EqPeakLifetimeTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/Eq/EqFader.h
)
add_test(NAME EqPeakLifetimeTest COMMAND EqPeakLifetimeTest)
set_tests_properties(EqPeakLifetimeTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
target_include_directories(EqPeakLifetimeTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/Eq
)
target_static_libraries(EqPeakLifetimeTest PRIVATE lmmsobjs)
target_link_libraries(EqPeakLifetimeTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_features(EqPeakLifetimeTest PRIVATE cxx_std_20)
target_compile_definitions(EqPeakLifetimeTest PRIVATE
	LMMS_TESTING
	PLUGIN_NAME=eq
	# Compile-in, not a module: keep the generated export macros empty so the
	# header links into the test binary on every platform.
	PLUGIN_STATIC_DEFINE
)

if(WANT_WASM)
	# Gate tests for the WASM DSP sandbox. Kept out of LMMS_TESTS so the
	# pre-existing suite is byte-for-byte unchanged when WANT_WASM=OFF.
	# The WasmEffect plugin sources are compiled into the test binary as well
	# so registration, save/load and latency are testable without loading a
	# plugin .so (the plugin itself is still built as a module target).
	add_executable(WasmSandboxTest
		src/wasm/WasmSandboxTest.cpp
		${CMAKE_SOURCE_DIR}/plugins/WasmEffect/WasmEffect.cpp
		${CMAKE_SOURCE_DIR}/plugins/WasmEffect/WasmEffect.h
		${CMAKE_SOURCE_DIR}/plugins/WasmEffect/WasmEffectControls.cpp
		${CMAKE_SOURCE_DIR}/plugins/WasmEffect/WasmEffectControls.h
		${CMAKE_SOURCE_DIR}/plugins/WasmEffect/WasmEffectControlDialog.cpp
		${CMAKE_SOURCE_DIR}/plugins/WasmEffect/WasmEffectControlDialog.h
	)
	add_test(NAME WasmSandboxTest COMMAND WasmSandboxTest)

	# TODO CMake 3.12: Propagate usage requirements by linking to lmmsobjs
	target_include_directories(WasmSandboxTest PRIVATE
		$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
		${CMAKE_SOURCE_DIR}/src/wasm
		${CMAKE_SOURCE_DIR}/plugins/WasmEffect
		${CMAKE_BINARY_DIR}/plugins/WasmEffect
	)
	target_static_libraries(WasmSandboxTest PRIVATE lmmsobjs)
	target_link_libraries(WasmSandboxTest PRIVATE
		${QT_LIBRARIES}
		${QT_QTTEST_LIBRARY}
	)
	# The plugin .so resolves LMMS core symbols from the host process, exactly
	# like the real zene binary (src/CMakeLists.txt sets ENABLE_EXPORTS ON).
	# Without it p5's PluginFactory load would fail on the first core symbol.
	set_target_properties(WasmSandboxTest PROPERTIES ENABLE_EXPORTS ON)

	target_compile_features(WasmSandboxTest PRIVATE cxx_std_20)
	target_compile_definitions(WasmSandboxTest PRIVATE
		PLUGIN_STATIC_DEFINE
		LMMS_TESTING
		PLUGIN_NAME=wasm_effect
		WASM_MODULES_DIR="${CMAKE_BINARY_DIR}/wasm-modules"
		WASM_WAT_SOURCE_DIR="${CMAKE_SOURCE_DIR}/modules/wasm"
	)
	add_dependencies(WasmSandboxTest wasm-modules)
	add_dependencies(WasmSandboxTest wasm_effect)

	# #614: the conformance suite for docs/WASM-EFFECT-ABI.md. It asserts each documented
	# ABI property (and its documented limit) against modules assembled at run time from
	# .wat source with WasmSandbox::assembleWat, so it depends on no built fixture except
	# the example effect, tests/data/wasm-effect-abi/softclip.wat, which was itself
	# written from that document. Registered here, under the same WANT_WASM guard as
	# WasmSandboxTest, because it needs the wasmtime C API to link and run.
	#
	# IT HAS NOT BEEN EXECUTED. On a build without the wasmtime C API (WANT_WASM degrades
	# to OFF at CMakeLists.txt:957-963) neither this target nor WasmSandboxTest exists,
	# which is the case on the reference box; docs/KNOWN-LIMITATIONS.md records that.
	add_executable(WasmAbiConformanceTest
		src/wasm/WasmAbiConformanceTest.cpp
	)
	add_test(NAME WasmAbiConformanceTest COMMAND WasmAbiConformanceTest)
	target_include_directories(WasmAbiConformanceTest PRIVATE
		$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
		${CMAKE_SOURCE_DIR}/src/wasm
	)
	target_static_libraries(WasmAbiConformanceTest PRIVATE lmmsobjs)
	target_link_libraries(WasmAbiConformanceTest PRIVATE
		${QT_LIBRARIES}
		${QT_QTTEST_LIBRARY}
	)
	target_compile_features(WasmAbiConformanceTest PRIVATE cxx_std_20)
	target_compile_definitions(WasmAbiConformanceTest PRIVATE
		LMMS_TESTING
		WASM_ABI_EXAMPLE_WAT="${CMAKE_SOURCE_DIR}/tests/data/wasm-effect-abi/softclip.wat"
	)

	# CODE-5 (feature row 73): the shared worker pool, its wake-ups, and the
	# deterministic offline render - whose verdict is a MEASURED comparison
	# against this build's own run-to-run floor (docs/RENDER-DETERMINISM.md is
	# the recorded contract; byte identity and fixed thresholds are both out).
	#
	# It COMPILES the sources under test itself - the pool, the worker, the
	# offline render and the sandbox - exactly as ClapHostTest and Vst3HostTest
	# do for their hosts, instead of linking lmmsobjs: the wasm sources are Qt
	# free and reference no core symbol, so the test builds and runs without the
	# engine. (Linking lmmsobjs would drag the whole core into the test and cost
	# a full build of it.) The subject module comes from the wasm-modules target.
	add_executable(WasmWorkerPoolTest
		src/wasm/WasmWorkerPoolTest.cpp
		${CMAKE_SOURCE_DIR}/src/wasm/WasmSandbox.cpp
		${CMAKE_SOURCE_DIR}/src/wasm/WasmSandboxModules.cpp
		${CMAKE_SOURCE_DIR}/src/wasm/WasmWorker.cpp
		${CMAKE_SOURCE_DIR}/src/wasm/WasmWorkerPool.cpp
		${CMAKE_SOURCE_DIR}/src/wasm/WasmOfflineRender.cpp
		${CMAKE_SOURCE_DIR}/src/core/AudioWorkerWake.cpp
		# Q050-224.1: WasmWorkerPool.cpp now registers the reporter's alternate
		# stack on each lane, so the test must carry the reporter's three units
		# (the POSIX half + its formatters, and the Windows no-op half). They
		# are compiled INTO this binary for the same reason the pool is: this
		# test deliberately does not link lmmsobjs.
		${CMAKE_SOURCE_DIR}/src/core/CrashReporter.cpp
		${CMAKE_SOURCE_DIR}/src/core/CrashReporterFormat.cpp
		${CMAKE_SOURCE_DIR}/src/core/CrashReporterModules.cpp
		${CMAKE_SOURCE_DIR}/src/core/CrashReporterWindows.cpp
	)
	add_test(NAME WasmWorkerPoolTest COMMAND WasmWorkerPoolTest)
	target_include_directories(WasmWorkerPoolTest PRIVATE
		# the generated headers the core's own headers carry: lmms_export.h
		# (build/src) and lmmsconfig.h (build/include)
		${CMAKE_BINARY_DIR}
		${CMAKE_BINARY_DIR}/src
		${CMAKE_BINARY_DIR}/include
		${CMAKE_SOURCE_DIR}/include
		${CMAKE_SOURCE_DIR}/src/wasm
	)
	target_include_directories(WasmWorkerPoolTest SYSTEM PRIVATE ${WASMTIME_INCLUDE_DIRS})
	target_link_libraries(WasmWorkerPoolTest PRIVATE
		${QT_LIBRARIES}
		${QT_QTTEST_LIBRARY}
		${WASMTIME_LIBRARIES}
		${CMAKE_DL_LIBS}
	)
	target_compile_features(WasmWorkerPoolTest PRIVATE cxx_std_20)
	target_compile_definitions(WasmWorkerPoolTest PRIVATE
		LMMS_TESTING
		WASM_TEST_DISABLE_PARALLEL_COMPILATION
		WASM_MODULE_DIR="${CMAKE_BINARY_DIR}/wasm-modules"
	)
	add_dependencies(WasmWorkerPoolTest wasm-modules)

	# cluster new-p14-378: the fuel budget a caller asks for must bound the
	# module's STARTUP, not only its process() calls. The sandbox and the host
	# it drives are Qt free, so this test compiles those sources itself instead
	# of linking lmmsobjs - the whole core would cost a full build of it for
	# one host-side assertion.
	add_executable(WasmSandboxHostFuelTest
		src/wasm/WasmSandboxHostFuelTest.cpp
		${CMAKE_SOURCE_DIR}/src/wasm/WasmSandbox.cpp
		${CMAKE_SOURCE_DIR}/src/wasm/WasmSandboxModules.cpp
		${CMAKE_SOURCE_DIR}/src/wasm/WasmSandboxHost.cpp
	)
	add_test(NAME WasmSandboxHostFuelTest COMMAND WasmSandboxHostFuelTest)
	target_include_directories(WasmSandboxHostFuelTest PRIVATE
		# the generated headers the core's own headers carry: lmms_export.h
		# (build/src) and lmmsconfig.h (build/include)
		${CMAKE_BINARY_DIR}
		${CMAKE_BINARY_DIR}/src
		${CMAKE_BINARY_DIR}/include
		${CMAKE_SOURCE_DIR}/include
		${CMAKE_SOURCE_DIR}/src/wasm
	)
	target_include_directories(WasmSandboxHostFuelTest SYSTEM PRIVATE ${WASMTIME_INCLUDE_DIRS})
	target_link_libraries(WasmSandboxHostFuelTest PRIVATE
		${QT_LIBRARIES}
		${QT_QTTEST_LIBRARY}
		${WASMTIME_LIBRARIES}
		${CMAKE_DL_LIBS}
	)
	target_compile_features(WasmSandboxHostFuelTest PRIVATE cxx_std_20)
	target_compile_definitions(WasmSandboxHostFuelTest PRIVATE LMMS_TESTING)
	set_tests_properties(WasmSandboxHostFuelTest PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

	# Drive the public command and inspect its JSON result with a module that emits NaN.
	add_executable(ControlWasmRenderTest
		src/core/ControlWasmRenderTest.cpp
	)
	add_test(NAME ControlWasmRenderTest COMMAND ControlWasmRenderTest)
	target_include_directories(ControlWasmRenderTest PRIVATE
		$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
		${CMAKE_SOURCE_DIR}/src/wasm
	)
	target_static_libraries(ControlWasmRenderTest PRIVATE lmmsobjs)
	target_link_libraries(ControlWasmRenderTest PRIVATE
		${QT_LIBRARIES}
		${QT_QTTEST_LIBRARY}
	)
	target_compile_features(ControlWasmRenderTest PRIVATE cxx_std_20)
	target_compile_definitions(ControlWasmRenderTest PRIVATE LMMS_TESTING)
endif()

if(TARGET nam_profile)
	add_executable(NeuralAmpProfileArgumentsTest src/plugins/NeuralAmpProfileArgumentsTest.cpp)
	add_test(NAME NeuralAmpProfileArgumentsTest COMMAND NeuralAmpProfileArgumentsTest)
	target_compile_features(NeuralAmpProfileArgumentsTest PRIVATE cxx_std_20)
	target_link_libraries(NeuralAmpProfileArgumentsTest PRIVATE ${QT_LIBRARIES} ${QT_QTTEST_LIBRARY})
	target_compile_definitions(NeuralAmpProfileArgumentsTest PRIVATE
		"NAM_PROFILE_EXECUTABLE=\"$<TARGET_FILE:nam_profile>\"")
	add_dependencies(NeuralAmpProfileArgumentsTest nam_profile)
endif()

# rt_alloc_probe exists only on Linux (ld --wrap); its argument checks guard the real-time
# measurement, so a malformed block size must be refused rather than reported as "no allocation".
if(TARGET rt_alloc_probe)
	add_executable(NeuralAmpAllocProbeArgumentsTest src/plugins/NeuralAmpAllocProbeArgumentsTest.cpp)
	add_test(NAME NeuralAmpAllocProbeArgumentsTest COMMAND NeuralAmpAllocProbeArgumentsTest)
	target_compile_features(NeuralAmpAllocProbeArgumentsTest PRIVATE cxx_std_20)
	target_link_libraries(NeuralAmpAllocProbeArgumentsTest PRIVATE ${QT_LIBRARIES} ${QT_QTTEST_LIBRARY})
	target_compile_definitions(NeuralAmpAllocProbeArgumentsTest PRIVATE
		"NAM_ALLOC_PROBE_EXECUTABLE=\"$<TARGET_FILE:rt_alloc_probe>\"")
	add_dependencies(NeuralAmpAllocProbeArgumentsTest rt_alloc_probe)
endif()

# Native CLAP hosting tests. They only exist when the MIT licensed CLAP headers
# (>= 1.2.10) are available; see cmake/modules/ClapHeaders.cmake. The port map
# is pure data transformation, so it is tested without loading a plug-in.
if(TARGET lmms_clap)
	set(LMMS_CLAP_EFFECT_DIR ${CMAKE_SOURCE_DIR}/plugins/ClapEffect)

	# The test subject: a real CLAP stereo gain effect built from the pinned
	# headers (tests/data/clap-test-plugin/clap-test-gain.c).
	add_subdirectory(data/clap-test-plugin)

	add_executable(ClapBusMapTest
		src/plugins/ClapBusMapTest.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapBusMap.cpp
	)
	add_test(NAME ClapBusMapTest COMMAND ClapBusMapTest)
	target_include_directories(ClapBusMapTest PRIVATE
		# the generated headers the core's own headers carry: lmms_export.h
		# (build/src) and lmmsconfig.h (build/include) - cluster new-p9-1 pulls in
		# SidechainInputs.h, whose AudioBuffer.h needs them.
		${CMAKE_BINARY_DIR}
		${CMAKE_BINARY_DIR}/src
		${CMAKE_BINARY_DIR}/include
		${CMAKE_SOURCE_DIR}/include
		${LMMS_CLAP_EFFECT_DIR}
	)
	target_compile_features(ClapBusMapTest PRIVATE cxx_std_20)
	target_link_libraries(ClapBusMapTest PRIVATE ${QT_LIBRARIES} ${QT_QTTEST_LIBRARY})

	# The note queue is header-only: no plug-in and no extra source is needed.
	add_executable(ClapNoteQueueTest
		src/plugins/ClapNoteQueueTest.cpp
	)
	add_test(NAME ClapNoteQueueTest COMMAND ClapNoteQueueTest)
	target_include_directories(ClapNoteQueueTest PRIVATE
		${CMAKE_BINARY_DIR}
		${CMAKE_SOURCE_DIR}/include
		${LMMS_CLAP_EFFECT_DIR}
	)
	target_compile_features(ClapNoteQueueTest PRIVATE cxx_std_20)
	target_link_libraries(ClapNoteQueueTest PRIVATE ${QT_LIBRARIES} ${QT_QTTEST_LIBRARY})

	add_executable(ClapHostTest
		src/plugins/ClapHostTest.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapBusMap.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapHost.cpp
		# R4.1: the editor run loop the host answers posix-fd/timer-support with
		${CMAKE_SOURCE_DIR}/src/core/PluginEditorHost.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapHostLifecycle.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapHostNotes.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapHostParams.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapHostGui.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapLoader.cpp
		# the host path's chunking counters (CODE-4), core-owned
		${CMAKE_SOURCE_DIR}/src/core/PluginHostChunking.cpp
		# the note-path counters and ports (feature row 79, board task #669),
		# core-owned for the same reason: the host writes into them.
		${CMAKE_SOURCE_DIR}/src/core/PluginHostNotes.cpp
	)
	add_test(NAME ClapHostTest COMMAND ClapHostTest)
	# Compiles core sources directly (built into THIS test, not linked as a
	# library): its own compilation must see the export header's static branch -
	# STATIC_COMPILE_DEFINITIONS only reaches targets that LINK the library.
	target_compile_definitions(ClapHostTest PRIVATE LMMS_STATIC_DEFINE)
	target_include_directories(ClapHostTest PRIVATE
		${CMAKE_BINARY_DIR}
		# the generated lmms_export.h, which the core headers carry
		${CMAKE_BINARY_DIR}/src
		${CMAKE_SOURCE_DIR}/include
		${LMMS_CLAP_EFFECT_DIR}
	)
	target_compile_features(ClapHostTest PRIVATE cxx_std_20)
	target_link_libraries(ClapHostTest PRIVATE
		${QT_LIBRARIES}
		${QT_QTTEST_LIBRARY}
		lmms_clap
		${CMAKE_DL_LIBS}
	)
	target_compile_definitions(ClapHostTest PRIVATE
		CLAP_TEST_PLUGIN_PATH="$<TARGET_FILE:clap-test-gain>"
		# The instrument subject of the note-path case (feature row 79).
		CLAP_TEST_INSTRUMENT_PATH="$<TARGET_FILE:clap-test-instrument>")
	add_dependencies(ClapHostTest clap-test-gain clap-test-instrument)

	# cluster new-p10-557: a port channel count above INT_MAX must not reach the layout as a negative int.
	add_executable(ClapHostPortCountTest
		src/plugins/ClapHostPortCountTest.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapBusMap.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapHost.cpp
		${CMAKE_SOURCE_DIR}/src/core/PluginEditorHost.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapHostLifecycle.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapHostNotes.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapHostParams.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapHostGui.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapLoader.cpp
		${CMAKE_SOURCE_DIR}/src/core/PluginHostChunking.cpp
		${CMAKE_SOURCE_DIR}/src/core/PluginHostNotes.cpp
	)
	add_test(NAME ClapHostPortCountTest COMMAND ClapHostPortCountTest)
	target_compile_definitions(ClapHostPortCountTest PRIVATE LMMS_STATIC_DEFINE
		CLAP_TEST_PLUGIN_PATH="$<TARGET_FILE:clap-test-gain>")
	target_include_directories(ClapHostPortCountTest PRIVATE
		${CMAKE_BINARY_DIR}
		${CMAKE_BINARY_DIR}/src
		${CMAKE_SOURCE_DIR}/include
		${LMMS_CLAP_EFFECT_DIR}
	)
	target_compile_features(ClapHostPortCountTest PRIVATE cxx_std_20)
	target_link_libraries(ClapHostPortCountTest PRIVATE
		${QT_LIBRARIES}
		${QT_QTTEST_LIBRARY}
		lmms_clap
		${CMAKE_DL_LIBS}
	)
	add_dependencies(ClapHostPortCountTest clap-test-gain)

	# White-box checks for the instrument fixture's state and process callbacks.
	add_executable(ClapTestInstrumentUnitTest src/plugins/ClapTestInstrumentUnitTest.cpp)
	add_test(NAME ClapTestInstrumentStateTest COMMAND ClapTestInstrumentUnitTest state)
	add_test(NAME ClapTestInstrumentEventCountTest COMMAND ClapTestInstrumentUnitTest events)
	add_test(NAME ClapTestInstrumentActivationCountersTest COMMAND ClapTestInstrumentUnitTest activation)
	target_include_directories(ClapTestInstrumentUnitTest PRIVATE
		${CMAKE_SOURCE_DIR}/tests/data/clap-test-plugin
	)
	target_compile_features(ClapTestInstrumentUnitTest PRIVATE cxx_std_20)
	target_link_libraries(ClapTestInstrumentUnitTest PRIVATE lmms_clap)
	add_dependencies(ClapTestInstrumentUnitTest clap-test-instrument)

	# The TYPED error path of the module loader (ClapLoader.h). Subjects: the
	# five one-fault modules built above -- each fails in exactly one way, so a
	# wrong code is a host defect and not a fixture artefact -- plus
	# clap-test-gain as the control that says the typed path does not fire on a
	# module that is fine. Nothing here needs an audio device or the engine.
	#
	# WHERE IT RUNS (checked against .github/workflows/build.yml, not assumed).
	# Every job that provisions the CLAP headers builds it; of the three Windows
	# jobs, msvc-x64 is the one that runs `ctest`, so that is the job where the
	# typed path is exercised on Windows -- against the Windows half of the
	# loader (LoadLibraryW/GetProcAddress). mingw64 and windows-arm64 configure
	# with -DWANT_CLAP=ON and build the module, but run no ctest, so for them the
	# proof is that it compiles and that the release-honesty guard finds the
	# clapeffect module in their artifacts. On Linux and macOS it runs with the
	# rest of the suite.
	add_executable(ClapLoaderErrorTest
		src/plugins/ClapLoaderErrorTest.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapBusMap.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapHost.cpp
		# R4.1: the editor run loop the host answers posix-fd/timer-support with
		${CMAKE_SOURCE_DIR}/src/core/PluginEditorHost.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapHostLifecycle.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapHostNotes.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapHostParams.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapHostGui.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapLoader.cpp
		${CMAKE_SOURCE_DIR}/src/core/PluginHostChunking.cpp
		# the note-path counters and ports (feature row 79, board task #669),
		# core-owned for the same reason: the host writes into them.
		${CMAKE_SOURCE_DIR}/src/core/PluginHostNotes.cpp
	)
	add_test(NAME ClapLoaderErrorTest COMMAND ClapLoaderErrorTest)
	# Compiles core sources directly: the define must apply to THIS target's own
	# compilation - STATIC_COMPILE_DEFINITIONS only reaches linking targets.
	target_compile_definitions(ClapLoaderErrorTest PRIVATE LMMS_STATIC_DEFINE)
	target_include_directories(ClapLoaderErrorTest PRIVATE
		${CMAKE_BINARY_DIR}
		${CMAKE_BINARY_DIR}/src
		${CMAKE_SOURCE_DIR}/include
		${LMMS_CLAP_EFFECT_DIR}
	)
	target_compile_features(ClapLoaderErrorTest PRIVATE cxx_std_20)
	target_link_libraries(ClapLoaderErrorTest PRIVATE
		${QT_LIBRARIES}
		${QT_QTTEST_LIBRARY}
		lmms_clap
		${CMAKE_DL_LIBS}
	)
	# cluster 5542: the loader's own source, so the test can assert the encoding the
	# plug-in-visible module path is built with (testEntryPathIsEncodedAsUtf8). The
	# same pattern as COLLAB_HOST_SOURCE_PATH below.
	target_compile_definitions(ClapLoaderErrorTest PRIVATE
		CLAP_LOADER_SOURCE_PATH="${CMAKE_SOURCE_DIR}/plugins/ClapEffect/ClapLoader.cpp"
		CLAP_TEST_PLUGIN_PATH="$<TARGET_FILE:clap-test-gain>"
		CLAP_TEST_BROKEN_NO_SYMBOL_PATH="$<TARGET_FILE:clap-test-broken-no-symbol>"
		CLAP_TEST_BROKEN_OLD_VERSION_PATH="$<TARGET_FILE:clap-test-broken-old-version>"
		CLAP_TEST_BROKEN_INIT_FAILS_PATH="$<TARGET_FILE:clap-test-broken-init-fails>"
		CLAP_TEST_BROKEN_NO_FACTORY_PATH="$<TARGET_FILE:clap-test-broken-no-factory>"
		CLAP_TEST_BROKEN_NULL_CALLBACK_PATH="$<TARGET_FILE:clap-test-broken-null-callback>"
		CLAP_TEST_BROKEN_NULL_FACTORY_COUNT_PATH="$<TARGET_FILE:clap-test-broken-null-factory-count>"
		CLAP_TEST_BROKEN_NULL_FACTORY_DESCRIPTOR_PATH="$<TARGET_FILE:clap-test-broken-null-factory-descriptor>"
		CLAP_TEST_BROKEN_NULL_FACTORY_CREATE_PATH="$<TARGET_FILE:clap-test-broken-null-factory-create>")
	add_dependencies(ClapLoaderErrorTest clap-test-gain clap-test-broken-no-symbol
		clap-test-broken-old-version clap-test-broken-init-fails clap-test-broken-no-factory
		clap-test-broken-null-callback clap-test-broken-null-factory-count
		clap-test-broken-null-factory-descriptor clap-test-broken-null-factory-create)

	add_executable(ClapEffectIntegrationTest
		src/plugins/ClapEffectIntegrationTest.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapBusMap.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapEffect.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapEffectControlDialog.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapEffectControls.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapHost.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapHostLifecycle.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapHostNotes.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapHostParams.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapHostGui.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapLoader.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapParameter.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapSubPluginFeatures.cpp
	)
	add_test(NAME ClapEffectIntegrationTest COMMAND ClapEffectIntegrationTest)
	# R4.4: it opens the plug-in's editor window, so it needs a Qt platform even headless.
	set_tests_properties(ClapEffectIntegrationTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	target_include_directories(ClapEffectIntegrationTest PRIVATE
		# generated plugin_export.h (PLUGIN_EXPORT) of the clapeffect plug-in
		${CMAKE_BINARY_DIR}/plugins/ClapEffect
		$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
		${LMMS_CLAP_EFFECT_DIR}
	)
	# the test compiles the plug-in sources itself, so it needs the generated
	# export header of the plug-in target to exist first
	add_dependencies(ClapEffectIntegrationTest clapeffect)
	target_static_libraries(ClapEffectIntegrationTest PRIVATE lmmsobjs)
	target_compile_features(ClapEffectIntegrationTest PRIVATE cxx_std_20)
	target_link_libraries(ClapEffectIntegrationTest PRIVATE
		${QT_LIBRARIES}
		${QT_QTTEST_LIBRARY}
		lmms_clap
		${CMAKE_DL_LIBS}
	)
	target_compile_definitions(ClapEffectIntegrationTest PRIVATE
		LMMS_TESTING
		# Same construct as the VST3 twin below - this target compiles the
		# plug-in's own ClapEffect.cpp into the test executable, and that TU
		# defines clapeffect_plugin_descriptor with PLUGIN_EXPORT, so the
		# plug-in's generated plugin_export.h must not mark it dllimport. Latent
		# on msvc-x64 today only because that job configures -DWANT_CLAP=OFF
		# (build.yml); fixed here so the twins stay twins. The C2491 evidence is
		# in the VST3 block.
		PLUGIN_STATIC_DEFINE
		PLUGIN_NAME=clapeffect
		CLAP_TEST_PLUGIN_PATH="$<TARGET_FILE:clap-test-gain>"
		# The module that loads but exports no clap_entry, for the scan-diagnostics
		# case: the browser scan has to say WHY a module did not appear.
		CLAP_TEST_BROKEN_NO_SYMBOL_PATH="$<TARGET_FILE:clap-test-broken-no-symbol>")
	add_dependencies(ClapEffectIntegrationTest clapeffect clap-test-broken-no-symbol)

	# The instrument VIEW (Bugs cluster new-p10-3): the audio-output channel-count label must follow
	# a runtime clap.audio-ports layout change, exercised on the fixture's CLAP_TEST_INSTRUMENT_LAYOUT
	# mode. The test compiles the instrument module the way ClapEffectIntegrationTest compiles the
	# effect one, so it drives the class directly and needs no running transport.
	add_executable(ClapInstrumentViewTest
		src/plugins/ClapInstrumentViewTest.cpp
		${CMAKE_SOURCE_DIR}/plugins/ClapInstrument/ClapInstrument.cpp
		${CMAKE_SOURCE_DIR}/plugins/ClapInstrument/ClapInstrumentView.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapBusMap.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapHost.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapHostLifecycle.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapHostNotes.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapHostParams.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapHostGui.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapLoader.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapParameter.cpp
		${LMMS_CLAP_EFFECT_DIR}/ClapSubPluginFeatures.cpp
	)
	add_test(NAME ClapInstrumentViewTest COMMAND ClapInstrumentViewTest)
	# It builds a real instrument view, so it needs a Qt platform even headless.
	set_tests_properties(ClapInstrumentViewTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	target_include_directories(ClapInstrumentViewTest PRIVATE
		# generated plugin_export.h (PLUGIN_EXPORT) of the clapinstrument plug-in
		${CMAKE_BINARY_DIR}/plugins/ClapInstrument
		${CMAKE_SOURCE_DIR}/plugins/ClapInstrument
		$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
		${LMMS_CLAP_EFFECT_DIR}
	)
	# the test compiles the plug-in sources itself, so it needs the generated
	# export header of the plug-in target to exist first
	add_dependencies(ClapInstrumentViewTest clapinstrument clap-test-instrument)
	target_static_libraries(ClapInstrumentViewTest PRIVATE lmmsobjs)
	target_compile_features(ClapInstrumentViewTest PRIVATE cxx_std_20)
	target_link_libraries(ClapInstrumentViewTest PRIVATE
		${QT_LIBRARIES}
		${QT_QTTEST_LIBRARY}
		lmms_clap
		${CMAKE_DL_LIBS}
	)
	target_compile_definitions(ClapInstrumentViewTest PRIVATE
		LMMS_TESTING
		# This target compiles the plug-in's own ClapInstrument.cpp, which defines
		# clapinstrument_plugin_descriptor with PLUGIN_EXPORT: keep it from being
		# marked dllimport (the same construct as ClapEffectIntegrationTest).
		PLUGIN_STATIC_DEFINE
		PLUGIN_NAME=clapinstrument
		CLAP_TEST_INSTRUMENT_PATH="$<TARGET_FILE:clap-test-instrument>"
	)

	# The CLAP instrument half on the control surface (feature row 79, board
	# task #669). The catalogue case points the product's plug-in search
	# directory at the directory holding clap-test-instrument.clap, so
	# plugin.list enumerates a real CLAP instrument class and plugin.load loads
	# it onto an instrument track through the registry - the same shape the VST3
	# half gets below (VST3_TEST_INSTRUMENT_DIR), and for the same reason: the
	# acceptance contract (CHARTER 3.1) counts a feature only when it can be
	# driven through the socket. The CLAP fixture needs no opt-in option: it is
	# built from the pinned headers, not from a third-party SDK checkout.
	if(TARGET clap-test-instrument AND TARGET clapinstrument AND TARGET ControlDeviceCatalogueTest)
		target_compile_definitions(ControlDeviceCatalogueTest PRIVATE
			CLAP_TEST_INSTRUMENT_DIR="$<TARGET_FILE_DIR:clap-test-instrument>"
		)
		add_dependencies(ControlDeviceCatalogueTest clap-test-instrument clapinstrument)
	endif()
	# The CLAP EFFECT half: plugin.list carries clap-test-gain and plugin.load hosts it in clapeffect.
	if(TARGET clap-test-gain AND TARGET clapeffect AND TARGET ControlDeviceCatalogueTest)
		target_compile_definitions(ControlDeviceCatalogueTest PRIVATE
			CLAP_TEST_EFFECT_DIR="$<TARGET_FILE_DIR:clap-test-gain>")
		add_dependencies(ControlDeviceCatalogueTest clap-test-gain clapeffect)
	endif()
	# Q050-490: the "Show plugin editor" button opens the CLAP fixture's editor in this platform's window.
	if(TARGET clap-test-gain AND TARGET clapeffect AND TARGET PluginNativeEditorTest)
		target_compile_definitions(PluginNativeEditorTest PRIVATE
			CLAP_TEST_EFFECT_DIR="$<TARGET_FILE_DIR:clap-test-gain>")
		add_dependencies(PluginNativeEditorTest clap-test-gain clapeffect)
	endif()
	# Q050-214: the CLAP fixtures report the scripted editor gesture from process().
	if(TARGET clap-test-gain AND TARGET clap-test-instrument AND TARGET clapeffect AND TARGET clapinstrument AND TARGET PluginGestureUndoTest)
		target_compile_definitions(PluginGestureUndoTest PRIVATE
			CLAP_TEST_EFFECT_PATH="$<TARGET_FILE:clap-test-gain>"
			CLAP_TEST_INSTRUMENT_PATH="$<TARGET_FILE:clap-test-instrument>")
		add_dependencies(PluginGestureUndoTest clap-test-gain clap-test-instrument clapeffect clapinstrument)
	endif()
	# Cluster stress-3: the CLAP fixture's mono side-chain and no-audio layouts, through plugin.load.
	if(TARGET clap-test-gain AND TARGET clapeffect AND TARGET ControlHostedBusLayoutTest)
		target_compile_definitions(ControlHostedBusLayoutTest PRIVATE
			CLAP_TEST_EFFECT_DIR="$<TARGET_FILE_DIR:clap-test-gain>")
		add_dependencies(ControlHostedBusLayoutTest clap-test-gain clapeffect)
	endif()
	# MX-114 (plugin.output_*): the fixture's multi-output class is the instrument with output buses.
	if(TARGET clap-test-instrument AND TARGET InstrumentLayersCommandsTest)
		target_compile_definitions(InstrumentLayersCommandsTest PRIVATE
			CLAP_TEST_INSTRUMENT_DIR="$<TARGET_FILE_DIR:clap-test-instrument>")
		add_dependencies(InstrumentLayersCommandsTest clap-test-instrument)
	endif()
	# MX-157: the CLAP fixture's latent mode (CLAP_TEST_INSTRUMENT_LATENCY) is the CLAP subject.
	# The host module is guarded separately (WANT_CLAP=OFF or missing headers remove it), but when
	# it exists the dependency must name it too: a targeted build of the test otherwise builds the
	# fixture alone and the CLAP cases skip with "this build has no clapinstrument module".
	if(TARGET clap-test-instrument AND TARGET InstrumentLatencyPdcTest)
		target_compile_definitions(InstrumentLatencyPdcTest PRIVATE
			CLAP_TEST_INSTRUMENT_DIR="$<TARGET_FILE_DIR:clap-test-instrument>")
		add_dependencies(InstrumentLatencyPdcTest clap-test-instrument)
		if(TARGET clapinstrument)
			add_dependencies(InstrumentLatencyPdcTest clapinstrument)
		endif()
	endif()
	# cluster new-p18-39: the multi-output CLAP class is the real host a layer's mix must reach.
	if(TARGET clap-test-instrument AND TARGET LayerRoutedBusMixTest)
		target_compile_definitions(LayerRoutedBusMixTest PRIVATE
			CLAP_TEST_INSTRUMENT_DIR="$<TARGET_FILE_DIR:clap-test-instrument>")
		add_dependencies(LayerRoutedBusMixTest clap-test-instrument)
		if(TARGET clapinstrument)
			add_dependencies(LayerRoutedBusMixTest clapinstrument)
		endif()
	endif()
	# Q050-174: the same latent CLAP subject for the low-latency monitoring proof.
	if(TARGET clap-test-instrument AND TARGET InstrumentLowLatencyMonitorTest)
		target_compile_definitions(InstrumentLowLatencyMonitorTest PRIVATE
			CLAP_TEST_INSTRUMENT_DIR="$<TARGET_FILE_DIR:clap-test-instrument>")
		add_dependencies(InstrumentLowLatencyMonitorTest clap-test-instrument)
		if(TARGET clapinstrument)
			add_dependencies(InstrumentLowLatencyMonitorTest clapinstrument)
		endif()
	endif()
	# The F2 interface's output-bus surface drives the same multi-output class.
	if(TARGET clap-test-instrument AND TARGET InstrumentSetupUiTest)
		target_compile_definitions(InstrumentSetupUiTest PRIVATE
			CLAP_TEST_INSTRUMENT_DIR="$<TARGET_FILE_DIR:clap-test-instrument>")
		add_dependencies(InstrumentSetupUiTest clap-test-instrument)
	endif()
endif()

# Native VST3 hosting tests — the twins of the CLAP block above, and the reason
# tests/src/plugins/Vst3{BusMap,Host,EffectIntegration}Test.cpp exist.
#
# Until 0.2.1 these three compiled NOWHERE: their CLAP twins were registered and
# green while the VST3 three sat in the tree, and tests/unregistered-tests-gate.sh
# (Gate 10) carried them in its DECLARED table as "an open item, NOT a deliberate
# exclusion" — a test that never builds is invisible to every other gate (it is
# not covered by the coverage ratchet and not compiled by the complexity
# ratchet). This registers them exactly as the CLAP three are registered.
#
# Guarded on TARGET lmms_vst3_sdk, the target cmake/modules/Vst3Sdk.cmake creates
# only when the pinned MIT SDK checkout is present (WANT_VST3=AUTO skips without
# it, WANT_VST3=OFF disables it, Vst3Sdk.cmake FATAL_ERRORs when ON and absent).
# So a configure with no SDK skips these tests instead of failing, which is the
# same shape as the CLAP block's `if(TARGET lmms_clap)`.
#
# The subject is the SDK's own `again_sampleaccurate` gain effect, built as a
# .vst3 bundle from the same pinned checkout by
# tests/data/vst3-test-effect/CMakeLists.txt.
if(TARGET lmms_vst3_sdk)
	set(LMMS_VST3_EFFECT_DIR ${CMAKE_SOURCE_DIR}/plugins/Vst3Effect)

	# The test subject: a real VST3 stereo gain effect (two parameters, Bypass
	# and Gain) built from the pinned SDK's own sample.
	add_subdirectory(data/vst3-test-effect)

	add_executable(Vst3BusMapTest
		src/plugins/Vst3BusMapTest.cpp
		${LMMS_VST3_EFFECT_DIR}/Vst3BusMap.cpp
	)
	add_test(NAME Vst3BusMapTest COMMAND Vst3BusMapTest)
	target_include_directories(Vst3BusMapTest PRIVATE
		${CMAKE_BINARY_DIR}
		${CMAKE_SOURCE_DIR}/include
		${LMMS_VST3_EFFECT_DIR}
	)
	target_compile_features(Vst3BusMapTest PRIVATE cxx_std_20)
	target_link_libraries(Vst3BusMapTest PRIVATE
		${QT_LIBRARIES}
		${QT_QTTEST_LIBRARY}
		lmms_vst3_sdk
	)

	# The host's String128 -> QString conversion (Vst3HostInternals.h), the one both host
	# translation units use for the fixed 128-unit strings a plug-in fills in. It compiles no
	# host source: the conversion is inline in that header, so the test drives it directly with
	# a buffer a real plug-in would have to be built to produce.
	add_executable(Vst3String128Test
		src/plugins/Vst3String128Test.cpp
	)
	add_test(NAME Vst3String128Test COMMAND Vst3String128Test)
	# The header reaches the generated export header through the host's own headers.
	target_compile_definitions(Vst3String128Test PRIVATE LMMS_STATIC_DEFINE)
	target_include_directories(Vst3String128Test PRIVATE
		${CMAKE_BINARY_DIR}
		${CMAKE_BINARY_DIR}/src
		${CMAKE_SOURCE_DIR}/include
		${LMMS_VST3_EFFECT_DIR}
	)
	target_compile_features(Vst3String128Test PRIVATE cxx_std_20)
	target_link_libraries(Vst3String128Test PRIVATE
		${QT_LIBRARIES}
		${QT_QTTEST_LIBRARY}
		lmms_vst3_sdk
	)

	# Host-level proof: it compiles the shipped host sources itself, exactly as
	# ClapHostTest does for the CLAP host, and loads the fixture bundle.
	add_executable(Vst3HostTest
		src/plugins/Vst3HostTest.cpp
		${LMMS_VST3_EFFECT_DIR}/Vst3BusMap.cpp
		${LMMS_VST3_EFFECT_DIR}/Vst3Host.cpp
		${LMMS_VST3_EFFECT_DIR}/Vst3HostParameters.cpp
		${LMMS_VST3_EFFECT_DIR}/Vst3HostReports.cpp
		# R4.2: the editor session the host owns, and the R4.1 run loop it answers IRunLoop with
		${LMMS_VST3_EFFECT_DIR}/Vst3EditorSession.cpp
		${CMAKE_SOURCE_DIR}/src/core/PluginEditorHost.cpp
		${LMMS_VST3_EFFECT_DIR}/Vst3MidiEvent.cpp
		${LMMS_VST3_EFFECT_DIR}/Vst3MidiMapping.cpp
		# the host path's chunking counters (CODE-4), core-owned
		${CMAKE_SOURCE_DIR}/src/core/PluginHostChunking.cpp
	)
	add_test(NAME Vst3HostTest COMMAND Vst3HostTest)
	# Compiles core sources directly (built into THIS test, not linked as a
	# library): its own compilation must see the export header's static branch -
	# STATIC_COMPILE_DEFINITIONS only reaches targets that LINK the library.
	target_compile_definitions(Vst3HostTest PRIVATE LMMS_STATIC_DEFINE)
	target_include_directories(Vst3HostTest PRIVATE
		${CMAKE_BINARY_DIR}
		# the generated lmms_export.h, which the core headers carry
		${CMAKE_BINARY_DIR}/src
		${CMAKE_SOURCE_DIR}/include
		${LMMS_VST3_EFFECT_DIR}
	)
	target_compile_features(Vst3HostTest PRIVATE cxx_std_20)
	target_link_libraries(Vst3HostTest PRIVATE
		${QT_LIBRARIES}
		${QT_QTTEST_LIBRARY}
		lmms_vst3_sdk
		${CMAKE_DL_LIBS}
	)
	lmms_link_allocation_probe(Vst3HostTest "${CMAKE_CURRENT_SOURCE_DIR}/src/plugins/Vst3HostTest.cpp")
	target_compile_definitions(Vst3HostTest PRIVATE
		VST3_TEST_PLUGIN_PATH="${LMMS_VST3_TEST_EFFECT_BUNDLE_DIR}")
	add_dependencies(Vst3HostTest vst3-test-effect)

	# CODE-4: the chunking contract on the audio path, proven against a
	# purpose-built in-tree MIT fixture (tests/data/vst3-chunk-probe) that
	# records the block sizes the host asked it for and any call that exceeded
	# the block size setupProcessing() declared. The SDK's sample plugin is the
	# wrong subject for this: its identity and parameter shape are asserted by
	# Vst3HostTest, and it cannot report what it was asked for.
	add_subdirectory(data/vst3-chunk-probe)

	add_executable(Vst3ChunkProbeTest
		src/plugins/Vst3ChunkProbeTest.cpp
		${LMMS_VST3_EFFECT_DIR}/Vst3BusMap.cpp
		${LMMS_VST3_EFFECT_DIR}/Vst3Host.cpp
		${LMMS_VST3_EFFECT_DIR}/Vst3HostParameters.cpp
		${LMMS_VST3_EFFECT_DIR}/Vst3HostReports.cpp
		# R4.2: the editor session the host owns, and the R4.1 run loop it answers IRunLoop with
		${LMMS_VST3_EFFECT_DIR}/Vst3EditorSession.cpp
		${CMAKE_SOURCE_DIR}/src/core/PluginEditorHost.cpp
		${LMMS_VST3_EFFECT_DIR}/Vst3MidiEvent.cpp
		${LMMS_VST3_EFFECT_DIR}/Vst3MidiMapping.cpp
		# the host path's chunking counters (CODE-4), core-owned
		${CMAKE_SOURCE_DIR}/src/core/PluginHostChunking.cpp
	)
	add_test(NAME Vst3ChunkProbeTest COMMAND Vst3ChunkProbeTest)
	# Compiles core sources directly: the define must apply to THIS target's own
	# compilation - STATIC_COMPILE_DEFINITIONS only reaches linking targets.
	target_compile_definitions(Vst3ChunkProbeTest PRIVATE LMMS_STATIC_DEFINE)
	target_include_directories(Vst3ChunkProbeTest PRIVATE
		${CMAKE_BINARY_DIR}
		# the generated lmms_export.h, which the core headers carry
		${CMAKE_BINARY_DIR}/src
		${CMAKE_SOURCE_DIR}/include
		${LMMS_VST3_EFFECT_DIR}
	)
	target_compile_features(Vst3ChunkProbeTest PRIVATE cxx_std_20)
	target_link_libraries(Vst3ChunkProbeTest PRIVATE
		${QT_LIBRARIES}
		${QT_QTTEST_LIBRARY}
		lmms_vst3_sdk
		${CMAKE_DL_LIBS}
	)
	target_compile_definitions(Vst3ChunkProbeTest PRIVATE
		VST3_CHUNK_PROBE_PATH="${LMMS_VST3_CHUNK_PROBE_BUNDLE_DIR}")
	add_dependencies(Vst3ChunkProbeTest vst3-chunk-probe)

	# Product-level proof: the effect is loaded into an EffectChain on an
	# AudioBus and driven through the engine, its state round-trips through the
	# .mmp, and the renders before/after are written. It compiles the plug-in's
	# own sources (as ClapEffectIntegrationTest does for the CLAP effect) so that
	# the descriptor and controls under test are the shipped ones.
	add_executable(Vst3EffectIntegrationTest
		src/plugins/Vst3EffectIntegrationTest.cpp
		${LMMS_VST3_EFFECT_DIR}/Vst3BusMap.cpp
		${LMMS_VST3_EFFECT_DIR}/Vst3Effect.cpp
		${LMMS_VST3_EFFECT_DIR}/Vst3EffectControlDialog.cpp
		${LMMS_VST3_EFFECT_DIR}/Vst3EffectControls.cpp
		${LMMS_VST3_EFFECT_DIR}/Vst3Host.cpp
		${LMMS_VST3_EFFECT_DIR}/Vst3HostParameters.cpp
		${LMMS_VST3_EFFECT_DIR}/Vst3HostReports.cpp
		# R4.2: the editor session the host owns (the R4.1 run loop comes with lmmsobjs)
		${LMMS_VST3_EFFECT_DIR}/Vst3EditorSession.cpp
		${LMMS_VST3_EFFECT_DIR}/Vst3MidiEvent.cpp
		${LMMS_VST3_EFFECT_DIR}/Vst3MidiMapping.cpp
		${LMMS_VST3_EFFECT_DIR}/Vst3Parameter.cpp
		${LMMS_VST3_EFFECT_DIR}/Vst3SubPluginFeatures.cpp
	)
	add_test(NAME Vst3EffectIntegrationTest COMMAND Vst3EffectIntegrationTest)
	target_include_directories(Vst3EffectIntegrationTest PRIVATE
		# generated plugin_export.h (PLUGIN_EXPORT) of the vst3effect plug-in
		${CMAKE_BINARY_DIR}/plugins/Vst3Effect
		$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
		${LMMS_VST3_EFFECT_DIR}
	)
	# the test compiles the plug-in sources itself, so it needs the generated
	# export header of the plug-in target to exist first
	add_dependencies(Vst3EffectIntegrationTest vst3effect)
	target_static_libraries(Vst3EffectIntegrationTest PRIVATE lmmsobjs)
	target_compile_features(Vst3EffectIntegrationTest PRIVATE cxx_std_20)
	target_link_libraries(Vst3EffectIntegrationTest PRIVATE
		${QT_LIBRARIES}
		${QT_QTTEST_LIBRARY}
		lmms_vst3_sdk
		${CMAKE_DL_LIBS}
	)
	target_compile_definitions(Vst3EffectIntegrationTest PRIVATE
		LMMS_TESTING
		# This target compiles the plug-in's own sources into the test executable,
		# Vst3Effect.cpp included - and that TU *defines*
		# vst3effect_plugin_descriptor with PLUGIN_EXPORT. For a consumer, the
		# generated plugin_export.h of the vst3effect target resolves
		# PLUGIN_EXPORT to __declspec(dllimport) (GENERATE_EXPORT_HEADER in
		# cmake/modules/BuildPlugin.cmake), and defining a dllimport symbol is
		# "error C2491: definition of dllimport data not allowed" - msvc-x64 job
		# 103706773250 (run 34750729517) died at plugins\Vst3Effect\Vst3Effect.cpp(45)
		# with exactly that. The static branch of that same header is the correct
		# one here: this binary links the plug-in's code in, it does not import it.
		# (LMMS_STATIC_DEFINE, which target_static_libraries already passes down to
		# these targets, is the same idea for lmms' own export header.)
		PLUGIN_STATIC_DEFINE
		PLUGIN_NAME=vst3effect
		VST3_TEST_PLUGIN_PATH="${LMMS_VST3_TEST_EFFECT_BUNDLE_DIR}"
		# Cluster 5458: the transport-position case needs a plug-in that reports the
		# ProcessContext the host handed it, which the SDK's sample effect cannot - the
		# in-tree chunk-probe fixture can (its transport witness, state blob version 2).
		VST3_CHUNK_PROBE_PATH="${LMMS_VST3_CHUNK_PROBE_BUNDLE_DIR}"
	)
	add_dependencies(Vst3EffectIntegrationTest vst3-test-effect)
	add_dependencies(Vst3EffectIntegrationTest vst3-chunk-probe)
endif()

# Q050-267.1: the Zene Rack product VST3 bundle, opened by the SDK's own
# external hosting loader (Module::create) rather than Zene's host wrapper.
# The target only exists when plugins/ZeneRack configured (pinned SDK present).
if(TARGET zenerack)
	add_executable(ZeneRackTest
		src/plugins/ZeneRackTest.cpp
	)
	add_test(NAME ZeneRackTest COMMAND ZeneRackTest)
	target_include_directories(ZeneRackTest PRIVATE
		${CMAKE_BINARY_DIR}
		${CMAKE_SOURCE_DIR}/include
	)
	target_compile_features(ZeneRackTest PRIVATE cxx_std_20)
	target_link_libraries(ZeneRackTest PRIVATE
		${QT_LIBRARIES}
		${QT_QTTEST_LIBRARY}
		lmms_vst3_sdk
		${CMAKE_DL_LIBS}
	)
	target_compile_definitions(ZeneRackTest PRIVATE
		ZENERACK_BUNDLE_PATH="${ZENERACK_BUNDLE_DIR}"
	)
	add_dependencies(ZeneRackTest zenerack)
endif()

# Instrument the plugin/gate test executables as well - they compile fork
# sources directly, so their objects carry the coverage the ratchet tracks.
# PluginPortsMigrationReference is deliberately left un-instrumented: the
# reference side of the behaviour comparison must stay plain.
foreach(LMMS_GATE_TEST ClapBusMapTest ClapHostTest ClapLoaderErrorTest ClapEffectIntegrationTest
		Vst3BusMapTest Vst3HostTest Vst3EffectIntegrationTest Vst3ChunkProbeTest
		WasmSandboxTest PluginPortsMigrationTest AudioPluginTest
		synthetic_audio_plugin)
	if(TARGET ${LMMS_GATE_TEST})
		lmms_add_coverage(${LMMS_GATE_TEST})
	endif()
endforeach()

# ---------------------------------------------------------------------------
# The per-plugin "run in a separate process" toggle (post-alpha/oop-hosting).
#
# ZynAddSubFx is the one plugin family in this tree that ships both an
# in-process implementation (LocalZynAddSubFx) and a client that runs as a
# separate process (RemoteZynAddSubFx), so the opt-in toggle lives there. The
# test loads the real plugin module and drives the setting the project file
# carries: the default (no attribute) must stay in-process, the stored choice
# must bring the client up as a child process of the host, the choice must
# round-trip through the plugin's own saveSettings/loadSettings, and killing
# the client must not take the host down.
# ---------------------------------------------------------------------------
if(TARGET zynaddsubfx AND TARGET RemoteZynAddSubFx)
	add_executable(ZynSeparateProcessTest src/plugins/ZynSeparateProcessTest.cpp)
	add_test(NAME ZynSeparateProcessTest COMMAND ZynSeparateProcessTest)
	target_include_directories(ZynSeparateProcessTest PRIVATE
		$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	)
	target_static_libraries(ZynSeparateProcessTest PRIVATE lmmsobjs)
	target_link_libraries(ZynSeparateProcessTest PRIVATE
		${QT_LIBRARIES}
		${QT_QTTEST_LIBRARY}
	)
	target_compile_features(ZynSeparateProcessTest PRIVATE cxx_std_20)
	target_compile_definitions(ZynSeparateProcessTest PRIVATE
		LMMS_TESTING
		ZYN_PLUGIN_PATH="$<TARGET_FILE:zynaddsubfx>"
		ZYN_REMOTE_CLIENT_PATH="$<TARGET_FILE:RemoteZynAddSubFx>"
	)
	# The plugin module's unresolved lmms symbols are bound from the loading
	# process, which is why the host has to export them (same as AudioPluginTest).
	set_target_properties(ZynSeparateProcessTest PROPERTIES ENABLE_EXPORTS ON)
	add_dependencies(ZynSeparateProcessTest zynaddsubfx RemoteZynAddSubFx)
	set_tests_properties(ZynSeparateProcessTest PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

# The local Zyn core's MIDI note counter must not underflow on an unmatched
# note-off; exercise processMidiEvent directly without starting the audio engine.
if(TARGET ZynAddSubFxCore)
	add_executable(ZynNoteOffTest src/plugins/ZynNoteOffTest.cpp)
	target_include_directories(ZynNoteOffTest PRIVATE
		$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
		${CMAKE_SOURCE_DIR}/plugins/ZynAddSubFx
	)
	target_static_libraries(ZynNoteOffTest PRIVATE ZynAddSubFxCore lmmsobjs)
	target_link_libraries(ZynNoteOffTest PRIVATE
		${QT_LIBRARIES}
		${QT_QTTEST_LIBRARY}
	)
	target_compile_features(ZynNoteOffTest PRIVATE cxx_std_20)
	add_test(NAME ZynNoteOffTest COMMAND ZynNoteOffTest)
	set_tests_properties(ZynNoteOffTest PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

# ---------------------------------------------------------------------------
# The Zyn instrument's audio path and its plugin lock (cluster 908).
#
# The instrument keeps its plugin instance behind a mutex that also guards the
# instance's life. Three defects live around that mutex: the audio path could
# WAIT for it (an export could stall for as long as a reload took), the preset
# load chose a plugin and used it without holding the lock (a hosting-mode
# switch could delete the instance in between), and the MIDI hand-off dropped
# the event's frame offset.
#
# The test compiles the plug-in's own ZynAddSubFx.cpp - the way the VST and CLAP
# tests compile theirs - so it can drive the class directly.
# ---------------------------------------------------------------------------
if(TARGET zynaddsubfx AND TARGET ZynAddSubFxCore)
	add_executable(ZynAddSubFxInstrumentTest
		src/plugins/ZynAddSubFxInstrumentTest.cpp
		${CMAKE_SOURCE_DIR}/plugins/ZynAddSubFx/ZynAddSubFx.cpp
		${CMAKE_SOURCE_DIR}/plugins/ZynAddSubFx/ZynAddSubFx.h
	)
	add_test(NAME ZynAddSubFxInstrumentTest COMMAND ZynAddSubFxInstrumentTest)
	target_include_directories(ZynAddSubFxInstrumentTest PRIVATE
		# the plug-in's generated plugin_export.h (PLUGIN_EXPORT)
		${CMAKE_BINARY_DIR}/plugins/ZynAddSubFx
		${CMAKE_SOURCE_DIR}/plugins/ZynAddSubFx
		$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	)
	# the test compiles the plug-in sources itself, so it needs the generated
	# export header of the plug-in target to exist first
	add_dependencies(ZynAddSubFxInstrumentTest zynaddsubfx)
	target_static_libraries(ZynAddSubFxInstrumentTest PRIVATE ZynAddSubFxCore lmmsobjs)
	target_link_libraries(ZynAddSubFxInstrumentTest PRIVATE
		${QT_LIBRARIES}
		${QT_QTTEST_LIBRARY}
	)
	target_compile_features(ZynAddSubFxInstrumentTest PRIVATE cxx_std_20)
	target_compile_definitions(ZynAddSubFxInstrumentTest PRIVATE
		LMMS_TESTING
		# This target compiles the plug-in's own ZynAddSubFx.cpp, which defines
		# zynaddsubfx_plugin_descriptor with PLUGIN_EXPORT: keep it from being
		# marked dllimport (the same construct as ClapEffectIntegrationTest).
		PLUGIN_STATIC_DEFINE
		PLUGIN_NAME=zynaddsubfx)
	set_tests_properties(ZynAddSubFxInstrumentTest PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

# Synthetic plug-in host test (ported from the standards fork): builds a MODULE
# plug-in from src/plugins/SyntheticAudioPlugin.cpp and drives it through the
# AudioPlugin host path, so the host code is exercised for real.
add_library(synthetic_audio_plugin MODULE src/plugins/SyntheticAudioPlugin.cpp)
target_include_directories(synthetic_audio_plugin PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
)
target_compile_definitions(synthetic_audio_plugin PRIVATE PLUGIN_NAME=synthetic)
target_compile_features(synthetic_audio_plugin PRIVATE cxx_std_20)
# The test double subclasses lmms::AudioPlugin, so its object code references lmms
# symbols (AudioPortsModel's moc, Model's vtable, JournallingObject's dtor ...).
# Unix shared modules tolerate unresolved symbols; macOS, mingw and MSVC do not, so
# this target failed to link there while linking only Qt. Real plugins link the zene
# target (cmake/modules/BuildPlugin.cmake), and the partc_ref_* harnesses above were
# fixed the same way — this target was the one left behind.
target_link_libraries(synthetic_audio_plugin PRIVATE zene ${QT_LIBRARIES})
set_target_properties(synthetic_audio_plugin PROPERTIES PREFIX "")

add_executable(AudioPluginTest
	src/plugins/AudioPluginTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/TapTempo/TapTempo.cpp
	${CMAKE_SOURCE_DIR}/plugins/TapTempo/TapTempoView.cpp
	${CMAKE_SOURCE_DIR}/plugins/TapTempo/TapTempo.h
	${CMAKE_SOURCE_DIR}/plugins/TapTempo/TapTempoView.h
)
add_test(NAME AudioPluginTest COMMAND AudioPluginTest)
target_include_directories(AudioPluginTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/TapTempo
	${CMAKE_BINARY_DIR}/plugins/TapTempo
)
target_static_libraries(AudioPluginTest PRIVATE lmmsobjs)
target_link_libraries(AudioPluginTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_features(AudioPluginTest PRIVATE cxx_std_20)
target_compile_definitions(AudioPluginTest PRIVATE
	# The TapTempo sources are compiled in, so their PLUGIN_EXPORT definitions are this
	# target's, not the module's: take the static branch (the module's own build keeps
	# taptempo_EXPORTS).
	PLUGIN_STATIC_DEFINE
	LMMS_TESTING
	PLUGIN_NAME=taptempo
	SYNTHETIC_PLUGIN_PATH="$<TARGET_FILE:synthetic_audio_plugin>"
)
set_target_properties(AudioPluginTest PROPERTIES ENABLE_EXPORTS ON)
# These runtime fixtures are loaded by AudioPluginTest; targeted builds must include them.
add_dependencies(AudioPluginTest synthetic_audio_plugin patman eq gate)
if(TARGET nam_harness)
	add_dependencies(AudioPluginTest nam_harness)
endif()
set_tests_properties(AudioPluginTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
)
lmms_add_coverage(synthetic_audio_plugin)
lmms_add_coverage(AudioPluginTest)

# Q050-005: exercise the granular effect's sample-rate buffer handoff while a
# live render loop runs under the allocation and realtime probes.
add_executable(GranularPitchShifterRealtimeTest src/core/GranularPitchShifterRealtimeTest.cpp)
add_test(NAME GranularPitchShifterRealtimeTest COMMAND GranularPitchShifterRealtimeTest)
target_include_directories(GranularPitchShifterRealtimeTest PRIVATE
	$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
	${CMAKE_SOURCE_DIR}/plugins/GranularPitchShifter
)
target_static_libraries(GranularPitchShifterRealtimeTest PRIVATE lmmsobjs)
target_link_libraries(GranularPitchShifterRealtimeTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
target_compile_features(GranularPitchShifterRealtimeTest PRIVATE cxx_std_20)
target_compile_definitions(GranularPitchShifterRealtimeTest PRIVATE
	LMMS_TESTING
	GRANULAR_PLUGIN_PATH="$<TARGET_FILE:granularpitchshifter>"
)
set_target_properties(GranularPitchShifterRealtimeTest PROPERTIES ENABLE_EXPORTS ON)
add_dependencies(GranularPitchShifterRealtimeTest granularpitchshifter)
lmms_link_allocation_probe(GranularPitchShifterRealtimeTest
	"${CMAKE_CURRENT_SOURCE_DIR}/src/core/GranularPitchShifterRealtimeTest.cpp")
set_tests_properties(GranularPitchShifterRealtimeTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
)
lmms_add_coverage(GranularPitchShifterRealtimeTest)

if(TARGET carlabase)
	add_executable(CarlaParamFloatModelTest src/plugins/CarlaParamFloatModelTest.cpp)
	add_test(NAME CarlaParamFloatModelTest COMMAND CarlaParamFloatModelTest)
	set_tests_properties(CarlaParamFloatModelTest PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	target_include_directories(CarlaParamFloatModelTest PRIVATE
		$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
		${CMAKE_SOURCE_DIR}/plugins/CarlaBase
		${CMAKE_SOURCE_DIR}/plugins/CarlaBase/carla/source
		${CMAKE_SOURCE_DIR}/plugins/CarlaBase/carla/source/includes
		${CMAKE_SOURCE_DIR}/plugins/CarlaBase/carla/source/utils
		${CMAKE_SOURCE_DIR}/plugins/CarlaBase/carla/source/backend
		${CMAKE_SOURCE_DIR}/plugins/CarlaBase/CarlaConfig
		${CMAKE_BINARY_DIR}/plugins/CarlaBase)
	target_static_libraries(CarlaParamFloatModelTest PRIVATE lmmsobjs)
	target_link_libraries(CarlaParamFloatModelTest PRIVATE
		${QT_LIBRARIES}
		${QT_QTTEST_LIBRARY})
	target_compile_features(CarlaParamFloatModelTest PRIVATE cxx_std_20)
	target_compile_definitions(CarlaParamFloatModelTest PRIVATE
		LMMS_TESTING
		CARLA_HEADER_PATH="${CMAKE_SOURCE_DIR}/plugins/CarlaBase/Carla.h")
	set_target_properties(CarlaParamFloatModelTest PROPERTIES ENABLE_EXPORTS ON)
	# cluster new-p10-545: drives the production CarlaInstrument::playImpl() over a fake native Carla plug-in
	# (passed through CarlaInstrument's descriptor constructor), so the render planes and a maximum period on a
	# tiny thread stack are observed on the shipping code, not on a helper.
	add_executable(CarlaPlayImplTest src/plugins/CarlaPlayImplTest.cpp)
	add_test(NAME CarlaPlayImplTest COMMAND CarlaPlayImplTest)
	set_tests_properties(CarlaPlayImplTest PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	target_include_directories(CarlaPlayImplTest PRIVATE
		$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
		${CMAKE_SOURCE_DIR}/plugins/CarlaBase
		${CMAKE_SOURCE_DIR}/plugins/CarlaBase/carla/source
		${CMAKE_SOURCE_DIR}/plugins/CarlaBase/carla/source/includes
		${CMAKE_SOURCE_DIR}/plugins/CarlaBase/carla/source/utils
		${CMAKE_SOURCE_DIR}/plugins/CarlaBase/carla/source/backend
		${CMAKE_SOURCE_DIR}/plugins/CarlaBase/CarlaConfig
		${CMAKE_BINARY_DIR}/plugins/CarlaBase)
	target_static_libraries(CarlaPlayImplTest PRIVATE lmmsobjs)
	target_link_libraries(CarlaPlayImplTest PRIVATE
		carlabase
		${QT_LIBRARIES}
		${QT_QTTEST_LIBRARY})
	target_compile_features(CarlaPlayImplTest PRIVATE cxx_std_20)
	target_compile_definitions(CarlaPlayImplTest PRIVATE LMMS_TESTING)
	add_dependencies(CarlaPlayImplTest carlabase)
	# Q050-481.3 r3: a legacy VST2 dump never applies more entries than the plug-in has parameters.
	add_executable(CarlaVst2LegacyStateTest src/plugins/CarlaVst2LegacyStateTest.cpp ${CMAKE_SOURCE_DIR}/plugins/CarlaBase/CarlaVst2Legacy.cpp)
	add_test(NAME CarlaVst2LegacyStateTest COMMAND CarlaVst2LegacyStateTest)
	set_tests_properties(CarlaVst2LegacyStateTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	target_include_directories(CarlaVst2LegacyStateTest PRIVATE
		$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
		${CMAKE_SOURCE_DIR}/plugins/CarlaBase
		${CMAKE_BINARY_DIR}/plugins/CarlaBase)
	target_compile_definitions(CarlaVst2LegacyStateTest PRIVATE CARLABASE_STATIC_DEFINE)
	target_link_libraries(CarlaVst2LegacyStateTest PRIVATE ${QT_LIBRARIES} ${QT_QTTEST_LIBRARY})
	target_compile_features(CarlaVst2LegacyStateTest PRIVATE cxx_std_20)
endif()

# cluster new-p16-314: the Carla parameter view's knob and spacer cleanup must not wrap its index on plug-ins
# with more than 32,767 layout items or 65,535 parameters. Header-only helper, so no Carla library is needed.
add_executable(CarlaKnobCleanupTest src/plugins/CarlaKnobCleanupTest.cpp)
add_test(NAME CarlaKnobCleanupTest COMMAND CarlaKnobCleanupTest)
set_tests_properties(CarlaKnobCleanupTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
	TIMEOUT 120)
target_include_directories(CarlaKnobCleanupTest PRIVATE
	${CMAKE_SOURCE_DIR}/plugins/CarlaBase)
target_link_libraries(CarlaKnobCleanupTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY})
target_compile_features(CarlaKnobCleanupTest PRIVATE cxx_std_20)

# cluster new-p14-390-port: CCONST in include/aeffectx.h must pack each byte unsigned, so a high-bit
# or negative byte does not sign-extend into the bytes above it. Header-only helper, so no product
# library is needed; the VOLATILE runtime cases keep the old signed shifts observable.
add_executable(CConstTest src/plugins/CConstTest.cpp)
add_test(NAME CConstTest COMMAND CConstTest)
set_tests_properties(CConstTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
	TIMEOUT 120)
target_include_directories(CConstTest PRIVATE
	${CMAKE_SOURCE_DIR}/include)
target_link_libraries(CConstTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY})
target_compile_features(CConstTest PRIVATE cxx_std_20)

# The raw ReverbSC support loop is a separate C source, so compile that exact
# implementation into its focused streaming regression test.
add_executable(ReverbSCRawProcessingTest
	src/plugins/ReverbSCRawProcessingTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/ReverbSC/base.c
)
add_test(NAME ReverbSCRawProcessingTest COMMAND ReverbSCRawProcessingTest)
target_include_directories(ReverbSCRawProcessingTest PRIVATE
	${CMAKE_SOURCE_DIR}/plugins/ReverbSC
)
target_link_libraries(ReverbSCRawProcessingTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
)
if(UNIX)
	target_link_libraries(ReverbSCRawProcessingTest PRIVATE m)
endif()
target_compile_features(ReverbSCRawProcessingTest PRIVATE cxx_std_20)
lmms_add_coverage(ReverbSCRawProcessingTest)

# The sfizz AVX gain regression must call the kernel compiled by sfzplayer_sfizz
# with its per-file -mavx flag. Other architectures use different kernels.
if(TARGET sfzplayer_sfizz
	AND (CMAKE_SYSTEM_PROCESSOR MATCHES "(x86_64|amd64|AMD64|x64|X64|i.86|x86|X86)"
		OR CMAKE_GENERATOR_PLATFORM MATCHES "(x64|Win32)")
	AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
	add_executable(SfzSimdGainAVXTest src/plugins/SfzSimdGainAVXTest.cpp)
	add_test(NAME SfzSimdGainAVXTest COMMAND SfzSimdGainAVXTest)
	target_include_directories(SfzSimdGainAVXTest PRIVATE
		${CMAKE_SOURCE_DIR}/plugins/SfzPlayer/sfizz/src/sfizz/simd)
	target_link_libraries(SfzSimdGainAVXTest PRIVATE sfzplayer_sfizz)
	set_tests_properties(SfzSimdGainAVXTest PROPERTIES SKIP_RETURN_CODE 77)

	# gainAVX must include the gain array in its unaligned-prologue check, exactly as gainSSE does.
	# An optimiser may fold that aligned gain load into an arithmetic operand, which accepts a
	# misaligned address and hides the fault, so this target compiles HelpersAVX.cpp from its own
	# source with the alignment sanitizer, which aborts on any 32-byte-aligned load of a
	# misaligned address instead of relying on the generated code's choice of instruction.
	add_executable(SfzSimdGainAVXAlignmentTest
		src/plugins/SfzSimdGainAVXAlignmentTest.cpp
		${CMAKE_SOURCE_DIR}/plugins/SfzPlayer/sfizz/src/sfizz/simd/HelpersAVX.cpp)
	add_test(NAME SfzSimdGainAVXAlignmentTest COMMAND SfzSimdGainAVXAlignmentTest)
	target_compile_features(SfzSimdGainAVXAlignmentTest PRIVATE cxx_std_17)
	target_include_directories(SfzSimdGainAVXAlignmentTest PRIVATE
		${CMAKE_SOURCE_DIR}/plugins/SfzPlayer/sfizz/src
		${CMAKE_SOURCE_DIR}/plugins/SfzPlayer/sfizz/src/sfizz
		${CMAKE_SOURCE_DIR}/plugins/SfzPlayer/sfizz/src/sfizz/simd
		${CMAKE_SOURCE_DIR}/plugins/SfzPlayer/sfizz/external/simde
		${CMAKE_SOURCE_DIR}/plugins/SfzPlayer/sfizz/external/filesystem/include)
	set_source_files_properties(
		${CMAKE_SOURCE_DIR}/plugins/SfzPlayer/sfizz/src/sfizz/simd/HelpersAVX.cpp
		PROPERTIES COMPILE_FLAGS "-mavx -Wno-error")
	target_compile_options(SfzSimdGainAVXAlignmentTest PRIVATE
		-fsanitize=alignment -fno-sanitize-recover=alignment)
	target_link_options(SfzSimdGainAVXAlignmentTest PRIVATE -fsanitize=alignment)
	set_tests_properties(SfzSimdGainAVXAlignmentTest PROPERTIES SKIP_RETURN_CODE 77)
endif()

# The NAM engine's block-spanning silence prewarm is tested without loading the
# plugin module, using a small model written by the test itself.
add_executable(NamModelPrewarmTest
	src/core/NamModelPrewarmTest.cpp
	${CMAKE_SOURCE_DIR}/plugins/NeuralAmp/nam/NamModel.cpp
	${CMAKE_SOURCE_DIR}/plugins/NeuralAmp/nam/NamModelLoader.cpp
)
add_test(NAME NamModelPrewarmTest COMMAND NamModelPrewarmTest)
target_include_directories(NamModelPrewarmTest PRIVATE
	${CMAKE_SOURCE_DIR}/plugins/NeuralAmp
	${CMAKE_SOURCE_DIR}/plugins/NeuralAmp/nam
	${CMAKE_SOURCE_DIR}/plugins/NeuralAmp/rtneural/modules/Eigen
	${CMAKE_SOURCE_DIR}/plugins/NeuralAmp/rtneural/modules/json
)
target_link_libraries(NamModelPrewarmTest PRIVATE
	${QT_LIBRARIES}
	${QT_QTTEST_LIBRARY}
	${CMAKE_DL_LIBS}
)
if(NOT MSVC)
	target_link_libraries(NamModelPrewarmTest PRIVATE m)
endif()
target_compile_features(NamModelPrewarmTest PRIVATE cxx_std_20)
target_compile_options(NamModelPrewarmTest PRIVATE ${ZENE_NAM_EIGEN_OPTIONS})
set_tests_properties(NamModelPrewarmTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
)

# The NAM loader is the only place a .nam file's declared dimensions become
# Eigen matrix sizes, and it is a self-contained engine with no Qt dependency.
# Keep its malformed-dimension regression in this suite so it runs from
# build/tests in a build without the plugin module.
add_executable(NamModelLoaderTest
	src/core/NamModelLoaderTest.cpp
	src/core/NamModelEigenWarningProbe.cpp
	${CMAKE_SOURCE_DIR}/plugins/NeuralAmp/nam/NamModel.cpp
	${CMAKE_SOURCE_DIR}/plugins/NeuralAmp/nam/NamModelLoader.cpp
)
add_test(NAME NamModelLoaderTest COMMAND NamModelLoaderTest)
target_include_directories(NamModelLoaderTest PRIVATE
	${CMAKE_SOURCE_DIR}/plugins/NeuralAmp
	${CMAKE_SOURCE_DIR}/plugins/NeuralAmp/nam
	${CMAKE_SOURCE_DIR}/plugins/NeuralAmp/rtneural/modules/Eigen
	${CMAKE_SOURCE_DIR}/plugins/NeuralAmp/rtneural/modules/json
)
target_link_libraries(NamModelLoaderTest PRIVATE ${CMAKE_DL_LIBS})
if(NOT MSVC)
	target_link_libraries(NamModelLoaderTest PRIVATE m)
endif()
target_compile_features(NamModelLoaderTest PRIVATE cxx_std_20)
target_compile_options(NamModelLoaderTest PRIVATE ${ZENE_NAM_EIGEN_OPTIONS})
# new-p14-205: the loader's path-selection reporting (NamModelLoader.cpp) is
# compiled only under this define, as in NeuralAmpModelLoadTest; the hook
# variable it references is defined by NamModelLoaderTest.cpp itself.
target_compile_definitions(NamModelLoaderTest PRIVATE ZENE_NAM_TEST_SEAM)

# The hosted macos-x86_64 job builds for a deployment target below macOS 10.15, where libc++
# marks std::filesystem unavailable ("'path' is unavailable: introduced in macOS 10.15").
# Recompile the real NamModelLoaderTest translation unit against a shadow <filesystem> that
# errors - the same availability contract - and run red/green probes first, so a use of
# std::filesystem is red on the Linux host that provides it (this CTest is Linux-only; the
# macOS job proves the real thing natively).
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND PYTHON3_EXECUTABLE)
	add_test(NAME NamModelLoaderPortabilityCheck
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/nam-model-loader-portability-check.py
			--source-root ${CMAKE_SOURCE_DIR}
			--build-dir ${CMAKE_BINARY_DIR})
	set_tests_properties(NamModelLoaderPortabilityCheck PROPERTIES TIMEOUT 300)
endif()

# The registration above is load-bearing: the macOS availability contract is only checked
# when the CTest exists. A use of PYTHON3_EXECUTABLE before its discovery made the condition
# false on a fresh configure and silently dropped it. This one fails on that ordering and,
# where the guarded CTest is registered at all (Linux), on a configured tree that lacks it.
if(PYTHON3_EXECUTABLE)
	set(NAM_PORTABILITY_REGISTRATION_ARGS --source-root ${CMAKE_SOURCE_DIR})
	if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
		list(APPEND NAM_PORTABILITY_REGISTRATION_ARGS --build-dir ${CMAKE_BINARY_DIR})
	endif()
	add_test(NAME NamPortabilityRegistrationCheck
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/nam-portability-registration-check.py
			${NAM_PORTABILITY_REGISTRATION_ARGS})
	set_tests_properties(NamPortabilityRegistrationCheck PROPERTIES TIMEOUT 120)
endif()

# Vendored Eigen emits -Wdeprecated-enum-enum-conversion on aarch64 and -DUSE_WERROR makes it an
# error (linux-arm64 CI, NamModelLoaderTest). Fail when any target that compiles NamModel.cpp
# lacks -Wno-error=deprecated-enum-enum-conversion, in the CMake sources and in this build.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND PYTHON3_EXECUTABLE)
	add_test(NAME NamEigenOptionsCoverageCheck
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/nam-eigen-options-coverage-check.py
			--source-root ${CMAKE_SOURCE_DIR}
			--build-dir ${CMAKE_BINARY_DIR})
	set_tests_properties(NamEigenOptionsCoverageCheck PROPERTIES TIMEOUT 120)
endif()

# Train 51: reproduce the four hosted test-source compiler failures on Linux.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND PYTHON3_EXECUTABLE)
	add_test(NAME Train51Portability COMMAND ${PYTHON3_EXECUTABLE}
		${CMAKE_CURRENT_SOURCE_DIR}/train-51-portability-check.py
		--source-root ${CMAKE_SOURCE_DIR})
	set_tests_properties(Train51Portability PROPERTIES TIMEOUT 120)
endif()

# Cluster ci-d3e29f18fa53a626: Qt 5 has no QStringList (count, value) fill constructor; compile the
# expected-fader list derived from the test source against Qt 5 (red on the old spelling, green fixed).
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND PYTHON3_EXECUTABLE)
	add_test(NAME CiD3e29f18MixerFadersPortability COMMAND ${PYTHON3_EXECUTABLE}
		${CMAKE_CURRENT_SOURCE_DIR}/ci-d3e29f18-mixer-faders-portability-check.py
		--source-root ${CMAKE_SOURCE_DIR})
	set_tests_properties(CiD3e29f18MixerFadersPortability PROPERTIES TIMEOUT 120)
endif()

# Train 48: optional FFmpeg and platform-specific fixture compilation.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND PYTHON3_EXECUTABLE)
	add_test(NAME Train48Portability COMMAND ${PYTHON3_EXECUTABLE}
		${CMAKE_CURRENT_SOURCE_DIR}/train-48-portability-check.py
		--source-root ${CMAKE_SOURCE_DIR} --build-dir ${CMAKE_BINARY_DIR}
		--moc $<TARGET_FILE:Qt${QT_VERSION_MAJOR}::moc> --qt-major ${QT_VERSION_MAJOR})
	set_tests_properties(Train48Portability PROPERTIES TIMEOUT 300)
endif()

# Cluster ci-00e6f05f41fa4f1a: the Windows-arm64 runner is clang/mingw, which
# defines _WIN32 but not _MSC_VER. SfzDistoBuffersTest's aligned operators must
# follow the Windows CRT there, not posix_memalign. The probe compiles the
# platform blocks extracted from the real source, natively and with _WIN32.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND PYTHON3_EXECUTABLE)
	add_test(NAME WindowsArm64AlignedNewCheck COMMAND ${PYTHON3_EXECUTABLE}
		${CMAKE_CURRENT_SOURCE_DIR}/windows-arm64-aligned-new-check.py
		--source-root ${CMAKE_SOURCE_DIR})
	set_tests_properties(WindowsArm64AlignedNewCheck PROPERTIES TIMEOUT 120)
endif()

# Train 47: exercise the Qt5 JSON and Windows fixture compiler contracts.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND PYTHON3_EXECUTABLE)
	add_test(NAME Train47Portability COMMAND ${PYTHON3_EXECUTABLE}
		${CMAKE_CURRENT_SOURCE_DIR}/train-47-portability-check.py
		--source-root ${CMAKE_SOURCE_DIR} --build-dir ${CMAKE_BINARY_DIR})
	set_tests_properties(Train47Portability PROPERTIES TIMEOUT 120)
endif()

# Train 43: compile hosted API contracts without changing deployment targets.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND PYTHON3_EXECUTABLE)
	add_test(NAME Train43Portability COMMAND ${PYTHON3_EXECUTABLE}
		${CMAKE_CURRENT_SOURCE_DIR}/train-43-portability-check.py
		--source-root ${CMAKE_SOURCE_DIR} --build-dir ${CMAKE_BINARY_DIR}
		--moc $<TARGET_FILE:Qt${QT_VERSION_MAJOR}::moc>)
	set_tests_properties(Train43Portability PROPERTIES TIMEOUT 300)
endif()

# Accepted CI portability regressions, consolidated for train 32.
if(PYTHON3_EXECUTABLE)
	add_test(NAME Qt5QStringListAssignmentCheck
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/Qt5QStringListAssignmentCheck.py
			--root ${CMAKE_SOURCE_DIR}
			--build-dir ${CMAKE_BINARY_DIR}
			--cxx ${CMAKE_CXX_COMPILER})
	set_tests_properties(Qt5QStringListAssignmentCheck PROPERTIES TIMEOUT 600)
endif()

# Cluster ci-8764ffa3b495466c: the sends-on-faders regression used Qt 6's inherited
# QStringList(size, value) constructor, which Qt 5.15 does not have. The check derives the
# faders/volume comparison from the test source and compiles it against Qt 5 (and Qt 6 when
# that tree is installed), with the Qt 6-only spelling as its failing control.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND PYTHON3_EXECUTABLE)
	add_test(NAME Qt5QStringListSizeConstructorCheck
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/Qt5QStringListSizeConstructorCheck.py
			--root ${CMAKE_SOURCE_DIR}
			--cxx ${CMAKE_CXX_COMPILER})
	set_tests_properties(Qt5QStringListSizeConstructorCheck PROPERTIES TIMEOUT 120)
endif()

if(PYTHON3_EXECUTABLE)
	add_test(NAME Qt5WorkerThreadCheck
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/qt5-worker-thread-check.py
			--root ${CMAKE_SOURCE_DIR}
			--build-dir ${CMAKE_BINARY_DIR}
			--moc $<TARGET_FILE:Qt${QT_VERSION_MAJOR}::moc>)
	set_tests_properties(Qt5WorkerThreadCheck PROPERTIES TIMEOUT 300)
endif()

# Cluster ci-539b88713935565b-port: RemotePluginAudioPortsShmCompileCheck compiles the test
# with SYNC_WITH_SHM_FIFO but without -Werror=unused-function and is not a ctest, so removing
# the #ifndef SYNC_WITH_SHM_FIFO guard around countCriticals stayed green on Linux while the
# hosted mingw64 job (no <sys/ipc.h>) failed. This check reuses that target's compile command
# plus -Werror=unused-function and fails on any diagnostic.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND PYTHON3_EXECUTABLE)
	add_test(NAME RemotePluginShmUnusedHelperCheck
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/remote-plugin-shm-unused-helper-check.py
			--root ${CMAKE_SOURCE_DIR}
			--build-dir ${CMAKE_BINARY_DIR}
			--cxx ${CMAKE_CXX_COMPILER})
	set_tests_properties(RemotePluginShmUnusedHelperCheck PROPERTIES TIMEOUT 300)
endif()

# Cluster ci-65b196d0fc091d87: hosted linux-x86_64 (ubuntu-22.04, GCC 11) stopped at
# MidiHandoffQueue.h:607 with "'maybe_unused' attribute ignored [-Werror=attributes]" on
# the m_pendingSlotReads data member (GCC 11 warns on [[maybe_unused]] for a FIELD_DECL;
# fixed in GCC 12). This source sweep fails on any product header carrying the attribute
# on a data member, on every host, so the defect cannot return behind a newer compiler.
if(PYTHON3_EXECUTABLE)
	add_test(NAME MidiHandoffMaybeUnusedMemberCheck
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/midi-handoff-maybe-unused-member-check.py
			--root ${CMAKE_SOURCE_DIR})
	set_tests_properties(MidiHandoffMaybeUnusedMemberCheck PROPERTIES TIMEOUT 120)
endif()

if(PYTHON3_EXECUTABLE)
	add_test(NAME Qt5QStringListBraceCheck
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/Qt5QStringListBraceCheck.py
			--root ${CMAKE_SOURCE_DIR}
			--cxx ${CMAKE_CXX_COMPILER})
	set_tests_properties(Qt5QStringListBraceCheck PROPERTIES TIMEOUT 900)
endif()

if(PYTHON3_EXECUTABLE)
	add_test(NAME Qt5QStringListAssignCheck
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/Qt5QStringListAssignCheck.py
			--root ${CMAKE_SOURCE_DIR}
			--build-dir ${CMAKE_BINARY_DIR}
			--cxx ${CMAKE_CXX_COMPILER})
	set_tests_properties(Qt5QStringListAssignCheck PROPERTIES TIMEOUT 300)
endif()

if(PYTHON3_EXECUTABLE AND NOT WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
	add_test(NAME MacosSyncAvailabilityCheck
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/macos-sync-availability-check.py
			--root ${CMAKE_SOURCE_DIR}
			--build-dir ${CMAKE_BINARY_DIR})
	set_tests_properties(MacosSyncAvailabilityCheck PROPERTIES TIMEOUT 300)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND PYTHON3_EXECUTABLE)
	add_test(NAME NamHarnessWindowsClockCheck
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/nam-harness-windows-clock-check.py
			--source-root ${CMAKE_SOURCE_DIR}
			--build-dir ${CMAKE_BINARY_DIR})
	set_tests_properties(NamHarnessWindowsClockCheck PROPERTIES TIMEOUT 300)
endif()

# Native VST3 instrument fixture and its probe.
#
# Opt-in on purpose: cmake/modules/Vst3Sdk.cmake builds lmms_vst3_sdk whenever
# the SDK checkout exists, but an ordinary build has no business gaining a test
# instrument, so it is behind WANT_VST3_TEST_INSTRUMENT (default OFF) and is
# never installed. See tests/data/vst3-test-instrument/CMakeLists.txt and
# docs/VST3-INSTRUMENT-FIXTURE.md (which records why the fixture exists at all).
if(TARGET lmms_vst3_sdk)
	option(WANT_VST3_TEST_INSTRUMENT
		"Build the VST3 instrument test fixture and its probe (test subject only)" OFF)
	if(WANT_VST3_TEST_INSTRUMENT)
		add_subdirectory(data/vst3-test-instrument)

		# Q050-490: the VST3 host's editor - open, host and plug-in resize, close, reopen, the
		# named refusal, the zoom - against the fixture's view, on EVERY platform that builds
		# the fixture: X11 on Linux, HWND on Windows, NSView on macOS (the fixture's bundle
		# layout and entry point are per platform). It compiles the host sources itself, as
		# Vst3InstrumentTest does.
		add_executable(Vst3EditorTest
			src/plugins/Vst3EditorTest.cpp
			${CMAKE_SOURCE_DIR}/plugins/Vst3Effect/Vst3BusMap.cpp
			${CMAKE_SOURCE_DIR}/plugins/Vst3Effect/Vst3Host.cpp
			${CMAKE_SOURCE_DIR}/plugins/Vst3Effect/Vst3HostParameters.cpp
			${CMAKE_SOURCE_DIR}/plugins/Vst3Effect/Vst3HostReports.cpp
			${CMAKE_SOURCE_DIR}/plugins/Vst3Effect/Vst3EditorSession.cpp
			${CMAKE_SOURCE_DIR}/src/core/PluginEditorHost.cpp
			${CMAKE_SOURCE_DIR}/plugins/Vst3Effect/Vst3MidiEvent.cpp
			${CMAKE_SOURCE_DIR}/plugins/Vst3Effect/Vst3MidiMapping.cpp
			${CMAKE_SOURCE_DIR}/src/core/PluginHostChunking.cpp
		)
		add_test(NAME Vst3EditorTest COMMAND Vst3EditorTest)
		target_compile_definitions(Vst3EditorTest PRIVATE LMMS_STATIC_DEFINE)
		target_include_directories(Vst3EditorTest PRIVATE
			${CMAKE_BINARY_DIR}
			${CMAKE_BINARY_DIR}/src
			${CMAKE_SOURCE_DIR}/include
			${CMAKE_SOURCE_DIR}/plugins/Vst3Effect
		)
		target_compile_features(Vst3EditorTest PRIVATE cxx_std_20)
		target_link_libraries(Vst3EditorTest PRIVATE
			${QT_LIBRARIES}
			${QT_QTTEST_LIBRARY}
			lmms_vst3_sdk
			${CMAKE_DL_LIBS}
		)
		target_compile_definitions(Vst3EditorTest PRIVATE
			LMMS_TESTING
			VST3_TEST_INSTRUMENT_BUNDLE="${LMMS_VST3_TEST_BUNDLE_DIR}"
		)
		add_dependencies(Vst3EditorTest vst3-test-instrument)
	endif()
	# Q050-214: the VST3 fixture reports the scripted editor gesture through the handler the host gave it.
	if(WANT_VST3_TEST_INSTRUMENT AND TARGET vst3effect AND TARGET vst3instrument AND TARGET PluginGestureUndoTest)
		target_compile_definitions(PluginGestureUndoTest PRIVATE
			VST3_TEST_INSTRUMENT_BUNDLE="${LMMS_VST3_TEST_BUNDLE_DIR}")
		add_dependencies(PluginGestureUndoTest vst3-test-instrument vst3effect vst3instrument)
	endif()
	# The rest of the fixture's suite - the probe, the MIDI path, the product-level and
	# socket-driven cases - has only ever run on the linux-x86_64 job, and stays there: the
	# Windows and macOS jobs build the fixture for the editor cases above (Q050-490).
	if(WANT_VST3_TEST_INSTRUMENT AND CMAKE_SYSTEM_NAME STREQUAL "Linux")

		# A probe, not a QTest class: it is the independent check that the
		# fixture really reads ProcessData::inputEvents and renders audio in
		# response. Helper executables are explicitly out of scope for Gate 3
		# (see the note at the bottom of tests/no-tautology-gate.sh); this one
		# still exits non-zero on a failed check, so ctest enforces it.
		add_executable(Vst3InstrumentFixtureProbe
			src/plugins/Vst3InstrumentFixtureProbe.cpp
		)
		target_include_directories(Vst3InstrumentFixtureProbe PRIVATE
			${CMAKE_SOURCE_DIR}/include
		)
		target_compile_features(Vst3InstrumentFixtureProbe PRIVATE cxx_std_17)
		target_link_libraries(Vst3InstrumentFixtureProbe PRIVATE
			lmms_vst3_sdk
			${CMAKE_DL_LIBS}
		)
		target_compile_definitions(Vst3InstrumentFixtureProbe PRIVATE
			VST3_TEST_INSTRUMENT_BUNDLE="${LMMS_VST3_TEST_BUNDLE_DIR}"
		)
		add_dependencies(Vst3InstrumentFixtureProbe vst3-test-instrument)
		add_test(NAME Vst3InstrumentFixtureProbe COMMAND Vst3InstrumentFixtureProbe)
	
		# Host-level proof of the MIDI event path: the host fills
		# ProcessData::inputEvents from pushMidiEvent(), and the timing is sample
		# accurate. It compiles the host sources itself, exactly as ClapHostTest
		# does for the CLAP host, so it exercises the shipped Vst3Host.
		add_executable(Vst3InstrumentTest
			src/plugins/Vst3InstrumentTest.cpp
			${CMAKE_SOURCE_DIR}/plugins/Vst3Effect/Vst3BusMap.cpp
			${CMAKE_SOURCE_DIR}/plugins/Vst3Effect/Vst3Host.cpp
			${CMAKE_SOURCE_DIR}/plugins/Vst3Effect/Vst3HostParameters.cpp
			${CMAKE_SOURCE_DIR}/plugins/Vst3Effect/Vst3HostReports.cpp
			${CMAKE_SOURCE_DIR}/plugins/Vst3Effect/Vst3EditorSession.cpp
			${CMAKE_SOURCE_DIR}/src/core/PluginEditorHost.cpp
			${CMAKE_SOURCE_DIR}/plugins/Vst3Effect/Vst3MidiEvent.cpp
			${CMAKE_SOURCE_DIR}/plugins/Vst3Effect/Vst3MidiMapping.cpp
			# the host path's chunking counters (CODE-4), core-owned
			${CMAKE_SOURCE_DIR}/src/core/PluginHostChunking.cpp
		)
		add_test(NAME Vst3InstrumentTest COMMAND Vst3InstrumentTest)
		lmms_link_allocation_probe(Vst3InstrumentTest
			"${CMAKE_CURRENT_SOURCE_DIR}/src/plugins/Vst3InstrumentTest.cpp")
		# Compiles core sources directly: the define must apply to THIS target's
		# own compilation - STATIC_COMPILE_DEFINITIONS only reaches linking targets.
		target_compile_definitions(Vst3InstrumentTest PRIVATE LMMS_STATIC_DEFINE)
		target_include_directories(Vst3InstrumentTest PRIVATE
			# the generated lmms_export.h, which the core headers carry
			${CMAKE_BINARY_DIR}/src
			${CMAKE_SOURCE_DIR}/include
			${CMAKE_SOURCE_DIR}/plugins/Vst3Effect
			# tests/src/core/AllocationProbe.h - the allocation counter the
			# real-time assertion uses; the tests beside it include it by
			# name, so this test does too.
			${CMAKE_CURRENT_SOURCE_DIR}/src/core
		)
		target_compile_features(Vst3InstrumentTest PRIVATE cxx_std_20)
		target_link_libraries(Vst3InstrumentTest PRIVATE
			${QT_LIBRARIES}
			${QT_QTTEST_LIBRARY}
			lmms_vst3_sdk
			${CMAKE_DL_LIBS}
		)
		target_compile_definitions(Vst3InstrumentTest PRIVATE
			LMMS_TESTING
			VST3_TEST_INSTRUMENT_BUNDLE="${LMMS_VST3_TEST_BUNDLE_DIR}"
			VST3_TEST_MONO_INSTRUMENT_BUNDLE="${LMMS_VST3_MONO_TEST_BUNDLE_DIR}"
		)
		add_dependencies(Vst3InstrumentTest
			vst3-test-instrument
			vst3-test-mono-instrument)

		# Product-level proof: a MidiClip drives the real vst3instrument MODULE
		# through the track's MIDI path, and the instrument's state survives the
		# project file. It needs the plug-in target, which exists only where VST3
		# hosting is enabled at all.
		if(TARGET vst3instrument)
			add_executable(Vst3InstrumentIntegrationTest
				src/plugins/Vst3InstrumentIntegrationTest.cpp
				${CMAKE_SOURCE_DIR}/plugins/Vst3Effect/Vst3BusMap.cpp
				${CMAKE_SOURCE_DIR}/plugins/Vst3Effect/Vst3Host.cpp
				${CMAKE_SOURCE_DIR}/plugins/Vst3Effect/Vst3HostParameters.cpp
				${CMAKE_SOURCE_DIR}/plugins/Vst3Effect/Vst3HostReports.cpp
				${CMAKE_SOURCE_DIR}/plugins/Vst3Effect/Vst3EditorSession.cpp
				${CMAKE_SOURCE_DIR}/plugins/Vst3Effect/Vst3MidiEvent.cpp
				${CMAKE_SOURCE_DIR}/plugins/Vst3Effect/Vst3MidiMapping.cpp
			)
			add_test(NAME Vst3InstrumentIntegrationTest
				COMMAND Vst3InstrumentIntegrationTest)
			# It constructs a full Engine and opens the instrument's generated
			# view, so it needs a Qt platform plugin even when headless.
			set_tests_properties(Vst3InstrumentIntegrationTest PROPERTIES
				ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
			# It drives plugin.editor_open/close through the registry: their replies are held
			# to their schemas, as every LMMS_TESTS entry's are.
			if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.22)
				set_tests_properties(Vst3InstrumentIntegrationTest PROPERTIES
					ENVIRONMENT_MODIFICATION "ZENE_CONTROL_CHECK_RESULTS=set:1")
			endif()
			target_include_directories(Vst3InstrumentIntegrationTest PRIVATE
				$<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>
				${CMAKE_SOURCE_DIR}/plugins/Vst3Instrument
				${CMAKE_SOURCE_DIR}/plugins/Vst3Effect
				${CMAKE_SOURCE_DIR}/plugins/Vst3Effect
				${CMAKE_SOURCE_DIR}/plugins/Vst3Instrument
			)
			target_static_libraries(Vst3InstrumentIntegrationTest PRIVATE lmmsobjs)
			target_link_libraries(Vst3InstrumentIntegrationTest PRIVATE
				${QT_LIBRARIES}
				${QT_QTTEST_LIBRARY}
				lmms_vst3_sdk
				${CMAKE_DL_LIBS}
			)
			target_compile_features(Vst3InstrumentIntegrationTest PRIVATE cxx_std_20)
			target_compile_definitions(Vst3InstrumentIntegrationTest PRIVATE
				LMMS_STATIC_DEFINE
				LMMS_TESTING
				VST3_INSTRUMENT_PLUGIN_PATH="$<TARGET_FILE:vst3instrument>"
				VST3_INSTRUMENT_PLUGIN_DIR="$<TARGET_FILE_DIR:vst3instrument>"
				VST3_TEST_INSTRUMENT_BUNDLE="${LMMS_VST3_TEST_BUNDLE_DIR}"
				# The EFFECT class a project can name as an instrument (cluster new-p17-199): the
				# instrument host must say why such a track has no usable instrument. It is the
				# same SDK sample Vst3HostTest and Vst3EffectIntegrationTest host.
				VST3_TEST_EFFECT_BUNDLE="${LMMS_VST3_TEST_EFFECT_BUNDLE_DIR}"
			)
			# The module resolves LMMS core symbols from the host process, exactly
			# like the real lmms binary (src/CMakeLists.txt sets ENABLE_EXPORTS ON)
			# and like PluginPortsMigrationTest does.
			set_target_properties(Vst3InstrumentIntegrationTest PROPERTIES
				ENABLE_EXPORTS ON)
			add_dependencies(Vst3InstrumentIntegrationTest
				vst3instrument
				vst3-test-instrument
				vst3-test-effect)
			# 0.5.0 MX-094: the effect host opens the fixture's editor at the device's zoom.
			if(TARGET vst3effect)
				add_dependencies(Vst3InstrumentIntegrationTest vst3effect)
			endif()
		endif()

		# The SOCKET-DRIVEN half of the same feature (feature row 78, board task
		# #668). Vst3InstrumentIntegrationTest above loads the module through the
		# engine; this is what makes it reachable from the control surface - the
		# device catalogue test points the product's VST3 search directory at this
		# fixture's own bundle, so plugin.list enumerates a real VST3 class and
		# plugin.load loads it onto an instrument track through the registry. The
		# acceptance contract (CHARTER 3.1) is what the case exists for: a feature
		# that cannot be driven through the socket is not in the release. Without
		# this option the define is absent and the case skips.
		# MX-157: the VST3 fixture's latent mode (VST3_TEST_INSTRUMENT_LATENCY) is the VST3 subject.
		if(TARGET vst3instrument AND TARGET InstrumentLatencyPdcTest)
			get_filename_component(LMMS_VST3_LATENCY_FIXTURE_DIR "${LMMS_VST3_TEST_BUNDLE_DIR}" DIRECTORY)
			target_compile_definitions(InstrumentLatencyPdcTest PRIVATE
				VST3_TEST_INSTRUMENT_DIR="${LMMS_VST3_LATENCY_FIXTURE_DIR}")
			add_dependencies(InstrumentLatencyPdcTest vst3instrument vst3-test-instrument)
		endif()
		if(TARGET vst3instrument AND TARGET ControlDeviceCatalogueTest)
			# The bundle's own directory: the directory the product's VST3 scan
			# walks (ConfigManager::setVSTDir() takes exactly this).
			get_filename_component(LMMS_VST3_TEST_FIXTURE_DIR
				"${LMMS_VST3_TEST_BUNDLE_DIR}" DIRECTORY)
			target_compile_definitions(ControlDeviceCatalogueTest PRIVATE
				VST3_TEST_INSTRUMENT_DIR="${LMMS_VST3_TEST_FIXTURE_DIR}"
			)
			add_dependencies(ControlDeviceCatalogueTest
				vst3instrument
				vst3-test-instrument
			)
		endif()
		# Cluster stress-3: the three-channel variant is hosted by vst3effect and vst3instrument.
		if(TARGET vst3effect AND TARGET vst3instrument AND TARGET ControlHostedBusLayoutTest)
			target_compile_definitions(ControlHostedBusLayoutTest PRIVATE
				VST3_TEST_THREE_INSTRUMENT_BUNDLE="${LMMS_VST3_THREE_TEST_BUNDLE_DIR}")
			add_dependencies(ControlHostedBusLayoutTest vst3effect vst3instrument
				vst3-test-three-channel-instrument)
		endif()
		# The VST3 EFFECT half: plugin.list carries the SDK's gain sample and plugin.load hosts it in
		# vst3effect.
		if(TARGET vst3effect AND TARGET vst3-test-effect AND TARGET ControlDeviceCatalogueTest)
			get_filename_component(LMMS_VST3_TEST_EFFECT_FIXTURE_DIR
				"${LMMS_VST3_TEST_EFFECT_BUNDLE_DIR}" DIRECTORY)
			target_compile_definitions(ControlDeviceCatalogueTest PRIVATE
				VST3_TEST_EFFECT_DIR="${LMMS_VST3_TEST_EFFECT_FIXTURE_DIR}")
			add_dependencies(ControlDeviceCatalogueTest vst3effect vst3-test-effect)
		endif()
endif()
endif()
# ---------------------------------------------------------------------------
# Agent control surface (SPEC A12/A16). The ControlRegistryTest unit test runs
# in the LMMS_TESTS loop above; this one starts the real binary with
# --control-socket under QT_QPA_PLATFORM=offscreen and drives it from an
# EXTERNAL Python client over the AF_UNIX socket, so the socket, the wire
# framing and the command groups are exercised end to end.
# ---------------------------------------------------------------------------
# (PYTHON3_EXECUTABLE is discovered once, near the top of this file.)
# Cluster ci-0ff72c5279856e5d: the windows-arm64 configure regression. That job failed at
# the generate step because Threads::Threads was not defined above the tests on Windows -
# the top-level pthread check is gated to the pthread platforms, and FindSDL2.cmake's own
# Threads lookup is skipped when SDL2 ships a CMake config package. The driver configures a
# scratch project under that exact condition and asserts the target resolves.
if(PYTHON3_EXECUTABLE)
	add_test(NAME ThreadsTargetWindowsConfigure
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/threads-target-windows-configure.py
			${CMAKE_CURRENT_BINARY_DIR}/threads-target-windows)
	set_tests_properties(ThreadsTargetWindowsConfigure PROPERTIES TIMEOUT 300)
endif()
# Keep each NAM WAV output failure independently discoverable and attributable.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND PYTHON3_EXECUTABLE AND TARGET nam_harness)
	set(NAM_HARNESS_WAV_FAILURE_SCRIPT
		${CMAKE_SOURCE_DIR}/plugins/NeuralAmp/tests/wav_write_failure_test.py)
	foreach(case legacy-wav write-input-wav wav-run)
		add_test(NAME NAMHarnessWavWriteFailure_${case}
			COMMAND ${PYTHON3_EXECUTABLE} ${NAM_HARNESS_WAV_FAILURE_SCRIPT}
				$<TARGET_FILE:nam_harness> ${case})
		set_tests_properties(NAMHarnessWavWriteFailure_${case} PROPERTIES TIMEOUT 60)
	endforeach()
endif()
# The NeuralAmp harness regression starts the real headless harness and checks
# that equal-length WAVs at different sample rates are rejected.
if(PYTHON3_EXECUTABLE AND TARGET nam_harness)
	add_test(NAME NeuralAmpCompareRateTest
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_SOURCE_DIR}/plugins/NeuralAmp/tests/compare_rate_test.py
			$<TARGET_FILE:nam_harness>)
	set_tests_properties(NeuralAmpCompareRateTest PROPERTIES TIMEOUT 60)
endif()
# The control surface suite is POSIX-only: its clients are AF_UNIX clients, so there is no
# socket for them to drive on Windows - where the transport is a NAMED PIPE behind the same
# contract (CODE-9) and has its own Windows-only proof below. The tests were registered on
# every platform and failed on Windows in 0.07 s each - run #34731085749
# (msvc-x64: 10 control-surface failures out of 14) - which reads as a defect and is a platform
# fact. Registered on UNIX only. The suite stays ACTIVE everywhere it can run, including the
# hardware-less CI runners, where its failure mode is the real thing it exists to catch.
IF(WIN32)
	SET(CONTROL_SUITE_AVAILABLE FALSE)
ELSE()
	SET(CONTROL_SUITE_AVAILABLE TRUE)
ENDIF()
# ---------------------------------------------------------------------------
# LuaApiSurface (0.3.0 feature row 50): the version + compatibility policy as a
# RATCHET. docs/LUA-API-SURFACE.md is the API surface of the version this tree
# declares, derived from the registration sources by tests/lua-api-surface.py.
# The test re-derives it and fails on drift in EITHER direction - a removed name
# (breaking: needs a MAJOR bump) and an added one (additive: needs a MINOR bump)
# - naming the entries and quoting the policy. It needs no build of the product:
# the surface is what the sources register, so it runs on every platform and on a
# machine that cannot build the DAW. docs/LUA-COMPATIBILITY-POLICY.md, section 2.
if(PYTHON3_EXECUTABLE)
	add_test(NAME LuaApiSurface
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/lua-api-surface.py
			--check
			--root ${CMAKE_SOURCE_DIR}
			--manifest ${CMAKE_SOURCE_DIR}/docs/LUA-API-SURFACE.md
	)
endif()

# The Windows half of the control surface (CODE-9): the same JSON-RPC framing, the same
# command ids and the same typed refusal shapes, over a NAMED PIPE. This smoke test starts
# THIS binary with --control-socket \\.\pipe\<name>, connects with CreateFileW, and checks
# the framing (two requests in one write, two whole reply lines), the ids the surface
# carries, the malformed-line and unknown-command refusals, the 1 MiB request-line cap, the
# start-up refusal a launcher reads for a path that is not a pipe name, and the shutdown
# (control.quit answers, the process exits, the name is gone). It is the Windows half's
# evidence and it is CI-only: the lane that wrote the transport had no Windows toolchain
# (docs/CONTROL-NAMED-PIPE.md). Registered on Windows only, and only when a python3 is on
# the PATH - a test that could not run must not be registered as one that passed.
IF(WIN32 AND PYTHON3_EXECUTABLE)
	add_test(NAME ControlNamedPipeSmoke
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-named-pipe-smoke.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlNamedPipeSmoke PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
		# 77 = "nothing to drive" (the file exits 77 when its argument is not a
		# binary): reported as Skipped, the same convention the session-lifecycle
		# transcript uses.
		SKIP_RETURN_CODE 77
	)
ENDIF()

# Cluster 4089 (BUG 12): closeWin32() cleared m_pipeName before joining the accept
# thread that read it - an unsynchronized QString data race when close followed
# listen immediately. The named-pipe transport is Windows-only (compiles to
# nothing on POSIX), so the invariants that remove the race - the acceptor works
# on a by-value copy of the pipe name, and the member is cleared only after the
# join - are pinned from the sources by a check that runs wherever a python3 is.
if(PYTHON3_EXECUTABLE)
	add_test(NAME ControlWin32PipeRaceCheck
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-win32-pipe-race-check.py
			${CMAKE_SOURCE_DIR})
	set_tests_properties(ControlWin32PipeRaceCheck PROPERTIES TIMEOUT 300)
endif()

# The golden-audio programme's MEASURING INSTRUMENT, controlled on inputs whose answer is
# known (2026-09-15, lane 030/golden-audio, board task #679). tests/golden_audio_selftest.py
# synthesises its WAVs in a temp directory - two identical renders, one sample moved by one
# LSB, a stated -0.5 dB gain, two silent files, a three-render floor - and requires the
# instrument to report exactly that, including that the deliberate gain change FAILS the
# comparison and a change below the floor does not. No binary, no engine and no socket: it
# is registered on every platform a python3 is on, because a comparison whose control only
# runs on one platform is a claim rather than a control. It is also the only ctest that
# covers the measurement core itself (tests/golden_audio_lib.py).
if(PYTHON3_EXECUTABLE)
	add_test(NAME GoldenAudioSelfTest
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/golden_audio_selftest.py)
	set_tests_properties(GoldenAudioSelfTest PROPERTIES TIMEOUT 300)
endif()

# Qt 5 moc portability (cluster ci-v041-1, 2026-10-27). The Qt 5.15.3 moc of the hosted
# linux-x86_64 job cannot parse a trailing return type on a meta-method (a slots:/signals:
# member or a Q_INVOKABLE one) - "include/Song.h:706: Parse error" stopped AutoMoc and the
# whole build - while the Qt 6 moc here accepts it. The check reads sources only, runs its
# own red/green fixtures first, and is registered wherever a python3 is.
if(PYTHON3_EXECUTABLE)
	add_test(NAME MocQt5TrailingReturnCheck
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/moc-qt5-trailing-return-check.py
			${CMAKE_SOURCE_DIR})
	set_tests_properties(MocQt5TrailingReturnCheck PROPERTIES TIMEOUT 300)
endif()

# Qt 5 overloaded-signal portability (cluster ci-8fceff87a3151aad, 2026-11-13). The hosted
# windows-arm64 job builds against Qt 5.15, where QSpinBox declares valueChanged(int) AND a
# deprecated valueChanged(const QString &): a bare `&QSpinBox::valueChanged` is an overload set
# and the PMF connect() cannot deduce it - "FollowActionEditor.cpp:207:11: error: no matching
# member function for call to 'connect'" stopped the whole build. Qt 6 dropped the QString
# overload, so the Qt 6 build here never notices. The same trap exists for QDoubleSpinBox,
# QComboBox, QButtonGroup, QProcess, QCompleter, QSignalMapper, QSqlDriver and QTextBrowser.
# The check reads sources only, runs its own red/green fixtures first, and is registered
# wherever a python3 is.
if(PYTHON3_EXECUTABLE)
	add_test(NAME Qt5OverloadedSignalCheck
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/qt5-overloaded-signal-check.py
			${CMAKE_SOURCE_DIR})
	set_tests_properties(Qt5OverloadedSignalCheck PROPERTIES TIMEOUT 300)
endif()

# Train 29: rerun the actual failed Gate 4 in non-writing mode alongside the
# focused metric assertion and note-editor behavior tests.
# Train 29 file-length splits: exercise the unchanged ratchet without writing its baseline.
add_custom_target(FileLengthGate
	COMMAND bash ${CMAKE_SOURCE_DIR}/tests/file-length-gate.sh --check
	WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
	VERBATIM)
add_test(NAME FileLengthGate
	COMMAND bash ${CMAKE_SOURCE_DIR}/tests/file-length-gate.sh --check)
set_tests_properties(FileLengthGate PROPERTIES
	WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
	TIMEOUT 300)

# Train 29 registered the unchanged Gate 4 executable with --check as NoteCanvasComplexityGate.
# No SKIP_RETURN_CODE: this gate is the complexity ratchet, and a host that cannot measure must
# report a failure rather than a skip (cluster testfix-NoteCanvasComplexityGate, 2026-12-01).
add_test(NAME NoteCanvasComplexityGate
	COMMAND bash ${CMAKE_SOURCE_DIR}/tests/complexity-gate.sh --check)
set_tests_properties(NoteCanvasComplexityGate PROPERTIES
	WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} TIMEOUT 300)

# Holds that rule: with no lizard on PATH the gate must exit non-zero and never 77 (CTest's skip
# code), so no host can report this ratchet green without measuring it, and with the probe answered
# it must go on to measure. It drives the gate's own python3 probe through PATH, so it answers the
# same way on a host with lizard and on one without. POSIX only: the seam is a /bin/sh shim.
if(PYTHON3_EXECUTABLE AND UNIX)
	add_test(NAME ComplexityGateMissingTool
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/complexity-gate-missing-tool-check.py
			${CMAKE_SOURCE_DIR})
	set_tests_properties(ComplexityGateMissingTool PROPERTIES TIMEOUT 300)
endif()

# Per-method complexity regression (cluster ci-6d61162ce0abfd39, 2026-11-10). Hosted CI failed
# Gate 4 - the CCN <= 10 ratchet - at a1a98b67b2 with eight regressions, each a function that had
# grown past the target. The repair is a behaviour-preserving extraction, so the complexity IS the
# observable change and this check holds it: it measures the eight functions with lizard and fails
# when one drifts back over CCN 10. It reads sources only, runs its own red/green fixtures first,
# and skips (77) on a host without lizard, exactly as ControlStemCommands skips without its backend.
if(PYTHON3_EXECUTABLE)
	add_test(NAME complexity-regression-check
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/complexity-regression-check.py
			${CMAKE_SOURCE_DIR})
	set_tests_properties(complexity-regression-check PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
endif()

# The real-time-safety WHOLE-TREE SWEEP (2026-09-16, lane 030/rt-safety, board task #678,
# feature row 52). AGENTS.md's realtime rule - "no allocation, no locking, no unbounded
# growth on audio-thread paths" - was held per feature until now: an allocation-counter
# test proved one path at a time and nothing measured the rule across the tree
# (docs/CONVENTIONS.md row 9 said so: "partially enforced"). tests/rt-safety-sweep.py
# walks every path:symbol pair the tree DECLARES in tests/rt-safety-scope.txt, scans the
# bodies it resolves for allocating, locking and container-growing constructs, and judges
# them against tests/rt-safety-allowlist.txt - a ledger of accepted hits with a reason and
# a COUNT that is a ratchet: it may only fall.
#
# Two tests, because the programme has two claims. RtSafetySweep is the gate over THIS
# tree: it needs no binary, no engine and no socket (it reads sources), so it is
# registered wherever a python3 is - a sweep that only runs on one platform is a claim,
# not a gate. RtSafetySelfTest is the control that makes the sweep believable: it plants
# a deliberate allocation, lock and container growth on fixture audio-thread paths and
# requires the same code the gate runs to fail on each one, name it, pass a clean path,
# and stay silent about a violation outside the declared scope. A sweep that cannot fail
# proves nothing (row 52's own words), and the real tree's copy of that control is
# recorded in docs/RT-SAFETY-SWEEP.md.
if(PYTHON3_EXECUTABLE)
	add_test(NAME RtSafetySweep
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/rt-safety-sweep.py
			--tree ${CMAKE_SOURCE_DIR}
			--scope ${CMAKE_CURRENT_SOURCE_DIR}/rt-safety-scope.txt
			--allowlist ${CMAKE_CURRENT_SOURCE_DIR}/rt-safety-allowlist.txt
			--check)
	set_tests_properties(RtSafetySweep PROPERTIES TIMEOUT 120)
	add_test(NAME RtSafetySelfTest
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/rt_safety_selftest.py)
	set_tests_properties(RtSafetySelfTest PROPERTIES TIMEOUT 300)
endif()

# include/fenv.h (the macOS feenableexcept shim) must not take #include_next under
# cl.exe, which rejects it (C1021, hosted msvc-x64 job, cluster ci-v041-6). The
# check preprocesses the shim with the host GCC/Clang under cl.exe's predefines and
# a fake Windows SDK layout, so it needs a GNU-style driver (not MSVC itself).
if(PYTHON3_EXECUTABLE AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND NOT MSVC)
	add_test(NAME FenvShimMsvcInclude
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/fenv-shim-msvc-check.py
			${CMAKE_CXX_COMPILER}
			${CMAKE_SOURCE_DIR}/include)
	set_tests_properties(FenvShimMsvcInclude PROPERTIES TIMEOUT 60)
endif()

# include/fenv.h's Darwin feenableexcept/fedisableexcept polyfills must not use
# a function-local static fenv_t as scratch: two threads calling the same
# helper raced on it and applied each other's environment (cluster
# new-p12-85). The helpers are inline in the header and Darwin-only, so the
# check compiles the real shim against a fake Darwin <fenv.h> whose fegetenv
# rendezvouses two threads and verifies each kept its own environment.
if(PYTHON3_EXECUTABLE AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND NOT MSVC)
	add_test(NAME FenvShimThreadSafe
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/fenv-shim-threadsafe-check.py
			${CMAKE_CXX_COMPILER}
			${CMAKE_SOURCE_DIR}/include)
	set_tests_properties(FenvShimThreadSafe PROPERTIES TIMEOUT 120)
endif()

# A static thread_local data member of a class with a DLL interface is an MSVC
# error (C2492) and a warning-free build on GCC/Clang, so the hosted msvc-x64
# job is the only one that sees it. The check reads include/ and src/ headers
# and fails on any such member; its fixtures prove the scanner can fail.
if(PYTHON3_EXECUTABLE)
	add_test(NAME ExportedClassTlsCheck
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/exported-class-tls-check.py
			${CMAKE_SOURCE_DIR})
	set_tests_properties(ExportedClassTlsCheck PROPERTIES TIMEOUT 60)
endif()

# The `template` keyword before a member-template name that takes no explicit
# template argument list is ill-formed, and the Clang of the hosted windows-arm64
# job rejects it (cluster ci-165e1914b308f189: atomic_queue.h's
# `Base::template do_pop_any(...)` failed FilePool.cpp and Synth.cpp). GCC accepts
# it, so the check scans every tracked C/C++ source and, on a compiler that
# enforces the rule, also compiles the real atomic_queue header with both affected
# queue templates instantiated. clang++ is passed as an additional compiler when
# found, so the real-header Clang compile runs on GCC hosts too. Its fixtures
# prove the scanner can fail.
if(PYTHON3_EXECUTABLE)
	find_program(ZENE_TEMPLATE_KW_CLANGXX NAMES clang++)
	set(ZENE_TEMPLATE_KW_COMPILER_ARGS --compiler ${CMAKE_CXX_COMPILER})
	if(ZENE_TEMPLATE_KW_CLANGXX AND NOT ZENE_TEMPLATE_KW_CLANGXX STREQUAL CMAKE_CXX_COMPILER)
		list(APPEND ZENE_TEMPLATE_KW_COMPILER_ARGS --compiler ${ZENE_TEMPLATE_KW_CLANGXX})
	endif()
	add_test(NAME ClangTemplateKeywordCheck
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/clang-template-keyword-check.py
			--root ${CMAKE_SOURCE_DIR}
			${ZENE_TEMPLATE_KW_COMPILER_ARGS})
	set_tests_properties(ClangTemplateKeywordCheck PROPERTIES TIMEOUT 120)
endif()

# A bare `Type(qualified::name())` statement is ill-formed on the Clang lanes: [dcl.ambig.res]
# reads it as a declaration of a function with that qualified name, and Clang rejects the
# translation unit, while GCC parses it as an expression (cluster ci-fd7a243c2685c9ce: the
# hosted macos-x86_64 build at 3436a808b6 failed on
# LinkAudioCodecTest.cpp:90 `AudioRing(std::numeric_limits<std::size_t>::max())`). The check
# scans every first-party test source for the shape, which is red on GCC hosts too, and on a
# host whose C++ compiler enforces the rule it also parses the real LinkAudioCodecTest
# translation unit with that unit's own build command. The Windows lanes keep the scan only:
# there clang++ may be a cross driver whose sysroot is not the lane's, and the scan already
# covers the defect. The script's fixtures prove both halves can fail.
if(PYTHON3_EXECUTABLE)
	find_program(ZENE_VEXING_PARSE_CLANGXX NAMES clang++)
	set(ZENE_VEXING_PARSE_COMPILER_ARGS --compiler ${CMAKE_CXX_COMPILER})
	if(NOT WIN32 AND ZENE_VEXING_PARSE_CLANGXX AND NOT ZENE_VEXING_PARSE_CLANGXX STREQUAL CMAKE_CXX_COMPILER)
		list(APPEND ZENE_VEXING_PARSE_COMPILER_ARGS --compiler ${ZENE_VEXING_PARSE_CLANGXX})
	endif()
	add_test(NAME LinkAudioCodecClangParseCheck
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/ci-fd7a243c-link-audio-codec-clang-parse-check.py
			--root ${CMAKE_SOURCE_DIR}
			--build ${CMAKE_BINARY_DIR}
			${ZENE_VEXING_PARSE_COMPILER_ARGS})
	set_tests_properties(LinkAudioCodecClangParseCheck PROPERTIES TIMEOUT 180)
endif()

# The VST2 test instrument must keep Darwin's C99 <stdio.h> declarations visible
# (cluster ci-12f4249981b085d6: macos-arm64 saw snprintf undeclared because the
# fixture's _POSIX_C_SOURCE hid it). The check compiles the real fixture with the
# host C compiler, plus a fake Darwin <stdio.h> that applies the same rule; it
# needs a GNU-style driver, not MSVC, and no Windows SDK.
if(PYTHON3_EXECUTABLE AND NOT WIN32 AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
	add_test(NAME Vst2FixtureDarwinHeaders
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/vst2-fixture-darwin-headers-check.py
			${CMAKE_C_COMPILER}
			${CMAKE_CURRENT_SOURCE_DIR}/data/vst2-test-instrument/vst2-test-instrument.c)
	set_tests_properties(Vst2FixtureDarwinHeaders PROPERTIES TIMEOUT 60)
endif()

# Q050-224.1: the crash reporter's handlers are installed with SA_ONSTACK, but
# sigaltstack() is per-thread. Four engine workers start their own threads and
# three of them have no callback a test can inject into, so this source gate is
# their coverage proof: the registration must be the first statement of each
# thread-launch lambda, before workerFunc()/run()/workerLoop()/laneMain() is
# called. Negative probes prove the predicate rejects a missing registration, a
# registration after the work, and one placed on the caller's thread instead.
if(PYTHON3_EXECUTABLE)
	add_test(NAME WorkerAltStackRegistration
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/worker-altstack-registration-check.py
			--root ${CMAKE_SOURCE_DIR})
	set_tests_properties(WorkerAltStackRegistration PROPERTIES TIMEOUT 60)
endif()

# cluster new-p10-457: the Windows IOCP io_context passes its `operation*`
# to post_immediate_completion(win_iocp_operation*) - valid on this branch
# because operation.hpp typedefs operation to win_iocp_operation under IOCP,
# but fragile: the header used the spelling without including that header
# itself, so the conversion depended on a transitive include and no hosted
# Linux lane compiles IOCP. The gate pins the self-contained include in both
# vendored copies; probes prove it rejects the transitive-only spellings.
if(PYTHON3_EXECUTABLE)
	add_test(NAME WinIocpOperationTypeCheck
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/win-iocp-operation-type-check.py
			--root ${CMAKE_SOURCE_DIR})
	set_tests_properties(WinIocpOperationTypeCheck PROPERTIES TIMEOUT 60)
endif()

# The crash reporter's ARM/DISARM proof redeclares sigaction() to inject a failed
# installation, and both crash reporter tests call sigemptyset(). glibc declares
# sigaction() noexcept through __THROW and sigemptyset() a function; Apple's libc
# does neither, so macos-arm64 failed this test's own compilation at that
# redeclaration and at "::sigemptyset" (cluster ci-1e541b5d1279ed2d, job
# 132369662860). The check compiles the two REAL translation units with their
# recorded flags under a model of those Apple properties, with fixtures proving the
# old spelling is rejected and the new one accepted. macOS runs it natively; every
# other host runs the same model, so the regression is not macOS-only. A Clang-family
# compiler is required because GCC accepts the exception-specification mismatch.
if(PYTHON3_EXECUTABLE AND NOT WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
	if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		set(ZENE_APPLE_SIGNAL_CXX ${CMAKE_CXX_COMPILER})
	else()
		find_program(ZENE_APPLE_SIGNAL_CLANG NAMES clang++)
		set(ZENE_APPLE_SIGNAL_CXX ${ZENE_APPLE_SIGNAL_CLANG})
	endif()
	if(ZENE_APPLE_SIGNAL_CXX)
		add_test(NAME CrashReporterAppleSignalCheck
			COMMAND ${PYTHON3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/crash-reporter-apple-signal-check.py
				--build-dir ${CMAKE_BINARY_DIR}
				--root ${CMAKE_SOURCE_DIR}
				--cxx ${ZENE_APPLE_SIGNAL_CXX})
		set_tests_properties(CrashReporterAppleSignalCheck PROPERTIES TIMEOUT 120)
	else()
		# Never silent: the check needs a Clang-family driver for the exception-specification
		# half (GCC only warns about the mismatch), so say why it is not registered here.
		message(STATUS "CrashReporterAppleSignalCheck not registered: no clang++ found for "
			"the Apple sigaction() exception-specification probe")
	endif()
endif()

# Multicore Slice 0+1 (SPEC-MULTICORE-SCHEDULING-DRAFT §6): the published
# schedule (required/pending/class + ready list) versus the plan-order
# execution, both walks against the committed reference render, plus the two
# runtime halves Slice 0 promises - AllocationProbe armed ON a worker thread
# and the queue-full refusal counted. Engine + mixer, same harness shape as
# RoutingGraphLiveTest, so it needs the offscreen platform like every
# engine-launching test here.
target_compile_definitions(RoutingGraphScheduleTest PRIVATE
	ROUTING_GRAPH_LIVE_REFERENCE_FILE="${CMAKE_CURRENT_SOURCE_DIR}/reference/routing-graph-live-render.raw"
)
set_tests_properties(RoutingGraphScheduleTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
	TIMEOUT 300)

if(PYTHON3_EXECUTABLE AND CONTROL_SUITE_AVAILABLE AND ZENE_UPDATE_CHECK_ENABLED)
	# Q050-501: the update-check commands over the real socket, against a loopback feed.
	add_test(NAME ControlUpdateCheck
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/control-update-check.py $<TARGET_FILE:zene>)
	set_tests_properties(ControlUpdateCheck PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)
endif()
if(PYTHON3_EXECUTABLE AND CONTROL_SUITE_AVAILABLE)
	add_test(NAME ControlSocketIntegration
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-socket-integration.py
			$<TARGET_FILE:zene>
			${CMAKE_CURRENT_SOURCE_DIR}/data/agent-control-fixture.mmp
	)
	set_tests_properties(ControlSocketIntegration PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
	)
	# Session View milestone M1 (SPEC-zene-studio A1/A2, NEXT-0.3.0-AGENT-PROMPT
	# 3.2): a saved project launches 4 clips across 2 scenes in sync at the next
	# bar, driven END TO END through --control-socket. The session.* group is
	# native engine code (ARCH-4 S10 removed WANT_SESSION_VIEW), so the test
	# registers unconditionally. It takes no fixture: it builds the session
	# through the socket, saves it, and reopens it, which is the point of the
	# milestone.
		add_test(NAME ControlSessionLaunch
			COMMAND ${PYTHON3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/control-session-m1.py
				$<TARGET_FILE:zene>)
		set_tests_properties(ControlSessionLaunch PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
			TIMEOUT 300
		)
		# The five session.* ids the M1 milestone above does not drive:
		# launch_slot, stop_slot, stop_all, clear_slot and clear. The coverage
		# audit (docs/COVERAGE-MATRIX-2026-09-13.md section 3.3) measured them as
		# referenced nowhere outside src/ and include/ - the group's only proof
		# named those five as its gap. The group is native engine code (ARCH-4
		# S10 removed WANT_SESSION_VIEW), so this registers unconditionally.
		add_test(NAME ControlSessionLifecycleTranscript
			COMMAND ${PYTHON3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/control-session-lifecycle-transcript.py
				$<TARGET_FILE:zene>)
		set_tests_properties(ControlSessionLifecycleTranscript PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
			TIMEOUT 300
			SKIP_RETURN_CODE 77
		)
		# Q050-489: a MIDI and an audio cell edited, undone and recorded to the arrangement while they play, read
		# back, heard on the live master and the landed clips rendered (needs the tripleoscillator module).
		add_test(NAME ControlSessionTransitions
			COMMAND ${PYTHON3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/control-session-transitions.py
				$<TARGET_FILE:zene>)
		set_tests_properties(ControlSessionTransitions PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
			TIMEOUT 300
		)
		# The GROUP's audit proof: one row per id for all ELEVEN session.* ids
		# (docs/reports/SESSION-API-PROOF-2026-09-15.md). The two tests above
		# drive the ids their FEATURE needs and between them touch all eleven;
		# this one drives every id for the id's own sake, because the question
		# "is this id a registered command that works, or a stub that only
		# refuses?" is not answered by two feature tests whose coverage of the
		# group is incidental. Each row carries the live reply, the read-back
		# that shows the claimed effect, and the A16 class read OUT OF THE
		# RUNNING INSTANCE (control.transactions), so the table's registered
		# reference is a measurement and not a grep. The group is native engine
		# code (ARCH-4 S10 removed WANT_SESSION_VIEW), so this registers with
		# its siblings unconditionally.
		add_test(NAME ControlSessionApiProof
			COMMAND ${PYTHON3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/control-session-api-proof.py
				$<TARGET_FILE:zene>)
		set_tests_properties(ControlSessionApiProof PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
			TIMEOUT 300
			SKIP_RETURN_CODE 77
		)
		# Q050-273.1 stage 1: an audio launcher cell saved into the shared library with browser.save_clip
		# {track, scene} - its own frames, tagged - read back through browser.query / browser.tags, undone
		# and redone as ONE true-inverse step, then the project saved and reopened and the entry put in
		# another audio cell with the same frames. The refusal/exhaustion matrix (missing, empty, damaged,
		# unsupported, over-decoded-limit, MIDI, empty cell) and the deterministic allocation and write-fault
		# seams each run in their own instance. No window: the agent drives the same command the grid's
		# Save to Library... menu entry runs (SessionLibrarySaveTest drives that half).
		add_test(NAME ControlSessionLibrarySave
			COMMAND ${PYTHON3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/control-session-library-save.py
				$<TARGET_FILE:zene>)
		set_tests_properties(ControlSessionLibrarySave PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
			TIMEOUT 600
		)
	# The export.* group (render settings): dither and the SRC converter. It had
	# NO registered proof at all before the 2026-09-13 coverage audit - the only
	# artefact that exercised it, tests/control-export-settings.py, was not in
	# this file, which is the one group the audit listed as satisfying neither
	# half of the 0.3.0 scope contract's criterion 3. The transcript itself is
	# unchanged in what it asserts (defaults, the set, the transaction record,
	# the undo, the typed refusal); it now starts its instance through the same
	# headless recipe the other transcripts use and in a private run directory,
	# so it can run beside a sibling lane's copy of itself.
	add_test(NAME ControlExportSettings
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-export-settings.py
			$<TARGET_FILE:zene>
			${CMAKE_CURRENT_SOURCE_DIR}/data/agent-control-fixture.mmp
	)
	set_tests_properties(ControlExportSettings PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	add_test(NAME ControlExportSettingsCleanup
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/control-export-settings-cleanup.py
			${CMAKE_CURRENT_SOURCE_DIR}/control-export-settings.py)
	set_tests_properties(ControlExportSettingsCleanup PROPERTIES TIMEOUT 60)
	# freeze / bounce-in-place (the engine-level Bar 2 gap): a track's output is
	# rendered to a WAV and the track made to play it, driven END TO END through
	# --control-socket. It is registered unconditionally - the bounce.*/freeze.*
	# groups carry no compile-time switch, because the render is the product's
	# own CLI render path and the take is a plain value on Track - and it takes
	# no fixture: it builds an AUDIBLE session through the socket (an instrument
	# track, two clips, notes), which is what lets it prove the take actually
	# plays. It reports ctest *Skipped* (exit 77) when the build offers no
	# loadable instrument, because an inaudible fixture could not make that
	# proof and a test that cannot prove its claim must not report Passed.
	add_test(NAME ControlFreezeCommandsTranscript
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-freeze-commands-transcript.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlFreezeCommandsTranscript PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 900
	)
	# Q050-327: freeze.tracks over the socket - two real child renders behind one task, one undo step, a
	# cancel through task.cancel, refusals. 77 (Skipped) when this build has no loadable instrument.
	add_test(NAME ControlFreezeTracksTranscript
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-freeze-tracks-transcript.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlFreezeTracksTranscript PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 900
		SKIP_RETURN_CODE 77
	)
	# Q050-124: freeze.bus / freeze.unfreeze_bus over the socket - the real child render capturing the bus, the take
	# matching the live reference with the source deleted, save/open, one-step undo, refusals. 77 (Skipped) when
	# this build has no loadable instrument to make the fixture audible.
	add_test(NAME ControlBusFreezeTranscript
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-bus-freeze-transcript.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlBusFreezeTranscript PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 900
		SKIP_RETURN_CODE 77
	)
	# transport.punch_* (0.3.0, punch in/out): set the region, assert the GATE
	# flips with the transport position on both sides of both boundaries, and
	# assert the region survives project.save / project.open - read out of the
	# saved file, not trusted from the reply. No fixture: the region and its
	# predicate need no audio device, which is exactly the part this release
	# ships (the audio-side gate is deferred and named in KNOWN-LIMITATIONS).
	add_test(NAME ControlPunchTranscript
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-punch-transcript.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlPunchTranscript PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
	)
	# Folder tracks (0.3.0, owner items 3+20+21): a folder is a real container
	# that holds other tracks, with an organisational mode and a routing mode
	# plus pinning and named visibility sets. It builds an AUDIBLE fixture
	# through the socket (two instrument tracks, each with a clip and notes),
	# saves the session, moves the in-memory model elsewhere, reopens the file,
	# and then MEASURES the sum: with the mode on, the FOLDER's own fader at 0
	# silences the children's render and at unity it sounds again, while in group
	# mode the folder owns no channel at all - so the silence can only have come
	# from the routing. It reports ctest *Skipped* (exit 77) when the build
	# offers no loadable instrument, because the audibility half could not run
	# and a test that cannot prove its claim must not report Passed.
	add_test(NAME ControlTrackFolderTranscript
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-track-folder.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlTrackFolderTranscript PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 900
		SKIP_RETURN_CODE 77
	)
	# The 0.5.0 shell (docs/UI-SHELL.md) driven over the socket: window.get_state / set_view /
	# toggle / screenshot - views, the region rule, the unhideable centre, reveal-by-view-switch,
	# the 0.4.0 editor names, a floating window, and three distinct rendered views.
	add_test(NAME ControlShell
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-shell.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlShell PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# cluster gui-1129: the safe-start notice at the REAL startup - main()'s offer is put on screen
	# (offer.shown, captured as the ACTIVE window by window.screenshot), it never blocks the
	# instance, the third-party skip holds for the project load that follows, and a launch with
	# no crash marker shows nothing. It starts the real binary with a crash marker, a
	# third-party module and the project that references it.
	add_test(NAME ControlSafeStartPrompt
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-safe-start-prompt.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlSafeStartPrompt PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
	)
	# The note editor over the socket: window.note_editor_set opens a clip and sets the view,
	# note.edit's batch and its single undo, its whole-batch refusal, the lanes' commands, and
	# the Edit view rendered with the editor in the centre (docs/NOTE-EDITOR.md).
	add_test(NAME ControlNoteEditor
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-note-editor.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlNoteEditor PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# Q050-294.1: a MIDI clip's melodic step state over the socket - note.step_get_state, note.step_set
	# (scale-aware pitch, velocity, chance, ratchet; one control.undo restores the exact note list).
	add_test(NAME ControlNoteStep
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-note-step.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlNoteStep PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# Q050-294.2: the melodic step grid over the socket - window.step_grid opens a clip and answers the grid's
	# cells, which agree with roll.get_state and note.step_get_state; one control.undo restores the pattern.
	add_test(NAME ControlStepGrid
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-step-grid.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlStepGrid PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# Q050-294.3: seeded step fills over the socket - note.step_fill (shape and random, in the active scale)
	# repeats from its seed, its notes show in roll.get_state, note.step_get_state and window.step_grid, and
	# one control.undo restores the pattern; refusals are typed and change nothing.
	add_test(NAME ControlFill
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-fill.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlFill PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# The 0.5.0 engine wiring (L01, research/daw-ui-specs/synthesis/engine-audit.md): devices at a
	# slot and on rack chains, chain presets on rack chains, track.set_mixer_channel, the header's
	# transport.record, and the Lua scripting spine (zene.command) - each proven over the socket.
	add_test(NAME ControlEngineWiring
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-engine-wiring.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlEngineWiring PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# Q050-159: the manual's Patterns, clips and cells section and its first-beat tour step,
	# then the example's sample track traced to its mixer channel over the socket with the
	# command names the section gives (track.overview, mixer.get_state, track.set_mixer_channel).
	add_test(NAME ControlWorkflowModels
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-workflow-models.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlWorkflowModels PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# Q050-235: the touch workspace choice is a user preference - selected through window.appearance,
	# one undo restores it, and a restarted instance over the same config reads the choice back.
	add_test(NAME ControlTouchWorkspace
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-touch-workspace.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlTouchWorkspace PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# gui-1129: accessible mode keeps the main window on a 1600 px screen with the note editor open.
	add_test(NAME ControlAccessibleShell
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-accessible-shell.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlAccessibleShell PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# gui-1201: the Browser Search view's wrapped rows keep their height (the view in accessible mode, rendered).
	add_test(NAME ControlBrowserSearchRows
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-browser-search-rows.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlBrowserSearchRows PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# Q050-217.2: a MIDI binding that targets a SAVED WORKFLOW, driven over the socket - the target
	# stored and read back with whether it resolves, the library in use (shared vs project) followed,
	# and the binding surviving a real restart of the binary.
	add_test(NAME ControlWorkflowBindings
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-workflow-bindings.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlWorkflowBindings PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# The 0.5.0 L13 customisation surface: shortcuts, layouts, floating panels, the header,
	# macros, arranger zoom/fit/tool and the pattern list - over the socket, on a throwaway config.
	add_test(NAME ControlCustomisation
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-customisation.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlCustomisation PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# Q050-255 and Q050-219 over the socket: a folder's summary clips resized, split, selected and edited
	# together, a section moved with its material in both modes, each read back and undone in one step.
	add_test(NAME ControlArrangementGroupEdits
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-arrangement-group-edits.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlArrangementGroupEdits PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# The 0.5.0 L05 audio edits over the socket: range fades, automatic fades and transient marks,
	# splits at beats, a fade shape, transients, and slicing to a SlicerT track.
	add_test(NAME ControlAudioEditing
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-audio-editing.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlAudioEditing PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# Q050-125 over the socket: clip gain, envelope, polarity, one undo each, read-back, save/reopen
	# and an old writer's clip loading non-inverted.
	add_test(NAME ControlClipPolarity
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-clip-polarity.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlClipPolarity PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# Q050-231.1 over the socket: mixer.masking_report names the pair, range and lower-priority target,
	# repeats byte-identically, follows the priorities and changes no strip EQ and no undo depth.
	add_test(NAME ControlMaskingReport
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-masking-report.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlMaskingReport PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# Q050-486 over the socket: a project's drawn Watsyn wave and Wave Shaper curve reopen with identical
	# values and an equal render (golden_audio_lib floor contract, with a negative control); a truncated
	# wave and a NaN curve are reported in project.open's errors, keep the defaults and still render.
	add_test(NAME ControlGraphWaveformLoad
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-graph-waveform-load.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlGraphWaveformLoad PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
		SKIP_RETURN_CODE 77
	)
	# Q050-066 stage 1 over the socket: an old-style drum rack saves, reopens, reads back and renders the
	# same; pads made and edited through track.drum_rack_pad_add / _pad_set read back as answered, each
	# edit one undo step, and the edited rack survives a save and reopen field for field and in sound.
	add_test(NAME ControlDrumRackPads
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-drum-rack-pads.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlDrumRackPads PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
	)
	# Q050-066 stage 2 over the socket: an amplifier at 0 % on one pad's channel silences that pad and no other
	# (the rack renders as the other pad alone), reads back on that pad's chain only, undoes and redoes one step
	# at a time, and survives a save and reopen in state and in sound.
	add_test(NAME ControlDrumRackChains
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-drum-rack-chains.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlDrumRackChains PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
	)
	# The 0.5.0 L09 routing surface over the socket: the listen bus, sends from many channels, send pan,
	# nested and linked VCA groups, the mixer view's sends-on-faders mode.
	add_test(NAME ControlMixingRouting
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-mixing-routing.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlMixingRouting PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# ControlMixingStripFeatures: Q050-088/108/339/340 over the socket (it loads the build's console module).
	add_test(NAME ControlMixingStripFeatures
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-mixing-strip-features.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlMixingStripFeatures PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# The Inspector and the Device panel over the socket: window.select selects a track, a clip or
	# a mixer channel; the reply is what the two panels draw - the track's devices in chain order,
	# a channel's inserts with the modulator beside the one it drives - and the panel follows a
	# device removed and restored over the socket (docs/UI-SHELL.md §8).
	# Q050-055.2: the keyboard's plug-in actions over the socket, across a real restart.
	add_test(NAME ControlPluginShortcuts
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-plugin-shortcuts.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlPluginShortcuts PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	add_test(NAME ControlDevices
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-devices.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlDevices PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# gui-1129 B17: a project.new nobody has edited must not read as modified (the File > New /
	# Open "modified since last saving" prompt keys on Song::isModified), driven on the real
	# windowed binary because the dirtying signal comes from a GUI widget.
	add_test(NAME ControlNewProjectClean
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-new-project-clean.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlNewProjectClean PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# gui-1203 B17: a bounced audio clip is left out of a DAWproject export; the reply counts it
	# (the number File > Export DAWproject turns into its notice), driven on the real windowed binary.
	add_test(NAME ControlDawProjectExportLoss
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-dawproject-export-loss.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlDawProjectExportLoss PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# Structural undo (0.3.0, feature row 75 / task #664): track add / remove /
	# move and effect add / remove are journalled, and ONE control.undo restores
	# them - INCLUDING a deleted track WITH ITS CLIPS. It is driven END TO END
	# through --control-socket, and every assertion about the restored music is
	# made against the CLIPS' CONTENT read back after the undo (position, length
	# and every note's key/position/length/velocity), because "a track with that
	# name exists again" is satisfied by exactly the lossy undo the row is about:
	# ~Track destroys the clips before TrackContainer::removeTrack is reached, so
	# a checkpoint taken at the container would restore an EMPTY track. It also
	# MEASURES the row-51 interaction (clip-<n> is an index-derived ordinal, so a
	# delete shifts every later clip's id and the undo shifts them back), and the
	# byte accounting that an action step got wrong for a structural payload
	# (deleting a track must GROW control.undo_depth's retained_bytes; a step that
	# counted 0 would print no growth). The effect half reports Skipped (exit 77)
	# when the build offers no loadable effect, never Passed.
	add_test(NAME ControlUndoStructuralTranscript
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-undo-structural.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlUndoStructuralTranscript PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 900
		SKIP_RETURN_CODE 77
	)
	# VCA / mix-and-edit groups (0.3.0, OWNER-31 item 11): the phase-locked
	# multitrack edit group, driven END TO END through --control-socket. It
	# asserts the fourteen registered ids and their schemas, that a group can be
	# CREATED from the socket (before this lane the only way was to edit the
	# project file), that the fader scales its members without writing any
	# member's own fader or being undoable in more than one step, and - the
	# feature itself - that ONE `vca.edit_move` moves the anchor clip and every
	# other member's overlapping clip by the same delta and that ONE
	# `control.undo` returns all of them. It also proves the edit set through a
	# REAL save/open round trip (the in-memory model is moved elsewhere first,
	# so what comes back can only have come from the file) and drives the junk /
	# refusal surface the agent-surface sweep depends on. It takes no fixture
	# and no compile-time switch, so it has no skip path and reports Passed only
	# when every check held.
	add_test(NAME ControlVcaCommands
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-vca-commands.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlVcaCommands PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 900
	)
	# clock.* (0.3.0, MIDI clock): the DAW as a clock master and as a clock slave,
	# driven END TO END through --control-socket. It asserts the master's OWN
	# emission over a real transport - the message set START/pulses/Song Position
	# Pointer/STOP, read back in order, with the counters and a bounded monitor -
	# and the slave's contract against the one direction a socket test can create:
	# enabled with NO clock arriving, it must report itself unlocked, write no
	# tempo and not move the transport (asserted again after several audio periods
	# and three of the follower's polls, so "nothing" is measured, not raced).
	# The rate arithmetic - a pulse stream at a known rate producing that tempo,
	# following a tempo CHANGE, a lock that drops when the stream stops - cannot
	# be driven from a socket (an incoming clock cannot be injected into a running
	# instance), so it is proved by the registered MidiClockTest QTest above, and
	# the bound that remains is stated in docs/KNOWN-LIMITATIONS.md: the counters
	# this test reads are what the engine HANDED to its MIDI client, not bytes an
	# external synth received. It takes no fixture and no compile-time switch.
	add_test(NAME ControlClockCommands
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-clock-commands.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlClockCommands PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
	)
	# pdc.* (0.3.0, plugin delay compensation - feature row 27 of
	# docs/FEATURE-LIST-0.3.0.md): the mixer's own published PDC graph read off
	# the wire - the total latency, every channel's alignment point and chain
	# latency, the compensation at every send, and whether sidechain routing
	# exists - and that the numbers follow the topology the routing verbs build.
	# NO fixture and no compile-time switch: the mixer publishes its graph in
	# every configuration. The bound it states is in its docstring and in
	# docs/KNOWN-LIMITATIONS.md: a NONZERO graph needs a device that reports
	# latency, and this release's built-ins report 0, so the arithmetic is proven
	# by the registered PdcMixerTest and the SURFACE by this transcript.
	add_test(NAME ControlPdcCommands
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-pdc-commands.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlPdcCommands PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
	)
	# Q050-174 (MX-159): transport.low_latency on a record-armed LATENT instrument, over the socket of
	# the real binary - the in-tree CLAP fixture (made latent by CLAP_TEST_INSTRUMENT_LATENCY, which the
	# script sets) found by the binary's own scan of the fixture's directory. Needs the
	# clap-test-instrument and clapinstrument targets built; the audio proof is InstrumentLowLatencyMonitorTest.
	if(TARGET clap-test-instrument AND TARGET clapinstrument)
		add_test(NAME ControlLowLatencyCommands
			COMMAND ${PYTHON3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/control-low-latency-commands.py
				$<TARGET_FILE:zene>
				$<TARGET_FILE_DIR:clap-test-instrument>)
		set_tests_properties(ControlLowLatencyCommands PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
			TIMEOUT 600
		)
	endif()
	# routing.* and the mixer group's routing verbs (0.3.0, feature rows 27-28):
	# routing.get_state on a MEASURED graph - load effects and read the node set,
	# the connections, the cached topological order and the output node back off
	# the wire - plus mixer.route_to / mixer.send_to / mixer.sidechain_to /
	# mixer.route_remove, which docs/specs/AGENT-TOOLING.md:186 names and the
	# 0.3.0 tip did not register. It asserts the engine's own pre-fader rule for a
	# send into a bus, that the feedback rule is the refusal, and that each verb
	# records a true_inverse transaction. No fixture and no compile-time switch.
	add_test(NAME ControlRoutingCommands
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-routing-commands.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlRoutingCommands PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
	)
	# feedback.* (board card #709, cycle-permitted signal-graph submode): the
	# loop refused in default mode, accepted only after feedback.enable (which
	# says PDC is suspended and carries REAPER's warning), the suspension read
	# back at the point of use, disable restoring normal PDC, and the negative
	# control - the default-mode project's pdc.report, mixer.get_state and
	# saved bytes equal to the baseline captured on the PRE-CHANGE build,
	# equal again after disable. The immediate neighbour above is the routing
	# proof this submode generalizes (its check_feedback_refusal is the same
	# refusal this test re-asserts as the control).
	add_test(NAME ControlFeedbackCommands
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-feedback-commands.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlFeedbackCommands PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
	)
	# bus.* (0.3.0, parallel buses - feature row 29 of
	# docs/FEATURE-LIST-0.3.0.md): the bus topology driven end to end, with both
	# A16 answers measured - bus.create is ONE undoable step and bus.remove is
	# REFUSED, typed as 'irreversible', because nothing recreates a channel with
	# state. No fixture and no compile-time switch.
	add_test(NAME ControlBusCommands
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-bus-commands.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlBusCommands PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
	)
	# port.* (0.3.0, audio ports / pin matrix - feature row 29): the pin matrix
	# the PinConnector view edits, reached through the socket, with the write and
	# its recorded inverse. ALWAYS proves the typed answers a device without an
	# audio-ports model gives and every malformed request's refusal; the pin WRITE
	# needs a device that HAS a model (an AudioPlugin-derived one - the CLAP and
	# VST3 hosts, the analysers) and this build may ship none. It reports ctest
	# *Skipped* (exit 77) in that case, never *Passed*: the
	# ControlFreezeCommandsTranscript precedent - a test that cannot make its
	# measurement must not report that it did.
	add_test(NAME ControlPortsCommands
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-ports-commands.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlPortsCommands PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
		SKIP_RETURN_CODE 77
	)
	# Q050-155.2: 64 channel pins (port.set_pins) and a mixer route on discrete-64 buses, read back over the
	# socket, each edit one control.undo step. Loads the build's amplifier module.
	add_test(NAME ControlWidePinRouting
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-wide-pin-routing.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlWidePinRouting PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
		SKIP_RETURN_CODE 77
	)
	# plugin.scan_cache_* / plugin.rescan (0.3.0, feature row 46 "Plugin scan
	# cache and quarantine"): the cache and the quarantine list driven over
	# --control-socket, with the cache FILE read off disk as well as off the
	# wire (the audit's row names hand-editing that file as the only route
	# before this group). It asserts the recorded inverse restores a
	# quarantined entry WITH its reason, measures the negative control (a
	# path-only re-add loses it), and - when the build has plugin modules, which
	# it points LMMS_PLUGIN_DIR at - that a quarantined plugin really leaves
	# plugin.list and comes back. No compile-time switch; the module-dependent
	# checks are reported as SKIPPED inside the transcript when this build has
	# no plugin files, never as passed.
	add_test(NAME ControlPluginScanCommands
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-plugin-scan-commands.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlPluginScanCommands PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
	)
	# Q050-010: every long job over the real socket, under one id, through app.tasks, with pings between.
	add_test(NAME ControlBackgroundTasks
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-background-tasks.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlBackgroundTasks PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# plugin.scan_start / scan_status / scan_cancel + plugin.list's vendor
	# (Q050-090 "Plug-in manager vendor and background scan"): the background
	# rescan driven over --control-socket - a paced run is followed (progress,
	# per-file outcomes, the cached catalogue still served), cancelled (the
	# previous catalogue kept, the cache still answered) and re-run to done,
	# with the task.list rows and the scan_start irreversible transaction to
	# prove it; every plugin.list entry's vendor is asserted with the
	# built-in amplifier naming "Zene Studio". No compile-time switch; a
	# paced start/cancel needs no plugin files, so nothing is SKIPPED.
	add_test(NAME ControlPluginScanBackground
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-plugin-scan-background.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlPluginScanBackground PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
	)
	# crash.* (0.3.0, feature row 54 "Crash reporter"): the reporter's state and
	# its two real operations over --control-socket, with the `offered` sentinel
	# and the report file checked ON DISK, both writers' typed `irreversible`
	# undo refusal, and crash.upload_report's by-name refusal (this build has no
	# upload). The report is PLANTED at the path the module names, because a real
	# crash kills the process that would have to ask about it; the transcript
	# says so. No compile-time switch.
	add_test(NAME ControlCrashReporter
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-crash-reporter.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlCrashReporter PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
	)
	# Q050-224.3: a REAL crash (SIGSEGV sent to the running application) leaves a report with
	# raw frames and module rows and no names; a second real instance on the same working
	# directory attributes each frame to its module before the report is offered.
	add_test(NAME ControlCrashReportResolution
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-crash-report-resolution.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlCrashReportResolution PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
	)
	# record.* (0.3.0, recording crash recovery): journal a capture, kill the
	# instance with SIGKILL (a REAL abnormal exit), then start a SECOND instance
	# against the same working directory and assert the NEXT START finds the
	# capture, reports a recoverable count that cannot exceed the file, and states
	# the bound this run measures. The crash is the exit code -9 this test
	# asserts, not a simulation of one.
	add_test(NAME ControlRecordingRecovery
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-recording-recovery.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlRecordingRecovery PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
	)
	# record.* recording ENGINE surface (0.3.0, feature rows 64/14/16): the
	# arbitrary input count proved ACROSS A RESTART through --control-socket - the
	# real binary writes the new count, the second instance reports it and accepts
	# a route armed for an input channel the first instance had to refuse - plus
	# the arm verbs over the multi-track recorder, track.set_arm's real capture
	# with control.undo taking it back, the retrospective AUDIO window, and the
	# typed refusals of every one of them. No sound card is needed: what the DEVICE
	# did is asserted for internal consistency (capture_capable / capture_open /
	# capture_reason), never for a particular value, because this box's answer is
	# not a property of the feature.
	add_test(NAME ControlRecordInputs
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-record-inputs.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlRecordInputs PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
	)
	# Q050-074.1: mixer.cpu_load / track.overview report each instrument track's synthesis load by id, apart
	# from the shared channel's, and the engine's late periods, headless on the Dummy device.
	add_test(NAME ControlCpuDiagnostics
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-cpu-diagnostics.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlCpuDiagnostics PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# Q050-074.2: mixer.cpu_load's audio_device on JACK - the real binary against a private
	# `jackd -d dummy` (48 kHz, 256 frames): negotiated rate and period, latencies with their basis,
	# an unavailable buffer, xruns apart from late periods. Exit 77 = skipped (no jackd here).
	add_test(NAME ControlDeviceDiagnostics
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-device-diagnostics.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlDeviceDiagnostics PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		SKIP_RETURN_CODE 77
		TIMEOUT 300
		RUN_SERIAL TRUE
	)
	# JACK into the capture path (relief plan R2.3, owner decision 16): the real binary on the
	# JACK backend against a private `jackd -d dummy`; the capture must report open, its frame
	# count must rise and an armed route must receive frames. Exit 77 = skipped (no jackd here),
	# which ctest reports as NOT RUN rather than passed.
	add_test(NAME ControlJackCapture
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-jack-capture.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlJackCapture PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		SKIP_RETURN_CODE 77
		TIMEOUT 300
		RUN_SERIAL TRUE
	)
	# R6.3 (gate 1's checked-command ratchet): the success paths only a RUNNING instance reaches - a landed
	# Arrangement Record performance (the audio thread records it) and
	# project.audible_diff (it renders through the running binary as children).
	add_test(NAME ControlSuccessPaths
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-success-paths.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlSuccessPaths PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
	)
	# Q050-021: the stopped-seek regression runs alone so unrelated import, export and render
	# plug-ins are not prerequisites for its control-socket check.
	add_test(NAME ControlStoppedSeek
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-success-paths.py
			$<TARGET_FILE:zene> --stopped-seek-only
	)
	set_tests_properties(ControlStoppedSeek PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# midi.retro_capture_* (0.3.0, retrospective MIDI capture - owner's-31 item
	# 14): PLAY real MIDI into the running engine from the host's ALSA sequencer
	# (`aplaymidi` is an external client, exactly like a keyboard) and recover it
	# through --control-socket. It asserts the same file played DISARMED leaves
	# the window empty, the armed window's notes come back through roll.get_state
	# with the positions/lengths/keys/velocities they were played with, one
	# control.undo removes the clip, and more events than the window holds is the
	# DOCUMENTED drop-oldest behaviour rather than a crash. It reports ctest
	# *Skipped* (exit 77) - never *Passed* - on a host with no ALSA-sequencer
	# tooling or an engine that came up on the dummy MIDI client, because a test
	# that cannot make its measurement must not report that it did.
	# Q050-054.1: MIDI recorded into an armed instrument track by transport.record, alongside an audio
	# clip - a known phrase played by the host's ALSA sequencer into the track's own port, the take and its
	# notes read back, one undo/redo step, loop passes as take lanes. Skipped (77), never Passed, where the
	# host cannot supply real MIDI input - the ControlRetroCapture precedent below.
	add_test(NAME ControlMidiTakeRecord
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-midi-take-record.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlMidiTakeRecord PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
		SKIP_RETURN_CODE 77
	)
	# The transcript's timing check's own red/green control: 5-tick gap and length errors are rejected
	# under its 4-tick contract (no binary, no MIDI host needed).
	add_test(NAME ControlMidiTakeRecordSelfTest
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-midi-take-record.py --self-test)
	set_tests_properties(ControlMidiTakeRecordSelfTest PROPERTIES TIMEOUT 60)
	add_test(NAME ControlRetroCapture
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-retro-capture.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlRetroCapture PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
		# 77 is "this host cannot supply a real MIDI source" (no alsa-utils, or
		# the engine came up on the dummy MIDI client). CTest reports a test that
		# exits 77 as Skipped, never Passed - the ControlFreezeCommandsTranscript
		# and ControlCommandsSnapshot precedent.
		SKIP_RETURN_CODE 77
	)
	# midi.reconnect_* (0.3.0 feature-list row 18, OWNER-31 item 7): MIDI
	# CONTROLLER AUTO-RECONNECTION proved against a real device-shaped client.
	# The transcript is its own external ALSA-sequencer client (the script
	# re-executes itself in `--probe` mode, so the process that creates the
	# controller, sends through SUBSCRIBERS and dies is a real external client,
	# not a call inside the engine). It opens a project whose <midiport> is bound
	# to that client, asserts the engine attached to it, KILLS the client by PID,
	# creates it again under the SAME name at a NEW sequencer address, and asserts
	# the engine re-attached without user action: the engine's own report
	# (midi.reconnect_status / midi.clients_list), the KERNEL's subscription table
	# (aconnect -l) and events delivered THROUGH the restored subscription are the
	# readings, with a negative control - a second client nothing is bound to -
	# proving the delivery is gated on the binding, and the mode switch measured in
	# both directions. It reports ctest *Skipped* (exit 77) - never *Passed* - on a
	# host with no ALSA-sequencer tooling or an engine that came up on the dummy
	# MIDI client, because a test that cannot make its measurement must not report
	# that it did. aplaymidi cannot supply this client: it requires --port and
	# therefore addresses its destination directly, bypassing subscriptions.
	# The engine half with no device at all is the registered MidiReconnectTest
	# QTest above.
	add_test(NAME ControlMidiReconnect
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-midi-reconnect.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlMidiReconnect PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
		# 77 is "this host cannot supply a real MIDI controller" (no alsa-utils,
		# or the engine came up on the dummy MIDI client). CTest reports a test
		# that exits 77 as Skipped, never Passed - the ControlRetroCapture and
		# ControlCommandsSnapshot precedent.
		SKIP_RETURN_CODE 77
	)
	# The flows' delivery readings driven by a fake session whose captured
	# count arrives only after a fixed number of status reads - the delayed
	# MidiAlsaSeq receive thread modelled without a sequencer, a binary or
	# a wall clock. This is the deterministic half of ControlMidiReconnect's
	# flake (the probe's "done" precedes the receive thread's capture);
	# the registered proof above remains the end-to-end measurement.
	add_test(NAME MidiReconnectFlowsTest
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/midi_reconnect_flows_test.py)
	set_tests_properties(MidiReconnectFlowsTest PROPERTIES
		TIMEOUT 120
	)
	# wasm.* (item #614): host the ABI example effect in the WASM DSP sandbox
	# END TO END through --control-socket, and read back what the ABI does with it.
	# Registered only when the sandbox is compiled in (WANT_WASM, which needs the
	# wasmtime C API on the find path - see CMakeLists.txt:957-963), because the
	# commands it drives do not exist otherwise: a test that could not run must not
	# be registered as one that passed. It takes no fixture beyond the committed
	# example module, tests/data/wasm-effect-abi/softclip.wat, which was written
	# from docs/WASM-EFFECT-ABI.md alone - so this is the first thing that ever
	# executes that document's claims.
	if(WANT_WASM)
		add_test(NAME ControlWasmSandbox
			COMMAND ${PYTHON3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/control-wasm-sandbox.py
				$<TARGET_FILE:zene>)
		set_tests_properties(ControlWasmSandbox PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
			TIMEOUT 300
		)
		# 0.5.0 E22: a wasm_effect device in a chain takes a module headlessly (wasm.device_load).
		add_test(NAME ControlWasmDevice
			COMMAND ${PYTHON3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/control-wasm-device.py
				$<TARGET_FILE:zene>)
		set_tests_properties(ControlWasmDevice PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
			TIMEOUT 300
		)
	endif()
	# The groove pool and quantise surface (docs/GROOVE-POOL.md): the release
	# contract's section 3.1 claim for it, end to end through --control-socket.
	# It starts the real binary, captures the feel of one clip into a named
	# groove, applies that groove to another clip, quantises with a strength and
	# a humanise amount, undoes every one of them, and reads every number back
	# off the wire (a note's tick position and velocity before and after), so a
	# command that answered ok without moving a note fails here. No fixture file:
	# it builds its own clips through track.add / clip.add / note.add, which is
	# what an agent has.
	add_test(NAME ControlGrooveCommands
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-groove-commands.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlGrooveCommands PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# Q050-221.1: note.generate_melody through --control-socket - same seed, same notes; another seed,
	# another line; every key in the active (and a custom) scale; undo; the typed no-scale refusal.
	add_test(NAME ControlNoteMelody
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-note-melody.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlNoteMelody PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# The chord progression workflow (Q050-019): the suggestions the progression
	# panel shows (chord.progression_list with a scale) and the write its button
	# dispatches (chord.progression_generate), end to end through
	# --control-socket - the release contract's section 3.1 path. The agent asks
	# the catalogue to spell itself in a scale, selects a progression, writes its
	# notes into a clip, reads them back through roll.get_state, and takes them
	# back with ONE control.undo. No fixture file: it builds its own clip through
	# track.add / clip.add / note.add, which is what an agent has.
	add_test(NAME ControlChordProgression
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-chord-progression.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlChordProgression PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# The tempo map as PROJECT STATE (docs/TEMPO-MAP.md section 3): the round trip
	# the certification sweep broke (BUG-D4c-8402 - an ACTIVATED empty map was
	# written, then dropped by the reader, so the element vanished one
	# save -> open -> save later). tests/src/core/TempoMapPersistenceTest.cpp holds
	# the map's own file claim in process; only the real binary can show the
	# release contract's section 3.1 path, so here an external client activates the
	# map over --control-socket, saves with project.save, reloads with project.open
	# and reads the bytes back out of the documents the application wrote. It also
	# covers a POPULATED map as the control: the fix must not change what a
	# non-empty map does. No fixture file: it authors its own events.
	add_test(NAME ControlTempoMapPersistence
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-tempo-map-persistence.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlTempoMapPersistence PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# render.stems (0.3.0 verb wave, feature-tracker row 68): per-track stem
	# export driven end to end through --control-socket, which is the half the
	# engine's own StemExportTest cannot cover - that suite proves the four stems
	# SUM TO THE MIX at the C++ level, and this one proves the DECLARED id drives
	# that engine from the socket. It builds its own tracks, checks the argument
	# refusals create nothing on disk, runs the real export, asserts the files
	# exist, are non-empty RIFF/WAVE and follow the documented
	# `<index>_<name>.wav` naming, runs it a SECOND time into the same directory
	# (a re-export must report the files it rewrote rather than refuse an empty
	# set), and reads control.transactions to show the verb leaves no project
	# record. TIMEOUT is generous because EACH render is given the declared
	# per-command budget the four commands that already render use
	# (tests/freeze_bounce_evidence.py:57, RENDER_TIMEOUT = 180.0) - the wait is
	# declared, not hidden behind a raised socket timeout. docs/RENDER-CHILD-WAIT.md
	# records that the control surface is dead for the child's lifetime and that
	# the deferred-reply fix is designed but not built; this lane does not build
	# it and docs/KNOWN-LIMITATIONS.md says so for render.stems too.
	add_test(NAME ControlStemExportVerb
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-stem-export-verb.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlStemExportVerb PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 900
	)
	# stem.* (docs/FEATURE-LIST-0.3.0.md row 26, board task #653): the offline
	# stem-separation engine driven end to end through --control-socket, which
	# is the half the engine's own five tests cannot cover - they prove the
	# separation, the job manager and the model store at the C++ level, and this
	# one proves the DECLARED ids drive them from the socket. It runs the REAL
	# pipeline on the committed 458-byte stub ONNX graph
	# (tests/data/stub-4stem-linear.onnx) through tools/stem_split_cli.py, so no
	# 166 MB model download is needed: it starts a job and shows the surface
	# still answers (control.ping) while the job runs, polls it to completion
	# with stem.job_status, writes the four stems with stem.job_result and
	# asserts each file is a non-empty float32 RIFF/WAVE of the mix's own
	# length, checks the argument and state refusals, cancels a slowed job
	# (LMMS_STEM_CHUNK_DELAY_MS, the separator's own test hook) and reads the
	# model store's policy - the unpinned default spec refuses to download.
	# Registered only when the feature is compiled in (WANT_STEM_SPLIT, ON by
	# default since owner decision 14: a build that configures it OFF has none
	# of the ids at all);
	# SKIP_RETURN_CODE 77 is for a host with no python onnxruntime, which would
	# make the backend unavailable rather than the group wrong. The test itself
	# passes the user-site onnxruntime directory through PYTHONPATH, because the
	# harness's redirected HOME would otherwise hide it from the instance (see
	# its onnxruntime_site_dir).
	IF(LMMS_HAVE_STEM_SPLIT)
		add_test(NAME ControlStemCommands
			COMMAND ${PYTHON3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/control-stem-commands.py
				$<TARGET_FILE:zene>)
		set_tests_properties(ControlStemCommands PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
			TIMEOUT 900
			SKIP_RETURN_CODE 77
		)
		# Q050-062.3: the real-model quality benchmark (tools/stem_quality_bench.py,
		# doc/STEM-SPLIT.md "End-to-end §5") checked hermetically - every quality
		# runs through the CLI on the committed stub model and a synthetic
		# reference set whose SDRs are known in closed form, and the record carries
		# the model/CLI identity. No network: the MUSDB18-HQ fetch is not exercised.
		add_test(NAME StemQualityBench
			COMMAND ${PYTHON3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/stem-quality-bench.py
				${CMAKE_CURRENT_SOURCE_DIR}/data/stub-4stem-linear.onnx)
		set_tests_properties(StemQualityBench PROPERTIES
			TIMEOUT 300
			SKIP_RETURN_CODE 77
		)
	ENDIF()
	# Plugin chains as reusable presets (the 0.3.0 ladder's "plugin-chain
	# presets", OWNER-31 item 2), which is the release contract's section 3.1
	# claim for it, end to end through --control-socket: it starts the real
	# binary, captures a two-device chain from one track as a named preset,
	# applies that preset to a SECOND track, and reads the ordered device list
	# and every parameter value back off the wire through dsp.get_state - so a
	# command that answered ok without applying anything fails here. It then
	# takes the applied chain through a real project.save -> project.open round
	# trip, proves the preset store survives it (it is NOT project state, which
	# is what makes a preset usable in another project), and reverses the apply,
	# the rename and the remove through control.undo. No fixture file: it builds
	# its own tracks and devices through track.add / plugin.load, which is what
	# an agent has. The store it writes lives in the instance's own temp HOME.
	add_test(NAME ControlChainPresets
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-chain-presets.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlChainPresets PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# The render/export presets and the ranged render (feature rows 70 and 71),
	# end to end through --control-socket: the four store verbs with their typed
	# refusals, an applied preset MEASURED in the next render's own WAV header
	# (96000 Hz / 24 bit parsed out of the file, never out of the reply), and the
	# time range measured in frame counts against the tempo's own arithmetic
	# (Engine::updateFramesPerTick's expression, recomputed here) plus a byte
	# comparison of a rendered span against the same span of a whole-project
	# render. It starts the REAL binary, so the store it writes lives in the
	# instance's own temp HOME and never the developer's. Each render.render call
	# carries the declared RENDER_TIMEOUT budget instead of a raised socket
	# timeout (docs/RENDER-CHILD-WAIT.md).
	add_test(NAME ControlRenderPresets
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-render-presets.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlRenderPresets PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 900
	)
	# 0.5.0 L12 (Q050-009 / feature row 90): the batch section export (render.sections) one
	# bounded file per named section, named after the section and rendered to its own ticks; and a
	# stem export (render.stems) whose files carry the rate and bit depth of the applied render
	# preset rather than a fixed 44.1 kHz. Every file's own WAV header is parsed, never the reply.
	# render.sections runs one child per section, so its own budget is a multiple of the declared
	# RENDER_TIMEOUT (docs/RENDER-CHILD-WAIT.md).
	add_test(NAME ControlRenderSections
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-render-sections.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlRenderSections PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 1200
	)
# cluster 5735: a render that does NOT finish normally must not cost the caller the
# file at its own `out` path. render.render lets the child write a staged name beside
# the destination and publishes it only after a successful exit, so a child that
# cannot finish writing leaves the caller's previous file byte-identical instead of a
# truncated WAV, and writes nothing at all when there was no file before. The failure
# is INJECTED, never timed: the test lowers RLIMIT_FSIZE around the instance's spawn,
# so the child hits a fixed file size rather than a wall-clock delay (a host without
# POSIX resource limits reports "skipped" with the reason, exit 77 - never "passed").
# It drives the REAL binary over --control-socket and checks the published file's own
# sha256/bytes.
add_test(NAME ControlRenderOutputPublish
	COMMAND ${PYTHON3_EXECUTABLE}
		${CMAKE_CURRENT_SOURCE_DIR}/control-render-output-publish.py
		$<TARGET_FILE:zene>)
set_tests_properties(ControlRenderOutputPublish PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
	TIMEOUT 900
	SKIP_RETURN_CODE 77
)
	# Session sync, two real instances (D11 "Ableton Link sync", the
	# two-instance proof the brief names): both join one session and one drives
	# the other's tempo and beat phase with no relay between them, through
	# --control-socket. It starts TWO binaries because the claim is about two
	# instances - one process cannot prove a wire.
	#
	# RUN_SERIAL is not tidiness: the session travels over UDP multicast on
	# 224.76.78.75:20808 and the peer set is "whoever is on the segment", so a
	# test running beside this one is a legitimate peer and would make the
	# assertions about "the other instance" ambiguous. ctest is told not to run
	# anything at the same time as this test.
	#
	# SKIP_RETURN_CODE 77: a host whose multicast cannot start reports ctest
	# "Skipped" with the reason printed, NEVER "Passed". The model and the
	# surface are still covered there by ControlLinkCommandsTest.
	add_test(NAME ControlLinkSync
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-link-sync.py
			$<TARGET_FILE:zene>)
	# Pinned to the zene-link-style fallback for the reason ControlLinkCommandsTest is
	# (its transcript asserts that model's revisions and loopback probe); the two
	# binaries inherit ctest's environment through control_socket_harness.py.
	set_tests_properties(ControlLinkSync PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen;ZENE_LINK_BACKEND=zene-link-style"
		TIMEOUT 300
		RUN_SERIAL TRUE
		SKIP_RETURN_CODE 77
	)
	# Two real instances in ONE real Ableton Link session (WF-051): the cross-process
	# half of the Ableton backend's proof - tempo both ways, start/stop both ways and
	# both play heads locked to the session phase, nothing but Link's protocol between
	# them. RUN_SERIAL and SKIP_RETURN_CODE 77 for ControlLinkSync's reasons (a skip
	# only on a measured multicast failure).
	IF(LMMS_HAVE_ABLETON_LINK)
		add_test(NAME ControlLinkInterop
			COMMAND ${PYTHON3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/control-link-interop.py
				$<TARGET_FILE:zene>)
		set_tests_properties(ControlLinkInterop PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
			TIMEOUT 300
			RUN_SERIAL TRUE
			SKIP_RETURN_CODE 77
		)
	ENDIF()
	# The session test's probe verdict, FORCED instead of measured (cluster
	# testfix-AbletonLinkSessionTest). AbletonLinkSessionTest gates its five discovery
	# slots on a two-socket probe over 224.76.78.75:20808: on a host that delivers
	# multicast they join a real session, elsewhere they skip. A regression that
	# depends on which host runs it proves nothing - with the fix reversed it passes
	# wherever the probe delivers, because the crash is on the skipping path only.
	# These two entries give the test process a private network in an unprivileged
	# namespace, so BOTH paths run on every host: 'absent' has no multicast-capable
	# interface (the probe never runs, attempted=0/ENODEV, every discovery slot skips -
	# the path that crashed) and 'present' has an addressed veth pair carrying the
	# group (the probe delivers, the participants really join, every slot runs).
	# RUN_SERIAL and SKIP_RETURN_CODE 77 for ControlLinkSync's reasons. The seam is
	# Linux-only (elsewhere the script reports 77, never "Passed"); on Linux a host
	# that cannot enter a namespace FAILS this test rather than skipping it.
	IF(LMMS_HAVE_ABLETON_LINK)
		add_test(NAME AbletonLinkSessionTestMulticastAbsent
			COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/link-session-multicast-environments.sh
				absent $<TARGET_FILE:AbletonLinkSessionTest>)
		add_test(NAME AbletonLinkSessionTestMulticastPresent
			COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/link-session-multicast-environments.sh
				present $<TARGET_FILE:AbletonLinkSessionTest>)
		set_tests_properties(AbletonLinkSessionTestMulticastAbsent AbletonLinkSessionTestMulticastPresent
			PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
			TIMEOUT 300
			RUN_SERIAL TRUE
			SKIP_RETURN_CODE 77
		)
	ENDIF()
	# cluster new-p10-213: the transport joins the group on every up interface. The
	# fixture's network has two addressed veth pairs with the group routed out of the
	# primary only, so INADDR_ANY joins the primary alone and a peer on the secondary
	# pair is never heard; joining every interface hears it. The arguments are the two
	# receiver-side addresses, primary then secondary. RUN_SERIAL, TIMEOUT 300 and
	# SKIP_RETURN_CODE 77 as for the entries above (77 is only for hosts without
	# network namespaces; on Linux a host that cannot enter one fails here).
	IF(NOT WIN32)
		add_test(NAME LinkUdpTransportInterfacesTestSecondInterface
			COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/link-transport-interfaces-environments.sh
				$<TARGET_FILE:LinkUdpTransportInterfacesTest>)
		set_tests_properties(LinkUdpTransportInterfacesTestSecondInterface PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
			TIMEOUT 300
			RUN_SERIAL TRUE
			SKIP_RETURN_CODE 77
		)
	ENDIF()
	# Auto-mastering wave 1 (feature rows 25 and 72 of docs/FEATURE-LIST-0.3.0.md;
	# docs/AUTO-MASTERING.md, task #610), which is the release contract's section
	# 3.1 claim for the `mastering.*` group: it starts the real binary, opens the
	# product's OWN fixture (tools/auto-mastering-demo.py, the generator the doc's
	# reproduction section names), masters the session with one project render and
	# five measured candidates, reads every candidate's LUFS-I / true peak / verdict
	# off the wire, and takes the run back twice over - control.undo after a first
	# run leaves the directory empty (the REMOVAL half: a file that never existed
	# cannot be restored), and after a re-run it restores the replaced revision
	# byte for byte, compared by sha256. It also measures the two typed refusals
	# that matter: out_dir must be absolute (junk args write nothing) and a
	# directory holding more than the 64 MiB capture bound is REFUSED rather than
	# performed without an inverse. It reports ctest *Skipped* (exit 77) - never
	# *Passed* - when the tree has no fixture generator to run.
	add_test(NAME ControlMasteringCommands
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-mastering-commands.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlMasteringCommands PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
		SKIP_RETURN_CODE 77
	)
	# Q050-188.1 (p1): RED socket proof that mastering.run ACCEPTS and RETAINS its run
	# choices (genre, delivery_target). Registered beside ControlMasteringCommands;
	# reports ctest *Skipped* (exit 77) - never *Passed* - when no fixture generator exists.
	add_test(NAME ControlMasteringChoices
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-mastering-choices.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlMasteringChoices PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
		SKIP_RETURN_CODE 77
	)
	# DEFECT-D3: `mastering.run` must be ANSWERED inside the client's own socket
	# bound however long the render behind it takes, and the run must still be
	# completable and readable afterwards. The render child is HELD past 30 s by
	# the product's own test hook (ZENE_MASTER_SLOW_CHILD_MS, src/core/
	# MasteringJob.cpp) so the pair is load-bearing: with the blocking handler
	# reverted this reports NO REPLY inside 30 s - which is exactly what the
	# 2026-09-24 certification sweep measured twice (evidence
	# /tmp/zene-cert-w2r3-rw/run-6413{,-replay}/). It asserts the ACK
	# (state "running", poll mastering.get_state), that control.ping is answered
	# WHILE the run is in flight and a second run is refused busy, that the run
	# reaches `completed` with its own document in last_run and the six wav files
	# on disk, and that no `zene-master-*` scratch is left in the shared temp
	# directory. It reports ctest *Skipped* (exit 77) - never *Passed* - when the
	# tree has no fixture generator to run.
	add_test(NAME ControlMasteringRunBound
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-mastering-run-bound.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlMasteringRunBound PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
		SKIP_RETURN_CODE 77
	)
	# The ControlDryRunJournal regression of the 2026-09-25 free-form hunt; see the test's own
	# header for the reproduction, the root cause and the red/green pair.
	add_test(NAME ControlDryRunJournal
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-dry-run-journal.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlDryRunJournal PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# The ControlImportLifetime regression of the 2026-09-25 free-form hunt; see the test's own
	# header for the reproduction, the root cause and the red/green pair.
	add_test(NAME ControlImportLifetime
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-import-lifetime.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlImportLifetime PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# The ControlMasteringQuit regression of the 2026-09-25 free-form hunt; see the test's own
	# header for the reproduction, the root cause and the red/green pair.
	add_test(NAME ControlMasteringQuit
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-mastering-quit.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlMasteringQuit PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# Q050-317.1: the mastering release sequence over the control socket of the real binary -
	# two audio-file songs, order/processing/gap/fades through mastering.song_*, and the
	# save/reopen round trip measured on the wire and in the saved XML.
	add_test(NAME ControlMasteringSequence
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-mastering-sequence.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlMasteringSequence PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# The ControlSaveState regression of the 2026-09-25 free-form hunt; see the test's own
	# header for the reproduction, the root cause and the red/green pair.
	add_test(NAME ControlSaveState
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-save-state.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlSaveState PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# Q050-007: the opt-in v2 project container over the control socket of the real
	# binary - ordinary save legacy, project.save {format: "v2"}, project.open
	# auto-detecting both, the app/savecontainerv2 setting; see the test's header.
	add_test(NAME ControlContainerV2
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-container-v2.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlContainerV2 PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# The ControlRenderFormatCapability regression of the 2026-09-25 free-form hunt; see the test's own
	# header for the reproduction, the root cause and the red/green pair.
	add_test(NAME ControlRenderFormatCapability
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-render-format-capability.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlRenderFormatCapability PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# 0.5.0 F7 (MX-060): the surround export through render.render's `channels` and the CLI's
	# --channels - the schema, the typed refusals, a 6-channel WAVE_FORMAT_EXTENSIBLE render on a 5.1
	# master. The PCM content is SurroundExportTest's.
	add_test(NAME ControlRenderSurround
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-render-surround.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlRenderSurround PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	# Import detection (0.3.0, feature row 34 of docs/FEATURE-LIST-0.3.0.md): the
	# `detect.*` group driven END TO END through --control-socket, which is the
	# release contract's section 3.1 claim for it. The fixtures are SYNTHESISED by
	# this test with the standard library's own `wave` writer - a click track at
	# exactly 128 BPM whose first click is at 0.500 s, an A major scale over an A
	# bass, and a steady tone for the refusal case. It asserts that detect.analyze
	# recovers those answers and NAMES its methods, that detect.apply writes the
	# tempo into the TEMPO MAP (read back through transport.tempo_map_get, a
	# different verb) and the key into the project's OWN `<detected-key>` field,
	# that project.save carries both into the file, and that ONE control.undo takes
	# the whole detection off. What it does NOT prove is stated in its docstring and
	# in docs/IMPORT-DETECTION.md: a click track is not real music, and no
	# real-world accuracy was measured on this box. No fixture generator to skip on:
	# the fixtures come from the standard library, so this test runs everywhere
	# python3 and the binary do.
	add_test(NAME ControlDetectCommands
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-detect-commands.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlDetectCommands PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
	)
	# 0.5.0 L05 (Q050-093): an imported loop's detected tempo and key, followed or kept, through clip.import_file's
	# loop_mode and the import/loopwarp preference, read back by clip.source_get_state; one undo per import.
	add_test(NAME ControlLoopImportWarp
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-loop-import-warp.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlLoopImportWarp PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
	)
	# The loudness surface (feature row 24 of docs/FEATURE-LIST-0.3.0.md, "LUFS /
	# loudness metering"), which is the release contract's section 3.1 claim for
	# the `meter.*` group: it starts the real binary, arms the PASSIVE master tap
	# and reads BS.1770-4 integrated / momentary / short-term / true peak off the
	# wire while the tree's own EBU Tech 3341 fixtures play through the engine,
	# measures a rendered file with the same meter, and carries the negative
	# controls the task names - silence reads null (never a plausible number), a
	# signal 10 dB louder reads 10 LU higher both live and from a file, and the
	# audio is byte-identical with the tap attached (the file's sha256 is
	# unchanged by measuring it; two renders of one project have identical PCM
	# with the tap armed and disarmed). It reports ctest *Skipped* (exit 77) -
	# never *Passed* - when the tree has no loudness fixture generator to run.
	add_test(NAME ControlMeterCommands
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-meter-commands.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlMeterCommands PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
		SKIP_RETURN_CODE 77
	)
	# The golden-audio integration programme (the release's audio evidence; one of
	# the two verification programmes V0.3-ALPHA-PLAN.md names, the other being the
	# real-time-safety one; board task #679). It exists because this tree's renders
	# are NOT bit-reproducible run to run (docs/RENDER-DETERMINISM.md), so sha256
	# byte-identity is not a test - it fails on a correct build - and a single
	# before/after number is not one either. It builds an audible fixture through
	# the commands an agent has, then for EACH headline path - a render
	# (render.render), a stem export (render.stems) and a freeze/bounce
	# (bounce.in_place) - renders it RUNS times, measures the same-build run-to-run
	# FLOOR over EVERY pair of those renders, and judges both that floor and the
	# candidate's fingerprint against the committed record
	# (tests/golden-audio-record.tsv). Then it PROVES the comparison can fail: it
	# moves the fixture track's own fader by a stated dB through mixer.set_volume,
	# re-renders, and requires the check to catch the change - and sweeps the same
	# fader to measure which changes it CANNOT distinguish (the bound it records).
	# It reports ctest *Skipped* (exit 77) - never *Passed* - when this build has no
	# loadable instrument, because an inaudible fixture could not prove any of it.
	# TIMEOUT is generous because EVERY render here runs in a CHILD process and
	# carries the declared RENDER_TIMEOUT budget rather than a raised socket timeout
	# (docs/RENDER-CHILD-WAIT.md): verify mode is 3 renders per path plus the
	# control and the bound sweep, each one a whole engine start.
	add_test(NAME ControlGoldenAudio
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-golden-audio.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlGoldenAudio PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 1800
		SKIP_RETURN_CODE 77
	)
else()
	message(STATUS "python3 not found: ControlSocketIntegration is not registered")
endif()

# ---------------------------------------------------------------------------
# Task #626: the shutdown and readiness defects of the control surface.
#
# ControlShutdown         - a clean shutdown for BOTH reproductions (undo/redo
#                           leaves the project modified -> the quit prompt used to
#                           block; an audio device that cannot open -> the startup
#                           audio dialog used to block before app->exec()), plus a
#                           crash report pending AT STARTUP -> the modal offer used
#                           to park the startup path where nobody could click it
#                           (engine_ready stayed false, the quit died on the
#                           shutdown guard).
# ControlReadiness        - connects BEFORE readiness and asserts the documented
#                           order: connect -> poll control.ping -> wait for
#                           engine_ready -> issue engine commands.
# ControlNoAudioDevice    - a started instance with no usable audio device reports
#                           the reason instead of answering `busy` forever.
# ControlNegativeControl  - proves each of those can fail: the pre-fix artefacts
#                           and real SIGKILL/SIGSTOP symptoms must be detected, so
#                           none of the checks above is a tautology.
#
# All four are bounded by ctest's TIMEOUT and by deadlines inside each script: a
# hang counts as a failure, never as a wait.
# ---------------------------------------------------------------------------
if(PYTHON3_EXECUTABLE AND CONTROL_SUITE_AVAILABLE)
	add_test(NAME ControlShutdown
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-shutdown.py
			$<TARGET_FILE:zene>
			${CMAKE_CURRENT_SOURCE_DIR}/data/agent-control-fixture.mmp
	)
	add_test(NAME ControlReadiness
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-readiness.py
			$<TARGET_FILE:zene>
			${CMAKE_CURRENT_SOURCE_DIR}/data/agent-control-fixture.mmp
	)
	add_test(NAME ControlNoAudioDevice
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-no-audio-device.py
			$<TARGET_FILE:zene>
	)
	add_test(NAME ControlAudioTestTone
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-audio-test-tone.py
			$<TARGET_FILE:zene>
	)
	add_test(NAME ControlNegativeControl
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-negative-control.py
			$<TARGET_FILE:zene>
	)
	add_test(NAME ControlStableIdsSlice2
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-stable-ids-slice2.py
			$<TARGET_FILE:zene>
	)
	# Slice 1's own live acceptance evidence, registered by the coverage-closure
	# lane (task #680). It was the unregistered half of the pair: the slice-2
	# transcript above has been in this file since it landed, while
	# tests/control-stable-ids.py - the transcript SPEC-stable-ids.md cites for
	# the two-instance claims (an id written into the file, a FRESH instance
	# addressing the track by it, deterministic re-assignment for an id-less
	# legacy project, and the upgrade reported rather than silent) - ran nowhere
	# in CI. Registering it changes no assertion in it: the file is unchanged,
	# it starts its instances through the shared harness, and it fails (never
	# skips) when a claim does not hold, which is why it carries no
	# SKIP_RETURN_CODE.
	add_test(NAME ControlStableIds
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-stable-ids.py
			$<TARGET_FILE:zene>
	)
	# The A16 raw transcript (task #623), also registered by task #680: apply ->
	# undo -> read-back for one command of each reversibility class
	# (track.add true_inverse, project.save snapshot, and the not_mutating
	# control). docs/CONTROL-UNDO-CONNECTION-DROP.md cites this file as the
	# evidence for the connection-drop behaviour and no ctest ran it; the C++
	# A16 tests (ReversibilityContractTest / ReversibilityUndoTest) assert the
	# contract's shape and the engine inverses, not this socket transcript.
	add_test(NAME ControlReversibilityTranscript
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-reversibility-transcript.py
			$<TARGET_FILE:zene>
	)
	# The L11 media cluster's agent transcript (Q050-121): the inventory
	# and the confirmed irreversible cleanup, all over the real
	# socket, i.e. the same JSON-RPC surface MCP exposes.
	add_test(NAME ControlMediaAgentTranscript
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-media-agent-transcript.py
			$<TARGET_FILE:zene>
	)
	# Q050-162: the transient Repeat / Gate warp modes over the socket - mode
	# and rate through warp.stretch / warp.list, the A16 inverse, undo, two
	# renders that differ, and a save/open that brings the same render back.
	add_test(NAME ControlTransientRepeatTranscript
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-transient-repeat-transcript.py
			$<TARGET_FILE:zene>
	)
	# Q050-283.1: the neutral track over the real socket - the same JSON-RPC surface MCP exposes.
	add_test(NAME ControlHybridTrackTranscript
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-hybrid-track-transcript.py
			$<TARGET_FILE:zene>
	)
	# Q050-283.2: a neutral row given an instrument and back, over the real socket.
	add_test(NAME ControlHybridTrackRoleTranscript
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-hybrid-track-role-transcript.py
			$<TARGET_FILE:zene>
	)
	set_tests_properties(ControlShutdown ControlReadiness ControlNoAudioDevice ControlAudioTestTone
		ControlNegativeControl ControlStableIdsSlice2 ControlStableIds
		ControlReversibilityTranscript ControlMediaAgentTranscript ControlTransientRepeatTranscript
		ControlHybridTrackTranscript ControlHybridTrackRoleTranscript PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 420
		SKIP_RETURN_CODE 77
	)
else()
	message(STATUS "python3 not found: the #626 shutdown/readiness tests are not registered")
endif()

# ---------------------------------------------------------------------------
# agent_surface (SPEC A15 / task #620). The anti-drift gate: it reflects the
# LIVE menu/toolbar surface over the control socket, fails on any action that
# has no registered command (grandfathering the ones that do not, in
# tests/agent-surface-baseline.txt, under a shrink-only ratchet), checks that
# every declared command is either swept headless or allowlisted with a reason,
# and then sweeps each non-allowlisted command to a typed result under
# QT_QPA_PLATFORM=offscreen with a throwaway HOME.
#
# The gate is a Python file rather than a test binary on purpose: the reflection
# it needs lives in the running process (control.surface_report walks the real
# MainWindow), so the test drives a real instance exactly like an agent would.
# --check is passed explicitly: this gate must never rewrite its own baseline
# during a test run; only a deliberate --reanchor "reason" does that.
# ---------------------------------------------------------------------------
if(PYTHON3_EXECUTABLE AND CONTROL_SUITE_AVAILABLE)
	# -DZENE_TELEMETRY=OFF: the telemetry.* group is compiled out with the
	# client, so this binary has no telemetry.consent for the allowlist entry to
	# name. The gate is told which ids the configuration removed instead of
	# being handed a second allowlist, and it checks the flag in both
	# directions - a name that the registry DOES declare is a failure, so the
	# flag cannot be used to excuse a real command (docs/TELEMETRY-KILL-SWITCH.md).
	if(ZENE_TELEMETRY_ENABLED)
		set(ZENE_AGENT_SURFACE_COMPILED_OUT "")
	else()
		set(ZENE_AGENT_SURFACE_COMPILED_OUT --compiled-out telemetry.consent)
	endif()
	add_test(NAME agent_surface
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/agent-surface-gate.py
			$<TARGET_FILE:zene>
			${CMAKE_CURRENT_SOURCE_DIR}/data/agent-control-fixture.mmp
			--check
			--report ${CMAKE_CURRENT_BINARY_DIR}/agent-surface-report.json
			${ZENE_AGENT_SURFACE_COMPILED_OUT}
	)
	set_tests_properties(agent_surface PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
else()
	message(STATUS "python3 not found: agent_surface is not registered")
endif()

# The notes / clips / tracks command group edits real Song model objects
# (tracks, MidiClips, notes) rather than only reading them, so it needs a Qt
# platform plugin even though the assertions never open a window.
set_tests_properties(ControlEditCommandsTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# The selection-identity test edits real Song model objects (a track, a clip,
# notes) through the registry, so it wants a Qt platform plugin too.
set_tests_properties(NoteSelectionIdentityTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# The 0.3.0 verb wave's inverse proof: clip.trim / clip.slip / note.probability_set
# edit real Song model objects through the registry and then undo them through
# control.undo, and render.stems' refusals touch the filesystem - so this wants a
# real Qt platform plugin even though nothing opens a window.
set_tests_properties(ControlVerbInverseTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# The recording route command test starts the recorder and checks its typed
# undo refusal; it needs a Qt platform even though it opens no window.
set_tests_properties(ControlRecordingRoutesTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# cluster new-p23-19: the route_source partial-update test drives the registry
# on a real Engine and its undo stack; it needs a Qt platform even though it
# opens no window.
set_tests_properties(RecordRouteSourceTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# The sample.* first slice (#706) bakes real SampleClip buffers on a real
# Engine and undoes them through control.undo, which wants a real Qt platform
# plugin even though nothing opens a window.
set_tests_properties(ControlSampleOperatorTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# cluster new-p17-25: same shape - a real Engine, a real track/clip journal and
# control.undo, so it wants a real Qt platform plugin though it opens no window.
set_tests_properties(ControlSampleGenerateArgsTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ControlSampleBakeGuardTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# Cluster new-p22-71: the crop window invariant is driven through the registry
# (sample.generate, sample.crop) on a real Engine and a real Song, so it wants a
# real Qt platform plugin even though nothing opens a window.
set_tests_properties(ControlSampleCropWindowTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# Cluster new-p12-63-port: the default retrospective take path is driven through
# the registry on a real Engine (the record.* group is engine-gated) and writes
# real WAVs, so it wants a real Qt platform plugin though nothing opens a window.
set_tests_properties(RetroTakeDefaultPathTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# Cluster 2073: the journal guard drives the record.* commands on a real Engine
# (the group is engine-gated) and writes real WAVs and side files, so it wants a
# real Qt platform plugin even though nothing opens a window.
set_tests_properties(JournalBeginGuardTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# Q050-106: real Engine, real clip checkpoints and a real project save/load.
set_tests_properties(ControlSampleStereoTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ClipImportFileTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# cluster new-p14-10: the import's end-of-song check drives clip.import_file on a real Engine.
set_tests_properties(ClipImportSongLimitTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(LoopImportWarpTest LoopDropWarpTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# The warp.* group edits a SampleClip created through track.add/clip.add, which
# also wants a real Qt platform plugin even though nothing opens a window.
set_tests_properties(ControlWarpCommandsTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# Pitch-preserving time stretch (row 30): SampleClipStretchTest constructs a full
# Engine, a SampleTrack and real play handles and drives the warp.stretch command
# through the registry, so it wants a real Qt platform plugin even though nothing
# opens a window. AudioStretcherTest needs no Engine (it is pure DSP), but it is
# built from the same objects; it is listed here only to keep the pair together
# in one place whose reason is written down.
set_tests_properties(SampleClipStretchTest SampleClipRubberBandTest RubberBandPoolLifetimeTest SampleClipWarpModesTest SampleClipTransientRepeatTest SampleClipTransientRepeatSafetyTest
	TakeLaneCompPlaybackTest AudioStretcherTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# The link.* group drives the process-wide session model (and the Song's tempo,
# for an adopted one) and starts the UI-thread service timer, so it wants a real
# Qt platform plugin even though nothing opens a window.
#
# Pinned to the zene-link-style fallback (ZENE_LINK_BACKEND, include/LinkSync.h): this
# test proves THAT model - its packet codec, revision order and peer table - and those
# assertions mean nothing for the real Ableton Link backend, which became the default
# when the library was vendored (WF-051). The Ableton backend has its own proof:
# AbletonLinkSessionTest and AbletonLinkInteropTest below. LinkRevisionRangeTest is
# the companion binary the file-length ratchet moved the revision-range cases into:
# same model, same pin.
set_tests_properties(ControlLinkCommandsTest LinkRevisionRangeTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen;ZENE_LINK_BACKEND=zene-link-style")
# Ableton Link joins the multicast group 224.76.78.75:20808, which is shared state by
# design: a Link participant in a concurrently running test is a legitimate peer, so
# these run alone (the same reason ControlLinkSync is RUN_SERIAL).
IF(LMMS_HAVE_ABLETON_LINK)
	set_tests_properties(AbletonLinkSessionTest AbletonLinkInteropTest LinkTransportEdgeTest PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen" RUN_SERIAL TRUE)
	set_tests_properties(LinkUdpTransportInterfacesTest PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen" RUN_SERIAL TRUE)
	target_link_libraries(AbletonLinkInteropTest PRIVATE ableton_link)
	target_link_libraries(AbletonLinkAllocatorTest PRIVATE ableton_link)
	# cancellation_signal.hpp is asio's own header, so this test needs
	# ableton_link's include directories and ASIO_STANDALONE definitions too.
	target_link_libraries(AbletonLinkCancellationSlotTest PRIVATE ableton_link)
	# fd_set_adapter.hpp is asio's own header, so this test needs ableton_link's
	# include directories and ASIO_STANDALONE definitions too.
	target_link_libraries(AbletonLinkFdSetAdapterTest PRIVATE ableton_link)
	# basic_readable_pipe/basic_writable_pipe.hpp are asio headers too.
	target_link_libraries(AbletonLinkPipeExecutorTest PRIVATE ableton_link)
	# The ESP32 port's Context.hpp includes <freertos/...>; these host stand-ins
	# provide it for this one test. Nothing else sees this directory.
	target_link_libraries(AbletonLinkEsp32RunnerTest PRIVATE ableton_link)
	target_include_directories(AbletonLinkEsp32RunnerTest PRIVATE
		"${CMAKE_CURRENT_SOURCE_DIR}/src/core/esp32-freertos-host")
	target_link_libraries(AbletonLinkWorkDispatcherTest PRIVATE ableton_link)
	# The synchronous write loops are asio's too: same include directories and
	# ASIO_STANDALONE definitions as the dispatcher test.
	target_link_libraries(AbletonLinkZeroProgressWriteTest PRIVATE ableton_link)
	# Context.hpp is Link's own header: the test needs ableton_link's include
	# directories and ASIO_STANDALONE definitions, like the dispatcher test.
	target_link_libraries(AbletonLinkContextStopTest PRIVATE ableton_link)
	# cluster new-p15-86: the io_uring cancellation regression; liburing is the
	# only extra dependency (ableton_link carries the asio includes/defines).
	if(TARGET AbletonLinkIoUringCancellationTest)
		target_link_libraries(AbletonLinkIoUringCancellationTest PRIVATE ableton_link ${ZENE_LIBURING_LIBRARY})
	endif()
	IF(NOT WIN32)
		# The Windows port's own headers (<iphlpapi.h>, <winsock2.h>) do not exist
		# here; win32-iphlpapi-host/ provides them for this one test, and the port
		# itself comes from ableton_link's include directories like the two above.
		target_link_libraries(AbletonLinkWindowsInterfaceScanTest PRIVATE ableton_link)
		target_include_directories(AbletonLinkWindowsInterfaceScanTest PRIVATE
			"${CMAKE_CURRENT_SOURCE_DIR}/src/core/win32-iphlpapi-host")
		# The IOCP ops are asio headers: the test needs ableton_link's include
		# directories and ASIO_STANDALONE definitions (its window stub is
		# included by relative path from the test source).
		target_link_libraries(AbletonLinkIocpRecvOpTest PRIVATE ableton_link)
	ENDIF()
	# buffer_registration under ASIO_HAS_IO_URING (new-p15-282): this one
	# target compiles the io_uring path (the product build never defines
	# it), links the real liburing for the symbols the test does not fake,
	# and fakes the register/unregister boundary in its own TU.
	IF(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND ZENE_LIBURING_INCLUDE_DIR AND ZENE_LIBURING_LIBRARY)
		target_compile_definitions(AbletonLinkBufferRegistrationTest PRIVATE ASIO_HAS_IO_URING=1)
		target_link_libraries(AbletonLinkBufferRegistrationTest PRIVATE ableton_link "${ZENE_LIBURING_LIBRARY}")
		target_include_directories(AbletonLinkBufferRegistrationTest PRIVATE "${ZENE_LIBURING_INCLUDE_DIR}")
	ENDIF()
ENDIF()
# The browser.* group: BrowserCatalogTest drives libsndfile and the config
# manager's working directory, ControlBrowserCommandsTest constructs a full
# Engine and drives project-free commands through the registry. Neither opens a
# window, both want a real Qt platform plugin.
set_tests_properties(BrowserCatalogTest BrowserCatalogQueryTest BrowserTempoKeyTest ControlBrowserCommandsTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# The chain-preset group constructs a full Engine and drives real devices through
# the registry (plugin.load, plugin.param_set, chain.save/apply), so it wants a
# real Qt platform plugin even though nothing opens a window.
# SessionPlaybackTest is a QTEST_MAIN (a QApplication), so it needs a platform like every other one:
# hosted build.yml linux-x86_64 (run 36747963198) aborted it on "could not connect to display",
# where quality-gates.yml passes it only because that job exports QT_QPA_PLATFORM itself.
set_tests_properties(SessionPlaybackTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ControlChainPresetTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ControlDevicePresetDirTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# The project-asset reference group constructs a full Engine (the relink's
# recorded action checkpoint goes on the project journal) and drives the three
# verbs through the registry, so it wants a real Qt platform plugin even though
# nothing opens a window - the same reason as the three groups above.
set_tests_properties(ControlProjectArchiveTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# The template save group constructs a full Engine and writes real template files,
# so it needs a Qt platform plugin even though nothing opens a window.
set_tests_properties(ControlProjectTemplateTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# The transport.tempo_map_* group constructs a full Engine and drives the map
# through the registry (and the engine's undo stack), so it needs a Qt platform
# plugin even though nothing opens a window - the same reason as the two groups
# above. TempoMapTest additionally drives Song::processNextBuffer() itself, so it
# needs the same headless platform.
set_tests_properties(ControlTempoMapCommandsTest TempoMapPersistenceTest TempoMapTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# The Standard MIDI File conductor interchange constructs a full Engine, drives
# the tempo map through the registry and writes and reads real files in a
# temporary directory, so it wants a real Qt platform plugin even though nothing
# opens a window - the same reason as the tempo-map group above. Both halves of
# the proof need it.
set_tests_properties(SmfInterchangeTest SmfInterchangeRoundTripTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# The DAWproject round-trip test constructs a full Engine, drives tracks/clips/
# notes through the registry and writes/reads real files, so it needs a Qt
# platform plugin even though nothing opens a window.
set_tests_properties(DawProjectInterchangeRoundTripTest DawProjectDeflateImportTest DawProjectMixerRoleImportTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# 0.5.0 wave 2: AAF import, the video track and hardware I/O build a real Engine and drive the
# registry (the video window and lane are widgets), so they need a Qt platform plugin.
set_tests_properties(AafImportTest VideoTrackTest VideoClipsTest LegacyPatternUpgradeTest HardwareIoTest SurroundTest SurroundDownmixZeroGainTest SurroundExportTest WideDiscreteBusTest WidePinRoutingTest WidePinRoutingGuiTest SurroundDevicePathTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# VideoTrackTest's Linux/macOS allocation-failure case interposes FFmpeg entry points from
# the test executable, so its symbols must be exported - same reason plugin-loading tests carry ENABLE_EXPORTS.
set_target_properties(VideoTrackTest PROPERTIES ENABLE_EXPORTS ON)
# The MIDI surface base's engine-backed case builds a real Engine (its port
# needs the MIDI client), so it needs a Qt platform plugin even though nothing
# opens a window.
set_tests_properties(MidiSurfaceInputTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# The retrospective MIDI capture surface (owner item 14) builds a real Engine,
# a MIDI client and MidiClips and drives the registry commands, so it needs a
# Qt platform plugin even though nothing opens a window.
set_tests_properties(RetroMidiCaptureCommandsTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# The engine half of MIDI controller auto-reconnection (0.3.0 row 18) builds a
# real Engine - a MidiPort is a Model, and a model constructed with no Song
# crashes in its own constructor - so it needs a Qt platform plugin even though
# nothing opens a window.
set_tests_properties(MidiReconnectTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# Same Engine shape as MidiReconnectTest (cluster new-p12-129).
set_tests_properties(MidiReconnectFastReplugTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# The stable-id tests construct a full Engine and drive project.open/save through
# the control registry, so they need a Qt platform plugin even though nothing
# opens a window.
set_tests_properties(StableTrackIdsTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# ProjectRevIdsTest (ARCH-4 S3) is the same shape: a full Engine, save/load/save
# through Song directly, no window.
set_tests_properties(ProjectRevIdsTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# ProvenanceSectionTest (ARCH-4 S6) is the same shape: a full Engine, mutating
# commands through the registry, save/load/save through Song, no window.
set_tests_properties(ProvenanceSectionTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
set_tests_properties(ProvenanceVersionTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# ProvenanceValueShapeTest (cluster new-p20-102) is the same shape: a full Engine,
# save/load/save through Song, no window.
set_tests_properties(ProvenanceValueShapeTest PROPERTIES
	ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
IF(LMMS_HAVE_JACK)
	set_tests_properties(AudioJackPortRestartTest PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
ENDIF()
IF(LMMS_HAVE_STEM_SPLIT)
	# The controller regression exercises its progress and completion dialogs.
	set_tests_properties(StemSplitPipelineTest PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	# Q050-010: the long-source regressions read the task list and the split's dialog.
	set_tests_properties(StemSplitBackgroundTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 300)
	target_compile_definitions(StemSplitBackgroundTest PRIVATE
		LMMS_TEST_DS_FILE="${CMAKE_SOURCE_DIR}/data/samples/drumsynth/misc/verylong.ds")
	# Q050-062.2: the menu test triggers the submenu and reads the job dialogs.
	set_tests_properties(StemSplitMenuTest PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
ENDIF()
# Headless load path (task #625, SPEC A13/A15): no modal dialog may block an
# instance started with --control-socket.
#
# Each test starts the real binary under QT_QPA_PLATFORM=offscreen, drives it
# from an external client, and treats a HANG as a failure: every wait is
# bounded. Each also has an `--expect-blocked` mode that asserts the pre-fix
# defect (the startup path parked inside a modal's nested event loop), so the
# tests cannot pass by accident. Reproductions against the base commit
# 6b01b98eb are recorded in the lane's evidence.
# ---------------------------------------------------------------------------
if(PYTHON3_EXECUTABLE AND CONTROL_SUITE_AVAILABLE)
	foreach(HEADLESS_TEST
			"ControlHeadlessProjectOpen|control-headless-project-open.py|${CMAKE_SOURCE_DIR}/data/projects/tutorials/editing_note_volumes.mmp ${CMAKE_CURRENT_SOURCE_DIR}/data/error-carrying-project.mmp"
			"ControlHeadlessWorkingDirectory|control-headless-working-directory.py|"
			"ControlHeadlessNoAudioDevice|control-headless-no-audio-device.py|")
		string(REPLACE "|" ";" FIELDS "${HEADLESS_TEST}")
		list(GET FIELDS 0 TEST_NAME)
		list(GET FIELDS 1 TEST_SCRIPT)
		list(GET FIELDS 2 TEST_ARGS)
		separate_arguments(TEST_ARGS_LIST UNIX_COMMAND "${TEST_ARGS}")
		add_test(NAME ${TEST_NAME}
			COMMAND ${PYTHON3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/${TEST_SCRIPT}
				$<TARGET_FILE:zene>
				${TEST_ARGS_LIST}
		)
		set_tests_properties(${TEST_NAME} PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
			TIMEOUT 300
		)
	endforeach()
endif()

# ---------------------------------------------------------------------------
# ControlSocketPathSafety (data loss, 2026-09-12). `--control-socket <path>` used
# to UNLINK whatever was already at <path> before bind(), so pointing it at a
# project destroyed that project and said nothing (reproduced on the release
# configuration, commit ba24a9578). The test starts the real binary with the path
# already occupied - a regular file, a directory, a symlink, a stale socket - and
# asserts the typed refusal the process now writes to stderr (the surface's own
# wire shape, since an instance that refused to start has no socket to answer on),
# that the file is byte-identical afterwards, that a stale socket is still
# replaced, and that a request line over ControlServer::MaxRequestLineBytes is
# refused instead of buffering without bound.
# See docs/CONTROL-SOCKET-PATH-SAFETY.md.
# ---------------------------------------------------------------------------
if(PYTHON3_EXECUTABLE AND CONTROL_SUITE_AVAILABLE)
	add_test(NAME ControlSocketPathSafety
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-socket-path-safety.py
			$<TARGET_FILE:zene>
	)
	set_tests_properties(ControlSocketPathSafety PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)

	# The sibling case above sends an over-cap line with NO newline, which the
	# never-ended branch already refused. This pins the shape that survived: a valid
	# request padded past MaxRequestLineBytes and then TERMINATED, so the line is
	# COMPLETE when the read loop stops appending. Both transports dispatched it.
	add_test(NAME ControlOversizedRequestLine
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-oversized-request-line.py
			$<TARGET_FILE:zene>
	)
	set_tests_properties(ControlOversizedRequestLine PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
endif()

# ---------------------------------------------------------------------------
# ControlSocketEmptyPath (cluster new-p20-65, BUG 9). `--control-socket ''` was
# accepted: the option marked the whole process agent-driven
# (lmms::setAgentInstance) and the later `!controlSocket.isEmpty()` guard then
# skipped ControlServer creation, so the instance ran in agent mode with no
# socket to drive it and said nothing about it. An empty path is the option's
# MISSING value, not "no socket requested", so it is refused during argument
# parsing, with the same refusal and exit code as the sibling
# `--control-socket` that carries no argument at all.
#
# The test drives the real binary in three cases: the empty path (exit 1, the
# refusal on stderr, no crash-reporter session marker, no listening line, no
# socket file anywhere in its world), the sibling with no argument (the same
# refusal), and the same binary with a real path (still listens and writes its
# marker) - the method control that keeps case 1's silence from being a broken
# launcher. Registered like the other tests that spawn the binary; case 1's
# bound is seconds, not the 120 a healthy instance gets, because the PRE-FIX
# binary does not refuse at all and must be reported as still running.
# ---------------------------------------------------------------------------
if(PYTHON3_EXECUTABLE AND CONTROL_SUITE_AVAILABLE)
	add_test(NAME ControlSocketEmptyPath
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-socket-empty-path.py
			$<TARGET_FILE:zene>
	)
	set_tests_properties(ControlSocketEmptyPath PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
endif()

# ---------------------------------------------------------------------------
# ControlAbsentSocket (0.2.1 coverage gap 3b). The release notes claim the
# control surface's opt-in is INVISIBLE: "an instance that was not started that
# way has no socket at all". Every other test in this directory starts the binary
# WITH `--control-socket`, so nothing checked the other direction.
#
# The test starts the real binary without the flag and watches what it holds:
# /proc/<pid>/fd against /proc/net/unix answers "which AF_UNIX sockets with a
# filesystem path does this process have open right now", sampled every 20 ms for
# a window measured from a positive control (the same binary WITH the flag, whose
# time-to-socket this test records first, so the window is not a guess), plus a
# recursive S_ISSOCK scan of the instance's own directory. It then asks the
# instance to quit (SIGINT, the product's documented shutdown request for a GUI
# run) and asserts the shutdown was clean: session marker removed, no crash
# report, the product's own SIGINT exit code.
#
# Registered where the OTHER python tests that spawn the binary are registered
# (python3 AND a UNIX-like platform): the script spawns `zene`, and the tag it
# checks is platform-independent, so nothing false is claimed by its absence on
# Windows - this test simply does not run there, and docs/STATUS.md's vocabulary
# is what keeps that visible.
# ---------------------------------------------------------------------------
if(PYTHON3_EXECUTABLE AND CONTROL_SUITE_AVAILABLE)
	add_test(NAME ControlAbsentSocket
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-absent-socket.py
			$<TARGET_FILE:zene>
	)
	set_tests_properties(ControlAbsentSocket PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
		# The probe reads held AF_UNIX sockets from /proc where it exists and from
		# `lsof -a -p <pid> -U -Fn` where it does not (Darwin), and SKIPs with a
		# stated reason when a host can do neither - an empty probe is not evidence
		# that the product holds no socket. 77 is what ctest reports as Skipped;
		# without this property the skip would be reported as a failure.
		SKIP_RETURN_CODE 77
	)
endif()

# ---------------------------------------------------------------------------
# RenderSoftwareTag (0.2.1 coverage gap 3c). The release notes claim the WAV
# files this build renders carry `Zene Studio (libsndfile-…)` in their software
# tag "where they used to credit LMMS"; the only witness was a committed log of a
# render parsed by hand once (tests/integration-logs-3d/final/chunk-parse.log).
#
# This renders a short project headlessly with the real binary and reads the tag
# out of the output's LIST/INFO/ISFT chunk, with a method control (a WAV the
# script writes itself carrying the PRE-FIX tag must be parsed and REJECTED, so a
# parser that finds nothing cannot pass). LMMS_PLUGIN_DIR is passed explicitly so
# the render does not depend on the caller's environment. Gated like the other
# scripts that spawn the binary; see the script's own header for what it does NOT
# cover (the FLAC writer's twin call).
# ---------------------------------------------------------------------------
if(PYTHON3_EXECUTABLE AND CONTROL_SUITE_AVAILABLE)
	add_test(NAME RenderSoftwareTag
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/render-software-tag.py
			$<TARGET_FILE:zene>
			${CMAKE_BINARY_DIR}/plugins
			${CMAKE_SOURCE_DIR}/data/projects/tutorials/editing_note_volumes.mmp
	)
	set_tests_properties(RenderSoftwareTag PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
endif()
# ControlCommandsSnapshot - the MCP tooling spine's freshness ratchet.
#
# `tools/mcp-zene-control/zene_control/registry.py` generates the bridge's tool
# list from a live instance's `control.commands_list` AT REQUEST TIME, so a new
# command group is automatically an MCP tool with no per-feature bridge work.
# The mode with no live instance (and no cache) is served from the committed
# snapshot `zene_control/commands_snapshot.json`, and nothing enforced that the
# snapshot was fresh: tests/test_units.py asserted only that the file existed and
# held five sample ids. It had drifted to 70 commands while the registry declared
# 108 - 38 missing, every one a 0.3.0 feature - so tooling for the new work
# looked absent in exactly the mode a reader tries first.
#
# This test is that ratchet, in the ControlSessionLaunch mould: it starts
# $<TARGET_FILE:zene> with --control-socket, asks it for
# control.commands_list, loads the committed snapshot through the bridge's own
# loader (`zene_control.registry.load_bundle`) and fails on drift in EITHER
# direction, naming the ids and the exact regeneration command.
#
# IT ALSO CHECKS WHAT THE BRIDGE ACTUALLY EXPOSES, which the snapshot comparison
# alone did not (2026-09-13, 030/mcp-coverage). The registered ratchet compared
# the snapshot FILE with the binary; the bridge, with no instance running, used to
# serve its offline copies in a fixed order - cache first - so a cache written by
# an older instance shadowed a newer committed snapshot for good, and the ratchet
# stayed green while the served list was something else entirely. Measured on this
# tree (COVERAGE-MATRIX-2026-09-13.md §4.4): a 70-id 0.1.0-alpha cache left 74 ids
# of the current surface unreachable with no per-feature bridge work outstanding.
# So the test now asks `zene_control.tools.Bridge` what it would expose, in three
# modes - with the instance answering, with an empty state directory, and with a
# synthetic cache captured 2000-01-01T00:00:00Z planted in it - and fails on any
# id the DAW registers and the bridge offers no tool for, in any mode. The
# freshest readable offline copy must win (`registry.rank_offline_bundles`), and
# the stale-cache mode is the guard on that rule.
#
# Registered on the same gate as every other Python control-surface test here:
# python3 AND CONTROL_SUITE_AVAILABLE (POSIX only). Its live half starts a real
# `zene` and drives it over the AF_UNIX control socket, which the server does not
# carry on Windows - ControlServer::listen's !Q_OS_UNIX branches refuse, and
# Client::onNewConnection returns before accept() - so on Windows there is no
# socket for this test to compare against. It was the one test of the family left
# out of that gate, and run #34802239065 showed the cost: msvc-x64 failed it in
# 2.58 s with FileNotFoundError [WinError 3] from the harness's POSIX temp path
# (control_socket_harness.py: tempfile.mkdtemp(prefix="zctl-run-", dir="/tmp")),
# which names a harness path and not the platform fact this comment records. The
# Windows refusal path stays covered by the unit tests that need no socket, and
# POSIX coverage is unchanged. It is still SKIPPED (exit 77 -> ctest "Skipped",
# never "Passed") when the bridge package itself cannot be imported, so it can
# never pass by doing nothing. There is no WANT_* option that gates the bridge: it
# is Python under tools/, not a build target.
#
# The options that move a whole command group at compile time are passed in
# as prefixes, so a non-release configuration is compared against the ids it could
# actually register instead of being failed for the options it chose:
# ZENE_TELEMETRY=OFF drops telemetry.* (`--compiled-out`, because the snapshot
# was captured from the release configuration, which has it), and WANT_WASM=ON
# with the wasmtime C API on the find path ADDS the wasm.* group (item #614) -
# eight ids the release snapshot
# cannot carry, because the snapshot is one file and a configuration is not, so
# that one is `--compiled-in`. Every flag is checked in BOTH directions - a prefix
# declared compiled out that the binary DOES register is a failure, and one
# declared compiled in that the binary does NOT register (or that the snapshot
# already carries) is a failure too - so no flag can become a blindfold.
# TELEMETRY defaults ON (the configuration the snapshot was captured from);
# WANT_WASM defaults ON but degrades to OFF without the wasmtime C
# API, which is every CI job, so on a default build the sandbox's ids are absent
# on both sides and this test compares the release surface in full.
# ---------------------------------------------------------------------------
if(PYTHON3_EXECUTABLE AND CONTROL_SUITE_AVAILABLE)
	set(ZENE_SNAPSHOT_COMPILED_OUT "")
	if(NOT ZENE_TELEMETRY_ENABLED)
		list(APPEND ZENE_SNAPSHOT_COMPILED_OUT --compiled-out telemetry.)
	endif()
	# The stem.* group (feature row 26, board task #653): since owner decision 14
	# WANT_STEM_SPLIT defaults ON, so its seven ids ARE the release surface and the
	# snapshot carries them. It moved from --compiled-in to telemetry's direction:
	# only a build configured with it OFF is excused, and the same two-way check
	# fails such a build if it registers stem.* anyway.
	if(NOT LMMS_HAVE_STEM_SPLIT)
		list(APPEND ZENE_SNAPSHOT_COMPILED_OUT --compiled-out stem.)
	endif()
	set(ZENE_SNAPSHOT_COMPILED_IN "")
	if(WANT_WASM)
		list(APPEND ZENE_SNAPSHOT_COMPILED_IN --compiled-in wasm.)
	endif()
	add_test(NAME ControlCommandsSnapshot
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-commands-snapshot.py
			$<TARGET_FILE:zene>
			${ZENE_SNAPSHOT_COMPILED_OUT}
			${ZENE_SNAPSHOT_COMPILED_IN}
	)
	set_tests_properties(ControlCommandsSnapshot PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
		SKIP_RETURN_CODE 77
	)
	# mmpz-git depth (feature row 42, task #612): the Python test suite for the
	# merge driver, diff, conflict reporter and audible-diff CLI.  It needs no
	# running instance: it operates on project files directly.  The binary-
	# dependent classes (BinarySafety, AudibleDiffBinary) skip when build/zene
	# is absent, exactly as the pre-existing Qt6 test skips without scratch/qtsave2.
	# Keep the tools ratchet beside the merge-driver behavior suite. This invokes
	# the unchanged gate in CI check mode; it never rewrites a baseline.
	add_test(NAME MmpzGitToolsComplexity
		COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/complexity-gate.sh --scope tools --check)
	set_tests_properties(MmpzGitToolsComplexity PROPERTIES TIMEOUT 120)
	add_test(NAME MmpzGitMergeTest
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_SOURCE_DIR}/tools/mmpz-git/tests/test_mmpz_git.py -v
			Merge MergeDepth MusicalPresentation LargeAssets GitDriverFlow)
	set_tests_properties(MmpzGitMergeTest PROPERTIES TIMEOUT 180)
	add_test(NAME MmpzGitDepthTest
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_SOURCE_DIR}/tools/mmpz-git/tests/test_mmpz_git.py -v)
	# TIMEOUT 1800, not the 300 it carried (030/wplat-arm64, 2026-09-17): 300 was an x86
	# number.  The suite drives the DAW SEVEN times - 2 `_loads` renders, 2 x 2 audible-diff
	# renders (render_mix, and render_tracks, are one invocation per project) and the render
	# recipe's 1 - and on the linux-arm64 runner each render costs ~45 s (a full
	# Engine::init plus the audio, docs/RENDER-CHILD-WAIT.md): run 35126160372 measured the
	# five DAW-driving tests at 90/88/45/45 s, the fifth still running when the 300.03 s
	# bound hit, while linux-x86_64 passes the whole suite in 139.41 s.  The number is sized
	# so this backstop cannot pre-empt an internal bound: 7 bounded DAW calls x the suite's
	# own declared 180 s per-render budget = 1260 s, plus the suite's non-DAW work (measured
	# 85.3 s here; allow 3x on the slow runner) = ~1520 s.  Every DAW-driving call inside the
	# suite carries its own subprocess bound, so a hang fails THERE, named, and this TIMEOUT
	# is the backstop for a hang outside those calls only.
	set_tests_properties(MmpzGitDepthTest PROPERTIES
		TIMEOUT 1800
	)
	# The stock-zlib deflate the container round trip depends on (tools/mmpz-git/
	# zdeflate.py, 2026-12-06): a zlib-ng Python (CachyOS, Fedora, openSUSE) deflates
	# the same XML to different bytes, which failed MmpzGitDepthTest's byte-identical
	# round trip on every shipped demo.  Port vs the 38 fixtures, vs stock zlib 1.3.2
	# known answers (stored / fixed / overflow-repair / window-slide paths), and a real
	# `git` commit -> delete -> checkout through the installed clean/smudge filter.
	# Measured ~14 s on a zlib-ng host (pure-Python path), ~7 s on stock zlib.
	add_test(NAME MmpzGitDeflateTest
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_SOURCE_DIR}/tools/mmpz-git/tests/test_zdeflate.py -v)
	set_tests_properties(MmpzGitDeflateTest PROPERTIES TIMEOUT 300)
else()
	message(STATUS "python3 not found: ControlCommandsSnapshot is not registered")
endif()

# ---------------------------------------------------------------------------
# MmpzV2CliRefusal (ARCH-4 S2c part 2): the `.mmpz` command-line verbs tell the
# two container formats apart by CONTENT and REFUSE a v2 container BY NAME.
#
# Registered wherever python3 exists, unlike the control-surface suite above it:
# `--dump` and `--compress` are verbs of the binary itself, they return before
# the engine comes up and they carry no AF_UNIX assumption, so there is no
# platform on which this check has to be absent. The defects it pins were
# MEASURED on this branch with a hand-built v2 container: `--dump` wrote one byte
# of stdout - a bare newline - and returned EXIT_SUCCESS, so a script reading it
# got an empty document and a zero exit; `--compress` wrapped the container's ZIP
# inside v1's qCompress frame, producing a file neither format reads back. Both
# were silent, and the second is a WRITER that loses the container it was given.
# ---------------------------------------------------------------------------
if(PYTHON3_EXECUTABLE AND TARGET zene)
	add_test(NAME MmpzV2CliRefusal
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/mmpz-v2-container-refusal.py
			$<TARGET_FILE:zene>
	)
	set_tests_properties(MmpzV2CliRefusal PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
endif()

# ---------------------------------------------------------------------------
# ControlHeadlessSocket (cluster 502): `--control-socket` with no display
# available (DISPLAY/WAYLAND_DISPLAY unset, no displayless Qt platform
# named) starts a core-only instance and serves the socket, instead of
# constructing the GUI -- QApplication on xcb/wayland aborts before the
# socket option is parsed, so the socket never becomes usable. The script
# strips the display hints from the child's environment itself, so it
# carries no ENVIRONMENT property; the two guard scenarios (offscreen by
# environment, offscreen by -platform) prove an explicit displayless
# platform still starts the GUI. Linux only: the decision reads
# X11/Wayland environment, which Windows/macOS GUI platforms do not have.
# ---------------------------------------------------------------------------
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND PYTHON3_EXECUTABLE AND TARGET zene)
	add_test(NAME ControlHeadlessSocket
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-headless-socket.py
			$<TARGET_FILE:zene>
	)
	set_tests_properties(ControlHeadlessSocket PROPERTIES
		TIMEOUT 600
	)
endif()

# ---------------------------------------------------------------------------
# The zene::api boundary's proof (ARCH-2, board card #672). The boundary target
# (src/CMakeLists.txt: zene_api) makes a widget include in the registry a compile
# error; this test re-measures the same property on the artifacts the build just
# produced, so a regression that PASSES the build - Qt6::Widgets linked back onto
# the target, the module-qualified include form, a widget symbol entering
# through an include that stays - fails here, in the test step. Every check
# carries a liveness control: the same measurement on src/gui/MainWindow.cpp,
# which must show widget reachability, so no check can pass vacuously.
if(PYTHON3_EXECUTABLE AND TARGET zene_api)
	add_test(NAME ZeneApiBoundary
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/zene-api-boundary.py
			--build-dir ${CMAKE_BINARY_DIR}
			--object-dir ${CMAKE_BINARY_DIR}/src/CMakeFiles/zene_api.dir
			--source-list ${CMAKE_BINARY_DIR}/zene-api-sources.txt
			--control-source ${CMAKE_SOURCE_DIR}/src/gui/MainWindow.cpp
			# The object suffix is the toolchain's own (.obj under MSVC and MSYS2 CLANGARM64 - hosted
			# windows-arm64, run 36747963198, found no MainWindow.cpp.o), not a spelling of ours.
			--control-object ${CMAKE_BINARY_DIR}/src/CMakeFiles/lmmsobjs.dir/gui/MainWindow.cpp${CMAKE_CXX_OUTPUT_EXTENSION}
	)
	set_tests_properties(ZeneApiBoundary PROPERTIES
		TIMEOUT 600
	)
else()
	message(STATUS "python3 not found: ZeneApiBoundary is not registered")
endif()
# ---------------------------------------------------------------------------
# The bridge's GROUP COVERAGE, driven rather than listed:
# tests/control-mcp-group-coverage.py starts this build's binary, opens a real MCP
# stdio session to tools/mcp-zene-control/server.py over its control socket, and
# drives one command from EACH of the ten command groups feature-list row 49
# measured as having no MCP tool (browser, comp, export, link, modulator, rack,
# session, telemetry, warp, wasm). It also asserts the stale-offline-list flag
# fires exactly when the live and offline id sets differ, so a staleness report
# that cannot be wrong in either direction is checked in both.
#
# The three compile-time options that move a whole group are passed in the same
# way ControlCommandsSnapshot passes them - a group this configuration does NOT
# compile in is excused, and every flag is checked in BOTH directions (a prefix
# declared compiled out that the binary DOES register is a failure, so no flag
# can become a blindfold):
#   - WANT_WASM=ON with the wasmtime C API on the find path adds wasm.* (item
#     #614). Anywhere the sandbox degrades to OFF, wasm. is declared compiled
#     out; a wasm-enabled build gets no flag and must drive the group for real.
#     The bridge's own half of that case is
#     tools/mcp-zene-control/tests/test_declared_surface.py.
#   - ZENE_TELEMETRY=OFF drops telemetry.* (it defaults ON); the session.*
#     group is native engine code since ARCH-4 S10 and is never compiled out.
#
# SKIPPED (exit 77 -> ctest "Skipped", never "Passed") when no interpreter with
# the `mcp` distribution can be found: the bridge's stdio server is the thing
# being driven, so without it this check cannot look at anything.
# ---------------------------------------------------------------------------
if(PYTHON3_EXECUTABLE)
	set(ZENE_MCP_COMPILED_OUT "")
	if(NOT ZENE_TELEMETRY_ENABLED)
		list(APPEND ZENE_MCP_COMPILED_OUT --compiled-out telemetry.)
	endif()
	if(NOT WANT_WASM)
		list(APPEND ZENE_MCP_COMPILED_OUT --compiled-out wasm.)
	endif()
	add_test(NAME ControlMcpGroupCoverage
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-mcp-group-coverage.py
			$<TARGET_FILE:zene>
			${ZENE_MCP_COMPILED_OUT}
	)
	set_tests_properties(ControlMcpGroupCoverage PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
		SKIP_RETURN_CODE 77
	)
else()
	message(STATUS "python3 not found: ControlMcpGroupCoverage is not registered")
endif()

# Q050-495 (L04): the video lane's "Extract Audio from Clip" entry in the REAL application -
# video.extract_audio in its background mode (the call the menu item makes), the video_audio
# task in the task area, the sound on a new audio track at the clip's offset, one undo step,
# and a window.screenshot of the landed track. Skipped (77) without the ffmpeg program or
# in a build without FFmpeg.
if(PYTHON3_EXECUTABLE AND CONTROL_SUITE_AVAILABLE)
	add_test(NAME ControlVideoExtractAudioGui
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/control-video-extract-audio-gui.py $<TARGET_FILE:zene>)
	set_tests_properties(ControlVideoExtractAudioGui PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
		SKIP_RETURN_CODE 77
	)
endif()

# Q050-180.1 (L04): several positioned video clips driven through a REAL MCP stdio session - add two
# clips, move one by id, undo/redo, save/new/open readback, render a range spanning both. Skipped (77)
# without the ffmpeg program, without an interpreter carrying `mcp`, or in a build without FFmpeg.
if(PYTHON3_EXECUTABLE AND CONTROL_SUITE_AVAILABLE)
	add_test(NAME ControlVideoClipsMcp
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/control-video-clips-mcp.py $<TARGET_FILE:zene>)
	set_tests_properties(ControlVideoClipsMcp PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
		SKIP_RETURN_CODE 77
	)
endif()

# board card #708: the livecode.* transcript - the registered proof that a
# script scheduled ONCE edits a mixer value on every bar with no re-trigger,
# that the EXPLICIT v0 trigger still runs an existing-shape script unchanged,
# and that a runaway hits its typed instruction budget while the audio keeps
# running. This is this lane's own block, appended as a whole: the named
# insertion anchor for this file (the ScriptEngineTest entry in set(LMMS_TESTS)
# above) cannot hold an add_test() call.
# AF_UNIX clients: registered where the control suite is (see CONTROL_SUITE_AVAILABLE).
if(PYTHON3_EXECUTABLE AND CONTROL_SUITE_AVAILABLE)
	# Q050-334.1: ordered, bounded project-change events over a real socket (includes one idle-timeout wait).
	add_test(NAME ControlProjectEvents
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-project-events.py
			$<TARGET_FILE:zene>
	)
	set_tests_properties(ControlProjectEvents PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
	set_tests_properties(ControlEventHubTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	add_test(NAME ControlLivecodeCommands
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-livecode-commands.py
			$<TARGET_FILE:zene>
			${CMAKE_SOURCE_DIR}/data/scripts/create-pattern.lua
	)
	set_tests_properties(ControlLivecodeCommands PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 600
	)
	# The grid test opens no audio device but builds a QApplication: offscreen,
	# the same property the engine QTests carry.
	set_tests_properties(ScriptClockTest PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
	)
	set_tests_properties(ScriptClockPollBudgetTest PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
	)
else()
	message(STATUS "python3 not found: ControlLivecodeCommands is not registered")
endif()

# Q050-334.2: the public TypeScript session SDK (tools/zene-session-sdk). ControlSessionSdk runs the SDK's own
# integration test and its usage example against a real zene (connect, read, edit, event, unsubscribe, recovery after
# overflow and after a dropped connection); it needs a node that strips types (>= 22.6, else Skipped 77). The
# typecheck uses the package's pinned compiler from `npm ci` in that directory (or $ZENE_TSC); without one it reports
# Skipped (77) rather than passing. Registered only where a node exists: a test that cannot run is not one that passed.
find_program(NODE_EXECUTABLE NAMES node node.exe)
if(PYTHON3_EXECUTABLE AND NODE_EXECUTABLE)
	add_test(NAME ZeneSessionSdkTypecheck
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/session-sdk-typecheck.py
			${NODE_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/zene-session-sdk)
	set_tests_properties(ZeneSessionSdkTypecheck PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
	if(CONTROL_SUITE_AVAILABLE)
		add_test(NAME ControlSessionSdk
			COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/control-session-sdk.py
				$<TARGET_FILE:zene> ${NODE_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/zene-session-sdk)
		set_tests_properties(ControlSessionSdk PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
			TIMEOUT 400
			SKIP_RETURN_CODE 77
		)
	endif()
	# Q050-334.2: ControlSessionSdkPipeSmoke drives the SDK over its named-pipe path, which is Windows-only.
	# The AF_UNIX half cannot run it (the pipe path is not a socket), so it is registered on WIN32 alone.
	IF(WIN32)
		add_test(NAME ControlSessionSdkPipeSmoke
			COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/session-sdk-pipe-smoke.py
				$<TARGET_FILE:zene> ${NODE_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/zene-session-sdk)
		set_tests_properties(ControlSessionSdkPipeSmoke PROPERTIES
			ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
			TIMEOUT 600
			SKIP_RETURN_CODE 77
		)
	ENDIF()
else()
	message(STATUS "node or python3 not found: ZeneSessionSdkTypecheck and ControlSessionSdk are not registered")
endif()

# BUG-CTL-2 / BUG-SRV-1 / BUG-SRV-2 (lane bugs/hunt-2026-09-24): the control
# surface's own input validation and connection bounds, driven over
# --control-socket against the real binary. Four cases, each the regression test
# for one fix, each measured on the wire because that is where the defect was:
#   * BUG-CTL-2 (src/core/ControlDeviceSupport.cpp) - a channel target that is not
#     ch-<index> is invalid_args; a well-formed but absent one stays not_found.
#     Driven through two channel-targeting commands (plugin.param_get, chain.save)
#     that resolve the target before they touch a device.
#   * BUG-SRV-1 (src/core/ControlServer.cpp) - a request `id` that is not a finite
#     signed 32-bit integer is refused invalid_args and the instance serves on.
#   * BUG-SRV-2 - past MaxClients (64) the excess peers are closed at once rather
#     than left in the listener backlog, and a request line carries an absolute
#     30 s deadline that a partial read does NOT extend while a completed exchange
#     does. The deadline case costs ~35 s of wall clock: the product has no
#     shortened override, so expiry is observed by waiting for it.
# It needs no plugin module (every refusal under test happens before a device is
# touched), and it starts the REAL binary, so nothing it writes escapes the
# instance's own temp HOME. This is this lane's own block, appended as a whole.
# AF_UNIX clients: registered where the control suite is (see CONTROL_SUITE_AVAILABLE).
if(PYTHON3_EXECUTABLE AND CONTROL_SUITE_AVAILABLE)
	add_test(NAME ControlSurfaceHardening
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-surface-hardening.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlSurfaceHardening PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
else()
	message(STATUS "python3 not found: ControlSurfaceHardening is not registered")
endif()

# One published figure (040/m1-contract, relief plan R6.5): every document that claims the CURRENT
# command-surface figure marks it <!-- canary -->N ids / M groups<!-- /canary -->, and this checks
# each against the committed snapshot. tests/doc-figures.txt lists the docs that must carry one.
if(PYTHON3_EXECUTABLE)
	add_test(NAME DocFiguresGate
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/doc-figures-gate.py)
endif()

# Q050-356: docs/MIDI-INPUT-SUPPORT.md must keep the UMP position (not yet supported, scope not defined)
# and every path:line citation in it must still resolve.
if(PYTHON3_EXECUTABLE)
	add_test(NAME MidiInputSupportDoc
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/midi-input-support-doc-check.py
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
endif()

# Q050-308 (R-workflow-117): the MIDI Clock docs must describe BOTH routes to source_port and
# drift_bound_ms - Edit > MIDI Clock > Clock Source, and Project tools > Sync > Follow MIDI Clock...
# (the clock.slave_set form) - and no current page may still call either field socket-only. The gate
# reads the two GUI files, the schema, the committed snapshot and the docs/manual; file reads only, so
# it needs no binary. MidiClockDocsGateSelfTest is the gate's own red/green control: the stale
# sentence back, the Sync route dropped, a drift bound that disagrees with the schema, or a manual
# that stopped naming the form must each fail the gate.
if(PYTHON3_EXECUTABLE)
	add_test(NAME MidiClockDocsGate
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/midi-clock-docs-gate.py)
	add_test(NAME MidiClockDocsGateSelfTest
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/midi-clock-docs-gate.py
			--self-test)
endif()

# Q050-014 (R-instruments-11 / -26 / R-ui-19): the docs must keep format LOADING apart from tested
# third-party compatibility (a Kontakt library is the external, unverified case) and must name the
# Plug-in Modules list as the GUI location for per-file scan status and quarantine controls. The gate
# reads the docs, the GUI code that defines that list and the committed command snapshot; file reads
# only, so it needs no binary. It scopes each advertised Linux format to the README plug-in-formats
# paragraph and the KNOWN-LIMITATIONS Linux section (not a document-wide substring) and checks that
# the mapped loader source registers the format. PluginFormatsDocsGateSelfTest is the gate's own
# red/green control: a format dropped from a scoped list, other mentions intact, must fail the gate.
if(PYTHON3_EXECUTABLE)
	add_test(NAME PluginFormatsDocsGate
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/plugin-formats-docs-gate.py)
	add_test(NAME PluginFormatsDocsGateSelfTest
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/plugin-formats-docs-gate.py
			--self-test)
	# Q050-344 (R-editing-41 / R-workflow-118): ARA/Melodyne deferral docs gate. The ARA2 and
	# Melodyne-style editing items are DEFERRED, not a 0.5.0 lane; the gate reads KNOWN-LIMITATIONS,
	# the FEATURE-LIST deferral paragraph, the public docs and the command snapshot (file reads only).
	# AraDeferralDocsSelfTest is the gate's own red/green control (synthetic fixture, one mutation per case).
	add_test(NAME AraDeferralDocs
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/ara-deferral-docs-gate.py
			--root ${CMAKE_SOURCE_DIR})
	add_test(NAME AraDeferralDocsSelfTest
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/ara-deferral-docs-gate.py
			--self-test)
	# Q050-484: sfizz's render callback runs no file-pool garbage collection (the symbol table of the built library says so).
	if(TARGET sfzplayer_sfizz AND NOT MSVC)
		add_custom_target(SfzRenderThreadGateDeps)
		add_dependencies(SfzRenderThreadGateDeps sfzplayer_sfizz)
		add_test(NAME SfzRenderThreadGate
			COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/sfz-render-thread-gate.py $<TARGET_FILE:sfzplayer_sfizz>)
		set_tests_properties(SfzRenderThreadGate PROPERTIES SKIP_RETURN_CODE 77)
	endif()

	# Q050-071: the published third-party compatibility page is what was measured - subjects pinned by package and file
	# hash, one row per subject, four distinct outcomes, third-party rows apart from the in-tree fixtures, the page
	# rendered from the results byte for byte. File reads only. The self-test is its red control.
	add_test(NAME PluginCompatMatrixGate
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/plugin-compat-matrix-gate.py --root ${CMAKE_SOURCE_DIR})
	add_test(NAME PluginCompatMatrixGateSelfTest
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/plugin-compat-matrix-gate.py --root ${CMAKE_SOURCE_DIR}
			--self-test)
endif()

# Q050-145: the README's no-tier / no-activation statement stays verifiable - the gate
# repeats the wording checks the section claims (GPL cited as the licence that permits
# charging, the no-tier claim grounded in the search of the product-owned sources and
# the distribution facts, no --version policy promise, announcement channel named) and
# reruns the narrow product-licensing source search with the documented exclusions.
if(PYTHON3_EXECUTABLE)
	add_test(NAME DocPricingModelGate
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/doc-pricing-model-gate.py)
endif()

# Q050-035 (R-platform-26): the docs must agree with the build that offline HTDemucs stem
# separation is built in, local and ON by default. tests/KNOWN-LIMITATIONS.md used to say the
# feature was compiled out; this reads the CMake default, the release-honesty manifest row and
# the user-facing docs and fails on any stale "compiled out"/"OFF" claim. File reads only.
if(PYTHON3_EXECUTABLE)
	add_test(NAME StemAvailabilityDocsGate
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/stem-availability-docs-gate.py)
endif()

# Q050-148 (docs lane): the warp docs must keep stating the three warp.stretch modes -
# the pitch-moving resample default beside the pitch-preserving preserve_pitch/rubberband -
# with the per-algorithm caveats and the runnable reviewer example, and must not bring the
# old "pitch-preserving stretch is not built" blanket claims back as current statements.
# Offline (reads docs and the transcript script; no binary, no socket).
if(PYTHON3_EXECUTABLE)
	add_test(NAME WarpDocsAgree
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/warp-docs-agree.py)
endif()

# Q050-362 (docs lane): the automation docs must say which clips are sample-accurate - a
# Linear/CubicHermite clip ramps per sample by default, a Discrete clip keeps its step,
# CubicHermite is approximated per tick, each per-block ramp holds 32 knots with the surplus
# refused and counted, and a clip in a pattern is sample-accurate too (cluster 4483). The old
# "Automation is not sample-accurate" blanket line may survive only as a dated record.
# AutomationDocsAgreeSelfTest is the gate's own red/green control: the blanket line back, the
# 32-knot or pattern-clip sample sentence dropped, feature row 9 back at "to build", the manual
# paragraph gone, or the dated superseded marker removed must each fail the gate.
if(PYTHON3_EXECUTABLE)
	add_test(NAME AutomationDocsAgree
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/automation-docs-agree.py)
	add_test(NAME AutomationDocsAgreeSelfTest
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/automation-docs-agree.py
			--self-test)
endif()

# Q050-336 (docs lane): the capture docs must agree with AudioAlsa and the record commands. The
# ALSA backend HAS a capture thread (openCapture/captureLoop, snd_pcm_readi, publishCaptured into
# AudioInputPath), the bounds are AudioInputPath::MaxChannels (128 capture channels) and
# MultiTrackRecorder::MaxRoutes (64 record routes), and JACK's capture is stated separately. The
# gate reads those code constants, the record.input_set/arm_track/input_get_state sources and the
# pages, so a moved constant or a reverted sentence fails. AlsaCaptureDocsSelfTest is the gate's
# own red/green control: the old claim back, the sentence or command dropped, a bound drifted,
# the JACK case merged, the dated correction removed, or a code anchor renamed each fail it.
if(PYTHON3_EXECUTABLE)
	add_test(NAME AlsaCaptureDocs
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/alsa-capture-docs-agree.py
			--root ${CMAKE_SOURCE_DIR})
	add_test(NAME AlsaCaptureDocsSelfTest
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/alsa-capture-docs-agree.py
			--self-test)
endif()

# 0.5.0 F1 (MX-040/041/036/061): hardware outputs, interface channels, cue mixes and the hardware
# insert ping driven end to end on a 4-output Dummy whose loopback carries outputs 3/4.
if(PYTHON3_EXECUTABLE)
	add_test(NAME ControlHardwareIo
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-hardware-io.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlHardwareIo PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
endif()

# Q050-089.2: render.realtime through a hardware insert on the Dummy loopback (a box on the cable halves the level),
# against render.render's dry offline file; refusals for a pair the device cannot carry and for a device with no input.
if(PYTHON3_EXECUTABLE)
	add_test(NAME ControlRealtimeExport
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-realtime-export.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlRealtimeExport PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
	)
endif()

# 0.5.0 F6 (WF-050/WF-052): two real instances on 127.0.0.1 - host, a local invite, join, edits both
# ways, an undo re-sync and a refused viewer. Exits 77 (skipped) where the TLS-PSK backend is missing.
target_compile_definitions(CollabTransportTest PRIVATE
	COLLAB_HOST_SOURCE_PATH="${CMAKE_SOURCE_DIR}/src/core/CollabHost.cpp"
	COLLAB_SESSION_SYNC_SOURCE_PATH="${CMAKE_SOURCE_DIR}/src/core/CollabSessionSync.cpp")
if(PYTHON3_EXECUTABLE AND ZENE_HAVE_COLLAB)
	set_tests_properties(CollabPolicyTest CollabTransportTest PortMappingCodecTest PortMappingOrchestratorTest UpnpMapperFakeRouterTest PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
	add_test(NAME ControlCollab
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/control-collab.py
			$<TARGET_FILE:zene>)
	set_tests_properties(ControlCollab PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 300
		RUN_SERIAL TRUE
		SKIP_RETURN_CODE 77
	)
endif()

# LADSPA channel-count regression: the module's port names are positional and
# its control input includes "Input" to ensure only audio ports count.
set(LADSPA_CHANNEL_FIXTURE_DIR "${CMAKE_CURRENT_BINARY_DIR}/ladspa-channel-fixture")
add_library(ladspa_channel_count_fixture MODULE src/plugins/LadspaChannelCountFixture.cpp)
target_include_directories(ladspa_channel_count_fixture PRIVATE "${CMAKE_SOURCE_DIR}/include")
target_compile_features(ladspa_channel_count_fixture PRIVATE cxx_std_20)
if(MSVC)
	target_link_options(ladspa_channel_count_fixture PRIVATE /EXPORT:ladspa_descriptor)
endif()
set_target_properties(ladspa_channel_count_fixture PROPERTIES
	LIBRARY_OUTPUT_DIRECTORY "${LADSPA_CHANNEL_FIXTURE_DIR}"
	RUNTIME_OUTPUT_DIRECTORY "${LADSPA_CHANNEL_FIXTURE_DIR}"
)
target_compile_definitions(LadspaChannelCountsTest PRIVATE
	LADSPA_CHANNEL_FIXTURE_PATH="$<TARGET_FILE:ladspa_channel_count_fixture>"
)
add_dependencies(LadspaChannelCountsTest ladspa_channel_count_fixture)
# Cluster new-p9-213: the same fixture also hosts the mono-in/stereo-out layout
# the LADSPA effect wrapper must refuse. PluginPortsMigrationTest constructs the
# real migrated effect, so it needs the fixture on its LADSPA search path.
target_compile_definitions(PluginPortsMigrationTest PRIVATE
	"PART_C_CHANNEL_LADSPA_MODULE=\"$<TARGET_FILE:ladspa_channel_count_fixture>\""
)
add_dependencies(PluginPortsMigrationTest ladspa_channel_count_fixture)

# PluginPortsMigrationTest's gig allocation probe needs the POSIX allocator hook,
# so mingw64 (no Q_OS_UNIX) compiles its caller out; an unguarded helper is then
# -Werror=unused-function and stops the hosted build (cluster ci-3eb9bda8aa6785a3-port).
# Compile the real translation unit without the hook on every host. Built with the
# tests: no link, no test registration.
add_library(PluginPortsMigrationNoPosixHookCompileCheck OBJECT src/plugins/PluginPortsMigrationTest.cpp)
target_include_directories(PluginPortsMigrationNoPosixHookCompileCheck PRIVATE
	$<TARGET_PROPERTY:PluginPortsMigrationTest,INCLUDE_DIRECTORIES>)
target_link_libraries(PluginPortsMigrationNoPosixHookCompileCheck PRIVATE
	${QT_LIBRARIES} ${QT_QTTEST_LIBRARY})
target_compile_features(PluginPortsMigrationNoPosixHookCompileCheck PRIVATE cxx_std_20)
target_compile_definitions(PluginPortsMigrationNoPosixHookCompileCheck PRIVATE
	$<TARGET_PROPERTY:PluginPortsMigrationTest,COMPILE_DEFINITIONS>
	PLUGIN_PORTS_TEST_NO_POSIX_ALLOCATOR_HOOK)

# The NAM engine's local CTest registrations live with its headless harness.
# Mirror those cases here so ctest launched from build/tests discovers them.
get_property(NAM_LOADER_TEST_CASES GLOBAL PROPERTY ZENE_NAM_LOADER_TEST_CASES)
if(TARGET nam_harness AND NAM_LOADER_TEST_CASES)
	foreach(NAM_LOADER_TEST_CASE IN LISTS NAM_LOADER_TEST_CASES)
		add_test(NAME "NamLoaderTest_${NAM_LOADER_TEST_CASE}"
			COMMAND $<TARGET_FILE:nam_harness> --test-loader-config "${NAM_LOADER_TEST_CASE}")
	endforeach()
endif()

# The WAV-run diagnostic must compare the model rate with the WAV's own rate.
if(TARGET nam_harness AND PYTHON3_EXECUTABLE)
	add_test(NAME NeuralAmpWavRunSampleRateWarning
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/neuralamp-wav-run-sample-rate-warning.py
			$<TARGET_FILE:nam_harness>)
	set_tests_properties(NeuralAmpWavRunSampleRateWarning PROPERTIES TIMEOUT 30)
endif()

# Q050-024: LinkAudioStreamTest runs Ableton Link (confined to loopback, but it still binds the
# group port 20808 on lo), so it must not overlap a test that multicasts on 224.76.78.75:20808.
set_tests_properties(LinkAudioStreamTest PROPERTIES RUN_SERIAL TRUE)
# BUG new-p9-315: exercise the NAM harness's generated-signal and WAV rate
# validation through its command line using a small deterministic model fixture.
if(PYTHON3_EXECUTABLE AND TARGET nam_harness)
	add_test(NAME NeuralAmpHarnessRateValidation
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_SOURCE_DIR}/plugins/NeuralAmp/tests/nam_harness_rate_test.py
			$<TARGET_FILE:nam_harness>)
	set_tests_properties(NeuralAmpHarnessRateValidation PROPERTIES TIMEOUT 60)
endif()

# Regression for the NeuralAmp harness's generated-run block-count overflow.
# The test drives the separately built, headless harness with a minimal valid
# .nam model, an oversized block count and the counts around it. The test
# executable depends on the nam_harness target on purpose: building the test
# then always rebuilds the harness it exercises, so the harness under test can
# never be a stale binary that hides a change in its own source.
#
# The source file is named after the test (not "<name>Test.cpp") so that the
# file name, the target and the ctest name are one thing.
if(TARGET nam_harness)
	add_executable(NeuralAmpHarnessBlockCount src/plugins/NeuralAmpHarnessBlockCount.cpp)
	add_test(NAME NeuralAmpHarnessBlockCount COMMAND NeuralAmpHarnessBlockCount)
	target_compile_features(NeuralAmpHarnessBlockCount PRIVATE cxx_std_20)
	target_link_libraries(NeuralAmpHarnessBlockCount PRIVATE ${QT_LIBRARIES} ${QT_QTTEST_LIBRARY})
	target_compile_definitions(NeuralAmpHarnessBlockCount PRIVATE
		"NAM_HARNESS_EXECUTABLE=\"$<TARGET_FILE:nam_harness>\"")
	add_dependencies(NeuralAmpHarnessBlockCount nam_harness)
	set_tests_properties(NeuralAmpHarnessBlockCount PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 60)
endif()

# Regression for the NeuralAmp harness's CPU spec gate (cluster new-p18-62). The
# harness prints the gate as a required check ("(b) cpu spec gate ... PASS|FAIL")
# and documents exit 0 as "all checks passed", but a run that missed the budget
# still returned 0 while its own report said the gate failed.
# cpuSpecGateFailureFailsTheRun drives the spec's default 5 % gate with a fixture
# that passes (a) and (c); injectedBudgetFailureFailsTheRun and
# metBudgetKeepsTheExitStatusClean inject the budget with --cpu-gate, so the
# verdict they assert never depends on the measured cost of the machine.
if(TARGET nam_harness)
	add_executable(NeuralAmpHarnessCpuGate src/plugins/NeuralAmpHarnessCpuGate.cpp)
	add_test(NAME NeuralAmpHarnessCpuGate COMMAND NeuralAmpHarnessCpuGate)
	target_compile_features(NeuralAmpHarnessCpuGate PRIVATE cxx_std_20)
	target_link_libraries(NeuralAmpHarnessCpuGate PRIVATE ${QT_LIBRARIES} ${QT_QTTEST_LIBRARY})
	target_compile_definitions(NeuralAmpHarnessCpuGate PRIVATE
		"NAM_HARNESS_EXECUTABLE=\"$<TARGET_FILE:nam_harness>\"")
	add_dependencies(NeuralAmpHarnessCpuGate nam_harness)
	set_tests_properties(NeuralAmpHarnessCpuGate PROPERTIES
		ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
		TIMEOUT 120)
endif()

# Q050-054.1: both construct the real Engine (the second the real application) and need a Qt platform plug-in.
set_tests_properties(MidiTakeRecordTest MidiTakeMenuTest MidiCompLaneGuiTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
# new-p14-239: constructs the real Engine like MidiTakeRecordTest.
set_tests_properties(MidiTakeReplaceCostTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Qt 5 signal-overload portability (cluster ci-632a20737fe640fa, 2026-11-13). Qt 5 declares
# QSpinBox::valueChanged twice (int and QString) and Qt 6 only once, so a bare
# `&QSpinBox::valueChanged` was an unresolved overload on the hosted linux-x86_64 job
# (src/gui/FollowActionEditor.cpp:207) while every Qt 6 host here compiled it. The check
# scans every tracked first-party source, runs its own red/green fixtures, and - where a
# Qt 5 development tree is present - compiles the known-bad and known-good takes. It is
# registered wherever a python3 is, so the regression is red on the Qt 6 hosts too.
if(PYTHON3_EXECUTABLE)
	add_test(NAME Qt5SignalOverloadCheck
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/qt5-signal-overload-check.py
			--root ${CMAKE_SOURCE_DIR}
			--cxx ${CMAKE_CXX_COMPILER})
	set_tests_properties(Qt5SignalOverloadCheck PROPERTIES TIMEOUT 300)
endif()


# Qt 5 signal-overload portability (cluster ci-c22070dd8cbbc7c0, 2026-11-13). The hosted
# linux-arm64 job builds against Qt 5, which publishes a second `valueChanged(const QString&)`
# on QSpinBox/QDoubleSpinBox (and a second overload on QComboBox, QProcess and QButtonGroup).
# `&QSpinBox::valueChanged` is then an unresolved overload and the connect template cannot
# deduce its argument - "src/gui/FollowActionEditor.cpp:207: error: no matching function for
# call to ...connect(... <unresolved overloaded function type> ...)" stopped the build - while
# this box's Qt 6 declares only the int one. The check reads sources only and runs its own
# red/green fixtures, so it is registered wherever a python3 is, including the Qt 6 hosts
# where the defect compiles.
if(PYTHON3_EXECUTABLE)
	add_test(NAME Qt5SignalOverloadArmCheck
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/qt5-signal-overload-arm-check.py
			--root ${CMAKE_SOURCE_DIR})
	set_tests_properties(Qt5SignalOverloadArmCheck PROPERTIES TIMEOUT 300)
endif()


# cluster ci-aa184f959f204bcd: the mount-namespace test helper must compile under the hosted
# job's hardening. tests/src/core/MountNamespaceTestSupport.h discarded two ::write() results
# with a (void) cast; glibc declares write __wur under _FORTIFY_SOURCE (Ubuntu 24.04's gcc
# defines level 3 at -O2), and -Werror=unused-result turns the cast into a build error:
#
#   MountNamespaceTestSupport.h:110:22: error: ignoring return value of 'ssize_t write(...)'
#   declared with attribute 'warn_unused_result' [-Werror=unused-result]
#
# The local build tree carries -Wno-error=unused-result, so the defect compiles here. The
# check recompiles the header through the affected translation unit's own recorded flags,
# with this build's relaxations removed and -D_FORTIFY_SOURCE=3 -Werror=unused-result added,
# so it is red on this host too. Its two fixtures prove the flags can reject a discarded
# result and still accept a used one.
if(PYTHON3_EXECUTABLE)
	add_test(NAME UnusedResultFortifyCheck
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/unused-result-fortify-check.py
			--build-dir ${CMAKE_BINARY_DIR}
			--compiler ${CMAKE_CXX_COMPILER})
	set_tests_properties(UnusedResultFortifyCheck PROPERTIES TIMEOUT 300)
endif()


# cluster ci-d1d791015ce10efd: hosted linux-arm64 (-DUSE_WERROR=ON) stopped on
# tests/src/core/UpdateCheckTest.cpp, which discarded QTest::qWaitFor's [[nodiscard]] result.
# The local build tree carries -Wno-error=unused-result, so the check recompiles the real
# translation unit from compile_commands.json with that relaxation removed and
# -Werror=unused-result added; its fixtures prove the flags reject a discarded result.
if(PYTHON3_EXECUTABLE)
	add_test(NAME QWaitForResultCheck
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/qwaitfor-result-check.py
			--build-dir ${CMAKE_BINARY_DIR}
			--compiler ${CMAKE_CXX_COMPILER})
	set_tests_properties(QWaitForResultCheck PROPERTIES TIMEOUT 300)
endif()


# cluster ci-017caf2edd434b66: the arranger's gesture code must build on a Qt without gesture
# support (the hosted mingw64 job's Qt 5 defines QT_NO_GESTURES, so Qt::GestureState and
# QPinchGesture do not exist there). The hosted job runs no tests, so this check rebuilds the
# affected translation units from this build's own compile_commands.json against a shadow
# QtCore/qtcore-config.h with gestures off, and fails on the first one that no longer builds.
if(PYTHON3_EXECUTABLE)
	add_test(NAME ArrangerZoomNoGestures
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/arranger-zoom-no-gestures-check.py
			--build-dir ${CMAKE_BINARY_DIR}
			--moc $<TARGET_FILE:Qt${QT_VERSION_MAJOR}::moc>)
	set_tests_properties(ArrangerZoomNoGestures PROPERTIES TIMEOUT 300)
endif()

# Qt 5 QList API portability (cluster ci-151e338efff6843e, 2026-11-14). The hosted
# windows-arm64 job builds plugins/Eq against MSYS2's clangarm64 Qt 5.15, where QList is
# still the node-based Qt 4 container: it has no size+value constructor (that one is
# QVector's there) and no data()/constData(), so the spectrum snapshot's
# `QList<float> m_spectrumBands( MAX_BANDS, 0.f )` and its `.data()` reads stopped the
# build - "error: no matching constructor for initialization of 'QList<float>'" and
# "error: no member named 'data' in 'QList<float>'" (plugins/Eq/EqSpectrumView.cpp:272,
# 296, 315). Qt 6 made QList contiguous and made QVector an alias of it, so every Qt 6
# host here compiles the same lines. The check scans sources (red on the Qt 6 hosts too)
# and, where pkg-config finds a Qt 5 tree, compiles every Eq translation unit from this
# build's compile_commands.json against those headers - the hosted job's own input.
if(PYTHON3_EXECUTABLE)
	add_test(NAME Qt5QListApiCheck
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/Qt5QListApiCheck.py
			--root ${CMAKE_SOURCE_DIR}
			--build-dir ${CMAKE_BINARY_DIR})
	set_tests_properties(Qt5QListApiCheck PROPERTIES TIMEOUT 300)
endif()

# Qt 5 QStringList count+value portability (cluster ci-b71ed146fd535ea5, 2026-11-16).
# The hosted linux-x86_64 job builds with Qt 5.15, where QStringList's only two-argument
# constructor is the inherited iterator pair, so
# `QStringList(channels, QStringLiteral("volume"))` in MixerSendsOnFadersTest.cpp would
# stop the build with "deduced conflicting types for parameter 'InputIterator'"
# ('int' and 'QString'). Qt 6 aliases QStringList to QList<QString>, whose size+value
# constructor exists, so every Qt 6 host compiles the same line. The check scans
# first-party sources (red on the Qt 6 hosts too) and, where pkg-config finds a Qt 5
# tree, recompiles the watched translation unit from this build's compile_commands.json
# against those headers - the hosted job's own input.
if(PYTHON3_EXECUTABLE)
	add_test(NAME Qt5QStringListSizeCheck
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/Qt5QStringListSizeCheck.py
			--root ${CMAKE_SOURCE_DIR}
			--build-dir ${CMAKE_BINARY_DIR})
	set_tests_properties(Qt5QStringListSizeCheck PROPERTIES TIMEOUT 300)
endif()



# Linux namespace tests must retry interrupted writes and reject failed/short handshakes.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	add_executable(MountNamespaceHandshakeTest src/core/MountNamespaceHandshakeTest.cpp)
	target_compile_features(MountNamespaceHandshakeTest PRIVATE cxx_std_20)
	target_link_libraries(MountNamespaceHandshakeTest PRIVATE Qt${QT_VERSION_MAJOR}::Core)
	add_test(NAME MountNamespaceHandshakeTest COMMAND MountNamespaceHandshakeTest)
endif()

# cluster ci-84e380615213284e: a QFileInfo date accessor needs <QDateTime> in scope by
# name. The hosted windows-arm64 job's Qt 5 (and the macOS job's Qt 6.8) qfileinfo.h only
# forward-declares QDateTime, so plugins/CarlaBase/CarlaVst2Discovery.cpp:204 failed the
# build with "calling 'lastModified' with incomplete return type 'QDateTime'" while every
# Qt 6.12 host here compiled it - QFileInfo leaks the include at 6.12 only. The check
# rebuilds every first-party translation unit that calls such an accessor through its own
# compile_commands.json command line against a QtCore/qfileinfo.h and qdirlisting.h in the
# failing shape, so the regression is red on the Qt 6 hosts too.
if(PYTHON3_EXECUTABLE)
	add_test(NAME Qt5QFileInfoDateCheck
		COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/Qt5QFileInfoDateCheck.py
			--build-dir ${CMAKE_BINARY_DIR}
			--cxx ${CMAKE_CXX_COMPILER}
			--moc $<TARGET_FILE:Qt${QT_VERSION_MAJOR}::moc>)
	set_tests_properties(Qt5QFileInfoDateCheck PROPERTIES TIMEOUT 900)
endif()

# Qt 5 hosted compiler regressions use the same source-derived portability section as the
# other host checks, so Qt 6 builders exercise the checks too.
if(PYTHON3_EXECUTABLE)
	add_test(NAME Qt5QJsonToIntegerCheck
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/Qt5QJsonToIntegerCheck.py
			--root ${CMAKE_SOURCE_DIR})
	set_tests_properties(Qt5QJsonToIntegerCheck PROPERTIES TIMEOUT 120)
	add_test(NAME Qt5JsonIntegerCheck
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/Qt5JsonIntegerCheck.py
			--root ${CMAKE_SOURCE_DIR} --build-dir ${CMAKE_BINARY_DIR})
	set_tests_properties(Qt5JsonIntegerCheck PROPERTIES TIMEOUT 300)
	add_test(NAME Qt5QJsonValueIntegerCheck
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/Qt5QJsonValueIntegerCheck.py
			--root ${CMAKE_SOURCE_DIR} --build-dir ${CMAKE_BINARY_DIR} --cxx ${CMAKE_CXX_COMPILER})
	set_tests_properties(Qt5QJsonValueIntegerCheck PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
	# cluster ci-e58078851126eac9-port: the same hosted Qt 5 failure, asserted from both sides -
	# the two source_bytes reads in ScriptClockTest must stay on jsonInteger(value, -1), and the real
	# translation unit is recompiled against Qt 5 through this build's compile_commands.json probe.
	add_test(NAME ScriptClockQt5JsonIntegerPortCheck
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/ScriptClockQt5JsonIntegerPortCheck.py
			--root ${CMAKE_SOURCE_DIR} --build-dir ${CMAKE_BINARY_DIR} --cxx ${CMAKE_CXX_COMPILER})
	set_tests_properties(ScriptClockQt5JsonIntegerPortCheck PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
	execute_process(COMMAND pkg-config --exists Qt5Core RESULT_VARIABLE ZENE_HAS_QT5_CORE
		OUTPUT_QUIET ERROR_QUIET)
	if(ZENE_HAS_QT5_CORE EQUAL 0)
		add_test(NAME Qt5JsonValueIntegerCheck
			COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/Qt5JsonValueIntegerCheck.py
				--source-root ${CMAKE_SOURCE_DIR})
		set_tests_properties(Qt5JsonValueIntegerCheck PROPERTIES TIMEOUT 120)
	endif()
	add_test(NAME RemotePluginShmFifoQtUsageCheck
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/remote-plugin-shm-fifo-qt-usage-check.py
			--source-root ${CMAKE_SOURCE_DIR} --build-dir ${CMAKE_BINARY_DIR} --cmake ${CMAKE_COMMAND})
	set_tests_properties(RemotePluginShmFifoQtUsageCheck PROPERTIES TIMEOUT 180)
endif()
if(PYTHON3_EXECUTABLE)
	add_test(NAME NoFfmpegVideoClipsCompileCheck
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/no-ffmpeg-video-clips-compile-check.py
			--source-root ${CMAKE_SOURCE_DIR} --build-dir ${CMAKE_BINARY_DIR})
	set_tests_properties(NoFfmpegVideoClipsCompileCheck PROPERTIES TIMEOUT 300)
	add_test(NAME VideoClipsNoFfmpegCheck
		COMMAND ${PYTHON3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/VideoClipsNoFfmpegCheck.py
			--source-root ${CMAKE_SOURCE_DIR} --build-dir ${CMAKE_BINARY_DIR}
			--moc $<TARGET_FILE:Qt${QT_VERSION_MAJOR}::moc>)
	set_tests_properties(VideoClipsNoFfmpegCheck PROPERTIES TIMEOUT 600)
endif()

# Reproduce strict hosted compiler contracts against this build's actual sources.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND PYTHON3_EXECUTABLE)
	foreach(mode linux nam darwin-signature darwin-tu render wav-write-error midi-out-timing-no-alsa)
		add_test(NAME Train41-${mode} COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/train-41-portability-check.py
			--source-root ${CMAKE_SOURCE_DIR} --build-dir ${CMAKE_BINARY_DIR}
			--qt-major ${QT_VERSION_MAJOR} --moc $<TARGET_FILE:Qt${QT_VERSION_MAJOR}::moc> --mode ${mode})
		set_tests_properties(Train41-${mode} PROPERTIES TIMEOUT 300)
	endforeach()
	execute_process(COMMAND pkg-config --exists Qt5Widgets Qt5Xml Qt5Network
		RESULT_VARIABLE TRAIN41_HAS_QT5 OUTPUT_QUIET ERROR_QUIET)
	if(TRAIN41_HAS_QT5 EQUAL 0)
		add_test(NAME Train41-eq COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/train-41-portability-check.py
			--source-root ${CMAKE_SOURCE_DIR} --build-dir ${CMAKE_BINARY_DIR} --mode eq)
		set_tests_properties(Train41-eq PROPERTIES TIMEOUT 300)
	endif()
endif()

# Hosted portability checks inspect the real direct-source test export configuration.
if(TARGET RnnoiseDenoiserEffectTest)
	file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/rnnoise-test-export-definition.h"
		CONTENT "#define ZENE_RNNOISE_TEST_IS_EXPORT $<IN_LIST:rnnoisedenoiser_EXPORTS,$<TARGET_PROPERTY:RnnoiseDenoiserEffectTest,COMPILE_DEFINITIONS>>\n")
endif()

# These host compiler probes exercise portability without a second product build.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND PYTHON3_EXECUTABLE)
	find_program(TRAIN39_CLANG clang)
	if(TRAIN39_CLANG)
		foreach(mode vst2 disk)
			add_test(NAME Train39-${mode} COMMAND ${PYTHON3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/train-39-portability-check.py ${mode}
				--build-dir ${CMAKE_BINARY_DIR} --cc ${TRAIN39_CLANG})
		endforeach()
		if(TARGET RnnoiseDenoiserEffectTest)
			add_test(NAME Train39-rnnoise COMMAND ${PYTHON3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/train-39-portability-check.py rnnoise
				--build-dir ${CMAKE_BINARY_DIR} --clang ${TRAIN39_CLANG})
		endif()
		if(TARGET SfzPlayerTest)
			add_test(NAME Train39-sfz COMMAND ${PYTHON3_EXECUTABLE}
				${CMAKE_CURRENT_SOURCE_DIR}/train-39-portability-check.py sfz --cc ${TRAIN39_CLANG})
		endif()
	endif()
	# cluster ci-0b372147c313d00a: GCC with _FORTIFY_SOURCE declares write() with
	# warn_unused_result, and (void) does not silence -Wunused-result there - hosted
	# linux-arm64 stopped on MountNamespaceTestSupport.h:78/110. Compile the real helper
	# header in a used translation unit with the hosted configuration's flags; the probe's
	# controls prove it rejects a discarded result and accepts a checked one.
	if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
		add_test(NAME Train39-unused-result COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/train-39-portability-check.py unused-result
			--source-root ${CMAKE_SOURCE_DIR}
			--cxx ${CMAKE_CXX_COMPILER}
			--qt-include ${Qt${QT_VERSION_MAJOR}Core_INCLUDE_DIRS})
		set_tests_properties(Train39-unused-result PROPERTIES TIMEOUT 120)
	endif()
	execute_process(COMMAND pkg-config --exists Qt5Widgets Qt5Xml Qt5Network
		RESULT_VARIABLE TRAIN39_HAS_QT5 OUTPUT_QUIET ERROR_QUIET)
	if(TRAIN39_HAS_QT5 EQUAL 0 AND TARGET carlabase)
		add_test(NAME Train39-qt5 COMMAND ${PYTHON3_EXECUTABLE}
			${CMAKE_CURRENT_SOURCE_DIR}/train-39-portability-check.py qt5
			--build-dir ${CMAKE_BINARY_DIR} --cxx ${CMAKE_CXX_COMPILER})
	endif()
endif()

if(TARGET AudioBusTest)
	file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/train39-test-link-option.h"
		CONTENT "#define ZENE_TEST_STRIP_DEBUG_REQUESTED $<BOOL:${ZENE_TEST_STRIP_DEBUG}>\n#define ZENE_TEST_LINK_STRIPS_DEBUG $<IN_LIST:-Wl$<COMMA>--strip-debug,$<TARGET_PROPERTY:AudioBusTest,LINK_OPTIONS>>\n")
endif()


# ---------------------------------------------------------------------------
# cluster ci-64c5b539b5120b17: the export branch of every plug-in translation unit
# compiled into a TEST target.
#
# Hosted mingw64 (run 43537465762, job 132269831285) stopped on
#   plugins/RnnoiseDenoiser/RnnoiseDenoiserEffect.cpp:52:34: error: variable
#       'lmms::rnnoisedenoiser_plugin_descriptor' definition is marked dllimport
#   plugins/RnnoiseDenoiser/RnnoiseDenoiserEffect.cpp:171:23: error: function
#       'lmms::Plugin* lmms::lmms_plugin_main(Model*, void*)' definition is marked dllimport
# because RnnoiseDenoiserEffectTest compiles the plug-in's own source into its
# binary and defined neither PLUGIN_STATIC_DEFINE nor rnnoisedenoiser_EXPORTS, so
# the generated plugin_export.h took its consumer branch. On ELF both branches
# expand to visibility("default") - which is why every Linux and macOS job
# compiled the identical tree - but on Windows the consumer branch is
# __declspec(dllimport), and defining a dllimport symbol is ill-formed.
#
# The audit below is the mechanical form of that rule for the whole directory:
# for every EXECUTABLE target here that compiles a source under plugins/ which
# defines PLUGIN_EXPORT and includes a generated export header, the target must
# define either PLUGIN_STATIC_DEFINE or the export condition named inside that
# header (<plug-in target>_EXPORTS). The population comes from the targets
# themselves, so a new plug-in test is audited the moment it is added.
# PluginExportBranchTest reads the generated table and fails on any offender,
# naming it and the macro it lacks.
#
# The table is generated, not checked here, because the targets' compile
# definitions are generator-expression content: a configure-time `if()` cannot
# see them, and this file must not guess. Rows are
#   <target> TAB <export condition> TAB <compile definitions, space separated> |
set(ZENE_PLUGIN_EXPORT_AUDIT_TARGETS "")
set(ZENE_PLUGIN_EXPORT_SITE_COUNT 0)
set(ZENE_PLUGIN_EXPORT_SITE_TABLE "")
if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.19)
	get_property(ZENE_TEST_DIR_TARGETS DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" PROPERTY BUILDSYSTEM_TARGETS)
else()
	get_property(ZENE_TEST_DIR_TARGETS DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
endif()
foreach(ZENE_AUDIT_TARGET IN LISTS ZENE_TEST_DIR_TARGETS)
	get_target_property(ZENE_AUDIT_TYPE "${ZENE_AUDIT_TARGET}" TYPE)
	if(NOT ZENE_AUDIT_TYPE STREQUAL "EXECUTABLE")
		continue()
	endif()
	get_target_property(ZENE_AUDIT_SOURCES "${ZENE_AUDIT_TARGET}" SOURCES)
	if(NOT ZENE_AUDIT_SOURCES)
		continue()
	endif()
	set(ZENE_AUDIT_TARGET_LISTED FALSE)
	# A plug-in source that a test translation unit includes textually
	# (`#include "../../../plugins/OpulenZ/OpulenZ.cpp"`) is compiled into the
	# test binary exactly like a listed source, but it never appears in the
	# target's SOURCES. cluster ci-37a5915744248d92: OpulenZLifetimeTest
	# compiled the OpulenZ descriptor that way and no listed source put it in
	# this audit, so the hosted windows-arm64 job stopped on it while this test
	# stayed green. Every such include is added to the audited set here.
	set(ZENE_AUDIT_COMPILED_SOURCES "")
	foreach(ZENE_AUDIT_LISTED_SRC IN LISTS ZENE_AUDIT_SOURCES)
		if(NOT IS_ABSOLUTE "${ZENE_AUDIT_LISTED_SRC}")
			set(ZENE_AUDIT_LISTED_SRC "${CMAKE_CURRENT_SOURCE_DIR}/${ZENE_AUDIT_LISTED_SRC}")
		endif()
		list(APPEND ZENE_AUDIT_COMPILED_SOURCES "${ZENE_AUDIT_LISTED_SRC}")
		if(NOT ZENE_AUDIT_LISTED_SRC MATCHES "\\.cpp$" OR NOT EXISTS "${ZENE_AUDIT_LISTED_SRC}")
			continue()
		endif()
		string(FIND "${ZENE_AUDIT_LISTED_SRC}" "${CMAKE_SOURCE_DIR}/plugins/" ZENE_AUDIT_SELF_PLUGIN_POS)
		if(ZENE_AUDIT_SELF_PLUGIN_POS EQUAL 0)
			continue()
		endif()
		file(READ "${ZENE_AUDIT_LISTED_SRC}" ZENE_AUDIT_INCLUDE_TEXT)
		string(REGEX MATCHALL "#[ \t]*include[ \t]*\"[^\"]*plugins/[^\"]*\\.cpp\""
			ZENE_AUDIT_INCLUDED_PLUGINS "${ZENE_AUDIT_INCLUDE_TEXT}")
		if(NOT ZENE_AUDIT_INCLUDED_PLUGINS)
			continue()
		endif()
		get_filename_component(ZENE_AUDIT_INCLUDER_DIR "${ZENE_AUDIT_LISTED_SRC}" DIRECTORY)
		foreach(ZENE_AUDIT_INCLUDED_PLUGIN IN LISTS ZENE_AUDIT_INCLUDED_PLUGINS)
			string(REGEX REPLACE "^#[ \t]*include[ \t]*\"([^\"]*)\"$" "\\1"
				ZENE_AUDIT_INCLUDED_RELATIVE "${ZENE_AUDIT_INCLUDED_PLUGIN}")
			get_filename_component(ZENE_AUDIT_INCLUDED_PATH "${ZENE_AUDIT_INCLUDED_RELATIVE}"
				ABSOLUTE BASE_DIR "${ZENE_AUDIT_INCLUDER_DIR}")
			string(FIND "${ZENE_AUDIT_INCLUDED_PATH}" "${CMAKE_SOURCE_DIR}/plugins/" ZENE_AUDIT_INCLUDED_POS)
			if(ZENE_AUDIT_INCLUDED_POS EQUAL 0 AND EXISTS "${ZENE_AUDIT_INCLUDED_PATH}")
				list(APPEND ZENE_AUDIT_COMPILED_SOURCES "${ZENE_AUDIT_INCLUDED_PATH}")
			endif()
		endforeach()
	endforeach()
	foreach(ZENE_AUDIT_SRC IN LISTS ZENE_AUDIT_COMPILED_SOURCES)
		if(NOT IS_ABSOLUTE "${ZENE_AUDIT_SRC}")
			set(ZENE_AUDIT_SRC "${CMAKE_CURRENT_SOURCE_DIR}/${ZENE_AUDIT_SRC}")
		endif()
		string(FIND "${ZENE_AUDIT_SRC}" "${CMAKE_SOURCE_DIR}/plugins/" ZENE_AUDIT_PLUGIN_POS)
		if(NOT ZENE_AUDIT_PLUGIN_POS EQUAL 0)
			continue()
		endif()
		if(NOT ZENE_AUDIT_SRC MATCHES "\\.cpp$")
			continue()
		endif()
		if(NOT EXISTS "${ZENE_AUDIT_SRC}")
			continue()
		endif()
		file(READ "${ZENE_AUDIT_SRC}" ZENE_AUDIT_TEXT)
		# A descriptor or entry point this translation unit DEFINES with PLUGIN_EXPORT.
		if(NOT (ZENE_AUDIT_TEXT MATCHES "Descriptor[ \t\r\n]+PLUGIN_EXPORT"
			OR ZENE_AUDIT_TEXT MATCHES "PLUGIN_EXPORT[ \t\r\n]+Plugin[ \t\r\n]*\\*"))
			continue()
		endif()
		if(NOT ZENE_AUDIT_TEXT MATCHES "#[ \t]*include[ \t]*\"[A-Za-z0-9_]+_export\\.h\"")
			continue()
		endif()
		# The header this TU includes is generated beside the plug-in target:
		# build/plugins/<plug-in dir>/<base>_export.h. Its `ifdef <name>_EXPORTS`
		# is the condition the plug-in's own build defines, i.e. the branch the
		# test must reproduce (or override with PLUGIN_STATIC_DEFINE).
		get_filename_component(ZENE_AUDIT_SRC_DIR "${ZENE_AUDIT_SRC}" DIRECTORY)
		file(RELATIVE_PATH ZENE_AUDIT_RELDIR "${CMAKE_SOURCE_DIR}/plugins" "${ZENE_AUDIT_SRC_DIR}")
		file(GLOB ZENE_AUDIT_HEADERS "${CMAKE_BINARY_DIR}/plugins/${ZENE_AUDIT_RELDIR}/*_export.h")
		if(NOT ZENE_AUDIT_HEADERS)
			message(WARNING "PluginExportBranchTest: no generated export header for ${ZENE_AUDIT_SRC}; "
				"the audit cannot tell which export branch ${ZENE_AUDIT_TARGET} takes")
			continue()
		endif()
		list(GET ZENE_AUDIT_HEADERS 0 ZENE_AUDIT_HEADER)
		file(READ "${ZENE_AUDIT_HEADER}" ZENE_AUDIT_HEADER_TEXT)
		if(NOT ZENE_AUDIT_HEADER_TEXT MATCHES "ifdef[ \t]+([A-Za-z0-9_]+)_EXPORTS")
			message(WARNING "PluginExportBranchTest: ${ZENE_AUDIT_HEADER} names no <target>_EXPORTS condition")
			continue()
		endif()
		set(ZENE_AUDIT_CONDITION "${CMAKE_MATCH_1}_EXPORTS")
		file(RELATIVE_PATH ZENE_AUDIT_RELSRC "${CMAKE_SOURCE_DIR}" "${ZENE_AUDIT_SRC}")
		# The per-site verdict is a COMPILE DEFINITION on the test target, because a
		# target's compile definitions are generator-expression content: a configure-time
		# `if()` cannot read them, and this file must not guess. The definition is 1 when
		# the target defines PLUGIN_STATIC_DEFINE or the header's own export condition.
		if(TARGET PluginExportBranchTest)
			target_compile_definitions(PluginExportBranchTest PRIVATE
				"ZENE_PLUGIN_EXPORT_SITE_${ZENE_PLUGIN_EXPORT_SITE_COUNT}_TAKES_EXPORT_BRANCH=$<BOOL:$<OR:$<IN_LIST:PLUGIN_STATIC_DEFINE,$<TARGET_PROPERTY:${ZENE_AUDIT_TARGET},COMPILE_DEFINITIONS>>,$<IN_LIST:${ZENE_AUDIT_CONDITION},$<TARGET_PROPERTY:${ZENE_AUDIT_TARGET},COMPILE_DEFINITIONS>>>>")
		endif()
		# Static row content only: the verdict reached the compiler through the macro
		# above, whose NAME is stable for every configuration, so file(GENERATE) has one
		# content (it refuses content that evaluates the configuration or object files).
		string(APPEND ZENE_PLUGIN_EXPORT_SITE_TABLE
			"X(${ZENE_PLUGIN_EXPORT_SITE_COUNT}, \"${ZENE_AUDIT_TARGET}\", \"${ZENE_AUDIT_CONDITION}\", \"${ZENE_AUDIT_RELSRC}\", ZENE_PLUGIN_EXPORT_SITE_${ZENE_PLUGIN_EXPORT_SITE_COUNT}_TAKES_EXPORT_BRANCH) ")
		math(EXPR ZENE_PLUGIN_EXPORT_SITE_COUNT "${ZENE_PLUGIN_EXPORT_SITE_COUNT} + 1")
		set(ZENE_AUDIT_TARGET_LISTED TRUE)
	endforeach()
	if(ZENE_AUDIT_TARGET_LISTED)
		list(APPEND ZENE_PLUGIN_EXPORT_AUDIT_TARGETS "${ZENE_AUDIT_TARGET}")
	endif()
endforeach()
list(LENGTH ZENE_PLUGIN_EXPORT_AUDIT_TARGETS ZENE_PLUGIN_EXPORT_TARGET_COUNT)
list(JOIN ZENE_PLUGIN_EXPORT_AUDIT_TARGETS ";" ZENE_PLUGIN_EXPORT_TARGET_LIST)
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/PluginExportBranchTargets.h" CONTENT
"#ifndef ZENE_PLUGIN_EXPORT_BRANCH_TARGETS_H
#define ZENE_PLUGIN_EXPORT_BRANCH_TARGETS_H

#define ZENE_PLUGIN_EXPORT_SITE_COUNT ${ZENE_PLUGIN_EXPORT_SITE_COUNT}
#define ZENE_PLUGIN_EXPORT_TARGET_COUNT ${ZENE_PLUGIN_EXPORT_TARGET_COUNT}
#define ZENE_PLUGIN_EXPORT_CANARY_PRESENT $<BOOL:$<IN_LIST:RnnoiseDenoiserEffectTest,${ZENE_PLUGIN_EXPORT_TARGET_LIST}>>
#define ZENE_PLUGIN_EXPORT_INCLUDE_CANARY_PRESENT $<BOOL:$<IN_LIST:OpulenZLifetimeTest,${ZENE_PLUGIN_EXPORT_TARGET_LIST}>>

// X(index, target, export condition, plug-in source, verdict macro). The rows sit on
// one line: each X-macro use expands to a single entry, and C++ sees the whole row
// list inside a braced initialiser.
#define ZENE_PLUGIN_EXPORT_SITES(X) ${ZENE_PLUGIN_EXPORT_SITE_TABLE}
#endif
")
if(TARGET PluginExportBranchTest)
	target_include_directories(PluginExportBranchTest PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
	target_sources(PluginExportBranchTest PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/PluginExportBranchTargets.h")
endif()

target_compile_definitions(LegacyVst2ProjectTest PRIVATE LEGACY_VST2_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data/legacy-projects")
foreach(module vestige vsteffect NativeLinuxRemoteVstPlugin64)
	if(TARGET ${module})
		add_dependencies(LegacyVst2ProjectTest ${module})
	endif()
endforeach()

# cluster gui-1201-session-b-selected-track-load-plugin: the Selected Track > Load a Plug-in... form
# regression lives in CommandFormTest, whose ctest entry is numbered below 1000 and so prints as
# "Test  #630:" - right-aligned, and invisible to the mechanical negative control (qwen/negctl.py),
# which reads the test names out of `ctest -N` with a "Test #<n>:" pattern. A test the control cannot
# see is a test the control cannot judge. Registered at the end of the file, where ctest prints the
# number with one space, the same binary's one regression case gets an entry the control can read;
# the command names the function, so it runs exactly that case and nothing else is duplicated.
add_test(NAME SelectedTrackLoadFormTest COMMAND CommandFormTest theSelectedTrackLoadFormReadsInWordsWithoutTheWireTerms)
set_tests_properties(SelectedTrackLoadFormTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# cluster gui-1201-session-a-layer-rack-zones-t04: the two forms the sweep read as a command interface (a layer
# zone's Edit... and the Inspector sends' Add Send...) are judged by one case each, in the binary that already
# drives its surface. Same reason as the entry above: numbered here, ctest prints the number with one space, so
# the mechanical negative control (qwen/negctl.py) can read the names it has to judge.
add_test(NAME LayerZoneEditFormTest COMMAND InstrumentSetupUiTest theZoneEditFormReadsInWordsWithoutTheIdFooter)
set_tests_properties(LayerZoneEditFormTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
add_test(NAME AddSendFormTest COMMAND InspectorChannelRoutingTest theAddSendFormReadsInWordsWithoutTheWireTerms)
set_tests_properties(AddSendFormTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# cluster gui-1201-session-c-midi-clock-source-menus: the Sync > Follow/Send MIDI Clock... forms are judged by one case
# in the binary that already drives the command form. Numbered here for the same reason as the entries above
# (qwen/negctl.py reads "Test #<n>:" with one space).
add_test(NAME SyncClockFormsTest COMMAND CommandFormTest theSyncClockFormsReadInWordsWithoutTheWireTerms)
set_tests_properties(SyncClockFormsTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# cluster gui-1202-menu-launcher-record-what-i-played-into--4a2f1a27cf19-port: the Launcher's capture
# dialog (Record What I Played Into a Cell...) is judged by one case in CommandFormTest, whose own
# ctest entry is numbered below 1000 and prints right-aligned ("Test  #643:"), invisible to the
# mechanical negative control (qwen/negctl.py) that reads "Test #<n>:" out of `ctest -N`. Numbered
# here, at the end of the file, ctest prints the number with one space, and the command names the
# function, so it runs exactly that one case.
add_test(NAME LauncherCaptureFormTest COMMAND CommandFormTest theLauncherCaptureFormLeavesOutTheRawCommandId)
set_tests_properties(LauncherCaptureFormTest PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
