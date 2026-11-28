# Native VST3 INSTRUMENT hosting (post-alpha instrument-hosting lane).
#
# The Steinberg VST3 SDK is MIT licensed since 3.8; it is not vendored. See
# ../../cmake/modules/Vst3Sdk.cmake for the pin (v3.8.1_build_84) and the
# exact subset of SDK sources compiled into lmms_vst3_sdk, and
# ../../docs/VST3-INSTRUMENT-HOSTING.md for what this plug-in does, what it
# does not do yet, and the evidence for both.
#
# Why this is a separate module rather than a second class in vst3effect.so:
# one shared library exposes exactly one descriptor, named after the file
# (src/core/PluginFactory.cpp:177-185), and a sub-plugin browser needs its own
# descriptor of type Instrument. The host sources are therefore shared the way
# the one-descriptor rule allows - by compiling the same files into both
# targets. The test harnesses in this repository already do exactly that for
# other plug-ins (tests/CMakeLists.txt:526-535, the CLAP lane), so this is the
# established shape rather than a new one.
SET(LMMS_VST3_SDK_PATH "${CMAKE_BINARY_DIR}/vst3sdk"
	CACHE PATH "Steinberg VST3 SDK checkout (>= 3.8)")
SET(WANT_VST3 "AUTO" CACHE STRING "Build native VST3 hosting: AUTO, ON or OFF")

IF(WANT_VST3 STREQUAL "OFF")
	MESSAGE(STATUS "VST3 hosting disabled (-DWANT_VST3=OFF)")
	RETURN()
ENDIF()
IF(WANT_VST3 STREQUAL "AUTO" AND NOT EXISTS "${LMMS_VST3_SDK_PATH}/LICENSE.txt")
	MESSAGE(STATUS "VST3 hosting skipped: no SDK at '${LMMS_VST3_SDK_PATH}' "
		"(clone instructions in cmake/modules/Vst3Sdk.cmake, then re-run cmake)")
	RETURN()
ENDIF()

INCLUDE(Vst3Sdk)

SET(LMMS_VST3_HOST_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../Vst3Effect")

SET(LMMS_VST3_INSTRUMENT_SOURCES
	Vst3Instrument.cpp
	Vst3InstrumentIsolation.cpp
	Vst3InstrumentView.cpp
	${LMMS_VST3_HOST_DIR}/Vst3BusMap.cpp
	# Q050-265.1: the client half of an isolated instance (one process per plug-in).
	${LMMS_VST3_HOST_DIR}/Vst3ClientHost.cpp
	${LMMS_VST3_HOST_DIR}/Vst3ClientHostExport.cpp
	${LMMS_VST3_HOST_DIR}/Vst3Host.cpp
	${LMMS_VST3_HOST_DIR}/Vst3HostParameters.cpp
	${LMMS_VST3_HOST_DIR}/Vst3HostReports.cpp
	${LMMS_VST3_HOST_DIR}/Vst3EditorSession.cpp
	${LMMS_VST3_HOST_DIR}/Vst3MidiEvent.cpp
	${LMMS_VST3_HOST_DIR}/Vst3MidiMapping.cpp
	${LMMS_VST3_HOST_DIR}/Vst3Parameter.cpp
	${LMMS_VST3_HOST_DIR}/Vst3SubPluginFeatures.cpp
	# Q050-265.1 round 3: the link's segments come from SharedMemory, and this
	# module must carry that definition itself - a host that does not export it
	# (the integration test's binary did not) left the module with an undefined
	# symbol the moment an instance started a client. The client executable
	# carries it for the same reason.
	${CMAKE_SOURCE_DIR}/src/common/SharedMemory.cpp
)

# Vst3Parameter.h is moc'ed by both VST3 plug-in targets; each module carries
# its own copy of the generated code, which is why this works at all.
SET(LMMS_VST3_INSTRUMENT_MOCFILES
	Vst3Instrument.h
	Vst3InstrumentView.h
	${LMMS_VST3_HOST_DIR}/Vst3Parameter.h
)

INCLUDE_DIRECTORIES("${LMMS_VST3_HOST_DIR}")

BUILD_PLUGIN(vst3instrument
	${LMMS_VST3_INSTRUMENT_SOURCES}
	MOCFILES
		${LMMS_VST3_INSTRUMENT_MOCFILES}
	EMBEDDED_RESOURCES
		"${CMAKE_CURRENT_SOURCE_DIR}/logo.png"
)

TARGET_LINK_LIBRARIES(vst3instrument lmms_vst3_sdk)

IF(MSVC)
	# Same collision as vst3effect, and the same reasoning: this module links the executable's import
	# library, whose export list CMake generates from every external symbol in zene.exe's objects
	# (ENABLE_EXPORTS + Source/bindexplib.cxx) without filtering template or inline members, while the
	# host TU instantiates the same members. See plugins/Vst3Effect/CMakeLists.txt for the full note,
	# why pimpl-ing the buffer member would NOT remove those symbols, and the precedent in
	# plugins/NeuralAmp/CMakeLists.txt.
	TARGET_LINK_OPTIONS(vst3instrument PRIVATE /FORCE:MULTIPLE)
ENDIF()
