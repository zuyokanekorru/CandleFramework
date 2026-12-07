"""Install/remove a native SO+CONF module and its Android packing attributes atomically."""
from __future__ import annotations
import argparse
import base64
from datetime import datetime
import json
import os
from pathlib import Path
import re
import zipfile
from module_format import validate_module, require
import stage_rom as sr
from stage_rom import commit, safe_local, read_optional, sha, verify_installed, update_config, SYSTEM_FILE
ROOT=Path(__file__).resolve().parents[2]

def apply(project,module=None,descriptor=None,remove=None,backup=None,report=None,fail_after=None):
    project=Path(project).resolve();verify_installed(project)
    require((module is None)!=(remove is None),'Choose --module or --remove')
    info=validate_module(module,descriptor) if module else None
    module_id=info['id'] if info else remove
    require(re.fullmatch(r'[a-z][a-z0-9_]{0,63}',module_id),'Invalid native module id')
    conf_path='/system/etc/candle/modules/'+module_id+'.conf'
    so_path='/system/lib64/candle/modules/lib'+module_id+'.so'
    metadata=project/'metadata.json';original=metadata.read_bytes();meta=json.loads(original)
    entries=meta['entries'];index={e['path']:e for e in entries};require(len(index)==len(entries),'Duplicate metadata paths')
    updates={};payloads={so_path:Path(module).read_bytes(),conf_path:Path(descriptor).read_bytes()} if module else {conf_path:None,so_path:None}
    now=int(meta['build_time']);nid=max(int(e.get('nid',0)) for e in entries)+4
    cfg={name:(project/'config'/name).read_bytes() for name in ('fs_config','file_contexts')}
    for path,content in payloads.items():
        rel='tree/system_a'+path;target=safe_local(project,rel);before_file=read_optional(target)
        require(not target.exists() or target.is_file(),'Module path is not a regular file')
        existing=index.get(path);parent=index[path.rsplit('/',1)[0]];filename=path.rsplit('/',1)[1]
        require(existing is None or existing['type']=='file','Conflicting module metadata type')
        context=sr.SYSTEM_LIB_FILE if path==so_path else sr.SYSTEM_FILE
        if module:
            if existing is None:
                existing={'path':path,'nid':nid};nid+=1;entries.append(existing);meta['inode_count']+=1;parent['size']+=12+len(filename)
            existing.update(type='file',mode='0644',uid=0,gid=0,size=len(content),nlink=1,mtime=now,mtime_nsec=0,datalayout=3,
                supported_caps=None,selinux=context,xattrs={'security.selinux':base64.b64encode(context.encode()).decode()})
        else:
            require(before_file is not None or existing is not None,'Module file not installed: '+path)
            if existing is not None:
                entries.remove(existing);meta['inode_count']-=1;parent['size']-=12+len(filename)
                require(parent['size']>=27,'Invalid directory size')
        updates[rel]=content
        for name,key,value in [('fs_config','system'+path,'0 0 0644'),('file_contexts',re.escape('/system'+path),context)]:
            if module: cfg[name]=update_config(cfg[name],[(key,value)])
            else:
                eol='\r\n' if b'\r\n' in cfg[name] else '\n'
                cfg[name]=(eol.join(line for line in cfg[name].decode().splitlines() if not line.split() or line.split()[0]!=key)+eol).encode()
    updates.update({'config/'+k:v for k,v in cfg.items()})
    eol='\r\n' if b'\r\n' in original else '\n'
    updates['metadata.json']=(json.dumps(meta,ensure_ascii=False,indent=2)+'\n').replace('\n',eol).encode()
    before={name:read_optional(safe_local(project,name)) for name in updates};changed=any(before[k]!=v for k,v in updates.items())
    if backup is None:
        backup=ROOT/'framework/delivery/module-backups'/(datetime.now().strftime('%Y%m%d-%H%M%S-%f')+'-'+module_id+'.zip')
    backup=Path(backup)
    if changed:
        backup.parent.mkdir(parents=True,exist_ok=True);require(not backup.exists(),'Backup already exists')
        record={'format':1,'files':{k:{'before':sha(before[k]),'after':sha(v)} for k,v in updates.items()},'created_dirs':[]}
        temp=backup.with_suffix('.tmp')
        with zipfile.ZipFile(temp,'w',zipfile.ZIP_DEFLATED) as archive:
            archive.writestr('record.json',json.dumps(record,indent=2))
            for name,data in before.items():
                if data is not None: archive.writestr('before/'+name,data)
        os.replace(temp,backup)
    def verify():
        verify_installed(project)
        current={e['path']:e for e in json.loads(metadata.read_bytes())['entries']}
        for path,data in payloads.items():
            target=project/('tree/system_a'+path)
            if module:
                require(target.read_bytes()==data,'Module bytes mismatch')
                context=sr.SYSTEM_LIB_FILE if path==so_path else sr.SYSTEM_FILE
                e=current[path];require((e['mode'],e['uid'],e['gid'],e['selinux'])==('0644',0,0,context),'Module attributes mismatch')
            else: require(not target.exists() and path not in current,'Module removal incomplete')
        if module: validate_module(project/('tree/system_a'+so_path),project/('tree/system_a'+conf_path))
    commit(project,updates,[],verify,fail_after=fail_after)
    result={'operation':('installed' if module else 'removed') if changed else 'unchanged','id':module_id,
            'paths':[conf_path,so_path],'module':info,'backup':str(backup) if changed else None,'image_repacked':False}
    if report:
        report=Path(report);report.parent.mkdir(parents=True,exist_ok=True);report.write_text(json.dumps(result,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
    return result

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--rom-project',type=Path,default=ROOT/'ROM/project-system_a')
    choice=p.add_mutually_exclusive_group(required=True);choice.add_argument('--module',type=Path);choice.add_argument('--remove')
    p.add_argument('--descriptor',type=Path);p.add_argument('--backup',type=Path);p.add_argument('--report',type=Path,default=ROOT/'framework/delivery/module-changes.json')
    a=p.parse_args()
    if a.module and not a.descriptor: p.error('--module SO requires --descriptor CONF')
    print(json.dumps(apply(a.rom_project,a.module,a.descriptor,a.remove,a.backup,a.report),ensure_ascii=False,indent=2))
