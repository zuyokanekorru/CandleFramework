"""Native module ABI 1: bounded ASCII descriptor plus an exported AArch64 shared object."""
import hashlib
from pathlib import Path
import re
import struct
from runtime_binding import Elf
from validate_artifacts import validate_elf
MAX_MODULE=64*1024*1024
ID=r'[a-z][a-z0-9_]{0,63}'
def require(ok,message):
    if not ok: raise ValueError(message)
def parse_descriptor(data):
    require(0<len(data)<=16384,'Descriptor must be 1..16384 bytes')
    text=data.decode('ascii');require('\x00' not in text,'NUL in descriptor')
    values={}
    for line in text.splitlines():
        line=line.strip()
        if not line or line.startswith('#'): continue
        require('=' in line,'Invalid descriptor line');key,value=map(str.strip,line.split('=',1))
        require(key in ('api','id','packages','processes') and key not in values,'Unknown or duplicate descriptor field')
        values[key]=value
    require(values.get('api')=='1' and re.fullmatch(ID,values.get('id','')),'Invalid native module API/id')
    def scope(key,default=''):
        items=[item.strip() for item in values.get(key,default).split(',')]
        require(all(items),'Empty scope item');return items
    packages=scope('packages');processes=scope('processes','*')
    require(all(p in ('*','system_server') or re.fullmatch(r'[A-Za-z0-9_]+(?:\.[A-Za-z0-9_]+)+',p) for p in packages),'Invalid package scope')
    require(all(p=='*' or re.fullmatch(r'[A-Za-z0-9_.:]+',p) for p in processes),'Invalid process scope')
    return {'id':values['id'],'api':1,'packages':packages,'processes':processes}
def validate_module(library,descriptor):
    library,descriptor=Path(library),Path(descriptor)
    require(library.is_file() and not library.is_symlink() and 64<=library.stat().st_size<=MAX_MODULE,'Module must be a regular SO <=64 MiB')
    require(descriptor.is_file() and not descriptor.is_symlink(),'Missing native descriptor')
    info=parse_descriptor(descriptor.read_bytes())
    require(library.name=='lib'+info['id']+'.so','SO filename must be lib<id>.so')
    validate_elf(library);elf=Elf(library.read_bytes());exports=set();needed=set()
    for section in elf.sections:
        if section[1]==11:
            for name,typ,other,shndx,_,_ in elf.symbols(section):
                if typ>>4 in (1,2) and typ&15==2 and other&3==0 and shndx: exports.add(name)
        if section[1]==6:
            require(section[6]<len(elf.sections),'Bad dynamic string table');strings=elf.section_bytes(elf.sections[section[6]])
            data=elf.section_bytes(section);require(len(data)%16==0,'Bad dynamic table')
            for offset in range(0,len(data),16):
                tag,value=struct.unpack_from('<QQ',data,offset)
                if tag==1: needed.add(elf.string(strings,value))
                require(tag not in (15,22,29),'RPATH/RUNPATH/TEXTREL is not supported')
    require('candle_module_init_v1' in exports,'Missing exported candle_module_init_v1')
    require(not needed-{'libc.so','libdl.so','liblog.so','libm.so','libz.so'},'Unsupported native dependency: '+str(needed))
    info.update(sha256=hashlib.sha256(library.read_bytes()).hexdigest(),exports=sorted(exports),needed=sorted(needed))
    return info
