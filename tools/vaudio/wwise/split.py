from collections import Counter

KINDS = {'random': 'random', 'sequence': 'sequence', 'group': 'together'}
TARGETED = ('stop', 'pause', 'resume', 'pitch', 'reset_playlist')


def children(node):
    items = [item[0] if isinstance(item, list) else item for item in node.get('items', [])]
    for case in node.get('cases', {}).values():
        items += case
    return items


class Splitter:
    """turns the one giant bank.json into one small file per event"""

    def __init__(self, bank):
        self.bank = bank
        self.nodes = bank['nodes']
        actions = [(event, action) for event, actions in bank['events'].items() for action in actions]
        self.roots = {}
        for event, action in actions:
            if action['do'] == 'play':
                self.roots.setdefault(action['node'], []).append(event)
        self.played = set()
        todo = list(self.roots)
        while todo:
            name = todo.pop()
            if name not in self.played:
                self.played.add(name)
                todo += children(self.nodes[name])
        targets = [action['node'] for _, action in actions if action['do'] in TARGETED]
        self.groups = self.find_groups(targets)
        self.taken = set(bank['events'])
        self.group_names = {name: self.unique(self.group_name(name)) for name in sorted(self.groups)}
        self.labels = {}
        plays = Counter(event for event, action in actions if action['do'] == 'play')
        targets += [name for _, action in actions for name in action.get('except', [])]
        for name in sorted(self.played):
            events = self.roots.get(name, [])
            is_repeated = any(count > 1 for count in Counter(children(self.nodes[name])).values())
            if len(events) > 1 or (name in targets and plays[events[0]] > 1):
                self.labels[name] = self.unique(name.split('/')[0])
            if is_repeated:
                for child, count in Counter(children(self.nodes[name])).items():
                    if count > 1:
                        self.labels[child] = self.unique(child.split('/')[0])

    def find_groups(self, targets):
        out = set()
        for name in list(self.roots) + targets:
            if name in self.played:
                name = self.nodes[name].get('parent')
            while name:
                if self.nodes[name]['type'] == 'group':
                    out.add(name)
                name = self.nodes[name].get('parent')
        return out

    def group_name(self, name):
        base = name.split('/')[0]
        return base if '__' in base else self.nodes[name].get('bus', base).replace(' ', '_')

    def unique(self, name):
        out, count = name, 1
        while out in self.taken:
            count += 1
            out = '%s_%d' % (name, count)
        self.taken.add(out)
        return out

    def tree(self, name, is_root=False):
        node = dict(self.nodes[name])
        kind = node.pop('type')
        parent = node.pop('parent', None)
        out = {}
        if name in self.labels:
            out['name'] = self.labels[name]
        if is_root and parent:
            out['group'] = self.group_names[parent]
        if 'file' in node:
            out['wav'] = node.pop('file')
        if kind == 'switch':
            for key in ('switch', 'state', 'default'):
                if key in node:
                    out[key] = node.pop(key)
            out['cases'] = {case: [self.tree(i) for i in items] for case, items in node.pop('cases').items()}
        items = node.pop('items', [])
        out.update(node)
        if kind in KINDS:
            out[KINDS[kind]] = [self.item(i) for i in items]
        return out['wav'] if list(out) == ['wav'] else out

    def item(self, item):
        if not isinstance(item, list):
            return self.tree(item)
        name, weight = item
        out = self.tree(name)
        if weight != 50:
            out = {'wav': out} if isinstance(out, str) else out
            out['weight'] = weight
        return out

    def target(self, name):
        if name in self.group_names:
            return self.group_names[name]
        if name in self.labels:
            return self.labels[name]
        return self.roots[name][0] if name in self.roots else None

    def action(self, action):
        out = {'do': action['do']}
        if action['do'] == 'play':
            out.update((k, v) for k, v in action.items() if k not in ('do', 'node'))
            out['sound'] = self.tree(action['node'], True)
            return out
        if 'node' in action:
            out['target'] = self.target(action['node'])
            if out['target'] is None:
                return None
        for key, value in action.items():
            if key == 'except':
                out[key] = [self.target(name) for name in value]
            elif key != 'node':
                out[key] = value
        return out

    def events(self):
        out = {}
        for event, actions in self.bank['events'].items():
            actions = [self.action(action) for action in actions]
            out[event] = {'actions': [action for action in actions if action]}
        return out

    def mixer(self):
        groups = {}
        for name, new_name in sorted(self.group_names.items(), key=lambda pair: pair[1]):
            group = {k: v for k, v in self.nodes[name].items() if k not in ('type', 'items', 'parent')}
            parent = self.nodes[name].get('parent')
            groups[new_name] = {'parent': self.group_names[parent], **group} if parent else group
        out = {'groups': groups}
        for key in ('buses', 'filters', 'parameters', 'switches', 'states'):
            out[key] = self.bank[key]
        return out
