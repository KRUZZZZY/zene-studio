/*
 * OnnxRuntimeStemSeparator.cpp - in-process ONNX Runtime backend (optional)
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

#include "StemSeparation/OnnxRuntimeStemSeparator.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <limits>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

#include <QFileInfo>
#include <QThread>

#include <onnxruntime_cxx_api.h>

#include "SampleBuffer.h"
#include "SampleFrame.h"
#include "StemSeparation/StemModelStore.h"

namespace lmms
{

namespace
{

constexpr int Channels = 2;

// The index of the output named \a wanted, or -1 when no output carries that name.
int namedOutputIndex(const std::vector<std::string>& names, const char* wanted)
{
	for (size_t i = 0; i < names.size(); ++i)
	{
		if (names[i] == wanted)
		{
			return static_cast<int>(i);
		}
	}
	return -1;
}

// True, with the two stem indexes in \a firstStem and \a duplicateStem, when two
// stems would read the same output.
bool findDuplicateStemOutput(const std::array<int, NumStems>& stemOutput, int* firstStem,
	int* duplicateStem)
{
	for (int s = 0; s < NumStems; ++s)
	{
		for (int t = 0; t < s; ++t)
		{
			if (stemOutput[static_cast<size_t>(t)] == stemOutput[static_cast<size_t>(s)])
			{
				*firstStem = t;
				*duplicateStem = s;
				return true;
			}
		}
	}
	return false;
}

/*! Where each stem is read from. Four named outputs: an output per stem, names
 *  winning over the fixed contract order. The names are resolved together: a named
 *  output claims its stem first and an unnamed stem takes its contract position, and
 *  when that would map two stems to one output (only `drums` named, at index 2, also
 *  `other`'s contract position) the model is refused instead of writing one output
 *  into two stems. Owner decision 14: the public HTDemucs
 *  exports ship ONE output, the stems stacked on axis 1 as [1, S, 2, T] in
 *  contract order (S >= 4; -1 is a dynamic dimension) - every stem is then read
 *  from output 0 at \a stemStride floats apart. tools/stem_split_cli.py accepts
 *  the same two layouts. False, with \a error, for anything else. */
bool isStackedOutput(Ort::Session& session, std::size_t outputCount)
{
	if (outputCount != 1) { return false; }
	const auto shape = session.GetOutputTypeInfo(0).GetTensorTypeAndShapeInfo().GetShape();
	return shape.size() == 4 && (shape[1] < 0 || shape[1] >= NumStems)
		&& (shape[2] < 0 || shape[2] == Channels);
}

bool resolveStemOutputs(Ort::Session& session, const std::vector<std::string>& outputNames, int segment,
	std::array<int, NumStems>* stemOutput, std::ptrdiff_t* stemStride, QString* error)
{
	const bool stacked = isStackedOutput(session, outputNames.size());
	if (outputNames.size() < NumStems && !stacked)
	{
		*error = QStringLiteral("Model has %1 outputs, expected at least %2 (or one stacked "
			"[1, %2, 2, T] output)").arg(outputNames.size()).arg(NumStems);
		return false;
	}
	if (stacked)
	{
		for (int s = 0; s < NumStems; ++s)
		{
			(*stemOutput)[static_cast<size_t>(s)] = 0;
		}
		*stemStride = static_cast<std::ptrdiff_t>(Channels) * segment;
		return true;
	}
	for (int s = 0; s < NumStems; ++s)
	{
		const int named = namedOutputIndex(outputNames, stemName(static_cast<Stem>(s)));
		(*stemOutput)[static_cast<size_t>(s)] = named >= 0 ? named : s;
	}
	int firstStem = -1;
	int duplicateStem = -1;
	if (findDuplicateStemOutput(*stemOutput, &firstStem, &duplicateStem))
	{
		*error = QStringLiteral("Model outputs map two stems (%1 and %2) to the same output %3; "
			"name the stem outputs so each stem maps to a different output")
			.arg(QString::fromLatin1(stemName(static_cast<Stem>(firstStem))))
			.arg(QString::fromLatin1(stemName(static_cast<Stem>(duplicateStem))))
			.arg((*stemOutput)[static_cast<size_t>(duplicateStem)]);
		return false;
	}
	*stemStride = 0;
	return true;
}

