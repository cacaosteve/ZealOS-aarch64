#!/usr/bin/env python3
"""Verify original source hashes after reversing the documented port patch."""
import hashlib, json, pathlib, shutil, subprocess, tempfile
root = pathlib.Path(__file__).resolve().parents[1]
vendor = root/'third_party/aiwnios'
manifest = json.loads((vendor/'UPSTREAM.json').read_text())
with tempfile.TemporaryDirectory(prefix='zeal-source-check-') as tmp:
    tmp = pathlib.Path(tmp)
    for name in manifest['files']:
        dest = tmp/name
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(vendor/name, dest)
    subprocess.run(['patch', '-R', '-p1', '-t', '-s', '-i', str(vendor/'PORT.patch')], cwd=tmp, check=True)
    for name, expected in manifest['files'].items():
        actual = hashlib.sha256((tmp/name).read_bytes()).hexdigest()
        if actual != expected: raise SystemExit(f'Aiwnios original hash mismatch: {name}')
zeal = root/'upstream/pinned'
manifest = json.loads((zeal/'UPSTREAM.json').read_text())
for name, expected in manifest['files'].items():
    if hashlib.sha256((zeal/name.removeprefix('src/')).read_bytes()).hexdigest() != expected:
        raise SystemExit(f'ZealOS original hash mismatch: {name}')
win_source = (zeal/'System/Win.ZC').read_text()
win_fixture = (root/'tests/compat/WinProgressBars.ZC').read_text()
start = win_source.index('U0 DrawProgressBars(CDC *dc)')
brace = win_source.index('{', start)
depth = 0
for index in range(brace, len(win_source)):
    depth += (win_source[index] == '{') - (win_source[index] == '}')
    if depth == 0:
        end = index + 1
        break
else:
    raise SystemExit('Could not find upstream DrawProgressBars body')
if win_source[start:end] not in win_fixture:
    raise SystemExit('WinProgressBars compatibility fixture drifted from pinned source')
compiler_source = (zeal/'Compiler/CMain.ZC').read_text()
bridge = (root/'upstream/bootstrap/System/TaskBridge.ZC').read_text()
for name, next_name in [('ExeFile', 'RunFile'), ('RunFile', 'ExePutS2'),
                        ('ExeFile2', 'RunFile2'), ('RunFile2', 'StreamExePrint')]:
    start = compiler_source.index('I64 '+name+'(')
    end = compiler_source.index('\nI64 '+next_name+'(', start)
    wrapper = compiler_source[start:end].strip()
    if name in ('ExeFile', 'ExeFile2'):
        call = 'res = '+('ExePutS2' if name.endswith('2') else 'ExePutS')+'(st, name, ccf_flags);'
        wrapper = wrapper.replace('\t'+call,
            '\ttry\n\t{\n\t\t'+call+'\n\t}\n\tcatch\n\t{\n\t\tFree(st);\n\t\tFree(name2);\n\t}')
    if wrapper not in bridge:
        raise SystemExit(name+' wrapper drifted from pinned CMain + cleanup catch')
compiler_misc = (zeal/'Compiler/CMisc.ZC').read_text()
option_end = compiler_misc.index('\nasm {')
if compiler_misc[:option_end].strip() not in bridge:
    raise SystemExit('Option / OptionGet bodies drifted from pinned CMisc source')
str_source = (zeal/'Kernel/StrA.ZC').read_text()
first_remove = str_source.split('U8 *StrFirstRemove(', 1)[1].split('\nU8 *StrLastOcc(', 1)[0]
if 'U8 *StrFirstRemove(' + first_remove.strip() not in bridge:
    raise SystemExit('StrFirstRemove body drifted from pinned StrA source')
str_b_source = (zeal/'Kernel/StrB.ZC').read_text()
press_key = str_b_source.split('I64 PressAKey()', 1)[1].split('\nBool AreYouSure()', 1)[0]
if 'I64 PressAKey()' + press_key.rstrip() not in bridge:
    raise SystemExit('PressAKey body drifted from pinned StrB source')
print('PASS pinned Aiwnios originals + documented patch; unchanged ZealOS files; Win progress, CMain cleanup wrappers, Option, StrFirstRemove and PressAKey fixtures')

zdisk_touch = (zeal/'System/BlkDev/ZDiskA.ZC').read_text().split('U0 TouchFile(', 1)[1]
touch_bridge = (root/'upstream/bootstrap/System/BlkDev/Touch.ZC').read_text()
old_touch_free = '\t\tFree(de.full_name);\n\t\tif (!StrCompare(attr, "+?"))'
touch_update_end = '\t\t\tDirNew(drive, cur_dir, &de, FALSE);\n\t\t}'
if zdisk_touch.count(old_touch_free) != 1 or zdisk_touch.count(touch_update_end) != 1:
    raise SystemExit('pinned Touch lifetime boundaries changed')
expected_touch = zdisk_touch.replace(old_touch_free,
    '\t\tif (!StrCompare(attr, "+?"))', 1).replace(
        touch_update_end, touch_update_end + '\n\t\tFree(de.full_name);', 1)
