#!/usr/bin/env python3
"""
regenerates and compiles the clad so it matches the folders in sounds/

  ./update_clad.py

only needed if you added, renamed or deleted an event folder by hand
"""

import argparse

from lib.clad import CLAD, update_clad
from lib.files import HERE, event_names


def main():
    argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter).parse_args()
    update_clad(HERE)
    print('%s now knows about %d events' % (CLAD, len(event_names(HERE))))


if __name__ == '__main__':
    main()
