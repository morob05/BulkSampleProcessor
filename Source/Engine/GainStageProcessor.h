/*
  ==============================================================================
	GainStageProcessor.h

	INTERNAL graph utility node — wire gain staging as a first-class DSP element.

	LOGICAL vs PHYSICAL GRAPH
	-------------------------
	The user edits a LOGICAL graph of plugin nodes connected by wires.
	NodePluginGraph executes a PHYSICAL graph (the underlying juce::AudioProcessorGraph)
	which may contain additional invisible utility nodes that implement internal DSP.

	GainStageProcessor is one such utility node.  When a logical wire has an
	active GainStagingProfile, NodePluginGraph inserts a GainStageProcessor
	between the source and destination nodes in the physical graph:

		LOGICAL:   SourceNode ──────────────────────────► DestNode
		PHYSICAL:  SourceNode ──► GainStageProcessor ──► DestNode

	Each GainStageProcessor handles both L and R channels of a stereo wire pair
	via two owned WireGainStager instances.

	INVARIANTS (enforced by NodePluginGraph::rebuildGainStageNode)
	--------------------------------------------------------------
	  A) Each logical src→dst pair has AT MOST one GainStageProcessor.
	  B) Removing a logical wire removes the associated internal node.
	  C) Disabling gain staging restores the direct src→dst physical connection.
	  D) Stereo pair updates do not duplicate internal nodes.
	  E) Repeated enable/disable cycles do not leak physical graph nodes.
	  F) getConnections() never exposes internal GainStageProcessor connections.

	APPLY POSITION
	--------------
	GainStagingApplyPosition::PrePlugin and ::PostPlugin are modelled in
	GainStagingProfile and preserved in serialization for future use.
	CURRENT BEHAVIOR: both modes insert the GainStageProcessor before the
	destination node (i.e., PrePlugin semantics for both).  PostPlugin insertion
	(after the source node, with fan-out management) is not yet implemented.
	TODO: implement true PostPlugin topology when fan-out semantics are resolved.

	LIFECYCLE
	---------
	  - Created and owned by NodePluginGraph (via juce::AudioProcessorGraph node)
	  - Never exposed in the public node registry
	  - Never shown in any editor (createEditor returns nullptr)
	  - Never serialized directly; reconstructed from WireMetadata on patch load
	  - Prepared / released / reset alongside the rest of the physical graph

	FUTURE EXTENSIBILITY
	--------------------
	GainStageProcessor is the first concrete implementation of the internal
	utility-node pattern.  Future examples may include MeterProcessor,
	MidSideProcessor, OversamplingProcessor, etc.  NodePluginGraph's
	logical/physical split is designed to accommodate these without changing
	the public graph API.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "WireGainStager.h"
#include "../BulkLogger.h"

//==============================================================================
class GainStageProcessor final : public juce::AudioProcessor
{
public:
	//==========================================================================
	explicit GainStageProcessor (const GainStagingProfile& profile)
		: juce::AudioProcessor (BusesProperties()
			.withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
			.withOutput ("Output", juce::AudioChannelSet::stereo(), true))
	{
		setProfile (profile);
	}

	~GainStageProcessor() override = default;

	//==========================================================================
	/** Update the gain staging profile and re-prepare stagers if running. */
	void setProfile (const GainStagingProfile& newProfile)
	{
		profile_ = newProfile;
		if (isPrepared_)
		{
			for (auto& s : stagers_)
				s.prepare (profile_, sampleRate_);
			BULK_LOG ("GainStageProcessor: profile updated mode="
					  + gainStagingModeToString (profile_.mode));
		}
	}

	const GainStagingProfile& getProfile() const noexcept { return profile_; }

	/** Supply the full-file pre-measured RMS for RMSNormalize mode. */
	void setPreMeasuredRms (float rmsLinear)
	{
		for (auto& s : stagers_)
			s.setPreMeasuredRms (rmsLinear);
	}

	//==========================================================================
	void prepareToPlay (double sampleRate, int samplesPerBlock) override
	{
		sampleRate_ = sampleRate;
		isPrepared_ = true;

		for (auto& s : stagers_)
			s.prepare (profile_, sampleRate);

		BULK_LOG ("GainStageProcessor::prepareToPlay SR=" + juce::String (sampleRate)
				  + " mode=" + gainStagingModeToString (profile_.mode)
				  + " target=" + juce::String (profile_.targetLevelDb, 1) + " dB");
	}

	void releaseResources() override
	{
		isPrepared_ = false;
	}

	void reset() override
	{
		if (isPrepared_)
			for (auto& s : stagers_)
				s.prepare (profile_, sampleRate_);
	}

	void processBlock (juce::AudioBuffer<float>& buffer,
					   juce::MidiBuffer& /*midi*/) override
	{
		if (! profile_.isActive()) return;

		const int numChannels = buffer.getNumChannels();
		const int numSamples  = buffer.getNumSamples();

		// Each channel has its own stager instance.
		// For Linked stereo mode they share the same smoothed target value.
		for (int ch = 0; ch < numChannels && ch < (int) stagers_.size(); ++ch)
		{
			// Create a single-channel view so the stager only touches this ch
			float* data = buffer.getWritePointer (ch);
			juce::AudioBuffer<float> chanView (&data, 1, numSamples);
			stagers_[ch].processBlock (chanView, 0, numSamples);
		}
	}

	//==========================================================================
	// AudioProcessor boilerplate
	const juce::String getName() const override { return "GainStageProcessor"; }
	bool   acceptsMidi()               const override { return false; }
	bool   producesMidi()              const override { return false; }
	bool   isMidiEffect()              const override { return false; }
	double getTailLengthSeconds()      const override { return 0.0; }
	int    getNumPrograms()            override { return 1; }
	int    getCurrentProgram()         override { return 0; }
	void   setCurrentProgram (int)           override {}
	const juce::String getProgramName (int)  override { return {}; }
	void   changeProgramName (int, const juce::String&) override {}
	void   getStateInformation (juce::MemoryBlock&)     override {}
	void   setStateInformation (const void*, int)       override {}

	bool isBusesLayoutSupported (const BusesLayout& layouts) const override
	{
		// Only stereo in/out supported
		if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo()) return false;
		if (layouts.getMainInputChannelSet()  != juce::AudioChannelSet::stereo()) return false;
		return true;
	}

	juce::AudioProcessorEditor* createEditor() override { return nullptr; }
	bool hasEditor()                           const override { return false; }

private:
	//==========================================================================
	GainStagingProfile profile_;
	double             sampleRate_  = 44100.0;
	bool               isPrepared_  = false;

	// Two stager instances: index 0 = L, index 1 = R
	std::array<WireGainStager, 2> stagers_;

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GainStageProcessor)
};
