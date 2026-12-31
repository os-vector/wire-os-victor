import array
import struct
import subprocess
import sys

SAMPLE_RATE = 32000
WAVE_PCM = 1


def chunks(data):
    pos = 12
    out = {}
    while pos + 8 <= len(data):
        tag, size = struct.unpack_from('<4sI', data, pos)
        out[tag] = data[pos + 8:pos + 8 + size]
        pos += 8 + size + (size & 1)
    return out


def write_wav(path, samples, loop=None):
    data = samples.tobytes()
    fmt = struct.pack('<HHIIHH', WAVE_PCM, 1, SAMPLE_RATE, SAMPLE_RATE * 2, 2, 16)
    body = b'WAVEfmt ' + struct.pack('<I', len(fmt)) + fmt + b'data' + struct.pack('<I', len(data)) + data
    if loop:
        body += b'smpl' + struct.pack('<I9I6I', 60, 0, 0, 1000000000 // SAMPLE_RATE, 60, 0, 0, 0, 1, 0,
                                      0, 0, loop[0], loop[1], 0, 0)
    with open(path, 'wb') as f:
        f.write(b'RIFF' + struct.pack('<I', len(body)) + body)


def read_loop(parts):
    if b'smpl' in parts and struct.unpack_from('<I', parts[b'smpl'], 28)[0]:
        return struct.unpack_from('<II', parts[b'smpl'], 44)
    return None


def decode_with(command):
    result = subprocess.run(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if result.returncode != 0:
        sys.exit('%s failed: %s' % (command[0], result.stderr.decode(errors='replace')))
    return result.stdout


def to_mono_pcm(path):
    raw = decode_with(['ffmpeg', '-v', 'error', '-i', path, '-ac', '1', '-ar', str(SAMPLE_RATE), '-f', 's16le', '-'])
    return array.array('h', raw)


def read_wav(path):
    with open(path, 'rb') as f:
        data = f.read()
    if data[:4] != b'RIFF':
        return to_mono_pcm(path), None
    parts = chunks(data)
    codec, channels, rate, _, _, bits = struct.unpack_from('<HHIIHH', parts[b'fmt '])
    loop = read_loop(parts)
    if (codec, channels, rate, bits) == (WAVE_PCM, 1, SAMPLE_RATE, 16):
        samples = array.array('h')
        samples.frombytes(parts[b'data'][:len(parts[b'data']) // 2 * 2])
        return samples, loop
    if loop:
        loop = tuple(point * SAMPLE_RATE // rate for point in loop)
    return to_mono_pcm(path), loop
