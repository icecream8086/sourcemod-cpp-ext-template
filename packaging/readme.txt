sourcemod-cpp-ext-template
===========================

This package contains the built SourceMod extension, the template.autoload
marker, the license and this readme.

Installation:

- Copy the contents of install/ (for example install/<game>/) into the
  corresponding game server directory, so addons/sourcemod/extensions/ ends
  up next to the server's addons directory.
- Keep template.autoload next to the extension binary so SourceMod loads it.
- The game root is declared per package in packaging/extension-layout.json;
  the workflow itself does not hard-code any game directory.