// \a shape without its size-1 axes: [1, 2, T] and [2, T] are the same planar block.
std::vector<int64_t> withoutUnitAxes(const std::vector<int64_t>& shape)
{
	std::vector<int64_t> dims;
	for (const int64_t dim : shape)
	{
		if (dim != 1)
		{
			dims.push_back(dim);
		}
	}
	return dims;
}

/*! True when \a value is a float32 tensor laid out as the loop reads it: a planar stereo block
 *  [2, \a segment] per stem (a size-1 batch axis is allowed), or in the stacked layout one
 *  [1, S, 2, \a segment] tensor with S >= NumStems. Size-1 axes are dropped before the shape is
 *  compared, so a transposed [\a segment, 2] block or an int64 tensor of the same size is refused.
 *  Checked on the tensor a run returned: a dynamic dimension is only known once the model has run. */
bool isStemBlockLayout(const Ort::Value& value, bool stacked, int segment)
{
	if (!value.IsTensor())
	{
		return false;
	}
	const auto info = value.GetTensorTypeAndShapeInfo();
	if (info.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT)
	{
		return false;
	}
	const auto dims = withoutUnitAxes(info.GetShape());
	if (stacked)
	{
		return dims.size() == 3 && dims[0] >= NumStems && dims[1] == Channels && dims[2] == segment;
	}
	return dims.size() == 2 && dims[0] == Channels && dims[1] == segment;
}

/*! False, with \a error, when an output the stems are read from is not a float32 stereo block of
 *  \a segment frames in the layout the loop below reads (see isStemBlockLayout). \a stemStride is
 *  non-zero only in the stacked layout, where all stems share output 0 (resolveStemOutputs). */
bool outputsHoldSegment(const std::vector<Ort::Value>& outputs, const std::array<int, NumStems>& stemOutput,
	std::ptrdiff_t stemStride, int segment, void (*postRunHook)(), QString* error)
{
	const bool stacked = stemStride != 0;
	for (int s = 0; s < NumStems; ++s)
	{
		const auto index = static_cast<std::size_t>(stemOutput[static_cast<std::size_t>(s)]);
		if (postRunHook != nullptr) { postRunHook(); }
		if (index >= outputs.size() || !isStemBlockLayout(outputs[index], stacked, segment))
		{
			*error = QStringLiteral("Model output %1 is not a float32 stereo block of %2 frames")
				.arg(index).arg(segment);
			return false;
		}
	}
	return true;
}

bool initializeSession(Ort::Env& env, const QString& modelPath, Ort::SessionOptions& options,
	int segment, std::unique_ptr<Ort::Session>* session, std::string* inputName,
	std::vector<std::string>* outputNames, std::array<int, NumStems>* stemOutput,
	std::ptrdiff_t* stemStride, QString* error)
{
	session->reset(new Ort::Session(env, modelPath.toStdString().c_str(), options));
	Ort::AllocatorWithDefaultOptions allocator;
	const auto inputNameAllocated = (*session)->GetInputNameAllocated(0, allocator);
	*inputName = inputNameAllocated.get();
	for (size_t i = 0; i < (*session)->GetOutputCount(); ++i)
	{
		outputNames->emplace_back((*session)->GetOutputNameAllocated(i, allocator).get());
	}
	return resolveStemOutputs(**session, *outputNames, segment, stemOutput, stemStride, error);
}

bool runSessionSegment(Ort::Session& session, const std::string& inputName,
	const std::vector<const char*>& outputNames, Ort::Value* tensor,
	std::vector<Ort::Value>* outputs, const std::array<int, NumStems>& stemOutput,
	std::ptrdiff_t stemStride, int segment, void (*postRunHook)(), QString* error)
{
	const char* inputNames[] = { inputName.c_str() };
	*outputs = session.Run(Ort::RunOptions{ nullptr }, inputNames, tensor, 1,
		outputNames.data(), outputNames.size());
	return outputsHoldSegment(*outputs, stemOutput, stemStride, segment, postRunHook, error);
}

} // namespace




