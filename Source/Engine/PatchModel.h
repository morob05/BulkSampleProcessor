/*
  ==============================================================================
	PatchModel.h
	Pure-data representation of a complete .bspatch project.

	NO JUCE headers are included here so that this model can be used
	independently of the runtime engine (e.g. from scripts or tests).
  ==============================================================================
*/

#pragma once

#include <string>
#include <vector>
#include <map>

//==============================================================================
/** Render settings that are persisted inside the patch. */
struct RenderSettingsModel
{
	int    blockSize             = 512;
	int    bitDepth              = 24;
	int    outputFormat          = 0;       ///< 0 = WAV, 1 = AIFF
	double outputSampleRate      = 0.0;     ///< 0 = keep source rate

	int    preRollMilliseconds   = 100;

	bool   enableInputGainStaging = true;
	float  targetInputRmsDb       = -18.0f;

	bool   enableTailDetection    = true;
	float  tailRmsThresholdDb     = -70.0f;
	int    tailHoldMs             = 400;
	int    maxTailMs              = 10000;

	double headroomDb             = -0.1;
	std::string outputSuffix;
	std::string outputDirectory;
};

//==============================================================================
/** Identity of one plugin — enough to re-instantiate it deterministically. */
struct PluginDescriptorModel
{
	std::string name;
	std::string pluginFormatName;   ///< "VST3", "AU", "LV2", …
	std::string fileOrIdentifier;   ///< platform path / AU component string / LV2 URI
	std::string manufacturerName;
	std::string version;
	std::string uid;                ///< uniqueId decimal string (VST3 hash, etc.)
	bool        isInstrument = false;
};

//==============================================================================
/** One keyframe on an automation lane. */
struct AutomationPointModel
{
	double      normPos = 0.0;   ///< normalised position 0..1
	float       value   = 0.0f;  ///< normalised value 0..1
	float       curve   = 0.0f;  ///< curvature −1..1
	std::string mode    = "Linear"; ///< "Linear" | "Curve" | "SCurve" | "Stepped"
};

/** All keyframes for one parameter lane. */
struct AutomationCurveModel
{
	bool                              enabled = false;
	std::vector<AutomationPointModel> points;
};

/** All automation lanes for one node.
	Key = parameter index (as string, e.g. "0", "12"). */
struct AutomationModel
{
	std::map<std::string, AutomationCurveModel> curves;
};

//==============================================================================
/** One parameter entry — fully human-readable. */
struct ParameterModel
{
	int         id             = 0;     ///< parameter index (matches JUCE param index)
	std::string name;                   ///< display name (informational only)
	float       normalizedValue = 0.0f; ///< 0..1
};

//==============================================================================
/** One plugin node in the graph. */
struct NodeModel
{
	std::string nodeId;          ///< decimal uint32 from NodeID::uid

	PluginDescriptorModel plugin;

	float posX = 0.0f;
	float posY = 0.0f;

	/** All parameters, ordered by index. Primary source of truth. */
	std::vector<ParameterModel> parameters;

	/** Optional vendor plugin state blob (Base64-encoded MemoryBlock).
		Written on every save; ignored / skipped on load if absent or malformed.
		Readable parameters ALWAYS override this after it is applied. */
	std::string vendorStateBase64;

	AutomationModel automation;
};

//==============================================================================
/**
	Human-readable gain staging profile stored per connection in .bspatch.
	String enums match the C++ enum names in GraphConnection.h exactly.
*/
struct GainStagingProfileModel
{
	bool        enabled       = false;
	std::string mode          = "RMSNormalize";
	float       targetLevelDb = -18.0f;
	float       gainOffsetDb  =   0.0f;
	std::string applyPosition = "PrePlugin";
	std::string stereoMode    = "Linked";
};

//==============================================================================
/** A directed connection between two node ports. */
struct ConnectionModel
{
	std::string fromNodeId;
	int         fromPort    = 0;

	std::string toNodeId;
	int         toPort      = 0;

	/** Full gain staging profile for this wire.
		On load: if legacy `autoGainStagingEnabled` is present and true,
		gainStaging.enabled is set to true with mode=RMSNormalize / -18 dB. */
	GainStagingProfileModel gainStaging;

	/** Shared ID linking a L/R stereo wire pair.  -1 = not part of a pair. */
	int         stereoGroupId = -1;
};

//==============================================================================
//==============================================================================
/** Informational metadata block — does NOT affect DSP behaviour. */
struct PatchMetadataModel
{
	std::string patchName;     ///< human-editable patch name
	std::string appVersion;    ///< auto-generated on save
	std::string createdUtc;    ///< ISO-8601 timestamp, auto-generated on save
};

//==============================================================================
/** Top-level patch model — the single source of truth for a .bspatch file. */
struct PatchModel
{
	int    version      = 1;
	double sampleRate   = 44100.0;
	float  inputGainDb  = 0.0f;

	/** Automation tail policy: "Hold" (default) or "Extend".
		Controls what automation does when the playhead passes the end of the
		input file into the tail region. */
	std::string tailPolicy = "Hold";

	PatchMetadataModel       metadata;
	RenderSettingsModel      renderSettings;
	std::vector<NodeModel>   nodes;
	std::vector<ConnectionModel> connections;
};
