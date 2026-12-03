Crest @VERSION@ (Linux x86_64)

A static recompilation of Fire Emblem: Fortune's Weave for PC. This package contains no game code or data: you need your own
decrypted dump of the game (update 131072), as a folder with exefs/ and romfs/ or as a .nup package.

Native build: from this folder, run the following command with the path to your decrypted ExeFS.

    tools/python/bin/python3 -I tools/build/fefw_build.py --exefs /path/to/exefs --game . --jobs 4

Run ./Crest --exefs exefs --romfs /path/to/romfs from this folder, with the path to your decrypted RomFS.
Use the command line for setup and play until L10 wires the AppImage to the native player. To build Crest.exe
for an external Proton or Wine runner, add --target windows to the build command above.

Updating: extract the new package over this folder and rerun the same build command. Your saves are kept (save/).

Licences: LICENSE.txt, LEGAL.txt and licenses/.
