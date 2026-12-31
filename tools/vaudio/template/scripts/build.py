#!/usr/bin/env python3
"""
packs the project into what the robot loads: bank.json, sounds.bin and audioBehaviorSceneEvents.json

  ./build.py /tmp/robot_sounds

the wire-os-victor build runs this for you
"""

import argparse
import hashlib
import json
import os
import struct
import sys
from concurrent.futures import ProcessPoolExecutor

from lib.adpcm import encode_adpcm, encode_adpcm_exactly
from lib.bank import Compiler
from lib.clad import is_clad_current
from lib.files import HERE, read_json
from lib.names import fnv
from lib.wav import read_wav

PACK_MAGIC = b'VSND'
PACK_VERSION = 1
PACK_PCM = 0
PACK_ADPCM = 1
MIN_ADPCM_SNR = 25.0
CACHE_HEADER = '<IIII'


def encode(path):
    samples, loop = read_wav(path)
    codec, data = PACK_ADPCM, encode_adpcm_exactly(samples)
    if data is None:
        data, snr = encode_adpcm(samples)
        if snr < MIN_ADPCM_SNR:
            codec, data = PACK_PCM, samples.tobytes()
    return codec, data, len(samples), loop or (0, 0)


def encode_or_reuse(job):
    path, cache = job
    if cache is None:
        return encode(path)
    with open(path, 'rb') as f:
        cached = os.path.join(cache, hashlib.sha1(f.read()).hexdigest())
    header = struct.calcsize(CACHE_HEADER)
    if os.path.exists(cached):
        with open(cached, 'rb') as f:
            data = f.read()
        codec, count, *loop = struct.unpack_from(CACHE_HEADER, data)
        return codec, data[header:], count, tuple(loop)
    codec, data, count, loop = encode(path)
    partial = '%s.%d' % (cached, os.getpid())
    with open(partial, 'wb') as f:
        f.write(struct.pack(CACHE_HEADER, codec, count, *loop) + data)
    os.rename(partial, cached)
    return codec, data, count, loop


def write_pack(path, sounds):
    offset = 12 + 24 * len(sounds)
    table = bytearray()
    offsets = []
    for name, (codec, data, count, loop) in sounds.items():
        offset += -offset % 4
        offsets.append(offset)
        table += struct.pack('<IIIIII', fnv(name), codec, offset, count, *loop)
        offset += len(data)
    with open(path, 'wb') as f:
        f.write(PACK_MAGIC + struct.pack('<II', PACK_VERSION, len(sounds)) + table)
        for offset, (_, data, _, _) in zip(offsets, sounds.values()):
            f.write(bytes(offset - f.tell()))
            f.write(data)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('output')
    parser.add_argument('--cache', help='a folder to keep encoded sounds in, so the next build is quick')
    parser.add_argument('--quiet', action='store_true', help='only speak up when something is wrong')
    args = parser.parse_args()

    compiler = Compiler(HERE)
    bank, wavs = compiler.compile()
    if compiler.problems:
        sys.exit('\n'.join(['the sounds have some problems:'] + sorted(set(compiler.problems))))
    if not is_clad_current(HERE):
        sys.exit("the clad doesn't match the folders in sounds/, run %s" %
                 os.path.join(HERE, 'scripts', 'update_clad.py'))
    names = sorted(wavs)
    if len({fnv(name) for name in names}) != len(names):
        sys.exit('two wavs have names with the same hash, rename one of them')

    os.makedirs(args.output, exist_ok=True)
    if args.cache:
        os.makedirs(args.cache, exist_ok=True)
    with ProcessPoolExecutor() as pool:
        encoded = pool.map(encode_or_reuse, [(wavs[name], args.cache) for name in names], chunksize=4)
        sounds = dict(zip(names, encoded))
    write_pack(os.path.join(args.output, 'sounds.bin'), sounds)
    with open(os.path.join(args.output, 'bank.json'), 'w') as f:
        json.dump(bank, f, separators=(',', ':'))
    with open(os.path.join(args.output, 'audioBehaviorSceneEvents.json'), 'w') as f:
        json.dump(read_json(os.path.join(HERE, 'mixer', 'scene_events.json')), f, indent=2)
    if not args.quiet:
        print('packed %d events and %d sounds' % (len(bank['events']), len(sounds)))


if __name__ == '__main__':
    main()
