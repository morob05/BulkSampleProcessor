/*
  ==============================================================================
	GraphNode.h
	Metadata for a single node in the NodePluginGraph.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>

//==============================================================================
/**
	Describes one node in the audio processing graph.
	The graph owns the AudioPluginInstance; this struct holds metadata
	used by the UI and serialisation layer.
*/
struct GraphNode
{
	/** The JUCE graph node ID assigned when the node was added. */
	juce::AudioProcessorGraph::NodeID nodeID {};

	/** The plugin instance (owned by the AudioProcessorGraph, not this struct). */
	juce::AudioPluginInstance* plugin = nullptr;

	/** Visual position for the graph editor. */
	juce::Point<float> editorPosition { 0.0f, 0.0f };

	/** Human-readable label shown in the node box. */
	juce::String displayName;

	/** The description used to identify/reload this plugin. */
	juce::PluginDescription description;

	/** Saved plugin state bytes for preset round-trips. */
	juce::MemoryBlock savedState;

	//==========================================================================
	std::unique_ptr<juce::XmlElement> createXml() const
	{
		auto xml = std::make_unique<juce::XmlElement> ("Node");
		xml->setAttribute ("id",          (int) nodeID.uid);
		xml->setAttribute ("displayName", displayName);
		xml->setAttribute ("x",           (double) editorPosition.x);
		xml->setAttribute ("y",           (double) editorPosition.y);

		xml->addChildElement (description.createXml().release());

		if (savedState.getSize() > 0)
		{
			auto* stEl = xml->createNewChildElement ("State");
			stEl->addTextElement (savedState.toBase64Encoding());
		}

		return xml;
	}

	static GraphNode fromXml (const juce::XmlElement& xml)
	{
		GraphNode n;
		n.nodeID.uid     = (juce::uint32) xml.getIntAttribute ("id");
		n.displayName    = xml.getStringAttribute ("displayName");
		n.editorPosition = { (float) xml.getDoubleAttribute ("x"),
							  (float) xml.getDoubleAttribute ("y") };

		if (auto* d = xml.getChildByName ("PLUGIN"))
			n.description.loadFromXml (*d);

		if (auto* stEl = xml.getChildByName ("State"))
			if (auto* txt = stEl->getFirstChildElement())
				n.savedState.fromBase64Encoding (txt->getText());

		return n;
	}
};
