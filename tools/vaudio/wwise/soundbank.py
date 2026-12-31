import array
import json
import math
import os
import random
import re
import struct
import sys
import tempfile
from collections import Counter

from lib.adpcm import BLOCK_BYTES, decode_adpcm
from lib.names import fnv
from lib.wav import SAMPLE_RATE, chunks, decode_with, read_loop, to_mono_pcm, write_wav

WEM_ADPCM = 2
CURVES = ['log3', 'sine', 'log1', 'inv_scurve', 'linear', 'scurve', 'exp1', 'sine_recip', 'exp3', 'constant']
BANK_VERSION = 128
STATE, SOUND, ACTION, EVENT, RANSEQ, SWITCH, ACTOR_MIXER, BUS, LAYER = range(1, 10)
FX_SHARESET, FX_CUSTOM, AUX_BUS = 16, 17, 18
NODE_KINDS = (SOUND, RANSEQ, SWITCH, ACTOR_MIXER, LAYER)
PROP_VOLUME, PROP_PITCH, PROP_LOWPASS, PROP_HIGHPASS, PROP_BUS_VOLUME = 0, 2, 3, 4, 5
PROP_MAKEUP_GAIN, PROP_PRIORITY, PROP_DELAY, PROP_FADE, PROP_PROBABILITY = 6, 7, 0xF, 0x10, 0x11
PROP_AUX_SEND, PROP_LOOP, PROP_INITIAL_DELAY = 0x13, 0x3A, 0x3B
PLUGIN_SILENCE, PLUGIN_SINE, PLUGIN_TONE, PLUGIN_STREAM = 0x650002, 0x640002, 0x660002, 0x6E12C2
PLUGIN_EQ, PLUGIN_ML1, PLUGIN_ML1_MONO, PLUGIN_METER = 0x690003, 0x671003, 0x1001003, 0x810003
PLUGIN_GAIN, PLUGIN_LIMITER, PLUGIN_COMPRESSOR = 0x8B0003, 0x6E0003, 0x6C0003
KROTOS_COMPANY = 269
EQ_TYPES = ['lowpass', 'highpass', 'bandpass', 'notch', 'lowshelf', 'highshelf', 'peak']


def tidy(value):
    if isinstance(value, float):
        value = float('%.6g' % value)
        return int(value) if value.is_integer() else value
    return value


class Reader:
    def __init__(self, data):
        self.data = data
        self.pos = 0

    def read(self, fmt):
        values = struct.unpack_from('<' + fmt, self.data, self.pos)
        self.pos += struct.calcsize('<' + fmt)
        return values if len(values) > 1 else values[0]

    def many(self, count_fmt, fmt):
        return [self.read(fmt) for _ in range(self.read(count_fmt))]

    def props(self):
        ids = self.many('B', 'B')
        out = {}
        for i in ids:
            out[i] = self.data[self.pos:self.pos + 4]
            self.pos += 4
        return out

    def random_props(self):
        return {i: self.read('ff') for i in self.many('B', 'B')}

    def curves(self):
        out = []
        for _ in range(self.read('H')):
            param, _, _, prop, _, _, count = self.read('IBBBIBH')
            out.append((param, prop, [self.read('ffI') for _ in range(count)]))
        return out

    def states(self):
        self.many('B', 'BBB')
        out = {}
        for _ in range(self.read('B')):
            group, _ = self.read('IB')
            out[group] = self.many('B', 'II')
        return out

    def filters(self):
        count = self.read('B')
        if count == 0:
            return []
        bypassed = self.read('B')
        filters = [self.read('BIBB') for _ in range(count)]
        return [f for f in filters if not bypassed & (1 << f[0] | 1 << 4)]

    def node_base(self):
        node = {'filters_override': self.read('B'), 'filters': self.filters()}
        self.read('B')
        node['bus'], node['parent'] = self.read('II')
        self.read('B')
        node['props'] = self.props()
        node['random'] = self.random_props()
        positioning = self.read('B')
        if positioning & 1 and positioning & 8:
            self.read('BI')
        if self.read('B') & 8:
            node['sends'] = [self.read('I') for _ in range(4)]
        node['limit_bits'], _, node['limit'], _, _ = self.read('BBHBB')
        node['states'] = self.states()
        node['curves'] = self.curves()
        return node

    def done(self):
        if self.pos != len(self.data):
            raise ValueError('%d unread bytes' % (len(self.data) - self.pos))


