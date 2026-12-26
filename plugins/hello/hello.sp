#include <sourcemod>

#pragma semicolon 1
#pragma newdecls required

public Plugin myinfo =
{
    name = "Template Hello Plugin",
    author = "sourcemod-cpp-ext-template",
    description = "Minimal pure SourcePawn plugin example (not a C++ extension)",
    version = "1.0.0",
    url = ""
};

public void OnPluginStart()
{
    PrintToServer("[template] hello from a pure platform-independent .smx plugin");
}
