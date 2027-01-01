# Dreadnought for Stream Deck

## Install

1. Install Elgato's Stream Deck software (6.4 or newer).
2. Double-click `com.dreadchroma.dreadnought.streamDeckPlugin`.
3. Drag the buttons from the "Dreadnought" group onto your deck.

Keep [`RzChromaSDK64.dll`](../chroma-logger/) in the game folder and "Enable Razer Chroma" on.
In the game, bind abilities 3 and 4 to keyboard keys (for example 3 and 4). On two
mouse buttons the game gives them one shared light, so their buttons show "SET A KEY".

To remove it, right-click the plugin in the Stream Deck software and uninstall it.

## Buttons

| Button | Shows |
| --- | --- |
| Ability 1-4 | READY / AIM / ACTIVE / seconds left. Press to use the ability. |
| Energy level | The game only gives steps: 50%+, 35%+, 20%+, 5%+, <5%, EMPTY. |
| Speed / Shields / Weapons / Energy off | What is on. Press to switch. |
| Kills / deaths | Counted per match, plus LOW HULL. At the end VICTORY, DEFEAT or DRAW (needs the DLL from 1.3.0 or newer). NOT WON = defeat or draw, when only the lighting is known. |

"LEARNING" with a rising number means this ability is seen for the first time. After one
full cooldown it counts down. "..." means it should be ready any moment.

Pressing a button only works while the game window is active; otherwise you see a warning triangle.

The plugin only reads the lighting log and your key bindings, and presses the key you
already have bound. It sends nothing over the internet.

## Build

With Go 1.26.12 or newer, on Linux or WSL (needs `zip`):

```sh
go test ./...
./build.sh
```

`TestReplayRealMatches` and `TestEndToEnd` need recorded match data that is not in this
repository, and are skipped without it.
