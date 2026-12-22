/*
 * PluginPortsMigrationTest.cpp - Part C (task #585) behaviour preservation
 *
 * Loads the migrated plugin modules built by the normal build and compares
 * their output against PluginPortsMigrationReference, which renders the same
 * input through the verbatim pre-migration (base commit 4ac5c3e38) sources in
 * tests/reference/. Both sides go through the production Effect API
 * (loadSettings + processAudioBuffer(AudioBus&)), so a sample difference can
 * only come from the migration.
 *
 * Windows: no test host can load the migrated modules (an MSVC module's
 * import descriptor names zene.exe - see the note on
 * testHostCanLoadPluginModules()), so every slot in this file skips there
 * rather than failing at the load. Linux/macOS run every assertion below
 * unchanged.
 *
 * This file is part of LMMS - https://lmms.io
 * Licensed under the GNU General Public License version 2 or later.
 */

#include "../core/PortableSync.h"
#include "PluginPortsHarness.h"
#include "plugins/Sid/SidPlaybackScheduler.h"
#include <sid.h>

#include "AudioPlugin.h"
#include "BasicFilters.h"
#include "EffectControls.h"
#include "Graph.h"
#include "RingBuffer.h"
#include "../../../plugins/MultitapEcho/MultitapEchoControlDialog.h"
#define private public
#include "../../../plugins/MultitapEcho/MultitapEcho.h"
#undef private
#define private public
#include "../../../plugins/DynamicsProcessor/DynamicsProcessor.h"
#undef private

#include <cstddef>
#include <atomic>
#include <cmath>
#include <cmath>
#include <algorithm>
#include <cmath>
#include <algorithm>
#include <cmath>
#include <cmath>
#include <array>
#include <thread>
#include <cmath>
#include "BasicFilters.h"

#include <cstdio>
#include <cstring>
#include <new>
#include <new>
#include <atomic>
#include <chrono>
#include <thread>
#include <algorithm>
#include <limits>
#include <cmath>
#include <limits>
#include <cstdlib>
#include <new>
#include <cstdint>
#include <type_traits>
#include <map>
#include <vector>
#include <memory>

#include <QByteArray>
#include <QFile>
#ifdef Q_OS_UNIX
#include <dlfcn.h>
#endif
#include <QDomDocument>
#include <QDir>
#include <QDomDocument>
#include <QDir>
#include <QFileInfo>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QApplication>
#include <QDialog>
#include <QLineEdit>
#include <QAbstractButton>
#include <QApplication>
#include <QDialog>
#include <QDomDocument>
#include <QLibrary>
#include <memory>
#include <QPushButton>
#include <QGroupBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QScrollArea>
#include <QString>
#include <QStringList>
#include <QTableView>
#include <QTimer>
#include <QTemporaryDir>
#include <QTimer>
#include <QTreeWidget>
#include <QWaitCondition>
#include <QDeadlineTimer>
#include <QtTest>
#include <type_traits>

#include "BasicFilters.h"
#include "../../../plugins/Xpressive/Xpressive.h"
#include "Engine.h"
#include "Ladspa2LMMS.h"
#include "DspEffectLibrary.h"
#include "EffectControls.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "Ladspa2LMMS.h"
#include "AudioDevice.h"
#include "PixmapButton.h"
#include "AudioDevice.h"
#include "PluginView.h"
#include "Plugin.h"
#include "plugins/Xpressive/ExprSynth.h"
#include "Hardware.h"
#include "InstrumentView.h"
#include "NotePlayHandle.h"
#define private public
#include "../../../plugins/Lb302/Lb302.h"
#undef private

// Delay builds Lfo.cpp into a MODULE target, so include its implementation
// here to exercise the constructor directly without adding a new test target.
#include "../../../plugins/Delay/Lfo.cpp"
#include "TempoSyncKnobModel.h"
#include "../../../plugins/Xpressive/ExprSynth.h"

namespace
{

std::atomic<std::size_t> allocationSizeToPoison{0};

}

namespace array_allocation_probe
{

struct Report
{
	std::size_t allocations = 0;
	std::size_t outstanding = 0;
	bool overflow = false;
};

constexpr std::size_t MaxTrackedPointers = 16;

thread_local bool g_tracking = false;
thread_local std::size_t g_size = 0;
thread_local std::size_t g_allocations = 0;
thread_local std::size_t g_outstanding = 0;
thread_local bool g_overflow = false;
thread_local void* g_pointers[MaxTrackedPointers]{};

void start(std::size_t size)
{
	g_size = size;
	g_allocations = 0;
	g_outstanding = 0;
	g_overflow = false;
	for (auto& pointer : g_pointers) { pointer = nullptr; }
	g_tracking = true;
}

Report stop()
{
	g_tracking = false;
	const Report report{g_allocations, g_outstanding, g_overflow};
	for (auto& pointer : g_pointers) { pointer = nullptr; }
	g_outstanding = 0;
	g_allocations = 0;
	g_size = 0;
	return report;
}

inline void allocation(void* pointer, std::size_t size)
{
	if (!g_tracking || size != g_size) { return; }
	++g_allocations;
	++g_outstanding;
	for (auto& tracked : g_pointers)
	{
		if (tracked == nullptr)
		{
			tracked = pointer;
			return;
		}
	}
	g_overflow = true;
}

inline void deallocation(void* pointer)
{
	if (pointer == nullptr || g_outstanding == 0) { return; }
	for (auto& tracked : g_pointers)
	{
		if (tracked == pointer)
		{
			tracked = nullptr;
			--g_outstanding;
			return;
		}
	}
}

} // namespace array_allocation_probe

void* operator new(std::size_t size)
{
	partc::RealtimeAllocationWatch::allocation();
	if (void* allocation = std::malloc(size == 0 ? 1 : size))
	{
		auto expectedSize = size;
		if (allocationSizeToPoison.compare_exchange_strong(expectedSize, 0,
			std::memory_order_relaxed))
		{
			std::memset(allocation, 0xa5, size);
		}
		return allocation;
	}
	throw std::bad_alloc{};
}

void* operator new[](std::size_t size)
{
	void* allocation = ::operator new(size);
	array_allocation_probe::allocation(allocation, size);
	return allocation;
}

void operator delete(void* allocation) noexcept
{
	partc::RealtimeAllocationWatch::deallocation();
	std::free(allocation);
}

void operator delete(void* allocation, std::size_t) noexcept
{
	::operator delete(allocation);
}

void operator delete[](void* allocation) noexcept
{
	array_allocation_probe::deallocation(allocation);
	::operator delete(allocation);
}

void operator delete[](void* allocation, std::size_t) noexcept
{
	array_allocation_probe::deallocation(allocation);
	::operator delete(allocation);
}

// ---------------------------------------------------------------------------
// The heap traffic of the rendering thread.
//
// The operator new above does NOT see the growth of a Qt container: Qt
// allocates the storage of a QList through malloc, inside QtCore, and that
// allocation never reaches the replaced operator new. The C allocator is
// replaced here as well, so that the growth of a container on the audio path
// is counted too.
// ---------------------------------------------------------------------------
namespace
{

struct HeapWatch
{
	inline static thread_local bool active = false;
	inline static thread_local std::size_t allocations = 0;
	inline static thread_local std::size_t deallocations = 0;

	static void begin() noexcept
	{
		allocations = 0;
		deallocations = 0;
		active = true;
	}

	static void end() noexcept { active = false; }

	static void allocated() noexcept { if (active) { ++allocations; } }
	static void deallocated() noexcept { if (active) { ++deallocations; } }
};

} // namespace

#ifdef Q_OS_UNIX

namespace
{

using MallocFn = void* (*)(std::size_t);
using CallocFn = void* (*)(std::size_t, std::size_t);
using ReallocFn = void* (*)(void*, std::size_t);
using FreeFn = void (*)(void*);

MallocFn g_malloc = nullptr;
CallocFn g_calloc = nullptr;
ReallocFn g_realloc = nullptr;
FreeFn g_free = nullptr;

// The allocations that happen while the real allocator is looked up are
// served from this static arena, so that the lookup cannot recurse.
constexpr std::size_t ArenaSize = 256 * 1024;
alignas(16) char g_arena[ArenaSize];
std::size_t g_arenaUsed = 0;
bool g_resolving = false;

void* arenaAlloc(std::size_t size)
{
	const std::size_t aligned = (size + 15u) & ~static_cast<std::size_t>(15u);
	if (g_arenaUsed + aligned > ArenaSize) { return nullptr; }
	void* const pointer = g_arena + g_arenaUsed;
	g_arenaUsed += aligned;
	return pointer;
}

bool isArenaPointer(const void* pointer)
{
	return pointer >= g_arena && pointer < g_arena + ArenaSize;
}

void resolveAllocators()
{
	if (g_resolving) { return; }
	g_resolving = true;
	g_malloc = reinterpret_cast<MallocFn>(dlsym(RTLD_NEXT, "malloc"));
	g_calloc = reinterpret_cast<CallocFn>(dlsym(RTLD_NEXT, "calloc"));
	g_realloc = reinterpret_cast<ReallocFn>(dlsym(RTLD_NEXT, "realloc"));
	g_free = reinterpret_cast<FreeFn>(dlsym(RTLD_NEXT, "free"));
	g_resolving = false;
}

} // namespace

extern "C" void* malloc(std::size_t size)
{
	if (g_resolving) { return arenaAlloc(size); }
	if (g_malloc == nullptr) { resolveAllocators(); }
	HeapWatch::allocated();
	return g_malloc(size);
}

extern "C" void* calloc(std::size_t count, std::size_t size)
{
	if (g_resolving) { return arenaAlloc(count * size); }
	if (g_calloc == nullptr) { resolveAllocators(); }
	HeapWatch::allocated();
	return g_calloc(count, size);
}

extern "C" void* realloc(void* pointer, std::size_t size)
{
	if (g_resolving) { return arenaAlloc(size); }
	if (g_realloc == nullptr) { resolveAllocators(); }
	if (isArenaPointer(pointer))
	{
		void* const fresh = g_malloc(size);
		std::memcpy(fresh, pointer, size);
		return fresh;
	}
	HeapWatch::allocated();
	return g_realloc(pointer, size);
}

extern "C" void free(void* pointer)
{
	if (pointer == nullptr || isArenaPointer(pointer)) { return; }
	HeapWatch::deallocated();
	if (g_free == nullptr) { resolveAllocators(); }
	g_free(pointer);
}

#endif // Q_OS_UNIX
// The audio-path lock regression drives the effect's own private processLock()/
// processUnlock(). A non-recursive QMutex cannot be acquired twice by the same
// thread, so a second successful claim is the deterministic evidence that the
// audio path takes no exclusive mutex - no thread, sleep or clock is involved.
#define private public
#include "../../../plugins/LadspaEffect/LadspaEffect.h"
#undef private
#include "../../../plugins/LadspaEffect/LadspaControlDialog.h"
#include "../../../plugins/LadspaEffect/LadspaMatrixControlDialog.h"
#include "../../../plugins/LadspaEffect/LadspaControls.h"
#include "LmmsTypes.h"
// Check ring bounds directly before the stale-bound path can reach undefined behavior.
#define private public
#include "../../../plugins/Flanger/MonoDelay.h"
#undef private
#include "../../../plugins/Flanger/MonoDelay.cpp"
#include "PluginView.h"
#include "PluginView.h"
#include "RmsHelper.h"
#include "PluginView.h"
#include "../../../plugins/Sf2Player/PatchPresetIteration.h"
#include "../../../plugins/Xpressive/Xpressive.h"
#include "../../../plugins/Xpressive/ExprSynth.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "../../../plugins/FrequencyShifter/FrequencyShifterEffect.h"
#include "AutomationClip.h"
#include "ProjectJournal.h"
#include "AudioPlugin.h"
#include "../../../plugins/DualFilter/DualFilterControls.h"
#define private public
#include "../../../plugins/DualFilter/DualFilter.h"
#undef private

namespace
{

using MainFn = lmms::Plugin* (*)(lmms::Model*, void*);

/*!
 * Captures the log messages the OWNING thread emits while the capture is
 * alive, so a test can prove that a path logs nothing. The messages are
 * counted and the first one is kept; they are not printed, so a failing run
 * stays readable. The state is thread-local: a message from another thread
 * (the render thread) is neither recorded nor raced on.
 */
class LogCapture
{
public:
	LogCapture() : m_previous(qInstallMessageHandler(&LogCapture::handler))
	{
		s_count = 0;
		s_first.clear();
	}
	~LogCapture() { qInstallMessageHandler(m_previous); }
	LogCapture(const LogCapture&) = delete;
	LogCapture& operator=(const LogCapture&) = delete;

	int count() const { return s_count; }
	QString first() const { return s_first; }

private:
	static void handler(QtMsgType, const QMessageLogContext&, const QString& message)
	{
		++s_count;
		if (s_first.isEmpty()) { s_first = message; }
	}

	inline static thread_local int s_count = 0;
	inline static thread_local QString s_first;
	QtMessageHandler m_previous = nullptr;
};

struct MigratedModule
{
	const char* plugin;
	const char* path;
};

/*! Paths injected by tests/CMakeLists.txt via $<TARGET_FILE:...>. */
auto migratedModules() -> const std::vector<MigratedModule>&
{
	static const std::vector<MigratedModule> modules{
		{"amplifier", PART_C_MIGRATED_amplifier},
		{"bassbooster", PART_C_MIGRATED_bassbooster},
		{"bitcrush", PART_C_MIGRATED_bitcrush},
		{"dualfilter", PART_C_MIGRATED_dualfilter},
		{"waveshaper", PART_C_MIGRATED_waveshaper},
		{"flanger", PART_C_MIGRATED_flanger},
		{"delay", PART_C_MIGRATED_delay},
		{"compressor", PART_C_MIGRATED_compressor},
		{"crossovereq", PART_C_MIGRATED_crossovereq},
		{"dynamicsprocessor", PART_C_MIGRATED_dynamicsprocessor},
		{"lomm", PART_C_MIGRATED_lomm},
		{"multitapecho", PART_C_MIGRATED_multitapecho},
		{"reverbsc", PART_C_MIGRATED_reverbsc},
		{"stereoenhancer", PART_C_MIGRATED_stereoenhancer},
		{"stereomatrix", PART_C_MIGRATED_stereomatrix},
		// Slice 3 (task #589)
		{"dispersion", PART_C_MIGRATED_dispersion},
		{"vectorscope", PART_C_MIGRATED_vectorscope},
		{"analyzer", PART_C_MIGRATED_analyzer},
		{"granularpitchshifter", PART_C_MIGRATED_granularpitchshifter},
		{"eq", PART_C_MIGRATED_eq},
		// Slice 7 (task #589)
		{"frequencyshifter", PART_C_MIGRATED_frequencyshifter},
		{"oscilloscope", PART_C_MIGRATED_oscilloscope},
		{"slewdistortion", PART_C_MIGRATED_slewdistortion},
	};
	return modules;
}

struct MigratedInstrument
{
	const char* plugin;
	const char* path;
};

/*! Instrument paths injected by tests/CMakeLists.txt via $<TARGET_FILE:...>. */
auto migratedInstruments() -> const std::vector<MigratedInstrument>&
{
	static const std::vector<MigratedInstrument> instruments{
		{"freeboy", PART_C_MIGRATED_freeboy},
		{"nes", PART_C_MIGRATED_nes},
		{"sid", PART_C_MIGRATED_sid},
		{"opulenz", PART_C_MIGRATED_opulenz},
		{"sfxr", PART_C_MIGRATED_sfxr},
		{"bitinvader", PART_C_MIGRATED_bitinvader},
		{"watsyn", PART_C_MIGRATED_watsyn},
		{"xpressive", PART_C_MIGRATED_xpressive},
		{"vibedstrings", PART_C_MIGRATED_vibedstrings},
		{"kicker", PART_C_MIGRATED_kicker},
		// Slice 5 (task #589)
		{"tripleoscillator", PART_C_MIGRATED_tripleoscillator},
		{"monstro", PART_C_MIGRATED_monstro},
		{"organic", PART_C_MIGRATED_organic},
		{"audiofileprocessor", PART_C_MIGRATED_audiofileprocessor},
		// Slice 6 (task #589)
		{"lb302", PART_C_MIGRATED_lb302},
		// Slice 8 (task #589): the asset-driven instruments. An entry exists
		// only when its CMake module was added, i.e. when the build has the
		// dependency AND the asset the harness needs to render it.
#ifdef PART_C_MIGRATED_sf2player
		{"sf2player", PART_C_MIGRATED_sf2player},
#endif
#ifdef PART_C_MIGRATED_malletsstk
		{"malletsstk", PART_C_MIGRATED_malletsstk},
#endif
#ifdef PART_C_MIGRATED_gigplayer
		{"gigplayer", PART_C_MIGRATED_gigplayer},
#endif
	};
	return instruments;
}

//! Finds a render by plugin name (the migrated and reference lists are
//! index-aligned, but the negative control looks modules up by name).
auto findRender(const std::vector<partc::PluginRender>& renders, const char* name)
	-> const partc::PluginRender*
{
	for (const auto& r : renders)
	{
		if (r.name == name)
		{
			return &r;
		}
	}
	return nullptr;
}

struct NesNoiseRender
{
	QString error;
	std::vector<float> samples;
};

// Single-streamed instrument whose play() heap-allocates each period, as a plugin
// does when it builds per-period scratch storage. Proves the realtime watch covers play().
class AllocatingSingleStreamInstrument final : public lmms::Instrument
{
public:
	explicit AllocatingSingleStreamInstrument(lmms::InstrumentTrack* track) :
		Instrument(track, nullptr, nullptr, Instrument::Flag::IsSingleStreamed)
	{
	}

	QString nodeName() const override { return QStringLiteral("allocatingsinglestreaminstrument"); }
	void saveSettings(QDomDocument&, QDomElement&) override {}
	void loadSettings(const QDomElement&) override {}
	lmms::gui::PluginView* instantiateView(QWidget*) override { return nullptr; }

	void play(lmms::SampleFrame*) override
	{
		m_scratch = std::make_unique<float[]>(ScratchSamples);
	}

private:
	static constexpr std::size_t ScratchSamples = 64;
	std::unique_ptr<float[]> m_scratch;
};

void renderInstrumentPeriods(lmms::Instrument& instrument, lmms::NotePlayHandle& note,
	lmms::f_cnt_t frames, int periods, std::vector<float>* output)
{
	std::vector<lmms::SampleFrame> buffer(static_cast<std::size_t>(frames));
	for (int period = 0; period < periods; ++period)
	{
		std::fill(buffer.begin(), buffer.end(), lmms::SampleFrame{0.0f, 0.0f});
		instrument.playNote(&note, std::span<lmms::SampleFrame>{buffer});
		if (output == nullptr) { continue; }
		for (const auto& sample : buffer)
		{
			output->push_back(sample.left());
			output->push_back(sample.right());
		}
	}
}

NesNoiseRender renderNesNoiseTail(bool noteFrequencyMode, bool quantized,
	bool toggleNoteFrequencyMode, bool toggleQuantization)
{
	QLibrary library{QString::fromUtf8(PART_C_MIGRATED_nes)};
	library.setLoadHints(QLibrary::PreventUnloadHint);
	if (!library.load()) { return {library.errorString(), {}}; }
	auto entry = reinterpret_cast<MainFn>(library.resolve("lmms_plugin_main"));
	if (entry == nullptr) { return {library.errorString(), {}}; }

	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	std::unique_ptr<lmms::Instrument> instrument{
		static_cast<lmms::Instrument*>(entry(track.get(), nullptr))};
	if (!instrument) { return {QStringLiteral("NES instrument creation failed"), {}}; }

	QDomDocument settingsDocument;
	QDomElement settingsRoot = settingsDocument.createElement(QStringLiteral("instrument"));
	QDomElement settings = instrument->saveState(settingsDocument, settingsRoot);
	const auto applySettings = [&](bool useNoteFrequency, bool useQuantization)
	{
		settings.setAttribute(QStringLiteral("on1"), 0);
		settings.setAttribute(QStringLiteral("on2"), 0);
		settings.setAttribute(QStringLiteral("on3"), 0);
		settings.setAttribute(QStringLiteral("on4"), 1);
		settings.setAttribute(QStringLiteral("vol4"), 15);
		settings.setAttribute(QStringLiteral("envon4"), 0);
		settings.setAttribute(QStringLiteral("nmode4"), 0);
		settings.setAttribute(QStringLiteral("nfrqmode4"), useNoteFrequency ? 1 : 0);
		settings.setAttribute(QStringLiteral("nfreq4"), 0);
		settings.setAttribute(QStringLiteral("nq4"), useQuantization ? 1 : 0);
		settings.setAttribute(QStringLiteral("nswp4"), 0);
		settings.setAttribute(QStringLiteral("vol"), 100);
		settings.setAttribute(QStringLiteral("vibr"), 0);
		instrument->restoreState(settings);
	};
	applySettings(noteFrequencyMode, quantized);

	constexpr int PrefixPeriods = 8;
	constexpr int TailPeriods = 24;
	const lmms::f_cnt_t frames = lmms::Engine::audioEngine()->framesPerPeriod();
	const int totalPeriods = PrefixPeriods + TailPeriods;
	const lmms::Note note{lmms::TimePos{static_cast<lmms::tick_t>(frames * totalPeriods)},
		lmms::TimePos{0}, 60};
	lmms::NotePlayHandle noteHandle{track.get(), 0, frames * totalPeriods, note, nullptr,
		-1, lmms::NotePlayHandle::Origin::MidiClip};
	renderInstrumentPeriods(*instrument, noteHandle, frames, PrefixPeriods, nullptr);
	if (toggleNoteFrequencyMode || toggleQuantization)
	{
		applySettings(noteFrequencyMode || toggleNoteFrequencyMode, quantized || toggleQuantization);
	}

	NesNoiseRender result;
	result.samples.reserve(static_cast<std::size_t>(TailPeriods) * frames * 2);
	renderInstrumentPeriods(*instrument, noteHandle, frames, TailPeriods, &result.samples);
	if (noteHandle.m_pluginData != nullptr)
	{
		instrument->deleteNotePluginData(&noteHandle);
		noteHandle.m_pluginData = nullptr;
	}
	return result;
}

/*!
 * Windows: a test host cannot load a plugin MODULE library at runtime.
 *
 * Every plugin module links the zene executable, so an MSVC module's import
 * descriptor names zene.exe; the Windows loader then fails with
 * ERROR_MOD_NOT_FOUND (126) because the test host is not zene.exe. CI
 * (msvc-x64, QT_FORCE_STDERR_LOGGING=1) shows the loader error verbatim:
 *   QWARN : ... Cannot load library ...\plugins\tripleoscillator.dll:
 *           The specified module could not be found.
 * On Linux/macOS the module's undefined lmms symbols are bound from the
 * loading process's exported symbol table (the test target sets
 * ENABLE_EXPORTS), so the same load succeeds there. The product loads these
 * modules inside zene.exe, where the import resolves by construction: this
 * is a test-host limitation, not a product defect.
 */
constexpr auto testHostCanLoadPluginModules() -> bool
{
#ifdef Q_OS_WIN
	return false;
#else
	return true;
#endif
}

//! What every Windows skip in this suite says: the proven mechanism, named once.
constexpr const char* PluginModuleHostSkipMessage =
	"a Windows test host cannot load the migrated plugin modules: plugin modules link the "
	"zene executable, so on Windows their import descriptor names zene.exe and a test host "
	"cannot satisfy it; the product loads them inside zene.exe where that resolves by "
	"construction (CI msvc-x64: QLibrary::load -> ERROR_MOD_NOT_FOUND, 126)";

#if defined(_MSC_VER)
__declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
lmms::WaveSample* constructWaveSampleInPlace(unsigned char* storage)
{
	return ::new (storage) lmms::WaveSample{1};
}

/* Construct from the graphModel path without exposing the caller's seeded bytes. */
#if defined(_MSC_VER)
__declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
lmms::WaveSample* constructWaveSampleInPlace(unsigned char* storage, const lmms::graphModel* graph)
{
	return ::new (storage) lmms::WaveSample{graph};
}

} // namespace

namespace partc
{

// Cluster new-p14-129: counts the widget subtrees a dialog rebuild creates
// directly under @a watched. A rebuild raises one ChildAdded event per subtree
// root on the dialog itself; everything below the root raises its events on
// the root instead. The child's meta-object still reads QWidget while the
// child is being constructed, so the count is by QWidget inheritance, not by
// the concrete widget class.
class ChildAddedCounter : public QObject
{
public:
	explicit ChildAddedCounter(QObject* watched)
		: m_watched{watched}
	{
		// An application-level filter sees every ChildAdded event, including
		// the ones sent to the watched object while a rebuild replaces its
		// installed subtree.
		QCoreApplication::instance()->installEventFilter(this);
	}

	~ChildAddedCounter() override
	{
		QCoreApplication::instance()->removeEventFilter(this);
	}

	void reset() { m_count = 0; }
	int count() const { return m_count; }

protected:
	bool eventFilter(QObject* watched, QEvent* event) override
	{
		if (watched == m_watched && event->type() == QEvent::ChildAdded)
		{
			const auto* added = static_cast<const QChildEvent*>(event)->child();
			if (added->metaObject()->inherits(&QWidget::staticMetaObject))
			{
				++m_count;
			}
		}
		return QObject::eventFilter(nullptr, event);
	}

private:
	QObject* m_watched;
	int m_count = 0;
};

} // namespace partc

namespace
{

#if defined(_MSC_VER)
__declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif

bool sameObjectRepresentation(const unsigned char* actual, const unsigned char* expected,
	std::size_t size)
{
	for (std::size_t i = 0; i < size; ++i)
	{
		if (actual[i] != expected[i])
		{
			return false;
		}
	}
	return true;
}

struct MonstroRenderResult
{
	std::vector<float> samples;
	QString error;
};

auto renderMonstroLfoCase(bool modulationEnabled) -> MonstroRenderResult
{
	QLibrary lib{QString::fromUtf8(PART_C_MIGRATED_monstro)};
	lib.setLoadHints(QLibrary::PreventUnloadHint);
	if (!lib.load()) { return {{}, lib.errorString()}; }

	auto entry = reinterpret_cast<MainFn>(lib.resolve("lmms_plugin_main"));
	if (entry == nullptr) { return {{}, QStringLiteral("Monstro entry point not found")}; }

	partc::prepareInstrumentEnvironment("monstro");
	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	auto* inst = static_cast<lmms::Instrument*>(entry(track.get(), nullptr));
	if (inst == nullptr) { return {{}, QStringLiteral("Monstro instrument creation failed")}; }

	QDomDocument doc;
	QDomElement root = doc.createElement("instrument");
	QDomElement saved = inst->saveState(doc, root);
	saved.setAttribute(QStringLiteral("l1wav"), QStringLiteral("4"));
	saved.setAttribute(QStringLiteral("l1att"), QStringLiteral("20"));
	saved.setAttribute(QStringLiteral("l1rat"), QStringLiteral("10000"));
	saved.setAttribute(QStringLiteral("l1phs"), QStringLiteral("0"));
	saved.setAttribute(QStringLiteral("v1l1"), modulationEnabled ? QStringLiteral("1") : QStringLiteral("0"));
	inst->restoreState(saved);

	const auto frames = lmms::Engine::audioEngine()->framesPerPeriod();
	auto samples = partc::renderInstrumentBuffers(*inst, frames, lmms::DefaultKey);
	delete inst;
	return {std::move(samples), {}};
}

auto maxAbsDiffInRange(const std::vector<float>& a, const std::vector<float>& b,
						std::size_t begin, std::size_t end) -> float
{
	float worst = 0.0f;
	for (std::size_t i = begin; i < end; ++i)
	{
		worst = std::max(worst, std::fabs(a[i] - b[i]));
	}
	return worst;
}

struct MonstroParityEvidence
{
	float attackDifference;
	float outsideAttackDifference;
	std::size_t firstOutsideDifferenceIndex;
};

auto compareMonstroAttackWindows(const std::vector<float>& migrated,
									const std::vector<float>& reference,
									std::size_t framesPerPeriod,
									std::size_t attackFrames) -> MonstroParityEvidence
{
	const std::size_t samplesPerPeriod = framesPerPeriod * 2;
	const std::size_t attackValues = std::min(attackFrames * 2, samplesPerPeriod);
	MonstroParityEvidence evidence{0.0f, 0.0f, migrated.size()};
	for (std::size_t periodStart = 0; periodStart < migrated.size(); periodStart += samplesPerPeriod)
	{
		const std::size_t periodEnd = periodStart + samplesPerPeriod;
		const std::size_t attackEnd = periodStart + attackValues;
		evidence.attackDifference = std::max(evidence.attackDifference,
			maxAbsDiffInRange(migrated, reference, periodStart, attackEnd));
		evidence.outsideAttackDifference = std::max(evidence.outsideAttackDifference,
			maxAbsDiffInRange(migrated, reference, attackEnd, periodEnd));
		for (std::size_t i = attackEnd; i < periodEnd; ++i)
		{
			if (migrated[i] != reference[i])
			{
				evidence.firstOutsideDifferenceIndex = std::min(evidence.firstOutsideDifferenceIndex, i);
			}
		}
	}
	return evidence;
}

auto createConfiguredMultitapEcho(MainFn entry) -> std::unique_ptr<lmms::Effect>
{
	auto effect = std::unique_ptr<lmms::Effect>{static_cast<lmms::Effect*>(entry(nullptr, nullptr))};
	QDomDocument doc;
	QDomElement root = doc.createElement("effect");
	root.setAttribute("on", 1);
	root.setAttribute("wet", 1);
	root.setAttribute("autoquit", 0);
	QDomElement controls = effect->controls()->saveState(doc, root);
	controls.setAttribute("steps", 32);
	controls.setAttribute("steplength", 1);
	controls.setAttribute("stages", 1);

	std::array<float, 32> amplitudes{};
	std::array<float, 32> lowpass{};
	lowpass.fill(std::log10(1000.0f / 20.0f));
	QString encoded;
	lmms::base64::encode(reinterpret_cast<const char*>(amplitudes.data()),
		static_cast<int>(sizeof(amplitudes)), encoded);
	controls.setAttribute("ampsteps", encoded);
	lmms::base64::encode(reinterpret_cast<const char*>(lowpass.data()),
		static_cast<int>(sizeof(lowpass)), encoded);
	controls.setAttribute("lpsteps", encoded);
	effect->loadSettings(root);
	return effect;
}

struct SampleRateRestore
{
	lmms::AudioEngine* engine;
	lmms::sample_rate_t rate;

	~SampleRateRestore()
	{
		engine->audioDev()->setSampleRateForTesting(rate);
		emit engine->sampleRateChanged();
	}
};

auto functionBody(const QByteArray& source, const QByteArray& signature) -> QByteArray
{
	const auto start = source.indexOf(signature);
	if (start < 0)
	{
		return {};
	}
	const auto openBrace = source.indexOf('{', start);
	if (openBrace < 0)
	{
		return {};
	}
	int depth = 1;
	for (auto index = openBrace + 1; index < source.size(); ++index)
	{
		if (source[index] == '{')
		{
			++depth;
		}
		else if (source[index] == '}' && --depth == 0)
		{
			return source.mid(openBrace + 1, index - openBrace - 1);
		}
	}
	return {};
}

} // namespace

namespace lmms
{

class LadspaInstantiationFailure
{
public:
	explicit LadspaInstantiationFailure(const ladspa_key_t& key)
	{
		auto* manager = Engine::getLADSPAManager();
		m_description = manager->getDescription(key);
		if (m_description == nullptr)
		{
			return;
		}

		const LADSPA_Descriptor* descriptor = manager->getDescriptor(key);
		if (descriptor == nullptr)
		{
			return;
		}

		m_failureDescriptor = *descriptor;
		m_failureDescriptor.instantiate = failInstantiation;
		m_originalFunction = m_description->descriptorFunction;
		s_active = this;
		m_description->descriptorFunction = descriptorForIndex;
	}

	~LadspaInstantiationFailure()
	{
		if (m_description != nullptr && s_active == this)
		{
			m_description->descriptorFunction = m_originalFunction;
			s_active = nullptr;
		}
	}

	auto isValid() const -> bool
	{
		return m_description != nullptr && s_active == this;
	}

private:
	static auto failInstantiation(const LADSPA_Descriptor*, unsigned long)
		-> LADSPA_Handle
	{
		return nullptr;
	}

	static auto descriptorForIndex(unsigned long index) -> const LADSPA_Descriptor*
	{
		if (s_active == nullptr || index != s_active->m_description->index)
		{
			return nullptr;
		}
		return &s_active->m_failureDescriptor;
	}

	inline static LadspaInstantiationFailure* s_active = nullptr;
	LadspaManagerDescription* m_description = nullptr;
	LADSPA_Descriptor_Function m_originalFunction = nullptr;
	LADSPA_Descriptor m_failureDescriptor{};
};

//! Presents a real LADSPA plugin with every audio port renamed to a name that
//! carries no "IN"/"OUT" direction hint (the plugin's behaviour is unchanged).
class LadspaNeutralAudioPortNames
{
public:
	explicit LadspaNeutralAudioPortNames(const ladspa_key_t& key)
	{
		auto* manager = Engine::getLADSPAManager();
		m_description = manager->getDescription(key);
		const LADSPA_Descriptor* descriptor = manager->getDescriptor(key);
		if (m_description == nullptr || descriptor == nullptr)
		{
			m_description = nullptr;
			return;
		}

		m_descriptor = *descriptor;
		for (unsigned long port = 0; port < descriptor->PortCount; ++port)
		{
			const bool audio = LADSPA_IS_PORT_AUDIO(descriptor->PortDescriptors[port]);
			const bool input = LADSPA_IS_PORT_INPUT(descriptor->PortDescriptors[port]);
			m_names.push_back(!audio ? descriptor->PortNames[port] : input ? "Left" : "Right");
		}
		m_descriptor.PortNames = m_names.data();
		m_originalFunction = m_description->descriptorFunction;
		s_active = this;
		m_description->descriptorFunction = descriptorForIndex;
	}

	~LadspaNeutralAudioPortNames()
	{
		if (m_description != nullptr && s_active == this)
		{
			m_description->descriptorFunction = m_originalFunction;
			s_active = nullptr;
		}
	}

	auto isValid() const -> bool { return m_description != nullptr && s_active == this; }

private:
	static auto descriptorForIndex(unsigned long index) -> const LADSPA_Descriptor*
	{
		if (s_active == nullptr || index != s_active->m_description->index)
		{
			return nullptr;
		}
		return &s_active->m_descriptor;
	}

	inline static LadspaNeutralAudioPortNames* s_active = nullptr;
	LadspaManagerDescription* m_description = nullptr;
	LADSPA_Descriptor_Function m_originalFunction = nullptr;
	LADSPA_Descriptor m_descriptor{};
	std::vector<const char*> m_names;
};

} // namespace lmms

namespace lmms
{
	class MultitapEchoEffectTestAccess
	{
	public:
		static float amp(const Effect& effect, int index)
		{
			return static_cast<const MultitapEchoEffect&>(effect).m_amp[index];
		}

		static float lpFreq(const Effect& effect, int index)
		{
			return static_cast<const MultitapEchoEffect&>(effect).m_lpFreq[index];
		}

		static void setAmpGraphSample(Effect& effect, int index, float value)
		{
			static_cast<MultitapEchoEffect&>(effect).m_controls.m_ampGraph.setSampleAt(index, value);
		}

		static void setLpGraphSample(Effect& effect, int index, float value)
		{
			static_cast<MultitapEchoEffect&>(effect).m_controls.m_lpGraph.setSampleAt(index, value);
		}
	};

	class DynProcEffectTestAccess
	{
	public:
		// Raw byte of m_needsUpdate, so the poisoned value is inspected without
		// reading an indeterminate bool.
		static auto needsUpdateByte(const DynProcEffect& effect) -> unsigned char
		{
			unsigned char byte = 0;
			std::memcpy(&byte, &effect.m_needsUpdate, sizeof(byte));
			return byte;
		}
	};

	class FrequencyShifterEffectTestAccess
	{
		static auto concrete(const Effect& effect) -> const FrequencyShifterEffect&
		{
			return static_cast<const FrequencyShifterEffect&>(effect);
		}

		static auto concrete(Effect& effect) -> FrequencyShifterEffect&
		{
			return static_cast<FrequencyShifterEffect&>(effect);
		}

	public:
		static auto ringBufferSize(const Effect& effect) -> int
		{
			return concrete(effect).m_ringBufSize;
		}

		static auto writeIndex(const Effect& effect) -> int
		{
			return concrete(effect).m_writeIndex;
		}

		static auto trueDelay(const Effect& effect) -> float
		{
			return concrete(effect).m_trueDelay;
		}

		static auto toneState(const Effect& effect) -> std::array<float, 2>
		{
			return concrete(effect).m_toneState;
		}

		static auto dampState(const Effect& effect) -> std::array<float, 2>
		{
			return concrete(effect).m_dampState;
		}

		static auto ringBufferSizeForRate(const Effect& effect, sample_rate_t rate) -> int
		{
			const auto& controls = concrete(effect).m_controls;
			const float maxDelay = controls.m_delayLengthLong.maxValue() + controls.m_delayLengthShort.maxValue();
			return maxDelay * 0.001f * rate + 6.f;
		}

		static void setMaximumDelay(Effect& effect)
		{
			auto& controls = concrete(effect).m_controls;
			controls.m_delayLengthLong.setValue(controls.m_delayLengthLong.maxValue());
			controls.m_delayLengthShort.setValue(controls.m_delayLengthShort.maxValue());
		}
	};
}

class PluginPortsMigrationTest : public QObject
{
	Q_OBJECT

public:
	~PluginPortsMigrationTest() override
	{
		for (auto* lib : m_libraries)
		{
			delete lib;
		}
	}

private slots:
	void initTestCase();
	void freeBoyShapeBufferIsReleased();
	void freeBoyExhaustedNoteRetriesWhenVoiceFrees();
	void freeBoyOldSampleRatePoolsAreReclaimed();
	void freeBoySampleRatePoolHandoffIsRealtimeSafe();
	void invalidSbiSignatureIsRejected_data();
	void invalidSbiSignatureIsRejected();
	void waveSampleDefaultsInterpolationToDisabled();
	void gigPlayerAcceptsMidiNoteZero();
	void lfoStartsFromInitializedState();
	void delayLfoControlDescribesItsPeriod();
	void doubleFilterClearHistoryClearsSubfilter();
	void dualFilterCutoffCachesStartInitialized();
	void dualFilterSampleRateChangeKeepsFiltersInPlace();
	void xpressiveLoadedWaveSamplesAreFinite();
	void xpressiveTruncatedWaveSamplesAreRejected();
	void positiveFractionHandlesVeryLargePositiveValues();
	void positiveFractionHandlesVeryLargeNegativeValues();
	void positiveFractionPreservesOrdinaryValues();
	void waveshaperLookupHandlesSamplesPastTheTableEnd();
	void ladspaEffectSurvivesFailedInstantiationsDuringSampleRateChange();
	void ladspaControlDialogSurvivesFailedInstantiationsDuringSampleRateChange();
#ifndef Q_OS_WIN // needs the plugin module loaded in the test host (see testHostCanLoadPluginModules)
	void ladspaControlDialogRebuildsOncePerEffectModelChange();
	void ladspaMatrixControlDialogRebuildsOncePerEffectModelChange();
#endif
	void ladspaEffectProcessLockTakesNoExclusiveMutex();
#ifndef Q_OS_WIN // needs the plugin module loaded in the test host (see testHostCanLoadPluginModules)
	void ladspaEffectProcessesAudioPortsWithoutDirectionInTheirNames();
#endif
	void ladspaEffectRejectsZeroInputPlugin();
	void ladspaEffectRejectsOutputChannelOverflow();
	void ladspaEffectRejectsMoreInputsThanTheEffectBus();
	void typedDecodeRejectsIncompleteElement();
	void basicFiltersCannotBeCopied();
	void xpressiveSelectionRejectsUnavailableGraphs();
	void xpressiveExpressionEditsMarkSongModified_data();
	void xpressiveExpressionEditsMarkSongModified();
	void xpressiveSynthIsNotCopyable();
	void granularPitchShifterAdvertisesAllControls();
	void migratedPluginsPreserveBehaviour();
	void malletsVoiceLimitIsEnforcedPerInstrument();
	void malletsVoiceLimitSurvivesDeviceChange();
	void monstroLfoAttackRampsWithinPeriod();
	void gigplayerBidirectionalLoopReflectsAtExclusiveEnd();
	void gigplayerSingleFrameLoopRepeatsFrame();
	void gigplayerZeroLengthLoopPlaysThrough();
	void gigplayerNoProgressFallbackKeepsEarlierSamples();
	void gigplayerForwardLoopZeroFillsShortRead();
	void gigplayerAudioPathDoesNotAllocate();
	void gigplayer24BitSamplePlaysAtFullScale();
#if defined(PART_C_MIGRATED_gigplayer) && !defined(Q_OS_WIN)
	// Built only where the gigplayer module exists and a test host can load a
	// plugin module (see testHostCanLoadPluginModules()); here it asserts
	// without any skip.
	void gigplayerReportsAFileItCannotOpen();
#endif
	void gigplayerCallbackDoesNotWaitForAFileLoad();
	void gigplayerKeepsEveryOverlappingNote();
	void gigplayerPlaysMoreThan512OverlappingNotes();
	void gigplayerKeepsEveryLayerOfANote();
#if defined(PART_C_MIGRATED_gigplayer) && !defined(Q_OS_WIN)
	// Built only where the gigplayer module exists and a test host can load a
	// plugin module (see testHostCanLoadPluginModules()); here it asserts
	// without any skip.
	void gigplayerReleasingANoteStartsTheNextNoteInTheSamePeriod();
#endif
	void gigplayerSurvivesGlobalVoicePoolExhaustion();
	void dispersionRemainsStableAboveNyquist();
	void dynamicsProcessorRejectsShortWaveShape();
	void dynamicsProcessorNeedsUpdateStartsCleared();
	void dynamicsProcessorHugeLevelReadsLastCurvePoint();
	void comparisonIsSensitive();
	void sidShortSegmentsKeepRegisterWritesOrdered();
	void sidSchedulerAdvancesThroughEveryRegisterWithReSid();
	void watsynOverlappingNotesAreIndependentAndAllocationFree();
	void watsynServesEveryAdmittedNoteWithoutAllocating();
	void watsynKeepsTheWaveANoteStartedWith();
	void watsynPublishesItsOscillatorParametersThroughARealTimeSafeHandoff();
	void watsynAppliesOscillatorParameterChangesToASoundingNote();
	void nonRealtimeLadspaEffectsAreInvalid();
	void monoDelayUpdatesItsDelayAcrossSampleRateChanges();
	void zeroLengthDelayPassesInputThrough();
	void subSampleDelayInterpolatesBetweenAdjacentSamples();
	void zeroCapacityDelayPassesInputThrough();
	void monoDelayCannotBeCopied();
	void nesNoiseFrequencyControlsRetuneHeldNotes();
	void slice5InstrumentsAreLiveAndDistinct();
	void organicDistortionLeavesPreOffsetFramesUnchanged();
	void slice6PluginsAreLiveAndExact();
	void partialInitializationCleansAcquiredResources();
	void lb302ProducerDoesNotWaitForEarlierClaim();
	void lb302DecayTracksSampleRateChanges();
	void lb302NoteEnqueueFailsafeStaysRealtimeSafe();
	void slice7PluginsAreLiveAndExact();
	void slice8PluginsAreLiveAndExact();
	void gigPlayerKeepsReleaseTriggerAcrossRegions();
	void gigOneFrameReleaseSampleIsAudible();
	void waterfallHistoryIsCopiedUnderProcessorLocks();
	void fastBassBoostFrequencySetterHonoursFloor();
	void dspEffectChainComposesProvidedMonoEffects();
	void dspEffectChainAppliesItsDefaultBypassTail();
	void xpressiveRandomVectorRejectsOutOfRangeFloatInputs();
	void multitapEchoRetunesAllTapsAfterSampleRateChange();
	void multitapEchoGraphEditsAreDeferredToAudioThread();
	void multitapEchoStagesCascade();
	void nesDetuneReadsTheModelOnTheRenderPath();
	void nesDetuneReachesRendererWithoutControlSignal();
	void nesCoarseDetuneRetunesHeldNote();
	void opulenzUpdatePatchLocksEmulatorForWholeUpdate();
	void opulenzReloadEmulatorReplacesEmulatorUnderMutex();
	void opulenzRendersTheProvidedSpanSize();
	void opulenzZeroFrameCountStopsLoop();
	void opulenzReappliesVelocityScalingToHeldVoice();
	void opulenzHz2fnumChecksRangeBeforeUnsignedCast();
	void realtimeWatchCoversSingleStreamedPlay();
	void sf2DialogRejectsAFilteredOutProgram();
	void gigPatchDialogPreviewsSelectedProgram();
	void gigKeyboardDimensionUsesPressedKey();
	void gigplayerRandomDimensionUsesZoneCount();
	void rmsHelperCopiesHaveIndependentBuffers();
	void sf2FailureTestChecksPluginModuleHostBeforeLoading();
	void sf2FailedLoadPreservesCurrentFontAndSource();
	void sf2PatchListKeepsEarlierDuplicateAndLaterUniqueProgram();
	void frequencyShifterSampleRateDropKeepsDelayIndicesInRange();
	void frequencyShifterSampleRateChangeClearsToneState();
	void frequencyShifterResetControlsSurviveSaveAndLoad();

private:
	std::vector<QLibrary*> m_libraries;
	std::vector<partc::PluginRender> m_migrated;
	std::vector<partc::PluginRender> m_reference;
	std::vector<partc::LadspaRender> m_ladspa;
	QTemporaryDir m_cleanProjectDir;
};

void PluginPortsMigrationTest::xpressiveExpressionEditsMarkSongModified_data()
{
	QTest::addColumn<QString>("expression");
	QTest::addColumn<bool>("startWithExpression");
	QTest::newRow("invalid expression") << QStringLiteral("(") << false;
	QTest::newRow("cleared expression") << QString{} << true;
}

void PluginPortsMigrationTest::xpressiveExpressionEditsMarkSongModified()
{
	QFETCH(QString, expression);
	QFETCH(bool, startWithExpression);
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	const auto& instruments = migratedInstruments();
	const auto xpressive = std::find_if(instruments.begin(), instruments.end(), [](const auto& candidate)
	{
		return QString::fromUtf8(candidate.plugin) == QLatin1String("xpressive");
	});
	QVERIFY(xpressive != instruments.end());

	QLibrary library{QString::fromUtf8(xpressive->path)};
	library.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library.load(), qPrintable(library.errorString()));
	auto entry = reinterpret_cast<MainFn>(library.resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	std::unique_ptr<lmms::Instrument> instrument{
		static_cast<lmms::Instrument*>(entry(track.get(), nullptr))};
	QVERIFY(instrument != nullptr);
	QWidget host;
	QWidget tabContainer{&host};
	std::unique_ptr<lmms::gui::PluginView> view{instrument->createView(&tabContainer)};
	QVERIFY(view != nullptr);
	auto* editor = view->findChild<QPlainTextEdit*>();
	QVERIFY(editor != nullptr);

	auto* song = lmms::Engine::getSong();
	if (startWithExpression)
	{
		QDomDocument document;
		auto parent = document.createElement(QStringLiteral("instrument"));
		auto settings = instrument->saveState(document, parent);
		settings.setAttribute(QStringLiteral("W1"), QStringLiteral("t"));
		instrument->restoreState(settings);
		const bool wasBlocked = editor->blockSignals(true);
		editor->setPlainText(QStringLiteral("t"));
		editor->blockSignals(wasBlocked);
	}
	QVERIFY(m_cleanProjectDir.isValid());
	QVERIFY2(song->guiSaveProjectAs(m_cleanProjectDir.filePath(QStringLiteral("clean.mmp"))),
		"saving a clean baseline must reset the song's modified state");
	editor->setPlainText(expression);
	QVERIFY2(song->isModified(), "changing Xpressive expression text must mark the song modified");
}

void PluginPortsMigrationTest::initTestCase()
{
	// Slice 6 (task #589): LadspaManager reads LADSPA_PATH when it is first
	// constructed, so it has to be set before Engine::init(). The reference
	// renderer is spawned as a child process and inherits this environment.
	const auto failurePluginPath = QString::fromUtf8(PART_C_FAILURE_LADSPA_MODULE);
	QStringList ladspaPath{QString::fromUtf8(PART_C_LADSPA_DIR),
		QFileInfo{failurePluginPath}.absolutePath()};
#ifdef PART_C_CHANNEL_LADSPA_MODULE
	// Cluster new-p9-213: the asymmetric-layout effect regression loads the
	// mono-in/stereo-out descriptor from the channel-count fixture module.
	ladspaPath << QFileInfo{QString::fromUtf8(PART_C_CHANNEL_LADSPA_MODULE)}.absolutePath();
#endif
	qputenv("LADSPA_PATH", ladspaPath.join(QDir::listSeparator()).toLocal8Bit());

	lmms::Engine::init(true);
	lmms::NotePlayHandleManager::init();
	QVERIFY2(lmms::Engine::audioEngine() != nullptr, "engine failed to initialise");
	lmms::Engine::audioEngine()->audioDev()->stopProcessing();
	lmms::NotePlayHandleManager::init();

	const lmms::f_cnt_t frames = lmms::Engine::audioEngine()->framesPerPeriod();
	lmms::NotePlayHandleManager::init();
	qInfo("engine: sample rate %d, framesPerPeriod %d, buffers per plugin %d",
		static_cast<int>(lmms::Engine::audioEngine()->outputSampleRate()), static_cast<int>(frames), partc::Buffers);
	QVERIFY(frames > 0);
}

void PluginPortsMigrationTest::freeBoyShapeBufferIsReleased()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	QLibrary library{QString::fromUtf8(PART_C_MIGRATED_freeboy)};
	library.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library.load(), qPrintable(library.errorString()));
	auto entry = reinterpret_cast<MainFn>(library.resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	auto instrument = std::unique_ptr<lmms::Instrument>{
		static_cast<lmms::Instrument*>(entry(track.get(), nullptr))};
	QVERIFY(instrument != nullptr);

	std::array<float, 32> shape{};
	for (std::size_t i = 0; i < shape.size(); ++i)
	{
		shape[i] = static_cast<float>(i) / static_cast<float>(shape.size());
	}
	QString encodedShape;
	lmms::base64::encode(reinterpret_cast<const char*>(shape.data()),
		static_cast<int>(sizeof(shape)), encodedShape);
	QDomDocument settingsDocument;
	QDomElement settings = settingsDocument.createElement("instrument");
	settings.setAttribute("sampleShape", encodedShape);

	array_allocation_probe::start(sizeof(shape));
	instrument->restoreState(settings);
	const auto report = array_allocation_probe::stop();

	QVERIFY2(report.allocations >= 1, "the decoded sample shape was not a tracked array allocation");
	QVERIFY2(!report.overflow, "the tracked array allocation table overflowed");
	QCOMPARE(report.outstanding, std::size_t{0});

	QDomDocument savedDocument;
	QDomElement savedParent = savedDocument.createElement("instrument");
	const QDomElement saved = instrument->saveState(savedDocument, savedParent);
	QCOMPARE(saved.attribute("sampleShape"), encodedShape);
}

void PluginPortsMigrationTest::freeBoyExhaustedNoteRetriesWhenVoiceFrees()
{
	if (!testHostCanLoadPluginModules()) { QSKIP(PluginModuleHostSkipMessage); }

	QLibrary library{QString::fromUtf8(PART_C_MIGRATED_freeboy)};
	library.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library.load(), qPrintable(library.errorString()));
	auto entry = reinterpret_cast<MainFn>(library.resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	struct NoteHandleReleaser
	{
		lmms::Instrument* instrument;
		void operator()(lmms::NotePlayHandle* handle) const
		{
			if (handle->m_pluginData != nullptr)
			{
				instrument->deleteNotePluginData(handle);
				handle->m_pluginData = nullptr;
			}
			lmms::NotePlayHandleManager::release(handle);
		}
	};
	using NoteHandle = std::unique_ptr<lmms::NotePlayHandle, NoteHandleReleaser>;

	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	auto instrument = std::unique_ptr<lmms::Instrument>{
		static_cast<lmms::Instrument*>(entry(track.get(), nullptr))};
	QVERIFY(instrument != nullptr);
	partc::prepareInstrumentEnvironment("freeboy");
	partc::applyInstrumentTestSettings(*instrument, "freeboy");

	constexpr int voiceCapacity = 1024;
	const auto frames = lmms::Engine::audioEngine()->framesPerPeriod();
	const lmms::Note note{lmms::TimePos{static_cast<lmms::tick_t>(frames * 8)},
		lmms::TimePos{0}, lmms::DefaultKey};
	std::vector<NoteHandle> notes;
	notes.reserve(voiceCapacity + 1);
	std::vector<lmms::SampleFrame> data(static_cast<std::size_t>(frames));
	const std::span<lmms::SampleFrame> span{data};
	auto render = [&](lmms::NotePlayHandle* handle) {
		std::fill(data.begin(), data.end(), lmms::SampleFrame{0.0f, 0.0f});
		instrument->playNote(handle, span);
		return std::any_of(data.begin(), data.end(), [](const lmms::SampleFrame& frame) {
			return frame.left() != 0.0f || frame.right() != 0.0f;
		});
	};
	auto acquireNote = [&]() {
		auto* handle = lmms::NotePlayHandleManager::acquire(instrument->instrumentTrack(), 0,
			frames * 8, note, nullptr, -1, lmms::NotePlayHandle::Origin::MidiClip);
		notes.emplace_back(handle, NoteHandleReleaser{instrument.get()});
		return handle;
	};

	auto* first = acquireNote();
	QVERIFY(render(first));
	for (int i = 1; i < voiceCapacity; ++i) { render(acquireNote()); }
	auto* waiting = acquireNote();
	QVERIFY(!render(waiting));

	instrument->deleteNotePluginData(first);
	first->m_pluginData = nullptr;
	partc::RealtimeAllocationWatch::begin();
	const bool waitingNoteBecameAudible = render(waiting);
	const auto retryCounts = partc::RealtimeAllocationWatch::end();
	QVERIFY2(waitingNoteBecameAudible,
		"a note that found the voice pool full did not retry after a voice became free");
	QCOMPARE(retryCounts.allocations, std::size_t{0});
	QCOMPARE(retryCounts.deallocations, std::size_t{0});
}

void PluginPortsMigrationTest::freeBoyOldSampleRatePoolsAreReclaimed()
{
	if (!testHostCanLoadPluginModules()) { QSKIP(PluginModuleHostSkipMessage); }

	QLibrary library{QString::fromUtf8(PART_C_MIGRATED_freeboy)};
	library.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library.load(), qPrintable(library.errorString()));
	auto entry = reinterpret_cast<MainFn>(library.resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);
	using PoolCountFn = std::size_t (*)();
	auto poolCount = reinterpret_cast<PoolCountFn>(
		library.resolve("lmms_freeboy_test_voice_pool_count"));
	QVERIFY(poolCount != nullptr);
	using PoolCollectorFn = void (*)();
	auto collectPools = reinterpret_cast<PoolCollectorFn>(
		library.resolve("lmms_freeboy_test_collect_voice_pools"));
	QVERIFY(collectPools != nullptr);
	using ReaperPauseFn = void (*)(bool);
	auto pauseReaper = reinterpret_cast<ReaperPauseFn>(
		library.resolve("lmms_freeboy_test_pause_pool_reaper"));
	QVERIFY(pauseReaper != nullptr);
	pauseReaper(true);
	struct ReaperResume
	{
		ReaperPauseFn pause;
		~ReaperResume() { pause(false); }
	} reaperResume{pauseReaper};

	auto* engine = lmms::Engine::audioEngine();
	auto* device = engine->audioDev();
	const auto originalRate = device->sampleRate();
	struct RestoreRate
	{
		lmms::AudioEngine* engine;
		lmms::AudioDevice* device;
		lmms::sample_rate_t rate;
		~RestoreRate()
		{
			device->setSampleRateForTesting(rate);
			emit engine->sampleRateChanged();
		}
	} restoreRate{engine, device, originalRate};

	const auto poolsBefore = poolCount();
	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	auto instrument = std::unique_ptr<lmms::Instrument>{
		static_cast<lmms::Instrument*>(entry(track.get(), nullptr))};
	QVERIFY(instrument != nullptr);
	partc::prepareInstrumentEnvironment("freeboy");
	partc::applyInstrumentTestSettings(*instrument, "freeboy");
	const auto frames = engine->framesPerPeriod();
	const lmms::Note note{lmms::TimePos{static_cast<lmms::tick_t>(frames * 8)},
		lmms::TimePos{0}, lmms::DefaultKey};
	lmms::NotePlayHandle handle{track.get(), 0, frames * 8, note, nullptr, -1,
		lmms::NotePlayHandle::Origin::MidiClip};
	std::vector<lmms::SampleFrame> data(static_cast<std::size_t>(frames));
	const std::span<lmms::SampleFrame> span{data};
	instrument->playNote(&handle, span);
	QVERIFY(handle.m_pluginData != nullptr);
	void* const oldVoice = handle.m_pluginData;
	device->setSampleRateForTesting(originalRate + lmms::sample_rate_t{101});
	emit engine->sampleRateChanged();
	QCOMPARE(poolCount(), poolsBefore + 2);
	instrument->playNote(&handle, span);
	QCOMPARE(handle.m_pluginData, oldVoice);
	instrument->deleteNotePluginData(&handle);
	handle.m_pluginData = nullptr;
	QCOMPARE(poolCount(), poolsBefore + 2);
	collectPools();
	QCOMPARE(poolCount(), poolsBefore + 1);
	for (const auto offset : {lmms::sample_rate_t{202}, lmms::sample_rate_t{303}})
	{
		device->setSampleRateForTesting(originalRate + offset);
		emit engine->sampleRateChanged();
	}
	QCOMPARE(poolCount(), poolsBefore + 1);
}

void PluginPortsMigrationTest::freeBoySampleRatePoolHandoffIsRealtimeSafe()
{
	if (!testHostCanLoadPluginModules()) { QSKIP(PluginModuleHostSkipMessage); }

	QLibrary library{QString::fromUtf8(PART_C_MIGRATED_freeboy)};
	library.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library.load(), qPrintable(library.errorString()));
	auto entry = reinterpret_cast<MainFn>(library.resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);
	using HandoffFn = bool (*)();
	auto handoffIsRealtimeSafe = reinterpret_cast<HandoffFn>(
		library.resolve("lmms_freeboy_test_pool_pointer_is_realtime_safe"));
	QVERIFY(handoffIsRealtimeSafe != nullptr);
	QVERIFY2(handoffIsRealtimeSafe(),
		"the render path must read a lock-free atomic pool pointer");

	auto* engine = lmms::Engine::audioEngine();
	auto* device = engine->audioDev();
	const auto originalRate = device->sampleRate();
	struct RestoreRate
	{
		lmms::AudioEngine* engine;
		lmms::AudioDevice* device;
		lmms::sample_rate_t rate;
		~RestoreRate()
		{
			device->setSampleRateForTesting(rate);
			emit engine->sampleRateChanged();
		}
	} restoreRate{engine, device, originalRate};

	partc::prepareInstrumentEnvironment("freeboy");
	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	auto instrument = std::unique_ptr<lmms::Instrument>{
		static_cast<lmms::Instrument*>(entry(track.get(), nullptr))};
	QVERIFY(instrument != nullptr);
	partc::applyInstrumentTestSettings(*instrument, "freeboy");
	const auto frames = engine->framesPerPeriod();
	const lmms::Note note{lmms::TimePos{static_cast<lmms::tick_t>(frames * 8)},
		lmms::TimePos{0}, lmms::DefaultKey};
	lmms::NotePlayHandle handle{track.get(), 0, frames * 8, note, nullptr, -1,
		lmms::NotePlayHandle::Origin::MidiClip};
	std::vector<lmms::SampleFrame> data(static_cast<std::size_t>(frames));
	const std::span<lmms::SampleFrame> span{data};
	std::fill(data.begin(), data.end(), lmms::SampleFrame{0.0f, 0.0f});
	instrument->playNote(&handle, span);
	device->setSampleRateForTesting(originalRate + lmms::sample_rate_t{404});
	emit engine->sampleRateChanged();
	std::fill(data.begin(), data.end(), lmms::SampleFrame{0.0f, 0.0f});
	partc::RealtimeAllocationWatch::begin();
	instrument->playNote(&handle, span);
	const auto renderCounts = partc::RealtimeAllocationWatch::end();
	QVERIFY(std::any_of(data.begin(), data.end(), [](const lmms::SampleFrame& frame) {
		return frame.left() != 0.0f || frame.right() != 0.0f;
	}));
	QCOMPARE(renderCounts.allocations, std::size_t{0});
	QCOMPARE(renderCounts.deallocations, std::size_t{0});
	if (handle.m_pluginData != nullptr)
	{
		instrument->deleteNotePluginData(&handle);
		handle.m_pluginData = nullptr;
	}
}

void PluginPortsMigrationTest::invalidSbiSignatureIsRejected_data()
{
	QTest::addColumn<QByteArray>("signature");
	QTest::addColumn<bool>("expectRenamed");
	// The SBI signature is four bytes: "SBI" followed by 0x1a. A file that
	// only starts with "SBI" is not an SBI patch and must not be decoded.
	QTest::newRow("wrong fourth byte") << QByteArray{"SBIX", 4} << false;
	QTest::newRow("truncated signature") << QByteArray{"SBI", 3} << false;
	// The genuine signature is still accepted: the fix must not reject
	// every file, and the renamed track is what proves the file was read.
	QTest::newRow("genuine signature") << QByteArray{"SBI\x1a", 4} << true;
}

void PluginPortsMigrationTest::invalidSbiSignatureIsRejected()
{
	QFETCH(QByteArray, signature);
	QFETCH(bool, expectRenamed);

	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_opulenz)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);

	const auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	partc::prepareInstrumentEnvironment("opulenz");
	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	// This matches the plugin's stored name, so a decoded file would rename it.
	const QString originalName = QStringLiteral("OpulenZ");
	track->setName(originalName);
	auto inst = std::unique_ptr<lmms::Instrument>{
		static_cast<lmms::Instrument*>(entry(track.get(), nullptr))};
	QVERIFY(inst != nullptr);

	QTemporaryDir tmp;
	QVERIFY(tmp.isValid());
	// 52 bytes is the full SBI file; the name field is 32 bytes at offset 4.
	// The signature bytes are copied in one by one so the file keeps its
	// length, whatever the row's signature is.
	QByteArray sbi(52, '\0');
	for (int i = 0; i < signature.size(); ++i) { sbi[i] = signature[i]; }
	sbi.replace(4, 32, QByteArray{"Invalid SBI Patch"}.leftJustified(32, ' '));
	QFile file{tmp.filePath("test-patch.sbi")};
	QVERIFY(file.open(QIODevice::WriteOnly));
	QCOMPARE(file.write(sbi), static_cast<qint64>(sbi.size()));
	file.close();

	inst->loadFile(file.fileName());
	if (expectRenamed)
	{
		QCOMPARE(track->displayName(), QString::fromLatin1(sbi.mid(4, 32)));
	}
	else
	{
		QCOMPARE(track->displayName(), originalName);
	}
}

void PluginPortsMigrationTest::waveSampleDefaultsInterpolationToDisabled()
{
	alignas(lmms::WaveSample) unsigned char storage[sizeof(lmms::WaveSample)]{};
	const bool initialInterpolation = true;
	const bool disabledInterpolation = false;
	lmms::graphModel graph{-1.0f, 1.0f, 1, nullptr, true};
	const auto checkDefault = [&](lmms::WaveSample* wave) {
		const bool isDisabled = sameObjectRepresentation(
			storage + offsetof(lmms::WaveSample, m_interpolate),
			reinterpret_cast<const unsigned char*>(&disabledInterpolation), sizeof(bool));
		wave->~WaveSample();
		return isDisabled;
	};

	std::memcpy(storage + offsetof(lmms::WaveSample, m_interpolate),
		&initialInterpolation, sizeof(initialInterpolation));
	auto* wave = constructWaveSampleInPlace(storage);
	const bool integerConstructorDefault = checkDefault(wave);

	std::memcpy(storage + offsetof(lmms::WaveSample, m_interpolate),
		&initialInterpolation, sizeof(initialInterpolation));
	wave = constructWaveSampleInPlace(storage, &graph);
	const bool graphConstructorDefault = checkDefault(wave);

	QVERIFY2(integerConstructorDefault && graphConstructorDefault,
		"Both WaveSample constructors must default interpolation to disabled");
}

void PluginPortsMigrationTest::gigPlayerAcceptsMidiNoteZero()
{
#ifndef PART_C_MIGRATED_gigplayer
	QSKIP("GigPlayer requires libgig and the vendored .gig test instrument");
#else
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_gigplayer)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);

	auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	partc::prepareInstrumentEnvironment("gigplayer");
	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	auto* instrument = static_cast<lmms::Instrument*>(entry(track.get(), nullptr));
	QVERIFY(instrument != nullptr);
	partc::applyInstrumentTestSettings(*instrument, "gigplayer");

	const auto frames = lmms::Engine::audioEngine()->framesPerPeriod();
	const lmms::Note note{lmms::TimePos{static_cast<lmms::tick_t>(frames)}, lmms::TimePos{}, 0};
	auto* noteHandle = lmms::NotePlayHandleManager::acquire(track.get(), 0, frames, note);
	std::vector<lmms::SampleFrame> output(static_cast<std::size_t>(frames));
	instrument->playNote(noteHandle, std::span<lmms::SampleFrame>{output});
	const bool accepted = noteHandle->m_pluginData != nullptr;
	if (accepted)
	{
		instrument->deleteNotePluginData(noteHandle);
		noteHandle->m_pluginData = nullptr;
	}
	lmms::NotePlayHandleManager::release(noteHandle);
	delete instrument;

	QVERIFY2(accepted, "GigPlayer did not register MIDI note 0");
#endif
}

void PluginPortsMigrationTest::nonRealtimeLadspaEffectsAreInvalid()
{
	auto* manager = lmms::Engine::getLADSPAManager();
	const lmms::ladspa_key_t key{"decimator_1202.so", "decimator"};
	const auto* description = manager->getDescription(key);
	QVERIFY2(description != nullptr, "SWH Decimator test fixture was not loaded");
	QVERIFY(description->type == lmms::LadspaPluginType::Transfer);
	QVERIFY(description->inputChannels == 1 && description->outputChannels == 1);
	QVERIFY(!manager->isRealTimeCapable(key));

	const auto entry = qMakePair(manager->getName(key), key);
	QVERIFY2(!manager->getValidEffects().contains(entry),
		"non-real-time LADSPA plugin was classified as a valid effect");
	QVERIFY2(manager->getInvalidEffects().contains(entry),
		"non-real-time LADSPA plugin was not classified as invalid");
}

void PluginPortsMigrationTest::lfoStartsFromInitializedState()
{
	const auto alignment = std::align_val_t{alignof(lmms::Lfo)};
	void* storage = ::operator new(sizeof(lmms::Lfo), alignment);
	auto* poisonedStorage = static_cast<volatile unsigned char*>(storage);
	for (std::size_t byte = 0; byte < sizeof(lmms::Lfo); ++byte)
	{
		poisonedStorage[byte] = 0xFF;
	}
	auto* lfo = new (storage) lmms::Lfo{44100};
	lfo->setFrequency(2.0);
	const float firstOutput = lfo->tick();
	lfo->~Lfo();
	::operator delete(storage, alignment);

	QVERIFY(std::isfinite(firstOutput));
	QCOMPARE(firstOutput, 0.0f);
}

void PluginPortsMigrationTest::fastBassBoostFrequencySetterHonoursFloor()
{
	lmms::DspEffectLibrary::FastBassBoost updated{80.0f, 1.0f, 2.8f};
	lmms::DspEffectLibrary::FastBassBoost floor{10.0f, 1.0f, 2.8f};
	updated.setFrequency(-1.0f);

	for (const float input : {0.25f, -0.5f, 0.125f})
	{
		const float actual = updated.nextSample(input);
		const float expected = floor.nextSample(input);
		QVERIFY(std::isfinite(actual));
		QCOMPARE(actual, expected);
	}
}

void PluginPortsMigrationTest::dspEffectChainComposesProvidedMonoEffects()
{
	using lmms::DspEffectLibrary::Chain;
	using lmms::DspEffectLibrary::Distortion;
	using lmms::DspEffectLibrary::FoldbackDistortion;

	// Cluster new-p12-73: Chain takes its sample type from the library. It used to
	// require a nested FX0::sample_t that no effect in DspEffectLibrary.h declares,
	// so instantiating it with a provided effect did not compile.
	static_assert(std::is_same_v<Chain<Distortion>::sample_t, lmms::sample_t>,
		"Chain must expose the library sample type");

	Chain<FoldbackDistortion, Distortion> chain{FoldbackDistortion{0.0f, 2.0f}, Distortion{0.2f, 1.5f}};

	const std::array<lmms::sample_t, 4> input{0.25f, -0.5f, 0.125f, 0.75f};
	std::array<lmms::sample_t, 4> actual = input;
	std::array<lmms::sample_t*, 4> frames{&actual[0], &actual[1], &actual[2], &actual[3]};
	chain.process(frames.data(), static_cast<lmms::f_cnt_t>(frames.size()));

	FoldbackDistortion referenceFoldback{0.0f, 2.0f};
	Distortion referenceDistortion{0.2f, 1.5f};
	for (std::size_t i = 0; i < actual.size(); ++i)
	{
		const lmms::sample_t expected = referenceDistortion.nextSample(referenceFoldback.nextSample(input[i]));
		QCOMPARE(actual[i], expected);
	}
}

void PluginPortsMigrationTest::dspEffectChainAppliesItsDefaultBypassTail()
{
	using lmms::DspEffectLibrary::Chain;
	using lmms::DspEffectLibrary::Distortion;
	using lmms::DspEffectLibrary::StereoEnhancer;

	// The reported reproduction: one effect, the second slot defaulting to that
	// effect's own bypass type.
	static_assert(std::is_same_v<Chain<StereoEnhancer>::sample_t, lmms::sample_t>,
		"Chain must expose the library sample type for stereo effects");

	Chain<Distortion> monoChain{Distortion{0.2f, 1.5f}};
	const lmms::sample_t monoInput = 0.25f;
	lmms::sample_t monoSample = monoInput;
	lmms::sample_t* monoFrames[1] = {&monoSample};
	monoChain.process(monoFrames, 1);
	Distortion monoReference{0.2f, 1.5f};
	QCOMPARE(monoSample, monoReference.nextSample(monoInput));

	Chain<StereoEnhancer> stereoChain{StereoEnhancer{45.0f}};
	lmms::SampleFrame frame{0.25f, -0.5f};
	lmms::sample_t* stereoFrames[1] = {frame.data()};
	stereoChain.process(stereoFrames, 1);
	lmms::sample_t expectedLeft = 0.25f;
	lmms::sample_t expectedRight = -0.5f;
	StereoEnhancer stereoReference{45.0f};
	stereoReference.nextSample(expectedLeft, expectedRight);
	QCOMPARE(frame.left(), expectedLeft);
	QCOMPARE(frame.right(), expectedRight);
}

void PluginPortsMigrationTest::delayLfoControlDescribesItsPeriod()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_delay)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);

	auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);
	std::unique_ptr<lmms::Effect> effect{static_cast<lmms::Effect*>(entry(nullptr, nullptr))};
	QVERIFY(effect != nullptr);

	const auto models = effect->controls()->findChildren<lmms::TempoSyncKnobModel*>();
	const auto lfoModel = std::find_if(models.cbegin(), models.cend(), [](const auto* model)
	{
		return model->value() == 2.f;
	});
	QVERIFY(lfoModel != models.cend());
	QCOMPARE((*lfoModel)->displayName(), QStringLiteral("LFO period"));

	QFile dialogSource{QCoreApplication::applicationDirPath()
		+ QStringLiteral("/../../plugins/Delay/DelayControlsDialog.cpp")};
	QVERIFY2(dialogSource.open(QIODevice::ReadOnly), qPrintable(dialogSource.errorString()));
	const auto dialogCode = dialogSource.readAll();
	QVERIFY(dialogCode.contains("tr(\"TIME\")"));
	QVERIFY(dialogCode.contains("setHintText(tr(\"LFO period:\"), \" s\")"));
}

void PluginPortsMigrationTest::doubleFilterClearHistoryClearsSubfilter()
{
	lmms::BasicFilters<1> filter{static_cast<lmms::sample_rate_t>(48000)};
	filter.setFilterType(lmms::BasicFilters<1>::FilterType::DoubleLowPass);
	filter.calcFilterCoeffs(1000.0f, 0.7f);
	QVERIFY(filter.update(1.0f, 0) != 0.0f);

	filter.clearHistory();
	QCOMPARE(filter.update(0.0f, 0), 0.0f);
}

void PluginPortsMigrationTest::dualFilterCutoffCachesStartInitialized()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	QLibrary library{QString::fromUtf8(PART_C_MIGRATED_dualfilter)};
	library.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library.load(), qPrintable(library.errorString()));
	const auto entry = reinterpret_cast<MainFn>(library.resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	allocationSizeToPoison.store(sizeof(lmms::DualFilterEffect), std::memory_order_relaxed);
	auto* rawEffect = static_cast<lmms::DualFilterEffect*>(entry(nullptr, nullptr));
	std::unique_ptr<lmms::DualFilterEffect> effect{rawEffect};
	QVERIFY(effect != nullptr);
	QCOMPARE(allocationSizeToPoison.load(std::memory_order_relaxed), std::size_t{0});

	const float zero = 0.0f;
	const auto* zeroBytes = reinterpret_cast<const unsigned char*>(&zero);
	QVERIFY(sameObjectRepresentation(
		reinterpret_cast<const unsigned char*>(&effect->m_currentCut1), zeroBytes, sizeof(zero)));
	QVERIFY(sameObjectRepresentation(
		reinterpret_cast<const unsigned char*>(&effect->m_currentRes1), zeroBytes, sizeof(zero)));
	QVERIFY(sameObjectRepresentation(
		reinterpret_cast<const unsigned char*>(&effect->m_currentCut2), zeroBytes, sizeof(zero)));
	QVERIFY(sameObjectRepresentation(
		reinterpret_cast<const unsigned char*>(&effect->m_currentRes2), zeroBytes, sizeof(zero)));
}

void PluginPortsMigrationTest::dualFilterSampleRateChangeKeepsFiltersInPlace()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	QLibrary library{QString::fromUtf8(PART_C_MIGRATED_dualfilter)};
	library.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library.load(), qPrintable(library.errorString()));
	const auto entry = reinterpret_cast<MainFn>(library.resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);
	std::unique_ptr<lmms::DualFilterEffect> effect{
		static_cast<lmms::DualFilterEffect*>(entry(nullptr, nullptr))};
	QVERIFY(effect != nullptr);

	lmms::AudioEngine* const engine = lmms::Engine::audioEngine();
	QVERIFY(engine != nullptr);
	QVERIFY(engine->audioDev() != nullptr);
	struct RestoreSampleRate
	{
		lmms::AudioEngine* engine;
		lmms::sample_rate_t sampleRate;
		~RestoreSampleRate()
		{
			engine->audioDev()->setSampleRateForTesting(sampleRate);
			emit engine->sampleRateChanged();
		}
	} restore{engine, engine->outputSampleRate()};

	// The render thread reads both filters every period (DualFilter.cpp
	// processImpl()), so a sample-rate change must retune the objects it holds
	// instead of freeing them: the identity across the signal is the guard
	// against a use-after-free in the audio path.
	lmms::BasicFilters<2>* const filter1Before = effect->m_filter1;
	lmms::BasicFilters<2>* const filter2Before = effect->m_filter2;
	QVERIFY(filter1Before != nullptr);
	QVERIFY(filter2Before != nullptr);

	const lmms::sample_rate_t changedRate =
		engine->outputSampleRate() == 44100 ? 32000 : 44100;
	engine->audioDev()->setSampleRateForTesting(changedRate);
	emit engine->sampleRateChanged();
	QCOMPARE(engine->outputSampleRate(), changedRate);

	QVERIFY2(effect->m_filter1 == filter1Before,
		"the sample-rate change replaced filter 1 while the audio path uses it");
	QVERIFY2(effect->m_filter2 == filter2Before,
		"the sample-rate change replaced filter 2 while the audio path uses it");
	QVERIFY2(effect->m_filter1changed,
		"filter 1 must recalculate its coefficients for the new rate");
	QVERIFY2(effect->m_filter2changed,
		"filter 2 must recalculate its coefficients for the new rate");

	// The audio path still renders after the change.
	const auto rendered = partc::renderBuffers(*effect, engine->framesPerPeriod());
	QVERIFY(std::all_of(rendered.cbegin(), rendered.cend(),
		[](float sample) { return std::isfinite(sample); }));
	QVERIFY2(std::any_of(rendered.cbegin(), rendered.cend(),
		[](float sample) { return sample != 0.0f; }),
		"the effect rendered only silence after the sample-rate change");

	// The retune really reached the filter: its impulse response is the one of
	// a filter built at the new rate, not of one left on the old rate.
	lmms::BasicFilters<2> reference{changedRate};
	reference.setFilterType(lmms::BasicFilters<2>::FilterType::LowPass);
	reference.calcFilterCoeffs(1000.0f, 1.0f);
	effect->m_filter1->setFilterType(lmms::BasicFilters<2>::FilterType::LowPass);
	effect->m_filter1->clearHistory();
	effect->m_filter1->calcFilterCoeffs(1000.0f, 1.0f);
	for (int i = 0; i < 16; ++i)
	{
		const float impulse = i == 0 ? 1.0f : 0.0f;
		QCOMPARE(effect->m_filter1->update(impulse, 0), reference.update(impulse, 0));
	}
}

void PluginPortsMigrationTest::xpressiveLoadedWaveSamplesAreFinite()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_xpressive)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);
	auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	std::unique_ptr<lmms::Instrument> instrument{
		static_cast<lmms::Instrument*>(entry(track.get(), nullptr))};
	QVERIFY(instrument != nullptr);

	constexpr std::size_t SampleCount = 4096;
	auto encodeSamples = [](const std::vector<float>& samples) {
		const QByteArray bytes{reinterpret_cast<const char*>(samples.data()),
			static_cast<int>(samples.size() * sizeof(float))};
		return QString::fromLatin1(bytes.toBase64());
	};
	const std::vector<float> nanSamples(SampleCount, std::numeric_limits<float>::quiet_NaN());
	const std::vector<float> positiveInfinitySamples(SampleCount,
		std::numeric_limits<float>::infinity());
	const std::vector<float> negativeInfinitySamples(SampleCount,
		-std::numeric_limits<float>::infinity());
	QDomDocument doc;
	QDomElement settings = doc.createElement("instrument");
	settings.setAttribute("W1sample", encodeSamples(nanSamples));
	settings.setAttribute("W2sample", encodeSamples(positiveInfinitySamples));
	settings.setAttribute("W3sample", encodeSamples(negativeInfinitySamples));
	instrument->restoreState(settings);

	auto* xpressive = reinterpret_cast<lmms::Xpressive*>(instrument.get());
	const auto waveIsFinite = [](const lmms::WaveSample& wave) {
		return std::all_of(wave.m_samples, wave.m_samples + wave.m_length,
			[](float sample) { return std::isfinite(sample); });
	};
	QVERIFY2(waveIsFinite(xpressive->W1()), "W1 waveform retained a saved NaN sample");
	QVERIFY2(waveIsFinite(xpressive->W2()), "W2 waveform retained a saved infinite sample");
	QVERIFY2(waveIsFinite(xpressive->W3()), "W3 waveform retained a saved infinite sample");
}

void PluginPortsMigrationTest::xpressiveTruncatedWaveSamplesAreRejected()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_xpressive)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);
	auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	std::unique_ptr<lmms::Instrument> instrument{
		static_cast<lmms::Instrument*>(entry(track.get(), nullptr))};
	QVERIFY(instrument != nullptr);

	QDomDocument document;
	QDomElement root = document.createElement("instrument");
	QDomElement settings = instrument->saveState(document, root);

	// One float is 4 bytes; a graph holds GRAPH_LENGTH floats, so this payload is truncated.
	const float truncatedSample = 0.75f;
	const QByteArray truncatedBytes{reinterpret_cast<const char*>(&truncatedSample),
		static_cast<int>(sizeof(truncatedSample))};
	const QString truncatedData = QString::fromLatin1(truncatedBytes.toBase64());

	const auto savedSample = [&instrument](const QString& attribute) {
		QDomDocument resultDocument;
		QDomElement resultRoot = resultDocument.createElement("instrument");
		return instrument->saveState(resultDocument, resultRoot).attribute(attribute);
	};

	const QStringList sampleAttributes{"W1sample", "W2sample", "W3sample"};
	for (const auto& attribute : sampleAttributes)
	{
		QVERIFY(!settings.attribute(attribute).isEmpty());

		auto truncatedSettings = settings.cloneNode(true).toElement();
		truncatedSettings.setAttribute(attribute, truncatedData);
		instrument->restoreState(truncatedSettings);
		QCOMPARE(savedSample(attribute), settings.attribute(attribute));

		auto missingSettings = settings.cloneNode(true).toElement();
		missingSettings.removeAttribute(attribute);
		instrument->restoreState(missingSettings);
		QCOMPARE(savedSample(attribute), settings.attribute(attribute));

		instrument->restoreState(settings);
	}
}

void PluginPortsMigrationTest::xpressiveRandomVectorRejectsOutOfRangeFloatInputs()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	QLibrary library{QString::fromUtf8(PART_C_MIGRATED_xpressive)};
	library.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library.load(), qPrintable(library.errorString()));
	auto entry = reinterpret_cast<MainFn>(library.resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	partc::prepareInstrumentEnvironment("xpressive");
	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	std::unique_ptr<lmms::Instrument> instrument{
		static_cast<lmms::Instrument*>(entry(track.get(), nullptr))};
	QVERIFY(instrument != nullptr);

	QDomDocument document;
	QDomElement root = document.createElement("instrument");
	QDomElement settings = instrument->saveState(document, root);
	const auto renderExpression = [&](const QString& expression)
	{
		settings.setAttribute("O1", expression);
		settings.setAttribute("O2", "0");
		instrument->restoreState(settings);
		return partc::renderInstrumentInFreshThread(*instrument,
			lmms::Engine::audioEngine()->framesPerPeriod(), lmms::DefaultKey);
	};

	const auto outOfRangeIndex = renderExpression("randsv(65536*65536,0)");
	const auto zeroExpression = renderExpression("0");
	const bool indexFallsBackToZero = !outOfRangeIndex.empty()
		&& std::all_of(outOfRangeIndex.begin(), outOfRangeIndex.end(),
			[](const float sample) { return sample == 0.0f; });
	const bool zeroExpressionIsZero = !zeroExpression.empty()
		&& std::all_of(zeroExpression.begin(), zeroExpression.end(),
			[](const float sample) { return sample == 0.0f; });

	const auto zeroSeed = renderExpression("randsv(0,0)");
	const auto outOfRangeSeed = renderExpression("randsv(0,32768*65536)");
	const bool seedFallsBackToZero = outOfRangeSeed.size() == zeroSeed.size()
		&& std::equal(outOfRangeSeed.begin(), outOfRangeSeed.end(), zeroSeed.begin());
	const auto peak = [](const std::vector<float>& samples)
	{
		float result = 0.0f;
		for (const float sample : samples)
		{
			result = std::max(result, std::fabs(sample));
		}
		return result;
	};
	QVERIFY2(indexFallsBackToZero && zeroExpressionIsZero && seedFallsBackToZero,
		qPrintable(QString{"index fallback: %1 (peak %2); zero expression: %3; seed fallback: %4 "
			"(peaks %5, %6; delta %7)"}
			.arg(indexFallsBackToZero).arg(peak(outOfRangeIndex)).arg(zeroExpressionIsZero)
			.arg(seedFallsBackToZero).arg(peak(zeroSeed)).arg(peak(outOfRangeSeed))
			.arg(partc::maxAbsDiff(zeroSeed, outOfRangeSeed))));
}

void PluginPortsMigrationTest::positiveFractionHandlesVeryLargePositiveValues()
{
	const float result = lmms::positiveFraction(std::numeric_limits<float>::max());
	QVERIFY(std::isfinite(result));
	QVERIFY(result >= 0.0f);
	QVERIFY(result < 1.0f);
}

void PluginPortsMigrationTest::positiveFractionHandlesVeryLargeNegativeValues()
{
	const float result = lmms::positiveFraction(-std::numeric_limits<float>::max());
	QVERIFY(std::isfinite(result));
	QVERIFY(result >= 0.0f);
	QVERIFY(result < 1.0f);
}

void PluginPortsMigrationTest::positiveFractionPreservesOrdinaryValues()
{
	QCOMPARE(lmms::positiveFraction(1.25f), 0.25f);
	QCOMPARE(lmms::positiveFraction(-0.25f), 0.75f);
	QCOMPARE(lmms::positiveFraction(-2.0f), 0.0f);
}

void PluginPortsMigrationTest::waveshaperLookupHandlesSamplesPastTheTableEnd()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_waveshaper)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);

	auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);
	std::unique_ptr<lmms::Effect> effect{static_cast<lmms::Effect*>(entry(nullptr, nullptr))};
	QVERIFY(effect != nullptr);

	// Clip off, unity gains, fully wet. The last table entry is scaled down to
	// 2^-20 so that a waveshaped out-of-table sample stays inside the +/-1000
	// range that AudioBus::sanitize() applies to track output. Without that,
	// the bus clamp would hide what the waveshaper itself produced.
	constexpr auto tailGain = 0x1p-20f;
	QDomDocument doc;
	QDomElement root = doc.createElement("effect");
	root.setAttribute("on", 1);
	root.setAttribute("wet", 1);
	root.setAttribute("autoquit", 0);
	QDomElement controls = effect->controls()->saveState(doc, root);
	controls.setAttribute("inputGain", 1);
	controls.setAttribute("outputGain", 1);
	controls.setAttribute("clipInput", 0);
	effect->loadSettings(root);
	const auto graphs = effect->controls()->findChildren<lmms::graphModel*>();
	QCOMPARE(static_cast<int>(graphs.size()), 1);
	graphs[0]->setSampleAt(199, tailGain);

	// Frame 0: |x| * 200 is far beyond the int range (lookup must saturate, not wrap).
	// Frame 1: |x| * 200 is about 4e9, also beyond the int range, with a finite result.
	// Frame 2: |x| * 200 overflows float to +inf; the result must not turn into NaN.
	// Frame 3: an in-table sample (|x| * 200 == 100) keeps the ordinary lookup covered.
	std::vector<lmms::SampleFrame> data{{1e9f, -1e9f}, {2e7f, -2e7f}, {3e38f, -3e38f}, {0.5f, -0.5f}};
	const lmms::f_cnt_t frames = static_cast<lmms::f_cnt_t>(data.size());
	lmms::SampleFrame* busPointers[partc::ChannelPairs] = {data.data()};
	lmms::AudioBus bus{busPointers, partc::ChannelPairs, frames};
	effect->processAudioBuffer(bus);

	QCOMPARE(data[0].left(), 1e9f * tailGain);
	QCOMPARE(data[0].right(), -1e9f * tailGain);
	QCOMPARE(data[1].left(), 2e7f * tailGain);
	QCOMPARE(data[1].right(), -2e7f * tailGain);
	// The bus clamps track output to +/-1000, and the waveshaped value is far above that.
	QCOMPARE(data[2].left(), 1000.0f);
	QCOMPARE(data[2].right(), -1000.0f);
	QCOMPARE(data[3].left(), 0.5f);
	QCOMPARE(data[3].right(), -0.5f);
}

void PluginPortsMigrationTest::ladspaEffectSurvivesFailedInstantiationsDuringSampleRateChange()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_ladspaeffect)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);

	auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);
	auto* descriptor = reinterpret_cast<const lmms::Plugin::Descriptor*>(
		lib->resolve("ladspaeffect_plugin_descriptor"));
	QVERIFY(descriptor != nullptr);

	const auto& spec = partc::ladspaSpecs().front();
	auto key = partc::ladspaKeyFor(descriptor, spec);
	const lmms::ladspa_key_t managerKey{
		key.attributes.value(QStringLiteral("file")),
		key.attributes.value(QStringLiteral("plugin"))};
	{
		lmms::LadspaInstantiationFailure failure{managerKey};
		QVERIFY(failure.isValid());
		auto effect = std::unique_ptr<lmms::LadspaEffect>{
			static_cast<lmms::LadspaEffect*>(entry(nullptr, &key))};
		QVERIFY(effect != nullptr);
		QVERIFY(!effect->isOkay());
		QVERIFY(effect->controls() == nullptr);

		emit lmms::Engine::audioEngine()->sampleRateChanged();
		QVERIFY(!effect->isOkay());
	}

	auto effect = std::unique_ptr<lmms::LadspaEffect>{
		static_cast<lmms::LadspaEffect*>(entry(nullptr, &key))};
	QVERIFY(effect != nullptr);
	QVERIFY(effect->isOkay());
	QVERIFY(effect->controls() != nullptr);
	using CreateView = lmms::gui::EffectControlDialog* (lmms::EffectControls::*)();
	const CreateView createView = &lmms::EffectControls::createView;
	auto editor = std::unique_ptr<lmms::gui::EffectControlDialog>{
		(effect->controls()->*createView)()};
	QVERIFY(editor != nullptr);
	{
		lmms::LadspaInstantiationFailure failure{managerKey};
		QVERIFY(failure.isValid());
		emit lmms::Engine::audioEngine()->sampleRateChanged();
		QVERIFY(effect->controls() == nullptr);
	}
	QVERIFY(!effect->isOkay());
}

void PluginPortsMigrationTest::ladspaControlDialogSurvivesFailedInstantiationsDuringSampleRateChange()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_ladspaeffect)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);

	auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);
	auto* descriptor = reinterpret_cast<const lmms::Plugin::Descriptor*>(
		lib->resolve("ladspaeffect_plugin_descriptor"));
	QVERIFY(descriptor != nullptr);

	const auto& spec = partc::ladspaSpecs().front();
	auto key = partc::ladspaKeyFor(descriptor, spec);
	const lmms::ladspa_key_t managerKey{
		key.attributes.value(QStringLiteral("file")),
		key.attributes.value(QStringLiteral("plugin"))};
	auto effect = std::unique_ptr<lmms::LadspaEffect>{
		static_cast<lmms::LadspaEffect*>(entry(nullptr, &key))};
	QVERIFY(effect != nullptr);
	QVERIFY(effect->isOkay());
	auto* controls = effect->controls();
	QVERIFY(controls != nullptr);

	// The plain control dialog is not the view createView() hands out, but it
	// is compiled into the shipping module and stays connected to the controls
	// model; a failed sample-rate re-instantiation emits
	// effectModelChanged(nullptr) on that model.
	lmms::gui::LadspaControlDialog dialog{static_cast<lmms::LadspaControls*>(controls)};
	{
		lmms::LadspaInstantiationFailure failure{managerKey};
		QVERIFY(failure.isValid());
		emit lmms::Engine::audioEngine()->sampleRateChanged();
		QVERIFY(effect->controls() == nullptr);
	}
	QVERIFY(!effect->isOkay());
}

#ifndef Q_OS_WIN // needs the plugin module loaded in the test host (see testHostCanLoadPluginModules)
// Cluster new-p14-129: LadspaControlDialog::updateEffectView() connects the
// controls model's effectModelChanged signal every time it runs. One emission
// therefore rebuilds the dialog once, but if the emitted model is the same one
// the dialog is already wired to, the slot adds another connection, so the
// next emission from that model rebuilds the dialog twice, then four times,
// then eight. Count rebuilds by the QGroupBox subtrees created under the
// dialog: one rebuild creates one group per processor (amp is mono, so the
// effect instantiates it on two linked processors: two groups), and the count
// must stay the same for every emission.
void PluginPortsMigrationTest::ladspaControlDialogRebuildsOncePerEffectModelChange()
{
	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_ladspaeffect)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);

	auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);
	auto* descriptor = reinterpret_cast<const lmms::Plugin::Descriptor*>(
		lib->resolve("ladspaeffect_plugin_descriptor"));
	QVERIFY(descriptor != nullptr);

	const auto& spec = partc::ladspaSpecs().front();
	auto key = partc::ladspaKeyFor(descriptor, spec);
	auto effect = std::unique_ptr<lmms::LadspaEffect>{
		static_cast<lmms::LadspaEffect*>(entry(nullptr, &key))};
	QVERIFY(effect != nullptr);
	QVERIFY(effect->isOkay());
	auto* controls = static_cast<lmms::LadspaControls*>(effect->controls());
	QVERIFY(controls != nullptr);

	lmms::gui::LadspaControlDialog dialog{controls};
	QCOMPARE(dialog.findChildren<QGroupBox*>().size(), 2);

	partc::ChildAddedCounter counter{&dialog};

	constexpr int emissions = 3;
	for (int emission = 0; emission < emissions; ++emission)
	{
		counter.reset();

		emit controls->effectModelChanged(controls);

		QCOMPARE(counter.count(), 2);
		QCOMPARE(dialog.findChildren<QGroupBox*>().size(), 2);
	}
}

// The same rule in the matrix dialog the effect actually opens
// (LadspaControls::createView()): its updateEffectView() also connects the
// model signal on every run. One rebuild creates one matrix widget as a child
// of the dialog; count those per emission.
void PluginPortsMigrationTest::ladspaMatrixControlDialogRebuildsOncePerEffectModelChange()
{
	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_ladspaeffect)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);

	auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);
	auto* descriptor = reinterpret_cast<const lmms::Plugin::Descriptor*>(
		lib->resolve("ladspaeffect_plugin_descriptor"));
	QVERIFY(descriptor != nullptr);

	const auto& spec = partc::ladspaSpecs().front();
	auto key = partc::ladspaKeyFor(descriptor, spec);
	auto effect = std::unique_ptr<lmms::LadspaEffect>{
		static_cast<lmms::LadspaEffect*>(entry(nullptr, &key))};
	QVERIFY(effect != nullptr);
	QVERIFY(effect->isOkay());
	auto* controls = static_cast<lmms::LadspaControls*>(effect->controls());
	QVERIFY(controls != nullptr);

	lmms::gui::LadspaMatrixControlDialog dialog{controls};
	auto* scrollArea = dialog.findChild<QScrollArea*>();
	QVERIFY(scrollArea != nullptr);
	QVERIFY(scrollArea->widget() != nullptr);

	partc::ChildAddedCounter counter{&dialog};

	// One rebuild creates one matrix widget under the dialog; widget
	// construction inside the matrix adds further widgets under the dialog,
	// so the per-emission total above one is a widget-internals constant.
	// What the bug changes is the *growth*: with a duplicated connection the
	// count doubles every emission, so assert it stays at the first
	// emission's value.
	int rebuildsPerEmission = -1;
	constexpr int emissions = 3;
	for (int emission = 0; emission < emissions; ++emission)
	{
		counter.reset();
		const auto* previousMatrixWidget = scrollArea->widget();

		emit controls->effectModelChanged(controls);

		if (rebuildsPerEmission < 0)
		{
			rebuildsPerEmission = counter.count();
			QVERIFY(rebuildsPerEmission >= 1);
		}
		else
		{
			QCOMPARE(counter.count(), rebuildsPerEmission);
		}
		QVERIFY(scrollArea->widget() != nullptr);
		QVERIFY(scrollArea->widget() != previousMatrixWidget);
	}
}
#endif // Q_OS_WIN

void PluginPortsMigrationTest::ladspaEffectProcessLockTakesNoExclusiveMutex()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_ladspaeffect)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);

	auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);
	auto* descriptor = reinterpret_cast<const lmms::Plugin::Descriptor*>(
		lib->resolve("ladspaeffect_plugin_descriptor"));
	QVERIFY(descriptor != nullptr);

	const auto& spec = partc::ladspaSpecs().front();
	auto key = partc::ladspaKeyFor(descriptor, spec);
	auto effect = std::unique_ptr<lmms::LadspaEffect>{
		static_cast<lmms::LadspaEffect*>(entry(nullptr, &key))};
	QVERIFY(effect != nullptr);
	QVERIFY(effect->isOkay());

	// A QMutex is not recursive: if processLock() still owns one, this second
	// claim from the same thread cannot succeed. The fixed process gate claims
	// an in-flight slot instead, so both claims are admitted without a wait.
	const bool first = effect->processLock();
	const bool second = effect->processLock();
	if (first) { effect->processUnlock(); }
	if (second) { effect->processUnlock(); }
	QVERIFY2(first, "the first process claim must be admitted");
	QVERIFY2(second, "the audio path still takes an exclusive mutex: a second "
		"claim from the same thread was refused");
}

#ifndef Q_OS_WIN // a Windows test host cannot load the plugin module: see testHostCanLoadPluginModules
void PluginPortsMigrationTest::ladspaEffectProcessesAudioPortsWithoutDirectionInTheirNames()
{
	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_ladspaeffect)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);

	auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);
	auto* descriptor = reinterpret_cast<const lmms::Plugin::Descriptor*>(
		lib->resolve("ladspaeffect_plugin_descriptor"));
	QVERIFY(descriptor != nullptr);

	// amp is a mono plugin (port 0 gain, 1 audio in, 2 audio out). The manager
	// counts one input channel from the port direction alone, so the effect must
	// map the audio ports to mixer channels the same way, whatever they are named.
	const auto& spec = partc::ladspaSpecs().front();
	auto key = partc::ladspaKeyFor(descriptor, spec);
	const lmms::ladspa_key_t managerKey{
		key.attributes.value(QStringLiteral("file")),
		key.attributes.value(QStringLiteral("plugin"))};
	// Declared first so it outlives the effect, which keeps the descriptor pointer.
	lmms::LadspaNeutralAudioPortNames neutralNames{managerKey};
	QVERIFY(neutralNames.isValid());
	auto effect = std::unique_ptr<lmms::LadspaEffect>{
		static_cast<lmms::LadspaEffect*>(entry(nullptr, &key))};
	QVERIFY(effect != nullptr);
	QVERIFY(effect->isOkay());

	QDomDocument doc;
	QDomElement root = doc.createElement("effect");
	root.setAttribute("on", 1);
	root.setAttribute("wet", 1);
	root.setAttribute("autoquit", 0);
	QDomElement controls = effect->controls()->saveState(doc, root);
	for (const char* portName : {"port00", "port10"}) // the two linked gain knobs
	{
		QDomElement port = controls.firstChildElement(QString::fromUtf8(portName));
		if (port.isNull())
		{
			port = doc.createElement(QString::fromUtf8(portName));
			controls.appendChild(port);
		}
		port.setAttribute(QStringLiteral("data"), QStringLiteral("6.0"));
	}
	effect->loadSettings(root);

	constexpr lmms::f_cnt_t frames = 32;
	std::vector<lmms::SampleFrame> data(frames, lmms::SampleFrame{0.25f, -0.25f});
	lmms::SampleFrame* busPointers[partc::ChannelPairs] = {data.data()};
	lmms::AudioBus bus{busPointers, partc::ChannelPairs, frames};
	static_cast<lmms::Effect&>(*effect).processAudioBuffer(bus);

	// +6 dB; the audio would stay at 0.25 if the ports were never mapped.
	const float gain = std::pow(10.0f, 6.0f / 20.0f);
	QVERIFY2(std::abs(data[frames - 1].left() - 0.25f * gain) < 1e-3f,
		"audio ports without IN/OUT in their names were not processed");
	QVERIFY2(std::abs(data[frames - 1].right() + 0.25f * gain) < 1e-3f,
		"audio ports without IN/OUT in their names were not processed");
}
#endif

void PluginPortsMigrationTest::ladspaEffectRejectsZeroInputPlugin()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	// partial_init_failure.so also exports a Source descriptor (no audio
	// inputs). A project can name it under the LADSPA effect wrapper, where
	// DEFAULT_CHANNELS / inputChannels used to divide by zero.
	const QString fixturePath = QString::fromUtf8(PART_C_FAILURE_LADSPA_MODULE);
	auto* fixtureLib = new QLibrary{fixturePath};
	fixtureLib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(fixtureLib->load(), qPrintable(fixtureLib->errorString()));
	m_libraries.push_back(fixtureLib);

	auto* hostLib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_ladspaeffect)};
	hostLib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(hostLib->load(), qPrintable(hostLib->errorString()));
	m_libraries.push_back(hostLib);

	auto entry = reinterpret_cast<MainFn>(hostLib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);
	auto* descriptor = reinterpret_cast<const lmms::Plugin::Descriptor*>(
		hostLib->resolve("ladspaeffect_plugin_descriptor"));
	QVERIFY(descriptor != nullptr);

	lmms::Plugin::Descriptor::SubPluginFeatures::Key key{descriptor,
		QStringLiteral("ladspaeffect:zero_input_source")};
	key.attributes["file"] = QFileInfo{fixturePath}.fileName();
	key.attributes["plugin"] = QStringLiteral("zero_input_source");

	auto effect = std::unique_ptr<lmms::LadspaEffect>{
		static_cast<lmms::LadspaEffect*>(entry(nullptr, &key))};
	QVERIFY(effect != nullptr);
	QVERIFY2(!effect->isOkay(),
		"a zero-input LADSPA source must be rejected as an effect");
	QVERIFY(effect->controls() == nullptr);
}

void PluginPortsMigrationTest::ladspaEffectRejectsOutputChannelOverflow()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	// A valid LADSPA transfer with one audio input and two audio outputs. The
	// wrapper makes DEFAULT_CHANNELS / 1 = 2 processors, one per input channel,
	// and its merge loop maps both outputs of every processor onto the next
	// mixer channel: four consecutive channels in the effect's two-channel
	// view, so the last processor writes inOut[frame][2] and inOut[frame][3].
	const QString fixturePath = QString::fromUtf8(PART_C_CHANNEL_LADSPA_MODULE);
	auto* fixtureLib = new QLibrary{fixturePath};
	fixtureLib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(fixtureLib->load(), qPrintable(fixtureLib->errorString()));
	m_libraries.push_back(fixtureLib);

	auto* hostLib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_ladspaeffect)};
	hostLib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(hostLib->load(), qPrintable(hostLib->errorString()));
	m_libraries.push_back(hostLib);

	auto entry = reinterpret_cast<MainFn>(hostLib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);
	auto* descriptor = reinterpret_cast<const lmms::Plugin::Descriptor*>(
		hostLib->resolve("ladspaeffect_plugin_descriptor"));
	QVERIFY(descriptor != nullptr);

	lmms::Plugin::Descriptor::SubPluginFeatures::Key key{descriptor,
		QStringLiteral("ladspaeffect:mono_in_stereo_out")};
	key.attributes["file"] = QFileInfo{fixturePath}.fileName();
	key.attributes["plugin"] = QStringLiteral("mono_in_stereo_out");

	auto effect = std::unique_ptr<lmms::LadspaEffect>{
		static_cast<lmms::LadspaEffect*>(entry(nullptr, &key))};
	QVERIFY(effect != nullptr);

	if (effect->isOkay())
	{
		// Before the layout check the plugin was accepted. Drive the merge loop
		// (the exact function that writes the channels) over a bus holding one
		// extra stereo frame of guard storage, and require the guard to survive.
		// The out-of-range channels land in that frame, so this observes the
		// overrun without reading or writing outside the allocation.
		const auto frames = lmms::Engine::audioEngine()->framesPerPeriod();
		QVERIFY(frames > 0);
		std::vector<lmms::SampleFrame> storage(static_cast<std::size_t>(frames) + 1);
		for (auto frame = lmms::f_cnt_t{0}; frame < frames; ++frame)
		{
			storage[frame].setLeft(0.25f);
			storage[frame].setRight(-0.25f);
		}
		constexpr lmms::sample_t guardLeft = 12345.0f;
		constexpr lmms::sample_t guardRight = -12345.0f;
		storage[frames].setLeft(guardLeft);
		storage[frames].setRight(guardRight);

		effect->processImpl(lmms::InterleavedBufferView<float, 2>{
			storage.data(), frames});

		QVERIFY2(storage[frames].left() == guardLeft &&
			storage[frames].right() == guardRight,
			"the LADSPA merge loop wrote past the two-channel effect buffer");
	}

	QVERIFY2(!effect->isOkay(),
		"a one-input/two-output LADSPA plugin needs four mixer channels per "
		"period; the effect must refuse the layout instead of writing past "
		"its two-channel view");
	QVERIFY(effect->controls() == nullptr);
}

void PluginPortsMigrationTest::ladspaEffectRejectsMoreInputsThanTheEffectBus()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	// A valid LADSPA transfer with four audio inputs. The wrapper splits the
	// two-channel effect bus across the plugin's inputs, so this layout makes
	// DEFAULT_CHANNELS / 4 = 0 processors: neither the port loop nor the
	// instantiate loop ever runs, and the effect used to load as an accepted
	// plugin that processed nothing at all.
	const QString fixturePath = QString::fromUtf8(PART_C_CHANNEL_LADSPA_MODULE);
	auto* fixtureLib = new QLibrary{fixturePath};
	fixtureLib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(fixtureLib->load(), qPrintable(fixtureLib->errorString()));
	m_libraries.push_back(fixtureLib);

	auto* hostLib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_ladspaeffect)};
	hostLib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(hostLib->load(), qPrintable(hostLib->errorString()));
	m_libraries.push_back(hostLib);

	auto entry = reinterpret_cast<MainFn>(hostLib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);
	auto* descriptor = reinterpret_cast<const lmms::Plugin::Descriptor*>(
		hostLib->resolve("ladspaeffect_plugin_descriptor"));
	QVERIFY(descriptor != nullptr);

	lmms::Plugin::Descriptor::SubPluginFeatures::Key key{descriptor,
		QStringLiteral("ladspaeffect:quad_in_stereo_out")};
	key.attributes["file"] = QFileInfo{fixturePath}.fileName();
	key.attributes["plugin"] = QStringLiteral("quad_in_stereo_out");

	auto effect = std::unique_ptr<lmms::LadspaEffect>{
		static_cast<lmms::LadspaEffect*>(entry(nullptr, &key))};
	QVERIFY(effect != nullptr);

	QVERIFY2(effect->processorCount() != 0 || !effect->isOkay(),
		"a four-input LADSPA plugin cannot be split across the two-channel "
		"effect bus: the wrapper made zero processors and still accepted the "
		"effect, which then processes nothing");
	QVERIFY2(!effect->isOkay(),
		"an effect layout that produces no processor must be refused, not "
		"loaded as an inert plugin");
	QVERIFY(effect->controls() == nullptr);
}

void PluginPortsMigrationTest::nesNoiseFrequencyControlsRetuneHeldNotes()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	const auto presetNoise = renderNesNoiseTail(false, false, false, false);
	const auto noteNoise = renderNesNoiseTail(false, false, true, false);
	QVERIFY2(presetNoise.error.isEmpty(), qPrintable(presetNoise.error));
	QVERIFY2(noteNoise.error.isEmpty(), qPrintable(noteNoise.error));
	const float modeChange = partc::maxAbsDiff(presetNoise.samples, noteNoise.samples);
	qInfo().noquote() << QString{"NES note-frequency mode toggle max|delta|=%1"}
		.arg(modeChange, 0, 'g', 4);
	QVERIFY2(modeChange > 0.05f, "switching a held note to note-frequency noise did not retune it");

	const auto unquantizedNoise = renderNesNoiseTail(true, false, false, false);
	const auto quantizedNoise = renderNesNoiseTail(true, false, false, true);
	QVERIFY2(unquantizedNoise.error.isEmpty(), qPrintable(unquantizedNoise.error));
	QVERIFY2(quantizedNoise.error.isEmpty(), qPrintable(quantizedNoise.error));
	const float quantizeChange = partc::maxAbsDiff(unquantizedNoise.samples, quantizedNoise.samples);
	qInfo().noquote() << QString{"NES held-note quantization toggle max|delta|=%1"}
		.arg(quantizeChange, 0, 'g', 4);
	QVERIFY2(quantizeChange > 0.05f, "switching quantization on did not retune held-note noise");
}

void PluginPortsMigrationTest::sf2DialogRejectsAFilteredOutProgram()
{
#ifdef PART_C_MIGRATED_sf2player
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	QLibrary library{QString::fromUtf8(PART_C_MIGRATED_sf2player)};
	library.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library.load(), qPrintable(library.errorString()));
	auto entry = reinterpret_cast<MainFn>(library.resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	partc::prepareInstrumentEnvironment("sf2player");
	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	auto* instrument = static_cast<lmms::Instrument*>(entry(track.get(), nullptr));
	QVERIFY(instrument != nullptr);
	partc::applyInstrumentTestSettings(*instrument, "sf2player");

	QWidget host;
	auto* view = instrument->createView(&host);
	QVERIFY(view != nullptr);
	bool dialogFound = false;
	bool filterFound = false;
	bool acceptButtonFound = false;
	bool programViewFound = false;
	bool initiallyAcceptable = false;
	bool programRowsFilteredOut = false;
	bool accepted = false;
	QTimer::singleShot(0, qApp, [&] {
		auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
		if (dialog == nullptr)
		{
			return;
		}
		dialogFound = true;
		auto* filter = dialog->findChild<QLineEdit*>(QStringLiteral("m_filterEdit"));
		auto* acceptButton = dialog->findChild<QPushButton*>(QStringLiteral("m_okButton"));
		auto* programView = dialog->findChild<QTableView*>(QStringLiteral("m_progListView"));
		filterFound = filter != nullptr;
		acceptButtonFound = acceptButton != nullptr;
		programViewFound = programView != nullptr;
		initiallyAcceptable = acceptButton != nullptr && acceptButton->isEnabled();
		if (filter == nullptr || acceptButton == nullptr || programView == nullptr)
		{
			dialog->reject();
			return;
		}
		filter->setText(QStringLiteral("qwen-no-matching-sf2-preset-345"));
		QCoreApplication::processEvents();
		programRowsFilteredOut = programView->model()->rowCount() == 0;
		acceptButton->click();
		accepted = dialog->result() == QDialog::Accepted;
		dialog->reject();
	});
	QVERIFY(QMetaObject::invokeMethod(view, "showPatchDialog", Qt::DirectConnection));
	QVERIFY(dialogFound);
	QVERIFY(filterFound);
	QVERIFY(acceptButtonFound);
	QVERIFY(programViewFound);
	QVERIFY(initiallyAcceptable);
	QVERIFY(programRowsFilteredOut);
	QVERIFY2(!accepted, "the dialog accepted a program hidden by its search filter");
	delete view;
	delete instrument;
#else
	QSKIP("SF2Player is not built in this configuration");
#endif
}

void PluginPortsMigrationTest::typedDecodeRejectsIncompleteElement()
{
	std::uint32_t* decoded = nullptr;
	int size = -1;
	lmms::base64::decode(QStringLiteral("AQID"), &decoded, &size);
	const bool rejected = decoded == nullptr && size == 0;
	delete[] decoded;
	QVERIFY2(rejected, "three decoded bytes cannot form a uint32_t element");
}

void PluginPortsMigrationTest::basicFiltersCannotBeCopied()
{
	using Filter = lmms::BasicFilters<2>;
	QVERIFY2(!std::is_copy_constructible_v<Filter>, "BasicFilters must not shallow-copy its owned double-filter subfilter");
	QVERIFY2(!std::is_copy_assignable_v<Filter>, "BasicFilters must not copy-assign its owned double-filter subfilter");
}

void PluginPortsMigrationTest::sf2PatchListKeepsEarlierDuplicateAndLaterUniqueProgram()
{
	struct Preset
	{
		int bank;
		int program;
		QString name;
	};
	using SoundFont = std::vector<Preset>;
	const std::vector<SoundFont> soundFonts{
		{{0, 5, QStringLiteral("first soundfont")}, {1, 90, QStringLiteral("other bank")}},
		{{0, 5, QStringLiteral("duplicate")}, {0, 7, QStringLiteral("later unique")}},
	};
	std::map<int, QString> programs;

	lmms::sf2::forEachUniquePresetForBank(
		static_cast<int>(soundFonts.size()), 0,
		[&soundFonts](int index) { return &soundFonts[static_cast<std::size_t>(index)]; },
		[](const SoundFont* soundFont, auto&& visitPreset) {
			for (const auto& preset : *soundFont)
			{
				visitPreset(preset);
			}
		},
		[](const SoundFont*, const Preset& preset) { return preset.bank; },
		[](const Preset& preset) { return preset.program; },
		[&programs](int program) { return programs.contains(program); },
		[&programs](const SoundFont*, const Preset& preset, int program) {
			programs.emplace(program, preset.name);
		});

	QCOMPARE(programs.size(), std::size_t{2});
	QCOMPARE(programs.at(5), QStringLiteral("first soundfont"));
	QVERIFY(programs.contains(7));
}

void PluginPortsMigrationTest::xpressiveSelectionRejectsUnavailableGraphs()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_xpressive)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);

	auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	partc::prepareInstrumentEnvironment("xpressive");
	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	auto* instrument = static_cast<lmms::Instrument*>(entry(track.get(), nullptr));
	QVERIFY(instrument != nullptr);
	auto* xpressive = static_cast<lmms::Xpressive*>(instrument);

	for (const int selection : {5, 6})
	{
		xpressive->selectedGraph().setValue(selection);
		QCOMPARE(xpressive->selectedGraph().value(), 4);
		QDomDocument document;
		auto settings = document.createElement("xpressive");
		settings.setAttribute("selectedGraph", selection);
		settings.setAttribute("id", QString::number(xpressive->selectedGraph().id()));
		document.appendChild(settings);
		xpressive->selectedGraph().loadSettings(settings, "selectedGraph");
		QCOMPARE(xpressive->selectedGraph().value(), 4);
	}

	delete instrument;
}

void PluginPortsMigrationTest::xpressiveSynthIsNotCopyable()
{
	QVERIFY2(!std::is_copy_constructible_v<lmms::ExprSynth>,
		"Assertion: ExprSynth must not be copy-constructible because it owns its expressions");
	QVERIFY2(!std::is_copy_assignable_v<lmms::ExprSynth>,
		"Assertion: ExprSynth must not be copy-assignable because it owns its expressions");
}

void PluginPortsMigrationTest::granularPitchShifterAdvertisesAllControls()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	QLibrary lib{QString::fromUtf8(PART_C_MIGRATED_granularpitchshifter)};
	lib.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib.load(), qPrintable(lib.errorString()));

	auto entry = reinterpret_cast<MainFn>(lib.resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	std::unique_ptr<lmms::Effect> fx{static_cast<lmms::Effect*>(entry(nullptr, nullptr))};
	QVERIFY(fx != nullptr);
	QVERIFY(fx->controls() != nullptr);
	QCOMPARE(fx->controls()->controlCount(), 15);
}

void PluginPortsMigrationTest::migratedPluginsPreserveBehaviour()
{
	// The QLibrary loads below are exactly what a Windows test host cannot do
	// (see the note on testHostCanLoadPluginModules()): skip at the top so the
	// failure mode is a named skip, not one loader error per module.
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	const lmms::f_cnt_t frames = lmms::Engine::audioEngine()->framesPerPeriod();

	// 1. Render the migrated plugins through the real plugin entry point.
	for (const auto& m : migratedModules())
	{
		auto* lib = new QLibrary{QString::fromUtf8(m.path)};
		lib->setLoadHints(QLibrary::PreventUnloadHint);
		QVERIFY2(lib->load(), qPrintable(QString{"%1: %2"}.arg(m.plugin, lib->errorString())));
		m_libraries.push_back(lib);

		auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
		QVERIFY2(entry != nullptr, m.plugin);

		auto* fx = static_cast<lmms::Effect*>(entry(nullptr, nullptr));
		QVERIFY2(fx != nullptr, m.plugin);

		partc::applyTestSettings(*fx, m.plugin);

		partc::PluginRender render;
		render.name = QString::fromUtf8(m.plugin);
		render.samples = partc::renderInFreshThread(*fx, frames);
		render.checksum = partc::checksum(render.samples);
		m_migrated.push_back(std::move(render));

		delete fx;
	}

	// 1b. Render the migrated instruments through the real plugin entry point.
	//     Instruments are parented to an InstrumentTrack, exactly like the
	//     engine creates them, and settings go through the instrument's own
	//     saveState()/restoreState() round trip.
	for (const auto& m : migratedInstruments())
	{
		auto* lib = new QLibrary{QString::fromUtf8(m.path)};
		lib->setLoadHints(QLibrary::PreventUnloadHint);
		QVERIFY2(lib->load(), qPrintable(QString{"%1: %2"}.arg(m.plugin, lib->errorString())));
		m_libraries.push_back(lib);

		auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
		QVERIFY2(entry != nullptr, m.plugin);

		partc::prepareInstrumentEnvironment(m.plugin);
		auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
		auto* inst = static_cast<lmms::Instrument*>(entry(track.get(), nullptr));
		QVERIFY2(inst != nullptr, m.plugin);

		partc::applyInstrumentTestSettings(*inst, m.plugin);

		partc::PluginRender render;
		render.name = QString::fromUtf8(m.plugin);
		// Plugins whose first note period and its cleanup must not touch the heap.
		const bool realtimeChecked = m.plugin == std::string{"freeboy"} || m.plugin == std::string{"tripleoscillator"} || m.plugin == std::string{"malletsstk"}
			|| m.plugin == std::string{"kicker"} || m.plugin == std::string{"gigplayer"};
		partc::RealtimeAllocationCounts realtimeCounts;
		render.samples = partc::renderInstrumentInFreshThread(*inst, frames, lmms::DefaultKey,
			realtimeChecked ? &realtimeCounts : nullptr);
		if (realtimeChecked)
		{
			QVERIFY2(realtimeCounts.allocations == 0 && realtimeCounts.deallocations == 0,
				qPrintable(QString{"%1 render allocations=%2, deallocations=%3"}.arg(render.name)
					.arg(static_cast<qulonglong>(realtimeCounts.allocations))
					.arg(static_cast<qulonglong>(realtimeCounts.deallocations))));
		}
		render.checksum = partc::checksum(render.samples);
		m_migrated.push_back(std::move(render));

		delete inst;
	}

	// 1c. Render the migrated LADSPA-hosted effects (slice 6, task #589).
	//     LadspaEffect needs its sub-plugin Key, so these go through
	//     renderLadspa() instead of the plain entry point above.
	for (const auto& spec : partc::ladspaSpecs())
	{
		auto result = partc::renderLadspa(PART_C_MIGRATED_ladspaeffect, spec, frames);
		QVERIFY2(result.loaded, qPrintable(result.error));
		QVERIFY2(result.effectOkay,
			qPrintable(QString{"%1: LadspaEffect did not instantiate the LADSPA plugin "
				"(LADSPA_PATH=%2)"}.arg(result.name, QString::fromUtf8(PART_C_LADSPA_DIR))));

		partc::PluginRender render;
		render.name = result.name;
		render.samples = result.samples;
		render.checksum = result.checksum;
		m_migrated.push_back(std::move(render));
		m_ladspa.push_back(std::move(result));
	}

	// 1d. Render the migrated LV2 host plugins (slice 8, task #589). Both
	//     resolve their DSP from the Key's "uri" attribute, so they go through
	//     the keyed render helpers instead of the plain entry point.
#ifdef PART_C_MIGRATED_lv2effect
	for (const auto& spec : partc::lv2Specs())
	{
		if (!partc::lv2BundleProvides(spec.uri))
		{
			// Optional fixture (mda-lv2) not installed here: skip it on BOTH sides —
			// the reference renderer asks the same question — so the two render lists
			// stay comparable instead of failing on a missing package.
			continue;
		}
		if (QString::fromUtf8(spec.plugin) == QLatin1String("lv2effect"))
		{
			auto result = partc::renderKeyedEffect(PART_C_MIGRATED_lv2effect, spec, frames);
			QVERIFY2(result.loaded, qPrintable(result.error));
			QVERIFY2(result.okay, qPrintable(QString{"%1: Lv2Effect did not instantiate %2"}
				.arg(result.render.name, QString::fromUtf8(spec.uri))));
			m_migrated.push_back(std::move(result.render));
		}
#ifdef PART_C_MIGRATED_lv2instrument
		else
		{
			auto result = partc::renderKeyedInstrument(PART_C_MIGRATED_lv2instrument, spec, frames,
				lmms::DefaultKey);
			QVERIFY2(result.loaded, qPrintable(result.error));
			QVERIFY2(result.okay, qPrintable(QString{"%1: Lv2Instrument did not instantiate %2"}
				.arg(result.render.name, QString::fromUtf8(spec.uri))));
			m_migrated.push_back(std::move(result.render));
		}
#endif
	}
#endif

	// 2. Render the pre-migration reference sources in a separate process.
	QTemporaryDir tmp;
	QVERIFY(tmp.isValid());
	const QString referencePath = tmp.filePath("reference-renders.bin");

	QProcess reference;
	reference.start(QString::fromUtf8(PART_C_REFERENCE_EXE), {referencePath});
	QVERIFY(reference.waitForStarted(30000));
	QVERIFY(reference.waitForFinished(300000));
	const QByteArray referenceOut = reference.readAllStandardOutput();
	const QByteArray referenceErr = reference.readAllStandardError();
	if (!referenceOut.isEmpty())
	{
		qInfo("reference renderer stdout:\n%s", referenceOut.constData());
	}
	if (!referenceErr.isEmpty())
	{
		qWarning("reference renderer stderr:\n%s", referenceErr.constData());
	}
	QCOMPARE(reference.exitStatus(), QProcess::NormalExit);
	QCOMPARE(reference.exitCode(), 0);

	m_reference = partc::readRenders(referencePath);
	QCOMPARE(m_reference.size(), m_migrated.size());

	// 3. Compare sample-exactly and report the evidence per plugin.
	for (std::size_t i = 0; i < m_migrated.size(); ++i)
	{
		const auto& migrated = m_migrated[i];
		const auto& referenceRender = m_reference[i];

		QCOMPARE(referenceRender.name, migrated.name);
		QVERIFY2(migrated.samples.size() == referenceRender.samples.size(),
			qPrintable(migrated.name));

		const float worst = partc::maxAbsDiff(migrated.samples, referenceRender.samples);

		qInfo().noquote()
			<< QString{"%1: %2 samples | first samples migrated=[%3, %4] reference=[%5, %6] "
					   "| sha256 migrated=%7 reference=%8 | max|delta|=%9"}
				   .arg(migrated.name)
				   .arg(migrated.samples.size())
				   .arg(migrated.samples[0], 0, 'g', 9)
				   .arg(migrated.samples[1], 0, 'g', 9)
				   .arg(referenceRender.samples[0], 0, 'g', 9)
				   .arg(referenceRender.samples[1], 0, 'g', 9)
				   .arg(migrated.checksum, referenceRender.checksum)
				   .arg(worst, 0, 'g', 3);

		if (migrated.name == QLatin1String("multitapecho"))
		{
			QVERIFY2(worst > 1e-6f,
				"the fixed two-stage render must differ from the single-stage old reference");
			continue;
		}

		if (migrated.name == QLatin1String("monstro"))
		{
			// The test settings give LFO 1 a 0.1 ms attack and LFO 2 a 0.2 ms
			// attack; both contribute to oscillator volume modulation.
			const auto attackFrames = static_cast<std::size_t>(
				std::ceil(0.2f * lmms::Engine::audioEngine()->outputSampleRate() / 1000.0f));
			const auto evidence = compareMonstroAttackWindows(migrated.samples,
				referenceRender.samples,
				static_cast<std::size_t>(lmms::Engine::audioEngine()->framesPerPeriod()), attackFrames);
			QVERIFY(attackFrames > 0);
			QVERIFY2(evidence.attackDifference > 1e-5f,
				"Monstro's corrected LFO attack did not change samples within its attack window");
			QVERIFY2(evidence.outsideAttackDifference == 0.0f,
				qPrintable(QString{"Monstro differs outside attack windows: attackFrames=%1 firstMismatch=%2 max|delta|=%3"}
					.arg(attackFrames)
					.arg(evidence.firstOutsideDifferenceIndex)
					.arg(evidence.outsideAttackDifference, 0, 'g', 3)));
		}
		else if (migrated.name == QLatin1String("gigplayer"))
		{
			// The frozen reference has the old half-amplitude 16-bit conversion.
			QVERIFY(migrated.samples.size() == referenceRender.samples.size());
			float scaledWorst = 0.0f;
			for (std::size_t sample = 0; sample < migrated.samples.size(); ++sample)
			{
				scaledWorst = std::max(scaledWorst, std::fabs(
					migrated.samples[sample] - 2.0f * referenceRender.samples[sample]));
			}
			QVERIFY2(scaledWorst <= 1e-6f,
				qPrintable(QString{"gigplayer render is not twice the pre-fix reference "
							   "(scaled max|delta|=%1)"}
						   .arg(scaledWorst, 0, 'g', 3)));
		}
		else
		{
			QVERIFY2(migrated.checksum == referenceRender.checksum,
				qPrintable(QString{"%1: migrated render differs from the pre-migration reference "
							   "(max|delta|=%2)"}
							   .arg(migrated.name)
							   .arg(worst, 0, 'g', 3)));
		}
	}

	// 4. Migrated but not provable in this build: report each gap explicitly
	//    so it can never be mistaken for a pass.
	for (const auto& gap : partc::unprovenGaps())
	{
		qWarning().noquote() << QString{"UNPROVEN %1: %2"}
			.arg(QString::fromUtf8(gap.plugin), QString::fromUtf8(gap.reason));
	}
}

/*! One Mallets instrument voices at most this many notes at the same time -
	the product limit of the instrument (plugins/Stk/Mallets/Mallets.cpp,
	MALLETS_VOICE_LIMIT). The limit belongs to the instrument, so two Mallets
	instruments voice voiceLimit notes each.
*/
constexpr int malletsVoiceLimit = 128;

void PluginPortsMigrationTest::malletsVoiceLimitIsEnforcedPerInstrument()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	QLibrary library{QString::fromUtf8(PART_C_MIGRATED_malletsstk)};
	library.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library.load(), qPrintable(library.errorString()));
	auto entry = reinterpret_cast<MainFn>(library.resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	const lmms::f_cnt_t frames = lmms::Engine::audioEngine()->framesPerPeriod();
	QVERIFY(frames > 0);

	constexpr int instances = 2;
	// More notes than one instrument may voice at the same time.
	constexpr int notesPerInstance = malletsVoiceLimit + 50;

	std::vector<std::unique_ptr<lmms::InstrumentTrack>> tracks;
	std::vector<lmms::Instrument*> instruments;
	tracks.reserve(instances);
	instruments.reserve(instances);
	partc::prepareInstrumentEnvironment("malletsstk");

	for (int i = 0; i < instances; ++i)
	{
		auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
		auto* inst = static_cast<lmms::Instrument*>(entry(track.get(), nullptr));
		QVERIFY(inst != nullptr);
		partc::applyInstrumentTestSettings(*inst, "malletsstk");
		tracks.push_back(std::move(track));
		instruments.push_back(inst);
	}

	struct NoteHolder
	{
		lmms::NotePlayHandle* handle = nullptr;
		lmms::Instrument* instrument = nullptr;
	};

	const lmms::Note note{lmms::TimePos{static_cast<lmms::tick_t>(frames)}, lmms::TimePos{0}, lmms::DefaultKey};
	std::vector<NoteHolder> notes;
	notes.reserve(instances * notesPerInstance);
	for (int i = 0; i < instances; ++i)
	{
		for (int j = 0; j < notesPerInstance; ++j)
		{
			auto handle = lmms::NotePlayHandleManager::acquire(
				instruments[i]->instrumentTrack(), 0, frames, note, nullptr, -1,
				lmms::NotePlayHandle::Origin::MidiClip);
			notes.push_back({handle, instruments[i]});
		}
	}

	std::vector<lmms::SampleFrame> data(static_cast<std::size_t>(frames));
	const std::span<lmms::SampleFrame> span{data};

	//! Renders one period of a note into a cleared buffer and reports whether
	//! the note produced any audio at all. A note that owns a prepared voice
	//! is audible; a note that waits for a voice is not.
	auto renderNote = [&](const NoteHolder& nh) {
		std::fill(data.begin(), data.end(), lmms::SampleFrame{0.0f, 0.0f});
		nh.instrument->playNote(nh.handle, span);
		for (const auto& frame : data)
		{
			if (frame.left() != 0.0f || frame.right() != 0.0f) { return true; }
		}
		return false;
	};

	partc::RealtimeAllocationCounts counts;
	std::vector<char> audible(notes.size(), 0);
	std::vector<char> stillAudible(notes.size(), 0);

	// Period 1: every note is started. The notes that fit into the voice
	// limit of their instrument have to be audible: they own a prepared voice,
	// not a silence marker.
	partc::RealtimeAllocationWatch::begin();
	for (std::size_t i = 0; i < notes.size(); ++i)
	{
		audible[i] = renderNote(notes[i]) ? 1 : 0;
	}
	const auto periodCounts = partc::RealtimeAllocationWatch::end();
	counts.allocations += periodCounts.allocations;
	counts.deallocations += periodCounts.deallocations;

	for (int inst = 0; inst < instances; ++inst)
	{
		const int base = inst * notesPerInstance;
		for (int j = 0; j < malletsVoiceLimit; ++j)
		{
			QVERIFY2(audible[base + j] != 0,
				qPrintable(QString{"Mallets note %1 of instrument %2 was silenced instead of "
					"taking a prepared voice"}
					.arg(j).arg(inst)));
		}
	}

	// Period 2: an instrument voices at most malletsVoiceLimit notes at a
	// time. The notes beyond the limit wait for a voice, so they stay silent
	// as long as the voices are busy.
	for (std::size_t i = 0; i < notes.size(); ++i)
	{
		stillAudible[i] = renderNote(notes[i]) ? 1 : 0;
	}

	for (int inst = 0; inst < instances; ++inst)
	{
		const int base = inst * notesPerInstance;
		int voiced = 0;
		for (int j = 0; j < notesPerInstance; ++j)
		{
			voiced += stillAudible[base + j];
		}
		QVERIFY2(voiced == malletsVoiceLimit,
			qPrintable(QString{"Mallets instrument %1 voiced %2 notes at once, the product "
				"limit of one instrument is %3"}
				.arg(inst).arg(voiced).arg(malletsVoiceLimit)));

		// The notes beyond the limit wait for a voice: they are not dropped,
		// but they are silent while every voice of the instrument is busy.
		for (int j = malletsVoiceLimit; j < notesPerInstance; ++j)
		{
			QVERIFY2(stillAudible[base + j] == 0,
				qPrintable(QString{"Mallets instrument %1 voiced its note %2 although it "
					"already had %3 notes running"}
					.arg(inst).arg(j).arg(malletsVoiceLimit)));
		}
	}

	partc::RealtimeAllocationWatch::begin();
	for (auto& nh : notes)
	{
		if (nh.handle->m_pluginData != nullptr)
		{
			nh.instrument->deleteNotePluginData(nh.handle);
		}
	}
	const auto cleanupCounts = partc::RealtimeAllocationWatch::end();
	counts.allocations += cleanupCounts.allocations;
	counts.deallocations += cleanupCounts.deallocations;

	QVERIFY2(counts.allocations == 0 && counts.deallocations == 0,
		qPrintable(QString{"render allocations=%1, deallocations=%2"}
			.arg(static_cast<qulonglong>(counts.allocations))
			.arg(static_cast<qulonglong>(counts.deallocations))));

	for (auto& nh : notes)
	{
		if (nh.handle != nullptr)
		{
			lmms::NotePlayHandleManager::release(nh.handle);
		}
	}

	for (auto* inst : instruments)
	{
		delete inst;
	}
}

/*! A device change retires the pool of the old sample rate but keeps its
	sustained notes rendering through it. The product limit belongs to the
	instrument and therefore has to cover the current pool and every retired
	pool together: starting more notes after the change must not voice more
	than malletsVoiceLimit notes of the one instrument.
*/
void PluginPortsMigrationTest::malletsVoiceLimitSurvivesDeviceChange()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	QLibrary library{QString::fromUtf8(PART_C_MIGRATED_malletsstk)};
	library.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library.load(), qPrintable(library.errorString()));
	auto entry = reinterpret_cast<MainFn>(library.resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	auto* engine = lmms::Engine::audioEngine();
	auto* device = engine->audioDev();
	QVERIFY(device != nullptr);
	const auto originalRate = device->sampleRate();
	struct RestoreRate
	{
		lmms::AudioEngine* engine;
		lmms::AudioDevice* device;
		lmms::sample_rate_t rate;
		~RestoreRate()
		{
			device->setSampleRateForTesting(rate);
			emit engine->sampleRateChanged();
		}
	} restoreRate{engine, device, originalRate};

	const lmms::f_cnt_t frames = engine->framesPerPeriod();
	QVERIFY(frames > 0);

	partc::prepareInstrumentEnvironment("malletsstk");
	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	auto* instrument = static_cast<lmms::Instrument*>(entry(track.get(), nullptr));
	QVERIFY(instrument != nullptr);
	partc::applyInstrumentTestSettings(*instrument, "malletsstk");

	const lmms::Note note{lmms::TimePos{static_cast<lmms::tick_t>(frames)},
		lmms::TimePos{0}, lmms::DefaultKey};
	std::vector<lmms::NotePlayHandle*> notes;

	auto acquireNote = [&]() {
		notes.push_back(lmms::NotePlayHandleManager::acquire(
			instrument->instrumentTrack(), 0, frames, note, nullptr, -1,
			lmms::NotePlayHandle::Origin::MidiClip));
	};

	std::vector<lmms::SampleFrame> data(static_cast<std::size_t>(frames));
	const std::span<lmms::SampleFrame> span{data};

	//! Renders one period of a note into a cleared buffer and reports whether
	//! the note produced audio. A note that owns a prepared voice is audible;
	//! a note that waits for a voice is silent.
	auto renderNote = [&](lmms::NotePlayHandle* handle) {
		std::fill(data.begin(), data.end(), lmms::SampleFrame{0.0f, 0.0f});
		instrument->playNote(handle, span);
		for (const auto& frame : data)
		{
			if (frame.left() != 0.0f || frame.right() != 0.0f) { return true; }
		}
		return false;
	};

	partc::RealtimeAllocationCounts counts;

	// Saturating the instrument's voice limit with sustained notes.
	for (int i = 0; i < malletsVoiceLimit; ++i) { acquireNote(); }

	std::vector<char> initialAudible(notes.size(), 0);
	partc::RealtimeAllocationWatch::begin();
	for (std::size_t i = 0; i < notes.size(); ++i)
	{
		initialAudible[i] = renderNote(notes[i]) ? 1 : 0;
	}
	{
		const auto periodCounts = partc::RealtimeAllocationWatch::end();
		counts.allocations += periodCounts.allocations;
		counts.deallocations += periodCounts.deallocations;
	}
	for (std::size_t i = 0; i < notes.size(); ++i)
	{
		QVERIFY2(initialAudible[i] != 0,
			qPrintable(QString{"Mallets note %1 was silenced before the device change"}
				.arg(static_cast<int>(i))));
	}
	QVERIFY2(notes.size() < static_cast<std::size_t>(2 * malletsVoiceLimit),
		"the test needs more notes than the instrument may voice at once");

	// Device change: the instrument builds a fresh pool for the new sample
	// rate and retires the one the sustained notes keep using.
	const lmms::sample_rate_t changedRate =
		originalRate == 44100 ? 32000 : 44100;
	device->setSampleRateForTesting(changedRate);
	emit engine->sampleRateChanged();
	QCOMPARE(engine->outputSampleRate(), changedRate);

	// Start more notes of the same instrument after the change.
	constexpr int extraNotes = 50;
	for (int i = 0; i < extraNotes; ++i) { acquireNote(); }

	std::vector<char> afterChange(notes.size(), 0);
	partc::RealtimeAllocationWatch::begin();
	for (std::size_t i = 0; i < notes.size(); ++i)
	{
		afterChange[i] = renderNote(notes[i]) ? 1 : 0;
	}
	{
		const auto periodCounts = partc::RealtimeAllocationWatch::end();
		counts.allocations += periodCounts.allocations;
		counts.deallocations += periodCounts.deallocations;
	}

	int voiced = 0;
	for (const char audible : afterChange) { voiced += audible; }
	QVERIFY2(voiced <= malletsVoiceLimit,
		qPrintable(QString{"Mallets instrument voiced %1 notes after the device change, "
			"the product limit of one instrument is %2"}
			.arg(voiced).arg(malletsVoiceLimit)));
	QVERIFY2(voiced == malletsVoiceLimit,
		qPrintable(QString{"Mallets instrument voiced %1 notes after the device change, "
			"expected the %2 sustained notes to keep their voices"}
			.arg(voiced).arg(malletsVoiceLimit)));

	// The sustained notes keep the voices of the retired pool; the new notes
	// wait for the shared budget instead of claiming a second instrument's
	// worth of voices from the fresh pool.
	for (int i = 0; i < malletsVoiceLimit; ++i)
	{
		QVERIFY2(afterChange[static_cast<std::size_t>(i)] != 0,
			qPrintable(QString{"Mallets sustained note %1 lost its voice across the "
				"device change"}.arg(i)));
	}
	for (std::size_t i = malletsVoiceLimit; i < notes.size(); ++i)
	{
		QVERIFY2(afterChange[i] == 0,
			qPrintable(QString{"Mallets note %1 was voiced over the instrument's limit "
				"by the fresh pool after the device change"}
				.arg(static_cast<int>(i) - malletsVoiceLimit)));
	}

	// Ending some sustained notes frees budget for the waiting notes.
	constexpr int releasedNotes = 10;
	for (int i = 0; i < releasedNotes; ++i)
	{
		QVERIFY(notes[static_cast<std::size_t>(i)]->m_pluginData != nullptr);
	}
	partc::RealtimeAllocationWatch::begin();
	for (int i = 0; i < releasedNotes; ++i)
	{
		instrument->deleteNotePluginData(notes[static_cast<std::size_t>(i)]);
	}
	{
		const auto cleanupCounts = partc::RealtimeAllocationWatch::end();
		counts.allocations += cleanupCounts.allocations;
		counts.deallocations += cleanupCounts.deallocations;
	}

	int newlyVoiced = 0;
	for (std::size_t i = malletsVoiceLimit; i < notes.size(); ++i)
	{
		newlyVoiced += renderNote(notes[i]) ? 1 : 0;
	}
	QVERIFY2(newlyVoiced == releasedNotes,
		qPrintable(QString{"Mallets voiced %1 waiting notes after %2 voices were "
			"released"}.arg(newlyVoiced).arg(releasedNotes)));

	partc::RealtimeAllocationWatch::begin();
	for (auto* handle : notes)
	{
		if (handle->m_pluginData != nullptr)
		{
			instrument->deleteNotePluginData(handle);
		}
	}
	{
		const auto cleanupCounts = partc::RealtimeAllocationWatch::end();
		counts.allocations += cleanupCounts.allocations;
		counts.deallocations += cleanupCounts.deallocations;
	}

	QVERIFY2(counts.allocations == 0 && counts.deallocations == 0,
		qPrintable(QString{"render allocations=%1, deallocations=%2"}
			.arg(static_cast<qulonglong>(counts.allocations))
			.arg(static_cast<qulonglong>(counts.deallocations))));

	for (auto* handle : notes)
	{
		lmms::NotePlayHandleManager::release(handle);
	}
	delete instrument;
}

void PluginPortsMigrationTest::monstroLfoAttackRampsWithinPeriod()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	const auto withoutModulation = renderMonstroLfoCase(false);
	QVERIFY2(withoutModulation.error.isEmpty(), qPrintable(withoutModulation.error));
	const auto withAttack = renderMonstroLfoCase(true);
	QVERIFY2(withAttack.error.isEmpty(), qPrintable(withAttack.error));

	const auto firstPeriodSampleCount = static_cast<std::size_t>(
		lmms::Engine::audioEngine()->framesPerPeriod()) * 2;
	QVERIFY(withoutModulation.samples.size() >= firstPeriodSampleCount);
	QVERIFY(withAttack.samples.size() >= firstPeriodSampleCount);

	const std::vector<float> baselineFirstPeriod{withoutModulation.samples.begin(),
		withoutModulation.samples.begin() + static_cast<std::ptrdiff_t>(firstPeriodSampleCount)};
	const std::vector<float> attackedFirstPeriod{withAttack.samples.begin(),
		withAttack.samples.begin() + static_cast<std::ptrdiff_t>(firstPeriodSampleCount)};
	float baselinePeak = 0.0f;
	for (const float sample : baselineFirstPeriod)
	{
		baselinePeak = std::max(baselinePeak, std::fabs(sample));
	}
	QVERIFY2(baselinePeak > 1e-4f, "Monstro baseline rendered silence");

	const float firstPeriodDifference = partc::maxAbsDiff(attackedFirstPeriod, baselineFirstPeriod);
	QVERIFY2(firstPeriodDifference > 1e-5f,
		qPrintable(QString{"Monstro LFO attack did not ramp within the first period (max|delta|=%1)"}
			.arg(firstPeriodDifference, 0, 'g', 3)));
}

void PluginPortsMigrationTest::gigplayerBidirectionalLoopReflectsAtExclusiveEnd()
{
#ifndef PART_C_MIGRATED_gigplayer
	QSKIP("GigPlayer is unavailable in this configuration");
#else
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_gigplayer)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);
	auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	const QString fixture = QDir{QString{QT_TESTCASE_SOURCEDIR}}
		.filePath(QStringLiteral("data/gigproof/pingpong.gig"));
	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	auto* instrument = static_cast<lmms::Instrument*>(entry(track.get(), nullptr));
	QVERIFY(instrument != nullptr);

	QDomDocument doc;
	QDomElement root = doc.createElement(QStringLiteral("instrument"));
	QDomElement saved = instrument->saveState(doc, root);
	saved.setAttribute(QStringLiteral("src"), fixture);
	saved.setAttribute(QStringLiteral("patch"), QStringLiteral("0"));
	saved.setAttribute(QStringLiteral("bank"), QStringLiteral("0"));
	instrument->restoreState(saved);

	const auto frames = lmms::Engine::audioEngine()->framesPerPeriod();
	const auto rendered = partc::renderInstrumentInFreshThread(*instrument, frames, lmms::DefaultKey);
	delete instrument;

	constexpr int LoopEnd = 128;
	constexpr int FramesAfterEnd = 8;
	constexpr double FixtureRate = 44100.0;
	const double outputRate = lmms::Engine::audioEngine()->outputSampleRate();
	const auto afterEnd = static_cast<std::size_t>(std::lround(
		(LoopEnd + FramesAfterEnd) * outputRate / FixtureRate));
	const auto atEnd = static_cast<std::size_t>(std::lround((LoopEnd + 2) * outputRate / FixtureRate));
	const auto firstPass = static_cast<std::size_t>(std::lround(
		(LoopEnd - 2 - FramesAfterEnd) * outputRate / FixtureRate));
	QVERIFY(rendered.size() > 2 * std::max(afterEnd, firstPass));

	const float endSample = rendered[2 * atEnd];
	const float reflected = rendered[2 * afterEnd];
	const float firstPassSample = rendered[2 * firstPass];
	QVERIFY2(endSample > 1e-4f,
		qPrintable(QString{"exclusive loop end should reflect to end - 2, got %1"}
			.arg(endSample, 0, 'g', 6)));
	QVERIFY(std::fabs(firstPassSample) > 1e-4f);
	QVERIFY2(std::fabs(reflected - firstPassSample) < 0.02f,
		qPrintable(QString{"bidirectional loop sample %1 should reflect from exclusive end; first pass %2"}
			.arg(reflected, 0, 'g', 6).arg(firstPassSample, 0, 'g', 6)));
#endif
}

// ---------------------------------------------------------------------------
// The GIG player's audio path (cluster new-p9-149, new-p9-150, new-p15-71).
// ---------------------------------------------------------------------------
namespace
{

//! Renders one held note and returns the peak of the rendered signal.
auto renderGigPeak(lmms::Instrument& instrument, int key, int periods) -> float
{
	using namespace lmms;

	const auto frames = Engine::audioEngine()->framesPerPeriod();
	InstrumentTrack* track = instrument.instrumentTrack();

	const Note note{TimePos{static_cast<tick_t>(frames * periods)}, TimePos{0}, key};
	NotePlayHandle handle{track, 0, frames * periods, note, nullptr, -1,
		NotePlayHandle::Origin::MidiClip};

	if (instrument.isSingleStreamed())
	{
		instrument.handleMidiEvent(
			MidiEvent{MidiNoteOn, 0, static_cast<std::int16_t>(key), 100}, TimePos{0}, 0);
	}

	std::vector<SampleFrame> data(static_cast<std::size_t>(frames));
	float peak = 0.0f;

	for (int period = 0; period < periods; ++period)
	{
		std::fill(data.begin(), data.end(), SampleFrame{0.0f, 0.0f});
		const std::span<SampleFrame> span{data};

		instrument.playNote(&handle, span);
		if (instrument.isSingleStreamed()) { instrument.play(span); }

		for (f_cnt_t frame = 0; frame < frames; ++frame)
		{
			peak = std::max(peak, std::fabs(data[frame].left()));
			peak = std::max(peak, std::fabs(data[frame].right()));
		}
	}

	return peak;
}


// The gig allocation probe hooks the POSIX allocator, so the helper and its one
// caller exist only where that hook does. PLUGIN_PORTS_TEST_NO_POSIX_ALLOCATOR_HOOK
// lets the Linux build compile the branch mingw64 takes (cluster ci-3eb9bda8aa6785a3-port).
#if defined(Q_OS_UNIX) && !defined(PLUGIN_PORTS_TEST_NO_POSIX_ALLOCATOR_HOOK)
#define PLUGIN_PORTS_TEST_HAVE_POSIX_ALLOCATOR_HOOK 1
#endif

#if defined(PART_C_MIGRATED_gigplayer) && defined(PLUGIN_PORTS_TEST_HAVE_POSIX_ALLOCATOR_HOOK)
//! Renders one new note per period and counts the heap traffic of the render.
auto renderGigNotesCountingHeap(lmms::Instrument& instrument, int key, int notes)
	-> std::pair<std::size_t, std::size_t>
{
	using namespace lmms;

	const auto frames = Engine::audioEngine()->framesPerPeriod();
	InstrumentTrack* track = instrument.instrumentTrack();

	const Note note{TimePos{static_cast<tick_t>(frames * notes)}, TimePos{0}, key};
	std::vector<NotePlayHandle*> handles;
	for (int i = 0; i < notes; ++i)
	{
		handles.push_back(NotePlayHandleManager::acquire(track, 0, frames * notes, note));
	}

	if (instrument.isSingleStreamed())
	{
		instrument.handleMidiEvent(
			MidiEvent{MidiNoteOn, 0, static_cast<std::int16_t>(key), 100}, TimePos{0}, 0);
	}

	std::vector<SampleFrame> data(static_cast<std::size_t>(frames));

	for (int i = 0; i < notes; ++i)
	{
		std::fill(data.begin(), data.end(), SampleFrame{0.0f, 0.0f});
		const std::span<SampleFrame> span{data};

		// The first note warms libgig's sample cache up; the measurement
		// starts with the second note, so that the cache is not counted.
		const bool measure = (i > 0);
		if (measure) { HeapWatch::begin(); }
		instrument.playNote(handles[static_cast<std::size_t>(i)], span);
		if (instrument.isSingleStreamed()) { instrument.play(span); }
		if (measure) { HeapWatch::end(); }
	}

	for (auto* handle : handles)
	{
		NotePlayHandleManager::release(handle);
	}

	return {HeapWatch::allocations, HeapWatch::deallocations};
}
#endif


//! Starts the given number of notes in one period and renders them.
auto renderGigNotes(lmms::Instrument& instrument, int key, int notes) -> float
{
	using namespace lmms;

	constexpr int Periods = 64;
	const auto frames = Engine::audioEngine()->framesPerPeriod();
	InstrumentTrack* track = instrument.instrumentTrack();

	const Note note{TimePos{static_cast<tick_t>(frames * Periods)}, TimePos{0}, key};
	std::vector<NotePlayHandle*> handles;
	for (int i = 0; i < notes; ++i)
	{
		handles.push_back(NotePlayHandleManager::acquire(track, 0, frames * Periods, note));
	}

	instrument.handleMidiEvent(
		MidiEvent{MidiNoteOn, 0, static_cast<std::int16_t>(key), 100}, TimePos{0}, 0);

	std::vector<SampleFrame> data(static_cast<std::size_t>(frames));
	float peak = 0.0f;

	for (int period = 0; period < Periods; ++period)
	{
		std::fill(data.begin(), data.end(), SampleFrame{0.0f, 0.0f});
		const std::span<SampleFrame> span{data};

		for (auto* handle : handles) { instrument.playNote(handle, span); }
		instrument.play(span);

		for (f_cnt_t frame = 0; frame < frames; ++frame)
		{
			peak = std::max(peak, std::fabs(data[frame].left()));
			peak = std::max(peak, std::fabs(data[frame].right()));
		}
	}

	for (auto* handle : handles) { NotePlayHandleManager::release(handle); }

	return peak;
}


//! Renders the given number of notes and reports the peak of the render.
//!
//! The render runs in a worker thread with a watchdog: an index that wraps
//! inside the audio callback keeps the callback from ever coming back, and
//! that has to show up as a failed case and not as a hanging test.
auto renderGigNotesWithWatchdog(lmms::Instrument& instrument, int key, int notes,
		float& peak) -> bool
{
	QMutex mutex;
	QWaitCondition condition;
	bool done = false;

	std::thread worker{[&] {
		const float rendered = renderGigNotes(instrument, key, notes);
		QMutexLocker locker(&mutex);
		peak = rendered;
		done = true;
		condition.wakeAll();
	}};

	bool finished = false;
	{
		QMutexLocker locker(&mutex);
		QDeadlineTimer deadline{ 30000 };
		while (!done && !deadline.hasExpired())
		{
			condition.wait(&mutex, 100);
		}
		finished = done;
	}

	if (!finished)
	{
		// The render does not come back. The worker cannot be joined, so it is
		// detached: the case fails and the test binary ends.
		worker.detach();
		return false;
	}

	worker.join();
	return true;
}


//! The synchronisation between the test and the thread that opens a GIG file.
struct GigLoadSync
{
	QMutex mutex;
	QWaitCondition condition;
	bool loaderPaused = false;
	bool loaderReleased = false;
	bool renderDone = false;
	float renderPeak = 0.0f;
};


//! The hook that pauses the file preparation until the test lets it continue.
void pauseGigFileLoad(void* context)
{
	auto* sync = static_cast<GigLoadSync*>(context);
	QMutexLocker locker(&sync->mutex);
	sync->loaderPaused = true;
	sync->condition.wakeAll();

	// The deadline only breaks a deadlock: a callback that waits for the
	// loader would keep the loader waiting for ever.
	QDeadlineTimer deadline{ 10000 };
	while (!sync->loaderReleased && !deadline.hasExpired())
	{
		sync->condition.wait(&sync->mutex, 100);
	}
}


auto readLittleEndian32(const char* data) -> std::uint32_t
{
	return static_cast<std::uint32_t>(static_cast<unsigned char>(data[0]))
		| (static_cast<std::uint32_t>(static_cast<unsigned char>(data[1])) << 8)
		| (static_cast<std::uint32_t>(static_cast<unsigned char>(data[2])) << 16)
		| (static_cast<std::uint32_t>(static_cast<unsigned char>(data[3])) << 24);
}

void writeLittleEndian32(char* data, std::uint32_t value)
{
	data[0] = static_cast<char>(value & 0xFF);
	data[1] = static_cast<char>((value >> 8) & 0xFF);
	data[2] = static_cast<char>((value >> 16) & 0xFF);
	data[3] = static_cast<char>((value >> 24) & 0xFF);
}

struct WaveChunks
{
	std::size_t format = 0;
	std::size_t data = 0;
	std::size_t dataSize = 0;
};


//! Finds the format and the data chunk of the sample inside a wave list.
auto findWaveChunksInList(const std::vector<char>& file, std::size_t begin, std::size_t end,
	WaveChunks& chunks) -> bool
{
	std::size_t inner = begin;
	while (inner + 8 <= end)
	{
		const char* const chunkId = file.data() + inner;
		const std::uint32_t chunkSize = readLittleEndian32(file.data() + inner + 4);
		if (std::memcmp(chunkId, "fmt ", 4) == 0) { chunks.format = inner + 8; }
		else if (std::memcmp(chunkId, "data", 4) == 0)
		{
			chunks.data = inner + 8;
			chunks.dataSize = chunkSize;
		}
		inner += 8 + chunkSize + (chunkSize & 1u);
	}

	return chunks.format != 0 && chunks.data != 0;
}


//! Finds the wave list of the file and the chunks of its sample.
auto findWaveChunks(const std::vector<char>& file, std::size_t begin, std::size_t end,
	WaveChunks& chunks) -> bool
{
	std::size_t offset = begin;
	while (offset + 8 <= end)
	{
		const char* const id = file.data() + offset;
		const std::uint32_t size = readLittleEndian32(file.data() + offset + 4);
		const std::size_t body = offset + 8;

		const bool isContainer = std::memcmp(id, "LIST", 4) == 0
			|| std::memcmp(id, "RIFF", 4) == 0;
		if (isContainer && body + 4 <= end)
		{
			if (std::memcmp(file.data() + body, "wave", 4) == 0)
			{
				return findWaveChunksInList(file, body + 4, body + size, chunks);
			}

			if (findWaveChunks(file, body + 4, body + size, chunks)) { return true; }
		}

		offset = body + size + (size & 1u);
	}

	return false;
}


/*!
 * Writes a GIG file whose sample is the positive full-scale value in every
 * frame, with the given bit depth.
 *
 * The tracked fixture is a valid 16-bit GIG file. A 24-bit file with the same
 * structure differs in the sample's format chunk and in the sample data
 * itself: the three bytes of a 24-bit frame replace the two bytes of a
 * 16-bit frame. The file is patched in place, so its size - and with it every
 * offset in it - stays the same.
 */
auto writeFullScaleGig(const QString& source, const QString& target, int bitDepth) -> bool
{
	const std::size_t frameSize = bitDepth == 24 ? 3 : 2;

	QFile input{source};
	if (!input.open(QIODevice::ReadOnly)) { return false; }
	const auto bytes = input.readAll();
	input.close();

	std::vector<char> file(bytes.begin(), bytes.end());

	WaveChunks chunks;
	if (!findWaveChunks(file, 0, file.size(), chunks)) { return false; }
	if (chunks.dataSize % frameSize != 0) { return false; }

	// The format chunk: the block align and the average byte rate that go
	// with the bit depth.
	char* const format = file.data() + chunks.format;
	writeLittleEndian32(format + 8, 44100u * static_cast<std::uint32_t>(frameSize));
	format[12] = static_cast<char>(frameSize);
	format[13] = 0;
	format[14] = static_cast<char>(bitDepth);
	format[15] = 0;

	// The sample data: every frame is the full-scale maximum of the bit
	// depth, written little endian.
	char* const data = file.data() + chunks.data;
	for (std::size_t frame = 0; frame < chunks.dataSize / frameSize; ++frame)
	{
		if (frameSize == 3)
		{
			data[3 * frame + 0] = static_cast<char>(0xFF);
			data[3 * frame + 1] = static_cast<char>(0xFF);
			data[3 * frame + 2] = static_cast<char>(0x7F);
		}
		else
		{
			data[2 * frame + 0] = static_cast<char>(0xFF);
			data[2 * frame + 1] = static_cast<char>(0x7F);
		}
	}

	QFile output{target};
	if (!output.open(QIODevice::WriteOnly)) { return false; }
	const bool written = output.write(file.data(), static_cast<qint64>(file.size()))
		== static_cast<qint64>(file.size());
	output.close();
	return written;
}

/*!
 * Writes a file whose bytes are not a GIG file at all, so libgig refuses it.
 */
auto writeCorruptGig(const QString& path) -> bool
{
	QFile file{path};
	if (!file.open(QIODevice::WriteOnly)) { return false; }
	const QByteArray junk = QByteArrayLiteral("this is not a GIG file");
	return file.write(junk) == junk.size();
}

/*!
 * Loads the migrated GIG player module, keeps it loaded for the life of the
 * test (the harness deletes \p libraries at the end) and answers its entry
 * point, or null when the module cannot be used at all.
 */
auto gigplayerEntry(std::vector<QLibrary*>& libraries) -> MainFn
{
	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_gigplayer)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	if (!lib->load())
	{
		delete lib;
		return nullptr;
	}
	libraries.push_back(lib);
	return reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
}

/*!
 * Opens a GIG file through the instrument's own slot, exactly the way the
 * plug-in view does when the user picks one.
 */
void gigplayerOpenFile(lmms::Instrument* instrument, const QString& file)
{
	QVERIFY(QMetaObject::invokeMethod(instrument, "openFile", Qt::DirectConnection,
		Q_ARG(QString, file), Q_ARG(bool, true)));
}

//! The normal path: a readable GIG file opens and nothing is reported.
void gigplayerCheckAValidFileReportsNothing(lmms::Instrument* instrument, lmms::Song* song)
{
	song->clearErrors();
	gigplayerOpenFile(instrument, QString::fromUtf8(PART_C_GIG_FILE));
	QVERIFY2(!song->hasErrors(), qPrintable(song->errorSummary()));
}

//! The failure path: a file that cannot be opened is named in the report.
void gigplayerCheckAFileThatCannotBeOpenedIsReported(lmms::Instrument* instrument, lmms::Song* song,
	const QString& file, const char* named)
{
	song->clearErrors();
	gigplayerOpenFile(instrument, file);
	QVERIFY2(song->hasErrors(), "a GIG file that cannot be opened was not reported");
	QVERIFY2(song->errorSummary().contains(QLatin1String(named)), qPrintable(song->errorSummary()));
}

//! An instrument that names no GIG file is empty, not broken: it reports nothing.
void gigplayerCheckAnEmptyNameReportsNothing(lmms::Instrument* instrument, lmms::Song* song)
{
	song->clearErrors();
	gigplayerOpenFile(instrument, QString());
	QVERIFY2(!song->hasErrors(), qPrintable(song->errorSummary()));
}

} // namespace


//! A GIG file that cannot be opened has to be reported. The instrument looks
//! exactly the same whether the file failed or the user simply has not picked
//! one, so without a report a corrupt or missing file is indistinguishable
//! from an empty instrument.
//!
//! Every step is a direct call, so nothing depends on a clock, a thread or a
//! device: the tracked fixture opens silently, a corrupt file and a file that
//! is not there each name themselves in the project's load report, an
//! instrument with no file reports nothing, and a good file still opens after
//! a failed one.
#if defined(PART_C_MIGRATED_gigplayer) && !defined(Q_OS_WIN)
void PluginPortsMigrationTest::gigplayerReportsAFileItCannotOpen()
{
	lmms::Song* song = lmms::Engine::getSong();
	QVERIFY(song != nullptr);

	QTemporaryDir dir;
	QVERIFY2(dir.isValid(), "no temporary directory for the GIG fixtures");
	const QString corrupt = dir.filePath(QStringLiteral("corrupt.gig"));
	QVERIFY2(writeCorruptGig(corrupt), "the corrupt GIG fixture could not be written");

	const MainFn entry = gigplayerEntry(m_libraries);
	QVERIFY2(entry != nullptr, "the migrated GIG player module did not load");

	partc::prepareInstrumentEnvironment("gigplayer");
	auto track = std::make_unique<lmms::InstrumentTrack>(song);
	auto* instrument = static_cast<lmms::Instrument*>(entry(track.get(), nullptr));
	QVERIFY(instrument != nullptr);

	gigplayerCheckAValidFileReportsNothing(instrument, song);
	gigplayerCheckAFileThatCannotBeOpenedIsReported(instrument, song, corrupt, "corrupt");
	gigplayerCheckAFileThatCannotBeOpenedIsReported(instrument, song,
		dir.filePath(QStringLiteral("missing.gig")), "missing");
	gigplayerCheckAnEmptyNameReportsNothing(instrument, song);
	gigplayerCheckAValidFileReportsNothing(instrument, song);

	delete instrument;
}
#endif


//! The audio path of the GIG player must not touch the heap: every note is
//! started and rendered, and neither the note storage nor the sample storage
//! may grow while the audio thread is inside them.
void PluginPortsMigrationTest::gigplayerAudioPathDoesNotAllocate()
{
#ifndef PART_C_MIGRATED_gigplayer
	QSKIP("GigPlayer is unavailable in this configuration");
#else
#ifdef PLUGIN_PORTS_TEST_HAVE_POSIX_ALLOCATOR_HOOK
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_gigplayer)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);
	auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	partc::prepareInstrumentEnvironment("gigplayer");
	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	auto* instrument = static_cast<lmms::Instrument*>(entry(track.get(), nullptr));
	QVERIFY(instrument != nullptr);
	partc::applyInstrumentTestSettings(*instrument, "gigplayer");

	constexpr int Notes = 8;
	const auto counts = renderGigNotesCountingHeap(*instrument, lmms::DefaultKey, Notes);
	delete instrument;

	QVERIFY2(counts.first == 0,
		qPrintable(QString{"the audio path allocated %1 times while %2 notes were played"}
			.arg(static_cast<qulonglong>(counts.first)).arg(Notes)));
	QVERIFY2(counts.second == 0,
		qPrintable(QString{"the audio path freed %1 times while %2 notes were played"}
			.arg(static_cast<qulonglong>(counts.second)).arg(Notes)));
#else
	QSKIP("The allocator hook of this test needs a POSIX allocator");
#endif
#endif
}


//! The audio callback must not wait for a GIG file that is being prepared.
//!
//! The thread that opens the file stops inside the file preparation, at the
//! point where the old code held its mutex. The audio thread renders in the
//! meantime and has to finish: a callback that waits for the loader would
//! never come back while the preparation is paused.
void PluginPortsMigrationTest::gigplayerCallbackDoesNotWaitForAFileLoad()
{
#ifndef PART_C_MIGRATED_gigplayer
	QSKIP("GigPlayer is unavailable in this configuration");
#else
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_gigplayer)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);
	auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	partc::prepareInstrumentEnvironment("gigplayer");
	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	auto* instrument = static_cast<lmms::Instrument*>(entry(track.get(), nullptr));
	QVERIFY(instrument != nullptr);
	partc::applyInstrumentTestSettings(*instrument, "gigplayer");

	const QString other = QDir{QString{QT_TESTCASE_SOURCEDIR}}
		.filePath(QStringLiteral("data/gigproof/pingpong.gig"));
	QVERIFY(QFile::exists(other));

	using HookSetter = void (*)(void (*)(void*), void*);
	const auto setHook = reinterpret_cast<HookSetter>(
		lib->resolve("lmms_gigplayer_set_file_load_hook"));
	QVERIFY2(setHook != nullptr, "the GIG player does not export its file load hook");

	GigLoadSync sync;
	setHook(pauseGigFileLoad, &sync);

	// The thread that opens the other GIG file. It stops inside the file
	// preparation, with the hook waiting.
	std::thread loader{[&] {
		QMetaObject::invokeMethod(instrument, "openFile", Qt::DirectConnection,
			Q_ARG(QString, other), Q_ARG(bool, false));
	}};

	{
		QMutexLocker locker(&sync.mutex);
		QDeadlineTimer deadline{ 10000 };
		while (!sync.loaderPaused && !deadline.hasExpired())
		{
			sync.condition.wait(&sync.mutex, 100);
		}
		QVERIFY2(sync.loaderPaused, "the file preparation was never reached");
	}

	// The audio thread renders while the file is prepared.
	const auto frames = lmms::Engine::audioEngine()->framesPerPeriod();
	std::vector<lmms::SampleFrame> data(static_cast<std::size_t>(frames));
	std::thread renderer{[&] {
		const lmms::Note note{lmms::TimePos{static_cast<lmms::tick_t>(frames * 64)},
			lmms::TimePos{}, lmms::DefaultKey};
		auto* handle = lmms::NotePlayHandleManager::acquire(track.get(), 0, frames * 64, note);

		std::fill(data.begin(), data.end(), lmms::SampleFrame{0.0f, 0.0f});
		const std::span<lmms::SampleFrame> span{data};
		instrument->handleMidiEvent(
			lmms::MidiEvent{lmms::MidiNoteOn, 0, lmms::DefaultKey, 100}, lmms::TimePos{}, 0);
		instrument->playNote(handle, span);
		instrument->play(span);

		float peak = 0.0f;
		for (const auto& frame : data)
		{
			peak = std::max(peak, std::fabs(frame.left()));
			peak = std::max(peak, std::fabs(frame.right()));
		}

		{
			QMutexLocker locker(&sync.mutex);
			sync.renderPeak = peak;
			sync.renderDone = true;
			sync.condition.wakeAll();
		}
		lmms::NotePlayHandleManager::release(handle);
	}};

	bool renderFinished = false;
	float renderPeak = 0.0f;
	{
		QMutexLocker locker(&sync.mutex);
		QDeadlineTimer deadline{ 10000 };
		while (!sync.renderDone && !deadline.hasExpired())
		{
			sync.condition.wait(&sync.mutex, 100);
		}
		renderFinished = sync.renderDone;
		renderPeak = sync.renderPeak;
	}

	// Let the loader continue, whatever the callback did.
	{
		QMutexLocker locker(&sync.mutex);
		sync.loaderReleased = true;
		sync.condition.wakeAll();
	}
	loader.join();
	renderer.join();
	setHook(nullptr, nullptr);

	QVERIFY2(renderFinished,
		"the audio callback waited for the GIG file that was being loaded");
	QVERIFY2(renderPeak > 1e-4f,
		"the audio callback rendered silence while the file was being loaded");

	delete instrument;
#endif
}


//! Overlapping notes must all be played: the note pool is large enough for
//! the notes a project can hold at the same time, and a note that does not
//! fit is not accepted at all, so that it never stays half registered.
void PluginPortsMigrationTest::gigplayerKeepsEveryOverlappingNote()
{
#ifndef PART_C_MIGRATED_gigplayer
	QSKIP("GigPlayer is unavailable in this configuration");
#else
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_gigplayer)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);
	auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	const auto renderWithNotes = [&](int notes, float& peak) -> bool {
		partc::prepareInstrumentEnvironment("gigplayer");
		auto* track = new lmms::InstrumentTrack(lmms::Engine::getSong());
		auto* instrument = static_cast<lmms::Instrument*>(entry(track, nullptr));
		if (instrument == nullptr) { return false; }
		partc::applyInstrumentTestSettings(*instrument, "gigplayer");

		const bool finished = renderGigNotesWithWatchdog(*instrument, lmms::DefaultKey, notes, peak);
		if (finished)
		{
			delete instrument;
			delete track;
		}
		// A render that does not come back keeps the instrument and its track
		// alive: the worker is still inside them.
		return finished;
	};

	float single = 0.0f;
	float many = 0.0f;
	float more = 0.0f;
	float last = 0.0f;
	float oneMore = 0.0f;

	QVERIFY2(renderWithNotes(1, single), "the render of one note did not finish");
	QVERIFY2(renderWithNotes(128, many), "the render of 128 notes did not finish");
	QVERIFY2(renderWithNotes(129, more), "the render of 129 notes did not finish");
	// 256 notes are the point where an 8 bit index into the note order wraps:
	// the render has to come back and the 256th note has to be audible.
	QVERIFY2(renderWithNotes(255, last), "the render of 255 notes did not finish");
	QVERIFY2(renderWithNotes(256, oneMore), "the render of 256 notes did not finish");

	QVERIFY2(single > 1e-4f, "a single note rendered silence");
	QVERIFY2(more > many,
		qPrintable(QString{"the 129th overlapping note was dropped: %1 notes reached %2, "
			"129 notes reached %3"}
			.arg(128).arg(many, 0, 'g', 6).arg(more, 0, 'g', 6)));
	QVERIFY2(more - many > 0.5f * single,
		qPrintable(QString{"the 129th overlapping note was not audible: %1 notes reached %2, "
			"129 notes reached %3"}
			.arg(128).arg(many, 0, 'g', 6).arg(more, 0, 'g', 6)));
	QVERIFY2(oneMore > last,
		qPrintable(QString{"the 256th overlapping note was dropped: %1 notes reached %2, "
			"256 notes reached %3"}
			.arg(255).arg(last, 0, 'g', 6).arg(oneMore, 0, 'g', 6)));
	QVERIFY2(oneMore - last > 0.5f * single,
		qPrintable(QString{"the 256th overlapping note was not audible: %1 notes reached %2, "
			"256 notes reached %3"}
			.arg(255).arg(last, 0, 'g', 6).arg(oneMore, 0, 'g', 6)));
#endif
}


//! More than 512 overlapping notes must all play.
//!
//! The note pool used to be a fixed array of 512 slots, and a note that found
//! the pool full was refused outright. A project can hold more notes than that,
//! so the pool now grows in segments: a note that finds the pool full asks the
//! control thread for another segment and starts on a later period.
//!
//! The measurement is the energy of the render (the sum of |left| + |right|
//! over every frame), which adds up over the notes whatever their phase: a
//! note that starts one period later than the others contributes its energy
//! from that period on instead of cancelling against them. The energy
//! therefore grows with the number of notes that actually play, and it
//! flattens out as soon as the pool stops accepting notes.
void PluginPortsMigrationTest::gigplayerPlaysMoreThan512OverlappingNotes()
{
#ifndef PART_C_MIGRATED_gigplayer
	QSKIP("GigPlayer is unavailable in this configuration");
#else
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_gigplayer)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);
	auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	// The growth service runs from a timer, which a test has no event loop for.
	// The test drives it between periods, where the control thread would. A
	// build without the service simply never grows the pool, and the level
	// assertions below are what decide the case.
	using GrowthService = void (*)(lmms::Instrument*);
	const auto serviceGrowth = reinterpret_cast<GrowthService>(
		lib->resolve("lmms_gigplayer_service_pool_growth"));
	const auto grow = [&](lmms::Instrument* instrument) {
		if (serviceGrowth != nullptr) { serviceGrowth(instrument); }
	};

	// The DC fixture holds one constant-level sample, so the sum of any number
	// of voices is exactly proportional to the number of voices that play, in
	// every period and whatever period each note started in.
	const QString dcFixture = QDir{QString{QT_TESTCASE_SOURCEDIR}}
		.filePath(QStringLiteral("data/gigproof/dc.gig"));
	QVERIFY2(QFile::exists(dcFixture),
		qPrintable(QString{"missing DC fixture %1: regenerate it with make_gig --dc"}
			.arg(dcFixture)));

	const auto renderEnergy = [&](int notes, double& energy) -> bool {
		partc::prepareInstrumentEnvironment("gigplayer");
		auto* track = new lmms::InstrumentTrack(lmms::Engine::getSong());
		auto* instrument = static_cast<lmms::Instrument*>(entry(track, nullptr));
		if (instrument == nullptr) { return false; }

		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("instrument"));
		QDomElement saved = instrument->saveState(doc, root);
		saved.setAttribute(QStringLiteral("src"), dcFixture);
		saved.setAttribute(QStringLiteral("patch"), QStringLiteral("0"));
		saved.setAttribute(QStringLiteral("bank"), QStringLiteral("0"));
		instrument->restoreState(saved);

		constexpr int Periods = 48;
		const auto frames = lmms::Engine::audioEngine()->framesPerPeriod();
		lmms::InstrumentTrack* instrumentTrack = instrument->instrumentTrack();
		const lmms::Note note{lmms::TimePos{static_cast<lmms::tick_t>(frames * Periods)},
			lmms::TimePos{0}, lmms::DefaultKey};

		std::vector<lmms::NotePlayHandle*> handles;
		handles.reserve(static_cast<std::size_t>(notes));
		for (int i = 0; i < notes; ++i)
		{
			handles.push_back(lmms::NotePlayHandleManager::acquire(instrumentTrack, 0,
				frames * Periods, note));
		}

		std::vector<lmms::SampleFrame> data(static_cast<std::size_t>(frames));
		double rendered = 0.0;
		for (int period = 0; period < Periods; ++period)
		{
			std::fill(data.begin(), data.end(), lmms::SampleFrame{0.0f, 0.0f});
			const std::span<lmms::SampleFrame> span{data};

			// A note the pool refused has no plugin data yet, so it is offered
			// again on the next period, after the pool has grown.
			for (auto* handle : handles) { instrument->playNote(handle, span); }
			instrument->play(span);
			grow(instrument);

			for (const auto& frame : data)
			{
				rendered += std::fabs(frame.left()) + std::fabs(frame.right());
			}
		}

		for (auto* handle : handles) { lmms::NotePlayHandleManager::release(handle); }
		delete instrument;
		delete track;
		energy = rendered;
		return true;
	};

	double one = 0.0;
	double quarter = 0.0;
	double atCap = 0.0;
	double pastCap = 0.0;

	QVERIFY2(renderEnergy(1, one), "the render of one note did not finish");
	QVERIFY2(renderEnergy(256, quarter), "the render of 256 notes did not finish");
	// 512 notes are exactly one segment of the pool: the last count the old
	// fixed array could hold.
	QVERIFY2(renderEnergy(512, atCap), "the render of 512 notes did not finish");
	// 600 notes are past that segment. The old array held 512 and refused the
	// rest, so the level of 600 notes was the level of 512 notes exactly.
	QVERIFY2(renderEnergy(600, pastCap), "the render of 600 notes did not finish");

	QVERIFY2(one > 1e-4, "a single note rendered silence");
	QVERIFY2(atCap > 1.9 * quarter,
		qPrintable(QString{"the render does not grow with the note count: 256 notes summed %1, "
			"512 notes summed %2"}.arg(quarter, 0, 'g', 8).arg(atCap, 0, 'g', 8)));
	// 600 notes are 1.17 times the level of 512; a pool that refused the notes
	// past 512 adds exactly nothing.
	QVERIFY2(pastCap > 1.1 * atCap,
		qPrintable(QString{"the notes past 512 were dropped: 512 notes summed %1, "
			"600 notes summed %2"}.arg(atCap, 0, 'g', 8).arg(pastCap, 0, 'g', 8)));
#endif
}


//! Every matching layer of one note must play: the per-note sample cap is gone.
//!
//! The voice pool used to give a note at most eight voices and silently skip
//! the matching regions after that. The layered fixture has twelve regions
//! that all match the same key, so one note has twelve matching samples, all
//! starting together and therefore in phase. The energy of that note's render
//! is twelve times the energy of a single-layer note; with the old cap it was
//! eight times, so a bound between the two tells them apart.
void PluginPortsMigrationTest::gigplayerKeepsEveryLayerOfANote()
{
#ifndef PART_C_MIGRATED_gigplayer
	QSKIP("GigPlayer is unavailable in this configuration");
#else
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_gigplayer)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);
	auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	const auto renderEnergyOf = [&](const QString& fixture, double& energy) -> bool {
		if (!QFileInfo{fixture}.exists()) { return false; }

		partc::prepareInstrumentEnvironment("gigplayer");
		auto* track = new lmms::InstrumentTrack(lmms::Engine::getSong());
		auto* instrument = static_cast<lmms::Instrument*>(entry(track, nullptr));
		if (instrument == nullptr) { return false; }

		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("instrument"));
		QDomElement saved = instrument->saveState(doc, root);
		saved.setAttribute(QStringLiteral("src"), fixture);
		saved.setAttribute(QStringLiteral("patch"), QStringLiteral("0"));
		saved.setAttribute(QStringLiteral("bank"), QStringLiteral("0"));
		instrument->restoreState(saved);

		constexpr int Periods = 16;
		const auto frames = lmms::Engine::audioEngine()->framesPerPeriod();
		lmms::InstrumentTrack* instrumentTrack = instrument->instrumentTrack();
		const lmms::Note note{lmms::TimePos{static_cast<lmms::tick_t>(frames * Periods)},
			lmms::TimePos{0}, lmms::DefaultKey};
		lmms::NotePlayHandle* handle = lmms::NotePlayHandleManager::acquire(
			instrumentTrack, 0, frames * Periods, note);

		std::vector<lmms::SampleFrame> data(static_cast<std::size_t>(frames));
		double rendered = 0.0;
		for (int period = 0; period < Periods; ++period)
		{
			std::fill(data.begin(), data.end(), lmms::SampleFrame{0.0f, 0.0f});
			const std::span<lmms::SampleFrame> span{data};
			instrument->playNote(handle, span);
			instrument->play(span);

			for (const auto& frame : data)
			{
				rendered += std::fabs(frame.left()) + std::fabs(frame.right());
			}
		}

		lmms::NotePlayHandleManager::release(handle);
		delete instrument;
		delete track;
		energy = rendered;
		return true;
	};

	// Both fixtures are constant-level, so the energy of a note is exactly the
	// number of its playing layers times the energy of one layer.
	const QString oneLayer = QDir{QString{QT_TESTCASE_SOURCEDIR}}
		.filePath(QStringLiteral("data/gigproof/dc.gig"));
	const QString layered = QDir{QString{QT_TESTCASE_SOURCEDIR}}
		.filePath(QStringLiteral("data/gigproof/layered12.gig"));

	double one = 0.0;
	double twelve = 0.0;
	QVERIFY2(renderEnergyOf(oneLayer, one), "the single-layer fixture did not render");
	QVERIFY2(renderEnergyOf(layered, twelve), "the layered fixture did not render");
	QVERIFY2(one > 1e-4, "the single-layer note rendered silence");

	QVERIFY2(twelve > 9.0 * one,
		qPrintable(QString{"the note kept only a fraction of its matching layers: one layer "
			"summed %1, twelve matching regions summed %2; the eight-voice cap is back"}
			.arg(one, 0, 'g', 8).arg(twelve, 0, 'g', 8)));
#endif
}


//! Releasing a note must not push the next note's onset one period late.
//!
//! The note walk used to erase a released note from its list and then let the
//! loop increment the iterator, which skipped the note that took the erased
//! note's place: a note started in that period stayed in the KeyDown state and
//! began to sound one audio block later. The walk now remembers the next slot
//! before it releases the current one.
//!
//! Opening another GIG file is a deterministic way to make the walk release a
//! note: every note that belongs to the replaced file state is dropped. A note
//! started after the new file was published follows the released one in the
//! order, and it has to sound in that very period. The dc fixture has a
//! constant level, so any sound at all in the period is that note's onset.
#if defined(PART_C_MIGRATED_gigplayer) && !defined(Q_OS_WIN)
void PluginPortsMigrationTest::gigplayerReleasingANoteStartsTheNextNoteInTheSamePeriod()
{
	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_gigplayer)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);
	auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	const QString fixture = QDir{QString{QT_TESTCASE_SOURCEDIR}}
		.filePath(QStringLiteral("data/gigproof/dc.gig"));
	// tests/data/gigproof/dc.gig is tracked with the sources, so a checkout
	// always has it; a missing fixture is a broken tree, not a reason to pass.
	QVERIFY2(QFileInfo::exists(fixture),
		"tests/data/gigproof/dc.gig is missing from the checkout");

	partc::prepareInstrumentEnvironment("gigplayer");
	auto* track = new lmms::InstrumentTrack(lmms::Engine::getSong());
	auto* instrument = static_cast<lmms::Instrument*>(entry(track, nullptr));
	QVERIFY(instrument != nullptr);

	QDomDocument doc;
	QDomElement root = doc.createElement(QStringLiteral("instrument"));
	QDomElement saved = instrument->saveState(doc, root);
	saved.setAttribute(QStringLiteral("src"), fixture);
	saved.setAttribute(QStringLiteral("patch"), QStringLiteral("0"));
	saved.setAttribute(QStringLiteral("bank"), QStringLiteral("0"));
	instrument->restoreState(saved);

	const auto frames = lmms::Engine::audioEngine()->framesPerPeriod();
	constexpr int NoteLength = 4;
	lmms::InstrumentTrack* instrumentTrack = instrument->instrumentTrack();
	const lmms::Note note{lmms::TimePos{static_cast<lmms::tick_t>(frames * NoteLength)},
		lmms::TimePos{0}, lmms::DefaultKey};
	std::vector<lmms::SampleFrame> data(static_cast<std::size_t>(frames));
	const std::span<lmms::SampleFrame> span{data};

	const auto renderPeriod = [&]() -> double {
		std::fill(data.begin(), data.end(), lmms::SampleFrame{0.0f, 0.0f});
		instrument->play(span);

		double energy = 0.0;
		for (const auto& frame : data)
		{
			energy += std::fabs(frame.left()) + std::fabs(frame.right());
		}
		return energy;
	};

	lmms::NotePlayHandle* released = lmms::NotePlayHandleManager::acquire(
		instrumentTrack, 0, frames * NoteLength, note);
	instrument->playNote(released, span);
	const double firstEnergy = renderPeriod();
	QVERIFY2(firstEnergy > 1e-4,
		qPrintable(QString{"the first note rendered silence, so there is no note to release: %1"}
			.arg(firstEnergy, 0, 'g', 8)));

	// A new file state. In the next period the walk releases the note above,
	// because its samples belong to the file that was replaced.
	QVERIFY2(QMetaObject::invokeMethod(instrument, "openFile", Qt::DirectConnection,
			Q_ARG(QString, fixture), Q_ARG(bool, false)),
		"opening the GIG file again failed");

	lmms::NotePlayHandle* started = lmms::NotePlayHandleManager::acquire(
		instrumentTrack, 0, frames * NoteLength, note);
	std::fill(data.begin(), data.end(), lmms::SampleFrame{0.0f, 0.0f});
	instrument->playNote(started, span);
	const double releasePeriod = renderPeriod();
	const double followingPeriod = renderPeriod();

	lmms::NotePlayHandleManager::release(started);
	lmms::NotePlayHandleManager::release(released);
	delete instrument;
	delete track;

	QVERIFY2(followingPeriod > 1e-4,
		qPrintable(QString{"the note after the released one never sounded: the release period "
			"rendered %1, the next period rendered %2"}
			.arg(releasePeriod, 0, 'g', 8).arg(followingPeriod, 0, 'g', 8)));
	QVERIFY2(releasePeriod > 1e-4,
		qPrintable(QString{"the note that followed the released note was skipped for one period: "
			"the release period rendered %1, the next period rendered %2"}
			.arg(releasePeriod, 0, 'g', 8).arg(followingPeriod, 0, 'g', 8)));
}
#endif


//! A note must survive a global voice-pool exhaustion and then play.
//!
//! The starting pool holds 512 voices. Forty-two notes of the twelve-layer
//! fixture take 504 of them, leaving eight: the next note cannot get its twelve
//! voices, rolls the pass back and asks for another segment. Once the pool has
//! grown, all twenty notes that follow play their twelve layers. With the old
//! behaviour the pool had no room at all, so those notes would contribute
//! nothing and the energy would stay at the level of forty-two notes.
void PluginPortsMigrationTest::gigplayerSurvivesGlobalVoicePoolExhaustion()
{
#ifndef PART_C_MIGRATED_gigplayer
	QSKIP("GigPlayer is unavailable in this configuration");
#else
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_gigplayer)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);
	auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	// The growth service is the driver, not the claim: a build without it never
	// grows the pool, and the level assertion below decides the case.
	using GrowthService = void (*)(lmms::Instrument*);
	const auto serviceGrowth = reinterpret_cast<GrowthService>(
		lib->resolve("lmms_gigplayer_service_pool_growth"));
	const auto grow = [&](lmms::Instrument* instrument) {
		if (serviceGrowth != nullptr) { serviceGrowth(instrument); }
	};

	// Every note takes exactly one voice, so what runs out is the global voice
	// pool and not a per-note layer cap. The fixture is constant-level, so the
	// energy is exactly proportional to the number of notes that played.
	const QString single = QDir{QString{QT_TESTCASE_SOURCEDIR}}
		.filePath(QStringLiteral("data/gigproof/dc.gig"));
	QVERIFY2(QFile::exists(single),
		qPrintable(QString{"missing DC fixture %1: regenerate it with make_gig --dc"}
			.arg(single)));

	const auto renderNotes = [&](int fillers, int late, double& energy) -> bool {
		partc::prepareInstrumentEnvironment("gigplayer");
		auto* track = new lmms::InstrumentTrack(lmms::Engine::getSong());
		auto* instrument = static_cast<lmms::Instrument*>(entry(track, nullptr));
		if (instrument == nullptr) { return false; }

		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("instrument"));
		QDomElement saved = instrument->saveState(doc, root);
		saved.setAttribute(QStringLiteral("src"), single);
		saved.setAttribute(QStringLiteral("patch"), QStringLiteral("0"));
		saved.setAttribute(QStringLiteral("bank"), QStringLiteral("0"));
		instrument->restoreState(saved);

		constexpr int Periods = 32;
		const auto frames = lmms::Engine::audioEngine()->framesPerPeriod();
		lmms::InstrumentTrack* instrumentTrack = instrument->instrumentTrack();
		const lmms::Note note{lmms::TimePos{static_cast<lmms::tick_t>(frames * Periods)},
			lmms::TimePos{0}, lmms::DefaultKey};

		std::vector<lmms::NotePlayHandle*> handles;
		handles.reserve(static_cast<std::size_t>(fillers + late));
		for (int i = 0; i < fillers + late; ++i)
		{
			handles.push_back(lmms::NotePlayHandleManager::acquire(instrumentTrack, 0,
				frames * Periods, note));
		}

		std::vector<lmms::SampleFrame> data(static_cast<std::size_t>(frames));
		double rendered = 0.0;
		for (int period = 0; period < Periods; ++period)
		{
			std::fill(data.begin(), data.end(), lmms::SampleFrame{0.0f, 0.0f});
			const std::span<lmms::SampleFrame> span{data};

			// The fillers come first, so they take the voices of the starting
			// pool before the late notes (the last handles) are offered.
			for (auto* handle : handles) { instrument->playNote(handle, span); }
			instrument->play(span);
			grow(instrument);

			for (const auto& frame : data)
			{
				rendered += std::fabs(frame.left()) + std::fabs(frame.right());
			}
		}

		for (auto* handle : handles) { lmms::NotePlayHandleManager::release(handle); }
		delete instrument;
		delete track;
		energy = rendered;
		return true;
	};

	// The starting voice pool is 8 segments of 64 voices: one voice per filler
	// note takes every one of them, so the notes that follow find it empty.
	constexpr int Fillers = 512;
	constexpr int Late = 64;

	double fillersOnly = 0.0;
	double withLate = 0.0;
	QVERIFY2(renderNotes(Fillers, 0, fillersOnly), "the filler render did not finish");
	QVERIFY2(renderNotes(Fillers, Late, withLate), "the exhaustion render did not finish");

	QVERIFY2(fillersOnly > 1e-4, "the filler notes rendered silence");
	// 576 notes are 1.125 times the level of 512. A pool that dropped the notes
	// that found it empty adds exactly nothing.
	QVERIFY2(withLate > 1.06 * fillersOnly,
		qPrintable(QString{"the notes that found the voice pool empty never played: 512 notes "
			"summed %1, 512 notes plus 64 after the pool grew summed %2"}
			.arg(fillersOnly, 0, 'g', 8).arg(withLate, 0, 'g', 8)));
#endif
}


//! A full-scale 24-bit sample has to play at the full scale of the output.
//!
//! Both bit depths normalise a full-scale sample to the digital full scale:
//! the 16-bit path divides by 0x8000 (BUG-8), the 24-bit path shifts the value
//! left by eight and divides it by 0x80000000. The two full-scale fixtures
//! therefore render at the same level. A 24-bit sample that divided by
//! 0x100000000 would play at half of the expected level, i.e. at half the
//! level of the 16-bit fixture.
void PluginPortsMigrationTest::gigplayer24BitSamplePlaysAtFullScale()
{
#ifndef PART_C_MIGRATED_gigplayer
	QSKIP("GigPlayer is unavailable in this configuration");
#else
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_gigplayer)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);
	auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	partc::prepareInstrumentEnvironment("gigplayer");
	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	auto* instrument = static_cast<lmms::Instrument*>(entry(track.get(), nullptr));
	QVERIFY(instrument != nullptr);

	QTemporaryDir directory;
	QVERIFY(directory.isValid());
	const QString fixture16 = directory.filePath(QStringLiteral("fullscale16.gig"));
	const QString fixture24 = directory.filePath(QStringLiteral("fullscale24.gig"));
	QVERIFY2(writeFullScaleGig(QString::fromUtf8(PART_C_GIG_FILE), fixture16, 16),
		"the 16-bit test fixture could not be written");
	QVERIFY2(writeFullScaleGig(QString::fromUtf8(PART_C_GIG_FILE), fixture24, 24),
		"the 24-bit test fixture could not be written");

	const auto renderFixture = [&](const QString& path) {
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("instrument"));
		QDomElement saved = instrument->saveState(doc, root);
		saved.setAttribute(QStringLiteral("src"), path);
		saved.setAttribute(QStringLiteral("patch"), QStringLiteral("0"));
		saved.setAttribute(QStringLiteral("bank"), QStringLiteral("0"));
		instrument->restoreState(saved);
		return renderGigPeak(*instrument, lmms::DefaultKey, 64);
	};

	const float peak16 = renderFixture(fixture16);
	const float peak24 = renderFixture(fixture24);
	delete instrument;

	QVERIFY2(peak16 > 0.05f,
		qPrintable(QString{"the full-scale 16-bit fixture rendered at %1, which is silence"}
			.arg(peak16, 0, 'g', 6)));

	const float ratio = peak24 / peak16;
	QVERIFY2(ratio > 0.9f,
		qPrintable(QString{"a full-scale 24-bit sample played at %1, which is half the "
			"level of the full-scale 16-bit sample (%2)"}
			.arg(peak24, 0, 'g', 6).arg(peak16, 0, 'g', 6)));
	QVERIFY2(ratio < 1.1f,
		qPrintable(QString{"a full-scale 24-bit sample played at %1, which is not the "
			"level of the full-scale 16-bit sample (%2)"}
			.arg(peak24, 0, 'g', 6).arg(peak16, 0, 'g', 6)));
#endif
}


void PluginPortsMigrationTest::gigplayerSingleFrameLoopRepeatsFrame()
{
#ifndef PART_C_MIGRATED_gigplayer
	QSKIP("GigPlayer is unavailable in this configuration");
#else
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_gigplayer)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);
	auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	const QString fixture = QDir{QString{QT_TESTCASE_SOURCEDIR}}
		.filePath(QStringLiteral("data/gigproof/single-frame-loop.gig"));
	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	auto* instrument = static_cast<lmms::Instrument*>(entry(track.get(), nullptr));
	QVERIFY(instrument != nullptr);

	QDomDocument doc;
	QDomElement root = doc.createElement(QStringLiteral("instrument"));
	QDomElement saved = instrument->saveState(doc, root);
	saved.setAttribute(QStringLiteral("src"), fixture);
	saved.setAttribute(QStringLiteral("patch"), QStringLiteral("0"));
	saved.setAttribute(QStringLiteral("bank"), QStringLiteral("0"));
	instrument->restoreState(saved);

	const auto frames = lmms::Engine::audioEngine()->framesPerPeriod();
	const auto rendered = partc::renderInstrumentInFreshThread(*instrument, frames, lmms::DefaultKey);
	delete instrument;

	constexpr int LoopEnd = 65;
	constexpr int FirstRepeat = LoopEnd + 5;
	constexpr int LaterRepeat = LoopEnd + 25;
	constexpr double FixtureRate = 44100.0;
	const double outputRate = lmms::Engine::audioEngine()->outputSampleRate();
	const auto first = static_cast<std::size_t>(std::lround(FirstRepeat * outputRate / FixtureRate));
	const auto later = static_cast<std::size_t>(std::lround(LaterRepeat * outputRate / FixtureRate));
	QVERIFY(rendered.size() > 2 * later);

	const float firstRepeat = rendered[2 * first];
	const float laterRepeat = rendered[2 * later];
	QVERIFY(std::fabs(firstRepeat) > 1e-4f);
	QVERIFY2(std::fabs(laterRepeat - firstRepeat) < 0.001f,
		qPrintable(QString{"one-frame loop should repeat frame 64, got %1 then %2"}
			.arg(laterRepeat, 0, 'g', 6).arg(firstRepeat, 0, 'g', 6)));
#endif
}

// A GIG file can declare a forward loop whose length is zero. The loop index
// helper takes the index modulo the loop length, so a player that honours such
// a loop divides by zero on the audio thread. A loop of zero length holds no
// frames: the player must ignore it and play the sample straight through.
//
// The check drives the built GigPlayer module, so it is compiled only where
// that module exists and the test host can load it (not Windows, see the note
// on testHostCanLoadPluginModules()). Everywhere else it asserts.
void PluginPortsMigrationTest::gigplayerZeroLengthLoopPlaysThrough()
{
#if defined(PART_C_MIGRATED_gigplayer) && !defined(Q_OS_WIN)
	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_gigplayer)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);
	auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	const QString fixture = QDir{QString{QT_TESTCASE_SOURCEDIR}}
		.filePath(QStringLiteral("data/gigproof/zero-length-loop.gig"));
	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	auto* instrument = static_cast<lmms::Instrument*>(entry(track.get(), nullptr));
	QVERIFY(instrument != nullptr);

	QDomDocument doc;
	QDomElement root = doc.createElement(QStringLiteral("instrument"));
	QDomElement saved = instrument->saveState(doc, root);
	saved.setAttribute(QStringLiteral("src"), fixture);
	saved.setAttribute(QStringLiteral("patch"), QStringLiteral("0"));
	saved.setAttribute(QStringLiteral("bank"), QStringLiteral("0"));
	instrument->restoreState(saved);

	const auto frames = lmms::Engine::audioEngine()->framesPerPeriod();
	const auto rendered = partc::renderInstrumentInFreshThread(*instrument, frames, lmms::DefaultKey);
	delete instrument;

	// The fixture is silent before the loop start at frame 64 and carries a
	// constant level from it on, so a player that wraps at the zero-length
	// loop start renders silence there.
	constexpr int LoopStart = 64;
	constexpr double FixtureRate = 44100.0;
	const double outputRate = lmms::Engine::audioEngine()->outputSampleRate();
	const auto outputFrame = [&](int fixtureFrame) {
		return static_cast<std::size_t>(std::lround(fixtureFrame * outputRate / FixtureRate));
	};

	QVERIFY(rendered.size() > 2 * outputFrame(1000));

	const float beforeLoop = rendered[2 * outputFrame(LoopStart - 16)];
	QVERIFY2(std::fabs(beforeLoop) < 1e-6f,
		qPrintable(QString{"frame %1 before the loop start is not silent (%2)"}
			.arg(LoopStart - 16).arg(beforeLoop, 0, 'g', 6)));

	for (const int frame : {LoopStart + 8, 4 * LoopStart, 1000})
	{
		const float sample = rendered[2 * outputFrame(frame)];
		QVERIFY2(std::fabs(sample) > 1e-4f,
			qPrintable(QString{"frame %1 after the zero-length loop start is silent (%2): the "
				"player must ignore a loop of zero length and keep reading the sample"}
				.arg(frame).arg(sample, 0, 'g', 6)));
	}
#endif
}

// The GIG player mixes EVERY sample of EVERY note into ONE shared output
// buffer per period. A sample whose resampler made no progress contributes
// nothing, and it must not touch the frames the other samples have already
// mixed into that buffer.
void PluginPortsMigrationTest::gigplayerNoProgressFallbackKeepsEarlierSamples()
{
#ifndef PART_C_MIGRATED_gigplayer
	QSKIP("GigPlayer is unavailable in this configuration");
#else
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_gigplayer)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);

	// The mixing step of the render path, exported by the module so that the
	// no-progress case can be driven with an injected resampler result.
	using MixResampledBlock = lmms::f_cnt_t (*)(lmms::SampleFrame*, lmms::f_cnt_t, lmms::f_cnt_t,
		const lmms::SampleFrame*, lmms::f_cnt_t, lmms::f_cnt_t);
	auto mix = reinterpret_cast<MixResampledBlock>(lib->resolve("gigplayerMixResampledBlock"));
	QVERIFY2(mix != nullptr, "the GigPlayer module does not export gigplayerMixResampledBlock");

	constexpr lmms::f_cnt_t frames = 64;
	std::array<lmms::SampleFrame, frames> shared{};

	// Another sample of the same note has already mixed its audio into the
	// shared buffer of this period.
	shared[0] = lmms::SampleFrame{0.5f, -0.25f};
	shared[1] = lmms::SampleFrame{0.25f, 0.125f};

	// A sample whose resampler made no progress: it consumed no input and
	// produced no output.
	const std::array<lmms::SampleFrame, 4> notProduced{};
	const auto mixedNothing = mix(shared.data(), 0, frames, notProduced.data(), 0, 0);
	QCOMPARE(mixedNothing, lmms::f_cnt_t{0});

	QVERIFY2(shared[0].left() == 0.5f && shared[0].right() == -0.25f,
		qPrintable(QString{"the no-progress fallback erased the audio of the earlier samples: %1, %2"}
			.arg(shared[0].left(), 0, 'g', 6).arg(shared[0].right(), 0, 'g', 6)));
	QVERIFY2(shared[1].left() == 0.25f && shared[1].right() == 0.125f,
		qPrintable(QString{"the no-progress fallback erased the audio of the earlier samples: %1, %2"}
			.arg(shared[1].left(), 0, 'g', 6).arg(shared[1].right(), 0, 'g', 6)));

	// The frames this sample did not fill stay silent.
	for (lmms::f_cnt_t i = 2; i < frames; ++i)
	{
		QVERIFY(shared[i].left() == 0.0f && shared[i].right() == 0.0f);
	}

	// A sample that DID produce frames adds them to the shared buffer; it
	// never overwrites what the other samples mixed in.
	const std::array<lmms::SampleFrame, 4> produced{
		lmms::SampleFrame{0.25f, 0.125f}, lmms::SampleFrame{0.5f, 0.25f},
		lmms::SampleFrame{0.125f, 0.5f}, lmms::SampleFrame{0.25f, 0.25f}};
	const auto mixedFrames = mix(shared.data(), 0, frames, produced.data(), 8, produced.size());
	QCOMPARE(mixedFrames, lmms::f_cnt_t{produced.size()});
	QCOMPARE(shared[0].left(), 0.75f);
	QCOMPARE(shared[0].right(), -0.125f);
	QCOMPARE(shared[1].left(), 0.75f);
	QCOMPARE(shared[1].right(), 0.375f);
	QCOMPARE(shared[2].left(), 0.125f);
	QCOMPARE(shared[2].right(), 0.5f);
#endif
}


namespace
{

//! A fake GIG sample: frame i is four bytes of value i + 1; reads stop at `length`.
struct FakeGigSource
{
	long position = 0;
	long length = 0;
};

long fakeGigRead(void* context, void* destination, long frames)
{
	auto* source = static_cast<FakeGigSource*>(context);
	auto* bytes = static_cast<std::int8_t*>(destination);
	long done = 0;
	for (; done < frames && source->position < source->length; ++done, ++source->position)
	{
		for (int b = 0; b < 4; ++b) { bytes[done * 4 + b] = static_cast<std::int8_t>(source->position + 1); }
	}
	return done;
}

long fakeGigPosition(void* context) { return static_cast<FakeGigSource*>(context)->position; }
void fakeGigSeek(void* context, long frame) { static_cast<FakeGigSource*>(context)->position = frame; }

struct FakeGigLoopSource
{
	void* context;
	long (*read)(void*, void*, long);
	long (*position)(void*);
	void (*seek)(void*, long);
};

} // namespace

// A forward loop whose source runs out before the block is full (a loop that
// lies past the end of the sample data, or a short Read()) must not leave the
// tail of the block uninitialised: the caller converts the whole block.
void PluginPortsMigrationTest::gigplayerForwardLoopZeroFillsShortRead()
{
#ifndef PART_C_MIGRATED_gigplayer
	QSKIP("GigPlayer is unavailable in this configuration");
#else
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_gigplayer)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);

	using ReadForwardLoop = lmms::f_cnt_t (*)(const FakeGigLoopSource*, std::int8_t*, unsigned long,
		lmms::f_cnt_t, lmms::f_cnt_t, lmms::f_cnt_t);
	auto readLoop = reinterpret_cast<ReadForwardLoop>(lib->resolve("gigplayerReadForwardLoop"));
	QVERIFY2(readLoop != nullptr, "the GigPlayer module does not export gigplayerReadForwardLoop");

	constexpr unsigned long frameSize = 4;
	constexpr lmms::f_cnt_t frames = 16;

	// Short read: the sample has 100 frames but the loop ends at 200, so the
	// source runs dry after 10 frames. The buffer is poisoned beforehand.
	{
		FakeGigSource fake{90, 100};
		const FakeGigLoopSource source{&fake, fakeGigRead, fakeGigPosition, fakeGigSeek};
		std::array<std::int8_t, frames * frameSize> buffer;
		buffer.fill(0x55);
		const auto read = readLoop(&source, buffer.data(), frameSize, frames, 64, 200);
		QCOMPARE(read, lmms::f_cnt_t{10});
		for (std::size_t i = 0; i < buffer.size(); ++i)
		{
			const std::int8_t expected = i < 10 * frameSize ? static_cast<std::int8_t>(90 + i / frameSize + 1) : 0;
			QVERIFY2(buffer[i] == expected,
				qPrintable(QString{"byte %1 is %2, expected %3 (unread tail must be zero)"}
					.arg(i).arg(buffer[i]).arg(expected)));
		}
	}

	// A loop that really wraps keeps filling the whole block from the loop start.
	{
		FakeGigSource fake{6, 100};
		const FakeGigLoopSource source{&fake, fakeGigRead, fakeGigPosition, fakeGigSeek};
		std::array<std::int8_t, frames * frameSize> buffer;
		buffer.fill(0x55);
		const auto read = readLoop(&source, buffer.data(), frameSize, frames, 4, 8);
		QCOMPARE(read, frames);
		for (lmms::f_cnt_t i = 0; i < frames; ++i)
		{
			const int frame = i < 2 ? 6 + i : 4 + (i - 2) % 4;
			QCOMPARE(static_cast<int>(buffer[i * frameSize]), frame + 1);
		}
	}
#endif
}


void PluginPortsMigrationTest::dispersionRemainsStableAboveNyquist()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	auto* device = lmms::Engine::audioEngine()->audioDev();
	QVERIFY(device != nullptr);
	const auto originalRate = device->sampleRate();
	struct RestoreSampleRate
	{
		lmms::AudioDevice* device;
		lmms::sample_rate_t rate;
		~RestoreSampleRate() { device->setSampleRateForTesting(rate); }
	} restoreRate{device, originalRate};

	device->setSampleRateForTesting(32000);
	QCOMPARE(device->sampleRate(), 32000);

	QLibrary library{QString::fromUtf8(PART_C_MIGRATED_dispersion)};
	library.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library.load(), qPrintable(library.errorString()));
	auto entry = reinterpret_cast<MainFn>(library.resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);
	auto effect = std::unique_ptr<lmms::Effect>{static_cast<lmms::Effect*>(entry(nullptr, nullptr))};
	QVERIFY(effect != nullptr);

	QDomDocument doc;
	QDomElement root = doc.createElement("effect");
	root.setAttribute("on", 1);
	root.setAttribute("wet", 1);
	root.setAttribute("autoquit", 0);
	QDomElement controls = effect->controls()->saveState(doc, root);
	controls.setAttribute("amount", "1");
	QDomElement frequency = controls.firstChildElement("freq");
	QVERIFY(!frequency.isNull());
	frequency.setAttribute("value", "20000");
	QDomElement resonance = controls.firstChildElement("reso");
	QVERIFY(!resonance.isNull());
	resonance.setAttribute("value", "0.707");
	controls.setAttribute("feedback", "0");
	controls.setAttribute("dc", "0");
	effect->loadSettings(root);
	QDomDocument actualDoc;
	QDomElement actualRoot = actualDoc.createElement("effect");
	const QDomElement actualControls = effect->controls()->saveState(actualDoc, actualRoot);
	QCOMPARE(actualControls.attribute("amount").toInt(), 1);
	QCOMPARE(actualControls.firstChildElement("freq").attribute("value").toFloat(), 20000.0f);

	constexpr lmms::f_cnt_t frames = 128;
	std::array<lmms::SampleFrame, frames> buffer{};
	lmms::SampleFrame* busPointers[] = {buffer.data()};
	float peak = 0.0f;
	for (int block = 0; block < 32; ++block)
	{
		buffer.fill(lmms::SampleFrame{0.0f, 0.0f});
		if (block == 0) { buffer[0] = lmms::SampleFrame{1.0f, 1.0f}; }
		lmms::AudioBus bus{busPointers, 1, frames};
		effect->processAudioBuffer(bus);
		for (const auto& sample : buffer)
		{
			QVERIFY(std::isfinite(sample.left()) && std::isfinite(sample.right()));
			peak = std::max(peak, std::max(std::abs(sample.left()), std::abs(sample.right())));
		}
	}
	qInfo("Dispersion high-frequency render peak=%g", peak);
	QVERIFY(peak < 1000.0f);
}

void PluginPortsMigrationTest::dynamicsProcessorRejectsShortWaveShape()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	const auto module = std::find_if(migratedModules().begin(), migratedModules().end(),
		[](const MigratedModule& candidate) { return std::string{candidate.plugin} == "dynamicsprocessor"; });
	QVERIFY(module != migratedModules().end());

	QLibrary library{QString::fromUtf8(module->path)};
	library.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library.load(), qPrintable(library.errorString()));
	auto entry = reinterpret_cast<MainFn>(library.resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);
	std::unique_ptr<lmms::Effect> effect{
		static_cast<lmms::Effect*>(entry(nullptr, nullptr))};
	QVERIFY(effect != nullptr);

	QDomDocument inputDoc;
	QDomElement inputRoot = inputDoc.createElement("effect");
	auto controls = effect->controls()->saveState(inputDoc, inputRoot);
	const std::array<float, 1> shortShape{0.9f};
	QString encodedShortShape;
	lmms::base64::encode(reinterpret_cast<const char*>(shortShape.data()),
		static_cast<int>(sizeof(shortShape)), encodedShortShape);
	controls.setAttribute(QStringLiteral("waveShape"), encodedShortShape);
	effect->loadSettings(inputRoot);

	std::array<float, 200> defaultShape{};
	for (int i = 0; i < static_cast<int>(defaultShape.size()); ++i)
	{
		defaultShape[i] = (static_cast<float>(i) + 1.0f) / 200.0f;
	}
	QString expectedWaveShape;
	lmms::base64::encode(reinterpret_cast<const char*>(defaultShape.data()),
		static_cast<int>(sizeof(defaultShape)), expectedWaveShape);

	QDomDocument outputDoc;
	QDomElement outputRoot = outputDoc.createElement("effect");
	const auto savedControls = effect->controls()->saveState(outputDoc, outputRoot);
	QCOMPARE(savedControls.attribute(QStringLiteral("waveShape")), expectedWaveShape);
}

// The envelope level is scaled by 200 to index the 200-point wave shape. A level
// above the table (including one whose x200 is beyond the int range, about
// 10.7 million) must read the last point. The curve here has samples[0] = 0.005
// and samples[199] = 1.0, so a wrong index changes the output, not just the path.
void PluginPortsMigrationTest::dynamicsProcessorHugeLevelReadsLastCurvePoint()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	std::array<float, 200> shape{};
	for (int i = 0; i < static_cast<int>(shape.size()); ++i)
	{
		shape[i] = (static_cast<float>(i) + 1.0f) / 200.0f;
	}
	QString encodedShape;
	lmms::base64::encode(reinterpret_cast<const char*>(shape.data()),
		static_cast<int>(sizeof(shape)), encodedShape);

	// Settles a fresh instance on a constant input level and returns the last output sample.
	const auto settledOutput = [&](float level, float& last) {
		QLibrary library{QString::fromUtf8(PART_C_MIGRATED_dynamicsprocessor)};
		library.setLoadHints(QLibrary::PreventUnloadHint);
		QVERIFY2(library.load(), qPrintable(library.errorString()));
		auto entry = reinterpret_cast<MainFn>(library.resolve("lmms_plugin_main"));
		QVERIFY(entry != nullptr);
		auto effect = std::unique_ptr<lmms::Effect>{static_cast<lmms::Effect*>(entry(nullptr, nullptr))};
		QVERIFY(effect != nullptr);

		QDomDocument doc;
		QDomElement root = doc.createElement("effect");
		root.setAttribute("on", 1);
		root.setAttribute("wet", 1);
		root.setAttribute("autoquit", 0);
		QDomElement controls = effect->controls()->saveState(doc, root);
		controls.setAttribute("inputGain", "1");
		controls.setAttribute("outputGain", "1");
		controls.setAttribute("attack", "1");
		controls.setAttribute("release", "1");
		controls.setAttribute("stereoMode", "0");
		controls.setAttribute("waveShape", encodedShape);
		effect->loadSettings(root);

		// 64 blocks of 128 frames: far longer than the 1 ms attack/release, so the envelope settles.
		constexpr lmms::f_cnt_t frames = 128;
		std::array<lmms::SampleFrame, frames> buffer{};
		lmms::SampleFrame* busPointers[] = {buffer.data()};
		for (int block = 0; block < 64; ++block)
		{
			buffer.fill(lmms::SampleFrame{level, level});
			lmms::AudioBus bus{busPointers, 1, frames};
			effect->processAudioBuffer(bus);
			for (const auto& sample : buffer)
			{
				QVERIFY(std::isfinite(sample.left()) && std::isfinite(sample.right()));
			}
			last = buffer.back().left();
		}
	};

	// Output = input * gain / envelope, so for a settled constant input the
	// output is the table's last point, 1.0. Both levels are above the table range.
	// 2.0 never overflowed the int conversion; 1.0e8 does (x200 is 2.0e10).
	float overTable = 0.0f;
	settledOutput(2.0f, overTable);
	QVERIFY(std::abs(overTable - 1.0f) < 0.01f);
	float overflowing = 0.0f;
	settledOutput(1.0e8f, overflowing);
	QVERIFY(std::abs(overflowing - 1.0f) < 0.01f);
}

/*!
 * The constructor computes the RMS sizes and attack/release coefficients for the
 * current sample rate, so m_needsUpdate must start cleared. The allocation is
 * poisoned so that an unset member keeps a non-zero byte, which is what the
 * first processImpl() would read.
 */
void PluginPortsMigrationTest::dynamicsProcessorNeedsUpdateStartsCleared()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	QLibrary library{QString::fromUtf8(PART_C_MIGRATED_dynamicsprocessor)};
	library.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library.load(), qPrintable(library.errorString()));
	const auto entry = reinterpret_cast<MainFn>(library.resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	allocationSizeToPoison.store(sizeof(lmms::DynProcEffect), std::memory_order_relaxed);
	auto* rawEffect = static_cast<lmms::DynProcEffect*>(entry(nullptr, nullptr));
	std::unique_ptr<lmms::DynProcEffect> effect{rawEffect};
	QVERIFY(effect != nullptr);
	QCOMPARE(allocationSizeToPoison.load(std::memory_order_relaxed), std::size_t{0});

	QCOMPARE(lmms::DynProcEffectTestAccess::needsUpdateByte(*effect), static_cast<unsigned char>(0));
}

/*!
 * Negative control: the comparison above must be able to fail. Comparing two
 * *different* plugins' renders has to produce different checksums; otherwise
 * the harness would be comparing silence with silence and prove nothing.
 */
void PluginPortsMigrationTest::comparisonIsSensitive()
{
	// Consumes the module renders from migratedPluginsPreserveBehaviour(),
	// which a Windows test host cannot produce (see testHostCanLoadPluginModules()).
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	QVERIFY(m_migrated.size() >= 2);
	QVERIFY(m_reference.size() == m_migrated.size());

	const auto& a = m_migrated[0];
	const auto& b = m_reference[1];
	const float worst = partc::maxAbsDiff(a.samples, b.samples);

	qInfo().noquote()
		<< QString{"negative control: %1 (migrated) vs %2 (reference) max|delta|=%3"}
			   .arg(a.name, b.name)
			   .arg(worst, 0, 'g', 3);

	QVERIFY2(a.checksum != b.checksum, "distinct plugins rendered identically");
	QVERIFY2(worst > 1e-6f, "comparison is not sensitive to real differences");
}

/*!
 * Bounded fake SID clock for the short-segment regression: it emits one sample
 * after 22 cycles and models a one-cycle pending register write that a later
 * write would overwrite if the scheduler spent more cycles than it was given.
 */
struct SidClockProbe
{
	int cyclesToSample = 22;
	int clockedCycles = 0;
	int lastWriteAddress = -1;
	int overwrittenPendingWrites = 0;
	bool writePending = false;

	void write(unsigned char address, unsigned char)
	{
		if (writePending) { ++overwrittenPendingWrites; }
		lastWriteAddress = address;
		writePending = true;
	}

	int clock(int& cycles, short* buffer, int samples)
	{
		if (cycles <= 0 || samples <= 0) { return 0; }

		const int used = std::min(cycles, cyclesToSample);
		if (used > 0) { writePending = false; }
		cycles -= used;
		cyclesToSample -= used;
		clockedCycles += used;
		if (cyclesToSample > 0) { return 0; }

		buffer[0] = 0;
		cyclesToSample = 22;
		return 1;
	}
};

void PluginPortsMigrationTest::sidShortSegmentsKeepRegisterWritesOrdered()
{
	lmms::sidplayback::RegisterWriteProgress progress;
	SidClockProbe sid;
	std::array<unsigned char, lmms::sidplayback::NumSidRegisters> registers{};
	std::array<short, 1> output{};

	const int samples = lmms::sidplayback::fillBuffer(registers.data(), &sid,
		lmms::sidplayback::RegisterWriteOrder, 26, output.data(), 1, progress);

	QCOMPARE(samples, 1);
	QVERIFY(sid.clockedCycles <= 26);
	QCOMPARE(sid.overwrittenPendingWrites, 0);
	QVERIFY(!sid.writePending);
	QVERIFY(sid.lastWriteAddress != lmms::sidplayback::RegisterWriteOrder.back());
	QCOMPARE(progress.registerIndex, std::size_t{2});
	QVERIFY(progress.cyclesRemaining > 0);

	const int cyclesBeforeNextSegment = sid.clockedCycles;
	const int nextSamples = lmms::sidplayback::fillBuffer(registers.data(), &sid,
		lmms::sidplayback::RegisterWriteOrder, 26, output.data(), 1, progress);
	QCOMPARE(nextSamples, 1);
	QVERIFY(sid.clockedCycles - cyclesBeforeNextSegment <= 26);
	QCOMPARE(sid.overwrittenPendingWrites, 0);
	QVERIFY(progress.registerIndex > 2);
}

/*!
 * Cluster new-p17-172: the scheduler must advance through every SID register
 * with the real reSID chip, not only with the probe above. reSID::SID::clock()
 * takes its cycle count by reference and leaves the cycles it did not run in
 * that count, so `consumed = requested - delta` is the work the chip did. The
 * recorder forwards every call to a real chip and records the register writes.
 */
struct ReSidWriteRecorder
{
	reSID::SID sid;
	std::vector<unsigned char> writes;
	int clockedCycles = 0;

	void write(unsigned char address, unsigned char value)
	{
		writes.push_back(address);
		sid.write(address, value);
	}

	int clock(int& cycles, short* buffer, int samples)
	{
		const int before = cycles;
		const int produced = sid.clock(cycles, buffer, samples);
		clockedCycles += before - cycles;
		return produced;
	}
};

void PluginPortsMigrationTest::sidSchedulerAdvancesThroughEveryRegisterWithReSid()
{
	// C64 PAL clock and 44.1 kHz output, the same chip setup SidInstrument uses.
	ReSidWriteRecorder chip;
	chip.sid.set_sampling_parameters(985248.0, reSID::SAMPLE_FAST, 44100);
	chip.sid.set_chip_model(reSID::MOS8580);
	chip.sid.reset();

	std::array<unsigned char, lmms::sidplayback::NumSidRegisters> registers{};
	registers[0x18] = 0x0f;
	lmms::sidplayback::RegisterWriteProgress progress;
	std::array<short, 1> output{};
	constexpr int CycleBudget = 26;
	constexpr int MaxCalls = 1000;

	// Short segments with one sample each: a sweep spans many calls, and every
	// call must spend no more cycles than it was given.
	int calls = 0;
	while (chip.writes.size() < lmms::sidplayback::NumSidRegisters && calls < MaxCalls)
	{
		const int cyclesBefore = chip.clockedCycles;
		const int samples = lmms::sidplayback::fillBuffer(registers.data(), &chip,
			lmms::sidplayback::RegisterWriteOrder, CycleBudget, output.data(), 1, progress);
		QVERIFY(samples <= 1);
		QVERIFY(chip.clockedCycles - cyclesBefore <= CycleBudget);
		++calls;
	}

	QVERIFY2(chip.writes.size() == lmms::sidplayback::NumSidRegisters,
		"the scheduler stopped before writing every register");
	for (std::size_t i = 0; i < lmms::sidplayback::NumSidRegisters; ++i)
	{
		QCOMPARE(static_cast<int>(chip.writes[i]),
			static_cast<int>(lmms::sidplayback::RegisterWriteOrder[i]));
	}
	QVERIFY(chip.clockedCycles > 0);

	// No budget means no progress: nothing is written and the position holds.
	ReSidWriteRecorder idle;
	idle.sid.set_sampling_parameters(985248.0, reSID::SAMPLE_FAST, 44100);
	idle.sid.reset();
	lmms::sidplayback::RegisterWriteProgress idleProgress;
	const int idleSamples = lmms::sidplayback::fillBuffer(registers.data(), &idle,
		lmms::sidplayback::RegisterWriteOrder, 0, output.data(), 1, idleProgress);
	QCOMPARE(idleSamples, 0);
	QVERIFY(idle.writes.empty());
	QCOMPARE(idleProgress.registerIndex, std::size_t{0});
	QVERIFY(idleProgress.stage == lmms::sidplayback::RegisterWriteStage::BeforeRegister);
}

/*!
 * Cluster new-p9-521 (port): Watsyn must not allocate on the note path, and
 * two notes that sound at the same time must not share render buffers.
 *
 * The allocation count comes from the replacement operator new this file
 * already defines (it feeds partc::RealtimeAllocationWatch), so the test
 * binary keeps exactly ONE replacement allocation function: the shared
 * zene_allocation_probe cannot be linked here, it would define a second
 * operator new and the link would fail with a duplicate symbol.
 *
 * The reference pass renders every note on its own; the concurrent pass starts
 * the same notes together on worker threads. Each worker compares its samples
 * with its own reference and counts the allocations its own thread made.
 */
void PluginPortsMigrationTest::watsynOverlappingNotesAreIndependentAndAllocationFree()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	const auto& instruments = migratedInstruments();
	const auto module = std::find_if(instruments.begin(), instruments.end(),
		[](const auto& candidate) { return std::string{candidate.plugin} == "watsyn"; });
	QVERIFY(module != instruments.end());

	auto* lib = new QLibrary{QString::fromUtf8(module->path)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);

	const auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);
	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	auto* instrument = static_cast<lmms::Instrument*>(entry(track.get(), nullptr));
	QVERIFY(instrument != nullptr);

	lmms::NotePlayHandleManager::init();
	const auto frames = lmms::Engine::audioEngine()->framesPerPeriod();
	constexpr std::size_t concurrentNotes = 8;
	constexpr int periods = 16;
	const std::array<int, concurrentNotes> keys{36, 40, 43, 47, 50, 55, 59, 64};
	const auto acquireNote = [&](int key) {
		const lmms::Note note{lmms::TimePos{static_cast<lmms::tick_t>(frames * periods)},
			lmms::TimePos{0}, key};
		return lmms::NotePlayHandleManager::acquire(track.get(), 0, frames * periods, note, nullptr, -1,
			lmms::NotePlayHandle::Origin::MidiClip);
	};
	const auto releaseNote = [instrument](lmms::NotePlayHandle* handle) {
		if (handle->m_pluginData != nullptr)
		{
			instrument->deleteNotePluginData(handle);
			handle->m_pluginData = nullptr;
		}
		lmms::NotePlayHandleManager::release(handle);
	};
	const auto spanOf = [frames](std::vector<lmms::SampleFrame>& buffer, int period) {
		return std::span<lmms::SampleFrame>{buffer.data() + period * frames, static_cast<std::size_t>(frames)};
	};

	// Reference: every note rendered on its own, one after the other.
	std::array<std::vector<lmms::SampleFrame>, concurrentNotes> expected;
	for (std::size_t i = 0; i < concurrentNotes; ++i)
	{
		expected[i].resize(static_cast<std::size_t>(frames) * periods);
		auto* handle = acquireNote(keys[i]);
		for (int period = 0; period < periods; ++period)
		{
			instrument->playNote(handle, spanOf(expected[i], period));
		}
		releaseNote(handle);
	}

	// Concurrent: the same notes, started together on worker threads.
	std::array<lmms::NotePlayHandle*, concurrentNotes> handles{};
	std::array<std::vector<lmms::SampleFrame>, concurrentNotes> actual;
	std::array<std::size_t, concurrentNotes> allocations{};
	for (std::size_t i = 0; i < concurrentNotes; ++i)
	{
		actual[i].resize(static_cast<std::size_t>(frames) * periods);
		handles[i] = acquireNote(keys[i]);
	}

	lmms::testsupport::Barrier start{static_cast<std::ptrdiff_t>(concurrentNotes + 1)};
	std::array<std::thread, concurrentNotes> workers;
	for (std::size_t i = 0; i < concurrentNotes; ++i)
	{
		workers[i] = std::thread{[&, i] {
			start.arrive_and_wait();
			partc::RealtimeAllocationWatch::begin();
			for (int period = 0; period < periods; ++period)
			{
				instrument->playNote(handles[i], spanOf(actual[i], period));
			}
			const auto counts = partc::RealtimeAllocationWatch::end();
			allocations[i] = counts.allocations;
		}};
	}
	start.arrive_and_wait();
	for (auto& worker : workers)
	{
		worker.join();
	}

	float maxDelta = 0.0f;
	for (std::size_t i = 0; i < concurrentNotes; ++i)
	{
		for (std::size_t frame = 0; frame < actual[i].size(); ++frame)
		{
			maxDelta = std::max(maxDelta, std::abs(expected[i][frame].left() - actual[i][frame].left()));
			maxDelta = std::max(maxDelta, std::abs(expected[i][frame].right() - actual[i][frame].right()));
		}
		releaseNote(handles[i]);
	}
	delete instrument;

	const auto allocationFree = std::all_of(allocations.begin(), allocations.end(),
		[](std::size_t count) { return count == 0; });
	qInfo("Watsyn overlap max|delta|=%g worker note allocations=%zu,%zu,%zu,%zu,%zu,%zu,%zu,%zu",
		static_cast<double>(maxDelta), allocations[0], allocations[1], allocations[2], allocations[3],
		allocations[4], allocations[5], allocations[6], allocations[7]);
	QVERIFY2(maxDelta <= 1e-6f, "concurrent Watsyn notes contaminated each other's output");
	QVERIFY2(allocationFree, "Watsyn note start allocated on a rendering worker");
}

/*!
 * Cluster new-p9-521 (port, round 2): Watsyn must serve EVERY note the note
 * manager admits. The first fix kept the per-note state in a pool of 256
 * preallocated voices and silenced every note beyond the 256th, while the note
 * manager grows its cache as needed and has no such limit - a supported
 * workload lost a period or a whole short note.
 *
 * The test plays more notes than that pool had (320), all of them sounding at
 * the same time, and checks that every one of them renders its own audio and
 * that no rendering worker allocates.
 */
void PluginPortsMigrationTest::watsynServesEveryAdmittedNoteWithoutAllocating()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	const auto& instruments = migratedInstruments();
	const auto module = std::find_if(instruments.begin(), instruments.end(),
		[](const auto& candidate) { return std::string{candidate.plugin} == "watsyn"; });
	QVERIFY(module != instruments.end());

	auto* lib = new QLibrary{QString::fromUtf8(module->path)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);

	const auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);
	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	auto* instrument = static_cast<lmms::Instrument*>(entry(track.get(), nullptr));
	QVERIFY(instrument != nullptr);

	lmms::NotePlayHandleManager::init();
	const auto frames = lmms::Engine::audioEngine()->framesPerPeriod();
	// More notes than the voice pool the first fix used.
	constexpr std::size_t noteCount = 320;
	constexpr std::size_t workerCount = 8;
	const auto keyFor = [](std::size_t index) { return 24 + static_cast<int>(index % 80); };
	const auto acquireNote = [&](int key) {
		const lmms::Note note{lmms::TimePos{static_cast<lmms::tick_t>(frames * 4)},
			lmms::TimePos{0}, key};
		return lmms::NotePlayHandleManager::acquire(track.get(), 0, frames * 4, note, nullptr, -1,
			lmms::NotePlayHandle::Origin::MidiClip);
	};
	const auto releaseNote = [instrument](lmms::NotePlayHandle* handle) {
		if (handle->m_pluginData != nullptr)
		{
			instrument->deleteNotePluginData(handle);
			handle->m_pluginData = nullptr;
		}
		lmms::NotePlayHandleManager::release(handle);
	};

	// Reference: every note rendered on its own.
	std::vector<std::vector<lmms::SampleFrame>> expected(noteCount);
	for (std::size_t i = 0; i < noteCount; ++i)
	{
		expected[i].resize(static_cast<std::size_t>(frames));
		auto* handle = acquireNote(keyFor(i));
		instrument->playNote(handle, std::span<lmms::SampleFrame>{expected[i]});
		releaseNote(handle);
	}

	// All notes at once: every note is sounding while the others render.
	std::vector<lmms::NotePlayHandle*> handles(noteCount, nullptr);
	std::vector<std::vector<lmms::SampleFrame>> actual(noteCount);
	for (std::size_t i = 0; i < noteCount; ++i)
	{
		actual[i].resize(static_cast<std::size_t>(frames));
		handles[i] = acquireNote(keyFor(i));
	}

	std::vector<std::size_t> allocations(workerCount, 0);
	std::vector<std::thread> workers;
	for (std::size_t w = 0; w < workerCount; ++w)
	{
		workers.emplace_back([&, w] {
			partc::RealtimeAllocationWatch::begin();
			for (std::size_t i = w; i < noteCount; i += workerCount)
			{
				instrument->playNote(handles[i], std::span<lmms::SampleFrame>{actual[i]});
			}
			const auto counts = partc::RealtimeAllocationWatch::end();
			allocations[w] = counts.allocations;
		});
	}
	for (auto& worker : workers)
	{
		worker.join();
	}

	float maxDelta = 0.0f;
	int silentNotes = 0;
	for (std::size_t i = 0; i < noteCount; ++i)
	{
		float peak = 0.0f;
		for (std::size_t frame = 0; frame < actual[i].size(); ++frame)
		{
			maxDelta = std::max(maxDelta, std::abs(expected[i][frame].left() - actual[i][frame].left()));
			maxDelta = std::max(maxDelta, std::abs(expected[i][frame].right() - actual[i][frame].right()));
			peak = std::max(peak, std::abs(actual[i][frame].left()));
			peak = std::max(peak, std::abs(actual[i][frame].right()));
		}
		if (peak <= 0.0f) { ++silentNotes; }
		releaseNote(handles[i]);
	}
	delete instrument;

	const auto allocationFree = std::all_of(allocations.begin(), allocations.end(),
		[](std::size_t count) { return count == 0; });
	qInfo("Watsyn %zu simultaneous notes: max|delta|=%g silent notes=%d worker allocations=%zu,%zu,%zu,%zu,%zu,%zu,%zu,%zu",
		noteCount, static_cast<double>(maxDelta), silentNotes, allocations[0], allocations[1],
		allocations[2], allocations[3], allocations[4], allocations[5], allocations[6], allocations[7]);
	QVERIFY2(silentNotes == 0, "Watsyn silenced a note it could have played");
	QVERIFY2(maxDelta <= 1e-6f, "simultaneous Watsyn notes contaminated each other's output");
	QVERIFY2(allocationFree, "Watsyn note start allocated on a rendering worker");
}

/*!
 * Cluster new-p9-521 (port, round 2): a Watsyn note keeps the wavetable it
 * started with.
 *
 * The upstream code copied the wavetables into the note's own object ("copy
 * wavegraphs to the synth object to prevent race conditions"). The snapshot
 * the fix shares between the notes must keep that promise: a note that is
 * already sounding renders the wave it started with, while the next note
 * renders the wave that was just edited.
 */
void PluginPortsMigrationTest::watsynKeepsTheWaveANoteStartedWith()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	const auto& instruments = migratedInstruments();
	const auto module = std::find_if(instruments.begin(), instruments.end(),
		[](const auto& candidate) { return std::string{candidate.plugin} == "watsyn"; });
	QVERIFY(module != instruments.end());

	auto* lib = new QLibrary{QString::fromUtf8(module->path)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);

	const auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);
	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	auto* instrument = static_cast<lmms::Instrument*>(entry(track.get(), nullptr));
	QVERIFY(instrument != nullptr);

	lmms::NotePlayHandleManager::init();
	const auto frames = lmms::Engine::audioEngine()->framesPerPeriod();
	const auto acquireNote = [&](int key) {
		const lmms::Note note{lmms::TimePos{static_cast<lmms::tick_t>(frames * 4)},
			lmms::TimePos{0}, key};
		return lmms::NotePlayHandleManager::acquire(track.get(), 0, frames * 4, note, nullptr, -1,
			lmms::NotePlayHandle::Origin::MidiClip);
	};
	const auto releaseNote = [instrument](lmms::NotePlayHandle* handle) {
		if (handle->m_pluginData != nullptr)
		{
			instrument->deleteNotePluginData(handle);
			handle->m_pluginData = nullptr;
		}
		lmms::NotePlayHandleManager::release(handle);
	};
	const auto peakOf = [](const std::vector<lmms::SampleFrame>& buffer) {
		float peak = 0.0f;
		for (const auto& frame : buffer)
		{
			peak = std::max(peak, std::abs(frame.left()));
			peak = std::max(peak, std::abs(frame.right()));
		}
		return peak;
	};

	// The wave the instrument starts with, and the same wave with every
	// sample set to zero: an oscillator that reads it renders silence.
	QDomDocument doc;
	QDomElement root = doc.createElement("instrument");
	const QDomElement saved = instrument->saveState(doc, root);
	const auto silentWave = [](const QString& encoded) {
		int size = 0;
		char* data = nullptr;
		lmms::base64::decode(encoded, &data, &size);
		std::vector<float> zeros(static_cast<std::size_t>(size) / sizeof(float), 0.0f);
		QString out;
		lmms::base64::encode(reinterpret_cast<const char*>(zeros.data()), size, out);
		delete[] data;
		return out;
	};
	QDomElement silent = saved.cloneNode(true).toElement();
	for (const auto* name : {"a1_wave", "a2_wave", "b1_wave", "b2_wave"})
	{
		silent.setAttribute(name, silentWave(saved.attribute(name)));
	}

	// A note that is already sounding when the wave changes.
	auto* sounding = acquireNote(60);
	std::vector<lmms::SampleFrame> first(static_cast<std::size_t>(frames));
	instrument->playNote(sounding, std::span<lmms::SampleFrame>{first});

	instrument->restoreState(silent);

	std::vector<lmms::SampleFrame> second(static_cast<std::size_t>(frames));
	instrument->playNote(sounding, std::span<lmms::SampleFrame>{second});
	releaseNote(sounding);

	// A note that starts after the change renders the new wave.
	auto* fresh = acquireNote(60);
	std::vector<lmms::SampleFrame> third(static_cast<std::size_t>(frames));
	instrument->playNote(fresh, std::span<lmms::SampleFrame>{third});
	releaseNote(fresh);

	delete instrument;

	const float firstPeak = peakOf(first);
	const float secondPeak = peakOf(second);
	const float thirdPeak = peakOf(third);
	qInfo("Watsyn wave peaks: first period=%g second period=%g note after the edit=%g",
		static_cast<double>(firstPeak), static_cast<double>(secondPeak), static_cast<double>(thirdPeak));
	QVERIFY2(firstPeak > 0.0f, "the Watsyn note rendered no sound at all");
	QVERIFY2(secondPeak > 0.0f, "a sounding Watsyn note lost the wave it started with");
	QVERIFY2(thirdPeak <= 0.0f, "a new Watsyn note did not render the edited wave");
}

namespace
{

//! Reads one file of the Watsyn plugin's own source tree.
QString readWatsynSource( const QString& _name )
{
	QFile file{ QDir{ QStringLiteral( WATSYN_PLUGIN_SOURCE_DIR ) }.filePath( _name ) };
	if ( !file.open( QIODevice::ReadOnly | QIODevice::Text ) ) { return {}; }
	return QString::fromUtf8( file.readAll() );
}

//! The body of the function whose definition starts with _signature.
QString functionBodyStartingAt( const QString& _source, const QString& _signature )
{
	const auto start = _source.indexOf( _signature );
	if ( start < 0 ) { return {}; }
	const auto end = _source.indexOf( QStringLiteral( "\n}\n" ), start );
	if ( end < 0 ) { return {}; }
	return _source.mid( start, end - start );
}

}


/*!
 * Cluster new-p17-202 (and new-p9-524): Watsyn's oscillator parameters must
 * not travel from the editing thread to the audio thread through a plain
 * cache.
 *
 * The upstream code kept the gains and the frequencies in plain float arrays
 * that the editing thread wrote and the audio thread read, with nothing
 * between them: a data race, and the audio thread could read a value that was
 * being written. The parameters now travel through a published set that the
 * editing thread fills and the audio thread takes once per rendered period.
 *
 * The regression reads the plugin's own sources, so it says the same thing
 * on the unfixed code (where the plain caches are still there) and on the
 * fixed code. The hand-off's own behaviour - a reader that is taken while a
 * publication is in progress - is proved by
 * tests/src/plugins/WatsynParamHandoffTest.cpp.
 */
void PluginPortsMigrationTest::watsynPublishesItsOscillatorParametersThroughARealTimeSafeHandoff()
{
	const auto header = readWatsynSource( QStringLiteral( "Watsyn.h" ) );
	const auto source = readWatsynSource( QStringLiteral( "Watsyn.cpp" ) );
	QVERIFY2( !header.isEmpty() && !source.isEmpty(), "the Watsyn sources were not found" );

	// The plain caches the editing thread wrote and the audio thread read.
	const QStringList caches{ "m_lvol", "m_rvol", "m_lfreq", "m_rfreq" };
	for ( const auto& cache : caches )
	{
		QVERIFY2( !header.contains( cache ),
			qPrintable( QStringLiteral( "Watsyn.h still declares the plain parameter cache %1" ).arg( cache ) ) );
	}

	// The published set the instrument fills and the audio thread takes.
	QVERIFY2( header.contains( QStringLiteral( "WatsynParamHandoff" ) ),
		"Watsyn does not hand its oscillator parameters over through a real-time-safe set" );
	QVERIFY2( header.contains( QStringLiteral( "m_paramHandoff" ) ),
		"Watsyn does not keep a published set of oscillator parameters" );
	QVERIFY2( source.contains( QStringLiteral( "publishParams" ) ),
		"Watsyn never publishes its oscillator parameters" );

	const auto renderPath = functionBodyStartingAt( source, QStringLiteral( "void WatsynVoice::renderOutput(" ) );
	QVERIFY2( !renderPath.isEmpty(), "the render path of Watsyn was not found" );
	for ( const auto& cache : caches )
	{
		QVERIFY2( !renderPath.contains( cache ),
			qPrintable( QStringLiteral( "the Watsyn render path still reads the plain parameter cache %1" ).arg( cache ) ) );
	}
	QVERIFY2( renderPath.contains( QStringLiteral( "m_paramHandoff" ) ),
		"the Watsyn render path does not take the published set of oscillator parameters" );

	// A note takes the published set, never a reading of the models: a
	// reading of the models could combine values from different points of a
	// multi-parameter update. The parameters are computed once, by the
	// editing thread, and published.
	QVERIFY2( !renderPath.contains( QStringLiteral( "computeParams" ) ),
		"the Watsyn render path recomputes the oscillator parameters from the models" );
	const auto voiceConstruction = functionBodyStartingAt( source, QStringLiteral( "WatsynVoice::WatsynVoice(" ) );
	QVERIFY2( !voiceConstruction.isEmpty(), "the Watsyn voice was not found" );
	QVERIFY2( !voiceConstruction.contains( QStringLiteral( "computeParams" ) ),
		"a Watsyn note seeds its parameters from a reading of the models" );
	QCOMPARE( source.count( QStringLiteral( "computeParams" ) ), 2 );

	// The reclamation protocol's ordering. The published pointer's load and
	// the exchange that publishes it have to be in the same total order as
	// the claimer counter (seq_cst): a load that is only an acquire may read
	// a STALE pointer, and a stale pointer is a set the editing thread has
	// already retired and may be filling again.
	const auto handoff = readWatsynSource( QStringLiteral( "WatsynParamHandoff.h" ) );
	QVERIFY2( !handoff.isEmpty(), "the Watsyn parameter hand-off was not found" );
	const auto lineOf = [&handoff]( const QString& _needle ) {
		for ( const auto& line : handoff.split( '\n' ) )
		{
			const auto trimmed = line.trimmed();
			// The protocol is written out in the comment above the code, so
			// only the code itself is looked at here.
			if ( trimmed.startsWith( '*' ) || trimmed.startsWith( "//" ) ) { continue; }
			if ( line.contains( _needle ) ) { return line; }
		}
		return QString();
	};
	const auto loadLine = lineOf( QStringLiteral( "m_published.load( std::memory_order" ) );
	QVERIFY2( !loadLine.isEmpty(), "the hand-off does not read the published pointer" );
	QVERIFY2( loadLine.contains( QStringLiteral( "seq_cst" ) ),
		"the hand-off reads the published pointer with a weaker order than the claimer counter: "
		"a reader could observe a set the editing thread has already retired" );
	const auto exchangeLine = lineOf( QStringLiteral( "m_published.exchange( fresh" ) );
	QVERIFY2( !exchangeLine.isEmpty(), "the hand-off does not publish the pointer" );
	QVERIFY2( exchangeLine.contains( QStringLiteral( "seq_cst" ) ),
		"the hand-off publishes the pointer with a weaker order than the claimer counter" );

	// The claim window, in the code: a reader announces itself BEFORE it
	// observes the published pointer, and leaves the window only AFTER it has
	// pinned the set it observed. The editing thread's recycle() refuses to
	// recycle while the claimer count is non-zero, so a set a reader could
	// still copy cannot be put back into the free list. The interleaving
	// itself is exercised by
	// WatsynParamHandoffTest::anIndependentReaderPausedInTheClaimWindowKeepsItsSetAlive().
	const auto claimIn = handoff.indexOf( QStringLiteral( "m_claimers.fetch_add( 1," ) );
	const auto observe = handoff.indexOf( QStringLiteral( "Set* set = m_published.load(" ) );
	const auto pin = handoff.indexOf( QStringLiteral( "set->pins.fetch_add( 1," ) );
	const auto claimOut = handoff.indexOf( QStringLiteral( "m_claimers.fetch_sub( 1," ) );
	QVERIFY2( claimIn >= 0 && observe >= 0 && pin >= 0 && claimOut >= 0,
		"the hand-off's claim window is not the one this regression describes" );
	QVERIFY2( claimIn < observe,
		"a reader observes the published pointer before it announces its claim: the editing "
		"thread could recycle the observed set under it" );
	QVERIFY2( observe < pin && pin < claimOut,
		"a reader leaves the claim window before it has pinned the set it observed" );
	QVERIFY2( handoff.contains( QStringLiteral( "m_claimers.load( std::memory_order_seq_cst ) != 0" ) ),
		"the editing thread does not refuse to recycle while a reader is inside the claim window" );

	// The seam is test-only. It is the one thing added to the audio-thread
	// read for the regression, and the shipped plugin must not contain it:
	// the type, the setter, the branch and the members are all behind
	// LMMS_TESTING. The build proves the hook is inert in production (the
	// plugin module has no such symbol); this says it cannot creep back.
	bool sawTestGuard = false;
	bool everySeamLineGuarded = true;
	int testGuardDepth = 0;
	for ( const auto& line : handoff.split( '\n' ) )
	{
		const auto trimmed = line.trimmed();
		if ( trimmed.startsWith( QStringLiteral( "#ifdef LMMS_TESTING" ) ) ) { ++testGuardDepth; sawTestGuard = true; }
		else if ( trimmed.startsWith( QStringLiteral( "#endif" ) ) && testGuardDepth > 0 ) { --testGuardDepth; }
		if ( line.contains( QStringLiteral( "m_claimHook" ) ) && testGuardDepth == 0 ) { everySeamLineGuarded = false; }
	}
	QVERIFY2( sawTestGuard, "the hand-off does not compile its test seam out of the shipped plugin" );
	QVERIFY2( everySeamLineGuarded,
		"a claim-window seam member is outside #ifdef LMMS_TESTING, so the shipped plugin carries it" );
}


/*!
 * The oscillator parameters still reach a note that is already sounding: a
 * volume of zero silences it, and a volume that is set back makes it sound
 * again. The hand-off must not cost the instrument its parameters.
 */
void PluginPortsMigrationTest::watsynAppliesOscillatorParameterChangesToASoundingNote()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	const auto& instruments = migratedInstruments();
	const auto module = std::find_if(instruments.begin(), instruments.end(),
		[](const auto& candidate) { return std::string{candidate.plugin} == "watsyn"; });
	QVERIFY(module != instruments.end());

	auto* lib = new QLibrary{QString::fromUtf8(module->path)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);

	const auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);
	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	auto* instrument = static_cast<lmms::Instrument*>(entry(track.get(), nullptr));
	QVERIFY(instrument != nullptr);

	lmms::NotePlayHandleManager::init();
	const auto frames = lmms::Engine::audioEngine()->framesPerPeriod();
	const lmms::Note note{lmms::TimePos{static_cast<lmms::tick_t>(frames * 4)}, lmms::TimePos{0}, 60};
	auto* handle = lmms::NotePlayHandleManager::acquire(track.get(), 0, frames * 4, note, nullptr, -1,
		lmms::NotePlayHandle::Origin::MidiClip);
	QVERIFY(handle != nullptr);

	const auto peakOf = [](const std::vector<lmms::SampleFrame>& buffer) {
		float peak = 0.0f;
		for (const auto& frame : buffer)
		{
			peak = std::max(peak, std::abs(frame.left()));
			peak = std::max(peak, std::abs(frame.right()));
		}
		return peak;
	};

	QDomDocument doc;
	QDomElement root = doc.createElement("instrument");
	const QDomElement saved = instrument->saveState(doc, root);
	const auto withVolumes = [&](const char* volume) {
		QDomElement state = saved.cloneNode(true).toElement();
		for (const auto* name : {"a1_vol", "a2_vol", "b1_vol", "b2_vol"})
		{
			state.setAttribute(name, volume);
		}
		instrument->restoreState(state);
	};

	const auto render = [&](std::vector<lmms::SampleFrame>& buffer) {
		instrument->playNote(handle, std::span<lmms::SampleFrame>{buffer});
	};

	std::vector<lmms::SampleFrame> loud(static_cast<std::size_t>(frames));
	render(loud);
	QVERIFY2(peakOf(loud) > 0.0f, "the Watsyn note rendered no sound at all");

	withVolumes("0");
	std::vector<lmms::SampleFrame> silent(static_cast<std::size_t>(frames));
	render(silent);
	QCOMPARE(peakOf(silent), 0.0f);

	withVolumes("100");
	std::vector<lmms::SampleFrame> loudAgain(static_cast<std::size_t>(frames));
	render(loudAgain);
	QVERIFY2(peakOf(loudAgain) > 0.0f, "the Watsyn note did not come back after its volume was restored");

	if (handle->m_pluginData != nullptr)
	{
		instrument->deleteNotePluginData(handle);
		handle->m_pluginData = nullptr;
	}
	lmms::NotePlayHandleManager::release(handle);
	delete instrument;
}


void PluginPortsMigrationTest::monoDelayUpdatesItsDelayAcrossSampleRateChanges()
{
	lmms::MonoDelay delay{2, 48000};
	delay.setLength(24000.f);

	lmms::sample_t sample = 0.f;
	for (int frame = 0; frame < 17; ++frame)
	{
		delay.tick(&sample);
	}

	delay.setSampleRate(44100);
	QCOMPARE(delay.m_maxLength, 88200);
	QCOMPARE(delay.m_length, 22050.f);
	QCOMPARE(delay.m_writeIndex, 0);
}

void PluginPortsMigrationTest::zeroLengthDelayPassesInputThrough()
{
	lmms::MonoDelay delay{1, 4};
	delay.setLength(0.0f);

	// Run for one ring's worth of ticks, then check that zero delay returns the
	// current sample instead of data left in a previously used slot.
	lmms::sample_t sample = 0.0f;
	for (int frame = 0; frame < 4; ++frame)
	{
		sample = static_cast<lmms::sample_t>(frame + 1);
		delay.tick(&sample);
	}
	sample = 17.0f;
	delay.tick(&sample);
	QCOMPARE(sample, 17.0f);
}

void PluginPortsMigrationTest::subSampleDelayInterpolatesBetweenAdjacentSamples()
{
	// The read offset was truncated to int, so a positive delay shorter than one
	// sample became a zero offset and read the write slot before it is
	// overwritten: the sample from a full ring earlier. A sub-sample delay is now
	// interpolated between the two samples that bracket it - the incoming sample
	// (delay zero) and the newest stored sample (delay one).

	// One full ring of history: the write slot holds the sample from four ticks
	// ago (1.0) while the newest stored sample is 4.0, so a half-sample delay of
	// 20 is 0.5 * 4 + 0.5 * 20 and not the full-ring-old 1.0.
	{
		lmms::MonoDelay delay{1, 4};
		delay.setLength(1.0f);
		for (int frame = 1; frame <= 4; ++frame)
		{
			lmms::sample_t history = static_cast<lmms::sample_t>(frame);
			delay.tick(&history);
		}
		QCOMPARE(delay.m_writeIndex, 0);

		delay.setLength(0.5f);
		lmms::sample_t sample = 20.0f;
		delay.tick(&sample);
		QCOMPARE(sample, 12.0f);
	}

	// Empty ring: only the incoming sample exists, so half a sample is half of
	// it. The truncated read returned the untouched write slot, 0 here.
	{
		lmms::MonoDelay delay{1, 4};
		delay.setLength(0.5f);
		lmms::sample_t sample = 4.0f;
		delay.tick(&sample);
		QCOMPARE(sample, 2.0f);
	}

	// Five ticks wrap a four-frame ring twice; every output is the exact midpoint
	// between the previous input and the current one.
	{
		lmms::MonoDelay delay{1, 4};
		delay.setLength(0.5f);
		const float input[] = {4.0f, 6.0f, 8.0f, 10.0f, 12.0f};
		const float expected[] = {2.0f, 5.0f, 7.0f, 9.0f, 11.0f};
		constexpr std::size_t frameCount = 5;
		for (std::size_t frame = 0; frame < frameCount; ++frame)
		{
			lmms::sample_t sample = input[frame];
			delay.tick(&sample);
			QCOMPARE(sample, expected[frame]);
		}
	}

	// The smallest legal ring holds one frame: the newest stored sample is the
	// slot that is about to be written, which still holds the previous input.
	{
		lmms::MonoDelay delay{1, 1};
		QCOMPARE(delay.m_maxLength, 1);
		delay.setLength(0.25f);
		lmms::sample_t first = 8.0f;
		delay.tick(&first);
		QCOMPARE(first, 2.0f);
		lmms::sample_t second = 16.0f;
		delay.tick(&second);
		QCOMPARE(second, 10.0f);
	}

	// Longer delays keep the whole-sample read: 2.7 samples still reads the
	// sample two ticks back, exactly as 2.0 samples does.
	{
		lmms::MonoDelay delay{1, 8};
		delay.setLength(1.0f);
		for (int frame = 1; frame <= 4; ++frame)
		{
			lmms::sample_t history = static_cast<lmms::sample_t>(frame);
			delay.tick(&history);
		}
		delay.setLength(2.7f);
		lmms::sample_t sample = 100.0f;
		delay.tick(&sample);
		QCOMPARE(sample, 3.0f);
	}
}

void PluginPortsMigrationTest::zeroCapacityDelayPassesInputThrough()
{
	// A zero-second delay or a zero sample rate leaves no ring: m_maxLength is 0.
	// tick() must return the input untouched rather than take the write index
	// modulo that zero capacity.
	lmms::MonoDelay zeroTime{0, 48000};
	QCOMPARE(zeroTime.m_maxLength, 0);
	zeroTime.setLength(5.0f);
	QCOMPARE(zeroTime.m_length, 0.0f);

	lmms::MonoDelay zeroRate{1, 0};
	QCOMPARE(zeroRate.m_maxLength, 0);

	lmms::MonoDelay reconfigured{1, 4};
	reconfigured.setLength(2.0f);
	reconfigured.setSampleRate(0);
	QCOMPARE(reconfigured.m_maxLength, 0);

	for (lmms::MonoDelay* delay : {&zeroTime, &zeroRate, &reconfigured})
	{
		for (int frame = 1; frame <= 8; ++frame)
		{
			lmms::sample_t sample = static_cast<lmms::sample_t>(frame);
			delay->tick(&sample);
			QCOMPARE(sample, static_cast<lmms::sample_t>(frame));
		}
	}
}

void PluginPortsMigrationTest::monoDelayCannotBeCopied()
{
	// MonoDelay owns the sample_t ring it allocates in setSampleRate() and
	// releases in both its destructor and setSampleRate(). The implicit copy
	// operations would copy the pointer, so two objects would delete the same
	// array - a double free. Unique ownership must be enforced by the type.
	QVERIFY2(!std::is_copy_constructible_v<lmms::MonoDelay>,
		"MonoDelay must not shallow-copy its owned delay buffer");
	QVERIFY2(!std::is_copy_assignable_v<lmms::MonoDelay>,
		"MonoDelay must not copy-assign its owned delay buffer");

	// Moving is equally unsafe while the class keeps a raw owning pointer and
	// no move operations (the implicit move would also copy the pointer), so
	// the type must stay immovable as well as non-copyable.
	QVERIFY2(!std::is_move_constructible_v<lmms::MonoDelay>,
		"MonoDelay has no move constructor, so it must not be move-constructible");
	QVERIFY2(!std::is_move_assignable_v<lmms::MonoDelay>,
		"MonoDelay has no move assignment, so it must not be move-assignable");
}

/*!
 * Slice 5 (task #589) negative control: the four newly migrated instruments
 * must each render audible, pairwise-distinct output, so the sample-exact
 * comparison above is demonstrably comparing real DSP and not silence.
 */
void PluginPortsMigrationTest::slice5InstrumentsAreLiveAndDistinct()
{
	// Consumes the module renders from migratedPluginsPreserveBehaviour(),
	// which a Windows test host cannot produce (see testHostCanLoadPluginModules()).
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	static const std::array<const char*, 4> slice5{
		"tripleoscillator", "monstro", "organic", "audiofileprocessor"};

	for (const char* name : slice5)
	{
		const auto* migrated = findRender(m_migrated, name);
		QVERIFY2(migrated != nullptr, name);

		float peak = 0.0f;
		for (const float s : migrated->samples)
		{
			peak = std::max(peak, std::fabs(s));
		}
		qInfo().noquote() << QString{"slice 5 negative control: %1 peak=%2 (audible)"}
			.arg(name).arg(peak, 0, 'g', 4);
		QVERIFY2(peak > 1e-4f, qPrintable(QString{"%1 rendered silence"}.arg(name)));
	}

	// Pairwise distinctness: every pair of the four new instruments must
	// differ, so the comparator is live on the new modules too.
	for (std::size_t i = 0; i < slice5.size(); ++i)
	{
		for (std::size_t j = i + 1; j < slice5.size(); ++j)
		{
			const auto* a = findRender(m_migrated, slice5[i]);
			const auto* b = findRender(m_reference, slice5[j]);
			QVERIFY(a != nullptr && b != nullptr);
			const float worst = partc::maxAbsDiff(a->samples, b->samples);
			qInfo().noquote()
				<< QString{"slice 5 negative control: %1 (migrated) vs %2 (reference) max|delta|=%3"}
					   .arg(QString::fromUtf8(slice5[i]), QString::fromUtf8(slice5[j]))
					   .arg(worst, 0, 'g', 3);
			QVERIFY2(a->checksum != b->checksum,
				qPrintable(QString{"%1 and %2 rendered identically"}
					.arg(QString::fromUtf8(slice5[i]), QString::fromUtf8(slice5[j]))));
			QVERIFY2(worst > 1e-6f,
				qPrintable(QString{"%1 vs %2: comparison not sensitive"}
					.arg(QString::fromUtf8(slice5[i]), QString::fromUtf8(slice5[j]))));
		}
	}
}

void PluginPortsMigrationTest::organicDistortionLeavesPreOffsetFramesUnchanged()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	QLibrary library{PART_C_MIGRATED_organic};
	library.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library.load(), qPrintable(library.errorString()));
	auto entry = reinterpret_cast<MainFn>(library.resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	partc::prepareInstrumentEnvironment("organic");
	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	std::unique_ptr<lmms::Instrument> instrument{
		static_cast<lmms::Instrument*>(entry(track.get(), nullptr))};
	QVERIFY(instrument != nullptr);

	QDomDocument doc;
	QDomElement root = doc.createElement("instrument");
	QDomElement state = instrument->saveState(doc, root);
	state.setAttribute(QStringLiteral("foldback"), QStringLiteral("0.5"));
	instrument->restoreState(state);

	const lmms::f_cnt_t frames = lmms::Engine::audioEngine()->framesPerPeriod();
	const lmms::f_cnt_t offset = frames / 2;
	QVERIFY(offset > 0);
	constexpr float previousSample = 0.75f;
	std::vector<lmms::SampleFrame> output(static_cast<std::size_t>(frames),
		lmms::SampleFrame{previousSample, previousSample});
	const lmms::Note note{lmms::TimePos{static_cast<lmms::tick_t>(frames * 2)},
		lmms::TimePos{0}, lmms::DefaultKey};

	lmms::NotePlayHandleManager::init();
	auto* handle = lmms::NotePlayHandleManager::acquire(track.get(), offset, frames * 2, note);
	instrument->playNote(handle, std::span<lmms::SampleFrame>{output});
	instrument->deleteNotePluginData(handle);
	handle->m_pluginData = nullptr;
	lmms::NotePlayHandleManager::release(handle);
	lmms::NotePlayHandleManager::free();

	for (lmms::f_cnt_t frame = 0; frame < offset; ++frame)
	{
		QCOMPARE(output[static_cast<std::size_t>(frame)].left(), previousSample);
		QCOMPARE(output[static_cast<std::size_t>(frame)].right(), previousSample);
	}
}

/*!
 * Slice 6 (task #589) negative controls and state round trip.
 *
 * The sample-exact comparison in migratedPluginsPreserveBehaviour() proves
 * "identical to the base commit"; this slot proves the comparison is not
 * vacuous for the slice-6 modules: Lb302 and both LADSPA-hosted effects must
 * render audible output, the LADSPA effects must actually change the signal
 * (a bypassed effect would compare equal trivially), the two distinct LADSPA
 * plugins must not render identically, and every control-port value applied
 * through loadSettings() must survive the saveState() round trip.
 */
void PluginPortsMigrationTest::slice6PluginsAreLiveAndExact()
{
	// Consumes the module renders from migratedPluginsPreserveBehaviour(),
	// which a Windows test host cannot produce (see testHostCanLoadPluginModules()).
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	// Lb302: rendered through the same instrument entry point as every other
	// instrument, so a non-silent peak proves the note path ran.
	const auto* lb302 = findRender(m_migrated, "lb302");
	QVERIFY2(lb302 != nullptr, "lb302 render missing");
	float lb302Peak = 0.0f;
	for (const float s : lb302->samples)
	{
		lb302Peak = std::max(lb302Peak, std::fabs(s));
	}
	qInfo().noquote() << QString{"slice 6 negative control: lb302 peak=%1 (audible)"}
		.arg(lb302Peak, 0, 'g', 4);
	QVERIFY2(lb302Peak > 1e-4f, "lb302 rendered silence");

	// LADSPA-hosted effects: audible, wet and round-tripped.
	const auto dry = partc::dryInput(lmms::Engine::audioEngine()->framesPerPeriod());
	const auto& specs = partc::ladspaSpecs();
	QCOMPARE(m_ladspa.size(), specs.size());
	for (std::size_t i = 0; i < specs.size(); ++i)
	{
		const auto& spec = specs[i];
		const QString name = QString::fromUtf8(spec.name);
		const auto* render = findRender(m_migrated, spec.name);
		QVERIFY2(render != nullptr, spec.name);
		QCOMPARE(render->samples.size(), dry.size());

		float peak = 0.0f;
		for (const float s : render->samples)
		{
			peak = std::max(peak, std::fabs(s));
		}
		const float wet = partc::maxAbsDiff(render->samples, dry);
		qInfo().noquote() << QString{"slice 6 negative control: %1 peak=%2 max|wet-dry|=%3"}
			.arg(name).arg(peak, 0, 'g', 4).arg(wet, 0, 'g', 4);
		QVERIFY2(peak > 1e-4f, qPrintable(name + " rendered silence"));
		QVERIFY2(wet > 0.05f,
			qPrintable(name + " did not change the signal (bypassed?)"));

		// State round trip: each port value applied by loadSettings() must be
		// visible again in the serialised state.
		const auto& ladspa = m_ladspa[i];
		QCOMPARE(static_cast<int>(ladspa.savedPorts.size()),
			static_cast<int>(spec.ports.size()));
		for (int p = 0; p < static_cast<int>(spec.ports.size()); ++p)
		{
			const QStringList parts = ladspa.savedPorts[p].split(QLatin1Char('='));
			QCOMPARE(parts.size(), 2);
			const double saved = parts[1].toDouble();
			const double expected = QString::fromUtf8(spec.ports[p].value).toDouble();
			qInfo().noquote() << QString{"slice 6 state round trip: %1 %2 expected=%3"}
				.arg(name, ladspa.savedPorts[p]).arg(expected, 0, 'g', 9);
			QVERIFY2(std::fabs(saved - expected) < 1e-3,
				qPrintable(QString{"%1: %2 did not round-trip"}.arg(name, ladspa.savedPorts[p])));
		}
	}

	// Two distinct LADSPA plugins through the migrated module must differ, so
	// the comparator is live on the new modules too.
	const auto* amp = findRender(m_migrated, "ladspaeffect:amp");
	const auto* djEq = findRender(m_reference, "ladspaeffect:dj_eq");
	QVERIFY(amp != nullptr && djEq != nullptr);
	const float worst = partc::maxAbsDiff(amp->samples, djEq->samples);
	qInfo().noquote()
		<< QString{"slice 6 negative control: ladspaeffect:amp (migrated) vs ladspaeffect:dj_eq (reference) max|delta|=%1"}
			   .arg(worst, 0, 'g', 3);
	QVERIFY2(amp->checksum != djEq->checksum,
		"distinct LADSPA plugins rendered identically");
	QVERIFY2(worst > 1e-6f, "LADSPA comparison not sensitive");
}


void PluginPortsMigrationTest::partialInitializationCleansAcquiredResources()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	QLibrary ladspaLibrary{QString::fromUtf8(PART_C_FAILURE_LADSPA_MODULE)};
	QVERIFY2(ladspaLibrary.load(), qPrintable(ladspaLibrary.errorString()));
	auto reset = reinterpret_cast<void (*)()>(
		ladspaLibrary.resolve("partial_init_failure_reset"));
	auto instantiations = reinterpret_cast<unsigned long (*)()>(
		ladspaLibrary.resolve("partial_init_failure_instantiations"));
	auto cleanups = reinterpret_cast<unsigned long (*)()>(
		ladspaLibrary.resolve("partial_init_failure_cleanups"));
	QVERIFY(reset != nullptr);
	QVERIFY(instantiations != nullptr);
	QVERIFY(cleanups != nullptr);
	reset();

	QLibrary effectLibrary{QString::fromUtf8(PART_C_MIGRATED_ladspaeffect)};
	effectLibrary.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(effectLibrary.load(), qPrintable(effectLibrary.errorString()));
	auto entry = reinterpret_cast<MainFn>(effectLibrary.resolve("lmms_plugin_main"));
	auto* descriptor = reinterpret_cast<const lmms::Plugin::Descriptor*>(
		effectLibrary.resolve("ladspaeffect_plugin_descriptor"));
	QVERIFY(entry != nullptr);
	QVERIFY(descriptor != nullptr);

	lmms::Plugin::Descriptor::SubPluginFeatures::Key key{
		descriptor, QStringLiteral("ladspaeffect:partial_init_failure")};
	key.attributes[QStringLiteral("file")] =
		QFileInfo{QString::fromUtf8(PART_C_FAILURE_LADSPA_MODULE)}.fileName();
	key.attributes[QStringLiteral("plugin")] = QStringLiteral("partial_init_failure");
	std::unique_ptr<lmms::Effect> effect{
		static_cast<lmms::Effect*>(entry(nullptr, &key))};
	QVERIFY(effect != nullptr);
	QCOMPARE(instantiations(), 2UL);
	QVERIFY(!effect->isOkay());
	effect.reset();
	QCOMPARE(cleanups(), 1UL);
}

void PluginPortsMigrationTest::lb302ProducerDoesNotWaitForEarlierClaim()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	lmms::NotePlayHandleManager::init();
	auto* engine = lmms::Engine::audioEngine();
	QVERIFY(engine != nullptr);

	QLibrary library{QString::fromUtf8(PART_C_MIGRATED_lb302)};
	library.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library.load(), qPrintable(library.errorString()));
	const auto entry = reinterpret_cast<MainFn>(library.resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	partc::prepareInstrumentEnvironment("lb302");
	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	std::unique_ptr<lmms::Instrument> instrument{
		static_cast<lmms::Instrument*>(entry(track.get(), nullptr))};
	QVERIFY(instrument != nullptr);
	auto* synth = static_cast<lmms::Lb302Synth*>(instrument.get());

	const auto frames = engine->framesPerPeriod();
	const lmms::Note note{lmms::TimePos{static_cast<lmms::tick_t>(frames)}, lmms::TimePos{0}, lmms::DefaultKey};
	lmms::NotePlayHandle handle{track.get(), 0, frames, note, nullptr, -1,
		lmms::NotePlayHandle::Origin::MidiClip};

	// Model producer 0 paused immediately after claiming sequence 0.
	synth->m_notesWriteClaimed.store(1, std::memory_order_relaxed);
	std::atomic<bool> returned{false};
	std::thread producer{[&]
	{
		synth->playNoteImpl(&handle, std::span<lmms::SampleFrame>{});
		returned.store(true, std::memory_order_release);
	}};

	const auto claimDeadline = std::chrono::steady_clock::now() + std::chrono::seconds{1};
	while (synth->m_notesWriteClaimed.load(std::memory_order_acquire) < 2
		&& std::chrono::steady_clock::now() < claimDeadline)
	{
		std::this_thread::yield();
	}
	const bool claimed = synth->m_notesWriteClaimed.load(std::memory_order_acquire) == 2;
	const auto returnDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds{500};
	while (!returned.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < returnDeadline)
	{
		std::this_thread::yield();
	}
	const bool returnedBeforeGapRelease = returned.load(std::memory_order_acquire);
	if (!returnedBeforeGapRelease)
	{
		// Release the legacy contiguous-commit wait so the red test can join cleanly.
		const auto releaseLegacyGap = []<typename Synth>(Synth& state)
		{
			if constexpr (requires { state.m_notesWriteCommitted.store(std::size_t{}, std::memory_order_release); })
			{
				state.m_notesWriteCommitted.store(1, std::memory_order_release);
			}
		};
		releaseLegacyGap(*synth);
	}
	producer.join();

	QVERIFY2(claimed, "second producer did not claim the next note slot");
	QVERIFY2(returnedBeforeGapRelease,
		"note producer waited for an earlier claimed slot to commit");
}

void PluginPortsMigrationTest::lb302DecayTracksSampleRateChanges()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	lmms::NotePlayHandleManager::init();
	auto* engine = lmms::Engine::audioEngine();
	QVERIFY(engine != nullptr);
	QVERIFY(engine->audioDev() != nullptr);

	struct RestoreSampleRate
	{
		lmms::AudioEngine* engine;
		lmms::sample_rate_t sampleRate;
		~RestoreSampleRate()
		{
			engine->audioDev()->setSampleRateForTesting(sampleRate);
			emit engine->sampleRateChanged();
		}
	} restore{engine, engine->outputSampleRate()};

	engine->audioDev()->setSampleRateForTesting(48000);
	emit engine->sampleRateChanged();

	QLibrary library{QString::fromUtf8(PART_C_MIGRATED_lb302)};
	library.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library.load(), qPrintable(library.errorString()));
	const auto entry = reinterpret_cast<MainFn>(library.resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	partc::prepareInstrumentEnvironment("lb302");
	auto actualTrack = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	auto expectedTrack = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	std::unique_ptr<lmms::Instrument> actual{
		static_cast<lmms::Instrument*>(entry(actualTrack.get(), nullptr))};
	std::unique_ptr<lmms::Instrument> expected{
		static_cast<lmms::Instrument*>(entry(expectedTrack.get(), nullptr))};
	QVERIFY(actual != nullptr);
	QVERIFY(expected != nullptr);
	partc::applyInstrumentTestSettings(*actual, "lb302");
	partc::applyInstrumentTestSettings(*expected, "lb302");

	const auto frames = engine->framesPerPeriod();
	const lmms::Note actualNote{lmms::TimePos{static_cast<lmms::tick_t>(frames * partc::Buffers)},
		lmms::TimePos{0}, lmms::DefaultKey};
	const lmms::Note expectedNote{lmms::TimePos{static_cast<lmms::tick_t>(frames * partc::Buffers)},
		lmms::TimePos{0}, lmms::DefaultKey};
	lmms::NotePlayHandle actualHandle{actualTrack.get(), 0, frames * partc::Buffers,
		actualNote, nullptr, -1, lmms::NotePlayHandle::Origin::MidiClip};
	lmms::NotePlayHandle expectedHandle{expectedTrack.get(), 0, frames * partc::Buffers,
		expectedNote, nullptr, -1, lmms::NotePlayHandle::Origin::MidiClip};
	actual->handleMidiEvent(lmms::MidiEvent{lmms::MidiNoteOn, 0,
		static_cast<std::int16_t>(lmms::DefaultKey), 100}, lmms::TimePos{0}, 0);
	expected->handleMidiEvent(lmms::MidiEvent{lmms::MidiNoteOn, 0,
		static_cast<std::int16_t>(lmms::DefaultKey), 100}, lmms::TimePos{0}, 0);

	std::vector<lmms::SampleFrame> actualData(frames);
	std::vector<lmms::SampleFrame> expectedData(frames);
	std::vector<float> actualSamples;
	std::vector<float> expectedSamples;
	const auto sampleCount = static_cast<std::size_t>(partc::Buffers) * frames * 2;
	actualSamples.reserve(sampleCount);
	expectedSamples.reserve(sampleCount);
	auto renderBlock = [](lmms::Instrument& instrument, lmms::NotePlayHandle& handle,
		std::vector<lmms::SampleFrame>& data, std::vector<float>& output)
	{
		std::fill(data.begin(), data.end(), lmms::SampleFrame{0.0f, 0.0f});
		const std::span<lmms::SampleFrame> buffer{data};
		instrument.playNote(&handle, buffer);
		if (instrument.isSingleStreamed()) { instrument.play(buffer); }
		for (const auto& frame : data)
		{
			output.push_back(frame.left());
			output.push_back(frame.right());
		}
	};

	for (int block = 0; block < partc::Buffers; ++block)
	{
		renderBlock(*actual, actualHandle, actualData, actualSamples);
		renderBlock(*expected, expectedHandle, expectedData, expectedSamples);
		if (block == partc::Buffers / 2 - 1)
		{
			QVERIFY(actualHandle.m_pluginData != nullptr);
			QVERIFY(expectedHandle.m_pluginData != nullptr);
			engine->audioDev()->setSampleRateForTesting(24000);
			emit engine->sampleRateChanged();
			QVERIFY(QMetaObject::invokeMethod(expected.get(), "decayChanged", Qt::DirectConnection));
		}
	}
	actual->deleteNotePluginData(&actualHandle);
	expected->deleteNotePluginData(&expectedHandle);
	actualHandle.m_pluginData = nullptr;
	expectedHandle.m_pluginData = nullptr;
	const auto difference = partc::maxAbsDiff(actualSamples, expectedSamples);
	QVERIFY2(difference == 0.0f,
		qPrintable(QString{"LB302 did not apply the new sample-rate decay coefficient (max delta %1)"}
			.arg(difference, 0, 'g', 9)));
}

/*!
 * Cluster new-p9-254 and new-p14-134: the LB302 note path must stay
 * realtime-safe.
 *
 * `Lb302Synth::playNoteImpl` is the per-note callback of the instrument and
 * runs on the audio render thread. When its bounded enqueue retries run out
 * it used to call `qDebug()`: logging formats a message, which allocates and
 * takes a lock - both forbidden on that path. The failsafe now counts the
 * drop in a lock-free counter, and a control-thread timer reports it.
 *
 * The test drives the failsafe deterministically, without any timing: the
 * note ring buffer of the instrument is filled with more enqueues than any
 * capacity it can declare, so the enqueues past the capacity find the buffer
 * full, burn their retry budget and take the failsafe. The test then proves
 * that the note path neither logged nor allocated, that the drop was
 * recorded, and that the report happens on the control thread.
 */
void PluginPortsMigrationTest::lb302NoteEnqueueFailsafeStaysRealtimeSafe()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	lmms::NotePlayHandleManager::init();
	auto* engine = lmms::Engine::audioEngine();
	QVERIFY(engine != nullptr);

	QLibrary library{QString::fromUtf8(PART_C_MIGRATED_lb302)};
	library.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library.load(), qPrintable(library.errorString()));
	const auto entry = reinterpret_cast<MainFn>(library.resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	partc::prepareInstrumentEnvironment("lb302");
	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	std::unique_ptr<lmms::Instrument> instrument{
		static_cast<lmms::Instrument*>(entry(track.get(), nullptr))};
	QVERIFY(instrument != nullptr);

	const auto frames = engine->framesPerPeriod();
	const lmms::Note note{lmms::TimePos{static_cast<lmms::tick_t>(frames * partc::Buffers)},
		lmms::TimePos{0}, lmms::DefaultKey};
	lmms::NotePlayHandle handle{track.get(), 0, frames * partc::Buffers,
		note, nullptr, -1, lmms::NotePlayHandle::Origin::MidiClip};
	std::vector<lmms::SampleFrame> data(frames);
	const std::span<lmms::SampleFrame> buffer{data};

	// The ring buffer holds at most a couple of hundred notes, so this many
	// enqueues fill it and then keep taking the failsafe.
	constexpr int enqueueAttempts = 512;

	int logged = 0;
	QString firstMessage;
	partc::RealtimeAllocationCounts counts;
	{
		LogCapture capture;
		partc::RealtimeAllocationWatch::begin();
		for (int attempt = 0; attempt < enqueueAttempts; ++attempt)
		{
			instrument->playNote(&handle, buffer);
		}
		counts = partc::RealtimeAllocationWatch::end();
		logged = capture.count();
		firstMessage = capture.first();
	}

	QVERIFY2(logged == 0,
		qPrintable(QString{"the LB302 note path logged %1 message(s) from the audio-thread "
			"callback, first: %2"}.arg(logged).arg(firstMessage)));
	QVERIFY2(counts.allocations == 0 && counts.deallocations == 0,
		qPrintable(QString{"the LB302 note path allocated %1 time(s) and freed %2 time(s)"}
			.arg(static_cast<qulonglong>(counts.allocations))
			.arg(static_cast<qulonglong>(counts.deallocations))));

	// The failsafe recorded the drop in a lock-free counter ...
	quint64 dropped = 0;
	QVERIFY2(QMetaObject::invokeMethod(instrument.get(), "droppedNoteCount",
		Qt::DirectConnection, Q_RETURN_ARG(quint64, dropped)),
		"the LB302 instrument does not expose the dropped-note counter");
	QVERIFY2(dropped > 0, "the LB302 enqueue failsafe did not record a dropped note");

	// ... and the control thread reports it.
	int reported = 0;
	QString report;
	{
		LogCapture capture;
		QVERIFY2(QMetaObject::invokeMethod(instrument.get(), "reportDroppedNotes",
			Qt::DirectConnection),
			"the LB302 instrument does not expose the dropped-note report");
		reported = capture.count();
		report = capture.first();
	}
	QVERIFY2(reported == 1,
		qPrintable(QString{"the dropped-note report logged %1 message(s)"}.arg(reported)));
	QVERIFY2(report.contains(QString::number(dropped)),
		qPrintable(QString{"the dropped-note report does not name the count: %1"}.arg(report)));

	quint64 afterReport = 1;
	QVERIFY(QMetaObject::invokeMethod(instrument.get(), "droppedNoteCount",
		Qt::DirectConnection, Q_RETURN_ARG(quint64, afterReport)));
	QVERIFY2(afterReport == 0, "the dropped-note report did not drain the counter");

	instrument->deleteNotePluginData(&handle);
	handle.m_pluginData = nullptr;
}

/*!
 * Slice 7 (task #589) negative controls for the last in-tree legacy-API
 * plugins: every one of them must render audio, the two signal shapers must
 * actually change the signal (a bypassed effect would compare equal to its
 * reference trivially), and Oscilloscope - a documented pass-through - must
 * hand the input back bit-for-bit. Two distinct new plugins must not render
 * identically, so the comparator is live on the new modules as well.
 */
void PluginPortsMigrationTest::slice7PluginsAreLiveAndExact()
{
	// Consumes the module renders from migratedPluginsPreserveBehaviour(),
	// which a Windows test host cannot produce (see testHostCanLoadPluginModules()).
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	const auto dry = partc::dryInput(lmms::Engine::audioEngine()->framesPerPeriod());
	for (const char* name : {"frequencyshifter", "oscilloscope", "slewdistortion"})
	{
		const auto* render = findRender(m_migrated, name);
		QVERIFY2(render != nullptr, name);
		QCOMPARE(render->samples.size(), dry.size());

		float peak = 0.0f;
		for (const float s : render->samples)
		{
			peak = std::max(peak, std::fabs(s));
		}
		const float wet = partc::maxAbsDiff(render->samples, dry);
		qInfo().noquote() << QString{"slice 7 negative control: %1 peak=%2 max|wet-dry|=%3"}
			.arg(name).arg(peak, 0, 'g', 4).arg(wet, 0, 'g', 4);
		QVERIFY2(peak > 1e-4f, qPrintable(QString{"%1 rendered silence"}.arg(name)));
	}

	// The two shapers must not be bypassed.
	for (const char* name : {"frequencyshifter", "slewdistortion"})
	{
		const auto* render = findRender(m_migrated, name);
		QVERIFY2(render != nullptr, name);
		const float wet = partc::maxAbsDiff(render->samples, dry);
		QVERIFY2(wet > 0.05f,
			qPrintable(QString{"%1 did not change the signal (bypassed?)"}.arg(name)));
	}

	// Oscilloscope only copies the signal into its GUI ring buffer, so its
	// render must equal the dry input exactly.
	const auto* scope = findRender(m_migrated, "oscilloscope");
	QVERIFY2(scope != nullptr, "oscilloscope render missing");
	QCOMPARE(scope->checksum, partc::checksum(dry));

	// Two distinct new plugins must differ from each other.
	const auto* shifter = findRender(m_migrated, "frequencyshifter");
	const auto* slew = findRender(m_reference, "slewdistortion");
	QVERIFY(shifter != nullptr && slew != nullptr);
	const float worst = partc::maxAbsDiff(shifter->samples, slew->samples);
	qInfo().noquote()
		<< QString{"slice 7 negative control: frequencyshifter (migrated) vs slewdistortion (reference) max|delta|=%1"}
			   .arg(worst, 0, 'g', 3);
	QVERIFY2(shifter->checksum != slew->checksum, "distinct plugins rendered identically");
	QVERIFY2(worst > 1e-6f, "slice 7 comparison not sensitive");
}

/*!
 * Slice 8 (task #589) negative control: every newly proven slice-8 render
 * must be audible and pairwise distinct. Without this a host that failed to
 * load its asset (an unloaded soundfont, a missing rawwave directory, an LV2
 * plugin that never instantiated) would render silence on both sides and the
 * sample-exact comparison would pass trivially.
 */
void PluginPortsMigrationTest::slice8PluginsAreLiveAndExact()
{
	// Consumes the module renders from migratedPluginsPreserveBehaviour(),
	// which a Windows test host cannot produce (see testHostCanLoadPluginModules()).
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	std::vector<QString> names;
#ifdef PART_C_MIGRATED_sf2player
	names.push_back(QStringLiteral("sf2player"));
#endif
#ifdef PART_C_MIGRATED_malletsstk
	names.push_back(QStringLiteral("malletsstk"));
#endif
#ifdef PART_C_MIGRATED_gigplayer
	names.push_back(QStringLiteral("gigplayer"));
#endif
#ifdef PART_C_MIGRATED_lv2effect
	for (const auto& spec : partc::lv2Specs())
	{
		if (QString::fromUtf8(spec.plugin) == QLatin1String("lv2effect") && partc::lv2BundleProvides(spec.uri))
		{
			names.push_back(QString::fromUtf8(spec.name));
		}
	}
#endif
#ifdef PART_C_MIGRATED_lv2instrument
	for (const auto& spec : partc::lv2Specs())
	{
		if (QString::fromUtf8(spec.plugin) == QLatin1String("lv2instrument") && partc::lv2BundleProvides(spec.uri))
		{
			names.push_back(QString::fromUtf8(spec.name));
		}
	}
#endif
	// The slice-8 plugins need optional third-party deps (libgig, STK, lilv,
	// fluidsynth). A CI runner without them builds none of these, so an empty
	// list is a skip, not a failure (it failed the whole ctest suite on CI).
	if (names.empty())
	{
		QSKIP("no slice-8 plugin is built into this configuration");
	}

	for (const auto& name : names)
	{
		const auto* render = findRender(m_migrated, name.toUtf8().constData());
		QVERIFY2(render != nullptr, qPrintable(name));

		float peak = 0.0f;
		for (const float s : render->samples)
		{
			peak = std::max(peak, std::fabs(s));
		}
		qInfo().noquote() << QString{"slice 8 negative control: %1 peak=%2"}
			.arg(name).arg(peak, 0, 'g', 4);
		QVERIFY2(peak > 1e-4f, qPrintable(QString{"%1 rendered silence"}.arg(name)));
		if (name == QLatin1String("gigplayer"))
		{
			QVERIFY2(peak > 0.35f, "16-bit GIG sample peak was not normalized to full scale");
		}
	}

	for (std::size_t i = 0; i < names.size(); ++i)
	{
		for (std::size_t j = i + 1; j < names.size(); ++j)
		{
			const auto* a = findRender(m_migrated, names[i].toUtf8().constData());
			const auto* b = findRender(m_reference, names[j].toUtf8().constData());
			QVERIFY(a != nullptr && b != nullptr);

			const float worst = partc::maxAbsDiff(a->samples, b->samples);
			qInfo().noquote()
				<< QString{"slice 8 negative control: %1 (migrated) vs %2 (reference) max|delta|=%3"}
					   .arg(names[i], names[j])
					   .arg(worst, 0, 'g', 3);
			QVERIFY2(a->checksum != b->checksum,
				qPrintable(QString{"%1 and %2 rendered identically"}.arg(names[i], names[j])));
			QVERIFY2(worst > 1e-6f, "slice 8 comparison not sensitive");
		}
	}
}

void PluginPortsMigrationTest::multitapEchoRetunesAllTapsAfterSampleRateChange()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	QLibrary library{QString::fromUtf8(PART_C_MIGRATED_multitapecho)};
	library.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library.load(), qPrintable(library.errorString()));
	auto entry = reinterpret_cast<MainFn>(library.resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	auto* engine = lmms::Engine::audioEngine();
	const auto originalRate = engine->outputSampleRate();
	SampleRateRestore restore{engine, originalRate};
	auto outdated = createConfiguredMultitapEcho(entry);
	const auto changedRate = originalRate == 48000 ? 44100 : 48000;
	engine->audioDev()->setSampleRateForTesting(changedRate);
	emit engine->sampleRateChanged();
	auto current = createConfiguredMultitapEcho(entry);

	const auto frames = engine->framesPerPeriod();
	const auto outdatedSamples = partc::renderInFreshThread(*outdated, frames);
	const auto currentSamples = partc::renderInFreshThread(*current, frames);
	QVERIFY2(outdatedSamples == currentSamples,
		"tap filters differ after a sample-rate change with 32 steps");
}

void PluginPortsMigrationTest::multitapEchoGraphEditsAreDeferredToAudioThread()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	QLibrary library{QString::fromUtf8(PART_C_MIGRATED_multitapecho)};
	library.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library.load(), qPrintable(library.errorString()));
	const auto entry = reinterpret_cast<MainFn>(library.resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);
	auto effect = createConfiguredMultitapEcho(entry);
	constexpr int tap = 31;
	const float ampBeforeEdit = lmms::MultitapEchoEffectTestAccess::amp(*effect, tap);
	const float lpFreqBeforeEdit = lmms::MultitapEchoEffectTestAccess::lpFreq(*effect, tap);
	const float graphLpValue = std::log10(2000.0f / 20.0f);

	lmms::MultitapEchoEffectTestAccess::setAmpGraphSample(*effect, tap, -6.0f);
	lmms::MultitapEchoEffectTestAccess::setLpGraphSample(*effect, tap, graphLpValue);
	QCOMPARE(lmms::MultitapEchoEffectTestAccess::amp(*effect, tap), ampBeforeEdit);
	QCOMPARE(lmms::MultitapEchoEffectTestAccess::lpFreq(*effect, tap), lpFreqBeforeEdit);

	std::array<lmms::SampleFrame, 64> buffer{};
	lmms::SampleFrame* busPointers[] = {buffer.data()};
	lmms::AudioBus bus{busPointers, 1, static_cast<lmms::f_cnt_t>(buffer.size())};
	effect->processAudioBuffer(bus);
	QCOMPARE(lmms::MultitapEchoEffectTestAccess::amp(*effect, tap), lmms::dbfsToAmp(-6.0f));
	QVERIFY(std::abs(lmms::MultitapEchoEffectTestAccess::lpFreq(*effect, tap) - 2000.0f) < 0.01f);
}

void PluginPortsMigrationTest::multitapEchoStagesCascade()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	QLibrary* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_multitapecho)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);
	auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	for (const bool swapInputs : {false, true})
	{
		std::vector<std::vector<float>> renders;
		for (const int stages : {1, 4})
		{
			auto* fx = static_cast<lmms::Effect*>(entry(nullptr, nullptr));
			QVERIFY(fx != nullptr);
			QDomDocument doc;
			QDomElement root = doc.createElement("effect");
			root.setAttribute("on", 1);
			root.setAttribute("wet", QString::number(partc::WetLevel, 'g', 9));
			root.setAttribute("autoquit", 0);
			QDomElement controls = fx->controls()->saveState(doc, root);
			for (const auto& setting : partc::overridesFor("multitapecho"))
			{
				controls.setAttribute(QString::fromUtf8(setting.name), QString::fromUtf8(setting.value));
			}
			controls.setAttribute(QStringLiteral("stages"), stages);
			controls.setAttribute(QStringLiteral("swapinputs"), swapInputs ? 1 : 0);
			fx->loadSettings(root);
			renders.push_back(partc::renderInFreshThread(*fx,
				lmms::Engine::audioEngine()->framesPerPeriod()));
			delete fx;
		}

		const float worst = partc::maxAbsDiff(renders[0], renders[1]);
		QVERIFY2(worst > 1e-6f,
			qPrintable(QString{"four filter stages match one stage (swap inputs=%1, max|delta|=%2)"}
				.arg(swapInputs ? "true" : "false").arg(worst, 0, 'g', 3)));
	}
}

//! The oscillator period of a rendered pulse wave, by autocorrelation over
//! [minPeriod, maxPeriod]: the lag whose self-similarity is strongest.
int nesOscillatorPeriod(const std::vector<float>& samples, int minPeriod, int maxPeriod)
{
	float mean = 0.0f;
	for (const float sample : samples) { mean += sample; }
	mean /= static_cast<float>(samples.size());
	double bestCorrelation = -std::numeric_limits<double>::infinity();
	int bestPeriod = minPeriod;
	for (int lag = minPeriod; lag <= maxPeriod; ++lag)
	{
		double correlation = 0.0;
		for (std::size_t index = 0; index + static_cast<std::size_t>(lag) < samples.size(); ++index)
		{
			correlation += (samples[index] - mean) * (samples[index + static_cast<std::size_t>(lag)] - mean);
		}
		if (correlation > bestCorrelation)
		{
			bestCorrelation = correlation;
			bestPeriod = lag;
		}
	}
	return bestPeriod;
}


/*!
 * Cluster new-p18-65: the channel coarse detune must reach the renderer
 * through the model's audio-safe published value, not through a plain mirror
 * the control thread writes.
 *
 * The detune factors used to live in plain floats on NesInstrument, written by
 * updateFreq1()/updateFreq2()/updateFreq3() - public slots connected to the
 * knobs' dataChanged with Qt::DirectConnection - and read by
 * NesObject::updatePitch() on the audio thread. Turning a detune knob during
 * playback therefore wrote, on the GUI thread, the very floats the audio
 * thread was reading, with nothing in between: a data race on the render
 * path. This slot pins the cause in the plugin's own source: the mirror is
 * gone and the render path reads the three models.
 */
void PluginPortsMigrationTest::nesDetuneReadsTheModelOnTheRenderPath()
{
	const auto pluginPath = [](const QString& name)
	{
		return QDir{QStringLiteral(NES_PLUGIN_SOURCE_DIR)}.filePath(name);
	};
	QFile sourceFile{pluginPath(QStringLiteral("Nes.cpp"))};
	QVERIFY2(sourceFile.open(QIODevice::ReadOnly), qPrintable(sourceFile.fileName()));
	const QString source = QString::fromUtf8(sourceFile.readAll());
	QFile headerFile{pluginPath(QStringLiteral("Nes.h"))};
	QVERIFY2(headerFile.open(QIODevice::ReadOnly), qPrintable(headerFile.fileName()));
	const QString header = QString::fromUtf8(headerFile.readAll());

	// The cause: no plain float on the instrument may carry a detune factor
	// from the control thread to the audio thread.
	for (const auto* mirror : {"m_freq1", "m_freq2", "m_freq3"})
	{
		QVERIFY2(!header.contains(QString::fromLatin1(mirror)),
			qPrintable(QStringLiteral("Nes.h still declares the control-thread detune cache %1")
				.arg(QString::fromLatin1(mirror))));
	}
	const auto updatePitchBody = functionBodyStartingAt(source, QStringLiteral("void NesObject::updatePitch()"));
	QVERIFY2(!updatePitchBody.isEmpty(), "NesObject::updatePitch() was not found");
	QVERIFY2(!updatePitchBody.contains(QStringLiteral("m_parent->m_freq")),
		"the NES render path still reads the control-thread detune cache");
	for (const auto* model : {"m_ch1Crs.value()", "m_ch2Crs.value()", "m_ch3Crs.value()"})
	{
		QVERIFY2(updatePitchBody.contains(QString::fromLatin1(model)),
			qPrintable(QStringLiteral("the NES render path does not read %1 on the audio thread")
				.arg(QString::fromLatin1(model))));
	}
	QVERIFY2(!source.contains(QStringLiteral("SLOT( updateFreq")),
		"a NES detune slot still publishes the render path's values from the control thread");
}


/*!
 * Cluster new-p18-65, behaviour: a detune change must reach a sounding note
 * even when the write runs no control-side slot.
 *
 * The detune write below is made with the instrument's models holding their
 * change signal. AutomatableModel::setValueInternal() defers the signal the
 * same way for a write made on the render thread, so this is also the shape a
 * render-thread automation tick has. A renderer that reads the model (value()
 * is an atomic load of the published value) still follows the change; a
 * renderer that reads a slot-written mirror keeps the old detune for good.
 */
void PluginPortsMigrationTest::nesDetuneReachesRendererWithoutControlSignal()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	QLibrary library{QString::fromUtf8(PART_C_MIGRATED_nes)};
	library.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library.load(), qPrintable(library.errorString()));
	auto entry = reinterpret_cast<MainFn>(library.resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	auto instrument = std::unique_ptr<lmms::Instrument>{
		static_cast<lmms::Instrument*>(entry(track.get(), nullptr))};
	QVERIFY(instrument != nullptr);

	const auto setNesSettings = [](lmms::Instrument& inst, const QString& coarseDetune)
	{
		QDomDocument doc;
		QDomElement root = doc.createElement("instrument");
		QDomElement state = inst.saveState(doc, root);
		state.setAttribute("crs1", coarseDetune);
		state.setAttribute("on2", "0");
		state.setAttribute("on3", "0");
		state.setAttribute("envon1", "0");
		state.setAttribute("sweep1", "0");
		state.setAttribute("vibr", "0");
		inst.restoreState(state);
	};
	setNesSettings(*instrument, QStringLiteral("0"));

	const lmms::f_cnt_t frames = lmms::Engine::audioEngine()->framesPerPeriod();
	constexpr int BeforeDetuneChange = 8;
	constexpr int WarmupAfterDetune = 8;
	constexpr int MeasureAfterDetune = 8;
	constexpr int TotalPeriods = BeforeDetuneChange + WarmupAfterDetune + MeasureAfterDetune;
	const lmms::Note note{
		lmms::TimePos{static_cast<lmms::tick_t>(frames * TotalPeriods)},
		lmms::TimePos{0}, lmms::DefaultKey};
	lmms::NotePlayHandle noteHandle{
		track.get(), 0, frames * TotalPeriods, note, nullptr, -1,
		lmms::NotePlayHandle::Origin::MidiClip};
	std::vector<lmms::SampleFrame> buffer(static_cast<std::size_t>(frames));
	std::vector<float> beforeDetune;
	std::vector<float> afterDetune;
	beforeDetune.reserve(static_cast<std::size_t>(BeforeDetuneChange * frames));
	afterDetune.reserve(static_cast<std::size_t>(MeasureAfterDetune * frames));

	for (int period = 0; period < TotalPeriods; ++period)
	{
		if (period == BeforeDetuneChange)
		{
			// A detune write that runs no control-side slot.
			for (auto* child : instrument->children()) { child->blockSignals(true); }
			setNesSettings(*instrument, QStringLiteral("12"));
			for (auto* child : instrument->children()) { child->blockSignals(false); }
		}
		std::fill(buffer.begin(), buffer.end(), lmms::SampleFrame{0.0f, 0.0f});
		instrument->playNote(&noteHandle, std::span<lmms::SampleFrame>{buffer});
		if (period < BeforeDetuneChange || period >= BeforeDetuneChange + WarmupAfterDetune)
		{
			auto& samples = period < BeforeDetuneChange ? beforeDetune : afterDetune;
			for (lmms::f_cnt_t frame = 0; frame < frames; ++frame)
			{
				samples.push_back(buffer[static_cast<std::size_t>(frame)].left());
			}
		}
	}
	if (noteHandle.m_pluginData != nullptr)
	{
		instrument->deleteNotePluginData(&noteHandle);
		noteHandle.m_pluginData = nullptr;
	}
	const int initialPeriod = static_cast<int>(lmms::Engine::audioEngine()->outputSampleRate()
		/ noteHandle.frequency());
	const int beforePeriod = nesOscillatorPeriod(beforeDetune, initialPeriod - 2, initialPeriod + 2);
	const int afterPeriod = nesOscillatorPeriod(afterDetune, initialPeriod / 2 - 2, initialPeriod + 2);
	qInfo("NES detune without a control signal: before=%d after=%d", beforePeriod, afterPeriod);
	QVERIFY2(std::abs(afterPeriod * 2 - beforePeriod) <= 3,
		"a coarse-detune write that ran no control-side slot did not retune the held note: "
		"the render path reads a mirror the control thread writes instead of the model");

	setNesSettings(*instrument, QStringLiteral("0"));
	track->microtuner()->enabledModel()->setValue(true);
	track->microtuner()->keyRangeImportModel()->setValue(false);
	track->firstKeyModel()->setValue(lmms::DefaultKey + 1);
	lmms::NotePlayHandle unmappedNote{
		track.get(), 0, frames * TotalPeriods, note, nullptr, -1,
		lmms::NotePlayHandle::Origin::MidiClip};
	QCOMPARE(unmappedNote.frequency(), 0.0f);
	std::fill(buffer.begin(), buffer.end(), lmms::SampleFrame{1.0f, 1.0f});
	instrument->playNote(&unmappedNote, std::span<lmms::SampleFrame>{buffer});
	instrument->deleteNotePluginData(&unmappedNote);
	QVERIFY2(std::all_of(buffer.begin(), buffer.end(), [](const lmms::SampleFrame& frame)
	{
		return frame.left() == 0.0f && frame.right() == 0.0f;
	}), "an unmapped NES note must render silence");
}


void PluginPortsMigrationTest::nesCoarseDetuneRetunesHeldNote()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	QLibrary library{QString::fromUtf8(PART_C_MIGRATED_nes)};
	library.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library.load(), qPrintable(library.errorString()));
	auto entry = reinterpret_cast<MainFn>(library.resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	auto* instrument = static_cast<lmms::Instrument*>(entry(track.get(), nullptr));
	QVERIFY(instrument != nullptr);

	const auto setNesSettings = [](lmms::Instrument& inst, const QString& coarseDetune)
	{
		QDomDocument doc;
		QDomElement root = doc.createElement("instrument");
		QDomElement state = inst.saveState(doc, root);
		state.setAttribute("crs1", coarseDetune);
		state.setAttribute("on2", "0");
		state.setAttribute("on3", "0");
		state.setAttribute("envon1", "0");
		state.setAttribute("sweep1", "0");
		state.setAttribute("vibr", "0");
		inst.restoreState(state);
	};
	setNesSettings(*instrument, QStringLiteral("0"));

	const lmms::f_cnt_t frames = lmms::Engine::audioEngine()->framesPerPeriod();
	constexpr int BeforeDetuneChange = 8;
	constexpr int WarmupAfterDetune = 8;
	constexpr int MeasureAfterDetune = 8;
	constexpr int TotalPeriods = BeforeDetuneChange + WarmupAfterDetune + MeasureAfterDetune;
	const lmms::Note note{
		lmms::TimePos{static_cast<lmms::tick_t>(frames * TotalPeriods)},
		lmms::TimePos{0}, lmms::DefaultKey};
	lmms::NotePlayHandle noteHandle{
		track.get(), 0, frames * TotalPeriods, note, nullptr, -1,
		lmms::NotePlayHandle::Origin::MidiClip};
	std::vector<lmms::SampleFrame> buffer(static_cast<std::size_t>(frames));
	std::vector<float> beforeDetune;
	std::vector<float> afterDetune;
	beforeDetune.reserve(static_cast<std::size_t>(BeforeDetuneChange * frames));
	afterDetune.reserve(static_cast<std::size_t>(MeasureAfterDetune * frames));

	for (int period = 0; period < TotalPeriods; ++period)
	{
		if (period == BeforeDetuneChange)
		{
			setNesSettings(*instrument, QStringLiteral("12"));
		}
		std::fill(buffer.begin(), buffer.end(), lmms::SampleFrame{0.0f, 0.0f});
		instrument->playNote(&noteHandle, std::span<lmms::SampleFrame>{buffer});
		if (period < BeforeDetuneChange || period >= BeforeDetuneChange + WarmupAfterDetune)
		{
			for (lmms::f_cnt_t frame = 0; frame < frames; ++frame)
			{
				auto& samples = period < BeforeDetuneChange ? beforeDetune : afterDetune;
				samples.push_back(buffer[static_cast<std::size_t>(frame)].left());
			}
		}
	}
	if (noteHandle.m_pluginData != nullptr)
	{
		instrument->deleteNotePluginData(&noteHandle);
		noteHandle.m_pluginData = nullptr;
	}
	delete instrument;

	const int initialPeriod = static_cast<int>(lmms::Engine::audioEngine()->outputSampleRate()
		/ noteHandle.frequency());
	const int beforePeriod = nesOscillatorPeriod(beforeDetune, initialPeriod - 2, initialPeriod + 2);
	const int afterPeriod = nesOscillatorPeriod(afterDetune, initialPeriod / 2 - 2, initialPeriod + 2);
	qInfo("NES held-note oscillator periods: before=%d after=%d", beforePeriod, afterPeriod);
	QVERIFY2(std::abs(afterPeriod * 2 - beforePeriod) <= 3,
		"changing NES channel 1 coarse detune did not halve the held note's oscillator period");
}

void PluginPortsMigrationTest::opulenzUpdatePatchLocksEmulatorForWholeUpdate()
{
	const auto sourcePath = QDir{QCoreApplication::applicationDirPath()}
		.filePath(QStringLiteral("../../plugins/OpulenZ/OpulenZ.cpp"));
	QFile source{sourcePath};
	QVERIFY2(source.open(QIODevice::ReadOnly), qPrintable(sourcePath));
	const auto contents = source.readAll();
	const auto updateBody = functionBody(contents, "void OpulenzInstrument::updatePatch()");
	QVERIFY2(!updateBody.isEmpty(), "OpulenzInstrument::updatePatch() source was not found");

	const auto lockPosition = updateBody.indexOf("QMutexLocker locker(&emulatorMutex);");
	QVERIFY2(lockPosition >= 0, "updatePatch must hold emulatorMutex with one scoped lock");
	QVERIFY(updateBody.indexOf("theEmulator->write(0xBD,") > lockPosition);
	QVERIFY(updateBody.indexOf("setVoiceVelocity(") > lockPosition);
	QVERIFY(updateBody.indexOf("loadPatchLocked(inst.data())") > lockPosition);
	QVERIFY(!updateBody.contains("loadPatch(inst.data())"));

	const auto loaderBody = functionBody(contents,
		"void OpulenzInstrument::loadPatchLocked(const unsigned char inst[14])");
	QVERIFY2(!loaderBody.isEmpty(), "locked patch writer helper was not found");
	QVERIFY(!loaderBody.contains("emulatorMutex.lock()"));
	QVERIFY(!loaderBody.contains("QMutexLocker"));
}

void PluginPortsMigrationTest::opulenzReloadEmulatorReplacesEmulatorUnderMutex()
{
	const auto sourcePath = QDir{QCoreApplication::applicationDirPath()}
		.filePath(QStringLiteral("../../plugins/OpulenZ/OpulenZ.cpp"));
	QFile source{sourcePath};
	QVERIFY2(source.open(QIODevice::ReadOnly), qPrintable(sourcePath));
	const auto contents = source.readAll();
	const auto reloadBody = functionBody(contents, "void OpulenzInstrument::reloadEmulator()");
	QVERIFY2(!reloadBody.isEmpty(), "OpulenzInstrument::reloadEmulator() source was not found");

	// The audio callbacks read theEmulator, voiceNote and voiceLRU only under emulatorMutex, so the
	// old emulator must be deleted and the voice state reset inside the same critical section.
	const auto lock = reloadBody.indexOf("emulatorMutex.lock();");
	const auto deletion = reloadBody.indexOf("delete theEmulator;");
	const auto replacement = reloadBody.indexOf("theEmulator = new CTemuopl");
	const auto noteReset = reloadBody.indexOf("voiceNote[i] = OPL2_VOICE_FREE;");
	const auto lruReset = reloadBody.indexOf("voiceLRU[i] = i;");
	const auto patchUpdate = reloadBody.indexOf("updatePatch();");
	const auto unlock = reloadBody.indexOf("emulatorMutex.unlock();");
	QVERIFY2(lock >= 0 && lock < deletion && deletion < replacement && replacement < noteReset
		&& noteReset < lruReset && lruReset < patchUpdate && patchUpdate < unlock,
		"reload must delete, replace, reset voices and patch the emulator within one emulatorMutex section");

	// updatePatch() takes the same mutex again, so the mutex must be re-entrant for that nested call.
	QVERIFY2(contents.contains("QRecursiveMutex OpulenzInstrument::emulatorMutex;"),
		"emulatorMutex must be recursive because reloadEmulator calls updatePatch() while holding it");
}

void PluginPortsMigrationTest::opulenzRendersTheProvidedSpanSize()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	auto* library = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_opulenz)};
	library->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library->load(), qPrintable(library->errorString()));
	m_libraries.push_back(library);
	auto entry = reinterpret_cast<MainFn>(library->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	partc::prepareInstrumentEnvironment("opulenz");
	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	std::unique_ptr<lmms::Instrument> instrument{
		static_cast<lmms::Instrument*>(entry(track.get(), nullptr))};
	QVERIFY(instrument != nullptr);

	const auto periodFrames = static_cast<std::size_t>(lmms::Engine::audioEngine()->framesPerPeriod());
	QVERIFY(periodFrames > 1);
	constexpr float Sentinel = 123.0f;
	const auto shortSpanFrames = periodFrames / 2;
	std::vector<lmms::SampleFrame> shortBuffer(periodFrames, lmms::SampleFrame{Sentinel, Sentinel});
	instrument->play(std::span<lmms::SampleFrame>{shortBuffer.data(), shortSpanFrames});
	const bool shortSpanBoundaryPreserved = std::all_of(shortBuffer.begin() + shortSpanFrames,
		shortBuffer.end(), [](const lmms::SampleFrame& sample) {
			return sample.left() == Sentinel && sample.right() == Sentinel;
		});

	const auto longSpanFrames = periodFrames * 2;
	std::vector<lmms::SampleFrame> longBuffer(longSpanFrames, lmms::SampleFrame{Sentinel, Sentinel});
	instrument->play(std::span<lmms::SampleFrame>{longBuffer});
	const bool longSpanFullyWritten = std::all_of(longBuffer.begin(), longBuffer.end(),
		[](const lmms::SampleFrame& sample) {
			return sample.left() != Sentinel && sample.right() != Sentinel;
		});
	QVERIFY2(shortSpanBoundaryPreserved && longSpanFullyWritten,
		"OpulenZ wrote outside a short span or left the tail of a long span unwritten");
}

/*!
 * Regression for cluster new-p23-186: playImpl must leave its loop when a
 * non-empty output span produces a zero-sized chunk. Calling the broken path
 * would hang the test, so verify the guard sits between chunk calculation and
 * emulator update instead.
 */
void PluginPortsMigrationTest::opulenzZeroFrameCountStopsLoop()
{
	const auto sourcePath = QDir{QCoreApplication::applicationDirPath()}
		.filePath(QStringLiteral("../../plugins/OpulenZ/OpulenZ.cpp"));
	QFile source{sourcePath};
	QVERIFY2(source.open(QIODevice::ReadOnly), qPrintable(sourcePath));
	const auto playBody = functionBody(source.readAll(), "void OpulenzInstrument::playImpl(");
	QVERIFY2(!playBody.isEmpty(), "OpulenzInstrument::playImpl() source was not found");

	const auto chunkPosition = playBody.indexOf("const auto chunkSize =");
	const auto zeroGuardPosition = playBody.indexOf("if (chunkSize == 0)", chunkPosition);
	const auto breakPosition = playBody.indexOf("break;", zeroGuardPosition);
	const auto emulatorUpdatePosition = playBody.indexOf("theEmulator->update(", chunkPosition);
	QVERIFY2(chunkPosition >= 0 && zeroGuardPosition > chunkPosition
		&& breakPosition > zeroGuardPosition && emulatorUpdatePosition > breakPosition,
		"playImpl must break on a zero chunk before updating the emulator, so offset cannot stall");
}

/*!
 * Regression for cluster new-p16-157: Hz2fnum() converted the scaled
 * frequency to unsigned before checking it. A value that is negative, NaN or
 * at least 2^32 has no unsigned representation, so that conversion is
 * undefined behaviour. The pitch-bend sensitivity RPN can produce such a value
 * (its data entry is not limited to 7 bits, so the bend reaches 25500 cents),
 * and the conversion's result is not defined across compilers, so the test
 * checks the source: the float range guard must come before the only unsigned
 * conversion in Hz2fnum().
 */
void PluginPortsMigrationTest::opulenzHz2fnumChecksRangeBeforeUnsignedCast()
{
	const auto sourcePath = QDir{QCoreApplication::applicationDirPath()}
		.filePath(QStringLiteral("../../plugins/OpulenZ/OpulenZ.cpp"));
	QFile source{sourcePath};
	QVERIFY2(source.open(QIODevice::ReadOnly), qPrintable(sourcePath));
	const auto contents = source.readAll();
	const auto hz2fnumBody = functionBody(contents, "int OpulenzInstrument::Hz2fnum(float Hz)");
	QVERIFY2(!hz2fnumBody.isEmpty(), "OpulenzInstrument::Hz2fnum() source was not found");

	const auto castPosition = hz2fnumBody.indexOf("static_cast<unsigned>");
	QVERIFY2(castPosition >= 0, "Hz2fnum() must still convert the scaled value to an F-number");
	const auto beforeCast = hz2fnumBody.left(castPosition);
	QVERIFY2(beforeCast.contains(">= 0.0f") && beforeCast.contains("< 1023.0f"),
		"Hz2fnum() must check the scaled float is in [0, 1023) before converting it to unsigned");
}

/*!
 * Regression for cluster new-p9-326: OpulenZ never re-applied the
 * velocity-scaled operator levels to a voice that was already sounding, so a
 * held note kept the level it was given at note-on and the operator level
 * knobs had no effect on it until some later MIDI event touched the voice.
 *
 * The plugin's models are addressed through the attribute names its own
 * saveSettings()/loadSettings() pair uses - the same round trip the track
 * uses to persist an instrument - so the test drives the product's public
 * surface and needs no copy of the plugin's private class layout.
 */
void PluginPortsMigrationTest::opulenzReappliesVelocityScalingToHeldVoice()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	QLibrary library{QString::fromUtf8(PART_C_MIGRATED_opulenz)};
	library.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library.load(), qPrintable(library.errorString()));
	auto entry = reinterpret_cast<MainFn>(library.resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	// The module entry point hands out an instrument the track does NOT own:
	// Instrument's QObject parent is null, so InstrumentTrack's destructor
	// (which deletes only its own m_instrument) would leave this instance and
	// its sample-rate connection alive for the rest of the test process. The
	// test owns it instead. The unique_ptr is declared after the track and
	// while the module is still loaded, so the instrument is destroyed first -
	// before the track it points at and before the library it came from - on
	// every exit path, including the early returns of the assertions.
	auto instrument = std::unique_ptr<lmms::Instrument>{
		static_cast<lmms::Instrument*>(entry(track.get(), nullptr))};
	QVERIFY(instrument != nullptr);

	// The OPL2 operator level register is inverted: level 63 writes register
	// value 0 (loudest), level 0 writes register value 63 (silent).
	const auto setOperatorLevels = [](lmms::Instrument& inst, const QString& op1Level,
		const QString& op2Level)
	{
		QDomDocument doc;
		QDomElement root = doc.createElement("instrument");
		QDomElement state = inst.saveState(doc, root);
		state.setAttribute("op1_lvl", op1Level);
		state.setAttribute("op2_lvl", op2Level);
		inst.restoreState(state);
	};
	setOperatorLevels(*instrument, QStringLiteral("63"), QStringLiteral("63"));

	// Open a voice and never release it: the plugin re-scales only the
	// voices that are still sounding.
	instrument->handleMidiEvent(lmms::MidiEvent{lmms::MidiNoteOn, 0, 69, 127}, lmms::TimePos{0}, 0);

	const auto frames = lmms::Engine::audioEngine()->framesPerPeriod();
	std::vector<lmms::SampleFrame> buffer(static_cast<std::size_t>(frames));
	const auto renderEnergy = [&](int periods)
	{
		double energy = 0.0;
		for (int period = 0; period < periods; ++period)
		{
			std::fill(buffer.begin(), buffer.end(), lmms::SampleFrame{0.0f, 0.0f});
			instrument->play(std::span<lmms::SampleFrame>{buffer});
			for (const auto& sample : buffer)
			{
				energy += sample.left() * sample.left() + sample.right() * sample.right();
			}
		}
		return energy;
	};

	// Warm up first: the envelope has to reach its sustain level before the
	// energy of the held voice is measured.
	constexpr int WarmupPeriods = 8;
	constexpr int MeasuredPeriods = 8;
	renderEnergy(WarmupPeriods);
	const double before = renderEnergy(MeasuredPeriods);

	setOperatorLevels(*instrument, QStringLiteral("0"), QStringLiteral("0"));
	const double after = renderEnergy(MeasuredPeriods);

	qInfo("OpulenZ held voice energy: before=%g after=%g ratio=%g",
		before, after, before > 0.0 ? after / before : 0.0);
	QVERIFY2(before > 1.0e-6, "held OpulenZ note rendered silence before the level change");
	QVERIFY2(after < before * 0.01, "held OpulenZ voice did not apply the changed velocity scaling");
}

void PluginPortsMigrationTest::realtimeWatchCoversSingleStreamedPlay()
{
	// renderInstrumentBuffers() must charge the allocation that play() makes on a
	// single-streamed instrument to the period it happens in, not drop it.
	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	AllocatingSingleStreamInstrument inst{track.get()};

	const auto frames = static_cast<lmms::f_cnt_t>(lmms::Engine::audioEngine()->framesPerPeriod());
	partc::RealtimeAllocationCounts counts;
	partc::renderInstrumentBuffers(inst, frames, lmms::DefaultKey, &counts);

	QVERIFY2(counts.allocations == static_cast<std::size_t>(partc::Buffers),
		qPrintable(QString{"play() allocations counted: %1, expected one per period (%2)"}
			.arg(static_cast<qulonglong>(counts.allocations))
			.arg(partc::Buffers)));
}

void PluginPortsMigrationTest::gigPatchDialogPreviewsSelectedProgram()
{
#ifndef PART_C_MIGRATED_gigplayer
	QSKIP("GigPlayer is unavailable in this build");
#else
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	auto* library = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_gigplayer)};
	library->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library->load(), qPrintable(library->errorString()));
	m_libraries.push_back(library);
	auto entry = reinterpret_cast<MainFn>(library->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	partc::prepareInstrumentEnvironment("gigplayer");
	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	auto* instrument = static_cast<lmms::Instrument*>(entry(track.get(), nullptr));
	QVERIFY(instrument != nullptr);
	partc::applyInstrumentTestSettings(*instrument, "gigplayer");
	auto* bankModel = instrument->childModel("bank");
	auto* patchModel = instrument->childModel("patch");
	QVERIFY(bankModel != nullptr);
	QVERIFY(patchModel != nullptr);
	const int originalBank = bankModel->value<int>();
	const int originalPatch = patchModel->value<int>();
	const int previewPatch = originalPatch == 127 ? 126 : originalPatch + 1;

	QWidget viewWindow;
	QWidget viewContainer{&viewWindow};
	std::unique_ptr<lmms::gui::PluginView> view{instrument->createView(&viewContainer)};
	QVERIFY(view != nullptr);
	QAbstractButton* patchButton = nullptr;
	for (auto* button : view->findChildren<QAbstractButton*>())
	{
		if (button->toolTip().contains("Choose patch", Qt::CaseInsensitive))
		{
			patchButton = button;
			break;
		}
	}
	QVERIFY(patchButton != nullptr);
	QVERIFY(patchButton->isEnabled());

	bool dialogHandled = false;
	bool previewApplied = false;
	QTimer::singleShot(0, view.get(), [&] {
		auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
		if (dialog == nullptr)
		{
			return;
		}
		auto* programList = dialog->findChild<QTreeWidget*>("m_progListView");
		if (programList != nullptr)
		{
			auto* item = new QTreeWidgetItem{programList};
			item->setText(0, QString::number(previewPatch));
			item->setText(1, QStringLiteral("Preview probe"));
			programList->setCurrentItem(item);
			previewApplied = patchModel->value<int>() == previewPatch;
		}
		dialogHandled = true;
		dialog->reject();
	});
	viewWindow.show();
	viewContainer.show();
	view->show();
	QTest::mouseClick(patchButton, Qt::LeftButton);
	QVERIFY(dialogHandled);
	QVERIFY2(previewApplied, "selecting a GIG program did not preview it through the instrument models");
	QCOMPARE(bankModel->value<int>(), originalBank);
	QCOMPARE(patchModel->value<int>(), originalPatch);

	view.reset();
	delete instrument;
#endif
}

void PluginPortsMigrationTest::rmsHelperCopiesHaveIndependentBuffers()
{
	lmms::RmsHelper source{2};
	source.update(1.0f);

	lmms::RmsHelper constructed{source};
	lmms::RmsHelper assigned{1};
	assigned = source;

	source.update(0.0f);
	source.update(0.0f);

	constructed.update(0.0f);
	const float constructedRms = constructed.update(0.0f);
	assigned.update(0.0f);
	const float assignedRms = assigned.update(0.0f);

	QVERIFY(qFuzzyIsNull(constructedRms));
	QVERIFY(qFuzzyIsNull(assignedRms));
}

void PluginPortsMigrationTest::sf2FailureTestChecksPluginModuleHostBeforeLoading()
{
	QFile source{QDir{QStringLiteral(QT_TESTCASE_SOURCEDIR)}
		.filePath(QStringLiteral("src/plugins/PluginPortsMigrationTest.cpp"))};
	QVERIFY2(source.open(QIODevice::ReadOnly), qPrintable(source.fileName()));
	const auto sf2FailureTest = functionBody(source.readAll(),
		"void PluginPortsMigrationTest::sf2FailedLoadPreservesCurrentFontAndSource()");
	QVERIFY2(!sf2FailureTest.isEmpty(), "SF2 failed-load test source was not found");

	const auto hostGuard = sf2FailureTest.indexOf("if (!testHostCanLoadPluginModules())");
	const auto skip = sf2FailureTest.indexOf("QSKIP(PluginModuleHostSkipMessage);");
	const auto moduleLoad = sf2FailureTest.indexOf("partc::loadPluginModule(");
	QVERIFY2(hostGuard >= 0 && hostGuard < skip && skip < moduleLoad,
		"the SF2 failed-load test must skip unsupported hosts before loading its module");
}

void PluginPortsMigrationTest::sf2FailedLoadPreservesCurrentFontAndSource()
{
#ifndef PART_C_MIGRATED_sf2player
	QSKIP("Sf2Player is not built in this configuration");
#else
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	const auto [entry, descriptor] = partc::loadPluginModule(PART_C_MIGRATED_sf2player,
		QStringLiteral("sf2player"));
	QVERIFY(entry != nullptr && descriptor != nullptr);

	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	auto* instrument = static_cast<lmms::Instrument*>(entry(track.get(), nullptr));
	QVERIFY(instrument != nullptr);

	const QString validPath = QString::fromUtf8(PART_C_SF2_FILE);
	QVERIFY(QMetaObject::invokeMethod(instrument, "openFile", Qt::DirectConnection,
		Q_ARG(QString, validPath), Q_ARG(bool, false)));
	QDomDocument validDocument;
	QDomElement validRoot = validDocument.createElement("instrument");
	const QString validSource = instrument->saveState(validDocument, validRoot).attribute("src");
	QVERIFY(!validSource.isEmpty());
	QWidget viewRoot;
	QWidget viewParent(&viewRoot);
	auto view = std::unique_ptr<lmms::gui::PluginView>(instrument->createView(&viewParent));
	QVERIFY(view != nullptr);
	lmms::gui::PixmapButton* patchButton = nullptr;
	for (auto* button : view->findChildren<lmms::gui::PixmapButton*>())
	{
		if (button->toolTip() == QStringLiteral("Choose patch"))
		{
			patchButton = button;
			break;
		}
	}
	QVERIFY(patchButton != nullptr);
	QVERIFY(patchButton->isEnabled());

	const QString invalidPath = QStringLiteral("/missing/soundfonts/corrupt.sf2");
	QVERIFY(QMetaObject::invokeMethod(instrument, "openFile", Qt::DirectConnection,
		Q_ARG(QString, invalidPath), Q_ARG(bool, false)));
	QVERIFY(patchButton->isEnabled());

	QDomDocument failedDocument;
	QDomElement failedRoot = failedDocument.createElement("instrument");
	const QString failedSource = instrument->saveState(failedDocument, failedRoot).attribute("src");
	lmms::NotePlayHandleManager::init();
	const auto samples = partc::renderInstrumentBuffers(*instrument,
		lmms::Engine::audioEngine()->framesPerPeriod(), lmms::DefaultKey);
	const std::vector<float> silence(samples.size(), 0.0f);
	const float peak = partc::maxAbsDiff(samples, silence);
	view.reset();
	delete instrument;

	const bool sourcePreserved = failedSource == validSource;
	QVERIFY2(sourcePreserved && peak > 1e-4f,
		qPrintable(QString("source preserved: %1; retained-font peak: %2")
			.arg(sourcePreserved ? "yes" : "no").arg(peak, 0, 'g', 4)));
#endif
}

void PluginPortsMigrationTest::frequencyShifterSampleRateDropKeepsDelayIndicesInRange()
{
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	auto library = std::make_unique<QLibrary>(QString::fromUtf8(PART_C_MIGRATED_frequencyshifter));
	library->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library->load(), qPrintable(library->errorString()));
	m_libraries.push_back(library.release());
	auto entry = reinterpret_cast<MainFn>(m_libraries.back()->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);
	auto shifter = std::unique_ptr<lmms::Effect>{static_cast<lmms::Effect*>(entry(nullptr, nullptr))};
	QVERIFY(shifter != nullptr);

	auto* engine = lmms::Engine::audioEngine();
	auto* device = engine->audioDev();
	QVERIFY(device != nullptr);
	const auto originalRate = engine->outputSampleRate();
	struct RestoreRate
	{
		lmms::AudioEngine* engine;
		lmms::AudioDevice* device;
		lmms::sample_rate_t sampleRate;
		~RestoreRate()
		{
			device->setSampleRateForTesting(sampleRate);
			engine->sampleRateChanged();
		}
	} restore{engine, device, originalRate};

	constexpr lmms::sample_rate_t HighRate = 192000;
	constexpr lmms::sample_rate_t LowRate = 44100;
	lmms::FrequencyShifterEffectTestAccess::setMaximumDelay(*shifter);
	device->setSampleRateForTesting(HighRate);
	engine->sampleRateChanged();
	const int highBufferSize = lmms::FrequencyShifterEffectTestAccess::ringBufferSize(*shifter);
	const int lowBufferSize = lmms::FrequencyShifterEffectTestAccess::ringBufferSizeForRate(*shifter, LowRate);
	QVERIFY(highBufferSize > lowBufferSize + 1);

	const auto frames = static_cast<lmms::f_cnt_t>(lowBufferSize + 1);
	std::vector<lmms::SampleFrame> input(static_cast<std::size_t>(frames), lmms::SampleFrame{0.25f, -0.25f});
	lmms::SampleFrame* inputChannels[1] = {input.data()};
	lmms::AudioBus inputBus{inputChannels, 1, frames};
	shifter->processAudioBuffer(inputBus);
	QCOMPARE(lmms::FrequencyShifterEffectTestAccess::writeIndex(*shifter), static_cast<int>(frames));

	device->setSampleRateForTesting(LowRate);
	engine->sampleRateChanged();
	const int newBufferSize = lmms::FrequencyShifterEffectTestAccess::ringBufferSize(*shifter);
	QCOMPARE(newBufferSize, lowBufferSize);
	const int writeIndex = lmms::FrequencyShifterEffectTestAccess::writeIndex(*shifter);
	QVERIFY2(writeIndex >= 0 && writeIndex < newBufferSize,
		"write index must be inside the resized delay ring");
	const float trueDelay = lmms::FrequencyShifterEffectTestAccess::trueDelay(*shifter);
	QVERIFY2(trueDelay >= 1.f && trueDelay < newBufferSize,
		"delay length in samples must be inside the resized delay ring");

	lmms::SampleFrame next{};
	lmms::SampleFrame* nextChannels[1] = {&next};
	lmms::AudioBus nextBus{nextChannels, 1, 1};
	shifter->processAudioBuffer(nextBus);
}

void PluginPortsMigrationTest::frequencyShifterSampleRateChangeClearsToneState()
{
	auto library = std::make_unique<QLibrary>(QString::fromUtf8(PART_C_MIGRATED_frequencyshifter));
	library->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library->load(), qPrintable(library->errorString()));
	m_libraries.push_back(library.release());
	auto entry = reinterpret_cast<MainFn>(m_libraries.back()->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);
	auto shifter = std::unique_ptr<lmms::Effect>{static_cast<lmms::Effect*>(entry(nullptr, nullptr))};
	QVERIFY(shifter != nullptr);

	auto* engine = lmms::Engine::audioEngine();
	auto* device = engine->audioDev();
	QVERIFY(device != nullptr);
	const auto originalRate = engine->outputSampleRate();
	struct RestoreRate
	{
		lmms::AudioEngine* engine;
		lmms::AudioDevice* device;
		lmms::sample_rate_t sampleRate;
		~RestoreRate()
		{
			device->setSampleRateForTesting(sampleRate);
			engine->sampleRateChanged();
		}
	} restore{engine, device, originalRate};

	constexpr lmms::f_cnt_t frames = 256;
	std::vector<lmms::SampleFrame> input(static_cast<std::size_t>(frames), lmms::SampleFrame{0.25f, -0.25f});
	lmms::SampleFrame* inputChannels[1] = {input.data()};
	lmms::AudioBus inputBus{inputChannels, 1, frames};
	shifter->processAudioBuffer(inputBus);

	const auto toneBefore = lmms::FrequencyShifterEffectTestAccess::toneState(*shifter);
	QVERIFY2(toneBefore[0] != 0.f || toneBefore[1] != 0.f,
		"precondition: processing must leave non-zero tone filter state");

	device->setSampleRateForTesting(originalRate == 96000 ? 48000 : 96000);
	engine->sampleRateChanged();

	const auto dampAfter = lmms::FrequencyShifterEffectTestAccess::dampState(*shifter);
	const auto toneAfter = lmms::FrequencyShifterEffectTestAccess::toneState(*shifter);
	QCOMPARE(dampAfter[0], 0.f);
	QCOMPARE(dampAfter[1], 0.f);
	QVERIFY2(toneAfter[0] == 0.f && toneAfter[1] == 0.f,
		"tone filter state must be cleared with the damp state and delay ring on a sample-rate change");
}

void PluginPortsMigrationTest::frequencyShifterResetControlsSurviveSaveAndLoad()
{
	auto library = std::make_unique<QLibrary>(QString::fromUtf8(PART_C_MIGRATED_frequencyshifter));
	library->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library->load(), qPrintable(library->errorString()));
	m_libraries.push_back(library.release());
	auto* entry = reinterpret_cast<MainFn>(m_libraries.back()->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	lmms::jo_id_t savedResetShifterId = 0;
	lmms::jo_id_t savedResetLfoId = 0;
	QDomDocument doc;
	QDomElement controlsElement;
	{
		auto shifter = std::unique_ptr<lmms::Effect>{
			static_cast<lmms::Effect*>(entry(nullptr, nullptr))};
		QVERIFY(shifter != nullptr);
		auto* controls = shifter->controls();
		QVERIFY(controls != nullptr);
		auto* resetShifter = &static_cast<lmms::FrequencyShifterControls*>(controls)->m_resetShifter;
		auto* resetLfo = &static_cast<lmms::FrequencyShifterControls*>(controls)->m_resetLfo;

		lmms::AutomationClip::globalAutomationClip(resetShifter)->putValue(lmms::TimePos(0), 1.0f, false);
		lmms::AutomationClip::globalAutomationClip(resetLfo)->putValue(lmms::TimePos(0), 1.0f, false);
		QVERIFY(resetShifter->isAutomated() && resetLfo->isAutomated());
		resetShifter->setValue(1.f, false, false);
		resetLfo->setValue(1.f, false, false);
		savedResetShifterId = resetShifter->id();
		savedResetLfoId = resetLfo->id();

		QDomElement effectElement = doc.createElement(QStringLiteral("effect"));
		doc.appendChild(effectElement);
		controlsElement = controls->saveState(doc, effectElement);
		QVERIFY(!controlsElement.isNull());
	}
	{
		auto fresh = std::unique_ptr<lmms::Effect>{
			static_cast<lmms::Effect*>(entry(nullptr, nullptr))};
		QVERIFY(fresh != nullptr);
		fresh->controls()->restoreState(controlsElement);
		auto* controls = static_cast<lmms::FrequencyShifterControls*>(fresh->controls());
		QCOMPARE(controls->m_resetShifter.id(), lmms::ProjectJournal::idToSave(savedResetShifterId));
		QCOMPARE(controls->m_resetLfo.id(), lmms::ProjectJournal::idToSave(savedResetLfoId));
		QCOMPARE(controls->m_resetShifter.value(), true);
		QCOMPARE(controls->m_resetLfo.value(), true);
	}
	{
		QDomDocument oldDoc;
		QDomElement oldRoot = oldDoc.createElement(QStringLiteral("FrequencyShifterControls"));
		oldDoc.appendChild(oldRoot);
		auto fresh = std::unique_ptr<lmms::Effect>{
			static_cast<lmms::Effect*>(entry(nullptr, nullptr))};
		QVERIFY(fresh != nullptr);
		static_cast<lmms::FrequencyShifterControls*>(fresh->controls())->m_resetShifter.setValue(1.f, false, false);
		static_cast<lmms::FrequencyShifterControls*>(fresh->controls())->m_resetLfo.setValue(1.f, false, false);
		fresh->controls()->restoreState(oldRoot);
		auto* controls = static_cast<lmms::FrequencyShifterControls*>(fresh->controls());
		QCOMPARE(controls->m_resetShifter.value(), false);
		QCOMPARE(controls->m_resetLfo.value(), false);
	}
}

void PluginPortsMigrationTest::waterfallHistoryIsCopiedUnderProcessorLocks()
{
	const QDir sourceDir = QFileInfo(QStringLiteral(__FILE__)).absoluteDir();
	QFile viewFile(sourceDir.filePath(QStringLiteral("../../../plugins/SpectrumAnalyzer/SaWaterfallView.cpp")));
	QVERIFY2(viewFile.open(QIODevice::ReadOnly), qPrintable(viewFile.fileName()));
	const QByteArray viewSource = viewFile.readAll();
	const auto snapshotUse = viewSource.indexOf("m_processor->historySnapshot()");
	const auto scaledUse = viewSource.indexOf("history.scaled(", snapshotUse);
	QVERIFY2(snapshotUse >= 0 && scaledUse > snapshotUse,
		"waterfall painting must scale the owned history snapshot");
	QVERIFY(!viewSource.contains("QImage(m_processor->getHistory()"));

	QFile processorFile(sourceDir.filePath(QStringLiteral("../../../plugins/SpectrumAnalyzer/SaProcessor.cpp")));
	QVERIFY2(processorFile.open(QIODevice::ReadOnly), qPrintable(processorFile.fileName()));
	const QByteArray processorSource = processorFile.readAll();
	const auto snapshotStart = processorSource.indexOf("QImage SaProcessor::historySnapshot()");
	QVERIFY(snapshotStart >= 0);
	const auto snapshotEnd = processorSource.indexOf("\n}\n", snapshotStart);
	QVERIFY(snapshotEnd > snapshotStart);
	const QByteArray snapshot = processorSource.mid(snapshotStart, snapshotEnd - snapshotStart);
	const auto reallocationLock = snapshot.indexOf("QMutexLocker reloc_lock(&m_reallocationAccess)");
	const auto dataLock = snapshot.indexOf("QMutexLocker data_lock(&m_dataAccess)");
	const auto deepCopy = snapshot.indexOf(".copy()");
	QVERIFY2(reallocationLock >= 0 && dataLock > reallocationLock && deepCopy > dataLock,
		"history must be copied while holding reallocation and data locks");
	QVERIFY(processorSource.contains("m_flipRequest.exchange(false, std::memory_order_relaxed)"));
}

void PluginPortsMigrationTest::gigKeyboardDimensionUsesPressedKey()
{
#ifndef PART_C_MIGRATED_gigplayer
	QSKIP("GigPlayer is unavailable in this configuration");
#else
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	const auto module = std::find_if(migratedInstruments().begin(), migratedInstruments().end(),
		[](const MigratedInstrument& instrument) { return std::string{instrument.plugin} == "gigplayer"; });
	QVERIFY(module != migratedInstruments().end());

	const QString gigFile = QFileInfo{QString::fromUtf8(PART_C_GIG_FILE)}.dir()
		.filePath(QStringLiteral("keyboard-dimension.gig"));
	QVERIFY2(QFileInfo::exists(gigFile), qPrintable(gigFile));

	QLibrary library{QString::fromUtf8(module->path)};
	library.setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(library.load(), qPrintable(library.errorString()));
	auto entry = reinterpret_cast<MainFn>(library.resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	float lowKeyPeak = 0.0f;
	float highKeyPeak = 0.0f;
	for (const int key : {48, 80})
	{
		auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
		std::unique_ptr<lmms::Instrument> inst{
			static_cast<lmms::Instrument*>(entry(track.get(), nullptr))};
		QVERIFY(inst != nullptr);

		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("instrument"));
		QDomElement settings = inst->saveState(doc, root);
		settings.setAttribute(QStringLiteral("src"), gigFile);
		settings.setAttribute(QStringLiteral("patch"), 0);
		settings.setAttribute(QStringLiteral("bank"), 0);
		inst->restoreState(settings);

		const auto samples = partc::renderInstrumentInFreshThread(*inst,
			lmms::Engine::audioEngine()->framesPerPeriod(), key);
		float peak = 0.0f;
		for (const float sample : samples)
		{
			peak = std::max(peak, std::fabs(sample));
		}
		if (key == 48)
		{
			lowKeyPeak = peak;
		}
		else
		{
			highKeyPeak = peak;
		}
	}

	QVERIFY2(lowKeyPeak > 1e-4f, "keyboard-dimension fixture zone zero did not render");
	QVERIFY2(highKeyPeak < 1e-6f,
		"high note used zone zero instead of its keyboard dimension zone");
#endif
}


//! A random dimension has to select from its zones, not from its bit width.
//!
//! libgig's dimension definition carries both: `bits` is the width that
//! encodes the zones (3 bits encode 8 zones) and `zones` is the zone count
//! itself (dimension_def_t in gig.h). The random-dimension fixture declares
//! 3 bits / 8 zones, with zones 0-2 silent and zones 3-7 at a constant
//! level. The player's LCG starts from a fixed seed, so the zones it picks
//! for successive notes are deterministic: with the zone count it reaches
//! zones 3-7 within a few notes, with the bit width it can only ever pick
//! 0-2 and every note is silent. Playing 32 notes therefore separates the
//! two: any audible energy proves a zone at or above the bit width was
//! selected, and total silence proves only zones 0-2 were reachable.
void PluginPortsMigrationTest::gigplayerRandomDimensionUsesZoneCount()
{
#if defined(PART_C_MIGRATED_gigplayer) && !defined(Q_OS_WIN)
	auto* lib = new QLibrary{QString::fromUtf8(PART_C_MIGRATED_gigplayer)};
	lib->setLoadHints(QLibrary::PreventUnloadHint);
	QVERIFY2(lib->load(), qPrintable(lib->errorString()));
	m_libraries.push_back(lib);
	auto entry = reinterpret_cast<MainFn>(lib->resolve("lmms_plugin_main"));
	QVERIFY(entry != nullptr);

	const QString gigFile = QDir{QString{QT_TESTCASE_SOURCEDIR}}
		.filePath(QStringLiteral("data/gigproof/random-dimension.gig"));
	QVERIFY2(QFileInfo::exists(gigFile), qPrintable(gigFile));

	partc::prepareInstrumentEnvironment("gigplayer");
	auto* track = new lmms::InstrumentTrack(lmms::Engine::getSong());
	auto* instrument = static_cast<lmms::Instrument*>(entry(track, nullptr));
	QVERIFY(instrument != nullptr);

	QDomDocument doc;
	QDomElement root = doc.createElement(QStringLiteral("instrument"));
	QDomElement saved = instrument->saveState(doc, root);
	saved.setAttribute(QStringLiteral("src"), gigFile);
	saved.setAttribute(QStringLiteral("patch"), QStringLiteral("0"));
	saved.setAttribute(QStringLiteral("bank"), QStringLiteral("0"));
	instrument->restoreState(saved);

	constexpr int Notes = 32;
	constexpr int Periods = 4;
	const auto frames = lmms::Engine::audioEngine()->framesPerPeriod();
	lmms::InstrumentTrack* instrumentTrack = instrument->instrumentTrack();
	const lmms::Note note{lmms::TimePos{static_cast<lmms::tick_t>(frames * Periods)},
		lmms::TimePos{0}, lmms::DefaultKey};

	std::vector<lmms::NotePlayHandle*> handles;
	for (int i = 0; i < Notes; ++i)
	{
		handles.push_back(lmms::NotePlayHandleManager::acquire(
			instrumentTrack, 0, frames * Periods, note));
	}

	std::vector<lmms::SampleFrame> data(static_cast<std::size_t>(frames));
	double energy = 0.0;
	for (int period = 0; period < Periods; ++period)
	{
		std::fill(data.begin(), data.end(), lmms::SampleFrame{0.0f, 0.0f});
		const std::span<lmms::SampleFrame> span{data};
		if (period == 0)
		{
			for (auto* handle : handles) { instrument->playNote(handle, span); }
		}
		instrument->play(span);
		for (const auto& frame : data)
		{
			energy += std::fabs(frame.left()) + std::fabs(frame.right());
		}
	}

	for (auto* handle : handles) { lmms::NotePlayHandleManager::release(handle); }
	delete instrument;
	delete track;

	QVERIFY2(energy > 1e-4,
		qPrintable(QString{"no note reached a random zone at or above the bit width: "
			"32 notes rendered %1 in total, so the random fraction was multiplied "
			"by the 3-bit width instead of the 8-zone count and only the silent "
			"zones 0-2 were ever selected"}
			.arg(energy, 0, 'g', 8)));
#endif
}


void PluginPortsMigrationTest::gigPlayerKeepsReleaseTriggerAcrossRegions()
{
#if defined(PART_C_MIGRATED_gigplayer) && defined(PART_C_GIG_FILE)
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	lmms::NotePlayHandleManager::init();
	const auto [entry, descriptor] = partc::loadPluginModule(
		PART_C_MIGRATED_gigplayer, QStringLiteral("gigplayer"));
	QVERIFY2(entry != nullptr && descriptor != nullptr, "GigPlayer module did not load");

	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	auto* instrument = dynamic_cast<lmms::Instrument*>(entry(track.get(), nullptr));
	QVERIFY(instrument != nullptr);
	std::unique_ptr<lmms::Instrument> instrumentOwner{instrument};
	partc::applyInstrumentTestSettings(*instrument, "gigplayer");

	const auto frames = lmms::Engine::audioEngine()->framesPerPeriod();
	const lmms::Note note{lmms::TimePos{static_cast<lmms::tick_t>(frames * 2)},
		lmms::TimePos{0}, lmms::DefaultKey};
	lmms::NotePlayHandle handle{track.get(), 0, frames * 2, note, nullptr, -1,
		lmms::NotePlayHandle::Origin::MidiClip};
	std::vector<lmms::SampleFrame> output(static_cast<std::size_t>(frames));
	const std::span<lmms::SampleFrame> buffer{output};

	instrument->playNote(&handle, buffer);
	instrument->play(buffer);
	instrument->deleteNotePluginData(&handle);
	handle.m_pluginData = nullptr;
	instrument->play(buffer);

	double releaseMean = 0.0;
	for (const auto& frame : output)
	{
		releaseMean += (frame.left() + frame.right()) * 0.5;
	}
	releaseMean /= static_cast<double>(frames);
	QVERIFY2(releaseMean > 0.05,
		"GigPlayer did not render the release-trigger probe after note-off");
#else
	QSKIP("GigPlayer or its .gig fixture is unavailable in this build");
#endif
}

void PluginPortsMigrationTest::gigOneFrameReleaseSampleIsAudible()
{
#if defined(PART_C_MIGRATED_gigplayer) && defined(PART_C_GIG_FILE)
	if (!testHostCanLoadPluginModules())
	{
		QSKIP(PluginModuleHostSkipMessage);
	}

	lmms::NotePlayHandleManager::init();
	const auto [entry, descriptor] = partc::loadPluginModule(
		PART_C_MIGRATED_gigplayer, QStringLiteral("gigplayer"));
	QVERIFY2(entry != nullptr && descriptor != nullptr, "GigPlayer module did not load");

	const QString fixture = QFileInfo{QString::fromUtf8(PART_C_GIG_FILE)}.dir()
		.filePath(QStringLiteral("one-frame-release.gig"));
	QVERIFY2(QFileInfo::exists(fixture), qPrintable(fixture));
	auto track = std::make_unique<lmms::InstrumentTrack>(lmms::Engine::getSong());
	std::unique_ptr<lmms::Instrument> instrument{
		static_cast<lmms::Instrument*>(entry(track.get(), nullptr))};
	QVERIFY(instrument != nullptr);

	QDomDocument doc;
	QDomElement root = doc.createElement(QStringLiteral("instrument"));
	QDomElement settings = instrument->saveState(doc, root);
	settings.setAttribute(QStringLiteral("src"), fixture);
	settings.setAttribute(QStringLiteral("patch"), 0);
	settings.setAttribute(QStringLiteral("bank"), 0);
	instrument->restoreState(settings);

	// The sustained sample is silent, so only the one-frame release sample can
	// make this post-note-off render audible.
	const auto frames = lmms::Engine::audioEngine()->framesPerPeriod();
	const lmms::Note note{lmms::TimePos{static_cast<lmms::tick_t>(frames * 2)},
		lmms::TimePos{0}, lmms::DefaultKey};
	lmms::NotePlayHandle handle{track.get(), 0, frames * 2, note, nullptr, -1,
		lmms::NotePlayHandle::Origin::MidiClip};
	std::vector<lmms::SampleFrame> output(static_cast<std::size_t>(frames));
	const std::span<lmms::SampleFrame> buffer{output};

	instrument->playNote(&handle, buffer);
	instrument->play(buffer);
	instrument->deleteNotePluginData(&handle);
	handle.m_pluginData = nullptr;
	instrument->play(buffer);

	float peak = 0.0f;
	for (const auto& frame : output)
	{
		peak = std::max({peak, std::fabs(frame.left()), std::fabs(frame.right())});
	}
	QVERIFY2(peak > 0.1f,
		qPrintable(QString{"one-frame release sample rendered at peak %1"}.arg(peak, 0, 'g', 4)));
#else
	QSKIP("GigPlayer or its .gig fixture is unavailable in this build");
#endif
}

QTEST_MAIN(PluginPortsMigrationTest)
#include "PluginPortsMigrationTest.moc"
