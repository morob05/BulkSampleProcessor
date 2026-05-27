/*
  ==============================================================================
	ParameterAutomation.h
	Stores a time-based automation curve for a single plugin parameter.
	Uses linear segments (time_sec -> normalised_value 0..1).
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "RenderTimeline.h"

//==============================================================================
/** Per-segment interpolation mode. */
enum class SegmentMode { Linear, Curve, SCurve, Stepped };

inline String segmentModeToString (SegmentMode m)
{
	switch (m)
	{
		case SegmentMode::Curve:   return "Curve";
		case SegmentMode::SCurve:  return "SCurve";
		case SegmentMode::Stepped: return "Stepped";
		default:                   return "Linear";
	}
}

inline SegmentMode segmentModeFromString (const String& s)
{
	if (s == "Curve")   return SegmentMode::Curve;
	if (s == "SCurve")  return SegmentMode::SCurve;
	if (s == "Stepped") return SegmentMode::Stepped;
	return SegmentMode::Linear;
}

//==============================================================================
/** One keyframe on an automation curve. */
struct AutomationPoint
{
	double normPos  = 0.0;  ///< Normalised position in file: 0 = start, 1 = end
	float  value    = 0.0f; ///< Normalised parameter value 0..1
	float       curve = 0.0f;                ///< Curvature of the outgoing segment: 0=neutral, +/-1=max bend
	SegmentMode mode  = SegmentMode::Linear; ///< Interpolation mode for the outgoing segment
};

//==============================================================================
/**
	A single automation lane: maps from normalised position (0..1) -> normalised value.
	The normalised x-axis means 0 = start of file, 1 = end of file, regardless of duration.
	Interpolates linearly between keyframes.
*/
class AutomationCurve
{
public:
	AutomationCurve() = default;

	/** Adds a point at the given normalised position (0..1).
		curveVal is the curvature of the outgoing segment, clamped to [-1, 1].
		segMode is the interpolation mode for the outgoing segment. */
	void addPoint (double normPos, float normalisedValue, float curveVal = 0.0f,
				   SegmentMode segMode = SegmentMode::Linear)
	{
		AutomationPoint pt;
		pt.normPos = jmax (0.0, normPos);          // allow > 1.0 for tail region
		pt.value   = jlimit (0.0f, 1.0f, normalisedValue);
		pt.curve   = jlimit (-1.0f, 1.0f, curveVal);
		pt.mode    = segMode;
		auto it = std::lower_bound (points.begin(), points.end(), pt,
			[] (const AutomationPoint& a, const AutomationPoint& b)
			{ return a.normPos < b.normPos; });
		points.insert (it, pt);
	}

	/** Sets the curvature of the segment starting at segmentIndex. Safe no-op if out of range. */
	void setCurvature (int segmentIndex, float c)
	{
		if (segmentIndex >= 0 && segmentIndex < (int) points.size())
			points[(size_t) segmentIndex].curve = jlimit (-1.0f, 1.0f, c);
	}

	/** Sets the interpolation mode of the segment starting at segmentIndex. */
	void setSegmentMode (int segmentIndex, SegmentMode m)
	{
		if (segmentIndex >= 0 && segmentIndex < (int) points.size())
			points[(size_t) segmentIndex].mode = m;
	}

	/** Resets the segment at segmentIndex back to default linear with no curvature. */
	void resetSegment (int segmentIndex)
	{
		if (segmentIndex >= 0 && segmentIndex < (int) points.size())
		{
			points[(size_t) segmentIndex].curve = 0.0f;
			points[(size_t) segmentIndex].mode  = SegmentMode::Linear;
		}
	}

	void clearPoints()  { points.clear(); }
	bool isEmpty() const { return points.empty(); }

