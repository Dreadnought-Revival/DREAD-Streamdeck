# DREAD-Streamdeck

Live Dreadnought ship status (ability cooldowns, energy, kills/deaths) on an Elgato Stream Deck.

| Folder | What it is |
| --- | --- |
| [`chroma-logger/`](chroma-logger/) | `RzChromaSDK64.dll`, a stand-in for Razer's lighting DLL. It logs the lighting data the game sends, and writes match data to `live.json` and `matches.csv`. |
| [`streamdeck-plugin/`](streamdeck-plugin/) | The Stream Deck plugin. It follows that log and draws the buttons. |

You need both: the plugin has nothing to show without the DLL.

## Install

Download both files from the [latest release](https://github.com/Dreadnought-Revival/DREAD-Streamdeck/releases/latest).

1. Close Dreadnought and copy `RzChromaSDK64.dll` to
   `C:\Program Files (x86)\Steam\steamapps\common\Dreadnought\DreadGame\DreadGame\Binaries\Win64\`
2. Double-click `com.dreadchroma.dreadnought.streamDeckPlugin` (needs Stream Deck 6.4 or newer).
3. Keep "Enable Razer Chroma" on in the game, and drag the "Dreadnought" buttons onto your deck.

**The DLL reads what your own screen shows, plus the match ID, from the game's memory (read only).** Ask the Revival admins if that
is allowed before you use it, or [switch it off](chroma-logger/README.md#switch-the-memory-reading-off).
Only for the `-noeac` Revival setup.
Do not use it together with Razer Synapse / Chroma.

## Releasing

Every push builds and checks both files. Pushing a tag such as `v1.2.0` also publishes them as a release,
and gives the plugin that version number.

## License

[MIT](LICENSE)
