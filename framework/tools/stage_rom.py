#!/usr/bin/env python3
"""Transactional arm64 installation/upgrade into an extracted system_a packing project."""
from __future__ import annotations
import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import re
import tempfile
import zipfile
from runtime_binding import preload_support
from validate_artifacts import validate_bundle, check

SYSTEM_FILE = 'u:object_r:system_file:s0'
SYSTEM_LIB_FILE = 'u:object_r:system_lib_file:s0'
ZYGOTE_EXEC = 'u:object_r:zygote_exec:s0'
JAR = '/system/framework/candle-framework.jar'
LIB = '/system/lib64/libcandlebootstrap.so'
DEXKIT = '/system/lib64/libdexkit.so'
LAUNCHER = '/system/bin/candle-zygote64'
DIRS = ['/system/etc/candle', '/system/etc/candle/modules', '/system/lib64/candle', '/system/lib64/candle/modules']
# mode, uid, gid, context. Mirrors the original app_process64 executable attributes.
ATTRS = {**{d: ('0755', 0, 0, SYSTEM_LIB_FILE if d.startswith('/system/lib64/') else SYSTEM_FILE) for d in DIRS},
         JAR: ('0644', 0, 0, SYSTEM_FILE), LIB: ('0644', 0, 0, SYSTEM_LIB_FILE),
         DEXKIT: ('0644', 0, 0, SYSTEM_LIB_FILE), LAUNCHER: ('0755', 0, 2000, ZYGOTE_EXEC)}
FILES = {JAR: 'candle-framework.jar', LIB: 'libcandlebootstrap.so', DEXKIT: 'libdexkit.so', LAUNCHER: 'candle-zygote64'}
RC = '/system/etc/init/hw/init.zygote64.rc'
LIB32 = '/system/lib/libcandlebootstrap.so'

def sha(data): return hashlib.sha256(data).hexdigest() if data is not None else None

def config_lines():
    return {'fs_config': [('system'+p, f'{uid} {gid} {mode}') for p, (mode, uid, gid, _) in ATTRS.items()],
            'file_contexts': [(re.escape('/system'+p), ctx) for p, (_, _, _, ctx) in ATTRS.items()]}

def update_config(original, values):
    eol = '\r\n' if b'\r\n' in original else '\n'
    keys = {k for k, _ in values}
    lines = [line for line in original.decode().splitlines() if not line.split() or line.split()[0] not in keys]
    lines.extend(k+' '+v for k, v in values)
    return (eol.join(lines)+eol).encode()

def patch_services(original):
    text = original.decode('utf-8'); changed = False
    lines = text.splitlines(keepends=True)
    for i, line in enumerate(lines):
        tokens = line.split()
        if len(tokens) < 3 or tokens[0] != 'service' or '--zygote' not in tokens: continue
        if tokens[2] not in ('/system/bin/app_process64', LAUNCHER): continue
        if tokens[2] != LAUNCHER:
            lines[i] = line.replace(tokens[2], LAUNCHER, 1); changed = True
    return ''.join(lines).encode(), changed

def upsert_metadata(meta, files, texts, directories):
    entries = meta['entries']; index = {e['path']: e for e in entries}
    check(len(index) == len(entries), 'Duplicate metadata paths')
    next_nid = max(int(e.get('nid', 0)) for e in entries) + 4
    now = int(meta['build_time']); added = 0
    for target in [*directories, *files]:
        directory = target in directories
        entry = index.get(target)
        if entry is None:
            entry = {'path': target, 'nid': next_nid}; next_nid += 1; added += 1
            entries.append(entry); index[target] = entry
            parent = index.get(target.rsplit('/', 1)[0])
            check(parent is not None and parent['type'] == 'dir', 'Missing parent metadata: '+target)
            parent['size'] += 12 + len(target.rsplit('/', 1)[-1].encode())
            if directory: parent['nlink'] += 1
        else:
            check(entry.get('type') == ('dir' if directory else 'file'), 'Conflicting metadata type: '+target)
        mode, uid, gid, context = ATTRS[target]
        entry.update(type='dir' if directory else 'file', mode=mode, uid=uid, gid=gid,
                     nlink=entry.get('nlink', 2) if directory else 1,
                     size=entry.get('size', 27) if directory else len(files[target]),
                     mtime=now, mtime_nsec=0, datalayout=2 if directory else 3,
                     supported_caps=None, selinux=context,
                     xattrs={'security.selinux': base64.b64encode(context.encode()).decode()})
    for target, content in texts.items():
        check(target in index, 'Missing init metadata: '+target)
        index[target]['size'] = len(content)
    meta['inode_count'] = int(meta['inode_count'])+added
    return meta

def safe_local(project, rel):
    check(not Path(rel).is_absolute() and '..' not in Path(rel).parts, 'Unsafe transaction path')
    target = project / rel
    for p in [target, *target.parents]:
        if p == project.parent: break
        check(not p.is_symlink(), 'Symbolic link in packing path: '+str(p))
    return target

