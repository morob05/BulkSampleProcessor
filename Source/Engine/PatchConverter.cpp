/*
  ==============================================================================
	PatchConverter.cpp
  ==============================================================================
*/

#include "PatchConverter.h"
#include "RenderTimeline.h"
#include "../UI/AutomationUIController.h"
#include "../BulkLogger.h"

//==============================================================================
// RenderOptions <-> RenderSettingsModel
//==============================================================================
RenderSettingsModel PatchConverter::renderOptionsToModel (const RenderOptions& opts)
{
	RenderSettingsModel m;
	m.blockSize              = opts.blockSize;
	m.bitDepth               = opts.bitDepth;
	m.outputFormat           = (opts.outputFormat == RenderOptions::OutputFormat::AIFF) ? 1
							 : (opts.outputFormat == RenderOptions::OutputFormat::FLAC) ? 2
							 : 0;
	m.outputSampleRate       = opts.outputSampleRate;
	m.preRollMilliseconds    = opts.preRollMilliseconds;
	m.enableInputGainStaging = opts.enableInputGainStaging;
	m.targetInputRmsDb       = opts.targetInputRmsDb;
	m.enableTailDetection    = opts.enableTailDetection;
	m.tailRmsThresholdDb     = opts.tailRmsThresholdDb;
	m.tailHoldMs             = opts.tailHoldMs;
	m.maxTailMs              = opts.maxTailMs;
	m.headroomDb             = opts.headroomDb;
	m.outputSuffix           = opts.outputSuffix.toStdString();
	m.outputDirectory        = opts.outputDirectory.getFullPathName().toStdString();
	return m;
}

RenderOptions PatchConverter::renderOptionsFromModel (const RenderSettingsModel& m)
{
	RenderOptions opts;
	opts.blockSize              = m.blockSize;
	opts.bitDepth               = m.bitDepth;
	opts.outputFormat           = (m.outputFormat == 1) ? RenderOptions::OutputFormat::AIFF
								: (m.outputFormat == 2) ? RenderOptions::OutputFormat::FLAC
								: RenderOptions::OutputFormat::WAV;
	opts.outputSampleRate       = m.outputSampleRate;
	opts.preRollMilliseconds    = m.preRollMilliseconds;
	opts.enableInputGainStaging = m.enableInputGainStaging;
	opts.targetInputRmsDb       = m.targetInputRmsDb;
	opts.enableTailDetection    = m.enableTailDetection;
	opts.tailRmsThresholdDb     = m.tailRmsThresholdDb;
	opts.tailHoldMs             = m.tailHoldMs;
	opts.maxTailMs              = m.maxTailMs;
	opts.headroomDb             = m.headroomDb;
	opts.outputSuffix           = juce::String (m.outputSuffix);
	opts.outputDirectory        = juce::File   (m.outputDirectory);
	return opts;
}

