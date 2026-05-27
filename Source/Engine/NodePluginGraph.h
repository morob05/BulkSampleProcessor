/*
  ==============================================================================
	NodePluginGraph.h

	LOGICAL vs PHYSICAL GRAPH ARCHITECTURE
	---------------------------------------
	NodePluginGraph presents two distinct views of the processing topology:

	  LOGICAL GRAPH — what the user sees and edits
		- Plugin nodes added via addPlugin()
		- Wires added via addConnection() / addConnectionWithStereoPair()
		- Per-wire metadata via setWireMetadata()
		- Exposed by: getNodes(), getConnections(), getWireMetadata()
		- Serialized to/from .bspatch

	  PHYSICAL GRAPH — what the engine actually executes
		- The underlying juce::AudioProcessorGraph
		- May contain additional internal utility nodes not visible to the user
		- Current internal utility nodes: GainStageProcessor (one per logical
		  wire that has an active GainStagingProfile)
		- Internal nodes are: never in the public node registry, never
		  serialized, never shown in any editor, reconstructed from WireMetadata

	  This distinction is foundational to the engine architecture.  Any code
	  that works with NodePluginGraph must use the public logical API and must
	  not inspect the underlying processorGraph directly.

	INTERNAL DSP UTILITY NODES
	---------------------------
	When a logical wire A→B has an active GainStagingProfile, the physical
	topology becomes:

		A ──► GainStageProcessor ──► B

	NodePluginGraph maintains the gainStageNodes_ registry to track the mapping
	from logical connections to internal node IDs.  rebuildGainStageNode()
	is the single point of authority for inserting, updating, and removing
	these nodes.  All topology mutations suspend graph processing first.

	INVARIANTS (maintained by rebuildGainStageNode, verified by validateInternalGraph in DEBUG)
	  A) Each logical src→dst pair has at most one GainStageProcessor.
	  B) Removing a logical wire removes its associated internal node.
	  C) Disabling gain staging restores the direct src→dst connection.
	  D) Stereo pair updates do not duplicate internal nodes.
	  E) Repeated enable/disable cycles do not leak physical graph nodes.
	  F) getConnections() never exposes internal utility node connections.

	PHASE 1 CONSTRAINTS (still apply)
	  - Stereo audio only (2 channels)
	  - DAG only — no cycles / feedback
	  - Fixed Audio-Input and Audio-Output built-in nodes
  ==============================================================================
*/

#pragma once

#include "IProcessingGraph.h"
#include "GraphNode.h"
#include "GraphConnection.h"
#include "GainStageProcessor.h"
#include "../BulkLogger.h"
#include <map>

//==============================================================================
/**
	NodePluginGraph implements IProcessingGraph using juce::AudioProcessorGraph
	for scheduling, summing, and buffer propagation.

	Nodes are stereo (2 audio inputs + 2 audio outputs).
	The built-in Audio-Input and Audio-Output nodes are always present and
	cannot be removed by the user.
*/
class NodePluginGraph final : public IProcessingGraph
{
public:
	//==========================================================================
	NodePluginGraph();
	~NodePluginGraph() override;

	//==========================================================================
	// IProcessingGraph
	void prepareToPlay (double sampleRate, int blockSize) override;
	void releaseResources() override;
	void reset() override;
	void processBlock (juce::AudioBuffer<float>& buffer,
					   juce::MidiBuffer&         midi) override;
	int    getTotalLatencySamples() const override;
	double getMaxTailLengthSeconds() const override;

	//==========================================================================
	// Node management

	/**
		Adds a plugin instance to the graph and returns a GraphNode describing it.
		The graph takes ownership of the instance.
		Returns an empty GraphNode (with invalid nodeID) on failure.
	*/
	GraphNode addPlugin (std::unique_ptr<juce::AudioPluginInstance> instance,
						 const juce::PluginDescription& desc,
						 const juce::String& displayName,
						 juce::Point<float>  editorPos = {});

	/** Removes a plugin node from the graph. Built-in IO nodes cannot be removed. */
	bool removeNode (juce::AudioProcessorGraph::NodeID nodeID);

	/** Returns the AudioPluginInstance for a node, or nullptr. */
	juce::AudioPluginInstance* getPluginForNode (juce::AudioProcessorGraph::NodeID nodeID) const;

	/** Returns the AudioProcessorGraph::Node* for a node ID, or nullptr. */
	juce::AudioProcessorGraph::Node* getNodeForID (juce::AudioProcessorGraph::NodeID nodeID) const;

	/** Returns a copy of all non-IO plugin nodes currently in the graph. */
	std::vector<GraphNode> getNodes() const;

	/** Updates the editor position for a node. */
	void setNodePosition (juce::AudioProcessorGraph::NodeID nodeID,
						  juce::Point<float> pos);

	/**
		Removes all plugin nodes (and their connections) from the graph,
		leaving only the built-in audio-input and audio-output nodes intact.
		Use before loading a new patch.
	*/
	void clearAllPlugins();

	//==========================================================================
	// Connection management

