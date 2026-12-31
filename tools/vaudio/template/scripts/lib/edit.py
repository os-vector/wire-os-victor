import os
import sys

from lib.bank import Compiler
from lib.clad import update_clad
from lib.files import event_folder, event_names, read_event
from lib.wav import read_wav, write_wav

DEFAULT_GROUP = 'Victor_Robot_SFX_No_Stim'


def import_wavs(root, event, paths):
    names = []
    for path in paths:
        name = os.path.splitext(os.path.basename(path))[0] + '.wav'
        if not os.path.exists(path):
            sys.exit("there's no file at %s" % path)
        if name in names or os.path.exists(os.path.join(event_folder(root, event), name)):
            sys.exit('%s already has a %s' % (event, name))
        names.append(name)
    os.makedirs(event_folder(root, event), exist_ok=True)
    for path, name in zip(paths, names):
        samples, loop = read_wav(path)
        write_wav(os.path.join(event_folder(root, event), name), samples, loop)
    return names


def only_sound(event, content):
    plays = [action for action in content['actions'] if action['do'] == 'play']
    if len(plays) != 1:
        sys.exit("%s plays %d sounds, so i don't know which one you mean. edit its event.json yourself" %
                 (event, len(plays)))
    return plays[0]['sound']


def twins(root, event):
    names = {action['sound']['name'] for action in read_event(root, event)['actions']
             if action['do'] == 'play' and 'name' in action['sound']}
    return [other for other in event_names(root) if other != event
            and any(action['do'] == 'play' and action['sound'].get('name') in names
                    for action in read_event(root, other)['actions'])]


def finish(root):
    update_clad(root)
    compiler = Compiler(root)
    compiler.compile()
    if compiler.problems:
        print('\nheads up, something is off now:')
        print('\n'.join(sorted(set(compiler.problems))))
        sys.exit(1)
