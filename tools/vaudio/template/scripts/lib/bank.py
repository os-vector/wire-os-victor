import hashlib
import json
import os

from lib.files import event_folder, event_names, read_event, read_mixer
from lib.names import fnv

KINDS = {'random': 'random', 'sequence': 'sequence', 'together': 'group'}
CONTENT = ('wav', 'silence_ms', 'stream', 'random', 'sequence', 'together', 'cases')
SOUND_KEYS = CONTENT + (
    'name', 'group', 'weight', 'bus', 'volume', 'pitch', 'lowpass', 'highpass', 'delay_ms', 'priority',
    'volume_random', 'pitch_random', 'limit', 'ignore_parent_limit', 'sends', 'curves', 'states', 'filters', 'loops',
    'shuffle', 'avoid_repeats', 'continuous', 'transition', 'transition_ms', 'switch', 'state', 'default', 'live',
    'fade_out_ms', 'fade_in_ms')
ACTIONS = {
    'play': ('sound', 'fade_ms', 'curve', 'delay_ms', 'probability'),
    'stop': ('target', 'everywhere', 'fade_ms', 'curve', 'delay_ms', 'probability'),
    'stop_all': ('except', 'fade_ms', 'curve', 'delay_ms', 'probability'),
    'pause': ('target', 'everywhere', 'fade_ms', 'curve', 'delay_ms', 'probability'),
    'resume': ('target', 'everywhere', 'fade_ms', 'curve', 'delay_ms', 'probability'),
    'pitch': ('target', 'everywhere', 'pitch', 'fade_ms', 'curve', 'delay_ms', 'probability'),
    'reset_playlist': ('target', 'delay_ms', 'probability'),
    'state': ('group', 'value', 'delay_ms', 'probability'),
    'switch': ('group', 'value', 'delay_ms', 'probability'),
    'parameter': ('parameter', 'value', 'fade_ms', 'curve', 'delay_ms', 'probability'),
    'reset_parameter': ('parameter', 'everywhere', 'fade_ms', 'curve', 'delay_ms', 'probability'),
}
CURVES = ('linear', 'log3', 'sine', 'log1', 'inv_scurve', 'scurve', 'exp1', 'sine_recip', 'exp3', 'constant')
PROPERTIES = ('level', 'pitch', 'lowpass', 'highpass')
TRANSITIONS = ('crossfade', 'crossfade_power', 'delay', 'trigger_rate')
FILTERS = ('lowpass', 'highpass', 'bandpass', 'notch', 'lowshelf', 'highshelf', 'peak', 'gain', 'limiter',
           'compressor', 'maximizer', 'vocoder')


