Crest @VERSION@ (Linux x86_64)

A static recompilation of Fire Emblem: Fortune's Weave for PC. This package contains no game code or data: you need your own
decrypted dump of the game (update 131072), as a folder with exefs/ and romfs/ or as a .nup package.

Open Crest-launcher.AppImage. In Settings > Launcher, choose Runner > Native (no Proton) and save. Use Set up, then Play.
Automatic keeps using Proton or Wine. Run Set up for each target whose build is missing or out of date before using the matching
Steam shortcut. Windows code mods (exefs/*.dll), vendor upscalers and frame generation do not work in native mode.
If you set a custom save folder using a Wine drive path, set it to the equivalent Linux path before native play.

Manual native build: from this folder, run the following command with the path to your decrypted ExeFS.

    tools/python/bin/python3 -I tools/build/fefw_build.py --target linux --exefs /path/to/exefs --game . --jobs 4

Before running Crest, translate your dump's shaders and set [nvn] shader_cache to the SPIR-V folder as described in the repository's docs/BUILDING.md.
Run ./Crest --exefs exefs --romfs /path/to/romfs from this folder, with the path to your decrypted RomFS.
To build Crest.exe for an external Proton or Wine runner, omit --target linux from the build command above.

Updating: extract the new package over this folder and rerun the same build command. Your saves are kept (save/).

Licences: LICENSE.txt, LEGAL.txt and licenses/.
