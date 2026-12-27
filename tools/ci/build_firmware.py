#!/usr/bin/env python3
"""Builds the application hex with XC32 alone, without MPLAB X (for build machines, see .github/workflows/build.yml).

    python3 tools/ci/build_firmware.py --xc32 <XC32 folder> --dfp <device family pack folder> [--out dist/ci]

Sources, linker script, include options and optimisation level come from nbproject/configurations.xml. The other options
are written down here as MPLAB X puts them into its makefiles; if they are changed in the project's properties, change
them here too. With the same compiler and licence the hex is identical to the one MPLAB X builds.

Without a PRO licence XC32 ignores the project's -Os ("optimize for size"), so that image is larger than and different
from the one built with a licence. The version headers have to be there: run tools/version/gen_version.sh before.
"""
import argparse
import os
import re
import subprocess
import sys
import xml.etree.ElementTree as ET
from concurrent.futures import ThreadPoolExecutor

parser = argparse.ArgumentParser()
parser.add_argument('--xc32', required=True)
parser.add_argument('--dfp', required=True)
parser.add_argument('--out', default='dist/ci')
args = parser.parse_args()
os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))

project = ET.parse('nbproject/configurations.xml').getroot()
conf = project.find("confs/conf[@name='default']")
excluded = {i.get('path') for i in conf.findall('item') if i.get('ex') == 'true'}


def project_files(folder):
    for entry in folder:
        if entry.tag == 'itemPath' and entry.text not in excluded:
            yield entry.text
        elif entry.tag == 'logicalFolder':
            yield from project_files(entry)


files = list(project_files(project))
sources = [f for f in files if f.endswith(('.c', '.S'))]
linker_script, = [f for f in files if f.endswith('.ld')]
cpu = '-mprocessor=' + conf.find('toolsSet/targetDevice').text[len('PIC'):]
optimisation = conf.find("C32/property[@key='optimization-level']").get('value')
includes = conf.find('C32/appendMe').get('value').split()
common = ['-DXPRJ_default=default', '-legacy-libc', '-std=gnu11']
dfp = '-mdfp=' + args.dfp
gcc = os.path.join(args.xc32, 'bin', 'xc32-gcc')


def compile_file(source):
    obj = f'{args.out}/obj/{os.path.splitext(source)[0]}.o'
    os.makedirs(os.path.dirname(obj), exist_ok=True)
    if source.endswith('.S'):
        options = [cpu, '-o', obj, source, *common, '-Wa,--defsym=__MPLAB_BUILD=1,--gdwarf-2']
    else:
        options = ['-g', '-x', 'c', cpu, '-ffunction-sections', '-fdata-sections', optimisation, '-fcommon',
                   '-o', obj, source, *common, *includes]
    return obj, subprocess.run([gcc, '-c', *options, dfp], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)


objects = []
failed = 0
with ThreadPoolExecutor(os.cpu_count()) as pool:
    for obj, result in pool.map(compile_file, sources):
        objects.append(obj)
        if result.returncode:
            failed += 1
            print(result.stdout)
print(f'{len(sources)} files compiled, {failed} failed', flush=True)
if failed:
    sys.exit(1)

image = f'{args.out}/UD3-Fibernet'
linker = ['--defsym=__MPLAB_BUILD=1', f'--script={linker_script}', '--no-check-sections', '--gc-sections',
          '--no-code-in-dinit', '--no-dinit-in-serial-mem', f'-Map={image}.map', '--cref',
          f'--memorysummary,{args.out}/memory.xml']
subprocess.run([gcc, cpu, '-o', image + '.elf', *objects, *common, '-Wl,' + ','.join(linker), dfp], check=True)
subprocess.run([os.path.join(args.xc32, 'bin', 'xc32-bin2hex'), image + '.elf'], check=True)

with open(image + '.map', encoding='latin-1') as f:
    used = re.search(r'Total kseg0_program_mem used\s*:\s*\S+\s+(\d+)\s+(\S+) of (\S+)', f.read())
summary = f'Flash: {used[1]} of {int(used[3], 16)} bytes ({used[2]})'
print(summary)
if os.environ.get('GITHUB_STEP_SUMMARY'):
    with open(os.environ['GITHUB_STEP_SUMMARY'], 'a', encoding='utf-8') as f:
        f.write(summary + '\n')