	/** Evaluates the curve at the given normalised position.
		  t < 0       — clamped to 0.0 (pre-roll)
		  0 ≤ t ≤ 1   — normal segment interpolation
		  t > 1       — Hold: returns last value (t clamped to last point).
						Extend: evaluates normally if curve has points beyond 1.0.

		Both Hold and Extend work without knowing the TailPolicy here:
		callers simply pass the t computed by RenderTimeline, which already
		clamps to 1.0 for Hold policy.  Extend callers pass t > 1.0, which
		this method evaluates normally (the last point's value is returned if
		no points exist beyond t). */
	float evaluate (double normPos) const
	{
		if (points.empty())     return 0.0f;
		if (points.size() == 1) return points.front().value;

		if (normPos <= points.front().normPos) return points.front().value;
		if (normPos >= points.back().normPos)  return points.back().value;

		AutomationPoint probe; probe.normPos = normPos;
		auto it = std::lower_bound (points.begin(), points.end(), probe,
			[] (const AutomationPoint& a, const AutomationPoint& b)
			{ return a.normPos < b.normPos; });

		if (it == points.begin()) return it->value;

		auto next = it;
		auto prev = std::prev (it);

		// Stepped: hold previous value until next point
		if (prev->mode == SegmentMode::Stepped)
			return prev->value;

		double t = (normPos - prev->normPos) / (next->normPos - prev->normPos);

		switch (prev->mode)
		{
			case SegmentMode::Curve:
			{
				// Exponential remap: t' = t^(2^(c*4))
				if (std::abs (prev->curve) > 1e-4f)
				{
					double exponent = std::pow (2.0, (double) prev->curve * 4.0);
					t = std::pow (t, exponent);
				}
				break;
			}
			case SegmentMode::SCurve:
			{
				// Smoothstep blended with linear: result = lerp(t, smooth, amount)
				double smooth = t * t * (3.0 - 2.0 * t);
				double amount = (double) std::abs (prev->curve);
				t = t + (smooth - t) * amount;
				break;
			}
			default: break; // Linear: t unchanged
		}

		return (float) (prev->value + t * (double) (next->value - prev->value));
	}

	const std::vector<AutomationPoint>& getPoints() const { return points; }

	std::unique_ptr<XmlElement> createXml (const String& tagName) const
	{
		auto xml = std::make_unique<XmlElement> (tagName);
		for (auto& pt : points)
		{
			auto* p = xml->createNewChildElement ("Pt");
			p->setAttribute ("t", pt.normPos);
			p->setAttribute ("v", (double) pt.value);
			if (std::abs (pt.curve) > 1e-5f)
				p->setAttribute ("c", (double) pt.curve);
			if (pt.mode != SegmentMode::Linear)
				p->setAttribute ("mode", segmentModeToString (pt.mode));
		}
		return xml;
	}

	void restoreFromXml (const XmlElement& xml)
	{
		points.clear();
		for (auto* p : xml.getChildIterator())
		{
			if (p->hasTagName ("Pt"))
			{
				float c = (float) p->getDoubleAttribute ("c", 0.0);
				// Backward compat: old files had no mode attr; if curve!=0 it was Curve mode.
				SegmentMode m = p->hasAttribute ("mode")
					? segmentModeFromString (p->getStringAttribute ("mode"))
					: (std::abs (c) > 1e-5f ? SegmentMode::Curve : SegmentMode::Linear);
				addPoint (p->getDoubleAttribute ("t"),
						  (float) p->getDoubleAttribute ("v"),
						  c, m);
			}
		}
	}

private:
	std::vector<AutomationPoint> points;
};

//==============================================================================
/**
	Holds automation curves for all parameters of one plugin node in the graph.
	targetNodeId stores the NodeID::uid of the target graph node.
*/
struct PluginAutomation
{
	int targetNodeId = -1;

	/** paramIndex -> AutomationCurve. */
	std::map<int, AutomationCurve> curves;

	AutomationCurve& getCurve (int paramIndex) { return curves[paramIndex]; }

	bool hasCurve (int paramIndex) const
	{
		auto it = curves.find (paramIndex);
		return it != curves.end() && !it->second.isEmpty();
	}

