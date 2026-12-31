import re

EVENT_NAME = re.compile(r'^([A-Za-z]+)__([A-Za-z]\w*?)__([A-Za-z]\w*)$')


def fnv(name):
    value = 2166136261
    for byte in name.lower().encode():
        value = (value * 16777619) & 0xFFFFFFFF ^ byte
    return value


def split_event_name(name):
    match = EVENT_NAME.match(name)
    return match.groups() if match else None
