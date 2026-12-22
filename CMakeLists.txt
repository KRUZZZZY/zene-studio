CMAKE_MINIMUM_REQUIRED(VERSION 3.13)
SET(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Set the given policy to NEW. If it does not exist, it will not be set. If it
# is already set to NEW (most likely due to predating the minimum required CMake
# version), a developer warning is emitted indicating that the policy need no
# longer be explicitly set.
function(enable_policy_if_exists id)
	if(POLICY "${id}")
		cmake_policy(GET "${id}" current_value)
		if(current_value STREQUAL "NEW")
			message(AUTHOR_WARNING "${id} is now set to NEW by default, and no longer needs to be explicitly set.")
		else()
			cmake_policy(SET "${id}" NEW)
		endif()
	endif()
endfunction()

enable_policy_if_exists(CMP0092) # MSVC warning flags are not in CMAKE_<LANG>_FLAGS by default.
# Needed for ccache support with MSVC
enable_policy_if_exists(CMP0141) # MSVC debug information format flags are selected by an abstraction.
# Needed so `-Werror=dev` CI runners (CMake >= 3.31) do not turn the install()
# DESTINATION normalization warning into a configure error (InstallHelpers.cmake).
enable_policy_if_exists(CMP0177) # install() DESTINATION paths are normalized.
# Asked about by CMake 4.5: the remote plug-in hosts are built as projects of their own.
enable_policy_if_exists(CMP0225) # ExternalProject_Add() gives them an install prefix inside the build tree.

# CMake 4.5's warning about include_directories(), add_definitions() and the like is off by default, but
# `-Werror=dev` turns it on as an error. This project and its bundled ones use those commands throughout.
if(CMAKE_VERSION VERSION_GREATER_EQUAL 4.5)
	cmake_diagnostic(SET CMD_NON_TARGET_DIRECTIVE IGNORE)
endif()

PROJECT(zene)

SET(CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake/modules" ${CMAKE_MODULE_PATH})
SET(LMMS_BINARY_DIR ${CMAKE_BINARY_DIR})
SET(LMMS_SOURCE_DIR ${CMAKE_SOURCE_DIR})

# Import of windows.h breaks min()/max()
ADD_DEFINITIONS(-DNOMINMAX)

# Set symbol visibility
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)

# CMAKE_CXX_IMPLICIT_INCLUDE_DIRECTORIES is not set correctly for MinGW until
# CMake 3.14.1, so avoid specifying system include directories on affected
# versions. Normal include directories are safe, since GCC ignores them if they
# are already in the built-in search path.
if(MINGW AND CMAKE_VERSION VERSION_LESS "3.14.1")
	set(CMAKE_NO_SYSTEM_FROM_IMPORTED TRUE)
endif()

INCLUDE(PluginList)
INCLUDE(CheckSubmodules)
INCLUDE(AddFileDependencies)
INCLUDE(CheckIncludeFiles)
INCLUDE(FindPkgConfig)
INCLUDE(GenerateExportHeader)
include(StaticDependencies)

STRING(TOUPPER          "${CMAKE_PROJECT_NAME}" PROJECT_NAME_UCASE)

SET(PROJECT_YEAR 2026)

SET(PROJECT_AUTHOR      "Zene Studio Developers")
SET(PROJECT_URL         "https://github.com/KRUZZZZY/zene-studio")
SET(PROJECT_EMAIL       "https://github.com/KRUZZZZY/zene-studio/issues")
SET(PROJECT_DESCRIPTION "Zene Studio - free and open-source digital audio workstation")
SET(PROJECT_COPYRIGHT   "2008-${PROJECT_YEAR} LMMS Developers, ${PROJECT_YEAR} Zene Studio contributors")
SET(VERSION_MAJOR       "0")
SET(VERSION_MINOR       "4")
SET(VERSION_RELEASE     "0")
SET(VERSION_STAGE       "alpha")
SET(VERSION_BUILD       "")
SET(VERSION             "${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_RELEASE}")
IF(VERSION_STAGE)
	SET(VERSION     "${VERSION}-${VERSION_STAGE}")
ENDIF()
IF(VERSION_BUILD)
	SET(VERSION     "${VERSION}-${VERSION_BUILD}")
ENDIF()

# Lua scripting API version (spec: docs/specs/SPEC-lua-api-v0.md, policy:
# docs/LUA-COMPATIBILITY-POLICY.md). This is the single source of truth for the
# version the engine reports to scripts (lmms.version(), lmms.apiVersion()) and
# enforces when a script declares `--! lmms-api <major>.<minor>`. Bump MINOR for
# an additive change, MAJOR for a breaking one, PATCH for a documentation-only
# release. Explicitly NOT LMMS's own ${VERSION}: the API can move without the
# application, and a script cares only about the API.
SET(ZENE_LUA_API_VERSION_MAJOR "0")
# 0.2 (0.3.0-alpha, feature row 50): the additive half of the DAW-control
# binding - Mixer / MixerChannel / EffectChain / Effect and zene.mixer(),
# zene.apiSurface(). Policy section 2: an addition bumps MINOR, so a script
# that declares `--! zene-api 0.2` cannot be run by a build that predates them
# (the gate refuses minor > build minor) while every 0.1 script keeps running.
# 0.3 (0.5.0, the scripting spine): zene.command(id, args) and zene.commands() - every
# registered control command, through the same registry the socket and MCP use.
SET(ZENE_LUA_API_VERSION_MINOR "3")
SET(ZENE_LUA_API_VERSION_PATCH "0")

# Override version information for non-base builds
INCLUDE(VersionInfo)
INCLUDE(DetectMachine)

OPTION(WANT_ALSA	"Include ALSA (Advanced Linux Sound Architecture) support" ON)
OPTION(WANT_OSS 	"Include Open Sound System support" ON)
OPTION(WANT_CALF	"Include CALF LADSPA plugins" ON)
OPTION(WANT_CAPS	"Include C* Audio Plugin Suite (LADSPA plugins)" ON)
OPTION(WANT_CARLA	"Include Carla plugin" ON)
OPTION(WANT_CMT		"Include Computer Music Toolkit LADSPA plugins" ON)
OPTION(WANT_JACK	"Include JACK (Jack Audio Connection Kit) support" ON)
OPTION(WANT_WEAKJACK	"Loosely link JACK libraries" ON)
OPTION(WANT_LV2		"Include Lv2 plugins" ON)
OPTION(WANT_SUIL	"Include SUIL for LV2 plugin UIs" ON)
OPTION(WANT_MP3LAME	"Include MP3/Lame support" ON)
OPTION(WANT_OGGVORBIS	"Include OGG/Vorbis support" ON)
OPTION(WANT_PULSEAUDIO	"Include PulseAudio support" ON)
OPTION(WANT_PORTAUDIO	"Include PortAudio support" ON)
OPTION(WANT_SNDIO	"Include sndio support" ON)
OPTION(WANT_SOUNDIO	"Include libsoundio support" ON)
OPTION(WANT_SDL		"Include SDL (Simple DirectMedia Layer) support" ON)
OPTION(WANT_SF2		"Include SoundFont2 player plugin" ON)
OPTION(WANT_GIG		"Include GIG player plugin" ON)
option(WANT_SID		"Include Sid instrument" ON)
OPTION(WANT_STK		"Include Stk (Synthesis Toolkit) support" ON)
OPTION(WANT_SWH		"Include Steve Harris's LADSPA plugins" ON)
OPTION(WANT_TAP		"Include Tom's Audio Processing LADSPA plugins" ON)
OPTION(WANT_VST		"Include VST support" ON)
OPTION(WANT_VST_32	"Include 32-bit Windows VST support" ON)
OPTION(WANT_VST_64	"Include 64-bit Windows VST support" ON)
OPTION(WANT_WINMM	"Include WinMM MIDI support" OFF)
OPTION(WANT_RUBBERBAND	"Include the optional Rubber Band time stretch (owner decision 12; WSOLA stays the default)" ON)
OPTION(ZENE_WANT_LIBAAF	"Include AAF import through LibAAF (WF-038)" ON)
OPTION(ZENE_WANT_FFMPEG	"Include the optional FFmpeg video track (ED-054)" ON)
OPTION(WANT_STEM_SPLIT	"Include offline stem separation (HTDemucs via ONNX Runtime; the model is fetched on first use)" ON)
OPTION(WANT_DEBUG_FPE	"Debug floating point exceptions" OFF)
option(WANT_DEBUG_ASAN	"Enable AddressSanitizer" OFF)
option(WANT_DEBUG_TSAN	"Enable ThreadSanitizer" OFF)
option(WANT_DEBUG_MSAN	"Enable MemorySanitizer" OFF)
option(WANT_DEBUG_UBSAN	"Enable UndefinedBehaviorSanitizer" OFF)
option(WANT_DEBUG_RTSAN	"Enable RealtimeSanitizer on the audio thread (Clang >= 20)" OFF)
option(WANT_DEBUG_GPROF	"Enable gprof profiler" OFF)
option(WANT_COVERAGE	"Build test targets with gcov coverage instrumentation" OFF)
OPTION(BUNDLE_QT_TRANSLATIONS	"Install Qt translation files for LMMS" OFF)
option(WANT_DEBUG_CPACK "Show detailed logs for packaging commands" OFF)
option(WANT_CPACK_TARBALL "Request CPack to create a tarball instead of an installer" OFF)
option(WANT_QT6 "Build with experimental Qt6 support" OFF)
option(WANT_WASM "Include the WASM DSP sandbox (requires the wasmtime C API)" ON)
option(WANT_ABLETON_LINK "Include Ableton Link session sync (vendored in src/3rdparty/ableton-link, GPL-2.0-or-later; docs/LINK-SYNC.md)" ON)

# Opt-in telemetry client (anonymous platform statistics, default off at
# runtime). This option is the packager kill switch: -DZENE_TELEMETRY=OFF
# removes the client, its "what we send" screen and its networking code from
# the build entirely, so a distribution can ship a binary in which no send
# path exists. See docs/TELEMETRY-V1.md.
option(ZENE_TELEMETRY "Compile the opt-in telemetry client (OFF removes it and its networking code entirely)" ON)
IF(ZENE_TELEMETRY)
	SET(ZENE_TELEMETRY_ENABLED 1)
ENDIF()

# Update check (Q050-501): off at run time until the user says yes. A packager whose
# builds are updated by something else sets -DZENE_UPDATE_CHECK=OFF: the checker, its
# commands and its menu entry are then not compiled at all (a Flatpak or Snap copy
# hides them at run time instead). Independent of ZENE_TELEMETRY.
option(ZENE_UPDATE_CHECK "Compile the opt-in check for a newer release (OFF for builds updated by something else)" ON)
IF(ZENE_UPDATE_CHECK)
	SET(ZENE_UPDATE_CHECK_ENABLED 1)
ENDIF()

# Peer-to-peer collaboration and remote control (WF-050/WF-052, 0.5.0 F6): no server, TLS-PSK over
# Qt Network, off at runtime until collab.host / collab.join. OFF compiles the transport out; the
# collab.* ids still register and refuse 'unavailable'.
option(WANT_COLLAB "Include peer-to-peer collaboration and remote control (Qt Network, TLS-PSK)" ON)


# Offline stem separation (HTDemucs). On by default since owner decision 14
# (2026-09-29); background-only: the model needs
# ~7.8 s of lookahead, so it can never run on the audio thread (see
# doc/STEM-SPLIT.md). ONNX Runtime is an optional dependency of this feature:
# when it is absent the C++ inference backend is disabled but the feature
# still builds and runs with the external-process backend. Models are never
# bundled - the pinned default is fetched on first use (LMMS_STEM_OFFLINE
# refuses that) and verified by SHA-256 and size.
IF(WANT_STEM_SPLIT)
	SET(LMMS_HAVE_STEM_SPLIT 1)
	find_package(ONNXRuntime QUIET)
	IF(ONNXRuntime_FOUND)
		SET(LMMS_HAVE_ONNXRUNTIME 1)
		MESSAGE(STATUS "Stem separation: ONNX Runtime ${ONNXRuntime_VERSION} found (${ONNXRuntime_LIBRARY}) - C++ inference backend enabled")
	ELSE()
		MESSAGE(STATUS "Stem separation: ONNX Runtime not found - C++ inference backend disabled, external-process backend enabled")
	ENDIF()
ENDIF()

# Set the target microarchitecture
if(TARGET_UARCH_FLAGS)
	if(TARGET_UARCH AND NOT TARGET_UARCH STREQUAL "custom")
		message(WARNING "Ignoring TARGET_UARCH since TARGET_UARCH_FLAGS was set")
	endif()

	set(_default_target_uarch "custom")
	message(STATUS "Setting target microarchitecture to 'custom'")
	message(STATUS "Target microarchitecture flags: ${TARGET_UARCH_FLAGS}")
elseif(TARGET_UARCH)
	message(STATUS "Setting target microarchitecture to '${TARGET_UARCH}'")
else()
	set(_default_target_uarch "none")
	message(STATUS "Setting target microarchitecture to 'none' since TARGET_UARCH was not set")
endif()

if(NOT TARGET_UARCH)
	set(TARGET_UARCH ${_default_target_uarch} CACHE STRING "Choose the target microarchitecture" FORCE)
	# Accepted options:
	# - "none":     No microarchitecture is set. Uses the compiler default.
	# - "official": Targets the baseline microarchitecture of official LMMS releases.
	# - "custom":   Targets the microarchitecture specified by TARGET_UARCH_FLAGS.
	# - "native":   Targets the highest microarchitecture level supported by the build machine.
	set_property(CACHE TARGET_UARCH PROPERTY STRINGS "none" "official" "custom" "native")
endif()

if(TARGET_UARCH STREQUAL "custom" OR TARGET_UARCH_FLAGS)
	add_compile_options(${TARGET_UARCH_FLAGS})
elseif(TARGET_UARCH STREQUAL "none")
	# Do nothing, use the compiler default
elseif(TARGET_UARCH STREQUAL "official")
	if(LMMS_HOST_X86_64)
		if(MSVC)
			# MSVC doesn't have /arch:x86-64-v2, but this is pretty close
			add_compile_options(/arch:SSE4.2)
		else()
			add_compile_options(-march=x86-64-v2)
		endif()
	elseif(LMMS_HOST_ARM64)
		if(LMMS_BUILD_WIN64)
			# Using Windows 11 minimum requirements
			# https://learn.microsoft.com/en-us/windows-hardware/design/minimum/minimum-hardware-requirements-overview
			if(MSVC)
				add_compile_options(/arch:armv8.1)
			else()
				add_compile_options(-march=armv8.1-a)
			endif()
		elseif(LMMS_BUILD_APPLE)
			# Chosen for Apple M1 support
			add_compile_options(-march=armv8.4-a)
		else()
			# Chosen for Raspberry Pi 4 support
			add_compile_options(-march=armv8-a)
		endif()
	else()
		message(WARNING "There are no official releases for the target architecture, so there is no official baseline microarchitecture")
	endif()
elseif(TARGET_UARCH STREQUAL "native")
	if(CMAKE_CROSSCOMPILING)
		message(FATAL_ERROR "Cannot target native microarchitecture while cross-compiling")
	endif()

	if(MSVC)
		include(CheckCPUFeatures)
		determine_msvc_native_arch(_arch_option)
		if(NOT "${_arch_option}" STREQUAL "")
			add_compile_options(${_arch_option})
		endif()
	else()
		add_compile_options(-march=native -mtune=native)
	endif()
endif()

IF(LMMS_BUILD_APPLE)
	# The supported macOS floor (README, "macOS Intel and Apple Silicon"). It is Qt 5.15's own
	# minimum deployment target, and it is above the oldest target the worker wake's __ulock
	# calls are available on (10.12), so every supported build can use that path. CI's
	# macos-env.sh derives MACOSX_DEPLOYMENT_TARGET from a dependency binary and today yields
	# 11.0+ on the hosted runners; that is above this floor and is supported. Warn rather than
	# fail, so a third-party packager building below it still gets a build and one clear line
	# saying what the project supports.
	SET(ZENE_MACOS_MINIMUM "10.13")
	IF(DEFINED MACOSX_DEPLOYMENT_TARGET AND MACOSX_DEPLOYMENT_TARGET VERSION_LESS ZENE_MACOS_MINIMUM)
		MESSAGE(WARNING
			"MACOSX_DEPLOYMENT_TARGET=${MACOSX_DEPLOYMENT_TARGET} is below Zene Studio's "
			"supported macOS minimum ${ZENE_MACOS_MINIMUM}; the build may fail or crash there.")
	ENDIF()
	MESSAGE(STATUS "macOS deployment floor: ${ZENE_MACOS_MINIMUM} (target: ${MACOSX_DEPLOYMENT_TARGET})")
	# Fix linking on 10.14+. See issue #4762 on github
	LINK_DIRECTORIES("${APPLE_PREFIX}/lib")
	SET(WANT_SOUNDIO OFF)
	SET(WANT_ALSA OFF)
	SET(WANT_OSS OFF)
	SET(WANT_PULSEAUDIO OFF)
	SET(WANT_VST OFF)
	SET(STATUS_ALSA "<not supported on this platform>")
	SET(STATUS_OSS "<not supported on this platform>")
	SET(STATUS_PULSEAUDIO "<not supported on this platform>")
	SET(STATUS_APPLEMIDI "OK")
ELSE(LMMS_BUILD_APPLE)
	SET(STATUS_APPLEMIDI "<not supported on this platform>")
ENDIF(LMMS_BUILD_APPLE)


IF(LMMS_BUILD_WIN32 OR LMMS_BUILD_CYGWIN)
	SET(WANT_ALSA OFF)
	SET(WANT_OSS OFF)
	SET(WANT_PULSEAUDIO OFF)
	SET(WANT_SNDIO OFF)
	SET(WANT_SOUNDIO OFF)
	SET(WANT_WINMM ON)
	SET(BUNDLE_QT_TRANSLATIONS ON)
	SET(LMMS_HAVE_WINMM TRUE)
	if(NOT LMMS_BUILD_WIN64)
		set(WANT_VST_64 OFF)
	endif()
	SET(STATUS_ALSA "<not supported on this platform>")
	SET(STATUS_OSS "<not supported on this platform>")
	SET(STATUS_PULSEAUDIO "<not supported on this platform>")
	SET(STATUS_SOUNDIO "<disabled in this release>")
	SET(STATUS_SNDIO "<not supported on this platform>")
	SET(STATUS_WINMM "OK")
	SET(STATUS_APPLEMIDI "<not supported on this platform>")
ELSE()
	SET(STATUS_WINMM "<not supported on this platform>")
ENDIF()

IF(LMMS_BUILD_OPENBSD)
	# “don't link deprecated ossaudio on OpenBSD”
	# https://cvsweb.openbsd.org/checkout/ports/audio/lmms/patches/patch-CMakeLists_txt?rev=1.3
	SET(WANT_OSS OFF)
	SET(STATUS_OSS "<not supported on this platform>")
	# LMMS finds SDL and compiles fine with it enabled, but it doesn't
	# appear as an option when choosing an audio backend in settings for
	# some reason. This might be fixable, but the OpenBSD ports
	# maintainers have also explicitly disabled SDL since 2010-10-28.
	# https://cvsweb.openbsd.org/checkout/ports/audio/lmms/Makefile?rev=1.1
	SET(WANT_SDL OFF)
	SET(STATUS_SDL "<not supported on this platform>")
	# “explicitly disable pulseaudio in these ports so they won't pick
	# it up when it becomes available.”
	# https://cvsweb.openbsd.org/checkout/ports/audio/lmms/Makefile?rev=1.5
	SET(WANT_PULSEAUDIO OFF)
	SET(STATUS_PULSEAUDIO "<not supported on this platform>")
	# OpenBSD does not and never will have WINE, which is necessary for
	# Windows VST support.
	# TODO: Is Linux VST support on OpenBSD possible?
	SET(WANT_VST OFF)
	SET(STATUS_VST "<not supported on this platform>")
	SET(STATUS_VST_32 "<not supported on this platform>")
	SET(STATUS_VST_64 "<not supported on this platform>")
ENDIF()

SET(CMAKE_CXX_STANDARD_REQUIRED ON)

CHECK_INCLUDE_FILES(pthread.h LMMS_HAVE_PTHREAD_H)
CHECK_INCLUDE_FILES(semaphore.h LMMS_HAVE_SEMAPHORE_H)
CHECK_INCLUDE_FILES(unistd.h LMMS_HAVE_UNISTD_H)
CHECK_INCLUDE_FILES(sys/ipc.h LMMS_HAVE_SYS_IPC_H)
CHECK_INCLUDE_FILES(sys/times.h LMMS_HAVE_SYS_TIMES_H)
CHECK_INCLUDE_FILES(sys/prctl.h LMMS_HAVE_SYS_PRCTL_H)
CHECK_INCLUDE_FILES(sched.h LMMS_HAVE_SCHED_H)
CHECK_INCLUDE_FILES(sys/soundcard.h LMMS_HAVE_SYS_SOUNDCARD_H)
CHECK_INCLUDE_FILES(soundcard.h LMMS_HAVE_SOUNDCARD_H)
CHECK_INCLUDE_FILES(fcntl.h LMMS_HAVE_FCNTL_H)
CHECK_INCLUDE_FILES(sys/ioctl.h LMMS_HAVE_SYS_IOCTL_H)
CHECK_INCLUDE_FILES(process.h LMMS_HAVE_PROCESS_H)

include(CheckLibraryExists)
check_library_exists(rt shm_open "" LMMS_HAVE_LIBRT)

LIST(APPEND CMAKE_PREFIX_PATH "${CMAKE_INSTALL_PREFIX}")

if(WANT_QT6)
	set(QT_VERSION_MAJOR 6)
	if(MSVC)
		set(LMMS_QT_MIN_VERSION 6.8.0)
	else()
		set(LMMS_QT_MIN_VERSION 6.0.0)
	endif()
	set(STATUS_QT6 "Enabled")
else()
	set(QT_VERSION_MAJOR 5)
	set(LMMS_QT_MIN_VERSION 5.15.0)
	set(STATUS_QT6 "Disabled")
endif()

find_package(Qt${QT_VERSION_MAJOR} ${LMMS_QT_MIN_VERSION} COMPONENTS Core Gui Widgets Xml Svg REQUIRED)
find_package(Qt${QT_VERSION_MAJOR} COMPONENTS LinguistTools QUIET)

include_directories(SYSTEM
	${Qt${QT_VERSION_MAJOR}Core_INCLUDE_DIRS}
	${Qt${QT_VERSION_MAJOR}Gui_INCLUDE_DIRS}
	${Qt${QT_VERSION_MAJOR}Widgets_INCLUDE_DIRS}
	${Qt${QT_VERSION_MAJOR}Xml_INCLUDE_DIRS}
)

set(QT_LIBRARIES
	Qt${QT_VERSION_MAJOR}::Core
	Qt${QT_VERSION_MAJOR}::Gui
	Qt${QT_VERSION_MAJOR}::Widgets
	Qt${QT_VERSION_MAJOR}::Xml
	Qt${QT_VERSION_MAJOR}::Svg
)

IF(LMMS_BUILD_LINUX AND WANT_VST AND NOT WANT_QT6)
    FIND_PACKAGE(Qt5 COMPONENTS X11Extras REQUIRED)
    LIST(APPEND QT_LIBRARIES Qt5::X11Extras)
ENDIF()

IF(LMMS_HAVE_STEM_SPLIT)
	# Only the optional model downloader needs Qt Network; the feature stays
	# usable without a network connection.
	FIND_PACKAGE(Qt${QT_VERSION_MAJOR} COMPONENTS Network REQUIRED)
	LIST(APPEND QT_LIBRARIES Qt${QT_VERSION_MAJOR}::Network)
ENDIF()

IF(ZENE_TELEMETRY_ENABLED)
	# The telemetry transport is the only other Qt Network user. With the kill
	# switch off this package is not required and no networking code from the
	# telemetry client is compiled.
	FIND_PACKAGE(Qt${QT_VERSION_MAJOR} COMPONENTS Network REQUIRED)
	LIST(APPEND QT_LIBRARIES Qt${QT_VERSION_MAJOR}::Network)
ENDIF()

IF(ZENE_UPDATE_CHECK_ENABLED)
	FIND_PACKAGE(Qt${QT_VERSION_MAJOR} COMPONENTS Network REQUIRED)
	LIST(APPEND QT_LIBRARIES Qt${QT_VERSION_MAJOR}::Network)
ENDIF()

IF(WANT_COLLAB)
	FIND_PACKAGE(Qt${QT_VERSION_MAJOR} COMPONENTS Network)
	IF(Qt${QT_VERSION_MAJOR}Network_FOUND)
		SET(ZENE_HAVE_COLLAB 1)
		LIST(APPEND QT_LIBRARIES Qt${QT_VERSION_MAJOR}::Network)
	ELSE()
		MESSAGE(STATUS "Qt Network not found: collab.* is compiled out")
	ENDIF()
ENDIF()
LIST(REMOVE_DUPLICATES QT_LIBRARIES)

# Resolve qmake to full path for use in packaging scripts
get_target_property(QT_QMAKE_EXECUTABLE Qt${QT_VERSION_MAJOR}::qmake IMPORTED_LOCATION)

# Find the location of Qt translation files
execute_process(COMMAND ${QT_QMAKE_EXECUTABLE} -query QT_INSTALL_TRANSLATIONS
	OUTPUT_VARIABLE QT_TRANSLATIONS_DIR
	OUTPUT_STRIP_TRAILING_WHITESPACE
	ERROR_QUIET
)
IF(EXISTS "${QT_TRANSLATIONS_DIR}")
	MESSAGE("-- Found Qt translations in ${QT_TRANSLATIONS_DIR}")
	ADD_DEFINITIONS("-DQT_TRANSLATIONS_DIR=\"${QT_TRANSLATIONS_DIR}\"")
ENDIF()

FIND_PACKAGE(Qt${QT_VERSION_MAJOR}Test)
SET(QT_QTTEST_LIBRARY Qt${QT_VERSION_MAJOR}::Test)

# check for libsndfile
FIND_PACKAGE(SndFile REQUIRED)
IF(SNDFILE_FOUND)
	IF(SndFile_VERSION VERSION_GREATER_EQUAL "1.1.0")
		SET(LMMS_HAVE_SNDFILE_MP3 TRUE)
	ELSE()
		MESSAGE("libsndfile version is < 1.1.0; MP3 import disabled")
		SET(LMMS_HAVE_SNDFILE_MP3 FALSE)
	ENDIF()
ELSE()
	MESSAGE(FATAL_ERROR "LMMS requires libsndfile1 and libsndfile1-dev >= 1.0.18 - please install, remove CMakeCache.txt and try again!")
ENDIF()
# check if we can use SFC_SET_COMPRESSION_LEVEL
INCLUDE(CheckCXXSourceCompiles)
CHECK_CXX_SOURCE_COMPILES(
	"#include <sndfile.h>
		int main() {SFC_SET_COMPRESSION_LEVEL;}"
	LMMS_HAVE_SF_COMPLEVEL
)

# check for perl
if(LMMS_BUILD_APPLE)
	# Prefer system perl over Homebrew, MacPorts, etc
	set(Perl_ROOT "/usr/bin")
endif()
find_package(Perl)

if(WANT_LV2)
	find_package(Lilv)
	if(Lilv_FOUND)
		set(LMMS_HAVE_LV2 TRUE)
		set(STATUS_LV2 "OK")
	else()
		set(STATUS_LV2 "not found, install lilv or set PKG_CONFIG_PATH appropriately")
	endif()
else()
	set(STATUS_LV2 "not built as requested")
endif()

IF(WANT_SUIL)
	IF(PKG_CONFIG_FOUND)
		PKG_CHECK_MODULES(SUIL suil-0)
		IF(SUIL_FOUND)
			SET(LMMS_HAVE_SUIL TRUE)
			SET(STATUS_SUIL "OK")
			find_package(SuilModules)
		ELSE()
			SET(STATUS_SUIL "not found, install it or set PKG_CONFIG_PATH appropriately")
		ENDIF()
	ELSE()
		SET(STATUS_SUIL "not found, requires pkg-config")
	ENDIF()
ELSE(WANT_SUIL)
	SET(STATUS_SUIL "not built as requested")
ENDIF(WANT_SUIL)

IF(WANT_CALF)
	SET(LMMS_HAVE_CALF TRUE)
	SET(STATUS_CALF "OK")
ELSE(WANT_CALF)
	SET(STATUS_CALF "not built as requested")
ENDIF(WANT_CALF)

IF(WANT_CAPS)
	SET(LMMS_HAVE_CAPS TRUE)
	SET(STATUS_CAPS "OK")
ELSE(WANT_CAPS)
	SET(STATUS_CAPS "not built as requested")
ENDIF(WANT_CAPS)

IF(WANT_CMT)
	SET(LMMS_HAVE_CMT TRUE)
	SET(STATUS_CMT "OK")
ELSE(WANT_CMT)
	SET(STATUS_CMT "not built as requested")
ENDIF(WANT_CMT)

IF(WANT_SWH)
	IF(PERL_FOUND)
		SET(LMMS_HAVE_SWH TRUE)
		SET(STATUS_SWH "OK")
	ELSE()
		SET(STATUS_SWH "Skipping, perl is missing")
	ENDIF()
ELSE(WANT_SWH)
	SET(STATUS_SWH "not built as requested")
ENDIF(WANT_SWH)

IF(WANT_TAP)
	SET(LMMS_HAVE_TAP TRUE)
	SET(STATUS_TAP "OK")
ELSE(WANT_TAP)
	SET(STATUS_TAP "not built as requested")
ENDIF(WANT_TAP)


# check for CARLA
IF(WANT_CARLA)
	PKG_CHECK_MODULES(CARLA carla-native-plugin)
	# look for carla under old name
	IF(NOT CARLA_FOUND)
		PKG_CHECK_MODULES(CARLA carla-standalone>=1.9.5)
	ENDIF()
	IF(CARLA_FOUND)
		SET(LMMS_HAVE_CARLA TRUE)
		SET(STATUS_CARLA "OK")
	ELSE(CARLA_FOUND)
		SET(LMMS_HAVE_WEAKCARLA TRUE)
		SET(STATUS_CARLA "OK (weak linking enabled)")
	ENDIF(CARLA_FOUND)
ENDIF(WANT_CARLA)


# check for SDL2
IF(WANT_SDL)
	FIND_PACKAGE(SDL2)
	IF(SDL2_FOUND)
		SET(LMMS_HAVE_SDL TRUE)
		SET(STATUS_SDL "OK")
		SET(SDL2_LIBRARY "SDL2::SDL2")
	ELSE()
		SET(STATUS_SDL "not found, please install libsdl2-dev (or similar) if you require SDL support")
		SET(SDL2_LIBRARY "")
	ENDIF()
ENDIF()

# check for Sid
if(WANT_SID)
	if(PERL_FOUND)
		set(LMMS_HAVE_SID TRUE)
		set(STATUS_SID "OK")
	else()
		set(STATUS_SID "not found, please install perl if you require the Sid instrument")
	endif()
endif()

# check for Stk
IF(WANT_STK)
	FIND_PACKAGE(STK)
	IF(STK_FOUND)
		SET(LMMS_HAVE_STK TRUE)
		SET(STATUS_STK "OK")
	ELSE(STK_FOUND)
		SET(STK_INCLUDE_DIR "")
		SET(STATUS_STK "not found, please install libstk-dev or libstk0-dev (or similar)"
			"if you require the Mallets instrument")
	ENDIF(STK_FOUND)
ENDIF(WANT_STK)


# check for PortAudio
IF(WANT_PORTAUDIO)
	FIND_PACKAGE(Portaudio)
	IF(Portaudio_FOUND)
		SET(LMMS_HAVE_PORTAUDIO TRUE)
		SET(STATUS_PORTAUDIO "OK")
	ELSE()
		SET(STATUS_PORTAUDIO "not found, please install portaudio19-dev (or similar, version >= 1.9) "
			"if you require PortAudio support")
	ENDIF()
ENDIF(WANT_PORTAUDIO)

# check for libsoundio
IF(WANT_SOUNDIO)
  FIND_PACKAGE(SoundIo)
  IF(SOUNDIO_FOUND)
	SET(LMMS_HAVE_SOUNDIO TRUE)
	SET(STATUS_SOUNDIO "OK")
	include_directories(SYSTEM "${SOUNDIO_INCLUDE_DIR}")
  ELSE(SOUNDIO_FOUND)
	SET(SOUNDIO_INCLUDE_DIR "")
	SET(STATUS_SOUNDIO "not found, please install libsoundio if you require libsoundio support")
	SET(SOUNDIO_LIBRARY "")
  ENDIF(SOUNDIO_FOUND)
ENDIF(WANT_SOUNDIO)


# check for PulseAudio
IF(WANT_PULSEAUDIO)
	FIND_PACKAGE(PulseAudio)
	IF(PULSEAUDIO_FOUND)
		SET(LMMS_HAVE_PULSEAUDIO TRUE)
		SET(STATUS_PULSEAUDIO "OK")
	ELSE(PULSEAUDIO_FOUND)
		SET(STATUS_PULSEAUDIO "not found, please install libpulse-dev (or similar) "
			"if you require PulseAudio support")
	ENDIF(PULSEAUDIO_FOUND)
ENDIF(WANT_PULSEAUDIO)
IF(NOT LMMS_HAVE_PULSEAUDIO)
	SET(PULSEAUDIO_INCLUDE_DIR "")
	SET(PULSEAUDIO_LIBRARIES "")
ENDIF(NOT LMMS_HAVE_PULSEAUDIO)


# check for MP3/Lame-libraries
IF(WANT_MP3LAME)
	FIND_PACKAGE(Lame)
	IF(LAME_FOUND)
		SET(LMMS_HAVE_MP3LAME TRUE)
		SET(STATUS_MP3LAME "OK")
	ELSE(LAME_FOUND)
		SET(STATUS_MP3LAME "not found, please install libmp3lame-dev (or similar)")
	ENDIF(LAME_FOUND)
ELSE(WANT_MP3LAME)
	SET(STATUS_MP3LAME "Disabled for build")
ENDIF(WANT_MP3LAME)

# check for OGG/Vorbis-libraries
IF(WANT_OGGVORBIS)
	FIND_PACKAGE(OggVorbis)
	IF(OGGVORBIS_FOUND)
		SET(LMMS_HAVE_OGGVORBIS TRUE)
		SET(STATUS_OGGVORBIS "OK")
	ELSE(OGGVORBIS_FOUND)
		SET(STATUS_OGGVORBIS "not found, libogg-dev and libvorbis-dev (or similar) "
			"is highly recommended")
	ENDIF(OGGVORBIS_FOUND)
ENDIF(WANT_OGGVORBIS)


# check for OSS
IF(WANT_OSS AND (LMMS_HAVE_SOUNDCARD_H OR LMMS_HAVE_SYS_SOUNDCARD_H))
	SET(LMMS_HAVE_OSS TRUE)
	SET(STATUS_OSS "OK")
ELSEIF(WANT_OSS)
	SET(STATUS_OSS "<not found or not supported on this platform>")
ENDIF()


# check for ALSA
IF(WANT_ALSA)
	FIND_PACKAGE(Alsa)
	IF(ALSA_FOUND)
		SET(LMMS_HAVE_ALSA TRUE)
		SET(STATUS_ALSA "OK")
	ELSE(ALSA_FOUND)
		SET(STATUS_ALSA "not found, please install libasound2-dev (or similar) "
			"if you require ALSA support")
	ENDIF(ALSA_FOUND)
ENDIF(WANT_ALSA)
IF(NOT LMMS_HAVE_ALSA)
	SET(ASOUND_LIBRARY "")
ENDIF(NOT LMMS_HAVE_ALSA)


# check for JACK
IF(WANT_JACK)
	IF(WANT_WEAKJACK)
		SET(LMMS_HAVE_WEAKJACK TRUE)
		SET(STATUS_JACK "OK (weak linking enabled)")
		set(JACK_INCLUDE_DIRS "")
		set(JACK_LIBRARIES weakjack)
		SET(LMMS_HAVE_JACK TRUE)
		SET(LMMS_HAVE_JACK_PRENAME TRUE)
		SET(JACK_FOUND TRUE)
	ELSE()
		PKG_CHECK_MODULES(JACK jack>=0.77)
		IF(JACK_FOUND)
			SET(LMMS_HAVE_JACK TRUE)
			SET(STATUS_JACK "OK")
			SET(CMAKE_REQUIRED_LIBRARIES_BACKUP "${CMAKE_REQUIRED_LIBRARIES}")
			SET(CMAKE_REQUIRED_LIBRARIES "${JACK_LIBRARIES}")
			CHECK_LIBRARY_EXISTS(jack jack_port_rename "" LMMS_HAVE_JACK_PRENAME)
			SET(CMAKE_REQUIRED_LIBRARIES "${CMAKE_REQUIRED_LIBRARIES_BACKUP}")
			UNSET(CMAKE_REQUIRED_LIBRARIES_BACKUP)
		ENDIF()
	ENDIF()

	IF(NOT JACK_FOUND)
		SET(JACK_INCLUDE_DIRS "")
		SET(STATUS_JACK "not found")
	ENDIF()
ENDIF(WANT_JACK)

# check for FFTW3F-library
FIND_PACKAGE(FFTW COMPONENTS fftw3f REQUIRED)

# check for FLTK
set(FLTK_SKIP_OPENGL TRUE)
set(FLTK_SKIP_FORMS TRUE)
set(FLTK_SKIP_IMAGES TRUE)
set(FLTK_SKIP_MATH TRUE)
if(MINGW_PREFIX)
	set(FLTK_SKIP_FLUID TRUE)
endif()
FIND_PACKAGE(FLTK)
IF(FLTK_FOUND)
	SET(STATUS_ZYN "OK")
ELSE()
	SET(STATUS_ZYN "not found, please install fltk")
ENDIF()

# check for Fluidsynth
IF(WANT_SF2)
	find_package(FluidSynth 1.1.7)
	if(FluidSynth_FOUND)
		SET(LMMS_HAVE_FLUIDSYNTH TRUE)
		if(FluidSynth_VERSION_STRING VERSION_GREATER_EQUAL 2)
			set(STATUS_FLUIDSYNTH "OK")
		else()
			set(STATUS_FLUIDSYNTH "OK (FluidSynth version < 2: per-note panning unsupported)")
		endif()
	else()
		SET(STATUS_FLUIDSYNTH "not found, libfluidsynth-dev (or similar)"
			"is highly recommended")
	endif()
ENDIF(WANT_SF2)

# check for libgig
If(WANT_GIG)
	PKG_CHECK_MODULES(GIG gig)
	IF(GIG_FOUND)
		SET(LMMS_HAVE_GIG TRUE)
		SET(STATUS_GIG "OK")
	ELSE(GIG_FOUND)
		SET(STATUS_GIG "not found, libgig needed for decoding .gig files")
	ENDIF(GIG_FOUND)
ENDIF(WANT_GIG)

# check for pthreads
IF(LMMS_BUILD_LINUX OR LMMS_BUILD_APPLE OR LMMS_BUILD_OPENBSD OR LMMS_BUILD_FREEBSD OR LMMS_BUILD_HAIKU)
	FIND_PACKAGE(Threads)
ENDIF(LMMS_BUILD_LINUX OR LMMS_BUILD_APPLE OR LMMS_BUILD_OPENBSD OR LMMS_BUILD_FREEBSD OR LMMS_BUILD_HAIKU)

# Threads::Threads is linked by consumers on every platform (the sfizz tests, the
# plugins); the gate above only runs on the pthread platforms, so ensure it everywhere.
include(${CMAKE_SOURCE_DIR}/cmake/modules/EnsureThreads.cmake)

# check for sndio (roaraudio won't work yet)
IF(WANT_SNDIO)
	FIND_PACKAGE(Sndio)
	IF(SNDIO_FOUND)
		SET(LMMS_HAVE_SNDIO TRUE)
        	SET(STATUS_SNDIO "OK")
    	ELSE()
        	SET(STATUS_SNDIO "<not found or not supported on this platform>")
	ENDIF(SNDIO_FOUND)
ENDIF(WANT_SNDIO)

# check for Rubber Band (owner decision 12): an OPTIONAL dependency. Found, it
# backs the 'rubberband' warp stretch mode (include/RubberBandStretch.h); absent,
# the mode stays in the vocabulary and such a clip renders through WSOLA.
IF(WANT_RUBBERBAND)
	PKG_CHECK_MODULES(RUBBERBAND rubberband>=3.0)
	IF(RUBBERBAND_FOUND)
		SET(LMMS_HAVE_RUBBERBAND TRUE)
		SET(STATUS_RUBBERBAND "OK (${RUBBERBAND_VERSION})")
	ELSE()
		SET(STATUS_RUBBERBAND "not found, please install librubberband-dev (or similar) if you want the Rubber Band stretch mode")
	ENDIF()
ELSE()
	SET(STATUS_RUBBERBAND "not built as requested")
ENDIF()

# check for LibAAF (WF-038): OPTIONAL. Found, it backs interchange.aaf_*; absent, the ids still register and refuse 'unavailable'.
IF(ZENE_WANT_LIBAAF)
	PKG_CHECK_MODULES(LIBAAF IMPORTED_TARGET libaaf)
	IF(LIBAAF_FOUND)
		SET(ZENE_HAVE_LIBAAF TRUE)
		SET(STATUS_LIBAAF "OK (${LIBAAF_VERSION})")
	ELSE()
		SET(STATUS_LIBAAF "not found, install LibAAF (github.com/agfline/LibAAF) if you want AAF import")
	ENDIF()
ELSE()
	SET(STATUS_LIBAAF "not built as requested")
ENDIF()

# check for FFmpeg (ED-054): OPTIONAL. Found, it backs the video track; absent, video.* register and refuse 'unavailable'.
IF(ZENE_WANT_FFMPEG)
	PKG_CHECK_MODULES(FFMPEG libavformat libavcodec libswscale libswresample libavutil)
	IF(FFMPEG_FOUND)
		SET(ZENE_HAVE_FFMPEG TRUE)
		SET(STATUS_FFMPEG "OK (libavformat ${FFMPEG_libavformat_VERSION})")
	ELSE()
		SET(STATUS_FFMPEG "not found, please install libavformat-dev libavcodec-dev libswscale-dev libswresample-dev libavutil-dev if you want the video track")
	ENDIF()
ELSE()
	SET(STATUS_FFMPEG "not built as requested")
ENDIF()

# check for WINE
if(WANT_VST)
	if((WANT_VST_32 OR WANT_VST_64) AND NOT LMMS_BUILD_WIN32)
		find_package(Wine)
		include(CheckWineGcc)
	endif()
	macro(check_vst bits)
		if(NOT WANT_VST_${bits})
			set(STATUS_VST_${bits} "Not built, as requested")
		elseif(LMMS_BUILD_WIN32)
			set(STATUS_VST_${bits} "OK")
			set(LMMS_HAVE_VST_${bits} TRUE)
		elseif(NOT WINE_FOUND)
			set(STATUS_VST_${bits} "not found, please install (lib)wine-dev (or similar) - 64 bit systems additionally need gcc-multilib and g++-multilib")
		else()
			CheckWineGcc("${bits}" "${WINEGCC}" WINEGCC_WORKING)
			if(WINEGCC_WORKING)
				set(LMMS_HAVE_VST_${bits} TRUE)
				if(WINE_LIBRARY_FIX)
					set(STATUS_VST_${bits} "OK, with workaround linking ${WINE_LIBRARY_FIX}")
				else()
					set(STATUS_VST_${bits} "OK")
				endif()
			else()
				set(STATUS_VST_${bits} "winegcc fails to compile ${bits}-bit binaries, please make sure you have ${bits}-bit GCC libraries")
			endif()
		endif()
	endmacro()
	check_vst(32)
	check_vst(64)
	if(LMMS_HAVE_VST_32 OR LMMS_HAVE_VST_64 OR LMMS_BUILD_LINUX)
		set(LMMS_HAVE_VST TRUE)
		set(STATUS_VST "OK")
	else()
		set(STATUS_VST "No hosts selected and available")
	endif()
	if(WINE_ASLR_ENABLED)
		set(STATUS_VST_64 "${STATUS_VST_64}\n\tWARNING: You are using wine ${WINE_VERSION} which cannot disable ASLR, please consider upgrading to wine 10.14 or higher.  ASLR may cause crashes with older VSTs.")
	endif()
endif()

IF(WANT_DEBUG_FPE)
	IF(LMMS_BUILD_LINUX OR LMMS_BUILD_APPLE)
		SET(LMMS_DEBUG_FPE TRUE)
		SET (STATUS_DEBUG_FPE "Enabled")
	ELSE()
		SET (STATUS_DEBUG_FPE "Wanted but disabled due to unsupported platform")
	ENDIF()
ELSE()
	SET (STATUS_DEBUG_FPE "Disabled")
ENDIF(WANT_DEBUG_FPE)

if(WANT_DEBUG_CPACK)
	if((LMMS_BUILD_WIN32 AND CMAKE_VERSION VERSION_LESS "3.19") OR WANT_CPACK_TARBALL)
		set(STATUS_DEBUG_CPACK "Wanted but disabled due to unsupported configuration")
	else()
		set(CPACK_DEBUG TRUE)
		set(STATUS_DEBUG_CPACK "Enabled")
	endif()
else()
	set(STATUS_DEBUG_CPACK "Disabled")
endif()

# check for libsamplerate
FIND_PACKAGE(Samplerate 0.1.8 MODULE REQUIRED)

IF(NOT CMAKE_BUILD_TYPE)
	message(STATUS "Setting build type to 'Release' as none was specified.")
	set(CMAKE_BUILD_TYPE Release CACHE STRING "Choose the type of build." FORCE)
	# Set the possible values of build type for cmake-gui
	SET_PROPERTY(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS "Debug" "Release"
		"MinSizeRel" "RelWithDebInfo")
ENDIF()

SET(CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG} -DLMMS_DEBUG")
SET(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -DLMMS_DEBUG")

if(NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
	add_compile_definitions(NDEBUG)
	SET(STATUS_ASSERTIONS "Disabled")
else()
	remove_definitions(-DNDEBUG)
	SET(STATUS_ASSERTIONS "Enabled")
endif()

if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.16")
	set(NOOP_COMMAND "${CMAKE_COMMAND}" "-E" "true")
else()
	set(NOOP_COMMAND "${CMAKE_COMMAND}" "-E" "echo")
endif()

if(STRIP)
	# TODO CMake 3.19: Now that CONFIG generator expressions support testing for
	# multiple configurations, combine the OR into a single CONFIG expression.
	set(STRIP_COMMAND "$<IF:$<OR:$<CONFIG:Debug>,$<CONFIG:RelWithDebInfo>>,${NOOP_COMMAND},${STRIP}>")
else()
	set(STRIP_COMMAND "${NOOP_COMMAND}")
endif()

# people simply updating git will still have this and mess up build with it
FILE(REMOVE include/lmmsconfig.h)

FILE(GLOB LMMS_INCLUDES "${CMAKE_SOURCE_DIR}/include/*.h")
LIST(SORT LMMS_INCLUDES)

# Get list of all committers from git history, ordered by number of commits.
# The CONTRIBUTORS file is used by AboutDialog. This information can be provided
# with -DCONTRIBUTORS=/path/to/CONTRIBUTORS instead. For instance, to generate
# this file for version 1.2.2, the command is:
#   git shortlog -sne v1.2.2 | cut -c8-
if(NOT CONTRIBUTORS)
	set(CONTRIBUTORS "${CMAKE_BINARY_DIR}/CONTRIBUTORS")
	find_package(Git)
	if(Git_FOUND)
		# See https://stackoverflow.com/a/73086566/8704745
		message(STATUS "Using Git to generate the CONTRIBUTORS file")
		execute_process(
			COMMAND "${GIT_EXECUTABLE}" log
			COMMAND "${GIT_EXECUTABLE}" shortlog -sne
			OUTPUT_VARIABLE _contributors
			WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
			RESULT_VARIABLE _result
			ERROR_VARIABLE _error
			TIMEOUT 5
		)
		if(_result EQUAL 0)
			string(REGEX REPLACE "[0-9\t ]+([^\r\n]+)" "\\1" _contributors "${_contributors}")
			file(WRITE "${CONTRIBUTORS}" "${_contributors}")
		else()
			message(WARNING "Failed to generate the CONTRIBUTORS file, so copying doc/CONTRIBUTORS instead\n${_error}")
			file(COPY "${CMAKE_SOURCE_DIR}/doc/CONTRIBUTORS" DESTINATION "${CMAKE_BINARY_DIR}")
		endif()
	else()
		message(WARNING "Git was not found, so we'll copy doc/CONTRIBUTORS instead of generating it")
		file(COPY "${CMAKE_SOURCE_DIR}/doc/CONTRIBUTORS" DESTINATION "${CMAKE_BINARY_DIR}")
	endif()
else()
	message(STATUS "A CONTRIBUTORS file was provided, so we'll use that instead of generating it")
endif()

# we somehow have to make LMMS-binary depend on MOC-files
ADD_FILE_DEPENDENCIES("${CMAKE_BINARY_DIR}/lmmsconfig.h")

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND NOT WIN32)
	set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -fPIC -DPIC")
	set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fPIC -DPIC")
elseif(MSVC)
	# Use UTF-8 as the source and execution character set
	add_compile_options("/utf-8")
ENDIF()

# gcc builds support gprof for profiling
# clang too seems to support gprof, but i couldn't get it working.
# if needed, change the if condition to "GNU|CLANG"
if(NOT CMAKE_CXX_COMPILER_ID MATCHES "GNU")
	set(STATUS_GPROF ", NOT SUPPORTED BY THIS COMPILER")
	set(WANT_DEBUG_GPROF OFF)
endif()

if(WANT_DEBUG_GPROF)
	add_compile_options(-pg)
	add_link_options(-pg)
	set(STATUS_GPROF "OK")
else()
	set(STATUS_GPROF "Disabled ${STATUS_GPROF}")
endif()

# gcov coverage instrumentation for the test suite (GCC/Clang). Like the
# sanitizers below, the flags are appended to the debug configuration so a
# coverage build is opt-in via -DWANT_COVERAGE=ON; tests/CMakeLists.txt
# applies them to the test targets only.
SET(STATUS_COVERAGE "Disabled")
if(WANT_COVERAGE)
	if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
		SET(STATUS_COVERAGE "Enabled")
		SET(CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG} --coverage")
		SET(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} --coverage")
	else()
		SET(STATUS_COVERAGE "Wanted but disabled due to unsupported compiler")
	endif()
endif()

# add enabled sanitizers
function(add_sanitizer sanitizer supported_compilers want_flag status_flag)
	if(${want_flag})
		if(CMAKE_CXX_COMPILER_ID MATCHES "${supported_compilers}")
			set("${status_flag}" "Enabled" PARENT_SCOPE)
			string(REPLACE ";" " " additional_flags "${ARGN}")
			# todo CMake 3.13: use add_compile_options/add_link_options instead
			set(CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG} -fsanitize=${sanitizer} ${additional_flags}" PARENT_SCOPE)
			set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -fsanitize=${sanitizer} ${additional_flags}" PARENT_SCOPE)
		else()
			set("${status_flag}" "Wanted but disabled due to unsupported compiler" PARENT_SCOPE)
		endif()
	else()
		set("${status_flag}" "Disabled" PARENT_SCOPE)
	endif()
endfunction()

add_sanitizer(address "GNU|Clang|MSVC" WANT_DEBUG_ASAN STATUS_DEBUG_ASAN)
add_sanitizer(thread "GNU|Clang" WANT_DEBUG_TSAN STATUS_DEBUG_TSAN)
add_sanitizer(memory "Clang" WANT_DEBUG_MSAN STATUS_DEBUG_MSAN -fno-omit-frame-pointer)
# UBSan does not link with vptr enabled due to a problem with references from PeakControllerEffect
# not being found by PeakController
add_sanitizer(undefined "GNU|Clang" WANT_DEBUG_UBSAN STATUS_DEBUG_UBSAN -fno-sanitize=vptr)
# RealtimeSanitizer (R7.2): the checks only run inside an lmms::RealtimeScope (include/RealtimeScope.h),
# which LMMS_RTSAN switches on.
add_sanitizer(realtime "Clang" WANT_DEBUG_RTSAN STATUS_DEBUG_RTSAN)
if(STATUS_DEBUG_RTSAN STREQUAL "Enabled")
	add_compile_definitions(LMMS_RTSAN=1)
endif()

# Add warning and error flags
include(ErrorFlags)

# use ccache
include(CompileCache)

# Optional WASM DSP sandbox. The dependency is strictly optional: without the
# wasmtime C API on the find path this configures cleanly with the feature off.
if(WANT_WASM)
	FIND_PACKAGE(Wasmtime)
	if(Wasmtime_FOUND)
		SET(STATUS_WASM "Enabled")
	else()
		SET(WANT_WASM OFF)
		SET(STATUS_WASM "Disabled (wasmtime C API not found; set WASMTIME_ROOT)")
	endif()
else()
	SET(STATUS_WASM "Disabled")
endif()

# Ableton Link (WF-051, docs/LINK-SYNC.md): the vendored reference library in
# src/3rdparty/ableton-link (Link 4.1, GPL-2.0-or-later, with the standalone asio
# it bundles, BSL-1.0 - see README.lmms there). Header-only, so there is nothing to
# find: the option decides whether the link.* commands speak real Ableton Link
# (ON) or fall back to the zene-link-style model that only other Zene instances
# understand (OFF). The one platform it is refused on is a MinGW cross build from
# a case-sensitive host: Link's Windows headers include <Windows.h>, which the
# cross toolchain spells <windows.h>, so the fallback is chosen there and said so.
if(WANT_ABLETON_LINK)
	if(MINGW AND NOT CMAKE_HOST_WIN32)
		SET(LMMS_HAVE_ABLETON_LINK FALSE)
		SET(STATUS_ABLETON_LINK "not built: a MinGW cross build cannot compile Link's <Windows.h> includes; the zene-link-style fallback is used")
	else()
		SET(LMMS_HAVE_ABLETON_LINK TRUE)
		SET(STATUS_ABLETON_LINK "OK (vendored Ableton Link 4.1)")
	endif()
else()
	SET(LMMS_HAVE_ABLETON_LINK FALSE)
	SET(STATUS_ABLETON_LINK "not built as requested (the zene-link-style fallback is used)")
endif()

# make sub-directories
ADD_SUBDIRECTORY(cmake)
ADD_SUBDIRECTORY(src)
ADD_SUBDIRECTORY(plugins)
ADD_SUBDIRECTORY(tests)
ADD_SUBDIRECTORY(data)

# install tasks
ADD_SUBDIRECTORY(cmake/install)

# install headers

IF(LMMS_BUILD_LINUX)
	# The public header install root follows the product name: it was "include/lmms/"
	# (the retired name) while every other install destination had already been renamed.
	INSTALL(FILES ${LMMS_INCLUDES}
		"${CMAKE_BINARY_DIR}/lmmsconfig.h"
		"${CMAKE_BINARY_DIR}/lmmsversion.h"
		"${CMAKE_SOURCE_DIR}/src/gui/embed.cpp"
		DESTINATION "include/${PROJECT_NAME}/")
ENDIF(LMMS_BUILD_LINUX)

#
# add distclean-target
#
ADD_CUSTOM_TARGET(distclean
			COMMAND make clean
			COMMAND rm -rf `find -name cmake_install.cmake` `find -name Makefile` `find -type d -name CMakeFiles` CMakeCache.txt lmmsconfig.h)

#
# add tarball-target
#
SET(TMP "${CMAKE_PROJECT_NAME}-${VERSION}")
ADD_CUSTOM_TARGET(dist
			COMMAND make clean
			COMMAND rm -rf "${TMP}"
			COMMAND mkdir -p "${TMP}"
			COMMAND cp CMakeLists.txt LICENSE.txt INSTALL.txt README.md "${TMP}"
			COMMAND cp -r buildtools cmake data doc include plugins src "${TMP}"
			COMMAND rm -rf `find "${TMP}" -name cmake_install.cmake` `find "${TMP}" -name Makefile` `find "${TMP}" -type d -name CMakeFiles` "${TMP}/CMakeCache.txt"
			COMMAND tar cjf ${CMAKE_PROJECT_NAME}-${VERSION}-src.tar.bz2 "${TMP}"
			COMMAND rm -rf "${TMP}")


#
# add uninstall-target
#
ADD_CUSTOM_TARGET(uninstall
	COMMAND ${CMAKE_COMMAND} -DCMAKE_INSTALL_PREFIX="${CMAKE_INSTALL_PREFIX}" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/uninstall.cmake"
)

#
# display configuration information
#

MESSAGE("\n"
"Installation Summary\n"
"--------------------\n"
"* Install Directory           : ${CMAKE_INSTALL_PREFIX}\n"
)

MESSAGE(
"Supported audio interfaces\n"
"--------------------------\n"
"* ALSA                        : ${STATUS_ALSA}\n"
"* JACK                        : ${STATUS_JACK}\n"
"* OSS                         : ${STATUS_OSS}\n"
"* Sndio                       : ${STATUS_SNDIO}\n"
"* Rubber Band stretch         : ${STATUS_RUBBERBAND}\n"
"* AAF import (LibAAF)         : ${STATUS_LIBAAF}\n"
"* FFmpeg video track          : ${STATUS_FFMPEG}\n"
"* PortAudio                   : ${STATUS_PORTAUDIO}\n"
"* libsoundio                  : ${STATUS_SOUNDIO}\n"
"* PulseAudio                  : ${STATUS_PULSEAUDIO}\n"
"* SDL                         : ${STATUS_SDL}\n"
)

MESSAGE(
"Supported MIDI interfaces\n"
"-------------------------\n"
"* ALSA                        : ${STATUS_ALSA}\n"
"* OSS                         : ${STATUS_OSS}\n"
"* Sndio                       : ${STATUS_SNDIO}\n"
"* JACK                        : ${STATUS_JACK}\n"
"* WinMM                       : ${STATUS_WINMM}\n"
"* AppleMidi                   : ${STATUS_APPLEMIDI}\n"
)

MESSAGE(
"Supported file formats for project export\n"
"-----------------------------------------\n"
"* WAVE                        : OK\n"
"* FLAC                        : OK\n"
"* OGG/VORBIS                  : ${STATUS_OGGVORBIS}\n"
"* MP3/Lame                    : ${STATUS_MP3LAME}\n"
)

MESSAGE(
"Optional plugins\n"
"----------------\n"
"* Lv2 plugins                 : ${STATUS_LV2}\n"
"* SUIL for plugin UIs         : ${STATUS_SUIL}\n"
"* ZynAddSubFX instrument      : ${STATUS_ZYN}\n"
"* Carla Patchbay & Rack       : ${STATUS_CARLA}\n"
"* SoundFont2 player           : ${STATUS_FLUIDSYNTH}\n"
"* Sid instrument              : ${STATUS_SID}\n"
"* Stk Mallets                 : ${STATUS_STK}\n"
"* VST plugin host             : ${STATUS_VST}\n"
"  * 32-bit Windows host       : ${STATUS_VST_32}\n"
"  * 64-bit Windows host       : ${STATUS_VST_64}\n"
"* CALF LADSPA plugins         : ${STATUS_CALF}\n"
"* CAPS LADSPA plugins         : ${STATUS_CAPS}\n"
"* CMT LADSPA plugins          : ${STATUS_CMT}\n"
"* TAP LADSPA plugins          : ${STATUS_TAP}\n"
"* SWH LADSPA plugins          : ${STATUS_SWH}\n"
"* GIG player                  : ${STATUS_GIG}\n"
)

MESSAGE(
"Developer options\n"
"-----------------------------------------\n"
"* Debug FP exceptions               : ${STATUS_DEBUG_FPE}\n"
"* Debug using AddressSanitizer      : ${STATUS_DEBUG_ASAN}\n"
"* Debug using ThreadSanitizer       : ${STATUS_DEBUG_TSAN}\n"
"* Debug using RealtimeSanitizer     : ${STATUS_DEBUG_RTSAN}\n"
"* Debug using MemorySanitizer       : ${STATUS_DEBUG_MSAN}\n"
"* Debug using UBSanitizer           : ${STATUS_DEBUG_UBSAN}\n"
"* Debug packaging commands          : ${STATUS_DEBUG_CPACK}\n"
"* Profile using GNU profiler        : ${STATUS_GPROF}\n"
"* Test coverage instrumentation     : ${STATUS_COVERAGE}\n"
"* Debug assertions                  : ${STATUS_ASSERTIONS}\n"
"* Experimental Qt6 support          : ${STATUS_QT6}\n"
"* WASM DSP sandbox                  : ${STATUS_WASM}\n"
"* Ableton Link session sync         : ${STATUS_ABLETON_LINK}\n"
)

MESSAGE(
"\n"
"-----------------------------------------------------------------\n"
"IMPORTANT:\n"
"after installing missing packages, remove CMakeCache.txt before\n"
"running cmake again!\n"
"-----------------------------------------------------------------\n"
"\n\n")

SET(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION "${BIN_DIR}")
if(MSVC)
	# We can't set this on the install time according to the configuration
	SET(CMAKE_INSTALL_DEBUG_LIBRARIES TRUE)
	SET(CMAKE_INSTALL_UCRT_LIBRARIES TRUE)
endif()
INCLUDE(InstallRequiredSystemLibraries)
