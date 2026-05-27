/*
  ==============================================================================
	LinearPluginChain.h
	Adapts the existing PluginChain to the IProcessingGraph interface so that
	AudioFileRenderer and ChainAudioSource remain engine-agnostic.

	This is a non-owning wrapper: the PluginChain must outlive this adapter.
  ==============================================================================
*/

#pragma once

#include "IProcessingGraph.h"
#include "PluginChain.h"

//==============================================================================
/**
	Adapts PluginChain to IProcessingGraph.
	Does NOT own the chain; the caller retains ownership.
*/
class LinearPluginChain final : public IProcessingGraph
{
public:
	explicit LinearPluginChain (PluginChain& chainToAdapt)
		: chain (chainToAdapt) {}

	//==========================================================================
	void prepareToPlay (double sampleRate, int blockSize) override
	{
		chain.prepareToPlay (sampleRate, blockSize);
	}

	void releaseResources() override
	{
		chain.releaseResources();
	}

	void reset() override
	{
		chain.reset();
	}

	void processBlock (juce::AudioBuffer<float>& buffer,
					   juce::MidiBuffer&         midi) override
	{
		chain.processBlock (buffer, midi);
	}

	int getTotalLatencySamples() const override
	{
		return chain.getTotalLatencySamples();
	}

	double getMaxTailLengthSeconds() const override
	{
		return chain.getMaxTailLengthSeconds();
	}

	//==========================================================================
	/** Direct access to the underlying chain for parameter/automation use. */
	PluginChain& getChain() noexcept { return chain; }
	const PluginChain& getChain() const noexcept { return chain; }

private:
	PluginChain& chain;

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LinearPluginChain)
};
