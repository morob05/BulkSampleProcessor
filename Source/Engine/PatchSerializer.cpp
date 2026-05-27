/*
  ==============================================================================
	PatchSerializer.cpp
  ==============================================================================
*/

#include "PatchSerializer.h"
#include <cmath>
#include <iomanip>
#include <sstream>

//==============================================================================
// Tiny helpers for safe var -> primitive extraction
//==============================================================================
static juce::String  vs (const juce::var& v) { return v.toString(); }
static double        vd (const juce::var& v) { return static_cast<double> (v); }
static float         vf (const juce::var& v) { return static_cast<float>  (static_cast<double> (v)); }
static int           vi (const juce::var& v) { return static_cast<int>    (v); }
static bool          vb (const juce::var& v) { return static_cast<bool>   (v); }

static juce::DynamicObject* obj (const juce::var& v)
{
	return v.getDynamicObject();
}

static const juce::var& field (const juce::var& v, const char* key,
								const juce::var& fallback = juce::var())
{
	if (auto* o = obj (v))
	{
		const juce::var& r = o->getProperty (key);
		if (! r.isVoid()) return r;
	}
	return fallback;
}

//==============================================================================
// Controlled-precision float formatting
//==============================================================================

/** Format a double to at most @p maxDecimals significant decimal places,
	stripping trailing zeros and unnecessary dot. */
static juce::String formatFloat (double value, int maxDecimals)
{
	if (std::isnan (value) || std::isinf (value))
		return "0";

	std::ostringstream ss;
	ss << std::fixed << std::setprecision (maxDecimals) << value;
	std::string s = ss.str();

	// Strip trailing zeros after decimal point
	if (s.find ('.') != std::string::npos)
	{
		size_t last = s.find_last_not_of ('0');
		if (last != std::string::npos && s[last] == '.')
			s = s.substr (0, last);      // remove dot too
		else
			s = s.substr (0, last + 1);
	}
	return juce::String (s);
}

/** 6 decimal places â€” for parameter/automation values. */
static juce::String fp6 (double v) { return formatFloat (v, 6); }

/** 2 decimal places â€” for UI positions. */
static juce::String fp2 (double v) { return formatFloat (v, 2); }

/** 4 decimal places â€” for dB / sample-rate style values. */
static juce::String fp4 (double v) { return formatFloat (v, 4); }

//==============================================================================
// String enum helpers
//==============================================================================

static juce::String outputFormatToString (int fmt)
{
	switch (fmt)
	{
		case 0:  return "WAV";
		case 1:  return "AIFF";
		case 2:  return "FLAC";
		default: return "WAV";
	}
}

static int outputFormatFromString (const juce::var& v)
{
	if (v.isInt() || v.isInt64() || v.isDouble())
		return vi (v);   // legacy numeric form

	auto s = vs (v).trim().toUpperCase();
	if (s == "AIFF") return 1;
	if (s == "FLAC") return 2;
	return 0; // WAV default
}

//==============================================================================
// Pretty-print JSON writer
// JUCE's juce::JSON::toString with allOnOneLine=false produces reasonable
// output but uses 2-space indent and inconsistent array formatting.
// We write our own indented serialiser so we fully control the style.
//==============================================================================

static const juce::String kIndent = "    "; // 4 spaces

/** Forward declaration. */
static juce::String varToJson (const juce::var& v, int depth, bool compactArray);

static juce::String indent (int depth)
{
	juce::String s;
	for (int i = 0; i < depth; ++i)
		s += kIndent;
	return s;
}

/** Serialise a DynamicObject, writing keys in insertion order. */
static juce::String objectToJson (const juce::DynamicObject* o, int depth)
{
	if (o == nullptr)
		return "{}";

	const auto& props = o->getProperties();
	if (props.size() == 0)
		return "{}";

	juce::String out = "{\n";
	int idx = 0;
	for (auto& kv : props)
	{
		out += indent (depth + 1);
		out += "\"" + kv.name.toString() + "\": ";
		out += varToJson (kv.value, depth + 1, false);
		if (idx < props.size() - 1)
			out += ",";
		out += "\n";
		++idx;
	}
	out += indent (depth) + "}";
	return out;
}