def f32(raw):
    return struct.unpack('<f', raw)[0]


def i32(raw):
    return struct.unpack('<i', raw)[0]


def parse_object(kind, body):
    r = Reader(body)
    if kind == STATE:
        ids = [r.read('H') for _ in range(r.read('H'))]
        out = dict(zip(ids, [r.read('f') for _ in ids]))
    elif kind == SOUND:
        plugin, _, source, _, _ = r.read('IBIIB')
        params = b''
        if plugin & 0xF in (2, 5):
            size = r.read('I')
            params = body[r.pos:r.pos + size]
            r.pos += size
        out = r.node_base()
        out.update(plugin=plugin, source=source, params=params)
    elif kind == RANSEQ:
        out = r.node_base()
        out['loops'] = r.read('HHH')[0]
        out['transition_ms'] = r.read('fff')[0]
        out['avoid'], out['transition'], out['shuffle'], out['sequence'], out['bits'] = r.read('HBBBB')
        r.many('I', 'I')
        out['items'] = r.many('H', 'Ii')
    elif kind == SWITCH:
        out = r.node_base()
        out['is_state'], out['group'], out['default'], out['live'] = r.read('BIIB')
        r.many('I', 'I')
        out['cases'] = {}
        for _ in range(r.read('I')):
            value = r.read('I')
            out['cases'][value] = r.many('I', 'I')
        out['fades'] = {n: (fade_out, fade_in) for n, _, _, fade_out, fade_in in r.many('I', 'IBBii')}
    elif kind == ACTOR_MIXER:
        out = r.node_base()
        out['items'] = r.many('I', 'I')
    elif kind == LAYER:
        out = r.node_base()
        out['items'] = r.many('I', 'I')
        if r.read('I') != 0:
            raise ValueError('blend layers are not supported')
        r.read('B')
    elif kind == ACTION:
        kind, target, _ = r.read('HIB')
        out = {'type': kind, 'target': target, 'props': r.props()}
        r.random_props()
        out['tail'] = Reader(body[r.pos:])
        r.pos = len(body)
    elif kind == EVENT:
        out = {'actions': r.many('B', 'I')}
    elif kind in (BUS, AUX_BUS):
        out = {'parent': r.read('I')}
        if out['parent'] == 0:
            r.read('I')
        out['props'] = r.props()
        positioning = r.read('B')
        if positioning & 1 and positioning & 8:
            r.read('BI')
        if r.read('B') & 8:
            r.read('IIII')
        r.read('BHIB')
        out['recovery_ms'], _ = r.read('if')
        out['ducks'] = r.many('I', 'IfiiBB')
        out['filters'] = r.filters()
        r.read('IBB')
        out['curves'] = r.curves()
        out['states'] = r.states()
    elif kind in (FX_SHARESET, FX_CUSTOM):
        plugin, size = r.read('II')
        return {'plugin': plugin, 'params': body[8:8 + size]}
    else:
        return None
    r.done()
    return out


def bank_paths(folder):
    out = []
    for root, _, files in os.walk(folder):
        out += [os.path.join(root, f) for f in files if f.endswith('.bnk')]
    return sorted(out, key=lambda p: (os.path.basename(p) != 'Init.bnk', p))


class Banks:
    def __init__(self, folder):
        self.kinds = {}
        self.objects = {}
        self.media = {}
        self.global_settings = None
        for path in bank_paths(folder):
            self.load(path)
        for root, _, files in os.walk(folder):
            for f in files:
                if f.endswith('.wem'):
                    with open(os.path.join(root, f), 'rb') as wem:
                        self.media[int(f[:-4])] = wem.read()

    def load(self, path):
        with open(path, 'rb') as f:
            data = f.read()
        pos = 0
        index = []
        while pos < len(data):
            tag, size = struct.unpack_from('<4sI', data, pos)
            body = data[pos + 8:pos + 8 + size]
            pos += 8 + size
            if tag == b'BKHD':
                version = struct.unpack_from('<I', body)[0]
                if version != BANK_VERSION:
                    sys.exit('%s is bank version %d, only %d is supported' % (path, version, BANK_VERSION))
            elif tag == b'DIDX':
                index = [struct.unpack_from('<III', body, i) for i in range(0, size, 12)]
            elif tag == b'DATA':
                for media, offset, length in index:
                    self.media[media] = body[offset:offset + length]
            elif tag == b'STMG':
                self.global_settings = body
            elif tag == b'HIRC':
                r = Reader(body)
                for _ in range(r.read('I')):
                    kind, length, ident = r.read('BII')
                    try:
                        parsed = parse_object(kind, body[r.pos:r.pos + length - 4])
                    except (ValueError, struct.error) as e:
                        sys.exit('%s: object %d (type %d): %s' % (path, ident, kind, e))
                    r.pos += length - 4
                    self.kinds[ident] = kind
                    self.objects[ident] = parsed


