import hashlib
import os
import subprocess
import sys
import tempfile

from lib.files import event_names
from lib.names import fnv, split_event_name

CLAD = os.path.join('clad', 'audio', 'audioEventTypes.clad')
COMPILER = os.path.join(os.path.dirname(os.path.dirname(os.path.realpath(__file__))), 'clad_compiler', 'emitters')
COMPILED = {
    'engine': ['CPP_emitter.py', '--output-union-helper-constructors', '--output-json'],
    'robot': ['CPPLite_emitter.py', '--max-message-size', '1400'],
}
NAMESPACES = ('Anki', 'AudioMetaData', 'GameEvent')
INVALID = 'Invalid = 0,  // Use this to check for Invalid events'


def write_enum(name, members):
    lines = ['  %s' % members[m] for m in sorted(members)]
    return 'enum uint_32 %s\n{\n%s\n}\n' % (name, '\n'.join(lines))


def clad_text(events):
    enums = {'GenericEvent': {'Invalid': INVALID}}
    for event in events:
        parts = split_event_name(event)
        if parts:
            _, group, name = (part.title() for part in parts)
            enums['GenericEvent'][event.title()] = '%s = %d,' % (event.title(), fnv(event))
            enums.setdefault(group, {'Invalid': INVALID})[name] = '%s = %d,' % (name, fnv(event))
    enums['EventGroupType'] = {group: group + ',' for group in enums if group != 'EventGroupType'}
    out = '// Available Event in project\n\n'
    out += ''.join('namespace %s {\n' % n for n in NAMESPACES) + '\n'
    out += '\n'.join(write_enum(name, enums[name]) for name in sorted(enums)) + '\n'
    return out + ''.join('} // %s\n' % n for n in reversed(NAMESPACES))


def stamp(text):
    return '// Made by scripts/update_clad.py, clad sha1: %s' % hashlib.sha1(text.encode()).hexdigest()


def compiled_path(root, flavor, extension):
    return os.path.join(root, 'clad', 'compiled', flavor, 'audioEventTypes' + extension)


def is_clad_current(root):
    text = clad_text(event_names(root))
    paths = [compiled_path(root, flavor, extension) for flavor in COMPILED for extension in ('.h', '.cpp')]
    if not all(os.path.exists(path) for path in paths + [os.path.join(root, CLAD)]):
        return False
    with open(os.path.join(root, CLAD)) as f:
        if f.read() != text:
            return False
    for path in paths:
        with open(path) as f:
            if stamp(text) not in f.read(1000):
                return False
    return True


def update_clad(root):
    text = clad_text(event_names(root))
    os.makedirs(os.path.join(root, 'clad', 'audio'), exist_ok=True)
    with open(os.path.join(root, CLAD), 'w') as f:
        f.write(text)
    for flavor, (emitter, *flags) in COMPILED.items():
        with tempfile.TemporaryDirectory() as tmp:
            command = [sys.executable, '-B', os.path.join(COMPILER, emitter), *flags, '-C', root, '-o', tmp, CLAD]
            result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            if result.returncode != 0:
                sys.exit("the clad didn't compile:\n%s" % result.stdout)
            for extension in ('.h', '.cpp'):
                with open(os.path.join(tmp, 'clad', 'audio', 'audioEventTypes' + extension)) as f:
                    lines = f.read().split('\n')
                lines[2] = stamp(text)
                path = compiled_path(root, flavor, extension)
                os.makedirs(os.path.dirname(path), exist_ok=True)
                with open(path, 'w') as f:
                    f.write('\n'.join(lines))


def enum_name(event):
    parts = split_event_name(event)
    return 'AudioMetaData::GameEvent::GenericEvent::%s' % event.title() if parts else None
