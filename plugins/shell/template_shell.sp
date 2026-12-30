#include <sourcemod>

#pragma semicolon 1
#pragma newdecls required

native bool Template_ShellAttach();
native void Template_ShellDetach();

// True only after Template_ShellAttach() returned true in this plugin
// instance. OnPluginEnd calls Template_ShellDetach() only while this is set.
bool g_ShellAttached = false;

public Plugin myinfo =
{
    name = "Template Thin Shell",
    author = "sourcemod-cpp-ext-template",
    description = "Thin SourcePawn shell that hands lifecycle control to the C++ subsystem",
    version = "1.0.0",
    url = ""
};

// Template_ShellAttach/Template_ShellDetach are registered by the C++ extension
// only when it is built with TEMPLATE_EXT_ENGINE_BINDING=ON. Mark them optional
// so this example still loads against the default (binding-off) extension or
// without the extension at all; OnPluginStart keeps the shell idle when they
// are unavailable instead of calling a missing native.
public APLRes AskPluginLoad2(Handle myself, bool late, char[] error, int err_max)
{
    MarkNativeAsOptional("Template_ShellAttach");
    MarkNativeAsOptional("Template_ShellDetach");
    return APLRes_Success;
}

public void OnPluginStart()
{
    // A successful Template_ShellAttach() only means the C++ ShellSession is
    // engaged for this shell generation; it does NOT mean OnConfigsExecuted has
    // run or that external config values (for example rff_path / AutoExecConfig
    // entries) have already been executed/applied. Config-dependent state must
    // be re-read idempotently on triggers that are actually available
    // (OnConfigsExecuted, OnMapStart, ConVar-change callbacks, ...). Empty or
    // hibernating servers, late load, or a not-yet-executed config may skip or
    // delay those triggers, so never assume they will run.
    if (GetFeatureStatus(FeatureType_Native, "Template_ShellAttach") != FeatureStatus_Available ||
        GetFeatureStatus(FeatureType_Native, "Template_ShellDetach") != FeatureStatus_Available)
    {
        PrintToServer("[template-shell] Template_ShellAttach/Template_ShellDetach are unavailable; staying idle. Build the C++ extension with TEMPLATE_EXT_ENGINE_BINDING=ON and load it before this plugin.");
        LogMessage("Template_ShellAttach/Template_ShellDetach are unavailable; staying idle. Build the C++ extension with TEMPLATE_EXT_ENGINE_BINDING=ON and load it before this plugin.");
        return;
    }

    if (!Template_ShellAttach())
    {
        SetFailState("template shell attach was rejected by the extension; check that the extension is loaded with TEMPLATE_EXT_ENGINE_BINDING=ON and TEMPLATE_EXT_SHELL_PLUGIN=template_shell.smx, then reload this plugin");
        return;
    }
    g_ShellAttached = true;
}

public void OnPluginEnd()
{
    // Never call an optional native that is not available, and only detach a
    // handshake that actually succeeded. If the extension was unloaded first,
    // its native is gone and its ShellSession is already shut down, so there is
    // nothing left to detach.
    if (g_ShellAttached &&
        GetFeatureStatus(FeatureType_Native, "Template_ShellDetach") == FeatureStatus_Available)
    {
        Template_ShellDetach();
    }
    g_ShellAttached = false;
}