def load_names(folder):
    metadata = os.path.join(folder, '..', '..', 'metadata', 'Victor_Linux')
    names = {0: 'None'}
    media = {}
    for root, _, files in os.walk(metadata):
        for f in files:
            if not f.endswith('.txt'):
                continue
            with open(os.path.join(root, f), encoding='utf-8', errors='replace') as txt:
                for line in txt:
                    cells = line.rstrip('\n').split('\t')
                    if len(cells) > 2 and cells[0] == '' and cells[1].isdigit() and fnv(cells[2]) == int(cells[1]):
                        names[int(cells[1])] = cells[2]
    info = os.path.join(metadata, 'SoundbanksInfo.json')
    if os.path.exists(info):
        with open(info) as f:
            info = json.load(f)['SoundBanksInfo']
        lists = [info['StreamedFiles']] + [b.get('IncludedMemoryFiles', []) for b in info['SoundBanks']]
        for entry in (e for entries in lists for e in entries):
            media[int(entry['Id'])] = os.path.splitext(entry['ShortName'].replace('\\', '/').split('/')[-1])[0]
    return names, media


def normalization(wem):
    parts = chunks(wem)
    if b'akd ' not in parts:
        return 0
    return round(20 * math.log10(struct.unpack_from('<f', parts[b'akd '], 4)[0]), 2)


