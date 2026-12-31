Template Thin Shell
===================

This is the example thin SourcePawn shell for the C++ subsystem template.

It does not implement gameplay, engine access, state or native forwarding of
its own. Template_ShellAttach/Template_ShellDetach exist only when the C++
extension is built with TEMPLATE_EXT_ENGINE_BINDING=ON. The plugin marks both
natives optional in AskPluginLoad2 (MarkNativeAsOptional) so it still loads
against the default binding-off extension or without the extension:

- OnPluginStart checks GetFeatureStatus(FeatureType_Native, ...) for both
  natives. If either is unavailable it prints a clear warning (server console
  and SourceMod log) and stays loaded but idle; it never calls a missing native.
- When both are available it calls Template_ShellAttach(). A rejected handshake
  fails the plugin with a hint about TEMPLATE_EXT_ENGINE_BINDING=ON, the
  configured shell filename (TEMPLATE_EXT_SHELL_PLUGIN) and load order/reload.
- OnPluginEnd calls Template_ShellDetach() only if this plugin instance actually
  attached successfully and the native is still available (for example the
  extension was not unloaded first; its ShellSession is already shut down then).

The extension also watches SourceMod plugin load/pause/unload/destroy events,
so a crashed or failed shell cannot leave the C++ subsystem engaged. If the
extension is unloaded or reloaded while this shell stays loaded, reload this
plugin to perform a fresh handshake.

Build the extension with TEMPLATE_EXT_ENGINE_BINDING=ON and keep the configured
shell plugin filename matching template_shell.smx (TEMPLATE_EXT_SHELL_PLUGIN;
see README.md / docs/HOST-WHEELS.md). Build this plugin with:

  python3 scripts/smx_tool.py build plugins/shell

The release pipeline currently packages only plugins/hello; shell is an
optional example and is not part of the default release asset layout.

Shell-side rules (Pawn has no RAII):

- Only call UnhookEvent on handles that were actually installed. In hot mode or
  after a failed/conditional install the handle may be null/invalid; calling
  UnhookEvent on it throws a SourceMod native error and aborts the rest of the
  cleanup. Track installed hooks explicitly (or move the intervention into a
  C++ ingress lease) and unhook only those.
- Mark optional natives optional in AskPluginLoad2 and check
  GetFeatureStatus(FeatureType_Native, ...) == FeatureStatus_Available before
  calling them; detach only a handshake that actually succeeded. Calling a
  missing optional native raises a runtime error; MarkNativeAsOptional only
  lets the plugin load.
- Lifecycle vs config timing: Template_ShellAttach() returning true means the
  C++ ShellSession is engaged for this shell generation. It does NOT mean
  OnConfigsExecuted has run or that external config values (such as rff_path /
  AutoExecConfig entries) are already executed/applied; those may be applied
  later. Treat OnConfigsExecuted, OnMapStart and ConVar-change callbacks as
  idempotent refresh triggers only: empty servers, hibernation, late load or a
  not-yet-executed config may skip or delay them, so do not use
  OnConfigsExecuted as the only activation/config-apply trigger. Re-read
  config-dependent values idempotently whenever a trigger fires; do not assume
  any of them, or a RequestFrame/timer fallback, will run promptly. This
  example has no config-dependent state yet; apply this rule when adding any.
  SourceModPluginBridge does not relay OnConfigsExecuted, and empty/hibernating
  servers do not guarantee game frames advance.
