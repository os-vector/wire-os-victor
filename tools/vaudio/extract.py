#!/usr/bin/env python3
"""
turns a wwise soundbank (a folder full of .bnk and .wem) into a new vaudio project

  ./extract.py ../../EXTERNALS/victor-audio-assets/victor_robot/victor_linux ~/my_sounds

needs vgmstream-cli and ffmpeg
"""

import argparse
import os
import shutil
import sys
from concurrent.futures import ProcessPoolExecutor

TEMPLATE = os.path.join(os.path.dirname(os.path.realpath(__file__)), 'template')
sys.path.insert(0, os.path.join(TEMPLATE, 'scripts'))

from lib.clad import update_clad
from lib.files import event_folder, read_json, write_event, write_json
from wwise.soundbank import Banks, Exporter, export_tone, export_wem, load_names
from wwise.split import Splitter


def wavs_in(value):
    if isinstance(value, str):
        return {value}
    if isinstance(value, list):
        return set().union(*map(wavs_in, value))
    out = {value['wav']} if 'wav' in value else set()
    for key in ('random', 'sequence', 'together'):
        out |= wavs_in(value.get(key, []))
    for items in value.get('cases', {}).values():
        out |= wavs_in(items)
    return out


def copy_wavs(events, wavs, output):
    used = set()
    for event, content in events.items():
        for action in content['actions']:
            for wav in wavs_in(action['sound']) if 'sound' in action else ():
                shutil.copyfile(wavs[wav], os.path.join(event_folder(output, event), wav))
                used.add(wav)
    for wav in set(wavs) - used:
        shutil.copyfile(wavs[wav], os.path.join(output, 'unused', wav))
    return len(set(wavs) - used)


def copy_template(output):
    shutil.copytree(TEMPLATE, output, ignore=shutil.ignore_patterns('__pycache__'), dirs_exist_ok=True)
    readme = os.path.join(output, 'README.md')
    with open(readme) as f:
        text = f.read()
    with open(readme, 'w') as f:
        f.write(text.replace('{project}', os.path.basename(output)))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('soundbank', help='the folder with the .bnk and .wem files')
    parser.add_argument('project', help='where the new project goes')
    args = parser.parse_args()
    output = os.path.abspath(args.project)
    if os.path.exists(output) and os.listdir(output):
        sys.exit("%s isn't empty, pick another folder" % output)

    banks = Banks(args.soundbank)
    if banks.global_settings is None:
        sys.exit("there's no Init.bnk in %s, is that really a soundbank?" % args.soundbank)
    exporter = Exporter(banks, *load_names(args.soundbank))
    splitter = Splitter(exporter.export())
    events = splitter.events()

    wavs = os.path.join(output, 'wavs.tmp')
    os.makedirs(wavs)
    os.makedirs(os.path.join(output, 'unused'))
    paths = {name: os.path.join(wavs, name) for name in list(exporter.media_files.values()) + list(exporter.tones)}
    print('decoding %d sounds...' % len(paths))
    with ProcessPoolExecutor() as pool:
        list(pool.map(export_wem, [(banks.media[m], paths[n]) for m, n in exporter.media_files.items()], chunksize=8))
        list(pool.map(export_tone, [(tone, paths[name]) for name, tone in exporter.tones.items()]))

    for event, content in events.items():
        write_event(output, event, content)
    unused = copy_wavs(events, paths, output)
    shutil.rmtree(wavs)

    for name, content in splitter.mixer().items():
        write_json(os.path.join(output, 'mixer', name + '.json'), content)
    scene_events = os.path.join(args.soundbank, 'audioBehaviorSceneEvents.json')
    write_json(os.path.join(output, 'mixer', 'scene_events.json'),
               read_json(scene_events) if os.path.exists(scene_events) else [])
    copy_template(output)
    update_clad(output)
    print('done! %d events in %s' % (len(events), os.path.join(output, 'sounds')))
    print("%d wavs weren't used by any event, they're in unused/ in case you want them" % unused)
    quiet = [event for event, content in events.items() if not content['actions']]
    print("%d events do nothing (they didn't in wwise either)" % len(quiet))


if __name__ == '__main__':
    main()
