# Legal

Fire Emblem, Fire Emblem: Fortune's Weave, Nintendo and Nintendo Switch 2 are trademarks of Nintendo. They are used here only to say
which game this software works with. This project is not affiliated with, sponsored by or endorsed by Nintendo or Intelligent Systems.

This repository contains only original code and third-party code under free licences (see the Credits in README.md). It contains no
game code, game data, decryption keys or firmware, and nothing derived from them. To use it you must supply your own game files, dumped
from a copy of the game you own, with your own console. The setup reads those files on your PC; nothing made from them should be
shared, uploaded or attached to issues.

Rights holders can reach the maintainer by opening an issue titled "Rights holder contact" (no details needed in public; we will reply
with a private channel) or through GitHub's DMCA process.

## Achievement sharing

When you configure an achievement service, Crest requests rules from that URL using the main module's build identifier. With sharing
enabled, it also sends a random per-account sharing ID, the Crest version, the build and list identifiers, and your earned achievement
IDs. Your account ID, name, save data and unlock times stay on your machine. The service receives your connection's IP address as
part of the request. Crest shows a one-time notice before its first report. Set `[achievements] share = 0` in `Crest.ini` to stop
reports, or clear `service` to stop all requests to the achievement service.
