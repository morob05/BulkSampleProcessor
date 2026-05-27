/*
  ==============================================================================
	PatchConverter.h
	Converts between the live runtime engine state (NodePluginGraph +
	ParameterAutomationController + RenderOptions) and the pure-data
	PatchModel used for .bspatch serialisation.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "PatchModel.h"
#include "NodePluginGraph.h"
#include "ParameterAutomation.h"
#include "AudioFileRenderer.h"
#include "RenderTimeline.h"
#include "../UI/AutomationUIController.h"

//==============================================================================
class PatchConverter
{
public:
	//==========================================================================
	/**
		Snapshot the current runtime state into a PatchModel ready for
		serialisation.
	*/
	static PatchModel toPatchModel (const NodePluginGraph&   graph,
								AutomationUIController& automationUI,
								const RenderOptions&    renderOptions,
								TailPolicy              tailPolicy = TailPolicy::Hold);

	//==========================================================================
	/**
		Rebuild the engine from a PatchModel.

		Clears the existing graph, recreates all plugin nodes, restores plugin
		state + parameters, then reconnects all edges.

		Returns true on success.  On failure the graph is cleared and
		@p errorOut contains a description.

		IMPORTANT: nodes are created before connections, and plugin state is
		applied before parameter assignment, matching the required load order.
	*/
	static bool fromPatchModel (const PatchModel&               model,
								NodePluginGraph&                graph,
								AutomationUIController&         automationUI,
								RenderOptions&                  renderOptions,
								juce::AudioPluginFormatManager& formatManager,
								juce::KnownPluginList&          knownPlugins,
								juce::String&                   errorOut,
								TailPolicy*                     tailPolicyOut = nullptr);

	//==========================================================================
	/**
		Converts a RenderOptions struct to a RenderSettingsModel.
	*/
	static RenderSettingsModel renderOptionsToModel (const RenderOptions& opts);

	/**
		Converts a RenderSettingsModel back to a RenderOptions struct.
		The outputDirectory file path is reconstructed from the stored string.
	*/
	static RenderOptions renderOptionsFromModel (const RenderSettingsModel& m);
};
