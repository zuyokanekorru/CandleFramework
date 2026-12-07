"""Reproducible D8/ELF delivery from the release AAR and its exact runtime dependencies."""
import argparse
import hashlib
import json
import os
import re
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import zipfile
from validate_artifacts import check, validate_bundle, validate_linkage

def package(aar, out, java, d8, platform, readelf, launcher, runtime_jars):
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='package-', dir=out.parent) as temp:
        tmp = Path(temp); classes = tmp/'classes.jar'
        with zipfile.ZipFile(aar) as a:
            jni = sorted(p for p in a.namelist() if p.startswith('jni/') and p.endswith('.so'))
            check(jni == ['jni/arm64-v8a/libcandlebootstrap.so', 'jni/arm64-v8a/libdexkit.so'], 'Unexpected AAR native files: '+str(jni))
            check(a.namelist().count('classes.jar') == 1, 'Invalid AAR classes.jar')
            for name in [*jni, 'classes.jar']:
                (tmp/Path(name).name).write_bytes(a.read(name))
        shutil.copyfile(launcher, tmp/'candle-zygote64')
        strip = readelf.with_name('llvm-strip.exe' if os.name == 'nt' else 'llvm-strip')
        subprocess.run([str(strip), '--strip-unneeded', str(tmp/'candle-zygote64')], check=True)
        dex = tmp/'dex'; dex.mkdir()
        dependencies = sorted(runtime_jars.glob('*.jar'))
        check(any('flatbuffers' in p.name for p in dependencies), 'Missing FlatBuffers runtime')
        check(any('kotlin-stdlib' in p.name for p in dependencies), 'Missing Kotlin runtime')
        subprocess.run([str(java), '-cp', str(d8), 'com.android.tools.r8.D8', '--min-api', '28',
                        '--lib', str(platform), '--output', str(dex), str(classes), *map(str,dependencies)], check=True)
        check(sorted(p.name for p in dex.iterdir()) == ['classes.dex'], 'Expected one standalone classes.dex')
        jar = tmp/'candle-framework.jar'
        with zipfile.ZipFile(jar, 'w') as archive:
            entry = zipfile.ZipInfo('classes.dex', date_time=(2009, 1, 1, 0, 0, 0))
            entry.extra = struct.pack('<HHHx', 0xd935, 3, 4)  # align stored DEX to 4 bytes
            entry.external_attr = 0o100644 << 16
            archive.writestr(entry, (dex/'classes.dex').read_bytes())
        javap = java.with_name('javap.exe' if os.name == 'nt' else 'javap')
        expected_jni = set()
        for owner in ('org.luckypray.dexkit.DexKitBridge', 'org.luckypray.dexkit.util.NativeReflect'):
            text = subprocess.check_output([str(javap), '-p', '-s', '-classpath', str(classes), owner], text=True, encoding='utf-8')
            methods = re.findall(r'\bnative\b[^\n]*?\s(\w+)\(', text)
            expected_jni.update('Java_'+owner.replace('.', '_')+'_'+method for method in methods)
        actual_jni = set(validate_linkage(tmp/'libdexkit.so', readelf, 'libdexkit.so')['exports'])
        check(len(expected_jni) == 35 and expected_jni <= actual_jni, 'Compiled DexKit API does not match native JNI exports')
        names = ['candle-framework.jar', 'libcandlebootstrap.so', 'libdexkit.so', 'candle-zygote64']
        validate_bundle(*(tmp/name for name in names))
        linkage = {name: validate_linkage(tmp/name,readelf,name if name.endswith('.so') else None) for name in names[1:]}
        record = {'abi': 'arm64-v8a', 'api': 37, 'device_tested': False,
                  'files': {name: {'bytes': (tmp/name).stat().st_size, 'sha256': hashlib.sha256((tmp/name).read_bytes()).hexdigest()} for name in names},
                  'linkage': linkage}
        for name in names: os.replace(tmp/name, out/name)
        os.replace(classes, out.parent/'candle-api.jar')
        (out/'manifest.json').write_text(json.dumps(record, indent=2)+'\n', encoding='utf-8')
    print('Validated arm64-v8a delivery:', out)

if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    for option in ('aar','out','java','d8','platform','readelf','launcher','runtime-jars'): p.add_argument('--'+option, type=Path, required=True)
    package(**vars(p.parse_args()))
