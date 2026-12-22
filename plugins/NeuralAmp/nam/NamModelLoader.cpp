/*
 * NamModelLoader.cpp - .nam JSON parsing and engine construction
 *
 * Supported subset: architecture "WaveNet", legacy A1 layer arrays
 * (non-gated, Tanh activation, optional layer1x1, optional head bias,
 * no FiLM, no condition_dsp, no post-stack head). Unsupported features are
 * rejected with an explicit error rather than silently mis-loaded.
 *
 * Weight order follows NeuralAmpModelerCore (MIT) NAM/conv1d.cpp
 * Conv1D::set_weights_ / NAM/dsp.cpp Conv1x1::set_weights_:
 *   conv:   for out, for in, for kernel tap k
 *   conv bias, then input mixin (no bias), then layer1x1 + bias,
 *   then per-array head_rechannel (+ bias), and finally head_scale as the
 *   last element of the weights array.
 *
 * Copyright (c) 2026 AI-KOS Team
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

#include "NamModel.h"

#include <json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <stdexcept>

#include "NamModelValidation.h"
#include "NamTanh.h"

// Windows-only path decoding below. <filesystem> is included only here, never
// from NamModel.h: the macOS build targets below 10.15, where libc++ marks
// std::filesystem unavailable, and that target never compiles this branch.
#ifdef _WIN32
// Guarded: the build and mingw's own headers may have defined them already.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <filesystem>
#include <windows.h>
#endif // _WIN32

namespace lmms::nam
{

#ifdef ZENE_NAM_TEST_SEAM
namespace test_seam
{

/// Test builds only (new-p14-205): receives, for every model-file open, whether
/// the loader opened it through the native wide path. Defined by the test
/// executable (NamModelLoaderTest / NeuralAmpModelLoadTest), never by product
/// code, so the test binaries still build and run with this loader reverted -
/// they then observe no wide selection and fail. On Windows the selection is
/// what decides whether a non-ASCII name is found; on POSIX both selections
/// open the same UTF-8 bytes, so the selection itself is the observable.
extern void (*onPathSelected)(bool widePath, const std::string& displayPath);

}  // namespace test_seam
#endif

namespace
{

using nlohmann::json;

struct ParseError : public std::runtime_error
{
	explicit ParseError(const std::string& what) :
		std::runtime_error(what)
	{
	}
};

/// Sequential reader over the flat "weights" array. Throws when exhausted.
struct WeightCursor
{
	const std::vector<float>& weights;
	std::size_t index = 0;

	explicit WeightCursor(const std::vector<float>& w) :
		weights(w)
	{
	}

	float next()
	{
		if (index >= weights.size())
		{
			throw ParseError("weights array exhausted (model is truncated or uses an "
			                 "unsupported layer type)");
		}
		return weights[index++];
	}

	/// Row-major fill of a matrix: for row, for column.
	void fillMatrix(Eigen::MatrixXf& m)
	{
		for (Eigen::Index r = 0; r < m.rows(); ++r)
		{
			for (Eigen::Index c = 0; c < m.cols(); ++c)
			{
				m(r, c) = next();
			}
		}
	}

	void fillVector(Eigen::VectorXf& v)
	{
		for (Eigen::Index r = 0; r < v.size(); ++r)
		{
			v(r) = next();
		}
	}
};

/// Report the path representation a load actually opened through (see the
/// test_seam declaration above). A no-op outside test builds.
#ifdef ZENE_NAM_TEST_SEAM
void reportPathSelection(bool widePath, const std::string& displayPath)
{
	if (test_seam::onPathSelected != nullptr)
	{
		test_seam::onPathSelected(widePath, displayPath);
	}
}
#else
void reportPathSelection(bool, const std::string&) {}
#endif

#ifdef _WIN32
/// Decode a UTF-8 path (what QString::toStdString() produces) to a wide
/// path. Returns false when the bytes are not valid UTF-8, so the caller
/// can keep the narrow open for e.g. ANSI-encoded argv instead of guessing.
bool decodeUtf8Path(const std::string& utf8, std::wstring& wide)
{
	if (utf8.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
	{
		return false;
	}
	const int byteCount = static_cast<int>(utf8.size());
	const int wideCount = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
		utf8.data(), byteCount, nullptr, 0);
	if (wideCount <= 0)
	{
		return false;
	}
	wide.assign(static_cast<std::size_t>(wideCount), L'\0');
	const int converted = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
		utf8.data(), byteCount, wide.data(), wideCount);
	if (converted != wideCount)
	{
		wide.clear();
		return false;
	}
	return true;
}


/// A UTF-8 rendering of a wide path for error messages. Lossy by design:
/// it is only ever shown in a refusal, never used to open the file.
std::string displayPathForWide(const std::wstring& wide)
{
	if (wide.size() > static_cast<std::size_t>(std::numeric_limits<int>::max()))
	{
		return "<path is not valid Unicode>";
	}
	const int wideCount = static_cast<int>(wide.size());
	const int byteCount = ::WideCharToMultiByte(CP_UTF8, 0, wide.data(), wideCount,
		nullptr, 0, nullptr, nullptr);
	if (byteCount <= 0)
	{
		return "<path is not valid Unicode>";
	}
	std::string display(static_cast<std::size_t>(byteCount), '\0');
	const int converted = ::WideCharToMultiByte(CP_UTF8, 0, wide.data(), wideCount,
		display.data(), byteCount, nullptr, nullptr);
	if (converted != byteCount)
	{
		return "<path is not valid Unicode>";
	}
	return display;
}
#else
/// Encode a native wide path (UTF-32 where wchar_t is 4 bytes) as UTF-8,
/// the byte encoding POSIX filenames use. Returns false for a code point
/// no filename can hold.
bool encodeWidePath(const std::wstring& wide, std::string& utf8)
{
	utf8.clear();
	utf8.reserve(wide.size());
	for (const wchar_t wc : wide)
	{
		const auto codePoint = static_cast<std::uint32_t>(wc);
		if (codePoint > 0x10FFFF || (codePoint >= 0xD800 && codePoint <= 0xDFFF))
		{
			return false;
		}
		if (codePoint < 0x80)
		{
			utf8.push_back(static_cast<char>(codePoint));
		}
		else if (codePoint < 0x800)
		{
			utf8.push_back(static_cast<char>(0xC0 | (codePoint >> 6)));
			utf8.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
		}
		else if (codePoint < 0x10000)
		{
			utf8.push_back(static_cast<char>(0xE0 | (codePoint >> 12)));
			utf8.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
			utf8.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
		}
		else
		{
			utf8.push_back(static_cast<char>(0xF0 | (codePoint >> 18)));
			utf8.push_back(static_cast<char>(0x80 | ((codePoint >> 12) & 0x3F)));
			utf8.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
			utf8.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
		}
	}
	return true;
}


/// True when \a codePoint is a scalar value a sequence of at least \a minimum
/// encodes (rejects overlong forms, surrogates and values past U+10FFFF).
bool isValidCodePoint(std::uint32_t codePoint, std::uint32_t minimum)
{
	return codePoint >= minimum && codePoint <= 0x10FFFF &&
		(codePoint < 0xD800 || codePoint > 0xDFFF);
}


void appendCodePoint(std::wstring& wide, std::uint32_t codePoint)
{
	if (sizeof(wchar_t) == 2 && codePoint >= 0x10000)
	{
		const std::uint32_t adjusted = codePoint - 0x10000;
		wide.push_back(static_cast<wchar_t>(0xD800 + (adjusted >> 10)));
		wide.push_back(static_cast<wchar_t>(0xDC00 + (adjusted & 0x3FF)));
	}
	else
	{
		wide.push_back(static_cast<wchar_t>(codePoint));
	}
}


/// The head byte of one UTF-8 sequence: its payload bits, how many
/// continuation bytes follow, and the smallest code point that sequence
/// length may encode. A stray continuation byte (0x80-0xBF) is no head.
bool decodeSequenceHead(unsigned char lead, std::uint32_t& codePoint,
	int& continuations, std::uint32_t& minimum)
{
	if (lead < 0x80)
	{
		codePoint = lead;
		continuations = 0;
		minimum = 0;
		return true;
	}
	if (lead >= 0xC0 && lead < 0xE0)
	{
		codePoint = lead & 0x1F;
		continuations = 1;
		minimum = 0x80;
		return true;
	}
	if (lead >= 0xE0 && lead < 0xF0)
	{
		codePoint = lead & 0x0F;
		continuations = 2;
		minimum = 0x800;
		return true;
	}
	if (lead >= 0xF0 && lead < 0xF5)
	{
		codePoint = lead & 0x07;
		continuations = 3;
		minimum = 0x10000;
		return true;
	}
	return false;
}


bool consumeContinuations(const std::string& utf8, std::size_t& index,
	int continuations, std::uint32_t& codePoint)
{
	for (int n = 0; n < continuations; ++n)
	{
		if (index >= utf8.size())
		{
			return false;
		}
		const auto byte = static_cast<unsigned char>(utf8[index]);
		if ((byte & 0xC0) != 0x80)
		{
			return false;
		}
		codePoint = (codePoint << 6) | (byte & 0x3F);
		++index;
	}
	return true;
}


/// Decode a UTF-8 path (what QString::toStdString() produces) to a wide
/// path, the POSIX twin of the Windows decodeUtf8Path above. Returns false
/// when the bytes are not valid UTF-8, so the caller can keep the narrow
/// open for e.g. raw argv bytes instead of guessing. On failure \a wide may
/// hold a partial decode and must not be used.
bool decodeUtf8Path(const std::string& utf8, std::wstring& wide)
{
	wide.clear();
	if (utf8.empty())
	{
		return false;
	}
	std::size_t index = 0;
	while (index < utf8.size())
	{
		std::uint32_t codePoint = 0;
		std::uint32_t minimum = 0;
		int continuations = 0;
		const auto lead = static_cast<unsigned char>(utf8[index]);
		if (!decodeSequenceHead(lead, codePoint, continuations, minimum))
		{
			return false;
		}
		++index;
		if (!consumeContinuations(utf8, index, continuations, codePoint))
		{
			return false;
		}
		if (!isValidCodePoint(codePoint, minimum))
		{
			return false;
		}
		appendCodePoint(wide, codePoint);
	}
	return true;
}
#endif


}  // namespace


/// Parse an already-open model file. The two loadFromFile() overloads own
/// opening it (narrow or wide, per platform); everything after the open -
/// the size refusal and the parse - is shared, so both report identically.
std::unique_ptr<NamModel> NamModel::loadFromOpenedFile(std::istream& in,
	const std::string& displayPath, std::string* error)
{
	try
	{
		// Refuse an oversized file before the parser reads it: json::parse
		// allocates in proportion to the file, and the model-size checks
		// below only run once it has finished.
		in.seekg(0, std::ios::end);
		const std::streamoff fileBytes = in.tellg();
		in.seekg(0, std::ios::beg);
		if (fileBytes < 0)
		{
			throw ParseError("cannot determine the size of file: " + displayPath);
		}
		if (static_cast<std::uintmax_t>(fileBytes) > detail::kMaxModelFileBytes)
		{
			throw ParseError("model file exceeds the parse size limit (" +
			                 std::to_string(detail::kMaxModelFileBytes) + " bytes)");
		}

		json root;
		try
		{
			root = json::parse(in);
		}
		catch (const json::exception& e)
		{
			throw ParseError(std::string("not valid JSON: ") + e.what());
		}

		const std::string architecture = root.value("architecture", std::string());
		if (architecture != "WaveNet")
		{
			throw ParseError("unsupported architecture '" + architecture +
			                 "' (this build supports WaveNet A1 only)");
		}

		ModelSpec spec;
		spec.architecture = architecture;
		spec.version = root.value("version", std::string());
		if (root.contains("sample_rate") && !root["sample_rate"].is_null())
		{
			spec.sampleRate = root["sample_rate"].get<double>();
			if (!std::isfinite(spec.sampleRate) || spec.sampleRate <= 0.0)
			{
				throw ParseError("sample_rate must be finite and positive");
			}
		}
		if (root.contains("metadata") && root["metadata"].is_object())
		{
			spec.name = root["metadata"].value("name", std::string());
		}

		if (!root.contains("config") || !root["config"].is_object())
		{
			throw ParseError("missing config object");
		}
		const json& config = root["config"];

		if (config.contains("condition_dsp") && !config["condition_dsp"].is_null())
		{
			throw ParseError("models with a condition_dsp are not supported");
		}
		if (config.contains("head") && !config["head"].is_null())
		{
			throw ParseError("models with a post-stack 'head' are not supported (A1 only)");
		}
		if (!config.contains("layers") || !config["layers"].is_array() ||
		    config["layers"].empty())
		{
			throw ParseError("config has no layers");
		}

		std::size_t totalLayerCount = 0;
		std::int64_t parsedReceptiveField = 0;
		for (const json& arrayConfig : config["layers"])
		{
			if (!arrayConfig.is_object())
			{
				throw ParseError("layer array entry is not an object");
			}

			LayerArraySpec array;
			array.inputSize = arrayConfig.at("input_size").get<int>();
			array.conditionSize = arrayConfig.at("condition_size").get<int>();
			array.headSize = arrayConfig.at("head_size").get<int>();
			array.headBias = arrayConfig.at("head_bias").get<bool>();
			const int channels = arrayConfig.at("channels").get<int>();
			const int bottleneck = arrayConfig.value("bottleneck", channels);

			if (array.conditionSize != 1)
			{
				throw ParseError("multi-channel condition signals are not supported");
			}
			if (arrayConfig.value("gated", false))
			{
				throw ParseError("gated WaveNet layers are not supported");
			}
			if (arrayConfig.value("groups_input", 1) != 1 ||
			    arrayConfig.value("groups_input_mixin", 1) != 1)
			{
				throw ParseError("grouped input convolutions are not supported");
			}

			bool layer1x1Active = true;
			if (arrayConfig.contains("layer1x1") && arrayConfig["layer1x1"].is_object())
			{
				layer1x1Active = arrayConfig["layer1x1"].value("active", true);
				if (arrayConfig["layer1x1"].value("groups", 1) != 1)
				{
					throw ParseError("grouped layer1x1 convolutions are not supported");
				}
			}

			if (!arrayConfig.contains("dilations") || !arrayConfig["dilations"].is_array())
			{
				throw ParseError("layer array has no dilations");
			}
			const json& dilations = arrayConfig["dilations"];
			const std::size_t numLayers = dilations.size();
			if (numLayers == 0)
			{
				throw ParseError("layer array has zero layers");
			}
			if (numLayers > detail::kMaxModelLayers - totalLayerCount)
			{
				throw ParseError("model has too many WaveNet layers");
			}
			totalLayerCount += numLayers;

			std::vector<int> kernelSizes(numLayers, 3);
			if (arrayConfig.contains("kernel_size"))
			{
				std::fill(kernelSizes.begin(), kernelSizes.end(),
					arrayConfig["kernel_size"].get<int>());
			}
			if (arrayConfig.contains("kernel_sizes"))
			{
				const json& ks = arrayConfig["kernel_sizes"];
				if (!ks.is_array() || ks.size() != numLayers)
				{
					throw ParseError("kernel_sizes size does not match dilations");
				}
				for (std::size_t i = 0; i < numLayers; ++i)
				{
					kernelSizes[i] = ks[i].get<int>();
				}
			}

			std::vector<std::string> activations(numLayers, "Tanh");
			if (arrayConfig.contains("activation"))
			{
				std::fill(activations.begin(), activations.end(),
					arrayConfig["activation"].get<std::string>());
			}
			if (arrayConfig.contains("activations"))
			{
				const json& acts = arrayConfig["activations"];
				if (!acts.is_array() || acts.size() != numLayers)
				{
					throw ParseError("activations size does not match dilations");
				}
				for (std::size_t i = 0; i < numLayers; ++i)
				{
					activations[i] = acts[i].get<std::string>();
				}
			}

			for (std::size_t i = 0; i < numLayers; ++i)
			{
				if (activations[i] != "Tanh")
				{
					throw ParseError("activation '" + activations[i] +
					                 "' is not supported (Tanh only)");
				}
				if (kernelSizes[i] < 1)
				{
					throw ParseError("invalid kernel size");
				}
				const int dilation = dilations[i].get<int>();
				if (dilation <= 0)
				{
					throw ParseError("invalid dilation");
				}
				const std::int64_t receptiveField =
					static_cast<std::int64_t>(kernelSizes[i] - 1) * dilation;
				if (receptiveField > std::numeric_limits<int>::max() - NamModel::kMaxBlock)
				{
					throw ParseError("layer receptive field exceeds supported range");
				}
				const std::int64_t maxTotalReceptiveField =
					std::numeric_limits<int>::max() - 1;
				if (receptiveField > maxTotalReceptiveField - parsedReceptiveField)
				{
					throw ParseError("model receptive field exceeds supported range");
				}
				parsedReceptiveField += receptiveField;
				LayerSpec layer;
				layer.channels = channels;
				layer.bottleneck = bottleneck;
				layer.kernelSize = kernelSizes[i];
				layer.dilation = dilation;
				layer.hasOneByOne = layer1x1Active;
				array.layers.push_back(layer);
			}
			if (array.inputSize <= 0 || array.headSize <= 0 || channels <= 0 || bottleneck <= 0)
			{
				throw ParseError("layer dimensions must be positive");
			}

			spec.arrays.push_back(std::move(array));
		}

		if (spec.arrays.front().inputSize != 1)
		{
			throw ParseError("model input_size must be 1 (mono) for this effect");
		}
		if (spec.arrays.back().headSize != 1)
		{
			throw ParseError("final array head_size must be 1 (mono output) for this effect");
		}

		// A1 arrays are chained: array a consumes array a-1's residual output
		// (inputSize == previous channels) and seeds its head accumulator from
		// array a-1's head output (bottleneck == previous head_size).
		for (std::size_t a = 1; a < spec.arrays.size(); ++a)
		{
			const LayerArraySpec& prev = spec.arrays[a - 1];
			const LayerArraySpec& cur = spec.arrays[a];
			if (cur.inputSize != prev.layers.front().channels ||
			    cur.layers.front().bottleneck != prev.headSize)
			{
				throw ParseError("unsupported A1 array chaining at array " +
				                 std::to_string(a) + " (input_size " +
				                 std::to_string(cur.inputSize) + " vs previous channels " +
				                 std::to_string(prev.layers.front().channels) + ")");
			}
		}

		if (!root.contains("weights") || !root["weights"].is_array())
		{
			throw ParseError("missing weights array");
		}
		const json& weightsJson = root["weights"];
		detail::validateModelResources(spec, weightsJson.size(), totalLayerCount);

		std::vector<float> weights;
		weights.reserve(weightsJson.size());
		for (const json& w : weightsJson)
		{
			const float weight = w.get<float>();
			if (!std::isfinite(weight))
			{
				throw ParseError("weights array contains a non-finite value after float conversion");
			}
			weights.push_back(weight);
		}

		// Build the engine (all allocation happens here, never in process()).
		auto model = std::make_unique<NamModel>();
		WeightCursor cursor(weights);
		int totalReceptiveField = 0;

		for (const LayerArraySpec& arraySpec : spec.arrays)
		{
			ArrayState array;
			array.inputSize = arraySpec.inputSize;
			array.headSize = arraySpec.headSize;

			const int channels = arraySpec.layers.front().channels;
			const int bottleneck = arraySpec.layers.front().bottleneck;
			array.headBottleneck = bottleneck;

			array.rechannelW.resize(channels, arraySpec.inputSize);
			cursor.fillMatrix(array.rechannelW);

			array.layers.resize(arraySpec.layers.size());
			for (std::size_t li = 0; li < arraySpec.layers.size(); ++li)
			{
				const LayerSpec& layerSpec = arraySpec.layers[li];
				LayerState& layer = array.layers[li];
				layer.inChannels = channels;
				layer.outChannels = layerSpec.bottleneck;  // non-gated
				layer.kernelSize = layerSpec.kernelSize;
				layer.dilation = layerSpec.dilation;
				layer.receptiveField = (layerSpec.kernelSize - 1) * layerSpec.dilation;
				totalReceptiveField += layer.receptiveField;

				layer.convW.resize(layerSpec.kernelSize);
				for (auto& matrix : layer.convW)
				{
					matrix.resize(layer.outChannels, layer.inChannels);
				}
				for (int out = 0; out < layer.outChannels; ++out)
				{
					for (int in = 0; in < layer.inChannels; ++in)
					{
						for (int k = 0; k < layer.kernelSize; ++k)
						{
							layer.convW[k](out, in) = cursor.next();
						}
					}
				}

				layer.convBias.resize(layer.outChannels);
				cursor.fillVector(layer.convBias);

				layer.mixinW.resize(layer.outChannels, arraySpec.conditionSize);
				cursor.fillMatrix(layer.mixinW);

				layer.hasOneByOne = layerSpec.hasOneByOne;
				if (layer.hasOneByOne)
				{
					layer.oneByOneW.resize(channels, bottleneck);
					cursor.fillMatrix(layer.oneByOneW);
					layer.oneByOneBias.resize(channels);
					cursor.fillVector(layer.oneByOneBias);
				}

				layer.history.resize(layer.inChannels, layer.receptiveField + kMaxBlock);
				layer.history.setZero();
				layer.convOut.resize(layer.outChannels, kMaxBlock);
				layer.mixinOut.resize(layer.outChannels, kMaxBlock);
				layer.z.resize(bottleneck, kMaxBlock);
				layer.next.resize(channels, kMaxBlock);
			}

			array.headRechannelW.resize(arraySpec.headSize, bottleneck);
			cursor.fillMatrix(array.headRechannelW);
			array.headRechannelHasBias = arraySpec.headBias;
			if (array.headRechannelHasBias)
			{
				array.headRechannelBias.resize(arraySpec.headSize);
				cursor.fillVector(array.headRechannelBias);
			}

			// rechannelIn receives the condition (array 0) or the previous
			// array's residual output; layerInput is the rechannel output.
			array.rechannelIn.resize(arraySpec.inputSize, kMaxBlock);
			array.layerInput.resize(channels, kMaxBlock);
			array.layerOutput.resize(channels, kMaxBlock);
			array.head.resize(bottleneck, kMaxBlock);
			array.headOut.resize(arraySpec.headSize, kMaxBlock);
			model->m_arrays.push_back(std::move(array));
		}

		// head_scale is stored as the last element of the weights array.
		spec.headScale = cursor.next();

		if (cursor.index != weights.size())
		{
			throw ParseError("weight count mismatch: consumed " +
			                 std::to_string(cursor.index) + " of " +
			                 std::to_string(weights.size()) +
			                 " (model uses an unsupported layer type)");
		}

		spec.weightCount = weights.size();
		spec.receptiveField = totalReceptiveField;
		// Prewarm length follows the reference WaveNet constructor:
		//   1 + sum(layer-array receptive fields)   (no condition_dsp, no head)
		// where an array's receptive field is sum over layers of D*(K-1) plus
		// the head rechannel's D*(K-1) (kernel size 1 here, so 0).
		spec.prewarmSamples = 1 + totalReceptiveField;

		model->m_spec = spec;
		model->m_condition.resize(1, kMaxBlock);
		model->m_condition.setZero();
		model->m_prewarmBuffer.assign(kMaxBlock, 0.0f);
		model->reset();
		model->m_ready = true;
		// Resolve the libmvec tanh kernels here, on the loader thread, so the
		// audio thread never triggers a dlopen().
		tanhdetail::warmUp();
		model->prewarm();
		return model;
	}
	catch (const std::exception& e)
	{
		if (error != nullptr)
		{
			*error = e.what();
		}
		return nullptr;
	}
}


std::unique_ptr<NamModel> NamModel::loadFromFile(const std::string& path, std::string* error)
{
	// QString::toStdString() produces UTF-8. A narrow std::ifstream would
	// read those bytes through the Windows ANSI code page and miss every
	// name that page cannot represent, so valid UTF-8 is decoded to the
	// native wide path and opened through the wide overload on every
	// platform (on POSIX the decode/encode round-trip is the identity);
	// only a string that is not valid UTF-8 at all (e.g. ANSI-encoded argv)
	// keeps the narrow open it had before.
	std::wstring widePath;
	if (decodeUtf8Path(path, widePath))
	{
		return loadFromFile(widePath, error);
	}
	reportPathSelection(false, path);
	std::ifstream in(path, std::ios::binary);
	if (!in)
	{
		if (error != nullptr) { *error = "cannot open file: " + path; }
		return nullptr;
	}
	return loadFromOpenedFile(in, path, error);
}


std::unique_ptr<NamModel> NamModel::loadFromFile(const std::wstring& path, std::string* error)
{
#ifdef _WIN32
	const std::string displayPath = displayPathForWide(path);
	reportPathSelection(true, displayPath);
	std::ifstream in(std::filesystem::path(path), std::ios::binary);
	if (!in)
	{
		if (error != nullptr) { *error = "cannot open file: " + displayPath; }
		return nullptr;
	}
	return loadFromOpenedFile(in, displayPath, error);
#else
	std::string utf8Path;
	if (!encodeWidePath(path, utf8Path))
	{
		if (error != nullptr) { *error = "cannot open file: <path is not valid Unicode>"; }
		return nullptr;
	}
	reportPathSelection(true, utf8Path);
	std::ifstream in(utf8Path, std::ios::binary);
	if (!in)
	{
		if (error != nullptr) { *error = "cannot open file: " + utf8Path; }
		return nullptr;
	}
	return loadFromOpenedFile(in, utf8Path, error);
#endif
}

}  // namespace lmms::nam
