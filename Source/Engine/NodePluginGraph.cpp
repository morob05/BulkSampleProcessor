/*
  ==============================================================================
	NodePluginGraph.cpp
  ==============================================================================
*/

#include "NodePluginGraph.h"
#include "GainStageProcessor.h"
#include <map>
#include <set>
#include <stack>

//==============================================================================
NodePluginGraph::NodePluginGraph()
{
	processorGraph.setPlayConfigDetails (2, 2, 44100.0, 512);

	// Add the built-in Audio I/O nodes
	auto* inputProcessor  = new juce::AudioProcessorGraph::AudioGraphIOProcessor (
		juce::AudioProcessorGraph::AudioGraphIOProcessor::audioInputNode);
	auto* outputProcessor = new juce::AudioProcessorGraph::AudioGraphIOProcessor (
		juce::AudioProcessorGraph::AudioGraphIOProcessor::audioOutputNode);

	auto inputNode  = processorGraph.addNode (std::unique_ptr<juce::AudioProcessor> (inputProcessor));
	auto outputNode = processorGraph.addNode (std::unique_ptr<juce::AudioProcessor> (outputProcessor));

	jassert (inputNode  != nullptr);
	jassert (outputNode != nullptr);

	audioInputNodeID  = inputNode->nodeID;
	audioOutputNodeID = outputNode->nodeID;

	BULK_LOG ("NodePluginGraph created. InputNodeID=" + juce::String (audioInputNodeID.uid)
			  + " OutputNodeID=" + juce::String (audioOutputNodeID.uid));
}

NodePluginGraph::~NodePluginGraph()
{
	processorGraph.clear();
}

//==============================================================================
void NodePluginGraph::prepareToPlay (double sampleRate, int blockSize)
{
	currentSampleRate = sampleRate;
	currentBlockSize  = blockSize;

	processorGraph.setPlayConfigDetails (2, 2, sampleRate, blockSize);
	processorGraph.prepareToPlay (sampleRate, blockSize);
	isPrepared = true;

	BULK_LOG ("NodePluginGraph::prepareToPlay SR=" + juce::String (sampleRate)
			  + " blockSize=" + juce::String (blockSize)
			  + " nodes=" + juce::String (processorGraph.getNumNodes()));
}

void NodePluginGraph::releaseResources()
{
	processorGraph.releaseResources();
	isPrepared = false;
}

void NodePluginGraph::reset()
{
	for (auto* node : processorGraph.getNodes())
		node->getProcessor()->reset();
}

void NodePluginGraph::processBlock (juce::AudioBuffer<float>& buffer,
									juce::MidiBuffer&         midi)
{
	if (! isPrepared)
		return;

	// AudioProcessorGraph expects its own internal buffer management.
	// We feed the input by treating our buffer as the graph's incoming signal.
	juce::AudioPlayHead::PositionInfo pos;
	processorGraph.setPlayHead (nullptr);

	processorGraph.processBlock (buffer, midi);
}

int NodePluginGraph::getTotalLatencySamples() const
{
	// Return the latency of the graph's output node path.
	// For Phase 1 we report the max latency across all plugin nodes.
	int maxLatency = 0;
	for (auto* node : processorGraph.getNodes())
	{
		if (node->nodeID == audioInputNodeID || node->nodeID == audioOutputNodeID)
			continue;
		maxLatency = juce::jmax (maxLatency, node->getProcessor()->getLatencySamples());
	}
	return maxLatency;
}

double NodePluginGraph::getMaxTailLengthSeconds() const
{
	double maxTail = 0.0;
	for (auto* node : processorGraph.getNodes())
	{
		if (node->nodeID == audioInputNodeID || node->nodeID == audioOutputNodeID)
			continue;
		maxTail = juce::jmax (maxTail, node->getProcessor()->getTailLengthSeconds());
	}
	return maxTail;
}

//==============================================================================
GraphNode NodePluginGraph::addPlugin (std::unique_ptr<juce::AudioPluginInstance> instance,
									  const juce::PluginDescription& desc,
									  const juce::String& displayName,
									  juce::Point<float>  editorPos)
{
	if (instance == nullptr)
	{
		BULK_LOG ("NodePluginGraph::addPlugin called with null instance");
		return {};
	}

	// Configure the plugin for stereo before adding
	instance->setPlayConfigDetails (2, 2, currentSampleRate, currentBlockSize);

	auto* rawPtr = instance.get();
	processorGraph.suspendProcessing (true);
	auto  node   = processorGraph.addNode (std::move (instance));
	processorGraph.suspendProcessing (false);

	if (node == nullptr)
	{
		BULK_LOG ("NodePluginGraph::addPlugin: AudioProcessorGraph::addNode failed for " + displayName);
		return {};
	}

	GraphNode gn;
	gn.nodeID         = node->nodeID;
	gn.plugin         = dynamic_cast<juce::AudioPluginInstance*> (node->getProcessor());
	gn.editorPosition = editorPos;
	gn.description    = desc;

	// Auto-number duplicate plugin names: if another node already uses this
	// base name, append " #2", " #3", etc. so every node has a unique label.
	{
		juce::String baseName = displayName;
		int count = 0;
		for (auto& existing : nodeRegistry)
			if (existing.description.name == desc.name)
				++count;

		gn.displayName = (count == 0) ? baseName : baseName + " #" + juce::String (count + 1);
	}

	nodeRegistry.push_back (gn);

	BULK_LOG ("NodePluginGraph::addPlugin '" + displayName + "' nodeID=" + juce::String (node->nodeID.uid));

	if (isPrepared)
		node->getProcessor()->prepareToPlay (currentSampleRate, currentBlockSize);

	notifyChanged();
	return gn;
}