class Compiler:
    """Reads sounds/ and mixer/, and glues them back into the one bank the robot loads."""

    def __init__(self, root):
        self.root = root
        self.problems = []
        self.mixer = read_mixer(root)
        self.nodes = {}
        self.wavs = {}
        self.hashes = {}
        self.known = {}
        self.named = {}
        self.played = {}

    def complain(self, where, what):
        self.problems.append('%s: %s' % (where, what))

    def allow(self, where, value, allowed):
        if value not in allowed:
            self.complain(where, "i don't know \"%s\", i only know: %s" % (value, ', '.join(allowed)))

    def need(self, where, table, name):
        if name not in self.mixer[table]:
            self.complain(where, "\"%s\" isn't in mixer/%s.json" % (name, table))

    def check_mixing(self, where, thing):
        for bus in list(thing.get('sends', {})) + ([thing['bus']] if 'bus' in thing else []):
            self.need(where, 'buses', bus)
        for name in thing.get('filters', []):
            self.need(where, 'filters', name)
        for group in thing.get('states', {}):
            self.need(where, 'states', group)
        for curve in thing.get('curves', []):
            self.need(where, 'parameters', curve['parameter'])
            self.allow(where, curve['property'], PROPERTIES)
            for point in curve['points']:
                self.allow(where, point[2], CURVES)

    def check_mixer(self):
        for name, bus in self.mixer['buses'].items():
            where = 'mixer/buses.json, %s' % name
            self.check_mixing(where, bus)
            for other in list(bus.get('ducks', {})) + ([bus['parent']] if 'parent' in bus else []):
                self.need(where, 'buses', other)
        for name, group in self.mixer['groups'].items():
            where = 'mixer/groups.json, %s' % name
            self.check_mixing(where, group)
            if 'parent' in group:
                self.need(where, 'groups', group['parent'])
        for name, entry in self.mixer['filters'].items():
            self.allow('mixer/filters.json, %s' % name, entry['type'], FILTERS)
        for name, switch in self.mixer['switches'].items():
            self.need('mixer/switches.json, %s' % name, 'parameters', switch['parameter'])

    def add_wav(self, event, wav):
        path = os.path.join(event_folder(self.root, event), wav)
        if path not in self.hashes:
            if not os.path.exists(path):
                self.complain(event, "%s isn't in the folder" % wav)
                return wav
            with open(path, 'rb') as f:
                self.hashes[path] = hashlib.sha1(f.read()).hexdigest()
        digest = self.hashes[path]
        if digest not in self.wavs:
            names = {name for name, _ in self.wavs.values()}
            name = wav if wav not in names else '%s_%s.wav' % (os.path.splitext(wav)[0], digest[:8])
            self.wavs[digest] = (name, path)
        return self.wavs[digest][0]

    def add_sound(self, event, spec, parent, fallback):
        """Sounds with the same name, parent and contents are the same sound. Change one, and it goes its own way."""
        spec = {'wav': spec} if isinstance(spec, str) else spec
        for key in spec:
            self.allow(event, key, SOUND_KEYS)
        content = [key for key in CONTENT if key in spec]
        if len(content) != 1:
            self.complain(event, 'every sound needs exactly one of: %s' % ', '.join(CONTENT))
            return fallback
        self.check_mixing(event, spec)

        name = spec.get('name', fallback)
        first = len(self.nodes)
        node = {k: v for k, v in spec.items() if k not in CONTENT + ('name', 'group', 'weight')}
        ident = name
        copies = 1
        while ident in self.nodes or ident in self.mixer['groups']:
            copies += 1
            ident = '%s (%d)' % (name, copies)
        if parent:
            node['parent'] = parent
        self.nodes[ident] = node

        kind = content[0]
        if kind == 'wav':
            node['file'] = self.add_wav(event, spec['wav'])
        elif kind == 'cases':
            node['cases'] = {case: [self.add_sound(event, item, ident, '%s/%s/%d' % (ident, case, i))
                                    for i, item in enumerate(items)] for case, items in spec['cases'].items()}
            if 'state' in spec:
                self.need(event, 'states', spec['state'])
            elif 'switch' not in spec:
                self.complain(event, '"cases" needs a "switch" or a "state" to pick with')
        elif kind in KINDS:
            items = [self.add_sound(event, item, ident, '%s/%d' % (ident, i)) for i, item in enumerate(spec[kind])]
            weights = [item.get('weight') if isinstance(item, dict) else None for item in spec[kind]]
            if any(weight is not None for weight in weights):
                items = [[i, 50 if weight is None else weight] for i, weight in zip(items, weights)]
            node['items'] = items
        else:
            node[kind] = spec[kind]
        if 'transition' in spec:
            self.allow(event, spec['transition'], TRANSITIONS)
        node['type'] = 'sound' if kind in CONTENT[:3] else KINDS.get(kind, 'switch')

        if 'name' not in spec:
            return ident
        shape = json.dumps([name, parent, self.shape(ident)], sort_keys=True)
        if shape in self.known:
            for extra in list(self.nodes)[first:]:
                del self.nodes[extra]
            return self.known[shape]
        self.known[shape] = ident
        self.named.setdefault(name, []).append(ident)
        return ident

    def shape(self, ident):
        node = {k: v for k, v in self.nodes[ident].items() if k != 'parent'}
        if 'items' in node:
            node['items'] = [[self.shape(i[0]), i[1]] if isinstance(i, list) else self.shape(i) for i in node['items']]
        if 'cases' in node:
            node['cases'] = {case: [self.shape(i) for i in items] for case, items in node['cases'].items()}
        return node

    def add_plays(self, event, actions):
        for i, action in enumerate(actions):
            if action.get('do') != 'play':
                continue
            if 'sound' not in action:
                self.complain(event, '"play" needs a "sound"')
                continue
            spec = action['sound']
            group = spec.get('group') if isinstance(spec, dict) else None
            if group:
                self.need(event, 'groups', group)
            elif isinstance(spec, str) or 'bus' not in spec:
                self.complain(event, 'the sound needs a "group", so the mixer knows where it goes')
            ident = self.add_sound(event, spec, group, event if i == 0 else '%s/%d' % (event, i))
            self.played.setdefault(event, []).append(ident)

    def targets(self, event, name):
        if name in self.mixer['groups']:
            return [name]
        found = self.named.get(name) or self.played.get(name)
        if not found:
            self.complain(event, "nothing is called \"%s\". it can be an event which plays something, a sound's "
                                 "\"name\", or a group" % name)
        return found or []

    def finish_action(self, event, action, plays):
        kind = action.get('do')
        self.allow(event, kind, ACTIONS)
        for key in action:
            if key != 'do':
                self.allow(event, key, ACTIONS.get(kind, ()))
        if 'curve' in action:
            self.allow(event, action['curve'], CURVES)
        out = {k: v for k, v in action.items() if k not in ('sound', 'target')}
        if 'except' in action:
            out['except'] = [ident for name in action['except'] for ident in self.targets(event, name)]
        if kind == 'state':
            self.need(event, 'states', action['group'])
        if kind in ('parameter', 'reset_parameter'):
            self.need(event, 'parameters', action['parameter'])
        if kind == 'play':
            return [{**out, 'node': next(plays)}]
        if 'target' in ACTIONS.get(kind, ()):
            return [{**out, 'node': ident} for ident in self.targets(event, action.get('target'))]
        return [out]

    def compile(self):
        self.check_mixer()
        events = {event: read_event(self.root, event)['actions'] for event in event_names(self.root)}
        ids = {}
        for event, actions in events.items():
            if ids.setdefault(fnv(event), event) != event:
                self.complain(event, 'has the same id as %s, rename one of them' % ids[fnv(event)])
            self.add_plays(event, actions)
        bank = {key: self.mixer[key] for key in ('parameters', 'switches', 'states', 'filters', 'buses')}
        bank['events'] = {}
        for event, actions in events.items():
            if any('sound' not in action for action in actions if action.get('do') == 'play'):
                continue
            plays = iter(self.played.get(event, []))
            bank['events'][event] = [new for action in actions for new in self.finish_action(event, action, plays)]
        for name, group in self.mixer['groups'].items():
            self.nodes[name] = {'type': 'group', **group}
        bank['nodes'] = self.nodes
        return bank, dict(self.wavs.values())