OnnxRuntimeStemSeparator::OnnxRuntimeStemSeparator(QString modelPath) :
	m_modelPath(modelPath.isEmpty() ? StemModelStore::defaultModelPath() : std::move(modelPath))
{
}




bool OnnxRuntimeStemSeparator::segmentFits(int frames, int segment, QString* error)
{
	// separate() indexes the padded input and both stereo halves with int. Its largest index is
	// below frames + segment / 2 + 2 * segment (padded length plus one segment), so that sum,
	// taken in 64 bits, must fit int; the chunk count's paddedLength + hop - 1 is below it too.
	const std::int64_t largestIndexBound = static_cast<std::int64_t>(frames)
		+ segment / 2 + 2 * static_cast<std::int64_t>(segment);
	if (largestIndexBound <= std::numeric_limits<int>::max())
	{
		return true;
	}
	*error = QStringLiteral("A %1-frame segment is too long for a %2-frame input").arg(segment).arg(frames);
	return false;
}

int OnnxRuntimeStemSeparator::segmentFor(int frames, int segmentFrames, QString* error)
{
	const int segment = segmentFrames > 1 ? segmentFrames : HTDemucsSegmentFrames;
	return segmentFits(frames, segment, error) ? segment : 0;
}




QString OnnxRuntimeStemSeparator::runtimeVersion()
{
	return QString::fromStdString(Ort::GetVersionString());
}




QString OnnxRuntimeStemSeparator::backendName() const
{
	return QStringLiteral("onnxruntime-cpp %1").arg(runtimeVersion());
}




