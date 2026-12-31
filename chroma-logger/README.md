# Dreadnought Chroma logger

`RzChromaSDK64.dll` stands in for Razer's lighting DLL. It writes down what Dreadnought
sends to it and adds match data from the game's own log file. The
[Stream Deck plugin](../streamdeck-plugin/) reads the lighting log.

It also reads values your own HUD shows from the game's memory. This is read only: it never
writes to the game, calls no game code, and does not read other players' ships or positions.
It uses no network and drives no hardware.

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
| `live.json` | Current state. Rewritten about once a second in a match and at least every 5 seconds otherwise. |
| `matches.csv` | One line per match. |
| `matches-pending.csv` | Only there while lines are waiting, for example because `matches.csv` is open in Excel. They are added later, also after a restart of the game. |
| `chroma-*.jsonl` | Lighting log, with `match_start` and `match_end` lines. Stops at 64 MB per game session; the other files continue. |

### live.json

Unknown values are `null`.

| Value | Meaning |
| --- | --- |
| `state` | `hangar`, `loading`, `match`, `ended`, `closed` |
| `match_id` | unique ID of the match |
| `map`, `mode`, `team` | |
| `result` | `victory`, `defeat`, `draw`, `left_early`, `unknown`; `defeat_or_draw` when the outcome could not be confirmed |
| `elapsed_s` | seconds since your match started |
| `time_left_s` | the game's own match clock |
| `time_left_is_estimate` | `true` = clock not readable, 20 minutes minus `elapsed_s` |
| `kills`, `deaths` | your own |
| `energy_pct` | exact energy, percent of the highest maximum seen on this ship |
| `energy_min_pct`, `energy_max_pct` | the step from the lighting |
| `energy_mode` | `speed`, `shields`, `weapons`, `off` |
| `hull_hp`, `hull_max_hp` | your ship; `null` while you have no ship |
| `ally_score`, `enemy_score`, `score_to_win` | depends on the mode, see below |
| `ally_kills`, `enemy_kills`, `kills_to_win` | |

Kills, deaths and the energy step come from the lighting. The DLL reads your key bindings from
the game's `Input.ini`, so they also work with your own keys.

### Scores per mode

| Mode | Score |
| --- | --- |
| Team Deathmatch | 0-100: percent of the kills needed; plus team kills |
| Team Elimination | rounds won; plus team kills; `score_to_win` empty |
| Onslaught | match points (players and creeps); plus team kills |
| Conquest, Territory | points; team kills empty |
| Havoc | `ally_score` = total XP; no enemy score |
| Other co-op | `ally_score` = team score; no enemy score |
| Any other mode | scores empty, the other values still work |

Only Team Deathmatch has been seen in real logs so far.

## Build

With MinGW-w64 on Linux or WSL (`sudo apt install gcc-mingw-w64-x86-64`):

```sh
./test/run.sh   # key binding tests, needs a native C compiler
./build.sh
```