	std::unique_ptr<XmlElement> createXml() const
	{
		auto xml = std::make_unique<XmlElement> ("PluginAutomation");
		xml->setAttribute ("targetNodeId", targetNodeId);
		for (auto& [idx, crv] : curves)
		{
			if (!crv.isEmpty())
			{
				auto* c = xml->createNewChildElement ("Curve");
				c->setAttribute ("paramIndex", idx);
				for (auto& pt : crv.getPoints())
				{
					auto* p = c->createNewChildElement ("Pt");
					p->setAttribute ("t", pt.normPos);
					p->setAttribute ("v", (double) pt.value);
					if (std::abs (pt.curve) > 1e-5f)
						p->setAttribute ("c", (double) pt.curve);
					if (pt.mode != SegmentMode::Linear)
						p->setAttribute ("mode", segmentModeToString (pt.mode));
				}
			}
		}
		return xml;
	}

	static PluginAutomation fromXml (const XmlElement& xml)
	{
		PluginAutomation pa;
		// Backward compat: new files use "targetNodeId", old files used "slotIndex"
		if (xml.hasAttribute ("targetNodeId"))
			pa.targetNodeId = xml.getIntAttribute ("targetNodeId", -1);
		else
			pa.targetNodeId = xml.getIntAttribute ("slotIndex", -1);
		for (auto* c : xml.getChildIterator())
		{
			if (! c->hasTagName ("Curve")) continue;
			int paramIdx = c->getIntAttribute ("paramIndex");
			for (auto* p : c->getChildIterator())
			{
				if (p->hasTagName ("Pt"))
				{
					float cv = (float) p->getDoubleAttribute ("c", 0.0);
					SegmentMode m = p->hasAttribute ("mode")
						? segmentModeFromString (p->getStringAttribute ("mode"))
						: (std::abs (cv) > 1e-5f ? SegmentMode::Curve : SegmentMode::Linear);
					pa.curves[paramIdx].addPoint (
						p->getDoubleAttribute ("t"),
						(float) p->getDoubleAttribute ("v"),
						cv, m);
				}
			}
		}
		return pa;
	}
};

//==============================================================================
/**
	Applies time-based parameter automation to a PluginChain during offline rendering.
	Call applyAtTime() once per rendered block.
*/
class ParameterAutomationController
{
public:
	ParameterAutomationController() = default;

	/** Adds/replaces automation for one graph node. */
	void setPluginAutomation (PluginAutomation automation)
	{
		auto idx = automation.targetNodeId;
		for (auto& pa : automationList)
		{
			if (pa.targetNodeId == idx)
			{
				pa = std::move (automation);
				return;
			}
		}
		automationList.push_back (std::move (automation));
	}

	void clearAll() { automationList.clear(); }

	/**
		Must be called once per block during rendering.
		@param chain    The PluginChain being rendered.
		@param normPos  Normalised playback position for the current block: 0 = start, 1 = end.
					   Computed by the renderer as: elapsedSamples / totalSamples.
	*/
	void applyAtNormalisedTime (class PluginChain& chain, double normPos) const;

	/**
		RenderTimeline overload — preferred for new code.
		Computes normalised t from samplePos using the timeline, then applies.
	*/
	void applyAtTime (class PluginChain& chain,
					  const RenderTimeline& timeline,
					  int64_t samplePos) const
	{
		applyAtNormalisedTime (chain, timeline.normalisedPositionForSample (samplePos));
	}

	/**
		Graph-native overload: applies automation against a NodePluginGraph.
		Each PluginAutomation in the list uses targetNodeId as a NodeID uid.
	*/
	void applyAtNormalisedTime (class NodePluginGraph& graph, double normPos) const;

	/**
		RenderTimeline overload for the graph path — preferred for new code.
	*/
	void applyAtTime (class NodePluginGraph& graph,
					  const RenderTimeline&  timeline,
					  int64_t samplePos) const
	{
		applyAtNormalisedTime (graph, timeline.normalisedPositionForSample (samplePos));
	}

	std::unique_ptr<XmlElement> createXml() const
	{
		auto xml = std::make_unique<XmlElement> ("Automation");
		for (auto& pa : automationList)
			xml->addChildElement (pa.createXml().release());
		return xml;
	}

	void restoreFromXml (const XmlElement& xml)
	{
		automationList.clear();
		for (auto* pa : xml.getChildIterator())
		{
			if (pa->hasTagName ("PluginAutomation"))
				automationList.push_back (PluginAutomation::fromXml (*pa));
		}
	}

private:
	std::vector<PluginAutomation> automationList;
};
