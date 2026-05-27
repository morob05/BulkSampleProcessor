/*
  ==============================================================================
	GraphConnection.h
	A directed audio connection between two nodes in the NodePluginGraph.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>

//==============================================================================
/**
	Gain staging mode applied to audio flowing through one wire.
*/
enum class GainStagingMode
{
	Off,
	RMSNormalize,   ///< normalise RMS to targetLevelDb  (default)
	PeakNormalize,  ///< normalise peak to targetLevelDb
	SoftLimiter,    ///< gentle limiter (knee at targetLevelDb)
	FixedGain       ///< static gainOffsetDb trim
};

/** Where in the signal path gain staging is applied.
 *
 *  CURRENT STATUS: PostPlugin is modelled and preserved in serialization but
 *  is NOT yet implemented as a distinct physical topology.  Both PrePlugin and
 *  PostPlugin currently result in the same physical insertion (before the
 *  destination node).  PostPlugin true semantics (after the source node, with
 *  fan-out management) are deferred.
 *  TODO: implement PostPlugin physical topology in rebuildGainStageNode().
 */
enum class GainStagingApplyPosition { PrePlugin, PostPlugin };

/** How L and R are treated when the wire is part of a stereo pair. */
enum class GainStagingStereoMode { Linked, Independent };

//==============================================================================
/** String <-> enum helpers so serialisation stays human-readable. */
inline juce::String gainStagingModeToString (GainStagingMode m)
{
	switch (m)
	{
		case GainStagingMode::Off:           return "Off";
		case GainStagingMode::RMSNormalize:  return "RMSNormalize";
		case GainStagingMode::PeakNormalize: return "PeakNormalize";
		case GainStagingMode::SoftLimiter:   return "SoftLimiter";
		case GainStagingMode::FixedGain:     return "FixedGain";
		default:                             return "Off";
	}
}

inline GainStagingMode gainStagingModeFromString (const juce::String& s)
{
	if (s == "RMSNormalize")  return GainStagingMode::RMSNormalize;
	if (s == "PeakNormalize") return GainStagingMode::PeakNormalize;
	if (s == "SoftLimiter")   return GainStagingMode::SoftLimiter;
	if (s == "FixedGain")     return GainStagingMode::FixedGain;
	return GainStagingMode::Off;
}

inline juce::String gainStagingApplyPositionToString (GainStagingApplyPosition p)
{
	return (p == GainStagingApplyPosition::PrePlugin) ? "PrePlugin" : "PostPlugin";
}

inline GainStagingApplyPosition gainStagingApplyPositionFromString (const juce::String& s)
{
	return (s == "PostPlugin") ? GainStagingApplyPosition::PostPlugin
							   : GainStagingApplyPosition::PrePlugin;
}

inline juce::String gainStagingStereoModeToString (GainStagingStereoMode m)
{
	return (m == GainStagingStereoMode::Independent) ? "Independent" : "Linked";
}

inline GainStagingStereoMode gainStagingStereoModeFromString (const juce::String& s)
{
	return (s == "Independent") ? GainStagingStereoMode::Independent
								: GainStagingStereoMode::Linked;
}

//==============================================================================
/**
	Full gain staging profile for a single wire.

	Default-constructed = disabled (no processing).
	Changing `enabled` to true with the default mode applies -18 dB RMS normalisation.
*/
struct GainStagingProfile
{
	bool   enabled       = false;
	GainStagingMode         mode          = GainStagingMode::RMSNormalize;
	float  targetLevelDb = -18.0f;   ///< target for RMS/Peak/Limiter modes
	float  gainOffsetDb  =   0.0f;   ///< trim used in FixedGain mode (and as additive offset)
	GainStagingApplyPosition applyPosition = GainStagingApplyPosition::PrePlugin;
	GainStagingStereoMode    stereoMode    = GainStagingStereoMode::Linked;

	bool operator== (const GainStagingProfile& o) const noexcept
	{
		return enabled       == o.enabled
			&& mode          == o.mode
			&& targetLevelDb == o.targetLevelDb
			&& gainOffsetDb  == o.gainOffsetDb
			&& applyPosition == o.applyPosition
			&& stereoMode    == o.stereoMode;
	}

	bool isActive() const noexcept
	{
		return enabled && mode != GainStagingMode::Off;
	}
};

//==============================================================================
/**
	Per-wire metadata stored alongside each connection.
	Does NOT affect JUCE graph routing — purely engine-side data and UI state.
*/
struct WireMetadata
{
	/** Full configurable gain staging profile for this wire.
		Replaces the old `autoGainStagingEnabled` bool. */
	GainStagingProfile gainStaging;

	/** Links this wire to its stereo counterpart (same value on both
		wires of a L/R pair).  -1 means "not part of a stereo pair". */
	int stereoGroupId = -1;

	// -----------------------------------------------------------------------
	// Legacy accessor kept so existing call-sites still compile while
	// they are migrated.  Will be removed in a future cleanup pass.
	// -----------------------------------------------------------------------
	bool autoGainStagingEnabled_compat() const { return gainStaging.enabled; }
};

//==============================================================================
/**
	Represents a single audio-channel connection between two nodes.
	Phase 1: stereo only, so channel indices are 0 (L) or 1 (R).
*/
struct GraphConnection
{
	juce::AudioProcessorGraph::NodeID sourceNode {};
	int sourceChannel = 0;

	juce::AudioProcessorGraph::NodeID destNode {};
	int destChannel = 0;

	bool operator== (const GraphConnection& other) const noexcept
	{
		return sourceNode    == other.sourceNode
			&& sourceChannel == other.sourceChannel
			&& destNode      == other.destNode
			&& destChannel   == other.destChannel;
	}

	bool operator< (const GraphConnection& o) const noexcept
	{
		if (sourceNode.uid   != o.sourceNode.uid)   return sourceNode.uid   < o.sourceNode.uid;
		if (sourceChannel    != o.sourceChannel)    return sourceChannel    < o.sourceChannel;
		if (destNode.uid     != o.destNode.uid)     return destNode.uid     < o.destNode.uid;
		return destChannel < o.destChannel;
	}

	//==========================================================================
	std::unique_ptr<juce::XmlElement> createXml() const
	{
		auto xml = std::make_unique<juce::XmlElement> ("Connection");
		xml->setAttribute ("srcNode",    (int) sourceNode.uid);
		xml->setAttribute ("srcChannel", sourceChannel);
		xml->setAttribute ("dstNode",    (int) destNode.uid);
		xml->setAttribute ("dstChannel", destChannel);
		return xml;
	}

	static GraphConnection fromXml (const juce::XmlElement& xml)
	{
		GraphConnection c;
		c.sourceNode.uid    = (juce::uint32) xml.getIntAttribute ("srcNode");
		c.sourceChannel     = xml.getIntAttribute ("srcChannel");
		c.destNode.uid      = (juce::uint32) xml.getIntAttribute ("dstNode");
		c.destChannel       = xml.getIntAttribute ("dstChannel");
		return c;
	}
};
