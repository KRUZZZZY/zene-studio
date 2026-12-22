/*
 * SampleThumbnail.cpp
 *
 * Copyright (c) 2024 Khoi Dau <casboi86@gmail.com>
 * Copyright (c) 2024 Sotonye Atemie <sakertooth@gmail.com>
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

#include "SampleThumbnail.h"

#include <limits>

#include <QFileInfo>
#include <QPainter>

#include "Sample.h"

namespace {
	constexpr auto MaxSampleThumbnailCacheSize = 32;
	constexpr auto AggregationPerZoomStep = 10;

	constexpr auto BodyInkShare = 0.45;  //!< gui-1201: the share of the pen's alpha a column's body keeps
	constexpr int MinOutlinedSpan = 12;  //!< Narrow peaks retain the full-contrast ink instead of a translucent body

	//! gui-1201: the two inks of an outlined column: the soft body and the full-strength edge.
	struct ColumnInk
	{
		QPen body;
		QPen edge;
	};

	ColumnInk columnInk(const QPen& pen, bool outline)
	{
		ColumnInk ink{pen, pen};
		if (!outline) { return ink; }
		auto colour = pen.color();
		colour.setAlphaF(colour.alphaF() * BodyInkShare);
		ink.body.setColor(colour);
		return ink;
	}

	//! One column of the waveform from y @a yMin to @a yMax. Plain: a single line in the pen's ink,
	//! exactly what the column has always been. Outlined: the body in the soft ink, then the top and
	//! bottom row in the full one, so a column that spans the clip still shows where its peaks are.
	void drawPeakColumn(QPainter& painter, const ColumnInk& ink, bool outline, int x, double yMin, double yMax)
	{
		const int low = static_cast<int>(yMin);
		const int high = static_cast<int>(yMax);
		const int top = std::min(low, high);
		const int bottom = std::max(low, high);
		if (!outline || bottom - top < MinOutlinedSpan)
		{
			painter.setPen(ink.edge);
			painter.drawLine(x, low, x, high);
			return;
		}
		painter.setPen(ink.body);
		painter.drawLine(x, low, x, high);
		painter.setPen(ink.edge);
		painter.drawLine(x, top, x, top + 1);
		painter.drawLine(x, bottom - 1, x, bottom);
	}
}

namespace lmms::gui {

namespace {
	//!< Returns the smallest and the largest sample value within the channel-interleaved frames [beginIndex, endIndex).
	std::pair<sample_t, sample_t> peakOfFrameRange(const SampleFrame* frames, size_t beginIndex, size_t endIndex)
	{
		if (beginIndex >= endIndex) { return {0, 0}; }

		auto minPeak = std::min(frames[beginIndex].left(), frames[beginIndex].right());
		auto maxPeak = std::max(frames[beginIndex].left(), frames[beginIndex].right());

		for (auto index = beginIndex + 1; index < endIndex; ++index)
		{
			const auto& frame = frames[index];
			minPeak = std::min(minPeak, std::min(frame.left(), frame.right()));
			maxPeak = std::max(maxPeak, std::max(frame.left(), frame.right()));
		}

		return {minPeak, maxPeak};
	}
}

SampleThumbnail::Thumbnail::Thumbnail(std::vector<Peak> peaks, double samplesPerPeak)
	: m_peaks(std::move(peaks))
	, m_samplesPerPeak(samplesPerPeak)
{
}

SampleThumbnail::Thumbnail::Thumbnail(const float* buffer, size_t size, size_t width)
	: m_peaks(width)
	, m_samplesPerPeak(std::max(static_cast<double>(size) / width, 1.0))
{
	for (auto peakIndex = std::size_t{0}; peakIndex < width; ++peakIndex)
	{
		const auto beginSample = buffer + static_cast<size_t>(std::floor(peakIndex * m_samplesPerPeak));
		const auto endSample = buffer + static_cast<size_t>(std::ceil((peakIndex + 1) * m_samplesPerPeak));
		const auto [min, max] = std::minmax_element(beginSample, endSample);
		m_peaks[peakIndex] = Peak{*min, *max};
	}
}

SampleThumbnail::Thumbnail SampleThumbnail::Thumbnail::zoomOut(float factor) const
{
	assert(factor >= 1 && "Invalid zoom out factor");

	auto peaks = std::vector<Peak>(m_peaks.size() / factor);
	for (auto peakIndex = std::size_t{0}; peakIndex < peaks.size(); ++peakIndex)
	{
		const auto beginAggregationAt = m_peaks.begin() + static_cast<size_t>(std::floor(peakIndex * factor));
		const auto endAggregationAt = m_peaks.begin() + static_cast<size_t>(std::ceil((peakIndex + 1) * factor));
		peaks[peakIndex] = std::accumulate(beginAggregationAt, endAggregationAt, Peak{});
	}

	return Thumbnail{std::move(peaks), m_samplesPerPeak * factor};
}

SampleThumbnail::SampleThumbnail(const Sample& sample)
	: m_buffer(sample.buffer())
{
	auto entry = SampleThumbnailEntry{sample.sampleFile(), QFileInfo{sample.sampleFile()}.lastModified()};
	if (!entry.filePath.isEmpty())
	{
		const auto it = s_sampleThumbnailCacheMap.find(entry);
		if (it != s_sampleThumbnailCacheMap.end())
		{
			m_thumbnailCache = it->second;
			return;
		}

		if (s_sampleThumbnailCacheMap.size() == MaxSampleThumbnailCacheSize)
		{
			const auto leastUsed = std::min_element(s_sampleThumbnailCacheMap.begin(), s_sampleThumbnailCacheMap.end(),
				[](const auto& a, const auto& b) { return a.second.use_count() < b.second.use_count(); });
			s_sampleThumbnailCacheMap.erase(leastUsed->first);
		}

		s_sampleThumbnailCacheMap[std::move(entry)] = m_thumbnailCache;
	}

	const auto flatBuffer = m_buffer->data()->data();
	const auto flatBufferSize = m_buffer->size() * DEFAULT_CHANNELS;
	m_thumbnailCache->emplace_back(flatBuffer, flatBufferSize, flatBufferSize / AggregationPerZoomStep);

	while (m_thumbnailCache->back().width() >= AggregationPerZoomStep)
	{
		auto zoomedOutThumbnail = m_thumbnailCache->back().zoomOut(AggregationPerZoomStep);
		m_thumbnailCache->emplace_back(std::move(zoomedOutThumbnail));
	}
}

void SampleThumbnail::visualize(VisualizeParameters parameters, QPainter& painter) const
{
	const auto& sampleRect = parameters.sampleRect;
	const auto& viewportRect = parameters.viewportRect.isNull() ? sampleRect : parameters.viewportRect;

	const auto renderRect = sampleRect.intersected(viewportRect);
	if (renderRect.isNull()) { return; }

	// cluster new-p8-214-port (round 5): with a frameSpan the caller passed the visible window as
	// sampleRect, so one column stands for the window's frames over its width, and the window's
	// frames are offset by frameOffset. Without it the columns are of the whole rect. The window
	// span arrives wide (frameSpan, in buffer frames): the float sampleStart/sampleEnd collapse at
	// 2.1e9 scale, where sampleEnd - sampleStart rounds to ~0, so the windowed path never reads
	// them - not for the target width, not for the column bounds.
	const bool windowed = parameters.frameSpan > 0;
	float sampleRange = 1.0f;
	if (!windowed)
	{
		sampleRange = parameters.sampleEnd - parameters.sampleStart;
		if (sampleRange <= 0.0f || sampleRange > 1.0f) { return; }
	}
	const int targetThumbnailWidth = windowed
		? static_cast<int>(std::clamp<double>(
			std::ceil(static_cast<double>(sampleRect.width()) * static_cast<double>(std::max<size_t>(1, m_buffer->size()))
				/ static_cast<double>(parameters.frameSpan)),
			1.0, static_cast<double>(std::numeric_limits<int>::max())))
		: static_cast<int>(sampleRect.width() / sampleRange);
	const double framesPerColumn = windowed
		? static_cast<double>(parameters.frameSpan) / std::max(1, sampleRect.width())
		: static_cast<double>(m_buffer->size()) / std::max(1, targetThumbnailWidth);
	const auto finerThumbnail = std::find_if(m_thumbnailCache->rbegin(), m_thumbnailCache->rend(),
		[&](const auto& thumbnail) { return thumbnail.width() >= targetThumbnailWidth; });

	const auto useOriginalBuffer = finerThumbnail == m_thumbnailCache->rend();
	const auto drawOriginalBuffer = static_cast<size_t>(targetThumbnailWidth) == m_buffer->size();

	painter.save();
	painter.setRenderHint(QPainter::Antialiasing, true);

	const auto thumbnailBeginForward = std::max<int>(renderRect.x() - sampleRect.x(), parameters.sampleStart * targetThumbnailWidth);
	const auto thumbnailEndForward = std::max<int>(renderRect.x() + renderRect.width() - sampleRect.x(), parameters.sampleEnd * targetThumbnailWidth);
	const int thumbnailBegin = windowed ? 0
		: (parameters.reversed ? targetThumbnailWidth - thumbnailBeginForward - 1 : thumbnailBeginForward);
	const int thumbnailEnd = windowed ? renderRect.width()
		: (parameters.reversed ? targetThumbnailWidth - thumbnailEndForward : thumbnailEndForward);
	const auto advanceThumbnailBy = parameters.reversed ? -1 : 1;

	const auto finerThumbnailWidth = useOriginalBuffer ? m_buffer->size() : finerThumbnail->width();
	const auto finerThumbnailScaleFactor = windowed
		? 0.0  // unused on the windowed path below; the frame index is computed from framesPerColumn
		: static_cast<double>(finerThumbnailWidth) / targetThumbnailWidth;
	const auto yScale = renderRect.height() / 2 * parameters.amplification;
	const auto ink = columnInk(painter.pen(), parameters.envelopeOutline);

	/*! Q050-125: the clip's effective gain at a drawn column, as a SIGNED multiplier. No gainAt is
	 *  the raw waveform (the browser preview, the sample editor and every caller before this one), so
	 *  their draws are bit for bit what they were. The curve is sampled at the column's own position
	 *  across the sample rect - the axis the clip draws its gain envelope on - so the drawn amplitude
	 *  follows the envelope, the clip gain, the fades and the polarity together. */
	const auto gainAtX = [&parameters, &sampleRect](int x) {
		if (!parameters.gainAt) { return 1.0f; }
		const auto width = static_cast<float>(std::max(1, sampleRect.width()));
		return parameters.gainAt(std::clamp(static_cast<float>(x - sampleRect.x()) / width, 0.0f, 1.0f));
	};

	for (auto x = renderRect.x(), i = thumbnailBegin; x < renderRect.x() + renderRect.width() && i != thumbnailEnd;
		++x, i += advanceThumbnailBy)
	{
		const float columnGain = gainAtX(x);
		if (windowed)
		{
			// cluster new-p8-214-port (round 5): the windowed path. The pixel column's frame is
			// frameOffset + (column offset from the window's left) * framesPerColumn, in wide
			// arithmetic. Thumbnails are built over the flat interleaved float buffer (see the
			// constructor: size() * DEFAULT_CHANNELS), so a frame index scales by that factor
			// into the finer thumbnail or the flat buffer, clamped in between so a wide offset
			// never narrows into an int index.
			const qint64 columnFrame = parameters.frameOffset
				+ static_cast<qint64>(std::llround(static_cast<double>(x - sampleRect.x()) * framesPerColumn));
			const qint64 flatSize = static_cast<qint64>(m_buffer->size()) * DEFAULT_CHANNELS;
			const qint64 flatBegin = std::clamp<qint64>(columnFrame * DEFAULT_CHANNELS, 0, flatSize - 1);
			const qint64 flatEnd = std::clamp<qint64>(flatBegin + std::max<qint64>(1, static_cast<qint64>(std::llround(framesPerColumn)) * DEFAULT_CHANNELS), 0, flatSize - 1);
			auto minPeak = 0.f;
			auto maxPeak = 0.f;
			if (useOriginalBuffer)
			{
				const auto flatBuffer = m_buffer->data()->data();
				const auto [min, max] = std::minmax_element(flatBuffer + static_cast<size_t>(flatBegin), flatBuffer + static_cast<size_t>(flatEnd + 1));
				minPeak = *min;
				maxPeak = *max;
			}
			else
			{
				const double scale = static_cast<double>(finerThumbnailWidth) / std::max<qint64>(1, flatSize);
				const auto winBegin = std::clamp<size_t>(std::floor(static_cast<double>(flatBegin) * scale), 0, finerThumbnailWidth - 1);
				const auto winEnd = std::clamp<size_t>(std::ceil(static_cast<double>(flatEnd) * scale), 0, finerThumbnailWidth - 1);
				const auto beginAggregationAt = finerThumbnail->data() + winBegin;
				const auto endAggregationAt = finerThumbnail->data() + winEnd;
				const auto peak = std::accumulate(beginAggregationAt, endAggregationAt, Thumbnail::Peak{});
				minPeak = peak.min;
				maxPeak = peak.max;
			}
			const auto yMin = renderRect.center().y() - minPeak * yScale * columnGain;
			const auto yMax = renderRect.center().y() - maxPeak * yScale * columnGain;
			drawPeakColumn(painter, ink, parameters.envelopeOutline, x, yMin, yMax);
			continue;
		}
		else if (useOriginalBuffer && drawOriginalBuffer)
		{
			const auto value = m_buffer->data()->data()[i];
			painter.drawPoint(x, renderRect.center().y() - value * yScale * columnGain);
			continue;
		}
		else
		{
			const auto beginIndex = std::clamp<size_t>(std::floor(i * finerThumbnailScaleFactor), 0, finerThumbnailWidth - 1);
			// The range is half-open, so the original-buffer end may reach the frame count: capping it at the last
			// index left the sample's final frame out of the last column.
			const auto endIndex = std::clamp<size_t>(std::ceil((i + 1) * finerThumbnailScaleFactor), 0,
				useOriginalBuffer ? finerThumbnailWidth : finerThumbnailWidth - 1);

			auto minPeak = 0.f;
			auto maxPeak = 0.f;

			if (useOriginalBuffer)
			{
				// The source is the original buffer: index it by frame so every channel of every frame is aggregated.
				const auto [min, max] = peakOfFrameRange(m_buffer->data(), beginIndex, endIndex);
				minPeak = min;
				maxPeak = max;
			}
			else
			{
				const auto beginAggregationAt = finerThumbnail->data() + beginIndex;
				const auto endAggregationAt = finerThumbnail->data() + endIndex;
				const auto peak = std::accumulate(beginAggregationAt, endAggregationAt, Thumbnail::Peak{});
				minPeak = peak.min;
				maxPeak = peak.max;
			}

			const auto yMin = renderRect.center().y() - minPeak * yScale * columnGain;
			const auto yMax = renderRect.center().y() - maxPeak * yScale * columnGain;
			drawPeakColumn(painter, ink, parameters.envelopeOutline, x, yMin, yMax);
		}
	}

	painter.restore();
}

} // namespace lmms::gui
