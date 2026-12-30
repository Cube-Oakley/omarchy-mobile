#!/usr/bin/env python3
"""omalauncher's widget store (github.com/SimonSchubert/omarchy-widgets) for
Omarchy Mobile's home screen: the same reviewed catalog, the same files and
the same install records as omalauncher keeps, so the widgets folder works on
either.

  catalog KIND [refresh]  {entries, error, stale}: the catalog of widgets,
                          faces or apps, each entry with installed (its
                          version, or null), update, changed (its commands or
                          packages differ from the ones approved) and
                          supported (this launcher's OWL level runs it)
  install KIND ID         download, check its SHA-256 against the catalog and
                          save it: {file}
  remove KIND ID          delete an installed one and its record
  shared LINK             a widget from a share link (…/w#owl1.<data> or
                          …/w#dpaste.<id>): {text, file}
  save-shared FILE        save a shared widget read from stdin (shared-*.owl)
  save-review FILE        save a shared widget read from stdin for an agent to
                          review, in .review/ (never loaded): {path}
  swipe-up FILE|none      the panel the swipe up opens (omalauncher's
                          gestures.swipe-up in its style.toml), or none for
                          the shell's own drawer; the rest of the file stays
  link FILE               {link}: a share link holding the widget file
                          (…/w#owl1.<raw DEFLATE, base64url>), as
                          omalauncher's share makes
  agents                  {agents}: the coding agents installed here (omalauncher's
                          list), each with whether its terminal tile exists
  add-agent BIN           write its terminal tile (agent-BIN.owl), as omalauncher's
  compare FILE            {exists, same}: the file against the text on stdin
  open LINK               show a share link's page on the home screen (the
                          browser hands such links here)

KIND is widget, face or app. Files go in ~/.config/omalauncher/widgets as
omalauncher names them (market-<author>-<name>.owl, market-face-…,
market-app-…, shared-<name>.owl); the records are its .market.json,
.market-faces.json and .market-apps.json ({"v": 1, "data": {id: {file,
version, commands, requires}}}). The catalog is kept in
~/.cache/omarchy-mobile/owl-store for when the phone is offline.
Prints one JSON object.
"""
import base64
import datetime
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import urllib.error
import urllib.request
import zlib

BASE = 'https://simonschubert.github.io/omarchy-widgets/'
LINK = BASE + 'w#'
# The OWL level owl.mjs runs (omalauncher's Compiler.LEVEL).
LEVEL = 10
FORMAT = 1
RECORD_VERSION = 1
KINDS = ('widget', 'face', 'app')
# Newest store entries: added today or in the two days before (UTC).
NEW_DAYS = 3
MAX_BYTES = 256 * 1024
ID = re.compile(r'^[a-z0-9][a-z0-9-]{0,38}/[a-z0-9][a-z0-9-]{0,38}$')
PASTE_ID = re.compile(r'^[A-Za-z0-9]{4,32}$')
AGENT = 'omarchy-mobile-owl-store (github.com/omarchy-mobile)'


def widgets_dir():
    config = os.environ.get('XDG_CONFIG_HOME') or str(Path.home() / '.config')
    return Path(config) / 'omalauncher' / 'widgets'


def cache_dir():
    cache = os.environ.get('XDG_CACHE_HOME') or str(Path.home() / '.cache')
    return Path(cache) / 'omarchy-mobile' / 'owl-store'


def catalog_name(kind):
    return 'index.json' if kind == 'widget' else kind + 's.json'


def record_path(kind):
    return widgets_dir() / ('.market.json' if kind == 'widget' else f'.market-{kind}s.json')


def file_for(kind, entry):
    prefix = 'market-' if kind == 'widget' else f'market-{kind}-'
    return f"{prefix}{entry['author']}-{entry['id'].split('/', 1)[1]}.owl"


def fetch(url, limit=8 << 20, timeout=20):
    request = urllib.request.Request(url, headers={'User-Agent': AGENT})
    with urllib.request.urlopen(request, timeout=timeout) as answer:
        data = answer.read(limit + 1)
    if len(data) > limit:
        raise ValueError('the answer is too big')
    return data