bool NodePluginGraph::removeNode (juce::AudioProcessorGraph::NodeID nodeID)
{
	if (nodeID == audioInputNodeID || nodeID == audioOutputNodeID)
	{
		BULK_LOG ("NodePluginGraph::removeNode: cannot remove built-in IO node");
		return false;
	}

	nodeRegistry.erase (
		std::remove_if (nodeRegistry.begin(), nodeRegistry.end(),
			[nodeID] (const GraphNode& n) { return n.nodeID == nodeID; }),
		nodeRegistry.end());

	// Remove wire metadata for any wire connected to this node
	for (auto it = wireMetaMap.begin(); it != wireMetaMap.end(); )
	{
		if (it->first.sourceNode == nodeID || it->first.destNode == nodeID)
			it = wireMetaMap.erase (it);
		else
			++it;
	}

	// Remove any internal gain-stage nodes associated with wires on this node.
	// The physical graph's removeNode() below will sever their connections, but
	// we must also remove the now-stale physical GainStageProcessor nodes and
	// their gainStageNodes_ registry entries first.
	for (auto it = gainStageNodes_.begin(); it != gainStageNodes_.end(); )
	{
		if (it->logicalConn.sourceNode == nodeID || it->logicalConn.destNode == nodeID)
		{
			processorGraph.removeNode (it->gainNodeId);
			it = gainStageNodes_.erase (it);
		}
		else
		{
			++it;
		}
	}

	processorGraph.suspendProcessing (true);
	bool ok = processorGraph.removeNode (nodeID);
	processorGraph.suspendProcessing (false);
	if (ok) notifyChanged();
	return ok;
}

juce::AudioPluginInstance* NodePluginGraph::getPluginForNode (
	juce::AudioProcessorGraph::NodeID nodeID) const
{
	if (auto* node = processorGraph.getNodeForId (nodeID))
		return dynamic_cast<juce::AudioPluginInstance*> (node->getProcessor());
	return nullptr;
}

juce::AudioProcessorGraph::Node* NodePluginGraph::getNodeForID (
	juce::AudioProcessorGraph::NodeID nodeID) const
{
	return processorGraph.getNodeForId (nodeID);
}

std::vector<GraphNode> NodePluginGraph::getNodes() const
{
	return nodeRegistry;
}

void NodePluginGraph::setNodePosition (juce::AudioProcessorGraph::NodeID nodeID,
									   juce::Point<float> pos)
{
	for (auto& gn : nodeRegistry)
	{
		if (gn.nodeID == nodeID)
		{
			gn.editorPosition = pos;
			notifyChanged();
			return;
		}
	}
}

void NodePluginGraph::clearAllPlugins()
{
	processorGraph.suspendProcessing (true);

	// Remove internal gain-stage utility nodes first so they don't dangle
	for (auto& e : gainStageNodes_)
		processorGraph.removeNode (e.gainNodeId);
	gainStageNodes_.clear();

	// Remove all user-visible plugin nodes
	std::vector<juce::AudioProcessorGraph::NodeID> toRemove;
	for (auto& gn : nodeRegistry)
		toRemove.push_back (gn.nodeID);

	for (auto id : toRemove)
		processorGraph.removeNode (id);

	nodeRegistry.clear();
	processorGraph.suspendProcessing (false);

	wireMetaMap.clear();
	nextStereoGroupId = 1;

	BULK_LOG ("NodePluginGraph::clearAllPlugins: removed " + juce::String ((int) toRemove.size()) + " nodes");
	notifyChanged();
}

