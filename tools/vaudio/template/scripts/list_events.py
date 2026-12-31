#!/usr/bin/env python3
"""
lists events and what they do

  ./list_events.py         all of them
  ./list_events.py purr    only the ones with "purr" in the name
"""

import argparse
import os

from lib.files import HERE, event_folder, event_names, read_event


def describe(event):
    words = []
    for action in read_event(HERE, event)['actions']:
        if action['do'] != 'play':
            about = action.get('target') or action.get('value') or action.get('parameter') or ''
            words.append(('%s %s' % (action['do'], about)).strip())
        elif action['sound'].get('loops') == 0:
            words.append('play forever')
        else:
            words.append('play')
    wavs = sum(f.endswith('.wav') for f in os.listdir(event_folder(HERE, event)))
    return '%s%s' % (', '.join(words) or 'nothing', ' (%d wav%s)' % (wavs, 's' * (wavs != 1)) if wavs else '')


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('search', nargs='?', default='')
    args = parser.parse_args()
    events = [event for event in event_names(HERE) if args.search.lower() in event.lower()]
    for event in events:
        print('%s\n    %s' % (event, describe(event)))
    print('%d events' % len(events))


if __name__ == '__main__':
    main()