class Exporter:
    def __init__(self, banks, names, media_names):
        self.banks = banks
        self.names = names
        self.objects = banks.objects
        self.kinds = banks.kinds
        self.missing = Counter()
        self.tones = {}
        self.media_files = {}
        taken = set()
        for media in sorted(banks.media):
            name = media_names.get(media, 'Sound_%d' % media)
            if name.lower() in taken:
                name = '%s_%d' % (name, media)
            taken.add(name.lower())
            self.media_files[media] = name + '.wav'
        self.used_media = set()
        self.filter_names = {}
        self.filters = {}

    def name(self, ident):
        return self.names.get(ident, '#%d' % ident)

    def reachable(self):
        out = set()
        todo = [self.objects[a]['target'] for i, k in self.kinds.items() if k == EVENT
                for a in self.objects[i]['actions']]
        while todo:
            i = todo.pop()
            if i in out or self.kinds.get(i) not in NODE_KINDS:
                continue
            out.add(i)
            todo += self.children(i) + [self.objects[i]['parent']]
        return out

    def children(self, ident):
        node = self.objects[ident]
        kind = self.kinds[ident]
        if kind == RANSEQ:
            return [i for i, _ in node['items']]
        if kind == SWITCH:
            return [i for items in node['cases'].values() for i in items]
        return list(node.get('items', []))

    def name_nodes(self):
        nodes = self.reachable()
        played_by = {}
        used_by = {}
        for event, kind in self.kinds.items():
            if kind == EVENT:
                for action in self.objects[event]['actions']:
                    used_by.setdefault(self.objects[action]['target'], self.name(event))
                    if self.objects[action]['type'] & 0xFF00 == 0x0400:
                        played_by.setdefault(self.objects[action]['target'], self.name(event))
        guesses = {}

        def guess(ident):
            if ident in guesses:
                return guesses[ident]
            node = self.objects[ident]
            if self.kinds[ident] == SOUND:
                if node['source'] in self.banks.media:
                    name = self.media_files[node['source']][:-4]
                elif node['plugin'] == PLUGIN_SILENCE:
                    name = 'Silence'
                else:
                    name = re.sub('^Play_+', '', played_by.get(ident, 'Source_%d' % node['source']))
            else:
                inside = [guess(c) for c in self.children(ident) if c in nodes]
                inside = [n for n in inside if n != 'Silence'] or inside
                name = os.path.commonprefix(inside)
                if ident in played_by:
                    name = re.sub('^Play_+', '', played_by[ident])
                name = re.sub(r'[_\W]*\d*$', '', name)
                if len(name) < 4:
                    name = re.sub('^[A-Za-z]+__', '', used_by.get(ident, 'Group'))
            guesses[ident] = name
            return name

        sys.setrecursionlimit(10000)
        out = {}
        taken = Counter()
        for ident in sorted(nodes, key=lambda i: (self.kinds[i] != SOUND, i)):
            base = guess(ident)
            suffix = {RANSEQ: '/pick', SWITCH: '/switch', ACTOR_MIXER: '/group', LAYER: '/group'}
            base += suffix.get(self.kinds[ident], '')
            if self.kinds[ident] == RANSEQ and self.objects[ident]['sequence']:
                base = base[:-5] + '/sequence'
            taken[base] += 1
            out[ident] = base if taken[base] == 1 else '%s/%d' % (base, taken[base])
        return out

    def curve_list(self, curves):
        out = []
        for param, prop, points in curves:
            prop = {PROP_VOLUME: 'level', PROP_BUS_VOLUME: 'level', PROP_PITCH: 'pitch', PROP_LOWPASS: 'lowpass',
                    PROP_HIGHPASS: 'highpass'}[prop]
            out.append({'parameter': self.name(param), 'property': prop,
                        'points': [[tidy(x), tidy(y), CURVES[c]] for x, y, c in points]})
        return out

    def state_list(self, states):
        out = {}
        for group, values in states.items():
            if values:
                out[self.name(group)] = {self.name(v): tidy(sum(self.objects[obj].values())) for v, obj in values}
        return out

    def filter_list(self, filters):
        out = []
        for _, ident, _, _ in sorted(filters):
            if ident not in self.filter_names:
                self.filter_names[ident] = self.export_filter(ident)
            out += self.filter_names[ident]
        return out

    def export_filter(self, ident):
        fx = self.objects[ident]
        plugin = fx['plugin']
        r = Reader(fx['params'])
        made = []
        if plugin == PLUGIN_METER:
            return []
        if plugin == PLUGIN_EQ:
            bands = [r.read('IfffB') for _ in range(3)]
            gain = r.read('f')
            for kind, band_gain, freq, q, on in bands:
                kind = EQ_TYPES[kind]
                if kind in ('lowpass', 'highpass'):
                    q = math.sqrt(0.5)
                if on and (band_gain != 0 or kind in ('lowpass', 'highpass', 'bandpass', 'notch')):
                    made.append({'type': kind, 'frequency': freq, 'q': q, 'gain': band_gain})
            if gain != 0:
                made.append({'type': 'gain', 'gain': gain})
        elif plugin == PLUGIN_GAIN:
            made.append({'type': 'gain', 'gain': r.read('f')})
        elif plugin == PLUGIN_LIMITER:
            threshold, ratio, lookahead, release, gain = r.read('fffff')
            made.append({'type': 'limiter', 'threshold': threshold, 'ratio': ratio, 'lookahead_ms': lookahead * 1000,
                         'release_ms': release * 1000, 'gain': gain})
        elif plugin == PLUGIN_COMPRESSOR:
            threshold, ratio, attack, release, gain = r.read('fffff')
            made.append({'type': 'compressor', 'threshold': threshold, 'ratio': ratio, 'attack_ms': attack * 1000,
                         'release_ms': release * 1000, 'gain': gain})
        elif plugin in (PLUGIN_ML1, PLUGIN_ML1_MONO):
            ceiling, threshold, knee, release, mode = r.read('ffffI')
            made.append({'type': 'maximizer', 'ceiling': ceiling, 'threshold': threshold, 'knee': knee,
                         'release_ms': release, 'mode': mode})
        elif plugin >> 4 & 0xFFF == KROTOS_COMPANY:
            carrier, freq, freq_max, freq_min, waveform, attack, release, tracker = r.read('IfffIffI')
            made.append({'type': 'vocoder', 'carrier': carrier, 'frequency': freq, 'frequency_max': freq_max,
                         'frequency_min': freq_min, 'waveform': waveform, 'attack_ms': attack, 'release_ms': release,
                         'pitch_tracker': tracker, 'eq': [tidy(r.read('f')) for _ in range(8)], 'wet': r.read('f'),
                         'dry': r.read('f')})
        else:
            sys.exit('filter %d uses unknown plugin 0x%x' % (ident, plugin))
        names = []
        for i, f in enumerate(made):
            name = '%s_%d' % (f['type'], ident) + ('_%d' % i if len(made) > 1 else '')
            self.filters[name] = {k: tidy(v) for k, v in f.items()}
            names.append(name)
        return names

    def tone(self, node):
        params = node['params'] or self.objects[node['source']]['params']
        r = Reader(params)
        if node['plugin'] == PLUGIN_SINE:
            freq, gain, length = r.read('fff')
            return ('sine', gain, freq, freq, False, length)
        gain, start, stop, _, _, sweep, log, _, _, kind, _, length = r.read('fffffBIffIIf')
        kind = ['sine', 'triangle', 'square', 'saw', 'white', 'pink'][kind]
        return (kind, gain, start, stop if sweep else start, bool(log), length)

    def export_node(self, ident, node_names):
        node = self.objects[ident]
        kind = self.kinds[ident]
        props = node['props']
        out = {}
        if node['parent'] in node_names:
            out['parent'] = node_names[node['parent']]
        if node['bus'] != 0:
            out['bus'] = self.name(node['bus'])
        volume = sum(f32(props[p]) for p in (PROP_VOLUME, PROP_MAKEUP_GAIN) if p in props)
        if kind == SOUND and node['source'] in self.banks.media:
            volume += normalization(self.banks.media[node['source']])
        for key, value, default in (('volume', volume, 0),
                                    ('pitch', f32(props.get(PROP_PITCH, bytes(4))), 0),
                                    ('lowpass', f32(props.get(PROP_LOWPASS, bytes(4))), 0),
                                    ('highpass', f32(props.get(PROP_HIGHPASS, bytes(4))), 0),
                                    ('delay_ms', f32(props.get(PROP_INITIAL_DELAY, bytes(4))) * 1000, 0),
                                    ('priority', f32(props.get(PROP_PRIORITY, struct.pack('<f', 50))), 50)):
            if value != default:
                out[key] = tidy(value)
        for prop, key in ((PROP_VOLUME, 'volume_random'), (PROP_PITCH, 'pitch_random')):
            if prop in node['random']:
                out[key] = [tidy(v) for v in node['random'][prop]]
        if node['limit']:
            out['limit'] = {'count': node['limit'], 'keep': 'oldest' if node['limit_bits'] & 1 else 'newest',
                            'shared': bool(node['limit_bits'] & 4)}
        if node['limit_bits'] & 8:
            out['ignore_parent_limit'] = True
        if 'sends' in node:
            out['sends'] = {self.name(bus): tidy(f32(props.get(PROP_AUX_SEND + i, bytes(4))))
                            for i, bus in enumerate(node['sends']) if bus != 0}
        if node['curves']:
            out['curves'] = self.curve_list(node['curves'])
        states = self.state_list(node['states'])
        if states:
            out['states'] = states
        filters = self.filter_list(node['filters'])
        if filters:
            out['filters'] = filters

        if kind == SOUND:
            out['type'] = 'sound'
            if node['source'] in self.banks.media:
                self.used_media.add(node['source'])
                out['file'] = self.media_files[node['source']]
            elif node['plugin'] == PLUGIN_SILENCE:
                params = node['params'] or self.objects[node['source']]['params']
                out['silence_ms'] = tidy(struct.unpack_from('<f', params)[0] * 1000)
            elif node['plugin'] in (PLUGIN_SINE, PLUGIN_TONE):
                out['file'] = '%s.wav' % node_names[ident].split('/')[0]
                self.tones[out['file']] = self.tone(node)
            elif node['plugin'] == PLUGIN_STREAM:
                out['stream'] = node['params'][6] if node['params'] else self.objects[node['source']]['params'][0]
            else:
                sys.exit('sound %d uses unknown plugin 0x%x' % (ident, node['plugin']))
            if PROP_LOOP in props:
                out['loops'] = i32(props[PROP_LOOP])
        elif kind == RANSEQ:
            out['type'] = 'sequence' if node['sequence'] else 'random'
            items = [(node_names[i], w) for i, w in node['items'] if i in node_names]
            if any(w != 50000 for _, w in items):
                out['items'] = [[n, tidy(w / 1000)] for n, w in items]
            else:
                out['items'] = [n for n, _ in items]
            if not node['sequence']:
                if node['shuffle']:
                    out['shuffle'] = True
                if node['avoid']:
                    out['avoid_repeats'] = node['avoid']
            if node['bits'] & 8:
                out['continuous'] = True
                out['loops'] = node['loops']
                transition = [None, 'crossfade', 'crossfade_power', 'delay', None, 'trigger_rate'][node['transition']]
                if transition:
                    out['transition'] = transition
                    out['transition_ms'] = tidy(node['transition_ms'])
        elif kind == SWITCH:
            out['type'] = 'switch'
            out['state' if node['is_state'] else 'switch'] = self.name(node['group'])
            out['default'] = self.name(node['default'])
            out['cases'] = {self.name(v): [node_names[i] for i in items if i in node_names]
                            for v, items in node['cases'].items()}
            if node['live']:
                out['live'] = True
                fades = list(node['fades'].values())
                out['fade_out_ms'] = max(f[0] for f in fades)
                out['fade_in_ms'] = max(f[1] for f in fades)
        else:
            out['type'] = 'group'
            out['items'] = [node_names[i] for i in node['items'] if i in node_names]
        return out

    def export_action(self, action, node_names, event):
        kind, target = action['type'], action['target']
        props, tail = action['props'], action['tail']
        out = {}
        if kind in (0x0403, 0x0102, 0x0103, 0x0202, 0x0302, 0x0802, 0x0902, 0x2202):
            if target not in node_names:
                self.missing[event] += 1
                return None
            out = {'do': {0x04: 'play', 0x01: 'stop', 0x02: 'pause', 0x03: 'resume', 0x08: 'pitch', 0x09: 'pitch',
                          0x22: 'reset_playlist'}[kind >> 8], 'node': node_names[target]}
            if kind & 0xFF == 0x02 and kind >> 8 != 0x22:
                out['everywhere'] = True
        elif kind == 0x0105:
            out = {'do': 'stop_all'}
        elif kind == 0x1204:
            out = {'do': 'state', 'group': self.name(tail.read('I')), 'value': self.name(tail.read('I'))}
        elif kind == 0x1901:
            out = {'do': 'switch', 'group': self.name(tail.read('I')), 'value': self.name(tail.read('I'))}
        elif kind >> 8 == 0x13:
            out = {'do': 'parameter', 'parameter': self.name(target)}
        elif kind >> 8 == 0x14:
            out = {'do': 'reset_parameter', 'parameter': self.name(target)}
            if kind & 0xFF == 0x02:
                out['everywhere'] = True
        else:
            sys.exit('%s: unknown action 0x%04x' % (event, kind))

        if kind >> 8 in (0x01, 0x02, 0x03, 0x04, 0x08, 0x09, 0x13, 0x14):
            curve = CURVES[tail.read('B') & 0x1F]
            if PROP_FADE in props:
                out['fade_ms'] = i32(props[PROP_FADE])
                if curve != 'linear':
                    out['curve'] = curve
        if kind >> 8 in (0x08, 0x09):
            tail.read('B')
            out['pitch'] = tidy(tail.read('f'))
        elif kind >> 8 == 0x13:
            tail.read('BB')
            out['value'] = tidy(tail.read('f'))
        elif kind == 0x0105:
            tail.read('B')
            keep = [node_names[i] for i, _ in tail.many('B', 'IB') if i in node_names]
            if keep:
                out['except'] = keep
        if PROP_DELAY in props:
            out['delay_ms'] = i32(props[PROP_DELAY])
        if PROP_PROBABILITY in props:
            out['probability'] = tidy(f32(props[PROP_PROBABILITY]))
        return out

    def export_bus(self, ident):
        bus = self.objects[ident]
        out = {}
        if bus['parent'] in self.objects:
            out['parent'] = self.name(bus['parent'])
        volume = sum(f32(bus['props'][p]) for p in (PROP_VOLUME, PROP_BUS_VOLUME) if p in bus['props'])
        if volume != 0:
            out['volume'] = tidy(volume)
        if bus['curves']:
            out['curves'] = self.curve_list(bus['curves'])
        states = self.state_list(bus['states'])
        if states:
            out['states'] = states
        ducks = {self.name(target): {'volume': tidy(volume), 'fade_out_ms': fade_out, 'fade_in_ms': fade_in,
                                     'hold_ms': bus['recovery_ms'], 'curve': CURVES[curve]}
                 for target, volume, fade_out, fade_in, curve, _ in bus['ducks'] if volume != 0}
        if ducks:
            out['ducks'] = ducks
        filters = self.filter_list(bus['filters'])
        if filters:
            out['filters'] = filters
        return out

    def export_globals(self, bank):
        r = Reader(self.banks.global_settings)
        r.read('fHH')
        for _ in range(r.read('I')):
            group, transition = r.read('II')
            r.many('I', 'III')
            bank['states'][self.name(group)] = {'fade_ms': transition}
        for _ in range(r.read('I')):
            group, param, _ = r.read('IIB')
            points = [[tidy(x), self.name(v)] for x, v, _ in r.many('I', 'fII')]
            bank['switches'][self.name(group)] = {'parameter': self.name(param), 'points': points}
        for _ in range(r.read('I')):
            param, default, ramp, up, down, _ = r.read('IfIffB')
            entry = {'default': tidy(default)}
            if ramp:
                entry.update(smoothing=['', 'slew', 'filter'][ramp], up=tidy(up), down=tidy(down))
            bank['parameters'][self.name(param)] = entry

    def export(self):
        bank = {'parameters': {}, 'switches': {}, 'states': {}, 'filters': {}, 'buses': {}, 'events': {}, 'nodes': {}}
        self.export_globals(bank)
        for ident, kind in self.kinds.items():
            if kind in (BUS, AUX_BUS):
                bank['buses'][self.name(ident)] = self.export_bus(ident)
        node_names = self.name_nodes()
        for ident in sorted(node_names, key=lambda i: node_names[i]):
            bank['nodes'][node_names[ident]] = self.export_node(ident, node_names)
        for ident in sorted((i for i, k in self.kinds.items() if k == EVENT), key=self.name):
            actions = [self.export_action(self.objects[a], node_names, self.name(ident))
                       for a in self.objects[ident]['actions']]
            bank['events'][self.name(ident)] = [a for a in actions if a]
        bank['filters'] = dict(sorted(self.filters.items()))
        used = json.dumps([bank[key] for key in ('switches', 'buses', 'events', 'nodes')])
        bank['parameters'] = {k: v for k, v in bank['parameters'].items() if k[0] != '#' or json.dumps(k) in used}
        for key in ('parameters', 'switches', 'states'):
            bank[key] = dict(sorted(bank[key].items()))
        return bank