/** Serialise an array.  When @p compact is true the array is written on a
	single line (used for short numeric arrays); otherwise each element gets
	its own line. */
static juce::String arrayToJson (const juce::Array<juce::var>& arr, int depth, bool compact)
{
	if (arr.isEmpty())
		return "[]";

	if (compact)
	{
		juce::String out = "[";
		for (int i = 0; i < arr.size(); ++i)
		{
			out += varToJson (arr[i], depth, true);
			if (i < arr.size() - 1) out += ", ";
		}
		return out + "]";
	}

	juce::String out = "[\n";
	for (int i = 0; i < arr.size(); ++i)
	{
		out += indent (depth + 1);
		out += varToJson (arr[i], depth + 1, false);
		if (i < arr.size() - 1) out += ",";
		out += "\n";
	}
	out += indent (depth) + "]";
	return out;
}

static juce::String varToJson (const juce::var& v, int depth, bool compactArray)
{
	if (v.isVoid() || v.isUndefined())
		return "null";
	if (v.isBool())
		return (bool) v ? "true" : "false";
	if (v.isInt() || v.isInt64())
		return juce::String ((int64_t)(int) v);
	if (v.isDouble())
	{
		// Use full precision for doubles that come through the generic path;
		// precision-controlled writes go through writeFloat helpers before
		// this is called.
		double d = (double) v;
		return formatFloat (d, 10);
	}
	if (v.isString())
		return "\"" + v.toString()
						  .replace ("\\", "\\\\")
						  .replace ("\"", "\\\"")
						  .replace ("\n", "\\n")
						  .replace ("\r", "\\r")
					  + "\"";
	if (auto* ao = v.getArray())
		return arrayToJson (*ao, depth, compactArray);
	if (auto* o = v.getDynamicObject())
		return objectToJson (o, depth);

	return "null";
}

//==============================================================================
// Pre-serialised float token â€” lets us embed a pre-formatted string into the
// var tree so the generic JSON writer emits it verbatim (without quotes).
// We use a sentinel DynamicObject with a special property "__raw".
//==============================================================================

/** Wrap a pre-formatted number string so varToJson emits it verbatim. */
static juce::var rawNumber (const juce::String& s)
{
	// Store as a string but mark it so objectToJson recognises it.
	// Simplest approach: store as juce::var(double) after parsing our
	// cleaned string â€” this is lossless for the precision we target.
	return juce::var (s.getDoubleValue());
}

//==============================================================================
// WRITE helpers â€” build DynamicObject trees with controlled precision
//==============================================================================

juce::var PatchSerializer::writeRenderSettings (const RenderSettingsModel& r)
{
	auto* o = new juce::DynamicObject();
	o->setProperty ("blockSize",              r.blockSize);
	o->setProperty ("bitDepth",               r.bitDepth);
	o->setProperty ("outputFormat",           outputFormatToString (r.outputFormat));
	o->setProperty ("outputSampleRate",       rawNumber (fp4 (r.outputSampleRate)));
	o->setProperty ("preRollMilliseconds",    r.preRollMilliseconds);
	o->setProperty ("enableInputGainStaging", r.enableInputGainStaging);
	o->setProperty ("targetInputRmsDb",       rawNumber (fp4 ((double) r.targetInputRmsDb)));
	o->setProperty ("enableTailDetection",    r.enableTailDetection);
	o->setProperty ("tailRmsThresholdDb",     rawNumber (fp4 ((double) r.tailRmsThresholdDb)));
	o->setProperty ("tailHoldMs",             r.tailHoldMs);
	o->setProperty ("maxTailMs",              r.maxTailMs);
	o->setProperty ("headroomDb",             rawNumber (fp4 (r.headroomDb)));
	o->setProperty ("outputSuffix",           juce::String (r.outputSuffix));
	o->setProperty ("outputDirectory",        juce::String (r.outputDirectory));
	return juce::var (o);
}

