/*
  ==============================================================================
	IProcessingGraph.h
	Abstract interface for an audio processing graph (or linear chain).
	Both LinearPluginChain and NodePluginGraph implement this so that
	AudioFileRenderer and ChainAudioSource are engine-agnostic.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>

//==============================================================================
/**
	Common interface for any audio processing graph used by the renderer
	and live-preview audio source.

	Phase 1 guarantees:
	  - stereo audio (2 channels) only
	  - offline DAG routing only
	  - no feedback loops
*/
class IProcessingGraph
{
public:
	virtual ~IProcessingGraph() = default;

	/** Prepare the graph for a render at the given sample rate and block size. */
	virtual void prepareToPlay (double sampleRate, int blockSize) = 0;

	/** Release all audio resources held by the graph. */
	virtual void releaseResources() = 0;

	/** Reset plugin state between files without tearing down the graph. */
	virtual void reset() = 0;

	/** Process one block in-place. Buffer must have at least 2 channels. */
	virtual void processBlock (juce::AudioBuffer<float>& buffer,
							   juce::MidiBuffer&         midi) = 0;

	/** Returns the total latency introduced by the graph in samples. */
	virtual int getTotalLatencySamples() const = 0;

	/** Returns the maximum tail length in seconds across all nodes. */
	virtual double getMaxTailLengthSeconds() const = 0;
};