StemSeparator::Status OnnxRuntimeStemSeparator::separate(const SampleBuffer& mix,
	int sampleRate,
	int segmentFrames,
	StemQuality quality,
	const ProgressFn& progress,
	StemSet& out,
	QString& error)
{
	// The caller may hand in the StemSet of an earlier run (StemSeparator.h). Only
	// Success promises a full set, and every refusal below returns before the
	// output is written, so nothing from that run may survive here.
	out.fill(nullptr);
	try
	{
		if (!StemModelStore::isModelPresent(m_modelPath, &error))
		{
			return Status::Failed;
		}
		if (sampleRate != StemModelSampleRate)
		{
			error = QStringLiteral("Stem separation needs %1 Hz input, got %2 Hz")
				.arg(StemModelSampleRate).arg(sampleRate);
			return Status::Failed;
		}
		const int frames = static_cast<int>(mix.size());
		if (frames <= 0)
		{
			error = QStringLiteral("Input is empty");
			return Status::Failed;
		}
		// A one-frame segment would make the hop below 0 (and the chunk count a division by it).
		const int segment = segmentFor(frames, segmentFrames, &error);
		if (segment == 0)
		{
			return Status::Failed;
		}

		static Ort::Env env(ORT_LOGGING_LEVEL_WARNING, "zene-stem-split");
		Ort::SessionOptions options;
		options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
		options.SetIntraOpNumThreads(std::max(1, QThread::idealThreadCount() - 1));

		std::unique_ptr<Ort::Session> session;
		std::string inputNameStr;
		std::vector<std::string> outputNames;
		std::array<int, NumStems> stemOutput{};
		std::ptrdiff_t stemStride = 0;
		if (!initializeSession(env, m_modelPath, options, segment, &session, &inputNameStr,
			&outputNames, &stemOutput, &stemStride, &error))
		{
			return Status::Failed;
		}
		std::vector<const char*> outputNamesRaw;
		for (const auto& name : outputNames)
		{
			outputNamesRaw.push_back(name.c_str());
		}

		// The quality's overlap (StemTypes.h); Standard is the legacy segment / 2.
		const int hop = stemHopFrames(segment, quality);
		const int padLeft = segment / 2;
		const int paddedLength = frames + padLeft + segment;
		const int chunkCount = (paddedLength + hop - 1) / hop;

		std::vector<float> window(segment);
		for (int i = 0; i < segment; ++i)
		{
			window[static_cast<size_t>(i)] = 0.5f
				- 0.5f * std::cos(2.0f * std::numbers::pi_v<float>
					* (static_cast<float>(i) + 0.5f) / static_cast<float>(segment));
		}

		// Per stem, per channel accumulation of windowed model output.
		std::vector<std::array<std::vector<float>, Channels>> acc(
			NumStems, { std::vector<float>(frames, 0.0f), std::vector<float>(frames, 0.0f) });
		std::vector<float> windowSum(frames, 0.0f);

		const auto memoryInfo = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
		std::vector<float> inputTensor(static_cast<size_t>(Channels) * segment);
		const SampleFrame* mixFrames = mix.data();

		for (int chunk = 0; chunk < chunkCount; ++chunk)
		{
			if (progress && !progress(static_cast<float>(chunk) / static_cast<float>(chunkCount)))
			{
				return Status::Cancelled;
			}
			const int start = chunk * hop;
			for (int i = 0; i < segment; ++i)
			{
				const int src = start + i - padLeft;
				const SampleFrame frame = (src >= 0 && src < frames) ? mixFrames[static_cast<size_t>(src)] : SampleFrame();
				inputTensor[static_cast<size_t>(i)] = frame.left();
				inputTensor[static_cast<size_t>(segment + i)] = frame.right();
			}

			const std::array<int64_t, 3> shape{ 1, Channels, segment };
			auto tensor = Ort::Value::CreateTensor<float>(memoryInfo,
				inputTensor.data(), inputTensor.size(), shape.data(), shape.size());

			std::vector<Ort::Value> outputs;
			if (!runSessionSegment(*session, inputNameStr, outputNamesRaw, &tensor,
				&outputs, stemOutput, stemStride, segment, m_postRunTestHook, &error)) { return Status::Failed; }

			for (int s = 0; s < NumStems; ++s)
			{
				const float* data = outputs[static_cast<size_t>(stemOutput[static_cast<size_t>(s)])]
					.GetTensorData<float>() + static_cast<std::ptrdiff_t>(s) * stemStride;
				for (int i = 0; i < segment; ++i)
				{
					const int dst = start + i - padLeft;
					if (dst < 0 || dst >= frames)
					{
						continue;
					}
					const float w = window[static_cast<size_t>(i)];
					acc[static_cast<size_t>(s)][0][static_cast<size_t>(dst)]
						+= data[i] * w;
					acc[static_cast<size_t>(s)][1][static_cast<size_t>(dst)]
						+= data[segment + i] * w;
					if (s == 0)
					{
						windowSum[static_cast<size_t>(dst)] += w;
					}
				}
			}
		}

		for (int s = 0; s < NumStems; ++s)
		{
			std::vector<SampleFrame> stemFrames(frames);
			for (int i = 0; i < frames; ++i)
			{
				const float norm = windowSum[static_cast<size_t>(i)] > 1e-8f
					? 1.0f / windowSum[static_cast<size_t>(i)] : 0.0f;
				stemFrames[static_cast<size_t>(i)] = SampleFrame(
					acc[static_cast<size_t>(s)][0][static_cast<size_t>(i)] * norm,
					acc[static_cast<size_t>(s)][1][static_cast<size_t>(i)] * norm);
			}
			out[static_cast<size_t>(s)] = std::make_shared<const SampleBuffer>(
				std::move(stemFrames), sampleRate);
		}
		if (progress)
		{
			progress(1.0f);
		}
		return Status::Success;
	}
	catch (const Ort::Exception& exception)
	{
		error = QString::fromUtf8(exception.what());
		return Status::Failed;
	}
	catch (const std::exception& exception)
	{
		error = QString::fromUtf8(exception.what());
		return Status::Failed;
	}
}

} // namespace lmms
