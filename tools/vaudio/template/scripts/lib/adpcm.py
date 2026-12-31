import array
import math
import struct

BLOCK_BYTES = 36
BLOCK_SAMPLES = 64
ADPCM_STEPS = [
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107,
    118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
    1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894,
    6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794,
    32767]
ADPCM_INDEXES = [-1, -1, -1, -1, 2, 4, 6, 8]


def encode_adpcm(samples):
    samples = list(samples) + [0] * (-len(samples) % BLOCK_SAMPLES)
    out = bytearray()
    index = 0
    noise = signal = 1
    for start in range(0, len(samples), BLOCK_SAMPLES):
        block = samples[start:start + BLOCK_SAMPLES]
        best = None
        for first in {index, max(0, index - 6), min(88, index + 6)}:
            predicted, i, error, nibbles = block[0], first, 0, []
            for sample in block[1:]:
                diff = sample - predicted
                step = ADPCM_STEPS[i]
                n = min(7, (abs(diff) << 2) // step)
                delta = ((n * 2 + 1) * step) >> 3
                predicted = max(-32768, predicted - delta) if diff < 0 else min(32767, predicted + delta)
                i = max(0, min(88, i + ADPCM_INDEXES[n]))
                nibbles.append(n | (8 if diff < 0 else 0))
                error += (sample - predicted) ** 2
            if best is None or error < best[0]:
                best = (error, first, nibbles + [0], i)
        error, first, nibbles, index = best
        out += struct.pack('<hBB', block[0], first, 0)
        out += bytes(nibbles[k] | nibbles[k + 1] << 4 for k in range(0, BLOCK_SAMPLES, 2))
        noise += error
        signal += sum(s * s for s in block)
    return bytes(out), 10 * math.log10(signal / noise)


def make_moves():
    moves = []
    for index, step in enumerate(ADPCM_STEPS):
        table = {}
        for nibble in range(8):
            delta = ((nibble * 2 + 1) * step) >> 3
            following = max(0, min(88, index + ADPCM_INDEXES[nibble]))
            table[-delta] = (nibble | 8, following)
            table[delta] = (nibble, following)
        moves.append(table)
    return moves


ADPCM_MOVES = make_moves()


def decode_adpcm(data):
    out = array.array('h')
    for start in range(0, len(data), BLOCK_BYTES):
        value, index = struct.unpack_from('<hB', data, start)
        out.append(value)
        for i in range(BLOCK_SAMPLES - 1):
            nibble = data[start + 4 + i // 2] >> (4 * (i & 1)) & 0xF
            delta = ((nibble & 7) * 2 + 1) * ADPCM_STEPS[index] >> 3
            value = max(-32768, min(32767, value - delta if nibble & 8 else value + delta))
            index = max(0, min(88, index + ADPCM_INDEXES[nibble & 7]))
            out.append(value)
    return out


def match_block(block, index):
    nibbles = []
    value = block[0]
    for sample in block[1:]:
        move = ADPCM_MOVES[index].get(sample - value)
        if move is None and sample in (-32768, 32767):
            reach = [(abs(d), m) for d, m in ADPCM_MOVES[index].items() if abs(value + d) >= 32767 and d * sample > 0]
            move = min(reach)[1] if reach else None
        if move is None:
            return None, 0
        nibbles.append(move[0])
        index = move[1]
        value = sample
    return nibbles + [0], index


def encode_adpcm_exactly(samples):
    if len(samples) % BLOCK_SAMPLES:
        return None
    out = bytearray()
    index = 0
    for start in range(0, len(samples), BLOCK_SAMPLES):
        block = samples[start:start + BLOCK_SAMPLES]
        for first in sorted(range(89), key=lambda i: abs(i - index)):
            nibbles, following = match_block(block, first)
            if nibbles:
                break
        else:
            return None
        out += struct.pack('<hBB', block[0], first, 0)
        out += bytes(nibbles[k] | nibbles[k + 1] << 4 for k in range(0, BLOCK_SAMPLES, 2))
        index = following
    return bytes(out)