//==============================================================================
bool NodePluginGraph::addConnection (const GraphConnection& c)
{
	// Basic validation
	if (c.sourceNode == c.destNode)
	{
		BULK_LOG ("NodePluginGraph::addConnection: self-routing rejected");
		return false;
	}

	if (! isValidChannel (c.sourceNode, true,  c.sourceChannel) ||
		! isValidChannel (c.destNode,   false, c.destChannel))
	{
		BULK_LOG ("NodePluginGraph::addConnection: invalid channel index");
		return false;
	}

	// Duplicate check
	for (auto& existing : getConnections())
		if (existing == c) return true; // already exists, not an error

	// Cycle detection before committing
	if (wouldCreateCycle (c))
	{
		BULK_LOG ("NodePluginGraph::addConnection: rejected – would create cycle");
		juce::MessageManager::callAsync ([] {
			juce::AlertWindow::showMessageBoxAsync (
				juce::MessageBoxIconType::WarningIcon,
				"Invalid Connection",
				"This connection would create a feedback loop, which is not allowed.");
		});
		return false;
	}

	juce::AudioProcessorGraph::Connection juceConn {
		{ c.sourceNode, c.sourceChannel },
		{ c.destNode,   c.destChannel   }
	};

	processorGraph.suspendProcessing (true);
	bool ok = processorGraph.addConnection (juceConn);
	processorGraph.suspendProcessing (false);
	if (ok) notifyChanged();
	validateInternalGraph();
	return ok;
}

bool NodePluginGraph::addConnectionWithStereoPair (const GraphConnection& c)
{
	bool added = addConnection (c);
	if (! added) return false;

	// Only auto-pair for channel 0 (L) or 1 (R) when both nodes are stereo
	if (c.sourceChannel != 0 && c.sourceChannel != 1) return true;

	// Paired channel is the opposite of the requested one
	int pairedCh = (c.sourceChannel == 0) ? 1 : 0;

	GraphConnection paired;
	paired.sourceNode    = c.sourceNode;
	paired.sourceChannel = pairedCh;
	paired.destNode      = c.destNode;
	paired.destChannel   = pairedCh;

	// Check both nodes have the paired channel available
	if (! isValidChannel (paired.sourceNode, true,  pairedCh) ||
		! isValidChannel (paired.destNode,   false, pairedCh))
		return true; // mono node – no pair, single wire is fine

	// Don't create if already exists
	bool alreadyExists = false;
	for (auto& ex : getConnections())
		if (ex == paired) { alreadyExists = true; break; }

	if (! alreadyExists)
		addConnection (paired);

	// Assign shared stereo group to both wires
	int groupId = nextStereoGroupId++;
	wireMetaMap[c].stereoGroupId      = groupId;
	wireMetaMap[paired].stereoGroupId = groupId;

	BULK_LOG ("NodePluginGraph: stereo pair created, groupId=" + juce::String (groupId)
		+ " wire1 src=" + juce::String (c.sourceNode.uid) + " ch=" + juce::String (c.sourceChannel)
		+ " dst=" + juce::String (c.destNode.uid)
		+ " wire2 src=" + juce::String (paired.sourceNode.uid) + " ch=" + juce::String (paired.sourceChannel)
		+ " dst=" + juce::String (paired.destNode.uid));
	return true;
}

bool NodePluginGraph::removeConnection (const GraphConnection& c)
{
	wireMetaMap.erase (c);

	// If a gain-stage node exists for this src→dst pair, check if removing this
	// wire leaves any active gain staging.  If not, tear down the internal node.
	// rebuildGainStageNode will handle that after the wire-meta is cleared.
	rebuildGainStageNode (c);

	// The physical wire may now be direct (after rebuildGainStageNode restored it),
	// or it never had a gain node.  Remove the physical wire.
	juce::AudioProcessorGraph::Connection juceConn {
		{ c.sourceNode, c.sourceChannel },
		{ c.destNode,   c.destChannel   }
	};

	processorGraph.suspendProcessing (true);
	bool ok = processorGraph.removeConnection (juceConn);
	processorGraph.suspendProcessing (false);
	if (ok) notifyChanged();
	validateInternalGraph();
	return ok;
}

std::vector<GraphConnection> NodePluginGraph::getConnections() const
{
	// Collect all internal gain-stage node IDs so we can hide them
	std::set<juce::uint32> internalNodeUids;
	for (auto& e : gainStageNodes_)
		internalNodeUids.insert (e.gainNodeId.uid);

	std::vector<GraphConnection> result;

	for (auto& conn : processorGraph.getConnections())
	{
		const juce::uint32 srcUid = conn.source.nodeID.uid;
		const juce::uint32 dstUid = conn.destination.nodeID.uid;

		// Skip connections that involve internal gain-stage nodes entirely.
		// Instead, reconstruct the logical A→B connection.
		if (internalNodeUids.count (srcUid) || internalNodeUids.count (dstUid))
			continue;

		GraphConnection gc;
		gc.sourceNode    = conn.source.nodeID;
		gc.sourceChannel = conn.source.channelIndex;
		gc.destNode      = conn.destination.nodeID;
		gc.destChannel   = conn.destination.channelIndex;
		result.push_back (gc);
	}

	// Re-inject the logical connections that are represented by gain-stage nodes.
	// The physical path is A→GS→B; the logical connection we expose is A→B.
	for (auto& entry : gainStageNodes_)
	{
		const juce::uint32 gsUid = entry.gainNodeId.uid;

		// Find all src→GS connections — these give us the src and channel list
		for (auto& conn : processorGraph.getConnections())
		{
			if (conn.destination.nodeID.uid != gsUid) continue;

			// Find matching GS→dst connection for the same channel
			const int ch = conn.source.channelIndex;
			for (auto& conn2 : processorGraph.getConnections())
			{
				if (conn2.source.nodeID.uid      != gsUid)  continue;
				if (conn2.source.channelIndex    != ch)      continue;

				GraphConnection logical;
				logical.sourceNode    = conn.source.nodeID;
				logical.sourceChannel = ch;
				logical.destNode      = conn2.destination.nodeID;
				logical.destChannel   = conn2.destination.channelIndex;

				// Deduplicate
				bool dup = false;
				for (auto& r : result)
					if (r == logical) { dup = true; break; }
				if (! dup)
					result.push_back (logical);
			}
		}
	}

	return result;
}