juce::var PatchSerializer::writeDescriptor (const PluginDescriptorModel& d)
{
	auto* o = new juce::DynamicObject();
	o->setProperty ("name",             juce::String (d.name));
	o->setProperty ("pluginFormatName", juce::String (d.pluginFormatName));
	o->setProperty ("fileOrIdentifier", juce::String (d.fileOrIdentifier));
	o->setProperty ("manufacturerName", juce::String (d.manufacturerName));
	o->setProperty ("version",          juce::String (d.version));
	o->setProperty ("uid",              juce::String (d.uid));
	o->setProperty ("isInstrument",     d.isInstrument);
	return juce::var (o);
}

juce::var PatchSerializer::writeAutomation (const AutomationModel& a)
{
	auto* root = new juce::DynamicObject();
	for (auto& [paramKey, curve] : a.curves)
	{
		auto* laneObj = new juce::DynamicObject();
		laneObj->setProperty ("enabled", curve.enabled);

		juce::Array<juce::var> pointsArr;
		for (auto& pt : curve.points)
		{
			auto* p = new juce::DynamicObject();
			p->setProperty ("t",    rawNumber (fp6 (pt.normPos)));
			p->setProperty ("v",    rawNumber (fp6 ((double) pt.value)));
			p->setProperty ("c",    rawNumber (fp6 ((double) pt.curve)));
			p->setProperty ("mode", juce::String (pt.mode));
			pointsArr.add (juce::var (p));
		}
		laneObj->setProperty ("points", pointsArr);
		root->setProperty (juce::String (paramKey), juce::var (laneObj));
	}
	return juce::var (root);
}

juce::var PatchSerializer::writeNode (const NodeModel& n)
{
	// Stable key order: nodeId, plugin, posX, posY, parameters, vendorState, automation
	auto* o = new juce::DynamicObject();
	o->setProperty ("nodeId",     juce::String (n.nodeId));
	o->setProperty ("plugin",     writeDescriptor (n.plugin));
	o->setProperty ("posX",       rawNumber (fp2 ((double) n.posX)));
	o->setProperty ("posY",       rawNumber (fp2 ((double) n.posY)));

	// Parameters sorted by id (primary source of truth)
	juce::Array<juce::var> paramsArr;
	auto sortedParams = n.parameters;
	std::sort (sortedParams.begin(), sortedParams.end(),
			   [] (const ParameterModel& a, const ParameterModel& b) { return a.id < b.id; });

	for (auto& p : sortedParams)
	{
		auto* pe = new juce::DynamicObject();
		pe->setProperty ("id",    p.id);
		pe->setProperty ("name",  juce::String (p.name));
		pe->setProperty ("value", rawNumber (fp6 ((double) p.normalizedValue)));
		paramsArr.add (juce::var (pe));
	}
	o->setProperty ("parameters", paramsArr);

	// Vendor state blob — optional enhancement, always written when present
	if (! n.vendorStateBase64.empty())
	{
		auto* vs = new juce::DynamicObject();
		vs->setProperty ("format", juce::String ("base64"));
		vs->setProperty ("data",   juce::String (n.vendorStateBase64));
		o->setProperty ("vendorState", juce::var (vs));
	}

	o->setProperty ("automation", writeAutomation (n.automation));

	return juce::var (o);
}

