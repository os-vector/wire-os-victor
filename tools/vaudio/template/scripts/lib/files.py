import json
import os
import sys

HERE = os.path.dirname(os.path.dirname(os.path.dirname(os.path.realpath(__file__))))
MIXER_FILES = ('groups', 'buses', 'filters', 'parameters', 'switches', 'states')
LINE_LENGTH = 100


def pretty(value, indent=0):
    line = json.dumps(value, ensure_ascii=False)
    if not isinstance(value, (dict, list)) or not value or (indent > 0 and indent + len(line) <= LINE_LENGTH):
        return line
    pad = ' ' * (indent + 2)
    if isinstance(value, dict):
        lines = ['%s%s: %s' % (pad, json.dumps(k), pretty(v, indent + 2)) for k, v in value.items()]
        return '{\n%s\n%s}' % (',\n'.join(lines), ' ' * indent)
    return '[\n%s\n%s]' % (',\n'.join(pad + pretty(v, indent + 2) for v in value), ' ' * indent)


def write_json(path, value):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'w') as f:
        f.write(pretty(value) + '\n')


def read_json(path):
    with open(path) as f:
        try:
            return json.load(f)
        except json.JSONDecodeError as e:
            sys.exit('%s has a typo in it: %s' % (path, e))


def event_folder(root, event):
    return os.path.join(root, 'sounds', event)


def event_file(root, event):
    return os.path.join(event_folder(root, event), 'event.json')


def event_names(root):
    folder = os.path.join(root, 'sounds')
    return sorted(e for e in os.listdir(folder) if os.path.isdir(os.path.join(folder, e)))


def read_event(root, event):
    if not os.path.exists(event_file(root, event)):
        sys.exit("there's no event called %s (try list_events.py)" % event)
    return read_json(event_file(root, event))


def write_event(root, event, value):
    write_json(event_file(root, event), value)


def read_mixer(root):
    return {name: read_json(os.path.join(root, 'mixer', name + '.json')) for name in MIXER_FILES}