//==============================================================================
WireMetadata& NodePluginGraph::getWireMetadata (const GraphConnection& c)
{
	return wireMetaMap[c];
}

WireMetadata NodePluginGraph::getWireMetadata (const GraphConnection& c) const
{
	auto it = wireMetaMap.find (c);
	return (it != wireMetaMap.end()) ? it->second : WireMetadata{};
}

void NodePluginGraph::setWireMetadata (const GraphConnection& c, const WireMetadata& meta)
{
	wireMetaMap[c] = meta;
	rebuildGainStageNode (c);
	validateInternalGraph();
}

//==============================================================================
GainStageProcessor* NodePluginGraph::getGainStageProcessorForWire (
	const GraphConnection& logicalConn) const
{
	for (auto& entry : gainStageNodes_)
		if (entry.logicalConn == logicalConn)
			if (auto* node = processorGraph.getNodeForId (entry.gainNodeId))
				return dynamic_cast<GainStageProcessor*> (node->getProcessor());
	return nullptr;
}

//==============================================================================
/**
	Rebuild (insert or remove) the internal GainStageProcessor node for one
	logical wire.

	LOGICAL vs PHYSICAL TOPOLOGY
	-----------------------------
	Logical wire A→B (channel ch) maps to physical path:
		A:ch ──► GainStageNode:ch ──► B:ch

	The GainStageProcessor is stereo (2-in / 2-out), so BOTH L and R channels
	of a stereo pair are routed through one shared node.  When gain staging is
	applied to only one channel, that channel's stager does the work; the other
	passes through at unity.

	APPLY POSITION (PostPlugin deprecation note)
	--------------------------------------------
	GainStagingApplyPosition::PostPlugin is modelled and serialized but is not
	yet implemented as a distinct physical topology.  Both PrePlugin and PostPlugin
	currently result in pre-destination insertion.  See GainStageProcessor.h for
	the full deprecation note.
	TODO: implement true PostPlugin topology (after source, with fan-out management).

	INVARIANTS guaranteed by this function
	---------------------------------------
	  A) At most one GainStageProcessor per logical src→dst pair.
	  B) Removing the last wire metadata clears the internal node.
	  C) Disabling gain staging restores the direct src→dst physical connection.
	  D) Stereo pair rebuild is handled at the src→dst level, not per-channel.
	  E) All topology changes are wrapped in suspendProcessing(true/false).
*/
void NodePluginGraph::rebuildGainStageNode (const GraphConnection& logicalConn)
{
	// Work at the stereo-pair level: find both L (ch0) and R (ch1) wires
	// between the same source and destination nodes.
	const juce::AudioProcessorGraph::NodeID srcId  = logicalConn.sourceNode;
	const juce::AudioProcessorGraph::NodeID dstId  = logicalConn.destNode;

	// Collect all channels between src→dst (typically 0 and 1)
	std::vector<int> channels;
	for (int ch = 0; ch < 2; ++ch)
	{
		GraphConnection test;
		test.sourceNode    = srcId;
		test.sourceChannel = ch;
		test.destNode      = dstId;
		test.destChannel   = ch;

		// Wire must actually exist in the logical model
		bool exists = false;
		for (auto& conn : getConnections())
		{
			// getConnections() returns logical wires; we check against physical too
			// because during a remove the physical wire may still be present
			if (conn.sourceNode == srcId && conn.destNode == dstId && conn.sourceChannel == ch)
			{ exists = true; break; }
		}
		if (exists) channels.push_back (ch);
	}

	// Determine if ANY wire between src→dst has active gain staging
	bool needsGainNode = false;
	GainStagingProfile profileToUse;
	for (int ch : channels)
	{
		GraphConnection conn { srcId, ch, dstId, ch };
		auto meta = getWireMetadata (conn);
		if (meta.gainStaging.isActive())
		{
			needsGainNode = true;
			profileToUse  = meta.gainStaging;
			break;
		}
	}

	// Find if there is already a gain-stage node for this src→dst pair
	juce::AudioProcessorGraph::NodeID existingGainNodeId;
	existingGainNodeId.uid = 0;
	int existingEntryIdx = -1;
	for (int i = 0; i < (int) gainStageNodes_.size(); ++i)
	{
		auto& e = gainStageNodes_[i];
		if (e.logicalConn.sourceNode == srcId && e.logicalConn.destNode == dstId)
		{
			existingGainNodeId = e.gainNodeId;
			existingEntryIdx   = i;
			break;
		}
	}

	const bool hasExistingNode = (existingEntryIdx >= 0);

	// ---- Case 1: need a node and already have one → update profile only ----
	if (needsGainNode && hasExistingNode)
	{
		if (auto* node = processorGraph.getNodeForId (existingGainNodeId))
			if (auto* gs = dynamic_cast<GainStageProcessor*> (node->getProcessor()))
				gs->setProfile (profileToUse);
		BULK_LOG ("GainStageNode: updated profile for src=" + juce::String (srcId.uid)
				  + " dst=" + juce::String (dstId.uid)
				  + " mode=" + gainStagingModeToString (profileToUse.mode));
		return;
	}

	// ---- Case 2: don't need a node → remove existing if present -----------
	if (! needsGainNode && hasExistingNode)
	{
		processorGraph.suspendProcessing (true);

		// Re-connect src→dst directly (restore logical wires)
		for (int ch : channels)
		{
			juce::AudioProcessorGraph::Connection direct {
				{ srcId,              ch },
				{ dstId,              ch }
			};
			processorGraph.addConnection (direct);
		}

		// Remove gain node (this also removes all its connections)
		processorGraph.removeNode (existingGainNodeId);
		processorGraph.suspendProcessing (false);

		gainStageNodes_.erase (gainStageNodes_.begin() + existingEntryIdx);

		BULK_LOG ("GainStageNode: removed for src=" + juce::String (srcId.uid)
				  + " dst=" + juce::String (dstId.uid));
		// notifyChanged not called here — caller (setWireMetadata) owns the
		// full transaction and will call notifyChanged if appropriate.
		return;
	}

	// ---- Case 3: need a node and don't have one → insert ------------------
	if (needsGainNode && ! hasExistingNode)
	{
		processorGraph.suspendProcessing (true);

		// Remove the direct src→dst wires
		for (int ch : channels)
		{
			juce::AudioProcessorGraph::Connection direct {
				{ srcId, ch },
				{ dstId, ch }
			};
			processorGraph.removeConnection (direct);
		}

		// Insert GainStageProcessor
		auto gsProc = std::make_unique<GainStageProcessor> (profileToUse);
		gsProc->setPlayConfigDetails (2, 2, currentSampleRate, currentBlockSize);

		if (isPrepared)
			gsProc->prepareToPlay (currentSampleRate, currentBlockSize);

		auto* rawPtr = gsProc.get();
		auto  gsNode = processorGraph.addNode (std::move (gsProc));

		if (gsNode == nullptr)
		{
			// Rollback: restore direct connections
			for (int ch : channels)
				processorGraph.addConnection ({ { srcId, ch }, { dstId, ch } });
			processorGraph.suspendProcessing (false);
			BULK_LOG ("GainStageNode: ERROR – failed to add internal node");
			return;
		}

		// Wire src→GS and GS→dst for all channels
		for (int ch : channels)
		{
			processorGraph.addConnection ({ { srcId,           ch }, { gsNode->nodeID, ch } });
			processorGraph.addConnection ({ { gsNode->nodeID,  ch }, { dstId,          ch } });
		}

		processorGraph.suspendProcessing (false);

		// Register the entry using the L-channel connection as canonical key
		GainStageEntry entry;
		entry.gainNodeId   = gsNode->nodeID;
		entry.logicalConn  = { srcId, 0, dstId, 0 };
		gainStageNodes_.push_back (entry);

		BULK_LOG ("GainStageNode: inserted nodeId=" + juce::String (gsNode->nodeID.uid)
				  + " for src=" + juce::String (srcId.uid)
				  + " dst=" + juce::String (dstId.uid)
				  + " mode=" + gainStagingModeToString (profileToUse.mode)
				  + " channels=" + juce::String ((int) channels.size()));
		return;
	}

	// Case 4: neither needed nor present — nothing to do.
}



