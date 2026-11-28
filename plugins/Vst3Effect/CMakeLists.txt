# Native VST3 hosting (task #581). The Steinberg VST3 SDK is MIT licensed
# since 3.8; it is not vendored, see ../../cmake/modules/Vst3Sdk.cmake for the
# pin (v3.8.1_build_84) and the exact subset of SDK sources used.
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

SET(LMMS_VST3_EFFECT_SOURCES
	Vst3BusMap.cpp
	# Q050-265.1: Vst3Effect owns a vst3::ClientHost, and a plug-in module is
	# dlopened into the host process, so the host side of the out-of-process link
	# is compiled into the module rather than expected from the executable.
	Vst3ClientHost.cpp
	# Q050-265.1 round 3: the export barrier, the dropped-event count and the test
	# seams - split out of Vst3ClientHost.cpp at the tree's 500-line ratchet.
	Vst3ClientHostExport.cpp
	Vst3Effect.cpp
	Vst3MidiEvent.cpp
	Vst3MidiMapping.cpp
	Vst3EffectControlDialog.cpp
	Vst3EffectControls.cpp
	Vst3Host.cpp
	Vst3HostParameters.cpp
	Vst3HostReports.cpp
	Vst3EditorSession.cpp
	Vst3Parameter.cpp
	Vst3SubPluginFeatures.cpp
)

SET(LMMS_VST3_EFFECT_MOCFILES
	Vst3Effect.h
	Vst3EffectControlDialog.h
	Vst3EffectControls.h
	Vst3Parameter.h
)

BUILD_PLUGIN(vst3effect
	${LMMS_VST3_EFFECT_SOURCES}
	MOCFILES
		${LMMS_VST3_EFFECT_MOCFILES}
	EMBEDDED_RESOURCES
		"${CMAKE_CURRENT_SOURCE_DIR}/logo.png"
)

TARGET_LINK_LIBRARIES(vst3effect lmms_vst3_sdk)

# --- the client process (Q050-265.1, out-of-process VST3 hosting) -----------
# ONE VST3 instance per process. It compiles the same host sources the module
# does and nothing of the engine: the client knows a module, a class id, a state
# chunk and a geometry, and the project stays in the host process. The reason it
# is a separate executable rather than a mode of `zene` is the point of the
# feature: the process the plug-in's process() runs in must not be the process
# that owns the song.
add_executable(zene-vst3-client
	client/Vst3HostClient.cpp
	Vst3BusMap.cpp
	Vst3Host.cpp
	Vst3HostParameters.cpp
	Vst3HostReports.cpp
	Vst3EditorSession.cpp
	Vst3MidiEvent.cpp
	Vst3MidiMapping.cpp
	${CMAKE_SOURCE_DIR}/src/core/PluginHostChunking.cpp
	${CMAKE_SOURCE_DIR}/src/core/PluginEditorHost.cpp
	${CMAKE_SOURCE_DIR}/src/common/SharedMemory.cpp
)
# The core sources above are compiled into THIS target, so its own compilation
# must see the export header's static branch (the same reason Vst3HostTest sets
# it: STATIC_COMPILE_DEFINITIONS only reaches targets that LINK the library).
target_compile_definitions(zene-vst3-client PRIVATE LMMS_STATIC_DEFINE)
target_include_directories(zene-vst3-client PRIVATE
	${CMAKE_BINARY_DIR}
	${CMAKE_BINARY_DIR}/src
	${CMAKE_SOURCE_DIR}/include
	${CMAKE_CURRENT_SOURCE_DIR}
)
target_compile_features(zene-vst3-client PRIVATE cxx_std_20)
target_link_libraries(zene-vst3-client PRIVATE
	lmms_vst3_sdk
	${QT_LIBRARIES}
	${CMAKE_DL_LIBS}
)
install(TARGETS zene-vst3-client RUNTIME DESTINATION "${PLUGIN_DIR}")
# Needed to deploy the client's dependencies beside it (the same bookkeeping
# RemoteZynAddSubFx does for the Zyn client).
set_property(GLOBAL APPEND PROPERTY PLUGINS_BUILT "zene-vst3-client")

IF(MSVC)
	# This module links the executable's import library (zene.lib), which offers definitions of the
	# same std::vector<float> members Vst3Host.cpp.obj instantiates itself, so the link collides:
	#   zene.lib(zene.exe) : error LNK2005: "public: __cdecl std::vector<float,...>::~vector(...)"
	#                        already defined in Vst3Host.cpp.obj
	#   plugins\vst3effect.dll : fatal error LNK1169: one or more multiply defined symbols found
	#
	# WHY zene.lib carries them, checked against the source rather than inferred from the error: the
	# export side is CMake's, not an LMMS export macro. src/CMakeLists.txt:255 sets ENABLE_EXPORTS ON on
	# the executable, and on Windows CMake generates that import library's export list by walking the
	# COFF symbol tables of every object that goes into zene.exe and keeping every external symbol with
	# a non-zero section number (CMake Source/bindexplib.cxx, DumpExternalsObjects(); the only filters
	# are ??_G/??_E deleting destructors, dotted names, managed-code symbols and C++ operators declared
	# extern "C"). Inline and class-template members are NOT filtered, so every std::vector<float>
	# member any of the executable's own TUs instantiate (src/core/MasteringJob.cpp:270,307,
	# src/core/fft_helpers.cpp, src/core/SampleDecoder.cpp:160, ...) is exported and offered as a
	# definition. cmake/modules/BuildPlugin.cmake:54 links 'zene' into every plug-in module.
	#
	# Both definitions are the same STL implementation from the same toolchain, so collapsing them
	# changes nothing at runtime, and the flag is scoped to this target so it cannot hide a duplicate
	# anywhere else. Precedent and the same honest limit: plugins/NeuralAmp/CMakeLists.txt lines 51-73,
	# and that module links successfully in the very job that fails here -- [2103/2190] Linking CXX
	# shared module plugins\neuralamp.dll, about a second before this failure -- so the flag's effect
	# in this tree is observed, not assumed.
	#
	# WHAT DOES NOT FIX IT, and why the export-macro/pimpl route recorded beside the NeuralAmp
	# collision is not an option: the tree contains no "extern template" and no explicit instantiation
	# of a std container, and the only LMMS_EXPORT'ed class deriving from one is
	# include/ValueBuffer.h:37 -- but the three colliding symbols are instantiated by ordinary STL use
	# in the executable's own TUs, which CMake exports unfiltered (see above). Pimpl-ing a
	# std::vector<float> member of Vst3Host.h, or defining a destructor out of line, therefore leaves
	# every one of them in zene.exe. The durable fixes are a filtered export list for the executable or
	# moving the plug-in-facing host API into a DLL; neither is testable without a Windows CI loop,
	# which is why this module keeps the scoped flag. Each collapsed symbol still appears as LNK4006 in
	# the build log, so what the flag hides stays auditable.
	TARGET_LINK_OPTIONS(vst3effect PRIVATE /FORCE:MULTIPLE)
ENDIF()
