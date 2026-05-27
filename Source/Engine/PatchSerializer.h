/*
  ==============================================================================
	PatchSerializer.h
	Converts PatchModel <-> UTF-8 JSON for the .bspatch file format.

	Uses juce::JSON so no external dependency is required.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "PatchModel.h"

//==============================================================================
/**
	Serialises / deserialises a PatchModel to/from a JSON string.

	The produced JSON is the exact content written to a .bspatch file.
*/
class PatchSerializer
{
public:
	//==========================================================================
	/** Converts a PatchModel to a pretty-printed JSON string. */
	static juce::String serialize (const PatchModel& model);

	/**
		Parses a JSON string and returns the decoded PatchModel.
		Throws nothing — on any failure the returned model has version == -1
		and @p errorOut is filled with a human-readable description.
	*/
	static PatchModel deserialize (const juce::String& json,
								   juce::String& errorOut);

private:
	//==========================================================================
	// ---- write helpers ----
	static juce::var writeRenderSettings (const RenderSettingsModel& r);
	static juce::var writeDescriptor     (const PluginDescriptorModel& d);
	static juce::var writeAutomation     (const AutomationModel& a);
	static juce::var writeNode           (const NodeModel& n);
	static juce::var writeConnection     (const ConnectionModel& c);

	// ---- read helpers ----
	static RenderSettingsModel  readRenderSettings (const juce::var& v);
	static PluginDescriptorModel readDescriptor    (const juce::var& v);
	static AutomationModel      readAutomation     (const juce::var& v);
	static NodeModel            readNode           (const juce::var& v);
	static ConnectionModel      readConnection     (const juce::var& v);
};