juce::var PatchSerializer::writeConnection (const ConnectionModel& c)
{
	auto* o = new juce::DynamicObject();
	o->setProperty ("fromNodeId", juce::String (c.fromNodeId));
	o->setProperty ("fromPort",   c.fromPort);
	o->setProperty ("toNodeId",   juce::String (c.toNodeId));
	o->setProperty ("toPort",     c.toPort);

	// gainStaging sub-object — only written when active to keep patches readable
	if (c.gainStaging.enabled || c.gainStaging.mode != "RMSNormalize"
		|| c.gainStaging.targetLevelDb != -18.0f
		|| c.gainStaging.gainOffsetDb  !=   0.0f
		|| c.gainStaging.applyPosition != "PrePlugin"
		|| c.gainStaging.stereoMode    != "Linked")
	{
		auto* gs = new juce::DynamicObject();
		gs->setProperty ("enabled",       c.gainStaging.enabled);
		gs->setProperty ("mode",          juce::String (c.gainStaging.mode));
		gs->setProperty ("targetLevelDb", rawNumber (fp2 ((double) c.gainStaging.targetLevelDb)));
		gs->setProperty ("gainOffsetDb",  rawNumber (fp2 ((double) c.gainStaging.gainOffsetDb)));
		gs->setProperty ("applyPosition", juce::String (c.gainStaging.applyPosition));
		gs->setProperty ("stereoMode",    juce::String (c.gainStaging.stereoMode));
		o->setProperty ("gainStaging", juce::var (gs));
	}

	if (c.stereoGroupId >= 0)
		o->setProperty ("stereoGroupId", c.stereoGroupId);

	return juce::var (o);
}

//==============================================================================
juce::String PatchSerializer::serialize (const PatchModel& model)
{
	// Build root object in desired stable key order:
	// version, metadata, sampleRate, inputGainDb, renderSettings, nodes, connections
	auto* root = new juce::DynamicObject();
	root->setProperty ("version",    model.version);

	// metadata block
	{
		auto* meta = new juce::DynamicObject();
		meta->setProperty ("patchName",   juce::String (model.metadata.patchName));
		meta->setProperty ("appVersion",  juce::String (model.metadata.appVersion));
		meta->setProperty ("createdUtc",  juce::String (model.metadata.createdUtc));
		root->setProperty ("metadata", juce::var (meta));
	}

	root->setProperty ("sampleRate",     rawNumber (fp4 (model.sampleRate)));
	root->setProperty ("inputGainDb",    rawNumber (fp4 ((double) model.inputGainDb)));

	// Only write tailPolicy when non-default so older readers aren't confused
	if (model.tailPolicy != "Hold")
		root->setProperty ("tailPolicy", juce::String (model.tailPolicy));

	root->setProperty ("renderSettings", writeRenderSettings (model.renderSettings));

	juce::Array<juce::var> nodesArr;
	for (auto& n : model.nodes)
		nodesArr.add (writeNode (n));
	root->setProperty ("nodes", nodesArr);

	juce::Array<juce::var> connsArr;
	for (auto& c : model.connections)
		connsArr.add (writeConnection (c));
	root->setProperty ("connections", connsArr);

	// Emit using our own pretty-printer
	return objectToJson (root, 0) + "\n";
}

//==============================================================================
// READ
//==============================================================================

RenderSettingsModel PatchSerializer::readRenderSettings (const juce::var& v)
{
	RenderSettingsModel r;
	r.blockSize              = vi (field (v, "blockSize",              r.blockSize));
	r.bitDepth               = vi (field (v, "bitDepth",               r.bitDepth));
	r.outputFormat           = outputFormatFromString (field (v, "outputFormat", r.outputFormat));
	r.outputSampleRate       = vd (field (v, "outputSampleRate",       r.outputSampleRate));
	r.preRollMilliseconds    = vi (field (v, "preRollMilliseconds",    r.preRollMilliseconds));
	r.enableInputGainStaging = vb (field (v, "enableInputGainStaging", r.enableInputGainStaging));
	r.targetInputRmsDb       = vf (field (v, "targetInputRmsDb",       (double) r.targetInputRmsDb));
	r.enableTailDetection    = vb (field (v, "enableTailDetection",    r.enableTailDetection));
	r.tailRmsThresholdDb     = vf (field (v, "tailRmsThresholdDb",     (double) r.tailRmsThresholdDb));
	r.tailHoldMs             = vi (field (v, "tailHoldMs",             r.tailHoldMs));
	r.maxTailMs              = vi (field (v, "maxTailMs",              r.maxTailMs));
	r.headroomDb             = vd (field (v, "headroomDb",             r.headroomDb));
	r.outputSuffix           = vs (field (v, "outputSuffix")).toStdString();
	r.outputDirectory        = vs (field (v, "outputDirectory")).toStdString();
	return r;
}

