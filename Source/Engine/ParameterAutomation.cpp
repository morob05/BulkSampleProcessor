/*
  ==============================================================================
	ParameterAutomation.cpp
  ==============================================================================
*/

#include "ParameterAutomation.h"
#include "PluginChain.h"
#include "NodePluginGraph.h"
#include "../BulkLogger.h"

void ParameterAutomationController::applyAtNormalisedTime (PluginChain& chain, double normPos) const
{
	for (auto& pa : automationList)
	{
		auto* instance = chain.getPluginInstance (pa.targetNodeId);
		if (instance == nullptr) continue;

		auto& params = instance->getParameters();

		for (auto& [paramIdx, curve] : pa.curves)
		{
			if (paramIdx >= 0 && paramIdx < params.size())
			{
				float val = curve.evaluate (normPos);
				params[paramIdx]->setValue (val);
			}
		}
	}
}

void ParameterAutomationController::applyAtNormalisedTime (NodePluginGraph& graph, double normPos) const
{
	for (auto& pa : automationList)
	{
		juce::AudioProcessorGraph::NodeID nodeID;
		nodeID.uid = (juce::uint32) pa.targetNodeId;

		auto* instance = graph.getPluginForNode (nodeID);
		if (instance == nullptr) continue;

		auto& params = instance->getParameters();

		for (auto& [paramIdx, curve] : pa.curves)
		{
			if (paramIdx >= 0 && paramIdx < params.size())
			{
				float val = curve.evaluate (normPos);
				params[paramIdx]->setValue (val);
			}
		}
	}
}
