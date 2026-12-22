// SPDX-License-Identifier: BSD-2-Clause

// This code is part of the sfizz library and is licensed under a BSD 2-clause
// license. You should have receive a LICENSE.md file along with the code.
// If not, contact the sfizz maintainers at https://github.com/sfztools/sfizz

/*
   Note(jpc): implementation status

- [ ] egN_points (purpose unknown)
- [x] egN_timeX
- [x] egN_timeX_onccY
- [x] egN_levelX
- [x] egN_levelX_onccY
- [x] egN_shapeX
- [ ] egN_shapeX_onccY
- [x] egN_sustain
- [ ] egN_dynamic
- [ ] egN_loop
- [ ] egN_loop_shape
- [ ] egN_loop_count
*/

#include "FlexEnvelope.h"
#include "FlexEGDescription.h"
#include "Curve.h"
#include "MidiState.h"
#include "Resources.h"
#include "Config.h"
#include "SIMDHelpers.h"
#include <absl/types/optional.h>

namespace sfz {

struct FlexEnvelope::Impl {
    const Resources* resources_ { nullptr };
    const FlexEGDescription* desc_ { nullptr };
    float samplePeriod_ { 1.0 / config::defaultSampleRate };
    size_t delayFramesLeft_ { 0 };

    //
    float stageSourceLevel_ { 0.0 };
    float stageTargetLevel_ { 0.0 };
    float stageTime_ { 0.0 };
    bool stageSustained_ { false };
    const Curve* stageCurve_ { nullptr };

    //
    unsigned currentStageNumber_ { 0 };
    float currentLevel_ { 0.0 };
    float currentTime_ { 0.0 };
    absl::optional<size_t> currentFramesUntilRelease_ { absl::nullopt };
    absl::optional<size_t> currentFramesUntilCancel_ { absl::nullopt };
    bool isReleased_ { false };
    bool freeRunning_ { false };

