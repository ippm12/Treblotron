from pathlib import Path
import tempfile

NAME = 'vision/training'

def run(context, render=False):
    exe, output = context.executable(NAME, [Path(__file__).with_name('capture_test.cpp')])
    run = tempfile.mkdtemp(prefix='synthetic-', dir=output)
    print(context.run(exe, output, run).stdout, end='')
    print('Synthetic capture root', run)
    if render:
        exe, output = context.executable(NAME + '/screen', [Path(__file__).with_name('screen_test.cpp')],
                                         private_access=True, fonts=True)
        print(context.run(exe, output, render=True).stdout, end='')