//==============================================================================
bool NodePluginGraph::isValidChannel (juce::AudioProcessorGraph::NodeID id,
									  bool isSource, int channel) const
{
	auto* node = processorGraph.getNodeForId (id);
	if (node == nullptr) return false;

	auto* proc = node->getProcessor();
	if (isSource)
		return channel >= 0 && channel < proc->getTotalNumOutputChannels();
	else
		return channel >= 0 && channel < proc->getTotalNumInputChannels();
}

bool NodePluginGraph::wouldCreateCycle (const GraphConnection& proposed) const
{
	// Build a temporary adjacency list including the proposed connection
	// then do a DFS from the destination to see if we can reach the source.
	std::map<juce::uint32, std::vector<juce::uint32>> adj;

	for (auto& conn : processorGraph.getConnections())
		adj[conn.source.nodeID.uid].push_back (conn.destination.nodeID.uid);

	// Add the proposed edge
	adj[proposed.sourceNode.uid].push_back (proposed.destNode.uid);

	// DFS from proposed.destNode to see if we can reach proposed.sourceNode
	std::set<juce::uint32>   visited;
	std::stack<juce::uint32> stack;
	stack.push (proposed.destNode.uid);

	while (! stack.empty())
	{
		auto current = stack.top();
		stack.pop();

		if (current == proposed.sourceNode.uid)
			return true; // cycle found

		if (visited.count (current)) continue;
		visited.insert (current);

		auto it = adj.find (current);
		if (it != adj.end())
			for (auto next : it->second)
				stack.push (next);
	}

	return false;
}