def export_tone(job):
    (kind, gain, start, stop, log, length), path = job
    rng = random.Random(0)
    count = int(length * SAMPLE_RATE)
    stop = min(stop, SAMPLE_RATE / 2)
    level = 32767 * 10 ** (gain / 20)
    phase = 0.0
    pink = [0.0] * 3
    out = array.array('h')
    for i in range(count):
        t = i / count
        freq = start + (stop - start) * (t * t if log else t)
        phase = (phase + freq / SAMPLE_RATE) % 1
        if kind == 'sine':
            value = math.sin(2 * math.pi * phase)
        elif kind == 'triangle':
            value = 4 * abs(phase - 0.5) - 1
        elif kind == 'square':
            step = 2 * freq / SAMPLE_RATE
            value = (abs(phase - 0.5) - abs((phase + step) % 1 - 0.5)) / step
        elif kind == 'saw':
            value = 2 * phase - 1
        else:
            value = rng.uniform(-1, 1)
            if kind == 'pink':
                pink = [0.99765 * pink[0] + value * 0.0990460, 0.96300 * pink[1] + value * 0.2965164,
                        0.57000 * pink[2] + value * 1.0526913]
                value = (sum(pink) + value * 0.1848) / 6.8
        out.append(max(-32768, min(32767, int(value * level))))
    write_wav(path, out)


def export_wem(job):
    wem, path = job
    parts = chunks(wem)
    codec, channels, rate, _, align = struct.unpack_from('<HHIIH', parts[b'fmt '])
    if (codec, channels, rate, align) == (WEM_ADPCM, 1, SAMPLE_RATE, BLOCK_BYTES):
        data = parts[b'data']
        write_wav(path, decode_adpcm(data[:len(data) // BLOCK_BYTES * BLOCK_BYTES]), read_loop(parts))
        return
    with tempfile.TemporaryDirectory() as tmp:
        source, decoded = os.path.join(tmp, 'in.wem'), os.path.join(tmp, 'out.wav')
        with open(source, 'wb') as f:
            f.write(wem)
        decode_with(['vgmstream-cli', '-i', '-o', decoded, source])
        write_wav(path, to_mono_pcm(decoded))
