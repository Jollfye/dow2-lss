#!/usr/bin/env python3
"""Reconstruct the pinned 83-tag native scroll closure from owned inputs.

Requires the separately derived 5539 base solely for the character-ID collision
check. Generated game-derived files are local outputs, never source candidates.
See README.md for exact provenance, prerequisites and scope.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import xml.etree.ElementTree as ET

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
RECIPE = HERE.parent
OUTPUTS = RECIPE / 'outputs'
DONOR_SHA = '64DF9D4458FE03ED8C7305CF404CEC733384DA6FA42F91D49D617F836B01129E'
BASE_SHA = '5539F4987EF5203BD4296E62FF10F8B1A54D2518CCF4966B305C132C833F9EBC'
REMAP_SHA = '5A405620862E400AE8AA22D4A8DB4D7491C84F5AA1CAF568DB8E5FF1666CCE0C'
MANIFEST_SHA = '859858BFE7E39B8D71A3A96391250A81F66CB236401CA2D96653358DC77CA9EE'
PAYLOAD_SHA = 'C6B13D9B47D6A1C053275DFA3B933AFD27178802E6B4C99398B5A55B3FCBBA8D'
METADATA_SHA = '6D2FFED660DF6C0866EED1E538C7F068992EDBBE40932E4FD1C3B6A3969A2927'
TOOLPINS_SHA = 'C82A4A2513B7975CC15A0042A30EB97EB1E8724DE0E0D7347EF916109F5D4886'
PARSER_SHA = 'E6A6803A0A224E83D1C9C29300FC25EAC18B21D4DADB7A7458653F39E11E5A36'
PREFS_SHA = '4232AEC57A29AF8CF100ABEB0F397F1AE92758773F267E457C6468D2C6C44FE4'
PROBE_SHA = '5602F5559F5A11CA2FAF8E3E151A2FB67AFB1DAD78B12EA7169E7DA92DB8DD3C'
DEF_CODES = {2,6,7,10,11,14,20,21,22,32,33,34,35,36,37,39,46,48,60,73,75,82,83,87,
             1001,1003,1004,1005,1007,1009,1011,1012,1013,1016,1017,1019,1022,
             1024,1025,1026,1027,1028,1029,1033,1034,1038,1039,1040,1043,1048,
             1049,1050,1053,1054}

class Refusal(Exception):
    pass

def need(condition, code):
    if not condition:
        raise Refusal(code)

def digest(data):
    return hashlib.sha256(data).hexdigest().upper()

def read_pinned(path, size, expected, label):
    try:
        data = path.read_bytes()
    except OSError as exc:
        raise Refusal(label + '_UNREADABLE: ' + str(exc)) from exc
    need(len(data) == size and digest(data) == expected, label + '_IDENTITY_MISMATCH')
    return data

def load_pinned_json(path, expected, label):
    data = path.read_bytes()
    need(digest(data) == expected, label + '_IDENTITY_MISMATCH')
    return json.loads(data)

def validate_selection(metadata, mapping, indexes, codes):
    need(len(mapping) == 82 and {str(k):v for k,v in mapping.items()} == metadata['definitionIdMap'],
         'DEFINITION_MAP_MISMATCH')
    need(sorted(mapping.values()) == list(range(1000,1082)) and mapping[273] == 1081 and mapping[116] == 1036,
         'DEFINITION_ID_RANGE_MISMATCH')
    need(len(indexes) == 83 and indexes == metadata['sourceTagIndexes'], 'SELECTION_INDEX_MISMATCH')
    need(codes == metadata['sourceTagCodes'], 'SELECTION_CODE_MISMATCH')
    need(codes.count(74) == 1 and not ({12,56,59} & set(codes)), 'FOREIGN_TOP_LEVEL_TAG_REFUSED')

def validate_collision(occupied, mapping):
    need(not (set(occupied) & set(mapping.values())), 'BASE_CHARACTER_ID_COLLISION')


def validate_absent_classpath(ffdec_dir, paths):
    for relative in paths:
        need(not os.path.lexists(ffdec_dir / relative), 'FFDEC_UNEXPECTED_CLASSPATH_ENTRY:' + relative)

def select_and_remap(xml_path, base, donor_tags, metadata, g):
    """Narrow port of make_remapped_xml.py; same traversal, source order and remap."""
    root = ET.parse(xml_path).getroot()
    top = root.find('tags')
    need(top is not None and len(donor_tags) == 468 and donor_tags[-1].code == 0 and len(top) == 467, 'DONOR_TAG_CENSUS_MISMATCH')
    definitions = {}
    for index, tag in enumerate(top):
        attributes = tag.attrib
        typ = attributes['type']
        ident = None
        for key in ('spriteId','shapeId','buttonId'):
            if key in attributes and typ.startswith('Define'):
                ident = int(attributes[key])
        if typ == 'DefineEditTextTag':
            ident = int(attributes['characterID'])
        if typ == 'UnknownTag' and attributes.get('tagId') == '1001':
            ident = int.from_bytes(bytes.fromhex(attributes['unknownData'])[:2], 'little')
        if typ == 'ImportAssets2Tag':
            for item in tag.find('tags'):
                definitions[int(item.text)] = index
        if ident is not None:
            need(ident not in definitions, 'DUPLICATE_DEFINITION_ID')
            definitions[ident] = index
    seen, queue = set(), [273,116]
    while queue:
        ident = queue.pop()
        if ident in seen:
            continue
        need(ident in definitions, 'UNDEFINED_DONOR_ID')
        seen.add(ident)
        for element in top[definitions[ident]].iter():
            for key, value in element.attrib.items():
                if key not in ('characterId','characterID','bitmapId','fontId'):
                    continue
                try:
                    reference = int(value)
                except ValueError:
                    continue
                if reference not in (0,65535,ident):
                    queue.append(reference)
    mapping = {ident:1000+n for n,ident in enumerate(sorted(seen))}
    selected = {definitions[ident] for ident in seen}
    occupied = {struct.unpack_from('<H',base,t.body)[0] for t in g.Movie(base).tags
                if t.code in DEF_CODES and t.len >= 2}
    validate_collision(occupied, mapping)
    for ident in sorted(seen):
        tag = top[definitions[ident]]
        typ = tag.get('type')
        if typ == 'UnknownTag':
            payload = bytes.fromhex(tag.get('unknownData'))
            need(int.from_bytes(payload[:2], 'little') == ident, 'UNKNOWN_TAG_ID_MISMATCH')
            tag.set('unknownData', (mapping[ident].to_bytes(2,'little') + payload[2:]).hex())
            continue
        if typ == 'ImportAssets2Tag':
            for item in tag.find('tags'):
                old = int(item.text)
                if old in mapping:
                    item.text = str(mapping[old])
            continue
        for element in tag.iter():
            for key, value in list(element.attrib.items()):
                if key not in ('spriteId','shapeId','buttonId','characterID','characterId','bitmapId','fontId'):
                    continue
                try:
                    old = int(value)
                except ValueError:
                    continue
                if old in mapping:
                    element.set(key,str(mapping[old]))
    csm_count = 0
    for index, tag in enumerate(top):
        if tag.get('type') == 'CSMSettingsTag' and int(tag.get('textID')) in mapping:
            tag.set('textID',str(mapping[int(tag.get('textID'))]))
            selected.add(index)
            csm_count += 1
    need(csm_count == 1, 'CSM_TAG_COUNT_MISMATCH')
    indexes = sorted(selected)
    codes = [donor_tags[index].code for index in indexes]
    validate_selection(metadata,mapping,indexes,codes)
    return root,mapping,indexes,codes

def write_new(path, data):
    with path.open('xb') as stream:
        stream.write(data)

def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--donor',required=True,type=Path)
    parser.add_argument('--base',required=True,type=Path)
    parser.add_argument('--ffdec-dir',required=True,type=Path)
    parser.add_argument('--jdk-dir',required=True,type=Path)
    parser.add_argument('--output-name',required=True)
    args = parser.parse_args(argv)
    output = None
    created = False
    receipt = {'schema':'native-scroll-closure-v1','status':'REFUSED',
               'game_launched':False,'old_private_xml_swf_or_bin_read':False,
               'base_prerequisite':'separately derived 5539; not a complete pristine build'}
    try:
        need(os.name == 'nt','WINDOWS_REQUIRED')
        need(re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9_-]{0,63}',args.output_name) is not None,
             'OUTPUT_NAME_INVALID')
        args.donor = args.donor.resolve()
        args.base = args.base.resolve()
        args.ffdec_dir = args.ffdec_dir.resolve()
        args.jdk_dir = args.jdk_dir.resolve()
        output = OUTPUTS / args.output_name
        need(output.parent.resolve() == OUTPUTS.resolve() and not output.exists(), 'OUTPUT_ALREADY_EXISTS')
        donor = read_pinned(args.donor,80864,DONOR_SHA,'DONOR')
        base = read_pinned(args.base,123350,BASE_SHA,'BASE')
        need(donor[:4] == b'GFX\x08' and base[:4] == b'GFX\x08','INPUT_SIGNATURE_MISMATCH')
        metadata = load_pinned_json(RECIPE/'metadata/closure-metadata.json',METADATA_SHA,'CLOSURE_METADATA')
        toolpins = load_pinned_json(RECIPE/'metadata/toolpins.json',TOOLPINS_SHA,'TOOL_PINS')
        need(digest((HERE/'gfxrw_slice.py').read_bytes()) == PARSER_SHA,'PARSER_IDENTITY_MISMATCH')
        need(digest((HERE/'WorkspacePreferencesFactory.java').read_bytes()) == PREFS_SHA,'PREFS_SOURCE_IDENTITY_MISMATCH')
        need(digest((HERE/'PreferencesProbe.java').read_bytes()) == PROBE_SHA,'PREFS_PROBE_IDENTITY_MISMATCH')
        validate_absent_classpath(args.ffdec_dir, toolpins['ffdec_expected_absent'])
        for relative,expected in toolpins['ffdec_jars'].items():
            need(digest((args.ffdec_dir/relative).read_bytes()) == expected,'FFDEC_IDENTITY_MISMATCH:'+relative)
        for relative,expected in toolpins['jdk_core'].items():
            need(digest((args.jdk_dir/relative).read_bytes()) == expected,'JDK_IDENTITY_MISMATCH:'+relative)
        sys.path.insert(0,str(HERE))
        import gfxrw_slice as g
        donor_movie = g.Movie(donor)
        need(len(donor_movie.tags) == 468,'DONOR_TAG_CENSUS_MISMATCH')
        output.mkdir(exist_ok=False)
        created = True
        for sub in ('tmp','home','appdata','localappdata','classes','cwd'):
            (output/sub).mkdir()
        env = os.environ.copy()
        for key in ('JAVA_TOOL_OPTIONS','JDK_JAVA_OPTIONS','_JAVA_OPTIONS','CLASSPATH'):
            env.pop(key,None)
        env.update({'TEMP':str(output/'tmp'),'TMP':str(output/'tmp'),'USERPROFILE':str(output/'home'),
                    'APPDATA':str(output/'appdata'),'LOCALAPPDATA':str(output/'localappdata'),
                    'JNA_TMPDIR':str(output/'tmp'),'PYTHONDONTWRITEBYTECODE':'1'})
        commands = []
        def run(name, arguments):
            argv = [str(a) for a in arguments]
            commands.append({'name':name,'argv':argv,'cwd':str(output/'cwd')})
            with (output/'commands.jsonl').open('ab') as log:
                log.write((json.dumps(commands[-1])+'\n').encode('utf-8'))
            try:
                process = subprocess.run(argv,cwd=output/'cwd',env=env,stdout=subprocess.PIPE,
                                         stderr=subprocess.PIPE,timeout=45,creationflags=0x08000000)
            except subprocess.TimeoutExpired as exc:
                write_new(output/(name+'.stdout'),exc.stdout or b'')
                write_new(output/(name+'.stderr'),exc.stderr or b'')
                raise Refusal(name.upper()+'_TIMEOUT') from exc
            write_new(output/(name+'.stdout'),process.stdout)
            write_new(output/(name+'.stderr'),process.stderr)
            need(process.returncode == 0,name.upper()+'_EXIT_'+str(process.returncode))
            return process.stdout
        java = args.jdk_dir/'bin/java.exe'
        javac = args.jdk_dir/'bin/javac.exe'
        java_opts = ['-Djava.awt.headless=true',f'-XX:ErrorFile={output/"tmp"/"hs_err_pid%p.log"}',
                     f'-Djava.io.tmpdir={output/"tmp"}',
                     f'-Duser.home={output/"home"}',f'-Duser.dir={output/"cwd"}',
                     f'-Djna.tmpdir={output/"tmp"}',
                     '-Djava.util.prefs.PreferencesFactory=WorkspacePreferencesFactory']
        run('javac',[javac,'-J-Djava.awt.headless=true',f'-J-Djava.io.tmpdir={output/"tmp"}',
                     f'-J-Duser.home={output/"home"}','-d',output/'classes',
                     HERE/'WorkspacePreferencesFactory.java',HERE/'PreferencesProbe.java'])
        probe = run('preferences_probe',[java,*java_opts,'-cp',output/'classes','PreferencesProbe'])
        need(b'MEMORY_PREFERENCES_CONFIRMED WorkspacePreferencesFactory$MemoryNode' in probe,
             'MEMORY_PREFERENCES_NOT_ACTIVE')
        cli = [java,*java_opts,'-cp',str(output/'classes')+os.pathsep+str(args.ffdec_dir/'ffdec-cli.jar'),
               'com.jpexs.decompiler.flash.cli.CommandlineInterface']
        donor_fws = b'FWS'+donor[3:]
        write_new(output/'donor.fws',donor_fws)
        run('swf2xml',[*cli,'-swf2xml',output/'donor.fws',output/'donor.xml'])
        need((output/'donor.xml').is_file(),'DONOR_XML_MISSING')
        root,mapping,indexes,codes = select_and_remap(output/'donor.xml',base,donor_movie.tags,metadata,g)
        manifest = (json.dumps({'map':mapping,'indexes':indexes,'count':len(mapping)},indent=2)+'\n')
        manifest_bytes = manifest.replace('\n','\r\n').encode('utf-8')
        need(digest(manifest_bytes)==MANIFEST_SHA,'SELECTION_MANIFEST_MISMATCH')
        write_new(output/'selection-manifest.json',manifest_bytes)
        with (output/'remapped.xml').open('xb') as stream:
            ET.ElementTree(root).write(stream,encoding='utf-8',xml_declaration=True)
        run('xml2swf',[*cli,'-xml2swf',output/'remapped.xml',output/'remapped.swf'])
        remapped = read_pinned(output/'remapped.swf',80859,REMAP_SHA,'REMAPPED_SWF')
        removie = g.Movie(remapped)
        need(len(removie.tags)==len(donor_movie.tags)==468,'REMAPPED_TAG_CENSUS_MISMATCH')
        need([removie.tags[i].code for i in indexes]==codes,'REMAPPED_TAG_CODES_MISMATCH')
        imported = b''.join(removie.tags[i].raw for i in indexes)
        export = g.make_tag(56,struct.pack('<HH',1,mapping[116])+b'lss_options_scroll_item\x00')
        payload = imported + export
        need(len(payload)==6588 and digest(payload)==PAYLOAD_SHA,'CLOSURE_PAYLOAD_MISMATCH')
        need(digest(args.donor.read_bytes())==DONOR_SHA and digest(args.base.read_bytes())==BASE_SHA,
             'INPUT_CHANGED_DURING_BUILD')
        write_new(output/'options_native_scroll_closure.bin',payload)
        receipt.update({'status':'PASS_SCOPED','donor_sha256':DONOR_SHA,'base_sha256':BASE_SHA,
                        'remapped_swf_sha256':REMAP_SHA,'selection_manifest_sha256':MANIFEST_SHA,
                        'payload_sha256':PAYLOAD_SHA,'payload_bytes':len(payload),
                        'definitions':len(mapping),'source_tags':len(indexes),'payload_tags':len(indexes)+1,
                        'private_export':'lss_options_scroll_item -> 1036',
                        'foreign_top_level_actions_or_exports':False,'csm_tags':1,
                        'ffdec_jars_validated':len(toolpins['ffdec_jars']),
                        'jdk_core_files_validated':len(toolpins['jdk_core']),
                        'memory_preferences_confirmed':True,'commands':len(commands),
                        'runtime_or_release_accepted':False})
        write_new(output/'receipt.json',(json.dumps(receipt,indent=2)+'\n').encode('utf-8'))
        print('PASS_SCOPED',PAYLOAD_SHA)
        return 0
    except (Refusal,OSError,ValueError,KeyError,ET.ParseError,struct.error) as exc:
        receipt['reason'] = str(exc)
        if created and output is not None and output.is_dir() and not (output/'receipt.json').exists():
            write_new(output/'receipt.json',(json.dumps(receipt,indent=2)+'\n').encode('utf-8'))
        print('REFUSED:',str(exc),file=sys.stderr)
        return 2

if __name__ == '__main__':
    raise SystemExit(main())