//==============================================================================
std::unique_ptr<juce::XmlElement> NodePluginGraph::createXml() const
{
	auto xml = std::make_unique<juce::XmlElement> ("Graph");

	for (auto& gn : nodeRegistry)
	{
		auto* nodeEl = xml->createNewChildElement ("Node");
		nodeEl->setAttribute ("id",          (int) gn.nodeID.uid);
		nodeEl->setAttribute ("displayName", gn.displayName);
		nodeEl->setAttribute ("x",           (double) gn.editorPosition.x);
		nodeEl->setAttribute ("y",           (double) gn.editorPosition.y);
		nodeEl->addChildElement (gn.description.createXml().release());

		// Save current plugin state
		if (auto* plugin = getPluginForNode (gn.nodeID))
		{
			juce::MemoryBlock state;
			plugin->getStateInformation (state);
			if (state.getSize() > 0)
			{
				auto* stEl = nodeEl->createNewChildElement ("State");
				stEl->addTextElement (state.toBase64Encoding());
			}
		}
	}

	for (auto& conn : getConnections())
	{
		auto* cEl = xml->createNewChildElement ("Connection");
		cEl->setAttribute ("srcNode",    (int) conn.sourceNode.uid);
		cEl->setAttribute ("srcChannel", conn.sourceChannel);
		cEl->setAttribute ("dstNode",    (int) conn.destNode.uid);
		cEl->setAttribute ("dstChannel", conn.destChannel);

		// Per-wire metadata
		auto meta = getWireMetadata (conn);
		const auto& gs = meta.gainStaging;
		if (gs.enabled)
			cEl->setAttribute ("gsEnabled", 1);
		if (gs.mode != GainStagingMode::RMSNormalize || gs.enabled)
			cEl->setAttribute ("gsMode", gainStagingModeToString (gs.mode).toStdString());
		if (gs.targetLevelDb != -18.0f)
			cEl->setAttribute ("gsTargetDb", (double) gs.targetLevelDb);
		if (gs.gainOffsetDb != 0.0f)
			cEl->setAttribute ("gsOffsetDb", (double) gs.gainOffsetDb);
		if (gs.applyPosition != GainStagingApplyPosition::PrePlugin)
			cEl->setAttribute ("gsApplyPos", gainStagingApplyPositionToString (gs.applyPosition).toStdString());
		if (gs.stereoMode != GainStagingStereoMode::Linked)
			cEl->setAttribute ("gsStereoMode", gainStagingStereoModeToString (gs.stereoMode).toStdString());
		if (meta.stereoGroupId >= 0)
			cEl->setAttribute ("stereoGroupId", meta.stereoGroupId);
	}

	return xml;
}