//==============================================================================
// Graph + automation -> PatchModel
//==============================================================================
PatchModel PatchConverter::toPatchModel (const NodePluginGraph&   graph,
										  AutomationUIController& automationUI,
										  const RenderOptions&    renderOptions,
										  TailPolicy              tailPolicy)
{
	PatchModel model;
	model.version        = 1;
	model.sampleRate     = graph.getCurrentSampleRate();
	model.renderSettings = renderOptionsToModel (renderOptions);
	model.tailPolicy     = tailPolicyToString (tailPolicy).toStdString();

	// ---- metadata ----
	{
		auto now = juce::Time::getCurrentTime();
		model.metadata.appVersion = "0.9.0";
		model.metadata.createdUtc = now.toISO8601 (true).toStdString();
		// patchName is left empty unless caller sets it; user can edit the file
	}


	for (auto& gn : graph.getNodes())
	{
		NodeModel nm;
		nm.nodeId = juce::String (gn.nodeID.uid).toStdString();

		// Plugin descriptor
		nm.plugin.name             = gn.description.name.toStdString();
		nm.plugin.pluginFormatName = gn.description.pluginFormatName.toStdString();
		nm.plugin.fileOrIdentifier = gn.description.fileOrIdentifier.toStdString();
		nm.plugin.manufacturerName = gn.description.manufacturerName.toStdString();
		nm.plugin.version          = gn.description.version.toStdString();
		nm.plugin.uid              = juce::String (gn.description.uniqueId).toStdString();
		nm.plugin.isInstrument     = gn.description.isInstrument;

		// Position
		nm.posX = gn.editorPosition.x;
		nm.posY = gn.editorPosition.y;

		if (gn.plugin != nullptr)
		{
			auto& params = gn.plugin->getParameters();

			// Human-readable parameter list (primary source of truth)
			for (int i = 0; i < (int) params.size(); ++i)
			{
				auto* p = params[i];
				ParameterModel pm;
				pm.id             = i;
				pm.name           = p->getName (128).toStdString();
				pm.normalizedValue = p->getValue();
				nm.parameters.push_back (pm);
			}

			// Vendor state blob — additive enhancement data only.
			// Always saved so existing patch round-trips are lossless for
			// plugins with hidden internal state.
			{
				juce::MemoryBlock stateData;
				gn.plugin->getStateInformation (stateData);
				if (stateData.getSize() > 0)
				{
					nm.vendorStateBase64 = stateData.toBase64Encoding().toStdString();
					BULK_LOG ("PatchConverter: saved vendorState for node "
							  + nm.nodeId + " (" + std::to_string (stateData.getSize()) + " bytes)");
				}
				else
				{
					BULK_LOG ("PatchConverter: vendorState empty for node " + nm.nodeId);
				}
			}

			// Automation curves
			for (int paramIdx = 0; paramIdx < (int) params.size(); ++paramIdx)
			{
				if (! automationUI.hasAutomation (gn.nodeID.uid, paramIdx)) continue;

				const AutomationCurve& curve =
					const_cast<AutomationUIController&> (automationUI)
						.getCurveForEditing (gn.nodeID.uid, paramIdx);
				if (curve.isEmpty()) continue;

				AutomationCurveModel acm;
				acm.enabled = automationUI.isEnabled (gn.nodeID.uid, paramIdx);
				for (auto& pt : curve.getPoints())
				{
					AutomationPointModel apm;
					apm.normPos = pt.normPos;
					apm.value   = pt.value;
					apm.curve   = pt.curve;
					apm.mode    = segmentModeToString (pt.mode).toStdString();
					acm.points.push_back (apm);
				}
				nm.automation.curves[std::to_string (paramIdx)] = std::move (acm);
			}
		}

		model.nodes.push_back (std::move (nm));
	}   // end for (auto& gn : graph.getNodes())

	// ---- connections ----
	for (auto& gc : graph.getConnections())
	{
		ConnectionModel cm;
		cm.fromNodeId = juce::String (gc.sourceNode.uid).toStdString();
		cm.fromPort   = gc.sourceChannel;
		cm.toNodeId   = juce::String (gc.destNode.uid).toStdString();
		cm.toPort     = gc.destChannel;

		// Per-wire gain staging profile
		auto meta = graph.getWireMetadata (gc);
		const auto& gs = meta.gainStaging;
		cm.gainStaging.enabled       = gs.enabled;
		cm.gainStaging.mode          = gainStagingModeToString (gs.mode).toStdString();
		cm.gainStaging.targetLevelDb = gs.targetLevelDb;
		cm.gainStaging.gainOffsetDb  = gs.gainOffsetDb;
		cm.gainStaging.applyPosition = gainStagingApplyPositionToString (gs.applyPosition).toStdString();
		cm.gainStaging.stereoMode    = gainStagingStereoModeToString    (gs.stereoMode).toStdString();
		cm.stereoGroupId             = meta.stereoGroupId;

		model.connections.push_back (std::move (cm));
	}

	return model;
}

