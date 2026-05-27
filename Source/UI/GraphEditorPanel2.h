/*
  ==============================================================================
	GraphEditorPanel2.h
	Simplified graph editor for NodePluginGraph.

	Supports:
	  - draggable nodes
	  - click-drag from output pin to input pin to create connections
	  - curved wires (cubic bezier)
	  - delete selected connection (backspace / delete key)
	  - double-click node to open plugin editor
	  - flat dark UI

	Phase 1 constraints: stereo only, 2 input / 2 output pins per node.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "../Engine/NodePluginGraph.h"

//==============================================================================
class GraphEditorPanel2 : public juce::Component,
						  public NodePluginGraph::Listener,
						  private juce::Timer
{
public:
	//==========================================================================
	GraphEditorPanel2 (NodePluginGraph&           graph,
					   juce::AudioPluginFormatManager& formatManager,
					   juce::KnownPluginList&          knownPlugins);
	~GraphEditorPanel2() override;

	//==========================================================================
	// Component
	void paint   (juce::Graphics&) override;
	void resized () override;
	void mouseDown  (const juce::MouseEvent&) override;
	void mouseDrag  (const juce::MouseEvent&) override;
	void mouseUp    (const juce::MouseEvent&) override;
	void mouseDoubleClick (const juce::MouseEvent&) override;
	bool keyPressed (const juce::KeyPress&) override;

	//==========================================================================
	// NodePluginGraph::Listener
	void graphChanged() override;

	//==========================================================================
	/** Set this callback to handle opening a plugin editor window.
		Called on double-click of a plugin node.
		Receives the AudioProcessorGraph Node pointer. */
	std::function<void (juce::AudioProcessorGraph::Node*)> onOpenPluginEditor;

	/** Show a popup to add a plugin to the graph at the given position. */
	void showAddPluginMenu (juce::Point<float> position);

private:
	//==========================================================================
	static constexpr int   kNodeW     = 160;
	static constexpr int   kNodeH     = 90;
	static constexpr int   kPinR      = 7;   // pin hit-test radius
	static constexpr int   kPinRow    = 34;  // y offset for first pin row (below 26px title)

	//==========================================================================
	struct PinLocation
	{
		juce::AudioProcessorGraph::NodeID nodeID {};
		int  channel   = 0;
		bool isOutput  = false; // true = right-side output pin
		juce::Point<float> centre;
	};

	struct NodeRect
	{
		juce::AudioProcessorGraph::NodeID nodeID {};
		juce::Rectangle<float> bounds;
	};

	//==========================================================================
	NodePluginGraph&                graph;
	juce::AudioPluginFormatManager& formatManager;
	juce::KnownPluginList&          knownPlugins;

	// Layout cache rebuilt on graphChanged()
	std::vector<NodeRect>    nodeRects;
	std::vector<PinLocation> pins;

	// Drag state
	bool                draggingNode     = false;
	juce::AudioProcessorGraph::NodeID dragNodeID {};
	juce::Point<float>  dragOffset;

	// Wire drag state
	bool               draggingWire     = false;
	PinLocation        wireSrcPin;
	juce::Point<float> wireDragEnd;

	// Selection
	bool               connectionSelected = false;
	GraphConnection    selectedConnection;

	//==========================================================================
	void rebuildLayout();

	juce::Rectangle<float> rectForNode (juce::AudioProcessorGraph::NodeID) const;
	const PinLocation*     pinAt       (juce::Point<float>) const;
	bool hitTestConnection (juce::Point<float> pos, GraphConnection& outConn) const;

	void drawNode       (juce::Graphics&, const NodeRect&, bool isIONode) const;
	void drawConnection (juce::Graphics&, const GraphConnection&, bool selected) const;
	juce::Path makeCurvedWire (juce::Point<float> from, juce::Point<float> to) const;

	juce::Point<float> outputPinPos (const juce::Rectangle<float>& nodeRect, int channel) const;
	juce::Point<float> inputPinPos  (const juce::Rectangle<float>& nodeRect, int channel) const;

	juce::String nameForNode (juce::AudioProcessorGraph::NodeID) const;
	bool isIONode (juce::AudioProcessorGraph::NodeID) const;

	void openPluginWindow (juce::AudioProcessorGraph::NodeID);

	/** Show per-wire context menu. */
	void showWireContextMenu (const GraphConnection& conn, juce::Point<float> screenPos);

	void timerCallback() override { repaint(); }

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GraphEditorPanel2)
};