def read_optional(path):
    return path.read_bytes() if path.exists() else None

def commit(project, updates, directories, verify, fail_after=None, remove_dirs=()):
    """Prepare bytes on the same filesystem; retain old bytes until final verification succeeds."""
    before = {rel: read_optional(safe_local(project, rel)) for rel in updates}
    created, committed, removed = [], [], []
    with tempfile.TemporaryDirectory(prefix='.candle-stage-', dir=project) as temp:
        temporary = Path(temp)
        prepared = {}
        for i, (rel, data) in enumerate(updates.items()):
            if data is not None:
                prepared[rel] = temporary / str(i); prepared[rel].write_bytes(data)
        try:
            for rel in directories:
                directory = safe_local(project, rel)
                if not directory.exists(): directory.mkdir(); created.append(directory)
                check(directory.is_dir(), 'Conflicting directory: '+str(directory))
            for rel, data in updates.items():
                target = safe_local(project, rel)
                check(read_optional(target) == before[rel], 'Input changed during staging: '+rel)
                if data == before[rel]: continue
                if data is None: target.unlink()
                else: os.replace(prepared[rel], target)
                committed.append(rel)
                if fail_after is not None and len(committed) >= fail_after: raise OSError('injected stage failure')
            for rel in reversed(remove_dirs):
                directory = safe_local(project, rel); directory.rmdir(); removed.append(directory)
            verify()
        except BaseException:
            for directory in reversed(removed): directory.mkdir()
            for i, rel in enumerate(reversed(committed)):
                target = safe_local(project, rel)
                if before[rel] is None: target.unlink(missing_ok=True)
                else:
                    backup = temporary / ('restore-'+str(i)); backup.write_bytes(before[rel]); os.replace(backup, target)
            for directory in reversed(created): directory.rmdir()
            raise
    return before

def verify_installed(project, artifacts=None):
    tree = project/'tree/system_a'
    meta = json.loads((project/'metadata.json').read_bytes())
    index = {e['path']: e for e in meta['entries']}
    check(len(index) == len(meta['entries']), 'Duplicate installed metadata')
    check(not (tree/LIB32.lstrip('/')).exists(), 'Unexpected ARM32 Candle library')
    for p, (mode, uid, gid, context) in ATTRS.items():
        local = tree/p.lstrip('/'); entry = index[p]
        check((entry['mode'], entry['uid'], entry['gid'], entry['selinux']) == (mode, uid, gid, context), 'Bad attributes: '+p)
        check(base64.b64decode(entry['xattrs']['security.selinux']).decode() == context, 'Bad xattr: '+p)
        if p in DIRS: check(local.is_dir() and entry['type'] == 'dir', 'Missing directory: '+p)
        else:
            check(local.is_file() and entry['size'] == local.stat().st_size, 'Bad installed size: '+p)
            if artifacts: check(local.read_bytes() == (artifacts/FILES[p]).read_bytes(), 'Artifact mismatch: '+p)
    validate_bundle(tree/'system/framework/candle-framework.jar', tree/'system/lib64/libcandlebootstrap.so',
                    tree/'system/lib64/libdexkit.so', tree/'system/bin/candle-zygote64')
    active = False
    for rc in sorted((tree/'system/etc/init/hw').glob('init.zygote*.rc')):
        text = rc.read_text()
        for line in text.splitlines():
            parts = line.split()
            if len(parts) >= 3 and parts[0] == 'service' and '--zygote' in parts and parts[2] == LAUNCHER: active = True
        if LAUNCHER in text:
            p = '/'+rc.relative_to(tree).as_posix()
            check(index[p]['size'] == rc.stat().st_size, 'Bad init metadata size')
        check('libcandlebootstrap' not in text, 'Stale direct LD_PRELOAD init entry')
    check(active, 'No arm64 zygote launcher service')
    for name, values in config_lines().items():
        lines = (project/'config'/name).read_text().splitlines()
        for k, v in values: check(lines.count(k+' '+v) == 1, 'Bad packing sidecar: '+k)