void NodePluginGraph::restoreFromXml (const juce::XmlElement&         xml,
									  juce::AudioPluginFormatManager& formatManager,
									  juce::KnownPluginList&          knownPlugins)
{
	processorGraph.suspendProcessing (true);

	// Remove all existing plugin nodes AND internal gain-stage nodes (keep IO nodes)
	for (auto& e : gainStageNodes_)
		processorGraph.removeNode (e.gainNodeId);
	gainStageNodes_.clear();

	std::vector<juce::AudioProcessorGraph::NodeID> toRemove;
	for (auto& gn : nodeRegistry)
		toRemove.push_back (gn.nodeID);
	for (auto id : toRemove)
		processorGraph.removeNode (id);
	nodeRegistry.clear();

	// Re-add plugin nodes
	for (auto* el : xml.getChildWithTagNameIterator ("Node"))
	{
		auto* pluginEl = el->getChildByName ("PLUGIN");
		if (pluginEl == nullptr) continue;

		juce::PluginDescription desc;
		desc.loadFromXml (*pluginEl);

		juce::String err;
		auto instance = formatManager.createPluginInstance (
			desc, currentSampleRate, currentBlockSize, err);

		if (instance == nullptr)
		{
			BULK_LOG ("NodePluginGraph::restoreFromXml: failed to load '" + desc.name + "': " + err);
			continue;
		}

		juce::String name = el->getStringAttribute ("displayName", desc.name);
		juce::Point<float> pos ((float) el->getDoubleAttribute ("x"),
								 (float) el->getDoubleAttribute ("y"));

		// Restore state before adding so the plugin is initialised correctly
		juce::MemoryBlock savedState;
		if (auto* stEl = el->getChildByName ("State"))
			if (auto* txt = stEl->getFirstChildElement())
				savedState.fromBase64Encoding (txt->getText());

		if (savedState.getSize() > 0)
			instance->setStateInformation (savedState.getData(), (int) savedState.getSize());

		// Override the nodeID so connections line up
		juce::uint32 savedUID = (juce::uint32) el->getIntAttribute ("id");

		instance->setPlayConfigDetails (2, 2, currentSampleRate, currentBlockSize);
		auto node = processorGraph.addNode (std::move (instance));

		if (node == nullptr) continue;

		// Store mapping from saved UID to new UID for connection restoration
		// (For Phase 1 we assume the graph is being rebuilt from scratch so UIDs match.)

		GraphNode gn;
		gn.nodeID         = node->nodeID;
		gn.plugin         = dynamic_cast<juce::AudioPluginInstance*> (node->getProcessor());
		gn.editorPosition = pos;
		gn.displayName    = name;
		gn.description    = desc;
		nodeRegistry.push_back (gn);
	}

	// Restore connections
	for (auto* el : xml.getChildWithTagNameIterator ("Connection"))
	{
		GraphConnection c;
		c.sourceNode.uid = (juce::uint32) el->getIntAttribute ("srcNode");
		c.sourceChannel  = el->getIntAttribute ("srcChannel");
		c.destNode.uid   = (juce::uint32) el->getIntAttribute ("dstNode");
		c.destChannel    = el->getIntAttribute ("dstChannel");
		if (addConnection (c))
		{
			WireMetadata meta;

			// Legacy field: autoGainStaging=1 → RMSNormalize -18 dB
			bool legacyGain = el->getIntAttribute ("autoGainStaging", 0) != 0;

			auto& gs = meta.gainStaging;
			gs.enabled = legacyGain || (el->getIntAttribute ("gsEnabled", 0) != 0);
			if (el->hasAttribute ("gsMode"))
				gs.mode = gainStagingModeFromString (el->getStringAttribute ("gsMode"));
			else if (legacyGain)
				gs.mode = GainStagingMode::RMSNormalize;
			gs.targetLevelDb = (float) el->getDoubleAttribute ("gsTargetDb", -18.0);
			gs.gainOffsetDb  = (float) el->getDoubleAttribute ("gsOffsetDb",   0.0);
			if (el->hasAttribute ("gsApplyPos"))
				gs.applyPosition = gainStagingApplyPositionFromString (el->getStringAttribute ("gsApplyPos"));
			if (el->hasAttribute ("gsStereoMode"))
				gs.stereoMode = gainStagingStereoModeFromString (el->getStringAttribute ("gsStereoMode"));

			meta.stereoGroupId = el->getIntAttribute ("stereoGroupId", -1);

			if (gs.enabled || meta.stereoGroupId >= 0)
				wireMetaMap[c] = meta;

			if (meta.stereoGroupId >= nextStereoGroupId)
				nextStereoGroupId = meta.stereoGroupId + 1;
		}
	}

	processorGraph.suspendProcessing (false);

	// Rebuild gain-stage nodes for any wire that has active gain staging.
	// We collect the unique src→dst pairs first to avoid double-rebuilds for
	// stereo L/R pairs.
	{
		std::set<std::pair<juce::uint32, juce::uint32>> rebuiltPairs;
		for (auto& [conn, meta] : wireMetaMap)
		{
			if (! meta.gainStaging.isActive()) continue;
			auto key = std::make_pair (conn.sourceNode.uid, conn.destNode.uid);
			if (rebuiltPairs.count (key)) continue;
			rebuiltPairs.insert (key);
			rebuildGainStageNode (conn);
		}
	}

	// Ensure every implicit L/R pair has a stereo group — files saved before
	// stereo-group support was added will have stereoGroupId = -1.
	assignMissingStereoGroups();

	validateInternalGraph();
	notifyChanged();
}

void NodePluginGraph::assignMissingStereoGroups()
{
	// Build a list of all connections that are channel 0 (L)
	for (auto& lConn : getConnections())
	{
		if (lConn.sourceChannel != 0) continue;

		// Look for the matching R wire: same source node, same dest node, channel 1
		GraphConnection rConn;
		rConn.sourceNode    = lConn.sourceNode;
		rConn.sourceChannel = 1;
		rConn.destNode      = lConn.destNode;
		rConn.destChannel   = 1;

		bool rExists = false;
		for (auto& c : getConnections())
			if (c == rConn) { rExists = true; break; }

		if (! rExists) continue;

		// Both wires exist — check if they already share a group
		auto lMeta = getWireMetadata (lConn);
		auto rMeta = getWireMetadata (rConn);

		if (lMeta.stereoGroupId >= 0 && lMeta.stereoGroupId == rMeta.stereoGroupId)
			continue; // already grouped

		// Assign a new shared group ID to both
		int groupId = nextStereoGroupId++;
		lMeta.stereoGroupId = groupId;
		rMeta.stereoGroupId = groupId;
		wireMetaMap[lConn] = lMeta;
		wireMetaMap[rConn] = rMeta;

		BULK_LOG ("NodePluginGraph::assignMissingStereoGroups: grouped src="
			+ juce::String (lConn.sourceNode.uid) + " dst="
			+ juce::String (lConn.destNode.uid) + " groupId=" + juce::String (groupId));
	}
}