PluginDescriptorModel PatchSerializer::readDescriptor (const juce::var& v)
{
	PluginDescriptorModel d;
	d.name             = vs (field (v, "name")).toStdString();
	d.pluginFormatName = vs (field (v, "pluginFormatName")).toStdString();
	d.fileOrIdentifier = vs (field (v, "fileOrIdentifier")).toStdString();
	d.manufacturerName = vs (field (v, "manufacturerName")).toStdString();
	d.version          = vs (field (v, "version")).toStdString();
	d.uid              = vs (field (v, "uid")).toStdString();
	d.isInstrument     = vb (field (v, "isInstrument", false));
	return d;
}

AutomationModel PatchSerializer::readAutomation (const juce::var& v)
{
	AutomationModel a;
	if (auto* root = obj (v))
	{
		for (auto& prop : root->getProperties())
		{
			std::string paramKey = prop.name.toString().toStdString();
			AutomationCurveModel curve;

			// New format: lane is an object with "enabled" + "points" array
			if (obj (prop.value))
			{
				curve.enabled = vb (field (prop.value, "enabled", false));
				if (auto* arr = field (prop.value, "points").getArray())
				{
					for (auto& ptVar : *arr)
					{
						AutomationPointModel pt;
						pt.normPos = vd (field (ptVar, "t",    0.0));
						pt.value   = vf (field (ptVar, "v",    0.0));
						pt.curve   = vf (field (ptVar, "c",    0.0));
						pt.mode    = vs (field (ptVar, "mode", juce::String ("Linear"))).toStdString();
						curve.points.push_back (pt);
					}
				}
			}
			// Legacy format: lane was a bare array of points
			else if (auto* arr = prop.value.getArray())
			{
				curve.enabled = false;
				for (auto& ptVar : *arr)
				{
					AutomationPointModel pt;
					pt.normPos = vd (field (ptVar, "t",    0.0));
					pt.value   = vf (field (ptVar, "v",    0.0));
					pt.curve   = vf (field (ptVar, "c",    0.0));
					pt.mode    = vs (field (ptVar, "mode", juce::String ("Linear"))).toStdString();
					curve.points.push_back (pt);
				}
			}

			if (! curve.points.empty())
				a.curves[paramKey] = std::move (curve);
		}
	}
	return a;
}

NodeModel PatchSerializer::readNode (const juce::var& v)
{
	NodeModel n;
	n.nodeId     = vs (field (v, "nodeId")).toStdString();
	n.plugin     = readDescriptor (field (v, "plugin"));
	n.posX       = vf (field (v, "posX", 0.0));
	n.posY       = vf (field (v, "posY", 0.0));
	n.automation = readAutomation (field (v, "automation"));

	// Parameters: array of {id, name, value} objects (primary source of truth)
	if (auto* arr = field (v, "parameters").getArray())
	{
		for (auto& pv : *arr)
		{
			ParameterModel pm;
			pm.id              = vi (field (pv, "id",    0));
			pm.name            = vs (field (pv, "name")).toStdString();
			pm.normalizedValue = vf (field (pv, "value", 0.0));
			n.parameters.push_back (pm);
		}
	}
	// Legacy fallback: parameters was an object keyed by index string
	else if (auto* legacyObj = obj (field (v, "parameters")))
	{
		for (auto& prop : legacyObj->getProperties())
		{
			ParameterModel pm;
			pm.id              = prop.name.toString().getIntValue();
			pm.normalizedValue = vf (prop.value);
			n.parameters.push_back (pm);
		}
	}

	// vendorState — optional, load gracefully, absent = empty string
	n.vendorStateBase64 = {};
	if (auto* vsObj = obj (field (v, "vendorState")))
	{
		auto fmt  = vs (field (juce::var (vsObj), "format"));
		auto data = vs (field (juce::var (vsObj), "data"));
		if (fmt.equalsIgnoreCase ("base64") && data.isNotEmpty())
			n.vendorStateBase64 = data.toStdString();
	}

	return n;
}