	/**
		Attempts to add a connection.
		Validates: channel range, no duplicate, no cycle.
		Returns true on success.
	*/
	bool addConnection (const GraphConnection& c);

	/**
		Adds a connection and, if both nodes are stereo-compatible and the
		channel is L (0) or R (1), automatically creates the paired L/R
		counterpart.  Both wires share the same stereoGroupId.
		Returns true if at least the requested wire was added.
	*/
	bool addConnectionWithStereoPair (const GraphConnection& c);

	/** Removes a specific connection only — never cascades to its stereo pair. */
	bool removeConnection (const GraphConnection& c);

	/** Returns all current connections. */
	std::vector<GraphConnection> getConnections() const;

	//==========================================================================
	// Per-wire metadata

	/** Returns the metadata for a wire (creates a default entry if absent). */
	WireMetadata& getWireMetadata (const GraphConnection& c);

	/** Returns a const view of the metadata, or a default-constructed value. */
	WireMetadata  getWireMetadata (const GraphConnection& c) const;

	/** Replaces all metadata for a wire and rebuilds the internal gain
		stage node for that wire if gain staging has changed. */
	void          setWireMetadata (const GraphConnection& c, const WireMetadata& meta);

	/** Returns the GainStageProcessor injected for a logical wire, or nullptr. */
	GainStageProcessor* getGainStageProcessorForWire (const GraphConnection& logicalConn) const;

	/** Scans all current connections and assigns stereo group IDs to any implicit
		L/R pairs (same source node, same dest node, channels 0 and 1) that are
		missing one.  Call this after loading a patch that predates stereo-group support. */
	void          assignMissingStereoGroups();

	//==========================================================================
	// DEBUG validation

#if JUCE_DEBUG
	/**
		Validates that the physical graph is consistent with the logical model.
		Checks for:
		  - Orphaned GainStageProcessor nodes (in physical graph but not in gainStageNodes_)
		  - Duplicate gain-stage entries for the same logical src→dst pair
		  - GainStageProcessor nodes whose physical connections are incomplete
		  - Logical connections in gainStageNodes_ with no matching entry
		  - Physical connections that expose internal nodes via getConnections()

		Called automatically after addConnection, removeConnection, setWireMetadata,
		and patch load.  In non-debug builds this is a no-op.
	*/
	void validateInternalGraph() const;
#else
	void validateInternalGraph() const {}
#endif

	//==========================================================================
	// Built-in node IDs

	juce::AudioProcessorGraph::NodeID getAudioInputNodeID()  const noexcept { return audioInputNodeID;  }
	juce::AudioProcessorGraph::NodeID getAudioOutputNodeID() const noexcept { return audioOutputNodeID; }

	double getCurrentSampleRate() const noexcept { return currentSampleRate; }

	//==========================================================================
	// Serialisation

	std::unique_ptr<juce::XmlElement> createXml() const;

	/**
		Restore graph from XML.
		@param xml          The <Graph> element.
		@param formatManager Used to instantiate plugins by description.
		@param knownPlugins  Known plugin list for lookup.
	*/
	void restoreFromXml (const juce::XmlElement&     xml,
						 juce::AudioPluginFormatManager& formatManager,
						 juce::KnownPluginList&          knownPlugins);

	//==========================================================================
	/** Listener notified when nodes or connections change. */
	struct Listener
	{
		virtual ~Listener() = default;
		virtual void graphChanged() = 0;
	};
	void addListener    (Listener* l) { listeners.add (l); }
	void removeListener (Listener* l) { listeners.remove (l); }

private:
	//==========================================================================
	juce::AudioProcessorGraph processorGraph;

	// IDs of the always-present IO nodes
	juce::AudioProcessorGraph::NodeID audioInputNodeID;
	juce::AudioProcessorGraph::NodeID audioOutputNodeID;

	// Metadata registry (mirrors what is in processorGraph)
	std::vector<GraphNode> nodeRegistry;

	// Per-wire metadata, keyed by GraphConnection
	std::map<GraphConnection, WireMetadata> wireMetaMap;
	int nextStereoGroupId = 1;

	// Internal gain-stage nodes: logical connection → injected node ID.
	// These nodes are invisible to the public API (getConnections returns
	// logical connections, getNodes returns user-visible plugins only).
	struct GainStageEntry
	{
		juce::AudioProcessorGraph::NodeID gainNodeId;   ///< ID in processorGraph
		GraphConnection                   logicalConn;  ///< the wire this was inserted for
	};
	std::vector<GainStageEntry> gainStageNodes_;

	/** Insert (or remove/replace) a GainStageProcessor node for a logical wire.
		Called automatically from setWireMetadata. */
	void rebuildGainStageNode (const GraphConnection& logicalConn);

	double currentSampleRate = 44100.0;
	int    currentBlockSize  = 512;
	bool   isPrepared        = false;

	juce::ListenerList<Listener> listeners;

	//==========================================================================
	bool wouldCreateCycle (const GraphConnection& proposed) const;
	bool isValidChannel (juce::AudioProcessorGraph::NodeID id, bool isSource, int channel) const;

	void notifyChanged();

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (NodePluginGraph)
};
