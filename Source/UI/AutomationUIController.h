/*
  ==============================================================================
	AutomationUIController.h
	Binding layer between the Automation UI and the graph engine.
	Keys all automation data by NodeID::uid (stored in targetNodeId) so it
	works directly with NodePluginGraph without any PluginChain dependency.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "../Engine/NodePluginGraph.h"
#include "../Engine/ParameterAutomation.h"
#include "../BulkLogger.h"

//==============================================================================
/**
	Connects the automation UI to the NodePluginGraph engine.
	Holds a reference to the shared ParameterAutomationController and
	the NodePluginGraph so that UI components can read and write curves
	without touching the engine directly.
	All entries are keyed by NodeID::uid (stored in the targetNodeId field).
*/
class AutomationUIController
{
public:
	//==========================================================================
	AutomationUIController (NodePluginGraph&               graph_,
							ParameterAutomationController& controller_)
		: graph (graph_), controller (controller_)
	{}

	//==========================================================================
	/** Returns the AutomationCurve for the given node / parameter, creating
		an empty one if it does not exist yet. */
	AutomationCurve& getCurveForEditing (juce::uint32 nodeUid, int paramIndex)
	{
		for (auto& pa : automationList)
			if ((juce::uint32) pa.targetNodeId == nodeUid)
				return pa.getCurve (paramIndex);

		PluginAutomation pa;
		pa.targetNodeId = (int) nodeUid;
		automationList.push_back (std::move (pa));
		return automationList.back().getCurve (paramIndex);
	}

	/** Returns true if a non-empty curve exists for this node / parameter. */
	bool hasAutomation (juce::uint32 nodeUid, int paramIndex) const
	{
		for (auto& pa : automationList)
			if ((juce::uint32) pa.targetNodeId == nodeUid)
				return pa.hasCurve (paramIndex);
		return false;
	}

	/** Returns true if automation is enabled for this node / parameter. */
	bool isEnabled (juce::uint32 nodeUid, int paramIndex) const
	{
		auto key = makeKey (nodeUid, paramIndex);
		auto it  = enabledMap.find (key);
		return it != enabledMap.end() ? it->second : false;
	}

	/** Enables or disables automation for this node / parameter. */
	void setEnabled (juce::uint32 nodeUid, int paramIndex, bool enabled)
	{
		enabledMap[makeKey (nodeUid, paramIndex)] = enabled;
		pushToEngine();
		setDirty();
	}

	/** Called by the curve editor whenever a point is added, moved, or removed. */
	void curveModified (juce::uint32 nodeUid, int paramIndex)
	{
		for (auto& pa : automationList)
		{
			if ((juce::uint32) pa.targetNodeId == nodeUid)
			{
				auto it = pa.curves.find (paramIndex);
				if (it != pa.curves.end() && ! it->second.isEmpty())
					enabledMap[makeKey (nodeUid, paramIndex)] = true;
				break;
			}
		}
		pushToEngine();
		setDirty();
	}

	/** Clears all automation for one node (e.g. when a plugin is removed). */
	void clearNode (juce::uint32 nodeUid)
	{
		automationList.erase (
			std::remove_if (automationList.begin(), automationList.end(),
				[nodeUid] (const PluginAutomation& pa)
				{ return (juce::uint32) pa.targetNodeId == nodeUid; }),
			automationList.end());

		for (auto it = enabledMap.begin(); it != enabledMap.end(); )
		{
			if ((juce::uint32)(it->first >> 16) == nodeUid)
				it = enabledMap.erase (it);
			else
				++it;
		}
		pushToEngine();
		setDirty();
	}