//==============================================================================
// PatchModel -> Graph + automation
//==============================================================================
bool PatchConverter::fromPatchModel (const PatchModel&               model,
									  NodePluginGraph&                graph,
									  AutomationUIController&         automationUI,
									  RenderOptions&                  renderOptions,
									  juce::AudioPluginFormatManager& formatManager,
									  juce::KnownPluginList&          knownPlugins,
									  juce::String&                   errorOut,
									  TailPolicy*                     tailPolicyOut)
{
	BULK_LOG ("PatchConverter: loading patch v" + std::to_string (model.version));

	// ---- validate version ----
	if (model.version < 1)
	{
		errorOut = "Invalid patch version.";
		return false;
	}
	if (model.version > 1)
	{
		errorOut = "This patch was created with a newer version of Bulk Sample Processor.";
		return false;
	}

	// ---- restore render settings first (non-destructive) ----
	renderOptions = renderOptionsFromModel (model.renderSettings);

	// ---- clear existing graph --- (nodes & connections)
	graph.clearAllPlugins();

	// Build a map from the stored nodeId string to the newly assigned
	// NodeID so we can wire connections after creating all nodes.
	std::map<std::string, juce::AudioProcessorGraph::NodeID> nodeIdMap;

	// ---- recreate nodes ----
	for (auto& nm : model.nodes)
	{
		// Build a PluginDescription from the stored descriptor
		juce::PluginDescription desc;
		desc.name             = nm.plugin.name;
		desc.pluginFormatName = nm.plugin.pluginFormatName;
		desc.fileOrIdentifier = nm.plugin.fileOrIdentifier;
		desc.manufacturerName = nm.plugin.manufacturerName;
		desc.version          = nm.plugin.version;
		desc.uniqueId         = nm.plugin.uid.empty()
									? 0
									: nm.plugin.uid.substr (0, 9).length() > 0
										  ? std::stoi (nm.plugin.uid)
										  : 0;
		desc.isInstrument     = nm.plugin.isInstrument;

		// Try to find the plugin in the known list by identifier for improved reliability
		{
			auto types = knownPlugins.getTypes();
			for (auto& t : types)
			{
				if (t.fileOrIdentifier == desc.fileOrIdentifier
					&& t.pluginFormatName == desc.pluginFormatName)
				{
					desc = t;
					break;
				}
			}
		}

		// Instantiate
		juce::String pluginError;
		auto instance = formatManager.createPluginInstance (
			desc, 44100.0, 512, pluginError);

		if (instance == nullptr)
		{
			errorOut = "Failed to load plugin \"" + desc.name
					   + "\": " + pluginError;
			BULK_LOG ("PatchConverter: " + errorOut.toStdString());
			graph.clearAllPlugins();
			return false;
		}

		juce::Point<float> pos (nm.posX, nm.posY);
		auto graphNode = graph.addPlugin (std::move (instance), desc,
										  desc.name, pos);

		if (graphNode.nodeID.uid == 0)
		{
			errorOut = "Graph rejected plugin node: " + desc.name;
			graph.clearAllPlugins();
			return false;
		}

		// Map old nodeId → new NodeID (UIDs change on re-instantiation)
		nodeIdMap[nm.nodeId] = graphNode.nodeID;

		if (graphNode.plugin != nullptr)
		{
			// Step 1: Apply optional vendor state blob (if present).
			// This is done first so that readable parameters can override it.
			if (! nm.vendorStateBase64.empty())
			{
				juce::MemoryBlock stateData;
				if (stateData.fromBase64Encoding (nm.vendorStateBase64)
					&& stateData.getSize() > 0)
				{
					try
					{
						graphNode.plugin->setStateInformation (
							stateData.getData(), (int) stateData.getSize());
						BULK_LOG ("PatchConverter: applied vendorState for node "
								  + nm.nodeId + " (" + std::to_string (stateData.getSize()) + " bytes)");
					}
					catch (...)
					{
						BULK_LOG ("PatchConverter: WARNING — plugin rejected vendorState for node "
								  + nm.nodeId + " (continuing with parameters only)");
					}
				}
				else
				{
					BULK_LOG ("PatchConverter: WARNING — vendorState Base64 decode failed for node "
							  + nm.nodeId + " (continuing with parameters only)");
				}
			}
			else
			{
				BULK_LOG ("PatchConverter: no vendorState for node " + nm.nodeId
						  + " — restoring from parameters only");
			}

			// Step 2: Apply readable parameter values.
			// This ALWAYS runs and ALWAYS overrides whatever vendorState set.
			auto& params = graphNode.plugin->getParameters();
			for (auto& pm : nm.parameters)
			{
				if (pm.id < (int) params.size())
					params[pm.id]->setValue (pm.normalizedValue);
			}
		}

		BULK_LOG ("PatchConverter: loaded node " + nm.nodeId
				  + " -> " + std::to_string (graphNode.nodeID.uid)
				  + " (" + desc.name.toStdString() + ")");
	}

	// ---- restore automation (old uid -> new uid via nodeIdMap) ----
	for (auto& nm : model.nodes)
	{
		auto it = nodeIdMap.find (nm.nodeId);
		if (it == nodeIdMap.end()) continue;

		juce::uint32 newUid = it->second.uid;

		for (auto& [paramKeyStr, acm] : nm.automation.curves)
		{
			if (acm.points.empty()) continue;

			int paramIdx = 0;
			try { paramIdx = std::stoi (paramKeyStr); }
			catch (...) { continue; }

			AutomationCurve& curve = automationUI.getCurveForEditing (newUid, paramIdx);
			curve.clearPoints();
			for (auto& apt : acm.points)
			{
				SegmentMode mode = segmentModeFromString (juce::String (apt.mode));
				curve.addPoint (apt.normPos, apt.value, apt.curve, mode);
			}
			automationUI.setEnabled (newUid, paramIdx, acm.enabled);
		}
	}

	// ---- recreate connections ----
	for (auto& cm : model.connections)
	{
		auto fromIt = nodeIdMap.find (cm.fromNodeId);
		auto toIt   = nodeIdMap.find (cm.toNodeId);

		// Handle IO nodes: their IDs are stable and can be looked up by
		// checking if the stored ID matches the current built-in node IDs.
		// If not in our rebuilt map, check for the audio-in/out special nodes.
		juce::AudioProcessorGraph::NodeID fromID, toID;
		bool fromFound = false, toFound = false;

		if (fromIt != nodeIdMap.end())
		{
			fromID = fromIt->second;
			fromFound = true;
		}
		else
		{
			// Might be the audio-input built-in node
			juce::uint32 uid = (juce::uint32) std::stoul (cm.fromNodeId);
			if (uid == graph.getAudioInputNodeID().uid)
			{
				fromID = graph.getAudioInputNodeID();
				fromFound = true;
			}
		}

		if (toIt != nodeIdMap.end())
		{
			toID = toIt->second;
			toFound = true;
		}
		else
		{
			juce::uint32 uid = (juce::uint32) std::stoul (cm.toNodeId);
			if (uid == graph.getAudioOutputNodeID().uid)
			{
				toID = graph.getAudioOutputNodeID();
				toFound = true;
			}
		}

		if (! fromFound || ! toFound)
		{
			BULK_LOG ("PatchConverter: skipping connection "
					  + cm.fromNodeId + " -> " + cm.toNodeId
					  + " (node not found in rebuilt graph)");
			continue;
		}

		GraphConnection gc;
		gc.sourceNode    = fromID;
		gc.sourceChannel = cm.fromPort;
		gc.destNode      = toID;
		gc.destChannel   = cm.toPort;

		if (! graph.addConnection (gc))
		{
			BULK_LOG ("PatchConverter: could not add connection "
					  + cm.fromNodeId + ":" + std::to_string (cm.fromPort)
					  + " -> " + cm.toNodeId + ":" + std::to_string (cm.toPort));
		}
		else
		{
			// Restore per-wire metadata whenever anything non-default is stored
			if (cm.gainStaging.enabled
				|| cm.gainStaging.mode          != "RMSNormalize"
				|| cm.gainStaging.targetLevelDb != -18.0f
				|| cm.gainStaging.gainOffsetDb  !=   0.0f
				|| cm.gainStaging.applyPosition != "PrePlugin"
				|| cm.gainStaging.stereoMode    != "Linked"
				|| cm.stereoGroupId >= 0)
			{
				WireMetadata meta;
				auto& gs = meta.gainStaging;
				gs.enabled       = cm.gainStaging.enabled;
				gs.mode          = gainStagingModeFromString      (juce::String (cm.gainStaging.mode));
				gs.targetLevelDb = cm.gainStaging.targetLevelDb;
				gs.gainOffsetDb  = cm.gainStaging.gainOffsetDb;
				gs.applyPosition = gainStagingApplyPositionFromString (juce::String (cm.gainStaging.applyPosition));
				gs.stereoMode    = gainStagingStereoModeFromString    (juce::String (cm.gainStaging.stereoMode));
				meta.stereoGroupId = cm.stereoGroupId;
				graph.setWireMetadata (gc, meta);
			}
		}
	}

	BULK_LOG ("PatchConverter: patch loaded successfully. "
			  + std::to_string (model.nodes.size()) + " nodes, "
			  + std::to_string (model.connections.size()) + " connections.");

	// Ensure every implicit L/R wire pair has a stereo group ID — patches saved
	// before stereo-group support was added will have stereoGroupId = -1.
	graph.assignMissingStereoGroups();

	if (tailPolicyOut != nullptr)
		*tailPolicyOut = tailPolicyFromString (juce::String (model.tailPolicy));

	errorOut = {};
	return true;
}