if 'U0 TouchFile(' + expected_touch.strip() not in touch_bridge:
    raise SystemExit('Touch functions drifted from pinned ZDiskA source')
bible_prefix = (zeal/'System/God/GodBible.ZC').read_text().split('public U0 BookLines(', 1)[0]
if bible_prefix.strip() not in (root/'upstream/bootstrap/System/God/BibleCompat.ZC').read_text():
    raise SystemExit('Bible compatibility functions drifted from pinned GodBible source')
stock_map = 'public U0 MapFileLoad(' + (zeal/'System/Hash.ZC').read_text().split('public U0 MapFileLoad(', 1)[1]
stock_paths = '''if (ptr[3] == ':')
							ptr[3] = blkdev.boot_drive_let;
						else if (ptr[3] == '~')
							ptr[3] = *blkdev.home_dir;'''
arm_paths = '''if (ptr[3] == ':')
						{
							if (blkdev.boot_drive_let)
								ptr[3] = blkdev.boot_drive_let;
							else
								ptr[3] = 'C';
						}
						else if (ptr[3] == '~')
						{
							if (blkdev.home_dir && blkdev.home_dir[1] == ':')
								ptr[3] = *blkdev.home_dir;
							else
								ptr[3] = 'C';
						}'''
stock_null = '\tif (!doc) return;'
arm_null = '\tif (!doc)\n\t{\n\t\tFree(name);\n\t\tFree(absname);\n\t\treturn;\n\t}'
stock_condition = '\t\t\t\t\tif (doc_e->bin_data->size > MSize(debug_info))'
arm_condition = '''\t\t\t\t\t// A map entry contains a two-word header followed by one
\t\t\t\t\t// offset per source line and a final sentinel. Do not trust
\t\t\t\t\t// line numbers from the file until they fit the payload.
\t\t\t\t\tif (doc_e->bin_data->size > MSize(debug_info) ||
\t\t\t\t\t\tdoc_e->bin_data->size < offset(CDebugInfo.body) + 2 * sizeof(U32) ||
\t\t\t\t\t\tdebug_info->max_line < debug_info->min_line ||
\t\t\t\t\t\tdebug_info->max_line - debug_info->min_line >
\t\t\t\t\t\t\t(doc_e->bin_data->size - offset(CDebugInfo.body)) / sizeof(U32) - 2)'''
stock_loop = '''\t\t\t\t\t\tfor (i = debug_info->min_line; i <= debug_info->max_line + 1; i++)
\t\t\t\t\t\t{
\t\t\t\t\t\t\tj = i - debug_info->min_line;'''
arm_loop = '''\t\t\t\t\t\tfor (j = 0; j < debug_info->max_line - debug_info->min_line + 2; j++)
\t\t\t\t\t\t{'''
stock_decl = '\tI64\t\t\t i, j, base=0;'
arm_decl = '\tI64\t\t\t j, base=0;'
for old, new in ((stock_paths, arm_paths), (stock_null, arm_null),
                 (stock_condition, arm_condition), (stock_loop, arm_loop),
                 (stock_decl, arm_decl)):
    if stock_map.count(old) != 1:
        raise SystemExit('pinned MapFileLoad guard pattern changed')
    stock_map = stock_map.replace(old, new, 1)
map_bridge = (root/'upstream/bootstrap/System/MapFile.ZC').read_text()
if stock_map.strip() not in map_bridge:
    raise SystemExit('MapFileLoad drifted from its pinned source and drive-path adaptation')

color_picker = (root/'upstream/bootstrap/System/DolDoc/ColorPicker.ZC').read_bytes()
polar_bridge = (root/'upstream/bootstrap/System/Math/PolarBridge.ZC').read_bytes()
for name, begin, end, target in [
    ('Kernel/KDataTypes.ZC', b'U0 QueueDel(', b'CQueue *QueueCopy(',
     (root/'upstream/bootstrap/Kernel/QueueBridge.ZC').read_bytes()),
    ('Kernel/KDataTypes.ZC', b'I64 QueueCount(', b'I64 QueueSize(',
     (root/'upstream/bootstrap/Kernel/QueueBridge.ZC').read_bytes()),
    ('Kernel/KDataTypes.ZC', b'I64 LinkedListCount(', b'I64 LinkedListSize(',
     (root/'upstream/bootstrap/Kernel/QueueBridge.ZC').read_bytes()),
    ('System/Math/Math.ZC', b'public U0 R2P(', b'public U0 P2R(', polar_bridge),
    ('System/DolDoc/DocGr.ZC', b'public I64 PopUpColor(', b'public I64 PopUpColorLighting(', color_picker),
]:
    source = (zeal/name).read_bytes()
    start = source.index(begin)
    body = source[start:source.index(end, start)].rstrip()
    if body not in target:
        raise SystemExit(f'Portable source fixture drifted: {begin!r} in {name}')
print('PASS unchanged QueueDel, QueueCount, LinkedListCount, R2P and PopUpColor bodies')
