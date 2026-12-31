#!/usr/bin/env python3
"""
changes an event's volume, pitch, group or wavs. for anything else, edit its event.json

  ./edit_event.py Play__Robot_Vic_Sfx__Tiny_Sneeze --volume -6
  ./edit_event.py Play__Robot_Vic_Sfx__Tiny_Sneeze --add-wav sneeze_3.wav
  ./edit_event.py Play__Robot_Vic_Sfx__Tiny_Sneeze --remove-wav sneeze_1.wav
"""

import argparse
import os
import sys

from lib.edit import finish, import_wavs, only_sound, twins
from lib.files import HERE, event_folder, read_event, write_event


def wav_name(item):
    return item.get('wav') if isinstance(item, dict) else item


def add_wavs(event, sound, wavs):
    if 'random' not in sound:
        if 'wav' not in sound:
            sys.exit("%s isn't a single wav or a random pick, edit its event.json yourself" % event)
        if 'loops' in sound:
            sys.exit("%s loops, and i don't know if you want it to loop one wav or shuffle all of them. "
                     'edit its event.json yourself' % event)
        sound['random'] = [sound.pop('wav')]
        sound['avoid_repeats'] = 1
    sound['random'] += import_wavs(HERE, event, wavs)


def remove_wavs(event, sound, wavs):
    for wav in wavs:
        left = [item for item in sound.get('random', []) if wav_name(item) != wav]
        if len(left) == len(sound.get('random', [])):
            sys.exit("%s isn't one of the random wavs in %s" % (wav, event))
        if not left:
            sys.exit("that's the last wav, use remove_event.py if you want the whole thing gone")
        sound['random'] = left
    if 'avoid_repeats' in sound:
        sound['avoid_repeats'] = min(sound['avoid_repeats'], len(sound['random']) - 1)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('event')
    parser.add_argument('--volume', type=float, help='in dB')
    parser.add_argument('--pitch', type=float, help='in cents, 1200 is an octave up')
    parser.add_argument('--group', help='see mixer/groups.json')
    parser.add_argument('--add-wav', nargs='+', default=[], metavar='WAV')
    parser.add_argument('--remove-wav', nargs='+', default=[], metavar='WAV')
    args = parser.parse_args()
    changes = {key: getattr(args, key) for key in ('volume', 'pitch', 'group') if getattr(args, key) is not None}
    if not changes and not args.add_wav and not args.remove_wav:
        parser.error('what should i change?')

    content = read_event(HERE, args.event)
    shared_with = twins(HERE, args.event)
    sound = only_sound(args.event, content)
    sound.update(changes)
    if args.remove_wav:
        remove_wavs(args.event, sound, args.remove_wav)
    if args.add_wav:
        add_wavs(args.event, sound, args.add_wav)
    write_event(HERE, args.event, content)
    for wav in args.remove_wav:
        if '"%s"' % wav not in open(os.path.join(event_folder(HERE, args.event), 'event.json')).read():
            os.remove(os.path.join(event_folder(HERE, args.event), wav))
    finish(HERE)
    print('changed %s' % args.event)
    if shared_with:
        print('these play the same sound, and it has been left alone: %s' % ', '.join(shared_with))


if __name__ == '__main__':
    main()