def stage(project, artifacts, backup=None, fail_after=None):
    project = project.resolve(); artifacts = artifacts.resolve()
    validate_bundle(*(artifacts/n for n in FILES.values()))
    tree = project/'tree/system_a'
    ok, reason = preload_support(tree/'system/lib64/libandroid_runtime.so'); check(ok, reason)
    props = (tree/'system/build.prop').read_text(errors='replace')
    check(re.search(r'^ro\.build\.version\.sdk=37\s*$', props, re.M), 'ROM must be Android API 37')
    check(not (tree/LIB32.lstrip('/')).exists(), 'Remove the previous ARM32 Candle installation explicitly first')
    old_meta = (project/'metadata.json').read_bytes(); meta = json.loads(old_meta)
    # The launcher and the original executable must use the same entrypoint label and owner.
    app = next(e for e in meta['entries'] if e['path'] == '/system/bin/app_process64')
    check((app['mode'], app['uid'], app['gid'], app['selinux']) == ('0755', 0, 2000, ZYGOTE_EXEC), 'Unsupported app_process64 attributes')
    texts = {}; has_service = False
    for rc in sorted((tree/'system/etc/init/hw').glob('init.zygote*.rc')):
        original = rc.read_bytes()
        check(b'libcandlebootstrap' not in original, 'Stale Candle LD_PRELOAD in init')
        after, changed = patch_services(original)
        if LAUNCHER.encode() in after:
            has_service = True; texts['/'+rc.relative_to(tree).as_posix()] = after
    check(has_service, 'No recognized arm64 zygote service')
    files = {p: (artifacts/name).read_bytes() for p, name in FILES.items()}
    upsert_metadata(meta, files, texts, DIRS)
    eol = '\r\n' if b'\r\n' in old_meta else '\n'
    meta_bytes = (json.dumps(meta, ensure_ascii=False, indent=2)+'\n').replace('\n',eol).encode()
    updates = {'tree/system_a'+p: content for p, content in files.items()}
    updates.update({'config/'+name: update_config((project/'config'/name).read_bytes(), values) for name, values in config_lines().items()})
    updates['metadata.json'] = meta_bytes
    updates.update({'tree/system_a'+p: content for p, content in texts.items()})  # activate last
    dirs = ['tree/system_a'+p for p in DIRS]
    before = {rel: read_optional(safe_local(project,rel)) for rel in updates}
    absent_dirs = [rel for rel in dirs if not safe_local(project,rel).exists()]
    # Durable rollback is prepared before the first ROM mutation, with expected-after hashes.
    if backup and any(before[k] != v for k, v in updates.items()):
        backup = backup.resolve(); backup.parent.mkdir(parents=True, exist_ok=True)
        record = {'format': 1, 'files': {k: {'before': sha(before[k]), 'after': sha(v)} for k, v in updates.items()}, 'created_dirs': absent_dirs}
        temp = backup.with_suffix('.tmp')
        with zipfile.ZipFile(temp, 'w', zipfile.ZIP_DEFLATED) as archive:
            archive.writestr('record.json', json.dumps(record, indent=2))
            for rel, data in before.items():
                if data is not None: archive.writestr('before/'+rel, data)
        os.replace(temp, backup)
    commit(project, updates, dirs, lambda: verify_installed(project, artifacts), fail_after)
    changes = [{'path': rel, 'operation': 'added' if before[rel] is None else 'modified',
                'before_sha256': sha(before[rel]), 'after_sha256': sha(data)}
               for rel, data in updates.items() if data != before[rel]]
    report = {'partition': 'system_a', 'bootstrap': reason, 'files': changes,
              'attributes': {p: {'mode': m, 'uid': u, 'gid': g, 'selinux': c} for p, (m,u,g,c) in ATTRS.items()},
              'deleted_rom_files': [], 'added_directories': [p[len('tree/system_a'):] for p in absent_dirs], 'device_tested': False}
    print(json.dumps(report, ensure_ascii=False, indent=2))
    return report

def rollback(project, backup):
    project = project.resolve()
    with zipfile.ZipFile(backup) as archive:
        record = json.loads(archive.read('record.json')); updates = {}
        for rel, item in record['files'].items():
            check(sha(read_optional(safe_local(project,rel))) == item['after'], 'Refusing rollback over changed input: '+rel)
            data = None if item['before'] is None else archive.read('before/'+rel)
            check(sha(data) == item['before'], 'Corrupt rollback archive: '+rel); updates[rel] = data
        allowed = {rel for rel, data in updates.items() if data is None} | set(record['created_dirs'])
        for rel in record['created_dirs']:
            directory = safe_local(project, rel)
            check(directory.is_dir(), 'Rollback directory changed: '+rel)
            for item in directory.rglob('*'):
                item_rel = item.relative_to(project).as_posix()
                safe_local(project, item_rel)
                check(item_rel in allowed, 'Refusing rollback over an added file: '+item_rel)
        commit(project, updates, [], lambda: None, remove_dirs=record['created_dirs'])

if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--rom-project', required=True, type=Path); p.add_argument('--artifacts', type=Path)
    p.add_argument('--report', type=Path); p.add_argument('--backup', type=Path); p.add_argument('--rollback', type=Path); p.add_argument('--verify', action='store_true')
    a = p.parse_args()
    if a.rollback: rollback(a.rom_project, a.rollback)
    elif a.verify: verify_installed(a.rom_project, a.artifacts); print('Installed ROM, permissions and packing metadata verified.')
    else:
        p.error('--artifacts required') if not a.artifacts else None
        report = stage(a.rom_project, a.artifacts, a.backup)
        if a.report and (report['files'] or not a.report.exists()):
            a.report.parent.mkdir(parents=True, exist_ok=True)
            a.report.write_text(json.dumps(report, ensure_ascii=False, indent=2)+'\n', encoding='utf-8')
