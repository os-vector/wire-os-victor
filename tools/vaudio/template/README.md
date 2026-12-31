# {project}

This is a vaudio project, generated with tools/vaudio/extract.py.

## Layout

- `sounds/`: One folder per event, with an `event.json` and the WAVs it plays.
- `mixer/`: What happens to sounds before they reach the speaker (volumes, filters, ducking).
- `clad/`: The list of events for the code, and its compiled `.h` and `.cpp` files. This is generated, so don't edit it yourself.
- `scripts/`: Tools for working with this project.
- `unused/`: WAVs which were in the extracted soundbank, but aren't played by any event.

## Scripts

These need Python 3, and `ffmpeg` if your WAVs aren't already 32 kHz mono. Run any of them with `--help` for more info.

- List events:

```
./scripts/list_events.py purr
```

- Add an event:

```
./scripts/new_event.py Play__Robot_Vic_Sfx__Tiny_Sneeze sneeze.wav
```

- Edit an event:

```
./scripts/edit_event.py Play__Robot_Vic_Sfx__Tiny_Sneeze --volume -6
```

- Remove an event:

```
./scripts/remove_event.py Play__Robot_Vic_Sfx__Tiny_Sneeze
```

- Update the clad, if you changed the folders in `sounds/` by hand:

```
./scripts/update_clad.py
```

- Pack everything for the robot:

```
./scripts/build.py /tmp/robot_sounds
```

## Using it in wire-os-victor

`wire-os-victor` uses the project at `EXTERNALS/victor-audio-assets`. After you change something in there, just build. The sounds get packed, and new events can be used in the code.

## event.json

An event is a list of actions. This one plays a random WAV:

```json
{
  "actions": [
    {
      "do": "play",
      "sound": {
        "group": "Victor_Robot_SFX_No_Stim",
        "volume": -3,
        "random": ["sneeze_1.wav", {"wav": "sneeze_2.wav", "pitch": 200}],
        "avoid_repeats": 1
      }
    }
  ]
}
```

### Actions

- `play`: Plays a `sound`.
- `stop`, `pause`, `resume`, `pitch`: Affects a `target`, which is another event, a group, or the `name` of a sound.
- `stop_all`: Stops everything, other than what's in `except`.
- `reset_playlist`: Makes a `target` start from the beginning.
- `state`, `switch`, `parameter`, `reset_parameter`: Changes a value which other sounds depend on.

Actions can also have `delay_ms` and `probability` (0 to 100). Most can have `fade_ms` and a `curve`.

### Sounds

Every sound has exactly one of these:

- `wav`: A file in the same folder.
- `random`: Picks one sound from a list. `avoid_repeats` is how many of the last picks to avoid, and `shuffle` goes through all of them before repeating. Sounds in the list can have a `weight` (50 by default).
- `sequence`: Plays a list in order. It plays one each time, or all of them if `continuous` is `true`.
- `together`: Plays a list all at once.
- `cases`: Picks by a `switch` or a `state`, like Vector's mood. `default` is used when nothing matches.
- `silence_ms`: Plays nothing for a while.
- `stream`: Plays audio from the code, like Vector's voice.

And any of these:

- `group`: Where the sound goes in `mixer/groups.json`. Only used on the outermost sound.
- `volume`: In dB.
- `pitch`: In cents. 1200 is full octave.
- `lowpass`, `highpass`: From 0 (off) to 100 (nothing gets through).
- `volume_random`, `pitch_random`: A random range, like `[-2, 2]`.
- `loops`: How many times to play. 0 is forever.
- `limit`: How many can play at once.
- `name`: For sounds which are in multiple events. If they're identical, they count as the same sound, and share things like `limit` and `avoid_repeats`.
