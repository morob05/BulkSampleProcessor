/*
  ==============================================================================
	RenderTimeline.h

	Shared time abstraction used by both the offline renderer and the real-time
	preview engine.  All automation evaluation is expressed in terms of a single
	normalised coordinate:

		t < 0         — pre-roll (clamped away before evaluation)
		0.0 … 1.0     — input file / source region
		t > 1.0       — tail region (reverb / delay decay)

	The timeline is created once per render job (offline) or updated every block
	(preview) and passed into ParameterAutomationController.

	TailPolicy controls what automation does when t > 1.0.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include <limits>

//==============================================================================
/** What automation does when the playhead passes the end of the input file. */
enum class TailPolicy
{
	Hold,   ///< (default) Freeze the last in-range value — parameters stay put.
	Extend  ///< Evaluate the curve normally for t > 1.0, using any points placed
			///< in the tail region by the user.
};

inline juce::String tailPolicyToString (TailPolicy p)
{
	return (p == TailPolicy::Extend) ? "Extend" : "Hold";
}

inline TailPolicy tailPolicyFromString (const juce::String& s)
{
	return (s == "Extend") ? TailPolicy::Extend : TailPolicy::Hold;
}

//==============================================================================
/**
	Immutable snapshot of the render timeline for one processing block.

	Create one instance per render job, then call normalisedPositionForSample()
	each block to get the t value to pass to automation evaluation.
*/
struct RenderTimeline
{
	//==========================================================================
	/** Number of samples in the source file (the 0..1 input region). */
	int64_t inputSamples  = 0;

	/** inputSamples + expected tail samples (or INT64_MAX for open-ended preview).
		Used only to scale t in the tail region when tailPolicy == Extend. */
	int64_t totalSamples  = 0;

	/** Current tail policy. */
	TailPolicy tailPolicy = TailPolicy::Hold;

	//==========================================================================
	/** Convenience factory for offline rendering.
		@param inputLen      Source file length in samples.
		@param tailLen       Maximum tail extension in samples (from RenderOptions).
		@param policy        How to handle automation when t > 1.0.
	*/
	static RenderTimeline forOfflineRender (int64_t inputLen,
											int64_t tailLen,
											TailPolicy policy = TailPolicy::Hold)
	{
		RenderTimeline tl;
		tl.inputSamples  = juce::jmax ((int64_t) 1, inputLen);
		tl.totalSamples  = tl.inputSamples + juce::jmax ((int64_t) 0, tailLen);
		tl.tailPolicy    = policy;
		return tl;
	}

	/** Factory for real-time preview where the tail length is open-ended.
		@param inputLen      Source file length in samples (0 if unknown / live).
	*/
	static RenderTimeline forPreview (int64_t inputLen,
									  TailPolicy policy = TailPolicy::Hold)
	{
		RenderTimeline tl;
		tl.inputSamples  = juce::jmax ((int64_t) 1, inputLen);
		tl.totalSamples  = (std::numeric_limits<int64_t>::max)(); // open-ended
		tl.tailPolicy    = policy;
		return tl;
	}

	//==========================================================================
	/** Maps a sample position within the full timeline to a normalised t value.

		During the input region (samplePos < inputSamples):
			t = samplePos / inputSamples          → 0.0 … 1.0

		During the tail region (samplePos >= inputSamples):
			If Hold:   t = 1.0  (clamped — automation evaluate() will hold last value)
			If Extend: t = 1.0 + tailOffset / inputSamples
					   (tail grows proportionally to the input length, giving a
						natural scale for placing tail-region curve points)
	*/
	double normalisedPositionForSample (int64_t samplePos) const noexcept
	{
		if (samplePos <= 0)
			return 0.0;

		if (samplePos < inputSamples)
			return (double) samplePos / (double) inputSamples;

		// Tail region
		if (tailPolicy == TailPolicy::Hold)
			return 1.0;

		// Extend: t > 1.0, scaled so 1 full input-length of tail = t 2.0
		int64_t tailOffset = samplePos - inputSamples;
		return 1.0 + (double) tailOffset / (double) inputSamples;
	}

	/** Returns true if the sample position is past the end of the input file. */
	bool isInTailRegion (int64_t samplePos) const noexcept
	{
		return samplePos >= inputSamples;
	}
};
