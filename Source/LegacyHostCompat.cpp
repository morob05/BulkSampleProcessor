/*
  ==============================================================================
	LegacyHostCompat.cpp
	Stub implementations for symbols required by the retained legacy host UI
	files (MainHostWindow, PluginGraph, GraphEditorPanel) that previously lived
	in HostStartup.cpp.

	These stubs keep the old host UI code compiling without modification.
	The new BulkFXApp does not use these code paths at runtime.
  ==============================================================================
*/

#include <JuceHeader.h>
#include "UI/MainHostWindow.h"

//==============================================================================
// The new app has no global ApplicationCommandManager.
// Return a lazily-created static instance so the old code does not crash
// if it happens to be called (e.g. during plugin editor open).
static ApplicationCommandManager& getStaticCommandManager()
{
	static ApplicationCommandManager manager;
	return manager;
}

ApplicationCommandManager& getCommandManager()
{
	return getStaticCommandManager();
}

//==============================================================================
// The new app stores settings per-user in a simple file. Return a static
// ApplicationProperties instance initialised to a sensible default.
static ApplicationProperties& getStaticAppProperties()
{
	static ApplicationProperties props;
	static bool initialised = false;
	if (! initialised)
	{
		initialised = true;
		PropertiesFile::Options opts;
		opts.applicationName     = "BulkAudioFXProcessor";
		opts.filenameSuffix      = "settings";
		opts.osxLibrarySubFolder = "Preferences";
		props.setStorageParameters (opts);
	}
	return props;
}

ApplicationProperties& getAppProperties()
{
	return getStaticAppProperties();
}

//==============================================================================
bool shouldAutoScalePlugin (const PluginDescription& description)
{
	if (! autoScaleOptionAvailable)
		return false;

	const auto scaleValue = getAutoScaleValueForPlugin (description.fileOrIdentifier);
	return (scaleValue == AutoScale::scaled
			  || (scaleValue == AutoScale::useDefault
					&& getAppProperties().getUserSettings()
										 ->getBoolValue ("autoScalePluginWindows")));
}

void addPluginAutoScaleOptionsSubMenu (AudioPluginInstance* pluginInstance,
									   PopupMenu& menu)
{
	if (pluginInstance == nullptr)
		return;

	auto description = pluginInstance->getPluginDescription();

	if (! autoScaleOptionAvailable
		|| (! description.pluginFormatName.containsIgnoreCase ("VST")
			 && ! description.pluginFormatName.containsIgnoreCase ("LV2")))
		return;

	auto identifier = description.fileOrIdentifier;

	PopupMenu sub;
	sub.addItem ("Default",
				 true,
				 getAutoScaleValueForPlugin (identifier) == AutoScale::useDefault,
				 [identifier] { setAutoScaleValueForPlugin (identifier, AutoScale::useDefault); });
	sub.addItem ("Enabled",
				 true,
				 getAutoScaleValueForPlugin (identifier) == AutoScale::scaled,
				 [identifier] { setAutoScaleValueForPlugin (identifier, AutoScale::scaled); });
	sub.addItem ("Disabled",
				 true,
				 getAutoScaleValueForPlugin (identifier) == AutoScale::unscaled,
				 [identifier] { setAutoScaleValueForPlugin (identifier, AutoScale::unscaled); });
	menu.addSubMenu ("Auto-scale window", sub);
}

// AutoScale helpers (needed by MainHostWindow.h inline functions)
static AutoScale autoScaleFromString (StringRef str)
{
	if (str.isEmpty())                    return AutoScale::useDefault;
	if (str == CharPointer_ASCII { "0" }) return AutoScale::scaled;
	if (str == CharPointer_ASCII { "1" }) return AutoScale::unscaled;
	jassertfalse;
	return AutoScale::useDefault;
}

static const char* autoScaleToString (AutoScale s)
{
	if (s == AutoScale::scaled)   return "0";
	if (s == AutoScale::unscaled) return "1";
	return {};
}

AutoScale getAutoScaleValueForPlugin (const String& identifier)
{
	if (identifier.isEmpty())
		return AutoScale::useDefault;

	auto plugins = StringArray::fromLines (
		getAppProperties().getUserSettings()->getValue ("autoScalePlugins"));
	plugins.removeEmptyStrings();

	for (auto& plugin : plugins)
	{
		if (plugin.startsWith (identifier))
		{
			auto val = plugin.fromFirstOccurrenceOf (":", false, false);
			return autoScaleFromString (val);
		}
	}
	return AutoScale::useDefault;
}

void setAutoScaleValueForPlugin (const String& identifier, AutoScale s)
{
	auto plugins = StringArray::fromLines (
		getAppProperties().getUserSettings()->getValue ("autoScalePlugins"));
	plugins.removeEmptyStrings();

	int index = -1;
	for (int i = 0; i < plugins.size(); ++i)
		if (plugins[i].startsWith (identifier)) { index = i; break; }

	if (s == AutoScale::useDefault && index >= 0)
	{
		plugins.remove (index);
	}
	else
	{
		String str = identifier + ":" + autoScaleToString (s);
		if (index >= 0) plugins.getReference (index) = str;
		else            plugins.add (str);
	}

	getAppProperties().getUserSettings()->setValue (
		"autoScalePlugins", plugins.joinIntoString ("\n"));
}
