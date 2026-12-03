# The VST3 isolation probe: a purpose-built, in-tree MIT fixture for
# out-of-process VST3 hosting (Q050-265.1). It is the subject of
# Vst3IsolationTest.
#
# WHAT IT IS FOR. The feature is "a plug-in crash must not take the project
# down", and the only honest subject for that is a plug-in that really crashes
# in its own process(): this fixture's `Crash` parameter asks it to write
# through a null pointer on its next process() call. It also reports a `Marker`
# read-only parameter whose value comes from its own state chunk, so a test can
# tell "the client restored the saved state" from "the client started with
# defaults" by reading what the isolated instance reports.
#
# The bundle layout, the per-platform entry point and the configure-time checks
# below are the same three pieces tests/data/vst3-chunk-probe/CMakeLists.txt
# uses (and, in its own comment, documents in full): the loader's contract is
# the same for every fixture in this directory, and a second invention here
# would only be a second thing to get wrong. It is NEVER installed.
#
execute_process(COMMAND uname -m
	OUTPUT_VARIABLE LMMS_VST3_TEST_MACHINE
	OUTPUT_STRIP_TRAILING_WHITESPACE
	ERROR_QUIET)
if(NOT LMMS_VST3_TEST_MACHINE)
	set(LMMS_VST3_TEST_MACHINE "${CMAKE_SYSTEM_PROCESSOR}")
endif()