def write_atomically(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp = tempfile.mkstemp(dir=path.parent, prefix='.' + path.name + '.')
    try:
        with os.fdopen(fd, 'wb') as out:
            out.write(data)
        os.replace(tmp, path)
    except BaseException:
        Path(tmp).unlink(missing_ok=True)
        raise


def read_records(kind):
    try:
        root = json.loads(record_path(kind).read_text())
    except (OSError, ValueError):
        return {}
    data = root.get('data') if isinstance(root, dict) and 'v' in root and 'data' in root else root
    return {k: v for k, v in data.items() if isinstance(v, dict) and isinstance(v.get('file'), str)} \
        if isinstance(data, dict) else {}


def write_records(kind, records):
    write_atomically(record_path(kind), json.dumps({'v': RECORD_VERSION, 'data': records}).encode())


def version_key(v):
    return [int(p) if p.isdigit() else 0 for p in str(v).split('.')]


def is_new(added, today):
    try:
        day = datetime.date.fromisoformat(added)
    except (TypeError, ValueError):
        return False
    return today - datetime.timedelta(days=NEW_DAYS) < day <= today


def entries_of(kind, root):
    """The catalog's entries as omalauncher's Catalog.parse keeps them: an
    id author/name whose author matches, and a name, path and checksum."""
    if not isinstance(root, dict):
        raise ValueError("the catalog isn't an object")
    if not isinstance(root.get('format'), (int, float)):
        raise ValueError('the catalog has no format')
    if root['format'] > FORMAT:
        raise ValueError(f'the store needs a newer launcher; update it to browse {kind}s again')
    out = []
    for e in root.get(kind + 's') or []:
        if not isinstance(e, dict):
            continue
        i, author = e.get('id'), e.get('author')
        if not (isinstance(i, str) and ID.match(i) and author == i.split('/')[0]):
            continue
        if not all(isinstance(e.get(k), str) for k in ('name', 'path', 'sha256')):
            continue
        out.append(e)
    return out


def catalog(kind, refresh=False):
    cached = cache_dir() / catalog_name(kind)
    error, stale = None, False
    root = None
    try:
        data = fetch(BASE + catalog_name(kind))
        root = json.loads(data)
        write_atomically(cached, data)
    except urllib.error.HTTPError as e:
        if e.code == 404:          # a catalog the store doesn't publish yet
            root = {'format': FORMAT, kind + 's': []}
        else:
            error = f"couldn't load the store: HTTP {e.code}"
    except (OSError, ValueError) as e:
        error = f"couldn't load the store: {getattr(e, 'reason', None) or e}"
    if root is None:
        try:
            root, stale = json.loads(cached.read_text()), True
        except (OSError, ValueError):
            return {'ok': True, 'kind': kind, 'entries': [], 'error': error, 'stale': False}
    entries = entries_of(kind, root)
    records = read_records(kind)
    today = datetime.datetime.now(datetime.timezone.utc).date()
    folder = widgets_dir()
    for e in entries:
        record = records.get(e['id'])
        installed = record if record and (folder / record['file']).exists() else None
        e['installed'] = installed['version'] if installed else None
        e['file'] = installed['file'] if installed else file_for(kind, e)
        e['supported'] = int(e.get('owl') or 1) <= LEVEL
        e['update'] = bool(installed and e['supported'] and version_key(e.get('version')) > version_key(installed['version']))
        e['changed'] = bool(installed and (installed.get('commands') != e.get('commands', [])
                                           or installed.get('requires') != e.get('requires', {})))
        e['new'] = is_new(e.get('added'), today)
    return {'ok': True, 'kind': kind, 'entries': entries, 'error': error, 'stale': stale, 'base': BASE}


def install(kind, entry_id):
    result = catalog(kind)
    entry = next((e for e in result['entries'] if e['id'] == entry_id), None)
    if entry is None:
        raise ValueError(result.get('error') or 'the store has no such entry')
    if not entry['supported']:
        raise ValueError(f"it needs a newer launcher (owl {entry.get('owl')})")
    data = fetch(BASE + entry['path'], limit=MAX_BYTES)
    if hashlib.sha256(data).hexdigest() != entry['sha256']:
        raise ValueError("the download doesn't match the reviewed version; try again later")
    name = entry['file']
    write_atomically(widgets_dir() / name, data)
    records = read_records(kind)
    records[entry_id] = {'file': name, 'version': entry.get('version', ''),
                         'commands': entry.get('commands', []), 'requires': entry.get('requires', {})}
    write_records(kind, records)
    return {'ok': True, 'kind': kind, 'id': entry_id, 'file': name, 'version': entry.get('version', '')}


def remove(kind, entry_id):
    records = read_records(kind)
    record = records.pop(entry_id, None)
    if record is None:
        raise ValueError("it isn't installed")
    (widgets_dir() / Path(record['file']).name).unlink(missing_ok=True)
    write_records(kind, records)
    return {'ok': True, 'kind': kind, 'id': entry_id}


def shared(link):
    """The widget in a share link: owl1.<raw DEFLATE, base64url> after the
    #, or dpaste.<id> naming a paste on dpaste.com."""
    link = link.strip()
    at = link.find('owl1.')
    if at >= 0:
        data = link[at + len('owl1.'):].split('&')[0].strip()
        try:
            raw = base64.urlsafe_b64decode(data + '=' * (-len(data) % 4))
            decoder = zlib.decompressobj(-15)
            text = decoder.decompress(raw, MAX_BYTES + 1)
        except (ValueError, zlib.error):
            raise ValueError("the link's widget can't be read") from None
        if len(text) > MAX_BYTES:
            raise ValueError(f'the widget is over {MAX_BYTES // 1024} KB')
        return {'ok': True, 'text': text.decode('utf-8', 'replace')}
    at = link.find('dpaste.')
    paste = link[at + len('dpaste.'):].strip() if at >= 0 else ''
    if not PASTE_ID.match(paste):
        raise ValueError("that isn't a widget link")
    try:
        text = fetch(f'https://dpaste.com/{paste}.txt', limit=MAX_BYTES)
    except urllib.error.HTTPError as e:
        if e.code in (404, 410):
            raise ValueError('it expired or was deleted from dpaste.com') from None
        raise ValueError(f'dpaste.com said {e.code}') from None
    except (OSError, ValueError) as e:
        raise ValueError(f"can't reach dpaste.com ({getattr(e, 'reason', None) or e})") from None
    return {'ok': True, 'text': text.decode('utf-8', 'replace')}


def save_review(name, text):
    """A shared widget an agent reviews before it's added, in .review/ (no
    folder the home screen loads), as omalauncher's saveForReview."""
    if not re.match(r'^shared-[a-z0-9][a-z0-9-]{0,38}\.owl$', name):
        raise ValueError('a shared widget is reviewed as shared-<name>.owl')
    data = text.encode()
    if len(data) > MAX_BYTES:
        raise ValueError(f'the widget is over {MAX_BYTES // 1024} KB')
    folder = widgets_dir() / '.review'
    folder.mkdir(parents=True, exist_ok=True)
    write_atomically(folder / name, data)
    return {'ok': True, 'path': f'.review/{name}'}


def style_path():
    base = os.environ.get('XDG_CONFIG_HOME')
    return (Path(base) if base else Path.home() / '.config') / 'omalauncher/style.toml'


def swipe_up(name):
    """omalauncher's gestures.swipe-up, in its style.toml: a panel file for
    the swipe up, or none. Every other line of the file stays as it is; the
    key goes into its [gestures] table, made at the end when there is none."""
    if name == 'none':
        name = ''
    if name and not re.match(r'^[A-Za-z0-9_-][A-Za-z0-9_.-]*\.owl$', name):
        raise ValueError('a panel is picked by its file name, like drawer.owl')
    path = style_path()
    try:
        lines = path.read_text().splitlines()
    except FileNotFoundError:
        lines = []
    out, section, gestures = [], '', None
    for line in lines:
        bare = line.split('#', 1)[0].strip()
        header = re.match(r'^\[([^\]]+)\]$', bare)
        if header:
            section = header.group(1).strip()
            out.append(line)
            if section == 'gestures':
                gestures = len(out)
            continue
        key = re.match(r'^([A-Za-z0-9_.-]+)\s*=', bare)
        if key and ((section == '' and key.group(1) == 'gestures.swipe-up')
                    or (section == 'gestures' and key.group(1) == 'swipe-up')):
            continue
        out.append(line)
    if name:
        entry = f'swipe-up = "{name}"'
        if gestures is not None:
            out.insert(gestures, entry)
        else:
            out += (['', '[gestures]'] if out else ['[gestures]']) + [entry]
    path.parent.mkdir(parents=True, exist_ok=True)
    write_atomically(path, ('\n'.join(out) + '\n').encode())
    return {'ok': True, 'swipe-up': name or None}


def link(path):
    """A share link holding the whole file: its UTF-8 bytes raw DEFLATE
    compressed, in unpadded base64url, after the # (so it never reaches a
    server). Over a QR code's 2953 bytes it still works as a link."""
    data = Path(path).read_bytes()
    if len(data) > MAX_BYTES:
        raise ValueError(f'the widget is over {MAX_BYTES // 1024} KB')
    packer = zlib.compressobj(9, zlib.DEFLATED, -15)
    raw = packer.compress(data) + packer.flush()
    encoded = base64.urlsafe_b64encode(raw).decode().rstrip('=')
    return {'ok': True, 'link': 'https://simonschubert.github.io/omarchy-widgets/w#owl1.' + encoded}


def save_shared(name, text):
    if not re.match(r'^shared-[a-z0-9][a-z0-9-]{0,38}\.owl$', name):
        raise ValueError('a shared widget is saved as shared-<name>.owl')
    data = text.encode()
    if len(data) > MAX_BYTES:
        raise ValueError(f'the widget is over {MAX_BYTES // 1024} KB')
    write_atomically(widgets_dir() / name, data)
    return {'ok': True, 'file': name}


# omalauncher's coding agents (linux/Agents.kt): bin, name, and what starts
# one without a prompt when that's more than its bin.
AGENTS = [
    ('claude', 'Claude Code', None), ('opencode', 'OpenCode', None), ('codex', 'Codex', None),
    ('grok', 'Grok', None), ('copilot', 'GitHub Copilot', None), ('crush', 'Crush', None),
    ('cursor-agent', 'Cursor CLI', None), ('agy', 'Antigravity', None), ('pi', 'Pi', None),
    ('omp', 'Oh My Pi', None), ('ori', 'Ori', 'ori code'), ('muse', 'Muse Code', None), ('kimi', 'Kimi', None),
]


def agent_installed(name):
    paths = [str(Path.home() / '.local/share/mise/shims'), str(Path.home() / '.local/bin')]
    paths += os.environ.get('PATH', '').split(':')
    return any(os.access(os.path.join(p, name), os.X_OK) for p in paths if p)


def agents():
    out = []
    for name, title, command in AGENTS:
        if agent_installed(name):
            out.append({'bin': name, 'name': title, 'command': command or name,
                        'added': (widgets_dir() / f'agent-{name}.owl').exists()})
    return {'ok': True, 'agents': out}


def add_agent(name):
    """omalauncher's agentWidget: a terminal tile running the agent, the
    shell staying when it exits."""
    agent = next((a for a in AGENTS if a[0] == name), None)
    if agent is None or not agent_installed(name):
        raise ValueError(f'{name} is not installed here')
    command = agent[2] or name
    text = (f'widget "{name}" {{\n  size: 6x6\n  minSize: 3x4\n  padding: 0\n\n'
            f'  meta {{ owl: 2; description: "{agent[1]} in a terminal on the home screen" }}\n\n'
            f'  // Tap to type; tap outside or press Back to let go. When {agent[1]} exits, the shell stays.\n'
            f"  Terminal {{ command: 'cd ~ && {command}; exec bash' }}\n}}\n")
    write_atomically(widgets_dir() / f'agent-{name}.owl', text.encode())
    return {'ok': True, 'file': f'agent-{name}.owl'}


def compare(name, text):
    if not re.match(r'^shared-[a-z0-9][a-z0-9-]{0,38}\.owl$', name):
        raise ValueError('only shared-<name>.owl files are compared')
    try:
        current = (widgets_dir() / name).read_text()
    except OSError:
        return {'ok': True, 'exists': False, 'same': False}
    return {'ok': True, 'exists': True, 'same': current == text}


def open_link(link):
    """The shell's IPC: home, with the link's page over it."""
    config = os.environ.get('XDG_CONFIG_HOME') or str(Path.home() / '.config')
    shell = Path(config) / 'quickshell/omarchy-mobile/shell.qml'
    done = subprocess.run(['quickshell', 'ipc', '--any-display', '-p', str(shell), 'call', 'mobile', 'owlShared', link],
                          capture_output=True, text=True, timeout=15)
    if done.returncode != 0:
        raise ValueError((done.stderr or done.stdout).strip() or 'the shell did not answer')
    return {'ok': True}


def main(argv):
    try:
        if len(argv) in (2, 3) and argv[0] == 'catalog' and argv[1] in KINDS:
            result = catalog(argv[1], refresh=argv[2:] == ['refresh'])
        elif len(argv) == 3 and argv[0] == 'install' and argv[1] in KINDS:
            result = install(argv[1], argv[2])
        elif len(argv) == 3 and argv[0] == 'remove' and argv[1] in KINDS:
            result = remove(argv[1], argv[2])
        elif len(argv) == 2 and argv[0] == 'shared':
            result = shared(argv[1])
        elif len(argv) == 2 and argv[0] == 'save-shared':
            result = save_shared(argv[1], sys.stdin.read())
        elif len(argv) == 2 and argv[0] == 'save-review':
            result = save_review(argv[1], sys.stdin.read())
        elif len(argv) == 2 and argv[0] == 'swipe-up':
            result = swipe_up(argv[1])
        elif len(argv) == 2 and argv[0] == 'link':
            result = link(argv[1])
        elif argv == ['agents']:
            result = agents()
        elif len(argv) == 2 and argv[0] == 'add-agent':
            result = add_agent(argv[1])
        elif len(argv) == 2 and argv[0] == 'compare':
            result = compare(argv[1], sys.stdin.read())
        elif len(argv) == 2 and argv[0] == 'open':
            result = open_link(argv[1])
        else:
            print(__doc__.strip(), file=sys.stderr)
            return 2
    except Exception as error:
        result = {'ok': False, 'error': str(error) or 'the store did not answer'}
    print(json.dumps(result))
    return 0 if result.get('ok') else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
