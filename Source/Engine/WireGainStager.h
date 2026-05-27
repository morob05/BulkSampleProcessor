/*
  ==============================================================================
	WireGainStager.h

	Stateful per-wire gain staging DSP helper (single channel).

	OWNERSHIP AND USAGE
	-------------------
	WireGainStager is an internal DSP primitive.  It is owned exclusively by
	GainStageProcessor — never used directly by the renderer or preview path.

	GainStageProcessor owns two WireGainStager instances (L and R) and is
	itself injected as a hidden internal node inside NodePluginGraph's physical
	JUCE AudioProcessorGraph whenever a logical wire has an active
	GainStagingProfile.  The renderer and preview path interact only with the
	graph's processBlock() interface; they never touch WireGainStager directly.

	DESIGN GOALS
	------------
	  - Sample-accurate, deterministic — no randomness, no thread dependencies.
	  - Non-latency-adding — all modes are feed-forward or block-level.
	  - Offline rendering uses a two-pass RMS measurement so the gain is fixed
		before playback starts.  AudioFileRenderer feeds the pre-measured RMS
		into GainStageProcessor::setPreMeasuredRms(), which forwards it here.
	  - For block-level (live preview) modes the gain adapts per block using a
		first-order smoother.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "GraphConnection.h"

//==============================================================================
/**
	Block-level, stateful gain staging processor for a single audio wire.

	Call reset() before each render pass.
	Call processBlock() on each audio block in the signal path.
*/
class WireGainStager
{
public:
	//==========================================================================
	WireGainStager() = default;

	/** Prepare for a new render / stream — resets all smoothing state.
		@param profile   The gain staging configuration to use.
		@param sampleRate  Current sample rate (needed for smoother time constant).
	*/
	void prepare (const GainStagingProfile& profile, double sampleRate)
	{
		profile_     = profile;
		sampleRate_  = sampleRate;
		currentGain_ = 1.0f;
		smoothedGain_.reset (sampleRate, 0.050);  // 50 ms ramp
		smoothedGain_.setCurrentAndTargetValue (1.0f);
	}

	/** Call once with the full-file RMS (linear) measured in the pre-pass,
		so that RMSNormalize can set a fixed gain before the render starts.
		AudioFileRenderer computes this and passes it via
		GainStageProcessor::setPreMeasuredRms(), which forwards it here.
		Ignored for other modes.
		@param rmsLinear   Linear RMS value across the whole file.
	*/
	void setPreMeasuredRms (float rmsLinear)
	{
		if (profile_.mode != GainStagingMode::RMSNormalize) return;
		if (rmsLinear < 1e-9f) return; // silence — leave gain at 1

		float targetLinear = juce::Decibels::decibelsToGain (profile_.targetLevelDb);
		float fixedGain    = targetLinear / rmsLinear;

		// Apply any manual trim on top
		if (profile_.gainOffsetDb != 0.0f)
			fixedGain *= juce::Decibels::decibelsToGain (profile_.gainOffsetDb);

		currentGain_ = fixedGain;
		smoothedGain_.setCurrentAndTargetValue (fixedGain);
	}

	//==========================================================================
	/**
		Apply gain staging to a stereo block in-place.

		@param buffer   Audio buffer to process.  Modified in place.
		@param startSample  Sample offset within the buffer.
		@param numSamples   Number of samples to process.
	*/
	void processBlock (juce::AudioBuffer<float>& buffer, int startSample, int numSamples)
	{
		if (! profile_.isActive()) return;

		const int numChannels = buffer.getNumChannels();

		switch (profile_.mode)
		{
			case GainStagingMode::Off:
				break;

			case GainStagingMode::RMSNormalize:
				// In offline mode the gain was set via setPreMeasuredRms() (forwarded from
				// GainStageProcessor by AudioFileRenderer before the render loop starts).
				// In block-level (live preview) mode the smoothed gain adapts per block.
				applySmoothedGain (buffer, startSample, numSamples);
				break;

			case GainStagingMode::PeakNormalize:
			{
				float peak = 0.0f;
				for (int ch = 0; ch < numChannels; ++ch)
				{
					const auto* r = buffer.getReadPointer (ch, startSample);
					for (int i = 0; i < numSamples; ++i)
						peak = juce::jmax (peak, std::abs (r[i]));
				}
				if (peak > 1e-9f)
				{
					float target = juce::Decibels::decibelsToGain (profile_.targetLevelDb);
					float trim   = juce::Decibels::decibelsToGain (profile_.gainOffsetDb);
					smoothedGain_.setTargetValue ((target / peak) * trim);
				}
				applySmoothedGain (buffer, startSample, numSamples);
				break;
			}

			case GainStagingMode::SoftLimiter:
			{
				// Gentle soft-knee limiter: knee at targetLevelDb
				float knee = juce::Decibels::decibelsToGain (profile_.targetLevelDb);
				float trim = juce::Decibels::decibelsToGain (profile_.gainOffsetDb);
				for (int ch = 0; ch < numChannels; ++ch)
				{
					auto* w = buffer.getWritePointer (ch, startSample);
					for (int i = 0; i < numSamples; ++i)
					{
						float s = w[i] * trim;
						float a = std::abs (s);
						if (a > knee)
						{
							// Cubic soft-knee compression
							float excess = a - knee;
							float compressed = knee + excess / (1.0f + (excess / knee));
							w[i] = (s >= 0.0f ? 1.0f : -1.0f) * compressed;
						}
						else
						{
							w[i] = s;
						}
					}
				}
				break;
			}

			case GainStagingMode::FixedGain:
			{
				float g = juce::Decibels::decibelsToGain (profile_.gainOffsetDb);
				for (int ch = 0; ch < numChannels; ++ch)
					buffer.applyGain (ch, startSample, numSamples, g);
				break;
			}
		}
	}

	//==========================================================================
	/** Returns the current instantaneous gain multiplier (for metering / UI). */
	float getCurrentGainDb() const noexcept
	{
		return juce::Decibels::gainToDecibels (currentGain_);
	}

	const GainStagingProfile& getProfile() const noexcept { return profile_; }

private:
	//==========================================================================
	void applySmoothedGain (juce::AudioBuffer<float>& buffer, int startSample, int numSamples)
	{
		const int numChannels = buffer.getNumChannels();
		for (int i = 0; i < numSamples; ++i)
		{
			float g = smoothedGain_.getNextValue();
			currentGain_ = g;
			for (int ch = 0; ch < numChannels; ++ch)
				buffer.getWritePointer (ch, startSample)[i] *= g;
		}
	}

	GainStagingProfile                 profile_;
	double                             sampleRate_  = 44100.0;
	float                              currentGain_ = 1.0f;
	juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> smoothedGain_;
};
