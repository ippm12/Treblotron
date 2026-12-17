from pathlib import Path
import os

NAME = 'vision/alignment'


def run(context, render=False):
    here = Path(__file__).parent
    exe, out = context.executable(NAME, [here / 'alignment_test.cpp'], private_access=True, fonts=True)
    print(context.run(exe, out, render=True).stdout, end='')
    if os.environ.get('DARTLENS_ALIGNMENT_SAMPLES'):
        exe, out = context.executable(NAME + '/recorded', [here / 'recorded.cpp'])
        folders = os.environ['DARTLENS_ALIGNMENT_SAMPLES'].split(os.pathsep)
        print(context.run(exe, out, *folders, timeout=240).stdout, end='')
