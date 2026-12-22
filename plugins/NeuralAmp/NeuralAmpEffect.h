/*
 * NeuralAmpEffect.h - real-time neural amplifier (.nam) effect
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
 *
 */

#ifndef LMMS_NEURAL_AMP_EFFECT_H
#define LMMS_NEURAL_AMP_EFFECT_H

#include "Effect.h"
#include "NeuralAmpControls.h"

#include <atomic>
#include <condition_variable>
#include <cmath>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace lmms
{

namespace nam
{
class NamModel;

//! A missing model rate is accepted; a declared rate must match the engine within half a hertz.
inline auto sampleRateMatchesEngine(double modelRate, double engineRate) noexcept -> bool
{
	if (modelRate == -1.0) { return true; }
	return std::isfinite(modelRate) && std::isfinite(engineRate)
		&& modelRate > 0.0 && engineRate > 0.0 && std::abs(modelRate - engineRate) <= 0.5;
}
} // namespace nam

/// Real-time effect that runs a .nam neural amplifier model.
///
/// Threading model:
///  * setModelPath() records the requested path and returns at once. One
///    worker thread at a time parses the requested file and publishes it; a
///    request that arrives while the worker is busy replaces any request still
///    waiting (A, B, C quickly loads at most A and C and ends on C). The audio
///    thread only ever loads an already-built model pointer, so processImpl()
///    does no allocation, locking or I/O.
///  * The worker waits for the audio thread to leave processImpl() before it
///    frees a replaced model (safe reclamation; the audio thread never waits).
class NeuralAmpEffect : public Effect
{
	Q_OBJECT
public:
	NeuralAmpEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key);
	~NeuralAmpEffect() override;

	ProcessStatus processImpl(SampleFrame* buf, const f_cnt_t frames) override;

	EffectControls* controls() override
	{
		return &m_controls;
	}

	/// Load a .nam model on a worker thread. An empty path clears the published model instead of
	/// leaving the previous one active. Safe to call from the GUI thread.
	void setModelPath(const QString& path);
	QString modelPath() const;

	/// Human-readable load status, shown in the control dialog.
	QString modelStatus() const;

	QString openableFileType() const override { return QStringLiteral("nam"); }
	/// Opens a model as the dialog's Load does: on the worker thread, so openedFile() says when it is done.
	void loadFile(const QString& path) override { m_controls.setModelPath(path); }
	OpenedFile openedFile() const override;

private:
	void workerLoop();
	void clearModel();
	void loadOne(const QString& path);
	void publishModel(std::unique_ptr<nam::NamModel> model);
	void refreshSampleRateCompatibility();
	void setStatus(const std::string& status);

	NeuralAmpControls m_controls;

	/// Published inference engine; owned by this effect.
	std::atomic<nam::NamModel*> m_model;
	/// True while the audio thread is inside processImpl().
	std::atomic<bool> m_audioActive;
	/// The model is bypassed while its declared rate does not match the engine.
	std::atomic<bool> m_sampleRateCompatible;
	std::mutex m_rateMutex;
	double m_modelSampleRate = -1.0;
	double m_engineSampleRate = 0.0;
	bool m_modelPublicationInProgress = false;
	std::string m_loadedStatus;
	/// Guards the request slot below; never taken on the audio thread.
	mutable std::mutex m_loadMutex;
	QString m_pendingPath;
	bool m_hasPending = false;
	bool m_workerRunning = false;
	bool m_shuttingDown = false;
	/// The worker; a finished one is joined (without waiting) before the next starts.
	std::thread m_loadThread;

	mutable std::mutex m_statusMutex;
	std::string m_status;

	/// Scratch buffers, sized once in the constructor (never resized in processImpl()).
	std::vector<float> m_scratchIn;
	std::vector<float> m_scratchOut;

#ifdef ZENE_NAM_TEST_SEAM
public:
	/// Test builds only: called on the worker thread before each file is parsed, so a test
	/// can hold a load open. Production builds do not contain it.
	static inline void (*s_testBeforeLoad)(const QString& path) = nullptr;
private:
#endif
	friend class NeuralAmpControls;
	friend class gui::NeuralAmpControlDialog;
};

}  // namespace lmms

#endif  // LMMS_NEURAL_AMP_EFFECT_H