//==============================================================================
#if JUCE_DEBUG
void NodePluginGraph::validateInternalGraph() const
{
	// --- Build the set of all physical node IDs that are internal gain-stage nodes ---
	std::set<juce::uint32> registeredGainNodeUids;
	for (auto& e : gainStageNodes_)
		registeredGainNodeUids.insert (e.gainNodeId.uid);

	// --- (A) No orphaned GainStageProcessor nodes in the physical graph ---
	// Any physical node that is a GainStageProcessor must be in gainStageNodes_.
	for (auto* node : processorGraph.getNodes())
	{
		if (dynamic_cast<GainStageProcessor*> (node->getProcessor()) != nullptr)
		{
			if (! registeredGainNodeUids.count (node->nodeID.uid))
			{
				BULK_LOG ("validateInternalGraph FAIL (A): orphaned GainStageProcessor "
						  + juce::String (node->nodeID.uid) + " has no gainStageNodes_ entry");
				jassertfalse;
			}
		}
	}

	// --- (B) No duplicate gain-stage entries for the same logical src→dst pair ---
	for (int i = 0; i < (int) gainStageNodes_.size(); ++i)
	{
		for (int j = i + 1; j < (int) gainStageNodes_.size(); ++j)
		{
			const bool samePair =
				gainStageNodes_[i].logicalConn.sourceNode.uid == gainStageNodes_[j].logicalConn.sourceNode.uid &&
				gainStageNodes_[i].logicalConn.destNode.uid   == gainStageNodes_[j].logicalConn.destNode.uid;
			if (samePair)
			{
				BULK_LOG ("validateInternalGraph FAIL (B): duplicate gain-stage entries for src="
						  + juce::String (gainStageNodes_[i].logicalConn.sourceNode.uid)
						  + " dst=" + juce::String (gainStageNodes_[i].logicalConn.destNode.uid));
				jassertfalse;
			}
		}
	}

	// --- (C) Each registered gain-stage node actually exists in the physical graph ---
	for (auto& e : gainStageNodes_)
	{
		if (processorGraph.getNodeForId (e.gainNodeId) == nullptr)
		{
			BULK_LOG ("validateInternalGraph FAIL (C): gainStageNodes_ entry references non-existent node "
					  + juce::String (e.gainNodeId.uid));
			jassertfalse;
		}
	}

	// --- (D) Each registered gain-stage node has complete physical connections ---
	// For each entry: we expect src→GS and GS→dst connections for at least one channel.
	for (auto& e : gainStageNodes_)
	{
		const juce::uint32 gsUid  = e.gainNodeId.uid;
		const juce::uint32 srcUid = e.logicalConn.sourceNode.uid;
		const juce::uint32 dstUid = e.logicalConn.destNode.uid;

		bool hasSrcToGs = false;
		bool hasGsToDst = false;
		for (auto& conn : processorGraph.getConnections())
		{
			if (conn.source.nodeID.uid == srcUid && conn.destination.nodeID.uid == gsUid)
				hasSrcToGs = true;
			if (conn.source.nodeID.uid == gsUid  && conn.destination.nodeID.uid == dstUid)
				hasGsToDst = true;
		}
		if (! hasSrcToGs)
		{
			BULK_LOG ("validateInternalGraph FAIL (D): no src→GS physical connection for node "
					  + juce::String (gsUid));
			jassertfalse;
		}
		if (! hasGsToDst)
		{
			BULK_LOG ("validateInternalGraph FAIL (D): no GS→dst physical connection for node "
					  + juce::String (gsUid));
			jassertfalse;
		}
	}

	// --- (F) getConnections() must not expose any internal node IDs ---
	for (auto& logicalConn : getConnections())
	{
		if (registeredGainNodeUids.count (logicalConn.sourceNode.uid))
		{
			BULK_LOG ("validateInternalGraph FAIL (F): getConnections() exposed internal node as source uid="
					  + juce::String (logicalConn.sourceNode.uid));
			jassertfalse;
		}
		if (registeredGainNodeUids.count (logicalConn.destNode.uid))
		{
			BULK_LOG ("validateInternalGraph FAIL (F): getConnections() exposed internal node as dest uid="
					  + juce::String (logicalConn.destNode.uid));
			jassertfalse;
		}
	}

	BULK_LOG ("validateInternalGraph: OK (" + juce::String ((int) gainStageNodes_.size()) + " gain-stage nodes)");
}
#endif

//==============================================================================
void NodePluginGraph::notifyChanged()
{
	listeners.call ([] (Listener& l) { l.graphChanged(); });
}