ConnectionModel PatchSerializer::readConnection (const juce::var& v)
{
	ConnectionModel c;
	c.fromNodeId    = vs (field (v, "fromNodeId")).toStdString();
	c.fromPort      = vi (field (v, "fromPort",  0));
	c.toNodeId      = vs (field (v, "toNodeId")).toStdString();
	c.toPort        = vi (field (v, "toPort",    0));
	c.stereoGroupId = vi (field (v, "stereoGroupId", -1));

	// New structured gainStaging block
	if (auto* gs = obj (field (v, "gainStaging")))
	{
		auto gsVar = juce::var (gs);
		c.gainStaging.enabled       = (bool)  field (gsVar, "enabled",       false);
		c.gainStaging.mode          = vs (field (gsVar, "mode",         "RMSNormalize")).toStdString();
		c.gainStaging.targetLevelDb = vf (field (gsVar, "targetLevelDb", -18.0));
		c.gainStaging.gainOffsetDb  = vf (field (gsVar, "gainOffsetDb",    0.0));
		c.gainStaging.applyPosition = vs (field (gsVar, "applyPosition", "PrePlugin")).toStdString();
		c.gainStaging.stereoMode    = vs (field (gsVar, "stereoMode",    "Linked")).toStdString();
	}
	// Legacy back-compat: autoGainStagingEnabled == true → RMSNormalize -18 dB
	else if ((bool) field (v, "autoGainStaging", false))
	{
		c.gainStaging.enabled       = true;
		c.gainStaging.mode          = "RMSNormalize";
		c.gainStaging.targetLevelDb = -18.0f;
	}

	return c;
}

//==============================================================================
PatchModel PatchSerializer::deserialize (const juce::String& json,
										  juce::String& errorOut)
{
	PatchModel model;
	model.version = -1; // sentinel for failure

	juce::var root;
	auto result = juce::JSON::parse (json, root);
	if (result.failed())
	{
		errorOut = "JSON parse error: " + result.getErrorMessage();
		return model;
	}

	if (! root.isObject())
	{
		errorOut = "Root JSON element is not an object.";
		return model;
	}

	int version = vi (field (root, "version", 1));
	if (version > 1)
	{
		errorOut = "Unsupported .bspatch version: " + juce::String (version);
		return model;
	}

	model.version     = version;
	model.sampleRate  = vd (field (root, "sampleRate",  44100.0));
	model.inputGainDb = vf (field (root, "inputGainDb", 0.0));
	model.tailPolicy  = vs (field (root, "tailPolicy",  juce::String ("Hold"))).toStdString();

	// metadata (informational, ignored if missing)
	if (obj (field (root, "metadata")))
	{
		auto mVar = field (root, "metadata");
		model.metadata.patchName  = vs (field (mVar, "patchName")).toStdString();
		model.metadata.appVersion = vs (field (mVar, "appVersion")).toStdString();
		model.metadata.createdUtc = vs (field (mVar, "createdUtc")).toStdString();
	}

	if (obj (field (root, "renderSettings")))
		model.renderSettings = readRenderSettings (field (root, "renderSettings"));

	if (auto* nodesArr = field (root, "nodes").getArray())
		for (auto& nv : *nodesArr)
			model.nodes.push_back (readNode (nv));

	if (auto* connsArr = field (root, "connections").getArray())
		for (auto& cv : *connsArr)
			model.connections.push_back (readConnection (cv));

	errorOut = {};
	return model;
}