# On Windows the arch directory is the TARGET's, which is what the SDK's loader
# compiles in (_M_ARM64 -> "arm64-win"): hosted windows-arm64 (run 36747963198)
# runs MSYS2, whose `uname -m` is an emulated x86_64 program, so the bundle was
# laid out as x86_64-win and LoadLibraryW found no module in arm64-win. Ask the
# compiler instead; x86_64 targets keep the machine word they had.
if(WIN32)
	include(CheckCXXSourceCompiles)
	check_cxx_source_compiles("
#if !(defined(_M_ARM64) || defined(__aarch64__)) || defined(_M_ARM64EC)
#error not a native ARM64 target
#endif
int main() { return 0; }" LMMS_VST3_FIXTURE_TARGET_ARM64)
	if(LMMS_VST3_FIXTURE_TARGET_ARM64)
		set(LMMS_VST3_TEST_MACHINE "ARM64")
	endif()
endif()

set(LMMS_VST3_ISOLATION_PROBE_NAME "vst3-isolation-probe")
set(LMMS_VST3_ISOLATION_PROBE_BUNDLE_DIR
	"${CMAKE_CURRENT_BINARY_DIR}/${LMMS_VST3_ISOLATION_PROBE_NAME}.vst3")

if(APPLE)
	# Contents/MacOS/<stem>, plus the Info.plist whose CFBundleExecutable has to
	# name that same stem for CFBundle to find it.
	set(LMMS_VST3_ISOLATION_PROBE_BUNDLE_SUBDIR "Contents/MacOS")
	set(LMMS_VST3_ISOLATION_PROBE_BUNDLE_FILE "${LMMS_VST3_ISOLATION_PROBE_NAME}")
	set(LMMS_VST3_ISOLATION_PROBE_ENTRY_MAIN
		"${LMMS_VST3_SDK_PATH}/public.sdk/source/main/macmain.cpp")
	configure_file("${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in"
		"${CMAKE_CURRENT_BINARY_DIR}/bundle-Info.plist" @ONLY)
elseif(WIN32)
	# The arch directory the SDK's Windows loader looks in, spelled the way IT
	# spells it (module_win32.cpp:85-110): a name of our own invention here is a
	# bundle the loader never opens. `uname -m` answers x86_64 under Git Bash;
	# where it is absent or silent, CMAKE_SYSTEM_PROCESSOR is the generator's own
	# architecture word - AMD64 on MSVC x64, ARM64 on MSVC/LLVM arm64 - and the
	# fallback above takes it. Anything outside this mapping is reported rather
	# than guessed.
	if(LMMS_VST3_TEST_MACHINE MATCHES "^(x86_64|X86_64|amd64|AMD64)$")
		set(LMMS_VST3_ISOLATION_PROBE_WIN_ARCH "x86_64-win")
	elseif(LMMS_VST3_TEST_MACHINE MATCHES "^(arm64|ARM64|aarch64|AARCH64)$")
		set(LMMS_VST3_ISOLATION_PROBE_WIN_ARCH "arm64-win")
	elseif(LMMS_VST3_TEST_MACHINE MATCHES "^(x86|X86|i386|i686)$")
		set(LMMS_VST3_ISOLATION_PROBE_WIN_ARCH "x86-win")
	else()
		message(WARNING
			"VST3 test fixture: unrecognised machine '${LMMS_VST3_TEST_MACHINE}': "
			"laying the bundle out as Contents/${LMMS_VST3_TEST_MACHINE}-win, "
			"which the SDK's Windows loader will not open - add the architectureString "
			"this SDK uses (module_win32.cpp:85-110) to the mapping above.")
		set(LMMS_VST3_ISOLATION_PROBE_WIN_ARCH "${LMMS_VST3_TEST_MACHINE}-win")
	endif()
	set(LMMS_VST3_ISOLATION_PROBE_BUNDLE_SUBDIR "Contents/${LMMS_VST3_ISOLATION_PROBE_WIN_ARCH}")
	# A Windows VST3 module is a PE DLL under the .vst3 extension, and the loader
	# takes the file name from the bundle directory's own name.
	set(LMMS_VST3_ISOLATION_PROBE_BUNDLE_FILE
		"${LMMS_VST3_ISOLATION_PROBE_NAME}.vst3")
	set(LMMS_VST3_ISOLATION_PROBE_ENTRY_MAIN
		"${LMMS_VST3_SDK_PATH}/public.sdk/source/main/dllmain.cpp")
else()
	set(LMMS_VST3_ISOLATION_PROBE_BUNDLE_SUBDIR
		"Contents/${LMMS_VST3_TEST_MACHINE}-linux")
	set(LMMS_VST3_ISOLATION_PROBE_BUNDLE_FILE "${LMMS_VST3_ISOLATION_PROBE_NAME}.so")
	set(LMMS_VST3_ISOLATION_PROBE_ENTRY_MAIN
		"${LMMS_VST3_SDK_PATH}/public.sdk/source/main/linuxmain.cpp")
endif()

set(LMMS_VST3_ISOLATION_PROBE_BUNDLE_BIN
	"${LMMS_VST3_ISOLATION_PROBE_BUNDLE_DIR}/${LMMS_VST3_ISOLATION_PROBE_BUNDLE_SUBDIR}/${LMMS_VST3_ISOLATION_PROBE_BUNDLE_FILE}")

# --- the contract, asserted where it can be asserted ------------------------
# Neither the macOS nor the Windows half of this fixture can be exercised on a
# Linux box, so the one part of the contract checkable at CONFIGURE time is
# checked here: the entry-point translation unit has to be in the pinned
# checkout. A wrong path here is otherwise a module that builds, lays out, and
# then fails on a platform only CI runs.
if(NOT EXISTS "${LMMS_VST3_ISOLATION_PROBE_ENTRY_MAIN}")
	message(FATAL_ERROR
		"The VST3 chunk probe needs the SDK's ${CMAKE_SYSTEM_NAME} entry point, "
		"and ${LMMS_VST3_ISOLATION_PROBE_ENTRY_MAIN} is not in the pinned checkout at "
		"LMMS_VST3_SDK_PATH (${LMMS_VST3_SDK_PATH}). Each loader resolves a "
		"different symbol - ModuleEntry (Linux), bundleEntry/bundleExit (macOS), "
		"GetPluginFactory/InitDll (Windows) - and the SDK selects the same three "
		"files by platform in cmake/modules/SMTG_AddSMTGLibrary.cmake:186-206.")
endif()

if(WIN32)
	get_filename_component(LMMS_VST3_ISOLATION_PROBE_BUNDLE_STEM
		"${LMMS_VST3_ISOLATION_PROBE_BUNDLE_DIR}" NAME)
	if(NOT LMMS_VST3_ISOLATION_PROBE_BUNDLE_FILE STREQUAL LMMS_VST3_ISOLATION_PROBE_BUNDLE_STEM)
		message(FATAL_ERROR
			"The Windows VST3 loader opens <bundle>/Contents/<arch>/<bundle "
			"directory name> (module_win32.cpp:152-166), so the fixture's file "
			"name (${LMMS_VST3_ISOLATION_PROBE_BUNDLE_FILE}) has to be the bundle "
			"directory's own (${LMMS_VST3_ISOLATION_PROBE_BUNDLE_STEM}).")
	endif()
endif()

# --- plug-in-side SDK sources (third-party) --------------------------------
# An OBJECT library, not a STATIC one, on purpose: a .vst3 module is loaded by
# dlopen/LoadLibrary/CFBundle, so nothing inside it references ModuleEntry /
# bundleEntry / InitDll. In a static library the linker would therefore drop the
# entry-point object entirely and the module would load with "does not export the
# required 'ModuleEntry' function" on Linux, "'bundleEntry'" on macOS, or with no
# InitDll on Windows. Object libraries are always linked whole.
add_library(${LMMS_VST3_ISOLATION_PROBE_NAME}-sdkbase OBJECT
	"${LMMS_VST3_SDK_PATH}/public.sdk/source/common/pluginview.cpp"
	"${LMMS_VST3_ISOLATION_PROBE_ENTRY_MAIN}"
	"${LMMS_VST3_SDK_PATH}/public.sdk/source/main/moduleinit.cpp"
	"${LMMS_VST3_SDK_PATH}/public.sdk/source/main/pluginfactory.cpp"
	"${LMMS_VST3_SDK_PATH}/public.sdk/source/vst/vstbus.cpp"
	"${LMMS_VST3_SDK_PATH}/public.sdk/source/vst/vstcomponentbase.cpp"
	"${LMMS_VST3_SDK_PATH}/public.sdk/source/vst/vstparameters.cpp"
	"${LMMS_VST3_SDK_PATH}/public.sdk/source/vst/vstsinglecomponenteffect.cpp"
)
target_link_libraries(${LMMS_VST3_ISOLATION_PROBE_NAME}-sdkbase PUBLIC lmms_vst3_sdk)
target_compile_features(${LMMS_VST3_ISOLATION_PROBE_NAME}-sdkbase PUBLIC cxx_std_17)
set_target_properties(${LMMS_VST3_ISOLATION_PROBE_NAME}-sdkbase PROPERTIES
	POSITION_INDEPENDENT_CODE ON
	SYSTEM ON)

# --- the fixture ------------------------------------------------------------
add_library(${LMMS_VST3_ISOLATION_PROBE_NAME} MODULE
	vst3-isolation-probe.cpp
)
set_target_properties(${LMMS_VST3_ISOLATION_PROBE_NAME} PROPERTIES
	PREFIX ""
	OUTPUT_NAME "${LMMS_VST3_ISOLATION_PROBE_NAME}"
)
target_link_libraries(${LMMS_VST3_ISOLATION_PROBE_NAME} PRIVATE
	${LMMS_VST3_ISOLATION_PROBE_NAME}-sdkbase)

# Lay the module out as the SDK's loader expects it - the Linux tree, the
# CFBundle macOS's CFBundleCreate() requires (whose Info.plist names the stem), or
# the Windows package module_win32.cpp::loadAsPackage() opens.
set(LMMS_VST3_ISOLATION_PROBE_LAYOUT_STEPS
	COMMAND ${CMAKE_COMMAND} -E make_directory
		"${LMMS_VST3_ISOLATION_PROBE_BUNDLE_DIR}/${LMMS_VST3_ISOLATION_PROBE_BUNDLE_SUBDIR}"
	COMMAND ${CMAKE_COMMAND} -E copy_if_different
		"$<TARGET_FILE:${LMMS_VST3_ISOLATION_PROBE_NAME}>"
		"${LMMS_VST3_ISOLATION_PROBE_BUNDLE_BIN}")
if(APPLE)
	list(APPEND LMMS_VST3_ISOLATION_PROBE_LAYOUT_STEPS
		COMMAND ${CMAKE_COMMAND} -E copy_if_different
			"${CMAKE_CURRENT_BINARY_DIR}/bundle-Info.plist"
			"${LMMS_VST3_ISOLATION_PROBE_BUNDLE_DIR}/Contents/Info.plist")
endif()
add_custom_command(TARGET ${LMMS_VST3_ISOLATION_PROBE_NAME} POST_BUILD
	${LMMS_VST3_ISOLATION_PROBE_LAYOUT_STEPS}
	COMMENT "Laying out the ${LMMS_VST3_ISOLATION_PROBE_NAME}.vst3 bundle")

# The test lives in ../.. (tests/CMakeLists.txt) so that it sits with the other
# plug-in test executables; it needs this path, and variables do not travel up a
# directory level on their own.
set(LMMS_VST3_ISOLATION_PROBE_BUNDLE_DIR "${LMMS_VST3_ISOLATION_PROBE_BUNDLE_DIR}" PARENT_SCOPE)
