#!/usr/bin/env python3
"""
makes a new event. if there are multiple wavs, it plays a random one each time

  ./new_event.py Play__Robot_Vic_Sfx__Tiny_Sneeze sneeze.wav
  ./new_event.py Play__Robot_Vic_Sfx__Tiny_Sneeze sneeze_1.wav sneeze_2.wav --volume -3
  ./new_event.py Play__Robot_Vic_Sfx__Snoring snore.wav --loop

--loop makes two events: Play__Robot_Vic_Sfx__Snoring_Play and Stop__Robot_Vic_Sfx__Snoring_Stop
"""

import argparse
import os
import sys

from lib.clad import enum_name
from lib.edit import DEFAULT_GROUP, finish, import_wavs
from lib.files import HERE, event_folder, event_names, read_mixer, write_event
from lib.names import fnv, split_event_name


def same_clad_name(event, other):
    return event.lower().split('__', 1)[1:] == other.lower().split('__', 1)[1:]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('event')
    parser.add_argument('wavs', nargs='+', help="any rate and channel count works, it'll get converted")
    parser.add_argument('--volume', type=float, help='in dB. -6 is about half as loud, 6 is about twice as loud')
    parser.add_argument('--loop', action='store_true', help='keep playing until the Stop__ event')
    parser.add_argument('--group', default=DEFAULT_GROUP, help='which part of the mixer it goes through, '
                        'see mixer/groups.json (normally %(default)s)')
    args = parser.parse_args()

    parts = split_event_name(args.event)
    if not parts or parts[0] != 'Play':
        sys.exit('"%s" should look like Play__Robot_Vic_Sfx__Something' % args.event)
    if args.group not in read_mixer(HERE)['groups']:
        sys.exit("there's no group called %s in mixer/groups.json" % args.group)
    events = [args.event]
    if args.loop:
        events = ['Play__%s__%s_Play' % parts[1:], 'Stop__%s__%s_Stop' % parts[1:]]
    play = events[0]
    ids = {fnv(event): event for event in event_names(HERE)}
    for event in events:
        if fnv(event) in ids:
            sys.exit('%s already exists' % ids[fnv(event)])
        for other in ids.values():
            if same_clad_name(event, other):
                sys.exit('%s would get mixed up with %s in the clad, pick another ending for it' % (event, other))

    wavs = import_wavs(HERE, play, args.wavs)
    sound = {'group': args.group}
    if args.volume is not None:
        sound['volume'] = args.volume
    if len(wavs) == 1:
        sound['wav'] = wavs[0]
        if args.loop:
            sound['loops'] = 0
    else:
        sound['random'] = wavs
        sound['avoid_repeats'] = 1
        if args.loop:
            sound.update(continuous=True, loops=0)
    write_event(HERE, play, {'actions': [{'do': 'play', 'sound': sound}]})
    if args.loop:
        write_event(HERE, events[1], {'actions': [{'do': 'stop', 'target': play, 'fade_ms': 100}]})
    finish(HERE)
    for event in events:
        print('made %s\n  in code, that\'s %s' % (os.path.relpath(event_folder(HERE, event)), enum_name(event)))


if __name__ == '__main__':
    main()
