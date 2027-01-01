# Dreadnought Chroma logger

`RzChromaSDK64.dll` stands in for Razer's lighting DLL. It writes down what Dreadnought
sends to it and adds match data: state, clock, scores, result, hull and energy. The
[Stream Deck plugin](../streamdeck-plugin/) reads the lighting log.

It reads what your own screen shows, plus the match ID, from the game's memory. This is read
only: it never writes to the game, calls no game code, and does not read other players' ships
or positions. It uses no network and drives no hardware.

## Before you use it

- **Ask the Revival admins if reading game memory is allowed.** Your account is at stake, not
  the DLL. You can also [switch it off](#switch-the-memory-reading-off).
- Only for the `-noeac` Revival setup.
- Security software (such as CrowdStrike) may react to it. If it does, do not work around it;
  on a company PC, ask your IT department.
- Do not use it together with Razer Synapse / Chroma: the game would load this file instead of
  the real one.

## Install

1. Close Dreadnought.
2. Copy `RzChromaSDK64.dll` (replace the old one) to
   `C:\Program Files (x86)\Steam\steamapps\common\Dreadnought\DreadGame\DreadGame\Binaries\Win64\`
3. Keep "Enable Razer Chroma" on in the game options.

To remove it, close the game and delete `RzChromaSDK64.dll` from that `Win64` folder.

## Switch the memory reading off

Create an empty file `%LOCALAPPDATA%\DreadChromaLogger\no-game-values.txt` and restart the game.
Everything else keeps working. It also switches itself off when the game file is a different
version than the one it was made for. The lighting log says `"game_values","on":true` or `false`
at the start.

## Output

Everything is in `%LOCALAPPDATA%\DreadChromaLogger\`.

| File | Content |
| --- | --- |
| `live.json` | Current state. Rewritten when something changes, at most 4 times a second, and at least every 5 seconds. If `updated` is more than 10 seconds old, the game is closed. |
| `matches.csv` | One line per match. If you leave a match and come back, it gets a second line with the same ID; the last one counts. |
| `matches-waiting-v5.bin` | Only there while lines are waiting, for example because `matches.csv` is open in Excel. They are added later, also after a restart of the game. |
| `chroma-*.jsonl` | Lighting log with `match_start`, `match_end` and `game_state` lines. A match can have two `match_end` lines; the last one counts. Stops at 64 MB per game session; the other files continue. |

### live.json

Unknown values are `null`. In the hangar, the ID, result and scores of the last match stay visible.

| Value | Meaning |
| --- | --- |
| `state` | `hangar`, `loading` (also ship selection), `match`, `ended`, `closed`; `unknown` = nothing seen yet |
| `match_id` | unique ID of the match; `local-<time>` if the game gave none |
| `map`, `mode`, `team` | |
| `result` | `victory`, `defeat`, `draw`, `left_early`, `unknown`; `defeat_or_draw` when only the lighting is known; `null` until the match is decided |
| `elapsed_s` | seconds since your match started |
| `time_left_s` | the game's own match clock; `null` in modes without one |
| `time_left_is_estimate` | `true` = clock not readable, 20 minutes minus `elapsed_s` |
| `kills`, `deaths` | your own, counted from the lighting. Two kills within about 1.5 seconds can count as one |
| `energy_pct` | exact energy, percent of the highest maximum seen on this ship; `null` in Havoc |
| `energy_min_pct`, `energy_max_pct` | the step from the lighting |
| `energy_mode` | `speed`, `shields`, `weapons`, `off` |
| `hull_hp`, `hull_max_hp` | your ship; `null` while you have no ship |
| `ally_score`, `enemy_score`, `score_to_win` | depends on the mode, see below |
| `ally_kills`, `enemy_kills`, `kills_to_win` | |
| `source` | where the state comes from: `game`, `log` or `lighting` |
| `game_values` | `ok`, `waiting`, `switched_off`, `unknown_game_version`, `contradicted` (did not fit the lighting, so not used) |
| `log`, `log_file` | `ok`, `not_found`, `ram_only` (the game writes its log only when it closes); which log is used |

The energy step and mode follow your own key bindings from the game's `Input.ini`. They are
`null` if the key is not on the keyboard.

### Where the state comes from

1. The game itself. Works without any log file, and it alone decides when a match ends.
2. `DreadGame.log`, if this game version is unknown or reading is switched off. It is also found
   in `Saved_Offline` and as `DreadGame_2.log` and so on.
3. The lighting, if there is no log either. It knows hangar, match, victory and "defeat or draw",
   but no match ID, map, clock or scores. It cannot tell loading from the hangar.

If the lighting shows a match and the game values do not, the game values are switched off until
the game restarts.

The game decides the result 10 to 20 seconds before the end screen, and so does `live.json`. If
the game and the lighting disagree, the result is `unknown`.

### Scores per mode

| Mode | Score |
| --- | --- |
| Team Deathmatch | 0-100: percent of the kills needed; plus team kills |
| Team Elimination | rounds won; plus team kills; `score_to_win` empty |
| Onslaught | match points (players and creeps); plus team kills |
| Conquest, Territory | points; team kills and clock empty |
| Havoc | `ally_score` = total XP; no enemy score, no clock |
| Other co-op | `ally_score` = team score; no enemy score, no clock |
| Any other mode | scores empty, the other values still work |

Only Team Deathmatch has been seen in real logs so far.

## Check it

The memory values have been tested in a simulated game only. Play one match you win and one you
lose, and compare `live.json` with your screen. If something is wrong, open an issue with
`live.json` and the newest `chroma-*.jsonl`. They hold no names, IP addresses or account data,
only the match ID.

## Build

With MinGW-w64 on Linux or WSL (`sudo apt install gcc-mingw-w64-x86-64`):

```sh
./test/run.sh   # key binding tests, needs a native C compiler
./build.sh
```