    //
    void process(absl::Span<float> out);
    bool advanceToStage(unsigned stageNumber);
    bool advanceToNextStage();
    void applyCancelRelease();
    void updateCurrentTimeAndLevel(int delay = 0);
};

FlexEnvelope::FlexEnvelope(Resources &resources)
    : impl_(new Impl)
{
    Impl& impl = *impl_;
    impl.resources_ = &resources;
}

FlexEnvelope::~FlexEnvelope()
{
}

void FlexEnvelope::setSampleRate(double sampleRate)
{
    Impl& impl = *impl_;
    impl.samplePeriod_ = 1.0 / sampleRate;
}

void FlexEnvelope::configure(const FlexEGDescription* desc)
{
    Impl& impl = *impl_;
    impl.desc_ = desc;

    //
    impl.freeRunning_ = false;
    impl.isReleased_ = false;
    impl.currentFramesUntilRelease_ = absl::nullopt;
    impl.currentFramesUntilCancel_ = absl::nullopt;

    //
    impl.currentStageNumber_ = 0;
    impl.currentLevel_ = 0.0;
    impl.currentTime_ = 0.0;
}

void FlexEnvelope::start(unsigned triggerDelay)
{
    Impl& impl = *impl_;
    impl.delayFramesLeft_ = triggerDelay;
    // A fresh trigger supersedes any pending release/cancel of the previous note
    // (configure() already cleared isReleased_ on the source-init path).
    impl.isReleased_ = false;
    impl.currentFramesUntilRelease_ = absl::nullopt;
    impl.currentFramesUntilCancel_ = absl::nullopt;
    impl.advanceToStage(0);
}

void FlexEnvelope::setFreeRunning(bool freeRunning)
{
    Impl& impl = *impl_;
    impl.freeRunning_ = freeRunning;
}

void FlexEnvelope::release(unsigned releaseDelay)
{
    Impl& impl = *impl_;
    // Keep any pending cancel timer: process() executes whichever event falls earlier.
    impl.currentFramesUntilRelease_ = releaseDelay;
}

void FlexEnvelope::cancelRelease(unsigned delay)
{
    Impl& impl = *impl_;

    if (delay == 0) {
        // An immediate cancel discards any earlier scheduled cancel.
        impl.currentFramesUntilCancel_ = absl::nullopt;
        if (impl.currentFramesUntilRelease_ || impl.isReleased_)
            impl.applyCancelRelease();
        return;
    }

    if (!impl.currentFramesUntilRelease_ && !impl.isReleased_)
        return;

    // Take effect at the requested frame inside process(), mirroring releaseDelay.
    impl.currentFramesUntilCancel_ = delay;
}

void FlexEnvelope::Impl::applyCancelRelease()
{
    // Cancel any future release; if already released also return to sustain.
    currentFramesUntilRelease_ = absl::nullopt;

    if (!isReleased_)
        return;

    isReleased_ = false;
    advanceToStage(desc_->sustain);
    stageTargetLevel_ = currentLevel_;
}

unsigned FlexEnvelope::getRemainingDelay() const noexcept
{
    const Impl& impl = *impl_;
    return static_cast<unsigned>(impl.delayFramesLeft_);
}

bool FlexEnvelope::isReleased() const noexcept
{
    const Impl& impl = *impl_;
    return impl.isReleased_;
}

bool FlexEnvelope::isFinished() const noexcept
{
    const Impl& impl = *impl_;
    const FlexEGDescription& desc = *impl.desc_;
    return impl.currentStageNumber_ >= desc.points.size();
}

void FlexEnvelope::process(absl::Span<float> out)
{
    Impl& impl = *impl_;
    if (impl.desc_->dynamic) {
        int processed = 0;
        int remaining = static_cast<int>(out.size());
        while(remaining > 0) {
            impl.updateCurrentTimeAndLevel(processed);
            int chunkSize = min(config::processChunkSize, remaining);
            impl.process(out.subspan(processed, chunkSize));
            processed += chunkSize;
            remaining -= chunkSize;
        }
    } else {
        impl.process(out);
    }
}

void FlexEnvelope::Impl::process(absl::Span<float> out)
{
    const FlexEGDescription& desc = *desc_;
    size_t numFrames = out.size();
    const float samplePeriod = samplePeriod_;

    // Skip the initial delay, for frame-accurate trigger
    size_t skipFrames = std::min(numFrames, delayFramesLeft_);
    if (skipFrames > 0) {
        delayFramesLeft_ -= skipFrames;
        fill(absl::MakeSpan(out.data(), skipFrames), 0.0f);
        out.remove_prefix(skipFrames);
        numFrames -= skipFrames;
    }

    // Envelope finished?
    if (currentStageNumber_ >= desc.points.size()) {
        fill(out, 0.0f);
        return;
    }

    size_t frameIndex = 0;

    while (frameIndex < numFrames) {
        // Check for a scheduled cancel first: at a tie it prevents the release,
        // after the release point it returns the envelope to sustain.
        if (currentFramesUntilCancel_ && *currentFramesUntilCancel_ == 0) {
            currentFramesUntilCancel_ = absl::nullopt;
            applyCancelRelease();
        }

        // Check for release
        if (currentFramesUntilRelease_ && *currentFramesUntilRelease_ == 0) {
            isReleased_ = true;
            currentFramesUntilRelease_ = absl::nullopt;
        }

        // Perform stage transitions
        if (isReleased_) {
            // on release, fast forward past the sustain stage
            const unsigned sustainStage = desc.sustain;
            while (currentStageNumber_ <= sustainStage) {
                if (!advanceToNextStage()) {
                    out.remove_prefix(frameIndex);
                    fill(out, 0.0f);
                    return;
                }
            }
        }
        while ((!stageSustained_ || freeRunning_) && currentTime_ >= stageTime_) {
            // advance through completed timed stages
            ASSERT(isReleased_ || !stageSustained_ || freeRunning_);
            if (stageTime_ == 0) {
                // if stage is of zero duration, immediate transition to level
                currentLevel_ = stageTargetLevel_;
            }
            if (!advanceToNextStage()) {
                out.remove_prefix(frameIndex);
                fill(out, 0.0f);
                return;
            }
        }

        // Process without going past the release or cancel point, if there is one
        size_t maxFrameIndex = numFrames;
        if (currentFramesUntilRelease_)
            maxFrameIndex = std::min(maxFrameIndex, frameIndex + *currentFramesUntilRelease_);
        if (currentFramesUntilCancel_)
            maxFrameIndex = std::min(maxFrameIndex, frameIndex + *currentFramesUntilCancel_);

        // Process the current stage
        float time = currentTime_;
        float level = currentLevel_;
        const float stageEndTime = stageTime_;
        const float sourceLevel = stageSourceLevel_;
        const float targetLevel = stageTargetLevel_;
        const bool sustained = stageSustained_;
        const Curve& curve = *stageCurve_;
        size_t framesDone = 0;
        while ((time < stageEndTime || sustained) && frameIndex < maxFrameIndex) {
            time += samplePeriod;
            if (stageEndTime == 0.0f) {
                // a sustained stage of zero duration jumps to its target, as the timed stages do above
                level = targetLevel;
            } else {
                float x = time * (1.0f / stageEndTime);
                float c = curve.evalNormalized(x);
                level = sourceLevel + c * (targetLevel - sourceLevel);
            }
            out[frameIndex++] = level;
            ++framesDone;
        }
        currentLevel_ = level;

        // Update the counters to release and cancel
        if (currentFramesUntilRelease_)
            *currentFramesUntilRelease_ -= framesDone;
        if (currentFramesUntilCancel_)
            *currentFramesUntilCancel_ -= framesDone;

        currentTime_ = time;
    }
}

bool FlexEnvelope::Impl::advanceToStage(unsigned stageNumber)
{
    const FlexEGDescription& desc = *desc_;
    currentStageNumber_ = stageNumber;

    if (stageNumber >= desc.points.size())
        return false;

    const FlexEGPoint& point = desc.points[stageNumber];
    stageSourceLevel_ = currentLevel_;
    currentTime_ = 0.0f;
    updateCurrentTimeAndLevel();
    stageSustained_ = int(stageNumber) == desc.sustain;
    stageCurve_ = &point.curve();

    return true;
};

bool FlexEnvelope::Impl::advanceToNextStage()
{
    return advanceToStage(currentStageNumber_ + 1);
}

void FlexEnvelope::Impl::updateCurrentTimeAndLevel(int delay)
{
    const FlexEGDescription& desc = *desc_;
    if (currentStageNumber_ >= desc.points.size())
        return;

    const FlexEGPoint& point = desc.points[currentStageNumber_];
    const MidiState& midiState = resources_->getMidiState();
    stageTargetLevel_ = point.getLevel(midiState, delay);
    stageTime_ = point.getTime(midiState, delay);
}

} // namespace sfz