	std::unique_ptr<XmlElement> createXml() const
	{
		auto xml = std::make_unique<XmlElement> ("AutomationUI");
		for (auto& pa : automationList)
		{
			auto* paEl = xml->createNewChildElement ("PluginAutomation");
			paEl->setAttribute ("nodeUid", (int) pa.targetNodeId);

			for (auto& [paramIdx, curve] : pa.curves)
			{
				if (curve.isEmpty()) continue;
				auto* paramEl = paEl->createNewChildElement ("Parameter");
				paramEl->setAttribute ("index",   paramIdx);
				paramEl->setAttribute ("enabled", isEnabled ((juce::uint32) pa.targetNodeId, paramIdx));

				auto* curveEl = paramEl->createNewChildElement ("Curve");
				for (auto& pt : curve.getPoints())
				{
					auto* ptEl = curveEl->createNewChildElement ("Point");
					ptEl->setAttribute ("x", pt.normPos);
					ptEl->setAttribute ("y", (double) pt.value);
					if (std::abs (pt.curve) > 1e-5f)
						ptEl->setAttribute ("c", (double) pt.curve);
					if (pt.mode != SegmentMode::Linear)
						ptEl->setAttribute ("mode", segmentModeToString (pt.mode));
				}
			}
		}
		return xml;
	}

	void restoreFromXml (const XmlElement& xml)
	{
		automationList.clear();
		enabledMap.clear();

		for (auto* paEl : xml.getChildIterator())
		{
			if (! paEl->hasTagName ("PluginAutomation")) continue;
			PluginAutomation pa;
			pa.targetNodeId = paEl->getIntAttribute ("nodeUid", -1);

			for (auto* paramEl : paEl->getChildIterator())
			{
				if (! paramEl->hasTagName ("Parameter")) continue;
				int  idx     = paramEl->getIntAttribute ("index");
				bool enabled = paramEl->getBoolAttribute ("enabled", false);
				enabledMap[makeKey ((juce::uint32) pa.targetNodeId, idx)] = enabled;

				if (auto* curveEl = paramEl->getChildByName ("Curve"))
				{
					for (auto* ptEl : curveEl->getChildIterator())
					{
						if (ptEl->hasTagName ("Point"))
						{
							float cv = (float) ptEl->getDoubleAttribute ("c", 0.0);
							SegmentMode m = ptEl->hasAttribute ("mode")
								? segmentModeFromString (ptEl->getStringAttribute ("mode"))
								: (std::abs (cv) > 1e-5f ? SegmentMode::Curve : SegmentMode::Linear);
							pa.curves[idx].addPoint (
									ptEl->getDoubleAttribute ("x"),
									(float) ptEl->getDoubleAttribute ("y"),
									cv, m);
						}
					}
				}
			}
			automationList.push_back (std::move (pa));
		}
		pushToEngine();
		isDirty = false;
	}

	//==========================================================================
	bool dirty() const { return isDirty; }
	void clearDirty()  { isDirty = false; }

private:
	//==========================================================================
	NodePluginGraph&               graph;
	ParameterAutomationController& controller;

	std::vector<PluginAutomation> automationList;
	std::map<int64_t, bool>       enabledMap;   // key = makeKey(uid, param)
	bool                          isDirty = false;

	static int64_t makeKey (juce::uint32 nodeUid, int paramIndex) noexcept
	{
		return ((int64_t) nodeUid << 16) | (paramIndex & 0xFFFF);
	}

	void setDirty() { isDirty = true; }

	void pushToEngine()
	{
		controller.clearAll();
		int totalPushed = 0;

		for (auto& pa : automationList)
		{
			PluginAutomation enginePA;
			enginePA.targetNodeId = pa.targetNodeId;

			for (auto& [paramIdx, curve] : pa.curves)
			{
				if (! curve.isEmpty() && isEnabled ((juce::uint32) pa.targetNodeId, paramIdx))
				{
					enginePA.curves[paramIdx] = curve;
					++totalPushed;
					BULK_LOG ("AutomationUI pushToEngine: nodeUid=" + String (pa.targetNodeId)
							  + " param=" + String (paramIdx)
							  + " points=" + String ((int) curve.getPoints().size()));
				}
			}
			controller.setPluginAutomation (std::move (enginePA));
		}

		if (totalPushed == 0)
			BULK_LOG ("AutomationUI pushToEngine: nothing enabled/non-empty to push");
	}

	JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AutomationUIController)
};
