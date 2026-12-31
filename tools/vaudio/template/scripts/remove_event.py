#!/usr/bin/env python3
"""
deletes events and their wavs

  ./remove_event.py Play__Robot_Vic_Sfx__Tiny_Sneeze
"""

import argparse
import shutil

from lib.edit import finish
from lib.files import HERE, event_folder, read_event


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('events', nargs='+')
    args = parser.parse_args()
    for event in args.events:
        read_event(HERE, event)
    for event in args.events:
        shutil.rmtree(event_folder(HERE, event))
        print('removed %s' % event)
    finish(HERE)


if __name__ == '__main__':
    main()
